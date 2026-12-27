/*
 * btfirmware.c - the Realtek Bluetooth firmware patch loader
 *
 * The file that linux-firmware ships as rtl_bt/rtl8852bu_fw.bin is an
 * "EPATCH" container.  There are two shapes of it:
 *
 *   "Realtech"  the older one: a header, then per chip a length and an
 *               offset into the file.  The chip is picked by the ROM
 *               version the radio reports.
 *
 *   "RTBTCore"  the newer one: a header, then sections, then subsections.
 *               Each subsection says which chip it is for, and the
 *               subsections are put in the order the radio expects: by the
 *               priority they carry.
 *
 * The result is one contiguous blob, which is then sent to the radio in
 * fragments of 252 bytes with the vendor download command.
 *
 * This follows drivers/bluetooth/btrtl.c of the Linux kernel.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "btfirmware.h"

#define BTFIRMWARE_POOL_TAG 'pFwT'

//
// The opcodes of the sections of the "RTBTCore" container.
//
#define BTFW_PATCH_SNIPPETS       0x01
#define BTFW_PATCH_DUMMY_HEADER   0x02
#define BTFW_PATCH_SECURITY       0x03

//
// The signature at the very end of the file.  Behind it are three more
// bytes, so the last seven bytes of the file are not part of the payload.
//
static const UCHAR  BtfwExtensionSignature[4] = { 0x51, 0x04, 0xFD, 0x77 };

#define BTFW_TAIL_LENGTH          (sizeof(BtfwExtensionSignature) + 3)

//
// One subsection of the "RTBTCore" container.
//
typedef struct _BTFW_SUBSEC {
    UCHAR   Priority;
    ULONG   Length;
    PUCHAR  Data;
} BTFW_SUBSEC, *PBTFW_SUBSEC;

//
// The answer of a vendor command.  The event that carries it is a standard
// command complete event:
//
//   [0] event code (0x0e)
//   [1] length of the parameters
//   [2] number of command packets
//   [3] opcode low
//   [4] opcode high
//   [5] return code
//   [6] the parameters of the vendor command
//
#define BTFW_EVENT_HEADER     6

static NTSTATUS
BtFirmwareReadVendor(
    _In_  PBT_TRANSPORT Transport,
    _In_  USHORT        Opcode,
    _In_reads_bytes_opt_(ParamsLength) const UCHAR *Params,
    _In_  UCHAR         ParamsLength,
    _Out_writes_bytes_opt_(ResponseCapacity) PUCHAR Response,
    _In_  ULONG         ResponseCapacity,
    _Out_ PULONG        ResponseLength
    );

static NTSTATUS
BtFirmwareParseV2(
    _In_reads_bytes_(FirmwareLength) const UCHAR *Firmware,
    _In_  ULONG         FirmwareLength,
    _In_  UCHAR         RomVersion,
    _In_  UCHAR         KeyId,
    _Out_ PUCHAR        *Payload,
    _Out_ PULONG        PayloadLength
    );

static NTSTATUS
BtFirmwareParseV1(
    _In_reads_bytes_(FirmwareLength) const UCHAR *Firmware,
    _In_  ULONG         FirmwareLength,
    _In_  UCHAR         RomVersion,
    _Out_ PUCHAR        *Payload,
    _Out_ PULONG        PayloadLength
    );

static NTSTATUS
BtFirmwareAddSubsec(
    _Inout_ PBTFW_SUBSEC  *Subsecs,
    _Inout_ PULONG        Count,
    _Inout_ PULONG        Capacity,
    _In_    UCHAR         Priority,
    _In_    ULONG         Length,
    _In_    PUCHAR        Data
    );


NTSTATUS
BtFirmwareDownload(
    _In_ PBT_TRANSPORT                        Transport,
    _In_reads_bytes_(FirmwareLength) const UCHAR *Firmware,
    _In_  ULONG                                FirmwareLength
    )
/*++
Routine Description:

    Send the firmware to the radio.

Return Value:

    STATUS_SUCCESS, or the reason the radio did not take the firmware.

--*/
{
    NTSTATUS  Status;
    PUCHAR    Response;
    ULONG     ResponseLength;
    UCHAR     RomVersion;
    UCHAR     KeyId;
    PUCHAR    Payload = NULL;
    ULONG     PayloadLength = 0;
    ULONG     Offset;
    ULONG     Fragment;
    ULONG     Fragments;
    ULONG     Chunk;
    UCHAR     Index;
    PUCHAR    Command;
    UCHAR     ReadProject[5] = BTFW_READ_PROJECT_ID;

    Response = (PUCHAR) ExAllocatePool2(POOL_FLAG_NON_PAGED, 64, BTFIRMWARE_POOL_TAG);
    if (Response == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    //
    // The ROM version tells the firmware file which chip the blob is for.
    // The answer is the status of the vendor command and the version.
    //
    ResponseLength = 0;
    Status = BtFirmwareReadVendor(Transport, BTFW_OPCODE_ROM_VERSION, NULL, 0,
                                  Response, 64, &ResponseLength);
    if (!NT_SUCCESS(Status)) {
        ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);
        return Status;
    }
    if (ResponseLength < 2) {
        ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    RomVersion = Response[1];

    //
    // The key id tells the firmware file which security header to use.  The
    // answer is the status of the vendor command and the two bytes of the
    // register; the key id is the low byte of the register.
    //
    ResponseLength = 0;
    Status = BtFirmwareReadVendor(Transport, BTFW_OPCODE_READ_REG16, ReadProject, sizeof(ReadProject),
                                  Response, 64, &ResponseLength);
    if (!NT_SUCCESS(Status)) {
        ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);
        return Status;
    }
    if ((ResponseLength < 3) || (Response[0] != 0)) {
        ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    KeyId = Response[1];

    //
    // Turn the file into the blob the radio wants.
    //
    if (FirmwareLength < (BTFW_TAIL_LENGTH + 20)) {
        ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);
        return STATUS_INVALID_PARAMETER;
    }

    if (RtlCompareMemory(&Firmware[FirmwareLength - sizeof(BtfwExtensionSignature)],
                          BtfwExtensionSignature, sizeof(BtfwExtensionSignature)) !=
        sizeof(BtfwExtensionSignature)) {
        //
        // The file does not end in the signature every EPATCH file has.
        //
        ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);
        return STATUS_INVALID_PARAMETER;
    }

    if (RtlCompareMemory(Firmware, "RTBTCore", 8) == 8) {
        Status = BtFirmwareParseV2(Firmware, FirmwareLength, RomVersion, KeyId,
                                   &Payload, &PayloadLength);
    } else if (RtlCompareMemory(Firmware, "Realtech", 8) == 8) {
        Status = BtFirmwareParseV1(Firmware, FirmwareLength, RomVersion,
                                   &Payload, &PayloadLength);
    } else {
        Status = STATUS_INVALID_PARAMETER;
    }

    if (!NT_SUCCESS(Status)) {
        ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);
        return Status;
    }

    //
    // Send it, one fragment at a time.  The radio answers every fragment,
    // so this is a long exchange at 115200 baud.
    //
    Command = (PUCHAR) ExAllocatePool2(POOL_FLAG_NON_PAGED, BTFW_FRAGMENT_LENGTH + 1,
                                       BTFIRMWARE_POOL_TAG);
    if (Command == NULL) {
        ExFreePoolWithTag(Payload, BTFIRMWARE_POOL_TAG);
        ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    //
    // The last fragment is the one that is shorter than the others, and it
    // is empty when the payload is a whole number of fragments.
    //
    Fragments = (PayloadLength / BTFW_FRAGMENT_LENGTH) + 1;
    Index = 0;

    for (Offset = 0, Fragment = 0; Fragment < Fragments; Fragment++) {
        Chunk = BTFW_FRAGMENT_LENGTH;
        if (Fragment == (Fragments - 1)) {
            Chunk = PayloadLength % BTFW_FRAGMENT_LENGTH;
        }

        //
        // The index counts from zero.  The radio does not take the index
        // 0x7f, so the count starts again at one behind it.
        //
        Command[0] = Index++;
        if (Command[0] == 0x7F) {
            Index = 1;
        }
        if (Fragment == (Fragments - 1)) {
            //
            // The last fragment carries the end marker.
            //
            Command[0] |= 0x80;
        }
        RtlCopyMemory(&Command[1], &Payload[Offset], Chunk);

        ResponseLength = 0;
        Status = BtFirmwareReadVendor(Transport, BTFW_OPCODE_DOWNLOAD, Command,
                                      (UCHAR) (Chunk + 1), Response, 64, &ResponseLength);
        if (!NT_SUCCESS(Status)) {
            break;
        }
        if ((ResponseLength < 2) || (Response[0] != 0)) {
            Status = STATUS_DEVICE_PROTOCOL_ERROR;
            break;
        }

        Offset += BTFW_FRAGMENT_LENGTH;
    }

    ExFreePoolWithTag(Command, BTFIRMWARE_POOL_TAG);
    ExFreePoolWithTag(Payload, BTFIRMWARE_POOL_TAG);
    ExFreePoolWithTag(Response, BTFIRMWARE_POOL_TAG);

    return Status;
}


static NTSTATUS
BtFirmwareReadVendor(
    _In_  PBT_TRANSPORT Transport,
    _In_  USHORT        Opcode,
    _In_reads_bytes_opt_(ParamsLength) const UCHAR *Params,
    _In_  UCHAR         ParamsLength,
    _Out_writes_bytes_opt_(ResponseCapacity) PUCHAR Response,
    _In_  ULONG         ResponseCapacity,
    _Out_ PULONG        ResponseLength
    )
/*++
Routine Description:

    Send a vendor command and hand back its parameters, without the six
    bytes of the command complete event that carries them.

Return Value:

    STATUS_SUCCESS, or the reason the command did not complete.

--*/
{
    NTSTATUS  Status;
    UCHAR     Event[64];
    ULONG     EventLength = 0;

    Status = BtTransportCommandSync(Transport, Opcode, Params, ParamsLength,
                                    Event, sizeof(Event), &EventLength,
                                    BTH5_COMMAND_TIMEOUT_MS);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    if (EventLength <= BTFW_EVENT_HEADER) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }

    if (Event[5] != 0) {
        //
        // The radio refused the command.
        //
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }

    EventLength -= BTFW_EVENT_HEADER;
    if (EventLength > ResponseCapacity) {
        EventLength = ResponseCapacity;
    }
    RtlCopyMemory(Response, &Event[BTFW_EVENT_HEADER], EventLength);
    *ResponseLength = EventLength;

    return STATUS_SUCCESS;
}


static NTSTATUS
BtFirmwareParseV1(
    _In_reads_bytes_(FirmwareLength) const UCHAR *Firmware,
    _In_  ULONG         FirmwareLength,
    _In_  UCHAR         RomVersion,
    _Out_ PUCHAR        *Payload,
    _Out_ PULONG        PayloadLength
    )
/*++
Routine Description:

    Pick the patch of the "Realtech" container that belongs to the chip.

Return Value:

    STATUS_SUCCESS, or the reason the file could not be used.

--*/
{
    ULONG   FwVersion;
    USHORT  NumPatches;
    ULONG   ChipBase;
    ULONG   LengthBase;
    ULONG   OffsetBase;
    ULONG   i;
    ULONG   PatchOffset = 0;
    ULONG   PatchLength = 0;
    PUCHAR  Buffer;

    //
    // The header of this container is fourteen bytes: the signature, the
    // firmware version and the number of patches.
    //
    if (FirmwareLength < 14) {
        return STATUS_INVALID_PARAMETER;
    }

    FwVersion  = (ULONG) Firmware[8] | ((ULONG) Firmware[9] << 8) |
                 ((ULONG) Firmware[10] << 16) | ((ULONG) Firmware[11] << 24);
    NumPatches = (USHORT) (Firmware[12] | ((USHORT) Firmware[13] << 8));

    ChipBase   = 14;
    LengthBase = ChipBase + 2 * NumPatches;
    OffsetBase = LengthBase + 2 * NumPatches;

    if (FirmwareLength < (OffsetBase + 4 * NumPatches)) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < NumPatches; i++) {
        USHORT  ChipId = (USHORT) (Firmware[ChipBase + 2 * i] | ((USHORT) Firmware[ChipBase + 2 * i + 1] << 8));

        if (ChipId == (USHORT) (RomVersion + 1)) {
            PatchLength = (ULONG) (Firmware[LengthBase + 2 * i] | ((ULONG) Firmware[LengthBase + 2 * i + 1] << 8));
            PatchOffset = (ULONG) Firmware[OffsetBase + 4 * i] |
                          ((ULONG) Firmware[OffsetBase + 4 * i + 1] << 8) |
                          ((ULONG) Firmware[OffsetBase + 4 * i + 2] << 16) |
                          ((ULONG) Firmware[OffsetBase + 4 * i + 3] << 24);
            break;
        }
    }

    if ((PatchOffset == 0) || (PatchLength < 4) ||
        (PatchOffset > FirmwareLength) || (PatchLength > (FirmwareLength - PatchOffset))) {
        return STATUS_NOT_FOUND;
    }

    Buffer = (PUCHAR) ExAllocatePool2(POOL_FLAG_NON_PAGED, PatchLength, BTFIRMWARE_POOL_TAG);
    if (Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(Buffer, &Firmware[PatchOffset], PatchLength - 4);
    Buffer[PatchLength - 4] = (UCHAR) (FwVersion & 0xFF);
    Buffer[PatchLength - 3] = (UCHAR) ((FwVersion >> 8) & 0xFF);
    Buffer[PatchLength - 2] = (UCHAR) ((FwVersion >> 16) & 0xFF);
    Buffer[PatchLength - 1] = (UCHAR) ((FwVersion >> 24) & 0xFF);

    *Payload = Buffer;
    *PayloadLength = PatchLength;

    return STATUS_SUCCESS;
}


static NTSTATUS
BtFirmwareParseV2(
    _In_reads_bytes_(FirmwareLength) const UCHAR *Firmware,
    _In_  ULONG         FirmwareLength,
    _In_  UCHAR         RomVersion,
    _In_  UCHAR         KeyId,
    _Out_ PUCHAR        *Payload,
    _Out_ PULONG        PayloadLength
    )
/*++
Routine Description:

    Take the "RTBTCore" container apart and put the subsections of this
    chip back together in the order the radio expects.

Return Value:

    STATUS_SUCCESS, or the reason the file could not be used.

--*/
{
    ULONG        NumSections;
    ULONG        UsableLength;
    ULONG        Position;
    ULONG        i;
    ULONG        Count = 0;
    ULONG        Capacity = 16;
    ULONG        Total = 0;
    ULONG        j;
    PBTFW_SUBSEC Subsecs;
    PUCHAR       Buffer;
    NTSTATUS     Status;

    //
    // The last seven bytes of the file are the extension signature and the
    // bytes behind it; the container ends before them.
    //
    UsableLength = FirmwareLength - BTFW_TAIL_LENGTH;

    if (UsableLength < 20) {
        return STATUS_INVALID_PARAMETER;
    }

    NumSections = (ULONG) Firmware[16] | ((ULONG) Firmware[17] << 8) |
                  ((ULONG) Firmware[18] << 16) | ((ULONG) Firmware[19] << 24);

    Subsecs = (PBTFW_SUBSEC) ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                             sizeof(BTFW_SUBSEC) * Capacity,
                                             BTFIRMWARE_POOL_TAG);
    if (Subsecs == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Position = 20;

    for (i = 0; i < NumSections; i++) {
        ULONG  Opcode;
        ULONG  SectionLength;
        ULONG  SectionStart;
        ULONG  SubPosition;
        ULONG  NumSubsecs;

        if ((Position + 8) > UsableLength) {
            break;
        }

        Opcode       = (ULONG) Firmware[Position] | ((ULONG) Firmware[Position + 1] << 8) |
                       ((ULONG) Firmware[Position + 2] << 16) | ((ULONG) Firmware[Position + 3] << 24);
        SectionLength = (ULONG) Firmware[Position + 4] | ((ULONG) Firmware[Position + 5] << 8) |
                        ((ULONG) Firmware[Position + 6] << 16) | ((ULONG) Firmware[Position + 7] << 24);
        Position += 8;

        if ((Position + SectionLength) > UsableLength) {
            break;
        }
        SectionStart = Position;
        Position += SectionLength;

        if (Opcode == BTFW_PATCH_SECURITY) {
            //
            // A chip without a key id takes none of the security headers.
            //
            if (KeyId == 0) {
                continue;
            }
        } else if ((Opcode != BTFW_PATCH_SNIPPETS) && (Opcode != BTFW_PATCH_DUMMY_HEADER)) {
            //
            // A section this driver does not know about.
            //
            continue;
        }

        if ((SectionStart + 4) > UsableLength) {
            break;
        }
        NumSubsecs = (ULONG) Firmware[SectionStart] | ((ULONG) Firmware[SectionStart + 1] << 8);
        SubPosition = SectionStart + 4;

        for (j = 0; j < NumSubsecs; j++) {
            ULONG  Eco;
            ULONG  Priority;
            ULONG  SubLength;
            UCHAR  SubKeyId;

            if ((SubPosition + 8) > (SectionStart + SectionLength)) {
                break;
            }

            Eco       = Firmware[SubPosition];
            Priority = Firmware[SubPosition + 1];
            SubKeyId  = Firmware[SubPosition + 2];
            SubLength = (ULONG) Firmware[SubPosition + 4] | ((ULONG) Firmware[SubPosition + 5] << 8) |
                        ((ULONG) Firmware[SubPosition + 6] << 16) | ((ULONG) Firmware[SubPosition + 7] << 24);
            SubPosition += 8;

            if ((SubPosition + SubLength) > (SectionStart + SectionLength)) {
                break;
            }

            //
            // The eco field says which chip the subsection is for.
            //
            if (Eco != (ULONG) (RomVersion + 1)) {
                SubPosition += SubLength;
                continue;
            }

            if ((Opcode == BTFW_PATCH_SECURITY) && (SubKeyId != KeyId)) {
                SubPosition += SubLength;
                continue;
            }

            Status = BtFirmwareAddSubsec(&Subsecs, &Count, &Capacity,
                                         (UCHAR) Priority, SubLength,
                                         (PUCHAR) &Firmware[SubPosition]);
            if (!NT_SUCCESS(Status)) {
                ExFreePoolWithTag(Subsecs, BTFIRMWARE_POOL_TAG);
                return Status;
            }
            Total += SubLength;

            SubPosition += SubLength;
        }
    }

    if (Count == 0) {
        ExFreePoolWithTag(Subsecs, BTFIRMWARE_POOL_TAG);
        return STATUS_NOT_FOUND;
    }

    Buffer = (PUCHAR) ExAllocatePool2(POOL_FLAG_NON_PAGED, Total ? Total : 1, BTFIRMWARE_POOL_TAG);
    if (Buffer == NULL) {
        ExFreePoolWithTag(Subsecs, BTFIRMWARE_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Total = 0;
    for (i = 0; i < Count; i++) {
        RtlCopyMemory(&Buffer[Total], Subsecs[i].Data, Subsecs[i].Length);
        Total += Subsecs[i].Length;
    }

    ExFreePoolWithTag(Subsecs, BTFIRMWARE_POOL_TAG);

    *Payload = Buffer;
    *PayloadLength = Total;

    return STATUS_SUCCESS;
}


static NTSTATUS
BtFirmwareAddSubsec(
    _Inout_ PBTFW_SUBSEC  *Subsecs,
    _Inout_ PULONG        Count,
    _Inout_ PULONG        Capacity,
    _In_    UCHAR         Priority,
    _In_    ULONG         Length,
    _In_    PUCHAR        Data
    )
/*++
Routine Description:

    Put one subsection of the chip into the list, in the order the radio
    wants the subsections in.

Return Value:

    STATUS_SUCCESS, or the reason the list could not grow.

--*/
{
    PBTFW_SUBSEC  Bigger;
    ULONG         Position;

    if (*Count == *Capacity) {
        *Capacity *= 2;
        Bigger = (PBTFW_SUBSEC) ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                 sizeof(BTFW_SUBSEC) * (*Capacity),
                                                 BTFIRMWARE_POOL_TAG);
        if (Bigger == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory(Bigger, *Subsecs, sizeof(BTFW_SUBSEC) * (*Count));
        ExFreePoolWithTag(*Subsecs, BTFIRMWARE_POOL_TAG);
        *Subsecs = Bigger;
    }

    //
    // The list is ordered by the priority of the subsections.  A subsection
    // goes in front of the first one that carries the same priority, which
    // is what the Linux driver does.
    //
    Position = 0;
    while ((Position < *Count) && (((*Subsecs)[Position].Priority) < Priority)) {
        Position++;
    }

    if (Position < *Count) {
        RtlMoveMemory(&(*Subsecs)[Position + 1], &(*Subsecs)[Position],
                      sizeof(BTFW_SUBSEC) * (*Count - Position));
    }

    (*Subsecs)[Position].Priority = Priority;
    (*Subsecs)[Position].Length   = Length;
    (*Subsecs)[Position].Data     = Data;
    (*Count)++;

    return STATUS_SUCCESS;
}
