/*
 * bttransport.c - the Bluetooth transport of the RG Vita Pro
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

#include "bttransport.h"

#define BTTRANSPORT_POOL_TAG 'pTbT'

//
// The link packets of the H5 protocol.
//
static const UCHAR  Bth5SyncReq[]  = { 0x01, 0x7E };
static const UCHAR  Bth5SyncRsp[]  = { 0x02, 0x7D };
static const UCHAR  Bth5ConfRsp[]  = { 0x04, 0x7B };

//
// How long the radio has to acknowledge a packet before it is sent again.
//
#define BTH5_ACK_TIMEOUT_MS     250

//
// How often the sync request is repeated while the link is down.
//
#define BTH5_SYNC_TIMEOUT_MS    100

static VOID
BtTransportPumpThread(
    _In_ PVOID Context
    );

static VOID
BtTransportPumpTx(
    _In_ PBT_TRANSPORT Transport
    );

static VOID
BtTransportPumpRx(
    _In_ PBT_TRANSPORT Transport
    );

static VOID
BtTransportHandlePacket(
    _In_ PBT_TRANSPORT Transport,
    _In_ UCHAR         PacketType,
    _In_reads_bytes_(Length) PUCHAR Payload,
    _In_ ULONG         Length
    );

static VOID
BtTransportHandleLink(
    _In_ PBT_TRANSPORT Transport,
    _In_reads_bytes_(Length) PUCHAR Payload,
    _In_ ULONG         Length
    );

static VOID
BtTransportFrameFree(
    _In_ PBT_FRAME Frame
    );

//
// The number of interrupt time ticks that are worth a given number of
// milliseconds.  The interrupt time counts in units of 100 nanoseconds.
//
#define BTTRANSPORT_TICKS_PER_MS  10000LL

static LONGLONG
BtTransportTicks(
    _In_ ULONG Milliseconds
    )
{
    return (LONGLONG) Milliseconds * BTTRANSPORT_TICKS_PER_MS;
}


NTSTATUS
BtTransportCreate(
    _In_ WDFDEVICE        Device,
    _In_ PHYSICAL_ADDRESS Base,
    _In_ ULONG            Span,
    _Out_ PBT_TRANSPORT  *Transport
    )
/*++
Routine Description:

    Set up the transport and the UART behind it.

Return Value:

    STATUS_SUCCESS, or the reason the hardware could not be set up.

--*/
{
    PBT_TRANSPORT  Instance;
    NTSTATUS       Status;

    Instance = (PBT_TRANSPORT) ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                               sizeof(BT_TRANSPORT),
                                               BTTRANSPORT_POOL_TAG);
    if (Instance == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Instance, sizeof(BT_TRANSPORT));
    Instance->Device = Device;

    KeInitializeSpinLock(&Instance->TxLock);
    KeInitializeSpinLock(&Instance->StateLock);
    KeInitializeSpinLock(&Instance->CommandLock);
    InitializeListHead(&Instance->TxQueue);

    KeInitializeEvent(&Instance->WakeEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Instance->StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Instance->StartedEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Instance->LinkEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Instance->CommandEvent, NotificationEvent, FALSE);

    Instance->CommandCapacity = 256;
    Instance->CommandBuffer = (PUCHAR) ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                        Instance->CommandCapacity,
                                                        BTTRANSPORT_POOL_TAG);
    if (Instance->CommandBuffer == NULL) {
        ExFreePoolWithTag(Instance, BTTRANSPORT_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Bth5DecoderReset(&Instance->Decoder);

    Status = BtUartCreate(Device, Base, Span, &Instance->Uart);
    if (!NT_SUCCESS(Status)) {
        ExFreePoolWithTag(Instance, BTTRANSPORT_POOL_TAG);
        return Status;
    }

    *Transport = Instance;
    return STATUS_SUCCESS;
}


NTSTATUS
BtTransportConnectInterrupt(
    _In_ PBT_TRANSPORT                    Transport,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Resource
    )
/*++
Routine Description:

    Connect the interrupt of the UART.

Return Value:

    STATUS_SUCCESS, or the reason the interrupt could not be connected.

--*/
{
    return BtUartConnectInterrupt(Transport->Uart, Transport->Device, Resource,
                                  &Transport->WakeEvent);
}


VOID
BtTransportDelete(
    _In_ PBT_TRANSPORT Transport
    )
/*++
Routine Description:

    Stop the pump and give everything back.

Return Value:

    None.

--*/
{
    if (Transport == NULL) {
        return;
    }

    BtTransportStop(Transport);

    if (Transport->CommandBuffer != NULL) {
        ExFreePoolWithTag(Transport->CommandBuffer, BTTRANSPORT_POOL_TAG);
        Transport->CommandBuffer = NULL;
    }

    if (Transport->Uart != NULL) {
        BtUartDelete(Transport->Uart);
        Transport->Uart = NULL;
    }

    ExFreePoolWithTag(Transport, BTTRANSPORT_POOL_TAG);
}


VOID
BtTransportSetPacketCallback(
    _In_ PBT_TRANSPORT                 Transport,
    _In_ BT_TRANSPORT_PACKET_CALLBACK  Callback,
    _In_opt_ PVOID                     Context
    )
/*++
Routine Description:

    Say where the packets the radio sends should go.

Return Value:

    None.

--*/
{
    Transport->PacketCallback = Callback;
    Transport->PacketContext  = Context;
}


NTSTATUS
BtTransportStart(
    _In_ PBT_TRANSPORT Transport
    )
/*++
Routine Description:

    Program the UART and start the pump.

Return Value:

    STATUS_SUCCESS, or the reason the pump could not be started.

--*/
{
    NTSTATUS  Status;
    LARGE_INTEGER Timeout;

    //
    // The radio comes up at 115200 baud with even parity, which is what the
    // Linux driver uses for the Realtek UART parts.
    //
    BtUartConfigure(Transport->Uart, BTTRANSPORT_BAUD_RATE, TRUE);
    BtUartFlush(Transport->Uart);
    BtUartEnableReceive(Transport->Uart);

    Transport->Stopping = FALSE;
    KeClearEvent(&Transport->StopEvent);

    Transport->Thread = NULL;
    Status = PsCreateSystemThread(
                 &Transport->Thread,      // the thread handle comes back here
                 THREAD_ALL_ACCESS,
                 NULL,                    // no object attributes
                 NULL,                    // no process handle
                 NULL,                    // no client id
                 BtTransportPumpThread,
                 Transport
                 );
    if (!NT_SUCCESS(Status)) {
        BtUartDisableReceive(Transport->Uart);
        return Status;
    }

    //
    // Wait for the thread to settle before the caller starts talking to it.
    //
    Timeout.QuadPart = -10000000;   // one second
    (void) KeWaitForSingleObject(&Transport->StartedEvent, Executive, KernelMode, FALSE, &Timeout);

    return STATUS_SUCCESS;
}


VOID
BtTransportStop(
    _In_ PBT_TRANSPORT Transport
    )
/*++
Routine Description:

    Stop the pump and let it finish.

Return Value:

    None.

--*/
{
    if ((Transport == NULL) || (Transport->Thread == NULL)) {
        return;
    }

    InterlockedExchange(&Transport->Stopping, TRUE);
    KeSetEvent(&Transport->StopEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Transport->WakeEvent, IO_NO_INCREMENT, FALSE);

    (void) KeWaitForSingleObject(Transport->Thread, Executive, KernelMode, FALSE, NULL);
    ZwClose(Transport->Thread);
    Transport->Thread = NULL;

    BtUartDisableReceive(Transport->Uart);
}


NTSTATUS
BtTransportWaitForLink(
    _In_ PBT_TRANSPORT Transport,
    _In_ ULONG         TimeoutMs
    )
/*++
Routine Description:

    Wait until the H5 link is up.

Return Value:

    STATUS_SUCCESS, or STATUS_TIMEOUT when the link did not come up.

--*/
{
    LARGE_INTEGER Timeout;
    NTSTATUS      Status;
    ULONG         Waited = 0;
    KIRQL         Irql;

    Timeout.QuadPart = -10000;    // ten milliseconds

    while (Waited < TimeoutMs) {
        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
        Status = (Transport->LinkState == BtLinkActive) ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
        KeReleaseSpinLock(&Transport->StateLock, Irql);

        if (NT_SUCCESS(Status)) {
            return STATUS_SUCCESS;
        }

        if (Transport->Stopping) {
            return STATUS_DEVICE_REMOVED;
        }

        (void) KeWaitForSingleObject(&Transport->LinkEvent, Executive, KernelMode, FALSE, &Timeout);
        Waited += 10;
    }

    return STATUS_TIMEOUT;
}


NTSTATUS
BtTransportSend(
    _In_ PBT_TRANSPORT                    Transport,
    _In_ UCHAR                            PacketType,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG                            Length
    )
/*++
Routine Description:

    Queue one HCI packet for the radio.

Return Value:

    STATUS_SUCCESS, or the reason the packet could not be queued.

--*/
{
    PBT_FRAME  Frame;
    BOOLEAN    Reliable;
    UCHAR      Sequence;
    KIRQL      Irql;

    if (Length > BTH5_MAX_PAYLOAD) {
        return STATUS_INVALID_PARAMETER;
    }

    Frame = (PBT_FRAME) ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(BT_FRAME), BTTRANSPORT_POOL_TAG);
    if (Frame == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Frame->Payload = NULL;
    if (Length > 0) {
        Frame->Payload = (PUCHAR) ExAllocatePool2(POOL_FLAG_NON_PAGED, Length, BTTRANSPORT_POOL_TAG);
        if (Frame->Payload == NULL) {
            ExFreePoolWithTag(Frame, BTTRANSPORT_POOL_TAG);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory(Frame->Payload, Payload, Length);
    }

    //
    // A command or ACL packet takes part in the acknowledgement scheme; the
    // link packets and the packet types that carry no data do not.
    //
    Reliable = (PacketType == BTH5_TYPE_COMMAND) || (PacketType == BTH5_TYPE_ACLDATA);

    Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
    Sequence = Transport->TxSequence;
    if (Reliable) {
        Transport->TxSequence = (UCHAR) ((Transport->TxSequence + 1) & 0x07);
    }
    KeReleaseSpinLock(&Transport->StateLock, Irql);

    Frame->PacketType = PacketType;
    Frame->Length     = Length;
    Frame->Reliable   = Reliable;
    Frame->Sequence   = Sequence;

    Irql = KeAcquireSpinLockRaiseToDpc(&Transport->TxLock);
    InsertTailList(&Transport->TxQueue, &Frame->Entry);
    KeReleaseSpinLock(&Transport->TxLock, Irql);

    KeSetEvent(&Transport->WakeEvent, IO_NO_INCREMENT, FALSE);

    return STATUS_SUCCESS;
}


NTSTATUS
BtTransportCommandSync(
    _In_ PBT_TRANSPORT                       Transport,
    _In_ USHORT                             Opcode,
    _In_reads_bytes_opt_(ParamsLength) const UCHAR *Params,
    _In_ UCHAR                              ParamsLength,
    _Out_writes_bytes_opt_(ResponseCapacity) PUCHAR Response,
    _In_ ULONG                              ResponseCapacity,
    _Out_ PULONG                            ResponseLength,
    _In_ ULONG                              TimeoutMs
    )
/*++
Routine Description:

    Send an HCI command and wait for its answer.  Only one command may be
    in flight at a time, which is all the firmware download needs.

Return Value:

    STATUS_SUCCESS, or the reason the command did not complete.

--*/
{
    UCHAR           Command[256];
    NTSTATUS        Status;
    LARGE_INTEGER   Timeout;
    ULONG           Waited = 0;
    KIRQL           Irql;

    if ((ULONG) ParamsLength + 3 > sizeof(Command)) {
        return STATUS_INVALID_PARAMETER;
    }

    Irql = KeAcquireSpinLockRaiseToDpc(&Transport->CommandLock);
    if (Transport->CommandSlotUsed) {
        KeReleaseSpinLock(&Transport->CommandLock, Irql);
        return STATUS_DEVICE_BUSY;
    }
    Transport->CommandSlotUsed = TRUE;
    Transport->CommandDone    = FALSE;
    Transport->CommandLength  = 0;
    Transport->CommandOpcode  = Opcode;
    KeClearEvent(&Transport->CommandEvent);
    KeReleaseSpinLock(&Transport->CommandLock, Irql);

    Command[0] = (UCHAR) (Opcode & 0xFF);
    Command[1] = (UCHAR) (Opcode >> 8);
    Command[2] = ParamsLength;
    if ((ParamsLength > 0) && (Params != NULL)) {
        RtlCopyMemory(&Command[3], Params, ParamsLength);
    }

    Status = BtTransportSend(Transport, BTH5_TYPE_COMMAND, Command, (ULONG) ParamsLength + 3);
    if (!NT_SUCCESS(Status)) {
        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->CommandLock);
        Transport->CommandSlotUsed = FALSE;
        KeReleaseSpinLock(&Transport->CommandLock, Irql);
        return Status;
    }

    Timeout.QuadPart = -10000;    // ten milliseconds

    while (TRUE) {
        BOOLEAN  Done;

        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->CommandLock);
        Done = Transport->CommandDone;
        KeReleaseSpinLock(&Transport->CommandLock, Irql);

        if (Done) {
            Status = STATUS_SUCCESS;
            break;
        }

        if (Transport->Stopping) {
            Status = STATUS_DEVICE_REMOVED;
            break;
        }

        if (Waited >= TimeoutMs) {
            Status = STATUS_TIMEOUT;
            break;
        }

        (void) KeWaitForSingleObject(&Transport->CommandEvent, Executive, KernelMode, FALSE, &Timeout);
        Waited += 10;
    }

    Irql = KeAcquireSpinLockRaiseToDpc(&Transport->CommandLock);
    if (NT_SUCCESS(Status) && (Transport->CommandLength > 0) && (Response != NULL)) {
        ULONG  Copy = Transport->CommandLength;
        if (Copy > ResponseCapacity) {
            Copy = ResponseCapacity;
        }
        RtlCopyMemory(Response, Transport->CommandBuffer, Copy);
        *ResponseLength = Copy;
    }
    Transport->CommandSlotUsed = FALSE;
    KeReleaseSpinLock(&Transport->CommandLock, Irql);

    return Status;
}


static VOID
BtTransportFrameFree(
    _In_ PBT_FRAME Frame
    )
/*++
Routine Description:

    Give a frame back.

Return Value:

    None.

--*/
{
    if (Frame == NULL) {
        return;
    }

    if (Frame->Payload != NULL) {
        ExFreePoolWithTag(Frame->Payload, BTTRANSPORT_POOL_TAG);
    }
    ExFreePoolWithTag(Frame, BTTRANSPORT_POOL_TAG);
}


static VOID
BtTransportSendPureAck(
    _In_ PBT_TRANSPORT Transport
    )
{
    UCHAR   UseCrc;
    UCHAR   Acknowledge;
    ULONG   Encoded;
    KIRQL   Irql;

    Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
    if (InterlockedExchange(&Transport->AckPending, 0) == 0) {
        KeReleaseSpinLock(&Transport->StateLock, Irql);
        return;
    }
    UseCrc      = Transport->UseCrc ? 1 : 0;
    Acknowledge = Transport->TxAcknowledge;
    KeReleaseSpinLock(&Transport->StateLock, Irql);

    Encoded = Bth5Encode(BTH5_TYPE_ACK, NULL, 0, UseCrc != 0, 0, Acknowledge,
                         Transport->TxEncodeBuf, sizeof(Transport->TxEncodeBuf));
    if (Encoded != 0) {
        (void) BtUartWrite(Transport->Uart, Transport->TxEncodeBuf, Encoded, 1000);
    }
}


static VOID
BtTransportPumpTx(
    _In_ PBT_TRANSPORT Transport
    )
/*++
Routine Description:

    Write out whatever is queued, and retransmit a packet the radio has not
    acknowledged.  Frames are encoded here (not at enqueue time) so every
    transmission and retransmission carries the latest acknowledge number
    and CRC setting.  Lock order: TxLock -> StateLock.

Return Value:

    None.

--*/
{
    PBT_FRAME      Frame;
    ULONG64        Now;
    KIRQL          Irql;
    KIRQL          StateIrql;
    UCHAR          RxAck;
    BOOLEAN        UseCrc;
    UCHAR          Acknowledge;
    ULONG          Encoded;

    for (;;) {
        //
        // Deal with the packet that is waiting for its acknowledgement.
        //
        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->TxLock);
        Frame = Transport->Unacked;
        if (Frame != NULL) {
            StateIrql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
            RxAck = Transport->RxAcknowledge;
            KeReleaseSpinLock(&Transport->StateLock, StateIrql);

            if (RxAck == (UCHAR) ((Frame->Sequence + 1) & 0x07)) {
                Transport->Unacked = NULL;
                KeReleaseSpinLock(&Transport->TxLock, Irql);
                BtTransportFrameFree(Frame);
                continue;
            }

            KeQueryInterruptTimePrecise(&Now);
            if (Now < Transport->UnackedDeadline) {
                KeReleaseSpinLock(&Transport->TxLock, Irql);
                //
                // Even while waiting for our unacked packet, answer any
                // reliable packet the radio sent us so it does not stall.
                //
                BtTransportSendPureAck(Transport);
                return;
            }

            //
            // The radio did not answer.  Put the packet back at the head of
            // the queue and send it again with an updated ack number.
            //
            Transport->Unacked = NULL;
            InsertHeadList(&Transport->TxQueue, &Frame->Entry);
        }
        KeReleaseSpinLock(&Transport->TxLock, Irql);

        //
        // Take the next packet off the queue.
        //
        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->TxLock);
        if (IsListEmpty(&Transport->TxQueue)) {
            KeReleaseSpinLock(&Transport->TxLock, Irql);
            BtTransportSendPureAck(Transport);
            return;
        }
        Frame = (PBT_FRAME) RemoveHeadList(&Transport->TxQueue);
        KeReleaseSpinLock(&Transport->TxLock, Irql);

        //
        // Encode using the latest negotiated CRC setting and Rx ack number.
        //
        StateIrql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
        UseCrc      = (Frame->PacketType == BTH5_TYPE_LINK) ? FALSE : Transport->UseCrc;
        Acknowledge = (Frame->PacketType == BTH5_TYPE_LINK) ? 0 : Transport->TxAcknowledge;
        if (Frame->PacketType != BTH5_TYPE_LINK) {
            InterlockedExchange(&Transport->AckPending, 0);
        }
        KeReleaseSpinLock(&Transport->StateLock, StateIrql);

        Encoded = Bth5Encode(Frame->PacketType, Frame->Payload, Frame->Length,
                             UseCrc, Frame->Sequence, Acknowledge,
                             Transport->TxEncodeBuf, sizeof(Transport->TxEncodeBuf));
        if (Encoded == 0) {
            BtTransportFrameFree(Frame);
            continue;
        }

        //
        // Write it out.  The UART is polled, so this waits for the line.
        //
        (void) BtUartWrite(Transport->Uart, Transport->TxEncodeBuf, Encoded, 1000);

        if (Frame->Reliable) {
            Irql = KeAcquireSpinLockRaiseToDpc(&Transport->TxLock);
            Transport->Unacked = Frame;
            KeQueryInterruptTimePrecise(&Now);
            Transport->UnackedDeadline = Now + (ULONG64) BtTransportTicks(BTH5_ACK_TIMEOUT_MS);
            KeReleaseSpinLock(&Transport->TxLock, Irql);
        } else {
            BtTransportFrameFree(Frame);
        }
    }
}


static VOID
BtTransportPumpRx(
    _In_ PBT_TRANSPORT Transport
    )
/*++
Routine Description:

    Move what the radio sent through the H5 decoder.

Return Value:

    None.

--*/
{
    UCHAR   Buffer[512];
    ULONG   i;
    ULONG   Got;
    UCHAR   Type;
    PUCHAR  Payload;
    ULONG   Length;

    while (BtUartDataAvailable(Transport->Uart)) {
        Got = BtUartRead(Transport->Uart, Buffer, sizeof(Buffer));
        for (i = 0; i < Got; i++) {
            if (Bth5DecoderPush(&Transport->Decoder, Buffer[i], &Type, &Payload, &Length)) {
                BtTransportHandlePacket(Transport, Type, Payload, Length);
            }
        }
    }
}


static VOID
BtTransportHandlePacket(
    _In_ PBT_TRANSPORT                Transport,
    _In_ UCHAR                        PacketType,
    _In_reads_bytes_(Length) PUCHAR   Payload,
    _In_ ULONG                        Length
    )
/*++
Routine Description:

    Deal with one packet the radio sent: keep the acknowledgement state up
    to date, answer the link packets, and hand the rest up.

Return Value:

    None.

--*/
{
    UCHAR       Header0;
    BOOLEAN     Reliable;
    UCHAR       Acknowledge;
    UCHAR       Sequence;
    BOOLEAN     InOrder = TRUE;
    KIRQL       Irql;

    Header0     = Transport->Decoder.Header[0];
    Reliable    = ((Header0 & 0x80) != 0);
    Acknowledge = (UCHAR) ((Header0 >> 3) & 0x07);
    Sequence    = (UCHAR) (Header0 & 0x07);

    Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
    Transport->RxAcknowledge = Acknowledge;
    if (Reliable) {
        if (Sequence == Transport->TxAcknowledge) {
            Transport->TxAcknowledge = (UCHAR) ((Transport->TxAcknowledge + 1) & 0x07);
            InterlockedExchange(&Transport->AckPending, 1);
        } else {
            //
            // The radio sent a packet we have already had, or one that
            // arrived out of order.  There is no window to reorder it in, so
            // it is dropped.  The radio is answered anyway, so that it stops
            // sending it again.
            //
            InOrder = FALSE;
            InterlockedExchange(&Transport->AckPending, 1);
        }
    }
    KeReleaseSpinLock(&Transport->StateLock, Irql);

    if (!InOrder) {
        return;
    }

    if (PacketType == BTH5_TYPE_LINK) {
        BtTransportHandleLink(Transport, Payload, Length);
        return;
    }

    //
    // While the driver is initialising the radio it exchanges commands of
    // its own; their answers come back on this same stream.
    //
    if (PacketType == BTH5_TYPE_EVENT) {
        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->CommandLock);
        //
        // Only a command complete (0x0e) answers the command: its opcode is
        // at bytes 3 and 4.  A command status (0x0f) carries the opcode at
        // bytes 4 and 5 and is not the end of the exchange, so it must not
        // be mistaken for the answer.
        //
        if (Transport->CommandSlotUsed && !Transport->CommandDone &&
            (Length >= 6) &&
            (Payload[0] == 0x0E) &&
            (Payload[1] >= 4) &&
            ((ULONG) Payload[3] == (ULONG) (Transport->CommandOpcode & 0xFF)) &&
            ((ULONG) Payload[4] == (ULONG) (Transport->CommandOpcode >> 8))) {

            if (Transport->CommandLength < Transport->CommandCapacity) {
                ULONG  Copy = Length;
                if (Copy > Transport->CommandCapacity - Transport->CommandLength) {
                    Copy = Transport->CommandCapacity - Transport->CommandLength;
                }
                RtlCopyMemory(&Transport->CommandBuffer[Transport->CommandLength], Payload, Copy);
                Transport->CommandLength += Copy;
            }
            Transport->CommandDone = TRUE;
            KeReleaseSpinLock(&Transport->CommandLock, Irql);
            KeSetEvent(&Transport->CommandEvent, IO_NO_INCREMENT, FALSE);
            return;
        }
        KeReleaseSpinLock(&Transport->CommandLock, Irql);
    }

    if (Transport->PacketCallback != NULL) {
        Transport->PacketCallback(Transport, PacketType, Payload, Length, Transport->PacketContext);
    }
}


static VOID
BtTransportHandleLink(
    _In_ PBT_TRANSPORT                Transport,
    _In_reads_bytes_(Length) PUCHAR   Payload,
    _In_ ULONG                        Length
    )
/*++
Routine Description:

    Deal with the link packets: the sync and the configuration handshake
    that brings the three wire link up.

Return Value:

    None.

--*/
{
    UCHAR   ConfReq[3] = { 0x03, 0xFC, 0x00 };
    UCHAR   ConfRsp[3] = { 0x04, 0x7B, 0x00 };
    BOOLEAN WasActive;
    KIRQL   Irql;

    if (Length < 2) {
        return;
    }

    ConfReq[2] = (UCHAR) ((BTH5_TX_WINDOW & 0x07) | 0x10);

    if (RtlCompareMemory(Payload, Bth5SyncReq, sizeof(Bth5SyncReq)) == sizeof(Bth5SyncReq)) {
        PBT_FRAME  StaleUnacked = NULL;

        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->TxLock);
        StaleUnacked = Transport->Unacked;
        Transport->Unacked = NULL;
        KeReleaseSpinLock(&Transport->TxLock, Irql);
        if (StaleUnacked != NULL) {
            BtTransportFrameFree(StaleUnacked);
        }

        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
        WasActive = (Transport->LinkState == BtLinkActive);
        if (WasActive) {
            Transport->LinkState     = BtLinkUninitialized;
            Transport->UseCrc        = FALSE;
            Transport->TxSequence    = 0;
            Transport->TxAcknowledge = 0;
            Transport->RxAcknowledge = 0;
            InterlockedExchange(&Transport->AckPending, 0);
            KeClearEvent(&Transport->LinkEvent);
        }
        KeReleaseSpinLock(&Transport->StateLock, Irql);

        (void) BtTransportSend(Transport, BTH5_TYPE_LINK, Bth5SyncRsp, sizeof(Bth5SyncRsp));
        return;
    }

    if (RtlCompareMemory(Payload, Bth5SyncRsp, sizeof(Bth5SyncRsp)) == sizeof(Bth5SyncRsp)) {
        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
        if (Transport->LinkState == BtLinkUninitialized) {
            Transport->LinkState     = BtLinkInitialized;
            Transport->TxSequence    = 0;
            Transport->TxAcknowledge = 0;
            Transport->RxAcknowledge = 0;
        }
        KeReleaseSpinLock(&Transport->StateLock, Irql);

        (void) BtTransportSend(Transport, BTH5_TYPE_LINK, ConfReq, sizeof(ConfReq));
        return;
    }

    if (RtlCompareMemory(Payload, ConfReq, 2) == 2) {
        UCHAR Agreed = ConfReq[2];
        if (Length >= 3) {
            UCHAR PeerWin = (UCHAR) (Payload[2] & 0x07);
            UCHAR OurWin  = (UCHAR) (BTH5_TX_WINDOW & 0x07);
            Agreed = (UCHAR) (((PeerWin != 0 && PeerWin < OurWin) ? PeerWin : OurWin) |
                              (Payload[2] & 0x10));
        }
        ConfRsp[2] = Agreed;

        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
        WasActive = (Transport->LinkState == BtLinkActive);
        KeReleaseSpinLock(&Transport->StateLock, Irql);

        (void) BtTransportSend(Transport, BTH5_TYPE_LINK, ConfRsp, sizeof(ConfRsp));
        if (!WasActive) {
            (void) BtTransportSend(Transport, BTH5_TYPE_LINK, ConfReq, sizeof(ConfReq));
        }
        return;
    }

    if (RtlCompareMemory(Payload, Bth5ConfRsp, sizeof(Bth5ConfRsp)) == sizeof(Bth5ConfRsp)) {
        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
        if (Length > 2) {
            //
            // The radio tells us the window it wants and whether it wants
            // the CRC.
            //
            Transport->UseCrc = ((Payload[2] & 0x10) != 0);
        }
        Transport->LinkState = BtLinkActive;
        KeReleaseSpinLock(&Transport->StateLock, Irql);
        KeSetEvent(&Transport->LinkEvent, IO_NO_INCREMENT, FALSE);
        return;
    }
}


static VOID
BtTransportPumpThread(
    _In_ PVOID Context
    )
/*++
Routine Description:

    The pump.  It waits for something to do, then writes out what is queued
    and reads in what the radio sent.

Return Value:

    None.

--*/
{
    PBT_TRANSPORT   Transport = (PBT_TRANSPORT) Context;
    LARGE_INTEGER   Timeout;
    ULONG64         Now;
    BOOLEAN         LinkUp;
    KIRQL           Irql;

    //
    // The wait is short, because the sync request has to go out again
    // while the link is down.  The radio wakes the pump itself when it
    // sends something, so the short wait costs nothing but the checks.
    //
    Timeout.QuadPart = -100000;   // a hundred milliseconds

    KeSetEvent(&Transport->StartedEvent, IO_NO_INCREMENT, FALSE);

    while (Transport->Stopping == 0) {
        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
        LinkUp = (Transport->LinkState == BtLinkActive);
        KeReleaseSpinLock(&Transport->StateLock, Irql);

        Timeout.QuadPart = LinkUp ? -500000LL : -500000LL; // 50 ms

        (void) KeWaitForSingleObject(&Transport->WakeEvent, Executive, KernelMode, FALSE, &Timeout);
        if (Transport->Stopping) {
            break;
        }

        //
        // Drain RX first so incoming ACKs release Unacked and TxAcknowledge
        // is up to date before we encode outgoing packets.
        //
        BtTransportPumpRx(Transport);

        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->StateLock);
        LinkUp = (Transport->LinkState == BtLinkActive);
        KeReleaseSpinLock(&Transport->StateLock, Irql);

        if (!LinkUp) {
            KeQueryInterruptTimePrecise(&Now);
            if ((Now - Transport->LastSyncRequest) > (ULONG64) BtTransportTicks(BTH5_SYNC_TIMEOUT_MS)) {
                Transport->LastSyncRequest = Now;
                (void) BtTransportSend(Transport, BTH5_TYPE_LINK, Bth5SyncReq, sizeof(Bth5SyncReq));
            }
        }

        BtTransportPumpTx(Transport);
        BtTransportPumpRx(Transport);
    }

    //
    // Throw away whatever is still queued.
    //
    for (;;) {
        PBT_FRAME  Frame;

        Irql = KeAcquireSpinLockRaiseToDpc(&Transport->TxLock);
        if (IsListEmpty(&Transport->TxQueue)) {
            Frame = Transport->Unacked;
            Transport->Unacked = NULL;
            KeReleaseSpinLock(&Transport->TxLock, Irql);
            BtTransportFrameFree(Frame);
            break;
        }
        Frame = (PBT_FRAME) RemoveHeadList(&Transport->TxQueue);
        KeReleaseSpinLock(&Transport->TxLock, Irql);
        BtTransportFrameFree(Frame);
    }
}
