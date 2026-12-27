/*
 * driver.c - Synaptics TD4310 RMI4 touch controller (I2C) as a HID touch screen
 *
 * A KMDF function driver for ACPI\SYNA7500 with vhf.sys as its lower filter.
 * It reads the controller over SPB (rk3xi2c) and hands each frame to the
 * Virtual HID Framework, which enumerates the HID touch screen child that
 * the in-box HID stack then drives.
 *
 * The RMI4 descriptor walk, the finger record parsing and the coordinate
 * scaling are the ones the UEFI touch driver uses
 * (Platform/Anbernic/Drivers/RgVitaProTouchDxe/Rmi4Core.c); this file adds
 * the Windows transport, the HID reporting and the per-finger tracking that
 * Windows needs to give every contact an id of its own.
 *
 * The controller is never reset and its configuration area is never written:
 * the firmware leaves it running, and the address it answers at is baked into
 * the ACPI by the firmware, which probed the controller at boot.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "syna7500.h"

extern UCHAR  SynaReportDescriptor[];
extern USHORT SynaReportDescriptorLength;

EVT_VHF_ASYNC_OPERATION SynaEvtVhfGetFeature;
VOID SynaReportFrame(_In_ PSYNA_DEVICE_CONTEXT Ctx,
                     _In_reads_opt_(Count) const SYNA_POINT *Now,
                     _In_ ULONG Count);

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD   SynaEvtDeviceAdd;
EVT_WDF_OBJECT_CONTEXT_CLEANUP SynaEvtDeviceCleanup;
EVT_WDF_DEVICE_PREPARE_HARDWARE SynaEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE SynaEvtReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY     SynaEvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT      SynaEvtD0Exit;
EVT_WDF_TIMER               SynaEvtTimer;

/* ------------------------------------------------------------------ I2C */

/*
 * Synaptics RMI4 I2C registers are 8-bit offsets on the currently selected
 * page; page switching writes the page byte to register 0xFF.
 */
static
NTSTATUS
SynaRead(
    _In_ PSYNA_DEVICE_CONTEXT Ctx,
    _In_ UCHAR Reg,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length
    )
{
    WDF_MEMORY_DESCRIPTOR in;
    WDF_REQUEST_SEND_OPTIONS opts;
    ULONG_PTR bytes = 0;
    NTSTATUS status;

    if (Length == 0 || Length > sizeof(Ctx->SpbIoBuf)) {
        return STATUS_INVALID_PARAMETER;
    }

    Ctx->SpbAddr = Reg;
    RtlZeroMemory(Ctx->SpbIoBuf, Length);

    SPB_TRANSFER_LIST_INIT(&Ctx->SpbSeq.List, 2);
    Ctx->SpbSeq.List.Transfers[0] = SPB_TRANSFER_LIST_ENTRY_INIT_NON_PAGED(
        SpbTransferDirectionToDevice, 0, &Ctx->SpbAddr, sizeof(Ctx->SpbAddr));
    Ctx->SpbSeq.List.Transfers[1] = SPB_TRANSFER_LIST_ENTRY_INIT_NON_PAGED(
        SpbTransferDirectionFromDevice, 0, Ctx->SpbIoBuf, Length);

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in, &Ctx->SpbSeq, sizeof(Ctx->SpbSeq));
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(SYNA_I2C_TIMEOUT_MS));

    status = WdfIoTargetSendIoctlSynchronously(Ctx->SpbTarget, NULL,
                                               IOCTL_SPB_EXECUTE_SEQUENCE,
                                               &in, NULL, &opts, &bytes);
    if (NT_SUCCESS(status)) {
        if (bytes != sizeof(Ctx->SpbAddr) + Length) {
            status = STATUS_DEVICE_PROTOCOL_ERROR;
        } else {
            RtlCopyMemory(Buffer, Ctx->SpbIoBuf, Length);
        }
    }
    return status;
}

static
NTSTATUS
SynaWrite(
    _In_ PSYNA_DEVICE_CONTEXT Ctx,
    _In_ UCHAR Reg,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length
    )
{
    WDF_MEMORY_DESCRIPTOR in;
    WDF_REQUEST_SEND_OPTIONS opts;
    ULONG_PTR bytes = 0;
    NTSTATUS status;

    if (Length > sizeof(Ctx->SpbIoBuf) - 1U) {
        return STATUS_INVALID_PARAMETER;
    }

    Ctx->SpbIoBuf[0] = Reg;
    if (Length > 0) {
        RtlCopyMemory(&Ctx->SpbIoBuf[1], Data, Length);
    }

    SPB_TRANSFER_LIST_INIT(&Ctx->SpbSeq.List, 1);
    Ctx->SpbSeq.List.Transfers[0] = SPB_TRANSFER_LIST_ENTRY_INIT_NON_PAGED(
        SpbTransferDirectionToDevice, 0, Ctx->SpbIoBuf, 1U + Length);

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in, &Ctx->SpbSeq.List, sizeof(SPB_TRANSFER_LIST));
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(SYNA_I2C_TIMEOUT_MS));

    status = WdfIoTargetSendIoctlSynchronously(Ctx->SpbTarget, NULL,
                                               IOCTL_SPB_EXECUTE_SEQUENCE,
                                               &in, NULL, &opts, &bytes);
    if (NT_SUCCESS(status) && bytes != 1U + Length) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return status;
}

/*
 * Read a register on a page.  The page is selected first, and only when it
 * is not the one already selected: the controller keeps the selection, and
 * the read of the page select register itself has to be done without one.
 */
static
NTSTATUS
SynaReadOnPage(
    _In_ PSYNA_DEVICE_CONTEXT Ctx,
    _In_ UINT8 Page,
    _In_ UCHAR Reg,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length
    )
{
    NTSTATUS status;

    if (Ctx->CurrentPage != Page) {
        UCHAR page = Page;

        status = SynaWrite(Ctx, RMI4_REG_PAGE_SELECT, &page, 1);
        if (!NT_SUCCESS(status)) {
            Ctx->CurrentPage = 0xFFU;
            return status;
        }
        Ctx->CurrentPage = Page;
    }

    status = SynaRead(Ctx, Reg, Buffer, Length);
    if (!NT_SUCCESS(status)) {
        Ctx->CurrentPage = 0xFFU;
    }
    return status;
}

static
NTSTATUS
SynaWriteOnPage(
    _In_ PSYNA_DEVICE_CONTEXT Ctx,
    _In_ UINT8 Page,
    _In_ UCHAR Reg,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length
    )
{
    NTSTATUS status;

    if (Ctx->CurrentPage != Page) {
        UCHAR page = Page;

        status = SynaWrite(Ctx, RMI4_REG_PAGE_SELECT, &page, 1);
        if (!NT_SUCCESS(status)) {
            Ctx->CurrentPage = 0xFFU;
            return status;
        }
        Ctx->CurrentPage = Page;
    }

    status = SynaWrite(Ctx, Reg, Data, Length);
    if (!NT_SUCCESS(status)) {
        Ctx->CurrentPage = 0xFFU;
    }
    return status;
}

/* --------------------------------------------------------------- RMI4 */

/*
 * Walk the page descriptor tables and find function 0x01 (device control)
 * and the 2D sensor function, 0x12 or 0x11.
 */
static
NTSTATUS
SynaDiscoverFunctions(
    _In_ PSYNA_DEVICE_CONTEXT Ctx
    )
{
    UINT8   Page;
    UINT16  PdtAddr;
    UCHAR   Entry[RMI4_PDT_ENTRY_SIZE];
    UCHAR   IntrIdx = 0;
    NTSTATUS status;

    RtlZeroMemory(&Ctx->F01, sizeof(Ctx->F01));
    RtlZeroMemory(&Ctx->F12, sizeof(Ctx->F12));
    RtlZeroMemory(&Ctx->F11, sizeof(Ctx->F11));

    for (Page = 0; Page < RMI4_MAX_PAGES; Page++) {
        BOOLEAN FoundFnOnPage = FALSE;

        for (PdtAddr = RMI4_PDT_START_ADDR; PdtAddr >= RMI4_PDT_END_ADDR;
             PdtAddr -= RMI4_PDT_ENTRY_SIZE)
        {
            UCHAR               FnNum;
            RMI4_FUNCTION_INFO *Slot = NULL;

            status = SynaReadOnPage(Ctx, Page, (UCHAR)PdtAddr, Entry, sizeof(Entry));
            if (!NT_SUCCESS(status)) {
                /* A page that does not exist ends the walk. */
                if ((Page > 0) && Ctx->F01.Present &&
                    (Ctx->F12.Present || Ctx->F11.Present))
                {
                    break;
                }
                return status;
            }

            FnNum = Entry[5];
            if (FnNum == 0) {
                break;
            }

            FoundFnOnPage = TRUE;

            if (FnNum == RMI4_FN_01_DEVICE_CTRL) {
                Slot = &Ctx->F01;
            } else if (FnNum == RMI4_FN_12_2D_SENSOR) {
                Slot = &Ctx->F12;
            } else if (FnNum == RMI4_FN_11_2D_SENSOR) {
                Slot = &Ctx->F11;
            }

            if (Slot != NULL) {
                Slot->QueryBase    = Entry[0];
                Slot->CmdBase      = Entry[1];
                Slot->CtrlBase     = Entry[2];
                Slot->DataBase     = Entry[3];
                Slot->IntrSrcCount = Entry[4] & 0x07U;
                Slot->FnNumber     = FnNum;
                Slot->Page         = Page;
                Slot->IrqRegOffset = (UINT8)(IntrIdx / 8U);
                Slot->IrqMask      = (UCHAR)(((1U << Slot->IntrSrcCount) - 1U) << (IntrIdx % 8U));
                Slot->Present      = TRUE;
            }

            IntrIdx = (UCHAR)(IntrIdx + (Entry[4] & 0x07U));
        }

        if (!FoundFnOnPage && (Page > 0)) {
            break;
        }
    }

    if (!Ctx->F01.Present || (!Ctx->F12.Present && !Ctx->F11.Present)) {
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    return STATUS_SUCCESS;
}

typedef struct _SYNA_F12_REG_DESC {
    UCHAR   Reg;
    UCHAR   RegOffset;
    USHORT  RegSize;
    USHORT  Subpackets;
} SYNA_F12_REG_DESC;

/*
 * Parse an RMI4 F12 register descriptor block starting at QueryBase + {1,4,7}:
 *   +0: size of presence register (1 byte)
 *   +1: struct_size (1 or 3 bytes) + register presence bitmask
 *   +2: per-present-register (reg_size, subpacket mask...) descriptors
 */
static
NTSTATUS
SynaReadF12Descriptor(
    _In_ PSYNA_DEVICE_CONTEXT Ctx,
    _In_ UINT8 Page,
    _In_ UCHAR DescQueryBase,
    _Out_writes_(MaxEntries) SYNA_F12_REG_DESC *Entries,
    _In_ ULONG MaxEntries,
    _Out_ PULONG EntryCount
    )
{
    UCHAR     SizePresence = 0;
    UCHAR     Pres[32];
    UCHAR     StructBuf[256];
    USHORT    StructSize;
    USHORT    ReadLen;
    ULONG     PresOffset;
    ULONG     Off = 0;
    UCHAR     RegOffset = 0;
    ULONG     OutCount = 0;
    ULONG     i;
    UCHAR     b;
    NTSTATUS  status;

    *EntryCount = 0;

    status = SynaReadOnPage(Ctx, Page, DescQueryBase, &SizePresence, 1);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (SizePresence < 2U || SizePresence > sizeof(Pres)) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }

    RtlZeroMemory(Pres, sizeof(Pres));
    status = SynaReadOnPage(Ctx, Page, (UCHAR)(DescQueryBase + 1U), Pres, SizePresence);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (Pres[0] == 0U) {
        if (SizePresence < 3U) {
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        StructSize = (USHORT)(Pres[1] | ((USHORT)Pres[2] << 8));
        PresOffset = 3U;
    } else {
        StructSize = Pres[0];
        PresOffset = 1U;
    }

    if (StructSize == 0U) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    ReadLen = (StructSize <= sizeof(StructBuf)) ? StructSize : (USHORT)sizeof(StructBuf);

    RtlZeroMemory(StructBuf, sizeof(StructBuf));
    status = SynaReadOnPage(Ctx, Page, (UCHAR)(DescQueryBase + 2U), StructBuf, ReadLen);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    for (i = PresOffset; i < SizePresence && Off < ReadLen; i++) {
        for (b = 0; b < 8U && Off < ReadLen; b++) {
            ULONG   RegNum;
            USHORT  RegSize;
            USHORT  Subpackets = 0;
            UCHAR   Cont;
            UCHAR   s;

            if (((Pres[i] >> b) & 1U) == 0U) {
                continue;
            }

            RegNum = ((i - PresOffset) * 8U) + b;
            RegSize = StructBuf[Off++];
            if (RegSize == 0U) {
                if (Off + 2U > ReadLen) {
                    Off = ReadLen;
                    break;
                }
                RegSize = (USHORT)(StructBuf[Off] | ((USHORT)StructBuf[Off + 1U] << 8));
                Off += 2U;
                if (RegSize == 0U) {
                    if (Off + 4U > ReadLen) {
                        Off = ReadLen;
                        break;
                    }
                    Off += 4U;
                }
            }

            do {
                if (Off >= ReadLen) {
                    return STATUS_DEVICE_PROTOCOL_ERROR;
                }
                Cont = StructBuf[Off++];
                for (s = 0; s < 7U; s++) {
                    if (((Cont >> s) & 1U) != 0U) {
                        Subpackets++;
                    }
                }
            } while ((Cont & 0x80U) != 0U);

            if (RegSize != 0U) {
                if (RegNum < 256U && OutCount < MaxEntries) {
                    Entries[OutCount].Reg        = (UCHAR)RegNum;
                    Entries[OutCount].RegOffset  = RegOffset;
                    Entries[OutCount].RegSize    = RegSize;
                    Entries[OutCount].Subpackets = Subpackets;
                    OutCount++;
                }
                RegOffset++;
            }
        }
    }

    *EntryCount = OutCount;
    return STATUS_SUCCESS;
}

static
const SYNA_F12_REG_DESC *
SynaFindF12Reg(
    _In_reads_(Count) const SYNA_F12_REG_DESC *Entries,
    _In_ ULONG Count,
    _In_ UCHAR Reg
    )
{
    ULONG i;

    for (i = 0; i < Count; i++) {
        if (Entries[i].Reg == Reg) {
            return &Entries[i];
        }
    }
    return NULL;
}

/*
 * Configure the controller: check that it is a Synaptics part, take it out
 * of its low power mode, enable the 2D sensor IRQ in F01, and read the sensor
 * range and report descriptor layout.
 */
static
NTSTATUS
SynaConfigureController(
    _In_ PSYNA_DEVICE_CONTEXT Ctx
    )
{
    const RMI4_FUNCTION_INFO *Sensor;
    UCHAR     F01Query[21];
    UCHAR     Ctrl0 = 0;
    UCHAR     IrqVal = 0;
    NTSTATUS  status;

    RtlZeroMemory(F01Query, sizeof(F01Query));
    status = SynaReadOnPage(Ctx, Ctx->F01.Page, Ctx->F01.QueryBase,
                            F01Query, sizeof(F01Query));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (F01Query[0] != RMI4_VENDOR_SYNAPTICS) {
        SYNA_LOG("unexpected RMI4 manufacturer 0x%02x", F01Query[0]);
        return STATUS_NOT_SUPPORTED;
    }

    /* Reporting on, and no sleep. */
    status = SynaReadOnPage(Ctx, Ctx->F01.Page, Ctx->F01.CtrlBase, &Ctrl0, 1);
    if (NT_SUCCESS(status)) {
        Ctrl0 |= RMI4_F01_CTRL_CONFIGURED | RMI4_F01_CTRL_NOSLEEP;
        Ctrl0 &= ~0x03U;
        (void)SynaWriteOnPage(Ctx, Ctx->F01.Page, Ctx->F01.CtrlBase, &Ctrl0, 1);
    }

    Sensor = Ctx->F12.Present ? &Ctx->F12 : &Ctx->F11;

    /* Ensure F01 latches interrupts for the 2D sensor and clear stale status. */
    if (Sensor->IrqMask != 0U) {
        status = SynaReadOnPage(Ctx, Ctx->F01.Page,
                                (UCHAR)(Ctx->F01.CtrlBase + 1U + Sensor->IrqRegOffset),
                                &IrqVal, 1);
        if (NT_SUCCESS(status) && (IrqVal & Sensor->IrqMask) != Sensor->IrqMask) {
            IrqVal |= Sensor->IrqMask;
            (void)SynaWriteOnPage(Ctx, Ctx->F01.Page,
                                   (UCHAR)(Ctx->F01.CtrlBase + 1U + Sensor->IrqRegOffset),
                                   &IrqVal, 1);
        }
        (void)SynaReadOnPage(Ctx, Ctx->F01.Page,
                              (UCHAR)(Ctx->F01.DataBase + 1U + Sensor->IrqRegOffset),
                              &IrqVal, 1);
    }

    if (Ctx->F12.Present) {
        UCHAR                    Query0 = 0;
        SYNA_F12_REG_DESC        CtrlDescs[32];
        SYNA_F12_REG_DESC        DataDescs[32];
        ULONG                    CtrlCount = 0;
        ULONG                    DataCount = 0;
        const SYNA_F12_REG_DESC *Ctrl8;
        const SYNA_F12_REG_DESC *Ctrl23;
        const SYNA_F12_REG_DESC *Ctrl28;
        const SYNA_F12_REG_DESC *Data1;
        UCHAR                    Ctrl8Buf[14];
        USHORT                   Ctrl8ReadLen;
        UCHAR                    ObjEnable = 0;
        UINT8                    CandFingers;
        USHORT                   PerFinger;
        USHORT                   Slots;

        status = SynaReadOnPage(Ctx, Ctx->F12.Page, Ctx->F12.QueryBase, &Query0, 1);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if ((Query0 & 0x01U) == 0U) {
            SYNA_LOG("F12 without register descriptors is unsupported%s", "");
            return STATUS_NOT_SUPPORTED;
        }

        status = SynaReadF12Descriptor(Ctx, Ctx->F12.Page,
                                       (UCHAR)(Ctx->F12.QueryBase + 4U),
                                       CtrlDescs, ARRAYSIZE(CtrlDescs), &CtrlCount);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        status = SynaReadF12Descriptor(Ctx, Ctx->F12.Page,
                                       (UCHAR)(Ctx->F12.QueryBase + 7U),
                                       DataDescs, ARRAYSIZE(DataDescs), &DataCount);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        Ctrl8  = SynaFindF12Reg(CtrlDescs, CtrlCount, 8);
        Ctrl23 = SynaFindF12Reg(CtrlDescs, CtrlCount, 23);
        Ctrl28 = SynaFindF12Reg(CtrlDescs, CtrlCount, 28);
        Data1  = SynaFindF12Reg(DataDescs, DataCount, 1);
        if (Ctrl8 == NULL || Ctrl8->RegSize < 4U || Data1 == NULL) {
            SYNA_LOG("F12 missing Ctrl8 or Data1 descriptor%s", "");
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }

        Ctx->F12Cfg.Ctrl8Offset  = Ctrl8->RegOffset;
        Ctx->F12Cfg.Ctrl23Offset = (Ctrl23 != NULL) ? Ctrl23->RegOffset : 0U;
        Ctx->F12Cfg.Ctrl28Offset = (Ctrl28 != NULL) ? Ctrl28->RegOffset : 0U;
        Ctx->Data1Offset         = Data1->RegOffset;
        Ctx->Data1Size           = Data1->RegSize;
        Ctx->DataBase            = Ctx->F12.DataBase;

        RtlZeroMemory(Ctrl8Buf, sizeof(Ctrl8Buf));
        Ctrl8ReadLen = (Ctrl8->RegSize <= sizeof(Ctrl8Buf))
                       ? Ctrl8->RegSize : (USHORT)sizeof(Ctrl8Buf);
        status = SynaReadOnPage(Ctx, Ctx->F12.Page,
                                (UCHAR)(Ctx->F12.CtrlBase + Ctx->F12Cfg.Ctrl8Offset),
                                Ctrl8Buf, Ctrl8ReadLen);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        Ctx->SensorMaxX = (UINT16)(Ctrl8Buf[0] | ((UINT16)Ctrl8Buf[1] << 8));
        Ctx->SensorMaxY = (UINT16)(Ctrl8Buf[2] | ((UINT16)Ctrl8Buf[3] << 8));

        /* Ctrl23 holds object-type enable bits (bit 0 = finger); keep finger enabled. */
        if (Ctrl23 != NULL && Ctrl23->RegSize > 0U) {
            status = SynaReadOnPage(Ctx, Ctx->F12.Page,
                                    (UCHAR)(Ctx->F12.CtrlBase + Ctx->F12Cfg.Ctrl23Offset),
                                    &ObjEnable, 1);
            if (NT_SUCCESS(status) && (ObjEnable & 0x01U) == 0U) {
                ObjEnable |= 0x01U;
                (void)SynaWriteOnPage(Ctx, Ctx->F12.Page,
                                       (UCHAR)(Ctx->F12.CtrlBase + Ctx->F12Cfg.Ctrl23Offset),
                                       &ObjEnable, 1);
            }
        }

        /* Ctrl28 holds reported Data1 subpackets (Type, X, Y, Z, WX, WY); not Ctrl23. */
        Ctx->ReportEnable = 0U;
        if (Ctrl28 != NULL && Ctrl28->RegSize > 0U) {
            status = SynaReadOnPage(Ctx, Ctx->F12.Page,
                                    (UCHAR)(Ctx->F12.CtrlBase + Ctx->F12Cfg.Ctrl28Offset),
                                    &Ctx->ReportEnable, 1);
            if (!NT_SUCCESS(status)) {
                return status;
            }
        }

        CandFingers = (Data1->Subpackets > 0U && Data1->Subpackets <= SYNA_MAX_FINGERS)
                      ? (UINT8)Data1->Subpackets : SYNA_MAX_FINGERS;

        if ((Ctx->ReportEnable & RMI4_F12_RPT_MIN_XY) != RMI4_F12_RPT_MIN_XY) {
            USHORT DefaultSlots = (CandFingers != 0U) ? CandFingers : SYNA_MAX_FINGERS;

            if ((Data1->RegSize % SYNA_MAX_FINGERS) == 0U &&
                (Data1->RegSize / SYNA_MAX_FINGERS) >= 5U &&
                (Data1->RegSize / SYNA_MAX_FINGERS) <= 8U &&
                DefaultSlots == (Data1->RegSize / SYNA_MAX_FINGERS))
            {
                DefaultSlots = SYNA_MAX_FINGERS;
            }

            PerFinger = (USHORT)(Data1->RegSize / DefaultSlots);
            switch (PerFinger) {
            case 5:
                Ctx->ReportEnable = RMI4_F12_RPT_MIN_XY;
                break;
            case 6:
                Ctx->ReportEnable = RMI4_F12_RPT_MIN_XY | RMI4_F12_RPT_Z;
                break;
            case 7:
                Ctx->ReportEnable = RMI4_F12_RPT_MIN_XY | RMI4_F12_RPT_Z |
                                    RMI4_F12_RPT_WX;
                break;
            default:
                Ctx->ReportEnable = RMI4_F12_RPT_MIN_XY | RMI4_F12_RPT_Z |
                                    RMI4_F12_RPT_WX | RMI4_F12_RPT_WY;
                break;
            }
        }

        Ctx->FingerStride = Rmi4ComputeF12FingerStride(Ctx->ReportEnable);
        if (Ctx->FingerStride >= 5U && Data1->RegSize >= Ctx->FingerStride &&
            (Data1->RegSize % Ctx->FingerStride) == 0U)
        {
            Slots = (USHORT)(Data1->RegSize / Ctx->FingerStride);
            Ctx->MaxFingers = (Slots > 0U && Slots <= SYNA_MAX_FINGERS)
                              ? (UINT8)Slots : SYNA_MAX_FINGERS;
        } else {
            Ctx->MaxFingers = CandFingers;
        }
    } else {
        UCHAR  Query1 = 0;
        UCHAR  Ctrl6To9[4];

        status = SynaReadOnPage(Ctx, Ctx->F11.Page,
                                (UCHAR)(Ctx->F11.QueryBase + 1U),
                                &Query1, 1);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        Ctx->MaxFingers = ((Query1 & 0x07U) == 5U)
                          ? 10U : (UINT8)((Query1 & 0x07U) + 1U);
        if (Ctx->MaxFingers == 0 || Ctx->MaxFingers > SYNA_MAX_FINGERS) {
            Ctx->MaxFingers = SYNA_MAX_FINGERS;
        }

        RtlZeroMemory(Ctrl6To9, sizeof(Ctrl6To9));
        status = SynaReadOnPage(Ctx, Ctx->F11.Page,
                                (UCHAR)(Ctx->F11.CtrlBase + 6U),
                                Ctrl6To9, sizeof(Ctrl6To9));
        if (!NT_SUCCESS(status)) {
            return status;
        }

        Ctx->SensorMaxX = (UINT16)(Ctrl6To9[0] | ((UINT16)(Ctrl6To9[1] & 0x0FU) << 8));
        Ctx->SensorMaxY = (UINT16)(Ctrl6To9[2] | ((UINT16)(Ctrl6To9[3] & 0x0FU) << 8));
        Ctx->DataBase   = Ctx->F11.DataBase;
    }

    return STATUS_SUCCESS;
}

/*
 * Map a raw sensor position onto the native 1080x1920 portrait HID desktop
 * (0..1079 x 0..1919), optionally applying an explicit registry override
 * RotationDegrees (0/90/180/270, default 0).
 */
static
VOID
SynaMapPoint(
    _In_ PSYNA_DEVICE_CONTEXT Ctx,
    _In_ UINT16 RawX,
    _In_ UINT16 RawY,
    _Out_ USHORT *OutX,
    _Out_ USHORT *OutY
    )
{
    UINT32  DenX = (Ctx->SensorMaxX != 0) ? (UINT32)Ctx->SensorMaxX : (UINT32)SYNA_LOGICAL_MAX_X;
    UINT32  DenY = (Ctx->SensorMaxY != 0) ? (UINT32)Ctx->SensorMaxY : (UINT32)SYNA_LOGICAL_MAX_Y;
    UINT32  NormX;
    UINT32  NormY;

    if (RawX > DenX) {
        RawX = (UINT16)DenX;
    }
    if (RawY > DenY) {
        RawY = (UINT16)DenY;
    }

    switch (Ctx->RotationDegrees) {
    case 90:
        NormX = (((DenY - RawY) * SYNA_LOGICAL_MAX_X) + (DenY / 2U)) / DenY;
        NormY = ((RawX * SYNA_LOGICAL_MAX_Y) + (DenX / 2U)) / DenX;
        break;
    case 180:
        NormX = (((DenX - RawX) * SYNA_LOGICAL_MAX_X) + (DenX / 2U)) / DenX;
        NormY = (((DenY - RawY) * SYNA_LOGICAL_MAX_Y) + (DenY / 2U)) / DenY;
        break;
    case 270:
        NormX = ((RawY * SYNA_LOGICAL_MAX_X) + (DenY / 2U)) / DenY;
        NormY = (((DenX - RawX) * SYNA_LOGICAL_MAX_Y) + (DenX / 2U)) / DenX;
        break;
    default:
        NormX = ((RawX * SYNA_LOGICAL_MAX_X) + (DenX / 2U)) / DenX;
        NormY = ((RawY * SYNA_LOGICAL_MAX_Y) + (DenY / 2U)) / DenY;
        break;
    }

    if (NormX > SYNA_LOGICAL_MAX_X) {
        NormX = SYNA_LOGICAL_MAX_X;
    }
    if (NormY > SYNA_LOGICAL_MAX_Y) {
        NormY = SYNA_LOGICAL_MAX_Y;
    }

    *OutX = (USHORT)NormX;
    *OutY = (USHORT)NormY;
}

/* ------------------------------------------------------------ servicing */

/*
 * Read one frame if the controller has a pending 2D sensor interrupt (or clear
 * state).  Returns TRUE if a HID report was generated.  Lock held.
 */
static
BOOLEAN
SynaServiceLocked(
    _In_ PSYNA_DEVICE_CONTEXT Ctx
    )
{
    const RMI4_FUNCTION_INFO *Sensor;
    RMI4_FINGER  Fingers[SYNA_MAX_FINGERS];
    SYNA_POINT   Now[SYNA_MAX_FINGERS];
    UCHAR        DevAndIrq[2];
    UCHAR        DevStatus = 0;
    UCHAR        IrqStatus = 0;
    BOOLEAN      HaveIrq;
    ULONG        Count = 0;
    ULONG        i;
    NTSTATUS     status;

    RtlZeroMemory(Fingers, sizeof(Fingers));
    RtlZeroMemory(Now, sizeof(Now));

    Sensor = Ctx->F12.Present ? &Ctx->F12 : &Ctx->F11;

    /*
     * Read F01 Device Status and Interrupt Status; re-configure automatically
     * if a panel/TDDI reset cleared RMI4 configuration.
     */
    if (Sensor->IrqRegOffset == 0U) {
        RtlZeroMemory(DevAndIrq, sizeof(DevAndIrq));
        status = SynaReadOnPage(Ctx, Ctx->F01.Page,
                                Ctx->F01.DataBase,
                                DevAndIrq, sizeof(DevAndIrq));
        DevStatus = DevAndIrq[0];
        IrqStatus = DevAndIrq[1];
    } else {
        status = SynaReadOnPage(Ctx, Ctx->F01.Page,
                                Ctx->F01.DataBase,
                                &DevStatus, 1);
        if (NT_SUCCESS(status)) {
            status = SynaReadOnPage(Ctx, Ctx->F01.Page,
                                    (UCHAR)(Ctx->F01.DataBase + 1U + Sensor->IrqRegOffset),
                                    &IrqStatus, 1);
        }
    }

    if (!NT_SUCCESS(status)) {
        if (Ctx->ReadErrors++ < 10) {
            SYNA_LOG("F01 status read failed 0x%08X", status);
        }
        return FALSE;
    }

    if (Ctx->ReconfigCooldown > 0U) {
        Ctx->ReconfigCooldown--;
    }

    if ((DevStatus & RMI4_F01_STATUS_UNCONFIGURED) != 0U && DevStatus != 0xFFU) {
        if (Ctx->DownCount > 0U) {
            SynaReportFrame(Ctx, NULL, 0);
        }
        if (Ctx->ReconfigCooldown == 0U) {
            Ctx->ReconfigCooldown = 50U;
            Ctx->CurrentPage = 0xFFU;
            (void)SynaConfigureController(Ctx);
        }
        return FALSE;
    }

    HaveIrq = (Sensor->IrqMask == 0U) || ((IrqStatus & Sensor->IrqMask) != 0U);
    if (!HaveIrq && Ctx->DownCount == 0U && ((++Ctx->IdlePolls % 20U) != 0U)) {
        return FALSE;
    }
    Ctx->IdlePolls = 0U;

    if (Ctx->F12.Present) {
        UCHAR   Data[SYNA_MAX_FINGERS * 16];
        USHORT  NeedLen;
        USHORT  ReadLen;

        RtlZeroMemory(Data, sizeof(Data));
        NeedLen = (USHORT)Ctx->MaxFingers * (USHORT)Ctx->FingerStride;
        if (Ctx->Data1Size > 0U && Ctx->Data1Size < NeedLen) {
            ReadLen = Ctx->Data1Size;
        } else if (NeedLen >= 5U) {
            ReadLen = NeedLen;
        } else {
            ReadLen = (Ctx->Data1Size > 0U) ? Ctx->Data1Size : (USHORT)sizeof(Data);
        }
        if (ReadLen > sizeof(Data)) {
            ReadLen = (USHORT)sizeof(Data);
        }
        status = SynaReadOnPage(Ctx, Ctx->F12.Page,
                                (UCHAR)(Ctx->DataBase + Ctx->Data1Offset),
                                Data, ReadLen);
        if (!NT_SUCCESS(status)) {
            if (Ctx->ReadErrors++ < 10) {
                SYNA_LOG("F12 data read failed 0x%08X", status);
            }
            return FALSE;
        }

        (void)Rmi4ParseF12FingerPacketEx(Data, Ctx->MaxFingers,
                                         Ctx->FingerStride,
                                         Ctx->ReportEnable, Fingers);
    } else {
        UCHAR  Data[4 + (SYNA_MAX_FINGERS * 5)];
        ULONG  ReadLen;

        RtlZeroMemory(Data, sizeof(Data));
        ReadLen = ((Ctx->MaxFingers + 3U) / 4U) + (Ctx->MaxFingers * 5U);
        if (ReadLen > sizeof(Data)) {
            ReadLen = sizeof(Data);
        }
        status = SynaReadOnPage(Ctx, Ctx->F11.Page,
                                Ctx->DataBase,
                                Data, ReadLen);
        if (!NT_SUCCESS(status)) {
            if (Ctx->ReadErrors++ < 10) {
                SYNA_LOG("F11 data read failed 0x%08X", status);
            }
            return FALSE;
        }

        (void)Rmi4ParseF11FingerDataEx(Data, ReadLen, Ctx->MaxFingers,
                                       Fingers);
    }

    Count = 0;
    for (i = 0; i < Ctx->MaxFingers && i < SYNA_MAX_FINGERS; i++) {
        if (!Fingers[i].Present) {
            continue;
        }
        Now[Count].Id = (UCHAR)i;
        SynaMapPoint(Ctx, Fingers[i].X, Fingers[i].Y,
                     &Now[Count].X, &Now[Count].Y);
        Count++;
    }

    /* Emit release frames whenever contacts were previously down. */
    if (Count == 0 && Ctx->DownCount == 0) {
        return FALSE;
    }

    SynaReportFrame(Ctx, Now, Count);
    return TRUE;
}

VOID
SynaEvtTimer(
    _In_ WDFTIMER Timer
    )
{
    PSYNA_DEVICE_CONTEXT Ctx = SynaGetContext(WdfTimerGetParentObject(Timer));

    WdfWaitLockAcquire(Ctx->Lock, NULL);
    if (Ctx->Running) {
        (void)SynaServiceLocked(Ctx);
    }
    WdfWaitLockRelease(Ctx->Lock);

    if (Ctx->Running) {
        WdfTimerStart(Ctx->Timer, WDF_REL_TIMEOUT_IN_MS(SYNA_POLL_MS));
    }
}

/* ------------------------------------------------------------------ PnP */

NTSTATUS
SynaEvtPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PSYNA_DEVICE_CONTEXT      Ctx = SynaGetContext(Device);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR trans;
    WDF_OBJECT_ATTRIBUTES     attr;
    WDF_IO_TARGET_OPEN_PARAMS open;
    WCHAR                     pathBuffer[RESOURCE_HUB_PATH_SIZE];
    UNICODE_STRING            path;
    ULONG                     count, i;
    NTSTATUS                  status;

    UNREFERENCED_PARAMETER(ResourcesRaw);

    Ctx->HaveSpb = FALSE;

    count = WdfCmResourceListGetCount(ResourcesTranslated);
    for (i = 0; i < count; i++) {
        trans = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (trans == NULL) {
            continue;
        }

        if (trans->Type == CmResourceTypeConnection &&
            trans->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_SERIAL &&
            trans->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_SERIAL_I2C &&
            !Ctx->HaveSpb)
        {
            Ctx->SpbConnectionId.LowPart = trans->u.Connection.IdLowPart;
            Ctx->SpbConnectionId.HighPart = trans->u.Connection.IdHighPart;
            Ctx->HaveSpb = TRUE;
        }
    }

    if (!Ctx->HaveSpb) {
        SYNA_LOG("no I2cSerialBus resource in _CRS%s", "");
        return STATUS_NOT_FOUND;
    }

    path.Buffer        = pathBuffer;
    path.MaximumLength = sizeof(pathBuffer);
    path.Length        = 0;

    status = RESOURCE_HUB_CREATE_PATH_FROM_ID(&path,
                                              Ctx->SpbConnectionId.LowPart,
                                              Ctx->SpbConnectionId.HighPart);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = Device;
    status = WdfIoTargetCreate(Device, &attr, &Ctx->SpbTarget);
    if (!NT_SUCCESS(status)) {
        SYNA_LOG("WdfIoTargetCreate failed 0x%08X", status);
        return status;
    }

    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&open, &path,
                                                GENERIC_READ | GENERIC_WRITE);
    status = WdfIoTargetOpen(Ctx->SpbTarget, &open);
    if (!NT_SUCCESS(status)) {
        SYNA_LOG("opening the I2C connection failed 0x%08X", status);
        WdfObjectDelete(Ctx->SpbTarget);
        Ctx->SpbTarget = NULL;
        return status;
    }

    Ctx->CurrentPage = 0xFFU;

    status = SynaDiscoverFunctions(Ctx);
    if (!NT_SUCCESS(status)) {
        SYNA_LOG("no Synaptics RMI4 controller answered (0x%08X)", status);
        goto Fail;
    }

    status = SynaConfigureController(Ctx);
    if (!NT_SUCCESS(status)) {
        SYNA_LOG("RMI4 configuration failed 0x%08X", status);
        goto Fail;
    }

    Ctx->RotationDegrees = 0;
    {
        WDFKEY  RegKey;

        if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE,
                                                KEY_READ, WDF_NO_OBJECT_ATTRIBUTES,
                                                &RegKey)))
        {
            UNICODE_STRING RotName;

            RtlInitUnicodeString(&RotName, L"RotationDegrees");
            (void)WdfRegistryQueryULong(RegKey, &RotName, &Ctx->RotationDegrees);
            WdfRegistryClose(RegKey);
        }
    }

    SYNA_LOG("Synaptics RMI4, FN=0x%02x, sensor %ux%u, %u fingers, stride %u, d1+%u(%u), rot %lu",
             Ctx->F12.Present ? RMI4_FN_12_2D_SENSOR : RMI4_FN_11_2D_SENSOR,
             Ctx->SensorMaxX, Ctx->SensorMaxY,
             Ctx->MaxFingers, Ctx->FingerStride,
             Ctx->Data1Offset, Ctx->Data1Size, Ctx->RotationDegrees);

    if (!Ctx->VhfStarted) {
        status = VhfStart(Ctx->Vhf);
        if (!NT_SUCCESS(status)) {
            SYNA_LOG("VhfStart failed 0x%08X", status);
            goto Fail;
        }
        Ctx->VhfStarted = TRUE;
    }

    return STATUS_SUCCESS;

Fail:
    WdfIoTargetClose(Ctx->SpbTarget);
    WdfObjectDelete(Ctx->SpbTarget);
    Ctx->SpbTarget = NULL;
    return status;
}

NTSTATUS
SynaEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PSYNA_DEVICE_CONTEXT Ctx = SynaGetContext(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (Ctx->SpbTarget != NULL) {
        WdfIoTargetClose(Ctx->SpbTarget);
        WdfObjectDelete(Ctx->SpbTarget);
        Ctx->SpbTarget = NULL;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
SynaEvtD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState
    )
{
    PSYNA_DEVICE_CONTEXT Ctx = SynaGetContext(Device);

    UNREFERENCED_PARAMETER(PreviousState);

    WdfWaitLockAcquire(Ctx->Lock, NULL);
    Ctx->CurrentPage      = 0xFFU;
    Ctx->DownCount        = 0;
    Ctx->ReadErrors       = 0;
    Ctx->IdlePolls        = 0;
    Ctx->ReconfigCooldown = 0;
    if (PreviousState != WdfPowerDeviceD3Final) {
        (void)SynaConfigureController(Ctx);
    }
    Ctx->Running     = TRUE;
    WdfWaitLockRelease(Ctx->Lock);

    WdfTimerStart(Ctx->Timer, WDF_REL_TIMEOUT_IN_MS(SYNA_POLL_MS));
    return STATUS_SUCCESS;
}

NTSTATUS
SynaEvtD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState
    )
{
    PSYNA_DEVICE_CONTEXT Ctx = SynaGetContext(Device);

    UNREFERENCED_PARAMETER(TargetState);

    WdfWaitLockAcquire(Ctx->Lock, NULL);
    Ctx->Running = FALSE;
    /* Lift whatever is down, so that no touch outlives the device. */
    SynaReportFrame(Ctx, NULL, 0);
    WdfWaitLockRelease(Ctx->Lock);

    WdfTimerStop(Ctx->Timer, TRUE);
    return STATUS_SUCCESS;
}

VOID
SynaEvtDeviceCleanup(
    _In_ WDFOBJECT Object
    )
{
    PSYNA_DEVICE_CONTEXT Ctx = SynaGetContext((WDFDEVICE)Object);

    if (Ctx->Vhf != NULL) {
        VhfDelete(Ctx->Vhf, TRUE);
        Ctx->Vhf = NULL;
    }
}

NTSTATUS
SynaEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES       attr;
    WDF_TIMER_CONFIG            tcfg;
    WDFDEVICE                  device;
    PSYNA_DEVICE_CONTEXT       Ctx;
    VHF_CONFIG                 vcfg;
    NTSTATUS                   status;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = SynaEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = SynaEvtReleaseHardware;
    pnp.EvtDeviceD0Entry         = SynaEvtD0Entry;
    pnp.EvtDeviceD0Exit          = SynaEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, SYNA_DEVICE_CONTEXT);
    attr.EvtCleanupCallback = SynaEvtDeviceCleanup;
    status = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(status)) {
        SYNA_LOG("WdfDeviceCreate failed 0x%08X", status);
        return status;
    }

    Ctx = SynaGetContext(device);
    Ctx->Device = device;

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    status = WdfWaitLockCreate(&attr, &Ctx->Lock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_TIMER_CONFIG_INIT(&tcfg, SynaEvtTimer);
    tcfg.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfTimerCreate(&tcfg, &attr, &Ctx->Timer);
    if (!NT_SUCCESS(status)) {
        SYNA_LOG("WdfTimerCreate failed 0x%08X", status);
        return status;
    }

    /* Created now, started once the controller has answered. */
    VHF_CONFIG_INIT(&vcfg, WdfDeviceWdmGetDeviceObject(device),
                    SynaReportDescriptorLength, SynaReportDescriptor);
    vcfg.VhfClientContext = Ctx;
    vcfg.EvtVhfAsyncOperationGetFeature = SynaEvtVhfGetFeature;
    status = VhfCreate(&vcfg, &Ctx->Vhf);
    if (!NT_SUCCESS(status)) {
        SYNA_LOG("VhfCreate failed 0x%08X (is vhf the lower filter?)", status);
        Ctx->Vhf = NULL;
        return status;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, SynaEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES,
                           &config, WDF_NO_HANDLE);
}
