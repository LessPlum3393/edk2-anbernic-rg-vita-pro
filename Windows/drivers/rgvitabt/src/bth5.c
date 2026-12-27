/*
 * bth5.c - the Realtek H5 three wire transport
 *
 * See bth5.h for the description of the framing and where it comes from.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "bth5.h"

USHORT
Bth5CrcCcitt(
    _In_ USHORT Seed,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG  Length
    )
/*++
Routine Description:

    The CRC the H5 link uses: reflected CRC-CCITT (polynomial 0x8408, LSB
    first, seed 0xffff), matching Linux crc_ccitt(0xffff, ...).  The caller
    applies Bth5BitRev16() and transmits the result big-endian, as in
    drivers/bluetooth/hci_h5.c.

Return Value:

    The running CRC.

--*/
{
    USHORT  Crc = Seed;
    ULONG   i;
    UCHAR   Bit;

    for (i = 0; i < Length; i++) {
        Crc ^= (USHORT) Data[i];
        for (Bit = 0; Bit < 8; Bit++) {
            if (Crc & 0x0001) {
                Crc = (USHORT) ((Crc >> 1) ^ 0x8408);
            } else {
                Crc = (USHORT) (Crc >> 1);
            }
        }
    }

    return Crc;
}


USHORT
Bth5BitRev16(
    _In_ USHORT Value
    )
/*++
Routine Description:

    Reverse the bit order of a 16 bit value.

Return Value:

    The reversed value.

--*/
{
    USHORT  Result = 0;
    int     i;

    for (i = 0; i < 16; i++) {
        Result = (USHORT) ((Result << 1) | ((Value >> i) & 1));
    }

    return Result;
}


VOID
Bth5SlipPut(
    _In_ UCHAR  Byte,
    _Out_writes_bytes_opt_(BufferLength) UCHAR *Buffer,
    _Inout_ PULONG BufferLength
    )
/*++
Routine Description:

    Append one byte to a SLIP encoded buffer, escaping it when needed.

Return Value:

    None.

--*/
{
    if (Byte == BTH5_SLIP_DELIMITER) {
        if (*BufferLength + 2 > BTH5_MAX_ENCODED) {
            return;
        }
        Buffer[(*BufferLength)++] = BTH5_SLIP_ESC;
        Buffer[(*BufferLength)++] = BTH5_SLIP_ESC_DELIM;
    } else if (Byte == BTH5_SLIP_ESC) {
        if (*BufferLength + 2 > BTH5_MAX_ENCODED) {
            return;
        }
        Buffer[(*BufferLength)++] = BTH5_SLIP_ESC;
        Buffer[(*BufferLength)++] = BTH5_SLIP_ESC_ESC;
    } else {
        if (*BufferLength + 1 > BTH5_MAX_ENCODED) {
            return;
        }
        Buffer[(*BufferLength)++] = Byte;
    }
}


ULONG
Bth5Encode(
    _In_ UCHAR                              PacketType,
    _In_reads_bytes_(PayloadLength) const UCHAR *Payload,
    _In_ ULONG                              PayloadLength,
    _In_ BOOLEAN                            UseCrc,
    _In_ UCHAR                              Sequence,
    _In_ UCHAR                              Acknowledge,
    _Out_writes_bytes_(BufferLength) UCHAR  *Buffer,
    _In_ ULONG                              BufferLength
    )
/*++
Routine Description:

    Frame one H5 packet: the header, the payload, the CRC when the link uses
    one, and the SLIP delimiters.

Return Value:

    The number of bytes written to Buffer, or zero when the packet does not
    fit.

--*/
{
    UCHAR   Header[BTH5_HEADER_SIZE];
    USHORT  Crc;
    ULONG   Used = 0;
    ULONG   i;
    BOOLEAN Reliable;
    BOOLEAN CrcUsed;

    if (PayloadLength > BTH5_MAX_PAYLOAD) {
        return 0;
    }

    //
    // Only the command and the ACL data take part in the acknowledgement
    // scheme.  The CRC bit lives in the same byte as the reliable bit, so
    // the CRC belongs to those two kinds of packet alone: a link packet or
    // an acknowledgement carries the CRC bit clear, and therefore carries
    // no CRC bytes either.
    //
    Reliable = ((PacketType == BTH5_TYPE_COMMAND) || (PacketType == BTH5_TYPE_ACLDATA));
    CrcUsed  = Reliable && UseCrc;

    Header[0] = (UCHAR) ((Acknowledge & 0x07) << 3);
    if (Reliable) {
        //
        // Commands and ACL data carry the reliable bit, the sequence number
        // and, when the link has agreed on it, the CRC bit.
        //
        Header[0] |= 0x80;
        if (CrcUsed) {
            Header[0] |= 0x40;
        }
        Header[0] |= (Sequence & 0x07);
    }
    Header[1] = (UCHAR) ((PacketType & 0x0F) | ((PayloadLength & 0x0F) << 4));
    Header[2] = (UCHAR) (PayloadLength >> 4);
    Header[3] = (UCHAR) (~((Header[0] + Header[1] + Header[2]) & 0xFF));

    if (BufferLength < 2) {
        return 0;
    }

    Buffer[Used++] = BTH5_SLIP_DELIMITER;

    for (i = 0; i < BTH5_HEADER_SIZE; i++) {
        Bth5SlipPut(Header[i], Buffer, &Used);
    }

    for (i = 0; i < PayloadLength; i++) {
        Bth5SlipPut(Payload[i], Buffer, &Used);
    }

    if (CrcUsed) {
        Crc = Bth5CrcCcitt(0xFFFF, Header, BTH5_HEADER_SIZE);
        Crc = Bth5CrcCcitt(Crc, Payload, PayloadLength);
        Crc = Bth5BitRev16(Crc);
        Bth5SlipPut((UCHAR) ((Crc >> 8) & 0xFF), Buffer, &Used);
        Bth5SlipPut((UCHAR) (Crc & 0xFF), Buffer, &Used);
    }

    if (Used + 1 > BufferLength) {
        return 0;
    }
    Buffer[Used++] = BTH5_SLIP_DELIMITER;

    return Used;
}


VOID
Bth5DecoderReset(
    _Inout_ PBTH5_DECODER Decoder
    )
/*++
Routine Description:

    Drop whatever the decoder was collecting and start over.

Return Value:

    None.

--*/
{
    Decoder->State         = Bth5StateDelimiter;
    Decoder->Collected     = 0;
    Decoder->PayloadLength = 0;
    Decoder->Escaped       = FALSE;
    Decoder->UseCrc        = FALSE;
    //
    // The header is left alone on purpose: after a packet has been handed
    // back, the caller reads the sequence, the acknowledgement and the
    // reliable bit out of it.
    //
}


BOOLEAN
Bth5DecoderPush(
    _Inout_ PBTH5_DECODER Decoder,
    _In_     UCHAR         Byte,
    _Out_    UCHAR         *Type,
    _Out_    PUCHAR        *Payload,
    _Out_    ULONG         *Length
    )
/*++
Routine Description:

    Feed one received byte to the decoder.

Return Value:

    TRUE when a complete packet has been collected, FALSE otherwise.

--*/
{
    UCHAR   Value;
    USHORT  Crc;

    if (Decoder->State == Bth5StateDelimiter) {
        //
        // Wait for the opening delimiter.  A second delimiter is ignored.
        //
        if (Byte == BTH5_SLIP_DELIMITER) {
            Decoder->State     = Bth5StateHeader;
            Decoder->Collected = 0;
            Decoder->Escaped    = FALSE;
        }
        return FALSE;
    }

    //
    // A delimiter while not in Bth5StateDelimiter either separates back-to-back
    // frames (empty inter-frame 0xC0 right after the previous frame's closing
    // 0xC0) or cuts short a corrupted/truncated frame and simultaneously opens
    // the next frame.  Stay in Bth5StateHeader so the next frame is never lost.
    //
    if (Byte == BTH5_SLIP_DELIMITER) {
        if ((Decoder->State != Bth5StateHeader) || (Decoder->Collected != 0) || Decoder->Escaped) {
            Decoder->ErrorCount++;
        }
        Decoder->State         = Bth5StateHeader;
        Decoder->Collected     = 0;
        Decoder->PayloadLength = 0;
        Decoder->Escaped       = FALSE;
        Decoder->UseCrc        = FALSE;
        return FALSE;
    }

    //
    // Undo the SLIP escaping.
    //
    if (Decoder->Escaped) {
        Decoder->Escaped = FALSE;
        if (Byte == BTH5_SLIP_ESC_DELIM) {
            Value = BTH5_SLIP_DELIMITER;
        } else if (Byte == BTH5_SLIP_ESC_ESC) {
            Value = BTH5_SLIP_ESC;
        } else {
            Decoder->ErrorCount++;
            Bth5DecoderReset(Decoder);
            return FALSE;
        }
    } else if (Byte == BTH5_SLIP_ESC) {
        Decoder->Escaped = TRUE;
        return FALSE;
    } else {
        Value = Byte;
    }

    switch (Decoder->State) {

    case Bth5StateHeader:
        Decoder->Header[Decoder->Collected++] = Value;
        if (Decoder->Collected == BTH5_HEADER_SIZE) {
            if (((Decoder->Header[0] + Decoder->Header[1] +
                  Decoder->Header[2] + Decoder->Header[3]) & 0xFF) != 0xFF) {
                Decoder->ErrorCount++;
                Bth5DecoderReset(Decoder);
                return FALSE;
            }

            Decoder->PayloadLength = (ULONG) ((Decoder->Header[1] >> 4) & 0x0F);
            Decoder->PayloadLength |= ((ULONG) Decoder->Header[2]) << 4;
            Decoder->UseCrc = ((Decoder->Header[0] & 0x40) != 0);

            Decoder->Collected = 0;
            if (Decoder->PayloadLength > 0) {
                Decoder->State = Bth5StatePayload;
            } else if (Decoder->UseCrc) {
                Decoder->State = Bth5StateCrc;
            } else {
                //
                // A packet without a payload is complete as soon as its
                // header is.
                //
                *Type    = (UCHAR) (Decoder->Header[1] & 0x0F);
                *Payload = Decoder->Payload;
                *Length  = 0;
                Bth5DecoderReset(Decoder);
                return TRUE;
            }
        }
        break;

    case Bth5StatePayload:
        Decoder->Payload[Decoder->Collected++] = Value;
        if (Decoder->Collected == Decoder->PayloadLength) {
            if (Decoder->UseCrc) {
                Decoder->Collected = 0;
                Decoder->State = Bth5StateCrc;
            } else {
                *Type    = (UCHAR) (Decoder->Header[1] & 0x0F);
                *Payload = Decoder->Payload;
                *Length  = Decoder->PayloadLength;
                Bth5DecoderReset(Decoder);
                return TRUE;
            }
        }
        break;

    case Bth5StateCrc:
        Decoder->Crc[Decoder->Collected++] = Value;
        if (Decoder->Collected == BTH5_CRC_SIZE) {
            Crc = Bth5CrcCcitt(0xFFFF, Decoder->Header, BTH5_HEADER_SIZE);
            Crc = Bth5CrcCcitt(Crc, Decoder->Payload, Decoder->PayloadLength);
            Crc = Bth5BitRev16(Crc);

            if (Crc != (USHORT) (((Decoder->Crc[0] << 8) | Decoder->Crc[1]))) {
                Decoder->ErrorCount++;
                Bth5DecoderReset(Decoder);
                return FALSE;
            }

            *Type    = (UCHAR) (Decoder->Header[1] & 0x0F);
            *Payload = Decoder->Payload;
            *Length  = Decoder->PayloadLength;
            Bth5DecoderReset(Decoder);
            return TRUE;
        }
        break;

    default:
        Bth5DecoderReset(Decoder);
        break;
    }

    return FALSE;
}
