/*
 * bth5.h - the Realtek H5 three wire transport
 *
 * The Bluetooth radio on the RG Vita Pro is a Realtek 8852B-family device on
 * UART6.  A Realtek UART radio does not speak plain H4: it speaks H5, the
 * three wire transport of the Bluetooth specification, with SLIP framing on
 * top.
 *
 * This file holds the framing itself, with no dependency on the rest of the
 * driver, so that it can be reasoned about (and tested) on its own.  The
 * layout follows the Linux implementation in drivers/bluetooth/hci_h5.c:
 *
 *   SLIP delimiter, then
 *   4 byte header:
 *       header[0]  seq (bits 0-2), ack (bits 3-5), crc (bit 6), reliable (bit 7)
 *       header[1]  packet type (bits 0-3), length low (bits 4-7)
 *       header[2]  length high (bits 0-7)
 *       header[3]  ones complement of the sum of header[0..2]
 *   then the payload, then
 *   2 byte CRC when the link has agreed to use one,
 *   then the closing SLIP delimiter.
 *
 * Every byte between the delimiters is SLIP escaped: 0xc0 becomes 0xdb 0xdc
 * and 0xdb becomes 0xdb 0xdd.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef BTH5_H
#define BTH5_H

#include <ntddk.h>

//
// Packet types.  These are the same numbers the BTHX contract uses for the
// HCI packet type, and the same numbers the H5 header carries.
//
#define BTH5_TYPE_ACK       0x00
#define BTH5_TYPE_COMMAND   0x01
#define BTH5_TYPE_ACLDATA   0x02
#define BTH5_TYPE_SCODATA   0x03
#define BTH5_TYPE_EVENT     0x04
#define BTH5_TYPE_ISODATA   0x05
#define BTH5_TYPE_LINK      0x0F

#define BTH5_HEADER_SIZE    4
#define BTH5_MAX_PAYLOAD    0x0FFF
#define BTH5_CRC_SIZE       2

//
// The largest encoded frame: every byte may need escaping, plus the two
// delimiters.
//
#define BTH5_MAX_ENCODED    ((BTH5_HEADER_SIZE + BTH5_MAX_PAYLOAD + BTH5_CRC_SIZE) * 2 + 2)

//
// SLIP framing.
//
#define BTH5_SLIP_DELIMITER 0xC0
#define BTH5_SLIP_ESC       0xDB
#define BTH5_SLIP_ESC_DELIM 0xDC
#define BTH5_SLIP_ESC_ESC   0xDD

//
// The CRC is the CRC-CCITT of the header and the payload, bit reversed.
//
USHORT
Bth5CrcCcitt(
    _In_ USHORT Seed,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG  Length
    );

USHORT
Bth5BitRev16(
    _In_ USHORT Value
    );

//
// Build one framed packet.  Returns the number of bytes written, or zero
// when the buffer is too small or the arguments do not make sense.
//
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
    );

//
// The decoder.  It is fed one byte at a time and hands back complete
// packets.  A packet is complete when its type is a data type (command,
// event, ACL data), because the link packets are consumed by the transport
// and never reach the Bluetooth stack.
//
typedef enum _BTH5_STATE {
    Bth5StateDelimiter = 0,  // waiting for the opening delimiter
    Bth5StateHeader,         // collecting the four header bytes
    Bth5StatePayload,        // collecting the payload
    Bth5StateCrc             // collecting the two CRC bytes
} BTH5_STATE;

typedef struct _BTH5_DECODER {
    BTH5_STATE   State;
    ULONG        Collected;      // bytes collected in the current packet
    ULONG        PayloadLength;
    BOOLEAN      Escaped;        // the previous byte was a SLIP escape
    BOOLEAN      UseCrc;
    UCHAR        Header[BTH5_HEADER_SIZE];
    UCHAR        Payload[BTH5_MAX_PAYLOAD];
    UCHAR        Crc[BTH5_CRC_SIZE];
    ULONG        ErrorCount;
} BTH5_DECODER, *PBTH5_DECODER;

VOID
Bth5DecoderReset(
    _Inout_ PBTH5_DECODER Decoder
    );

//
// Feed one byte.  When a complete packet has been collected the decoder
// fills in Type, Payload and Length and returns TRUE.  The payload points
// into the decoder and stays valid until the next call.
//
BOOLEAN
Bth5DecoderPush(
    _Inout_ PBTH5_DECODER Decoder,
    _In_     UCHAR         Byte,
    _Out_    UCHAR         *Type,
    _Out_    PUCHAR        *Payload,
    _Out_    ULONG         *Length
    );

#endif /* BTH5_H */
