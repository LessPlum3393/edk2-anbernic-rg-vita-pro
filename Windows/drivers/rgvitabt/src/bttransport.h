/*
 * bttransport.h - the Bluetooth transport of the RG Vita Pro
 *
 * The transport owns the wire to the radio: the RK3576 UART6, the Realtek
 * H5 three wire framing on top of it, and the pump that moves bytes in both
 * directions.
 *
 * The pump is a thread rather than a chain of WDF requests, because the
 * radio needs a command to be written out and its answer to be picked up
 * from the same byte stream, and because the firmware download has to
 * exchange hundreds of commands before the Bluetooth stack is allowed to
 * take over.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef BTTRANSPORT_H
#define BTTRANSPORT_H

#include <ntddk.h>
#include <wdf.h>

#include "bth5.h"
#include "btuart.h"

//
// The number of packets the radio may have in flight towards us.  The host
// only ever has one packet of its own in flight, which keeps the
// retransmission bookkeeping small.
//
#define BTH5_TX_WINDOW       4

//
// The speed of the line to the radio.  The Linux driver brings the radio up
// at 115200 baud with even parity, and so does this one.  The radio can be
// told to use another speed with a vendor command whose parameters are
// Realtek encoded, and guessing them would risk the link, so the line stays
// where the Linux driver puts it.  The firmware download is slower for it.
//
#define BTTRANSPORT_BAUD_RATE    115200

//
// How long a command may take to be answered.
//
#define BTH5_COMMAND_TIMEOUT_MS 2000

//
// The state of the H5 link.
//
typedef enum _BT_LINK_STATE {
    BtLinkUninitialized = 0,  // no sync yet
    BtLinkInitialized,        // synced, waiting for the configuration
    BtLinkActive              // the link is up, HCI packets can travel
} BT_LINK_STATE;

typedef struct _BT_TRANSPORT BT_TRANSPORT, *PBT_TRANSPORT;

//
// The transport calls this for every HCI packet the radio sends that is not
// a link packet.  Payload points into the transport and is only valid for
// the duration of the call.
//
typedef VOID (*BT_TRANSPORT_PACKET_CALLBACK)(
    _In_ PBT_TRANSPORT                Transport,
    _In_ UCHAR                        PacketType,
    _In_reads_bytes_(Length) PUCHAR   Payload,
    _In_ ULONG                        Length,
    _In_opt_ PVOID                    Context
    );

//
// One packet waiting to go out, or waiting to be acknowledged.  The raw
// payload is kept (not a pre-encoded H5 frame) so that TX and retransmit
// always carry the latest Rx-acknowledge number and CRC mode.
//
typedef struct _BT_FRAME {
    LIST_ENTRY   Entry;
    PUCHAR       Payload;    // raw payload (NULL when Length == 0)
    ULONG        Length;
    UCHAR        PacketType;
    BOOLEAN      Reliable;
    UCHAR        Sequence;   // the sequence number it carries
} BT_FRAME, *PBT_FRAME;

struct _BT_TRANSPORT {
    PBT_UART      Uart;
    WDFDEVICE     Device;

    BTH5_DECODER  Decoder;
    UCHAR         TxEncodeBuf[BTH5_MAX_ENCODED];

    //
    // The transmit queue and the one packet that is waiting for its
    // acknowledgement.  Lock order: TxLock, then StateLock.
    //
    KSPIN_LOCK    TxLock;
    LIST_ENTRY    TxQueue;
    BT_FRAME     *Unacked;
    ULONG64       UnackedDeadline;   // interrupt time, in 100 ns units

    //
    // The link state.
    //
    KSPIN_LOCK    StateLock;
    BT_LINK_STATE LinkState;
    BOOLEAN       UseCrc;
    UCHAR         TxSequence;      // the sequence number of the next packet we send
    UCHAR         TxAcknowledge;    // the sequence number we expect from the radio
    UCHAR         RxAcknowledge;    // the sequence number the radio has acknowledged
    volatile LONG AckPending;      // the radio sent a reliable packet, answer it
    ULONG64       LastSyncRequest;

    volatile LONG Stopping;

    HANDLE        Thread;
    KEVENT        WakeEvent;
    KEVENT        StopEvent;
    KEVENT        StartedEvent;
    KEVENT        LinkEvent;

    //
    // The command slot.  While the driver initialises the radio it exchanges
    // HCI commands of its own, and the answers come back on the same packet
    // stream the Bluetooth stack will later use.
    //
    KSPIN_LOCK    CommandLock;
    KEVENT        CommandEvent;
    volatile LONG CommandSlotUsed;
    volatile LONG CommandDone;
    USHORT        CommandOpcode;
    PUCHAR        CommandBuffer;
    ULONG         CommandCapacity;
    ULONG         CommandLength;

    BT_TRANSPORT_PACKET_CALLBACK  PacketCallback;
    PVOID                         PacketContext;
};

NTSTATUS
BtTransportCreate(
    _In_ WDFDEVICE        Device,
    _In_ PHYSICAL_ADDRESS Base,
    _In_ ULONG            Span,
    _Out_ PBT_TRANSPORT  *Transport
    );

VOID
BtTransportDelete(
    _In_ PBT_TRANSPORT Transport
    );

//
// Let the framework connect the interrupt the firmware described.
//
NTSTATUS
BtTransportConnectInterrupt(
    _In_ PBT_TRANSPORT                    Transport,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Resource
    );

VOID
BtTransportSetPacketCallback(
    _In_ PBT_TRANSPORT                 Transport,
    _In_ BT_TRANSPORT_PACKET_CALLBACK  Callback,
    _In_opt_ PVOID                     Context
    );

//
// Start the pump.  The link comes up on its own; the caller waits for it
// with BtTransportWaitForLink.
//
NTSTATUS
BtTransportStart(
    _In_ PBT_TRANSPORT Transport
    );

VOID
BtTransportStop(
    _In_ PBT_TRANSPORT Transport
    );

//
// Wait until the H5 link is up, or until the timeout expires.
//
NTSTATUS
BtTransportWaitForLink(
    _In_ PBT_TRANSPORT Transport,
    _In_ ULONG         TimeoutMs
    );

//
// Queue one HCI packet for the radio.  Returns as soon as the packet is
// queued; the pump writes it out.
//
NTSTATUS
BtTransportSend(
    _In_ PBT_TRANSPORT                Transport,
    _In_ UCHAR                        PacketType,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG                        Length
    );

//
// Send an HCI command and wait for its answer.  Only one command may be in
// flight at a time, which is all the firmware download needs.
//
NTSTATUS
BtTransportCommandSync(
    _In_ PBT_TRANSPORT                  Transport,
    _In_ USHORT                        Opcode,
    _In_reads_bytes_opt_(ParamsLength) const UCHAR *Params,
    _In_ UCHAR                         ParamsLength,
    _Out_writes_bytes_opt_(ResponseCapacity) PUCHAR Response,
    _In_ ULONG                         ResponseCapacity,
    _Out_ PULONG                       ResponseLength,
    _In_ ULONG                         TimeoutMs
    );

#endif /* BTTRANSPORT_H */
