/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

   IO.c

Abstract:

    This module contains routines that perform read/write IO operations.

    Port note (Anbernic RG Vita Pro): the sample reads from and writes to a
    serial port through a WDF IO target.  This board has no such driver: the
    radio is a Realtek 8852B-family device on UART6, and the driver talks to it
    directly over the MMIO registers of that UART, with the Realtek H5
    three wire framing on top.  The read pump of the sample is therefore
    gone, and the packets arrive through the callback the transport calls.
    The part of the sample that hands a packet to the Bluetooth stack is
    unchanged.

Environment:

    Kernel mode only

Revision History:

--*/

#include "driver.h"
#include "IO.tmh"

#pragma warning(disable:4127) // conditional expression is constant

#ifdef ALLOC_PRAGMA
#endif

VOID
BtPacketReceived(
    _In_ PBT_TRANSPORT                Transport,
    _In_ UCHAR                        PacketType,
    _In_reads_bytes_(Length) PUCHAR   Payload,
    _In_ ULONG                        Length,
    _In_opt_ PVOID                    Context
    )
/*++

Routine Description:

    The transport calls this for every HCI packet the radio sends.  The
    packet is handed to the Bluetooth stack, which is waiting for it in one
    of the two read queues.

Arguments:

    Transport - The transport the packet came in on

    PacketType - HCI packet type: an event or ACL data

    Payload - The packet, without the type byte

    Length - The length of the packet

    Context - The WDF device object of the bus driver

Return Value:

    none

--*/
{
    WDFDEVICE       Device = (WDFDEVICE) Context;
    PFDO_EXTENSION  FdoExtension;

    UNREFERENCED_PARAMETER(Transport);

    if (Device == NULL) {
        return;
    }

    FdoExtension = FdoGetExtension(Device);

    if (PacketType == (UCHAR) HciPacketEvent) {
        InterlockedIncrement(&FdoExtension->CntEventCompleted);
        DoTrace(LEVEL_INFO, TFLAG_DATA, (" [Event] %d bytes", (ULONG) Length));
        ReadRequestComplete(FdoExtension,
                            HciPacketEvent,
                            (ULONG) Length,
                            Payload,
                            FdoExtension->ReadEventQueue,
                            &FdoExtension->EventQueueCount,
                            &FdoExtension->ReadEventList,
                            &FdoExtension->EventListCount);
    } else if (PacketType == (UCHAR) HciPacketAclData) {
        InterlockedIncrement(&FdoExtension->CntReadDataCompleted);
        DoTrace(LEVEL_INFO, TFLAG_DATA, (" [AclData] %d bytes", (ULONG) Length));
        ReadRequestComplete(FdoExtension,
                            HciPacketAclData,
                            (ULONG) Length,
                            Payload,
                            FdoExtension->ReadDataQueue,
                            &FdoExtension->DataQueueCount,
                            &FdoExtension->ReadDataList,
                            &FdoExtension->DataListCount);
    } else {
        DoTrace(LEVEL_WARNING, TFLAG_DATA, (" [Packet] unexpected type %d, %d bytes",
                (ULONG) PacketType, (ULONG) Length));
    }
}

__inline
PHCI_PACKET_ENTRY
HLP_CreatePacketEntry(
    _In_ ULONG  _PacketLength,
    _In_reads_bytes_(_PacketLength) PUCHAR _Packet
    )
{
    PHCI_PACKET_ENTRY  PacketEntry = NULL;

    PacketEntry = (PHCI_PACKET_ENTRY)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(HCI_PACKET_ENTRY) + _PacketLength, POOLTAG_BTHSERIALHCIBUSSAMPLE);
    if (PacketEntry != NULL) {
        InitializeListHead(&PacketEntry->DataEntry);
        RtlCopyMemory(PacketEntry->Packet, _Packet, _PacketLength);
        PacketEntry->PacketLen = _PacketLength;
    }

    return PacketEntry;
}

NTSTATUS
ReadRequestComplete(
    _In_ PFDO_EXTENSION _FdoExtension,
    _In_ UCHAR          _PacketType,
    _In_ ULONG          _PacketLength,
    _In_reads_bytes_opt_(_PacketLength) PUCHAR _Packet,
    _Inout_ WDFQUEUE    _Queue,
    _Inout_ PLONG       _QueueCount,
    _Inout_ PLIST_ENTRY _ListHead,
    _Inout_ PLONG       _ListCount
    )
/*++

Routine Description:

    This helper function processes both complete HCI Data packet from the device to find
    a pending Request, or find a completed HCI packet in a list to complete a Request.

Arguments:

    _FdoExtension - Device context
    _PacketType - HCI packet type (either Event or Data for incoming data)
    _ListHead - List where to retrieve completed HCI packet
    _Request - Request that is used to complete a read if a corresponding HCI packet is available.

Return Value:

    NTSTATUS - STATUS_SUCCESS Or STATUS_INSUFFICIENT_RESOURCE

--*/
{
    WDFREQUEST  Request = NULL;
    NTSTATUS    Status = STATUS_SUCCESS;
    PHCI_PACKET_ENTRY  PacketEntry = NULL;
    WDFMEMORY ReqOutMemory;
    size_t BufferSize = 0, BytesToReturn;
    PBTHX_HCI_READ_WRITE_CONTEXT HCIContext;
    BOOLEAN CompleteRequest = FALSE;

    DoTrace(LEVEL_INFO, TFLAG_IO, ("+ReadRequestComplete"));

    //
    //      (ReqQueue, PktList)
    //  C0. ( empty,   empty) -> Add packet to list
    //  C1. ( empty,  !empty) -> Add packet to list
    //  C2. (!empty,   empty) -> DequeueAndCompletRequest(Packet)
    //  C3. (!empty,  !empty) -> Error! Cannot both empty at this function entry.
    //
    WdfSpinLockAcquire(_FdoExtension->QueueAccessLock);

    if (_Packet) {

        Status = WdfIoQueueRetrieveNextRequest(_Queue, &Request);
        if (Status == STATUS_SUCCESS) {
            // Case 2: Typical code path
            InterlockedDecrement(_QueueCount);
            DoTrace(LEVEL_INFO, TFLAG_IO, (" (C2) Complete a request %p, _Packet %p, _PacketLength %d",
                Request, _Packet, _PacketLength));

            CompleteRequest = TRUE;

            // Case 3: An error condition if List is not empty
            NT_ASSERT(IsListEmpty(_ListHead));
        }
        else {
            // Case 0:
            PacketEntry = HLP_CreatePacketEntry(_PacketLength, _Packet);
            if (PacketEntry == NULL) {
                // Error condition
                Status = STATUS_INSUFFICIENT_RESOURCES;
                DoTrace(LEVEL_ERROR, TFLAG_IO, (" (C0/Error) Could not allocate HCI_PACKET_ENTRY %!STATUS!", Status));
                // This packet will be dropped; but nothing we can do as system resource is depleted!
            }
            else {
                // Cache this packet to Packet List
                InsertTailList(_ListHead, &PacketEntry->DataEntry);
                InterlockedIncrement(_ListCount);
                DoTrace(LEVEL_INFO, TFLAG_IO, (" (C0) Queuing packet with list count %d", *_ListCount));
            }
        }
    }
    else {
        if (!IsListEmpty(_ListHead)) {
            Status = WdfIoQueueRetrieveNextRequest(_Queue, &Request);
            if (Status == STATUS_SUCCESS) {
                // Case 2: Has Packet in the list while a new request arrives
                InterlockedDecrement(_QueueCount);

                PacketEntry = (PHCI_PACKET_ENTRY) RemoveHeadList(_ListHead);
                _Packet = PacketEntry->Packet;
                _PacketLength = PacketEntry->PacketLen;
                InterlockedDecrement(_ListCount);

                DoTrace(LEVEL_INFO, TFLAG_IO, (" (C2) Complete a request %p, _Packet %p, _PacketLength %d",
                    Request, _Packet, _PacketLength));

                CompleteRequest = TRUE;
            }
            else {
                NT_ASSERT(FALSE && L"Failed to retrieve a request just queued!");
            }
        }
        else {
            // Case 1: Request is pre-pening and queued.
            Status = STATUS_PENDING;
            DoTrace(LEVEL_INFO, TFLAG_IO, (" (C1) Read request is queued"));
        }
    }

    WdfSpinLockRelease(_FdoExtension->QueueAccessLock);

    if (!CompleteRequest) {
        goto Done;
    }

    // Complete this request
    Status = WdfRequestRetrieveOutputMemory(Request, &ReqOutMemory);
    if (Status != STATUS_SUCCESS) {
        DoTrace(LEVEL_ERROR, TFLAG_IO, (" Could not retrieve output buffer"));
        WdfRequestCompleteWithInformation(Request, Status, (ULONG_PTR)0);
        goto Done;
    }

    HCIContext = WdfMemoryGetBuffer(ReqOutMemory, &BufferSize);
    BytesToReturn = FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data) + _PacketLength;

    // This should not happen because BthMini should have sent down largest buffer according to device's capability.
    NT_ASSERT(BytesToReturn <= BufferSize);

    // Transfer data to Request's output buffer
    HCIContext->Type    = _PacketType;
    HCIContext->DataLen = _PacketLength;
    if (BytesToReturn <= BufferSize) {
        RtlCopyMemory(&HCIContext->Data, _Packet, _PacketLength);
    }
    else {
        Status = STATUS_BUFFER_TOO_SMALL;
        BytesToReturn = 0;
    }

    // Validate and print out (WPP) HCI packet info
    HCIContextValidate(HCIContext->Type == (UCHAR) HciPacketEvent ?
                       _FdoExtension->CntEventCompleted : _FdoExtension->CntReadDataCompleted,
                       HCIContext);

    //
    // Release memory allocated for a completed packet entry; it was not removed from the packet list.
    //
    if (PacketEntry) {
        ExFreePool(PacketEntry);
    }

    DoTrace(LEVEL_INFO, TFLAG_IO, (" Completing Request(%p) %!STATUS!, %d BytesToReturn",
            Request, Status, (ULONG) BytesToReturn));

    //
    // return only the actual data read, not including BTHX_HCI_READ_WRITE_CONTEXT
    //
    WdfRequestCompleteWithInformation(Request, Status, BytesToReturn);

Done:

    DoTrace(LEVEL_INFO, TFLAG_IO, ("-ReadRequestComplete: %!STATUS!", Status));

    return Status;
}

VOID
ReadResourcesFree(
    _In_ WDFDEVICE _Device
)
/*++

Routine Description:

    This helper function free resource allocated in its corresponding allocation
    function.

Arguments:

    _Device - WDF Device object

Return

    VOID

--*/
{
    PFDO_EXTENSION     FdoExtension;

    DoTrace(LEVEL_INFO, TFLAG_IO,("+ReadResourcesFree"));

    FdoExtension = FdoGetExtension(_Device);

    //
    // Note: The Request(s) in WDFQUEUE (Event and ReadData) WDFQUEUEs
    // are managed by WDF, which will dequeue and cancel them for us.
    // WdfIoQueueRetrieveNextRequest() returns STATUS_WDF_PAUSED since this
    // function is invoked after entered D0.
    //

    //
    // Free resources allocated earlier
    //

    while(!IsListEmpty(&FdoExtension->ReadEventList))
    {
        PHCI_PACKET_ENTRY  PacketEntry;

        WdfSpinLockAcquire(FdoExtension->QueueAccessLock);
            PacketEntry = (PHCI_PACKET_ENTRY)RemoveHeadList(&FdoExtension->ReadEventList);
            InterlockedDecrement(&FdoExtension->EventListCount);
        WdfSpinLockRelease(FdoExtension->QueueAccessLock);

        if (PacketEntry)
        {
            ExFreePool(PacketEntry);
            PacketEntry = NULL;
        }
    }
    NT_ASSERT(FdoExtension->EventListCount == 0);

    while(!IsListEmpty(&FdoExtension->ReadDataList))
    {
        PHCI_PACKET_ENTRY  PacketEntry;

        WdfSpinLockAcquire(FdoExtension->QueueAccessLock);
            PacketEntry = (PHCI_PACKET_ENTRY)RemoveHeadList(&FdoExtension->ReadDataList);
            InterlockedDecrement(&FdoExtension->DataListCount);
        WdfSpinLockRelease(FdoExtension->QueueAccessLock);

        if (PacketEntry)
        {
            ExFreePool(PacketEntry);
            PacketEntry = NULL;
        }
    }
    NT_ASSERT(FdoExtension->DataListCount == 0);
}

NTSTATUS
ReadResourcesAllocate(
    _In_  WDFDEVICE _Device
)
/*++

Routine Description:

    This helper function allocates resource (queues and lists) for managing read IOs
    Request from upper layer.

Arguments:

    _Device - WDF Device object

Return Value:

    NTSTATUS - STATUS_SUCCESS Or STATUS_INSUFFICIENT_RESOURCE

--*/
{
    NTSTATUS  Status;
    PFDO_EXTENSION   FdoExtension;
    WDF_IO_QUEUE_CONFIG QueueConfig;

    DoTrace(LEVEL_INFO, TFLAG_IO,("+ReadResourcesAllocate"));

    FdoExtension = FdoGetExtension(_Device);

    // HCI_EVENT
    //  Create WDF Queue for pending Read Event Request(s), and
    //  Initialize a List for pre-fetched Event
    WDF_IO_QUEUE_CONFIG_INIT(&QueueConfig,
                             WdfIoQueueDispatchManual);

    Status = WdfIoQueueCreate(_Device,
                              &QueueConfig,
                              WDF_NO_OBJECT_ATTRIBUTES,
                              &FdoExtension->ReadEventQueue);

    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_IO, (" WdfIoQueueCreate(Event) %!STATUS!", Status));
        goto Done;
    }

    InitializeListHead(&FdoExtension->ReadEventList);

    FdoExtension->EventListCount = 0;
    FdoExtension->EventQueueCount  = 0;

    // HCI_DATA
    //  Create WDF Queue for pending Read Data Request(s), and
    //  Initialize a List for pre-fetched Data
    Status = WdfIoQueueCreate(_Device,
                              &QueueConfig,
                              WDF_NO_OBJECT_ATTRIBUTES,
                              &FdoExtension->ReadDataQueue);

    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_IO, (" WdfIoQueueCreate(Data) %!STATUS!", Status));
        goto Done;
    }

    InitializeListHead(&FdoExtension->ReadDataList);

    FdoExtension->DataListCount = 0;
    FdoExtension->DataQueueCount = 0;

    // Track request from top and HCI packets from device
    FdoExtension->CntCommandReq         = 0;
    FdoExtension->CntCommandCompleted   = 0;

    FdoExtension->CntEventReq           = 0;
    FdoExtension->CntEventCompleted     = 0;

    FdoExtension->CntWriteDataReq       = 0;
    FdoExtension->CntWriteDataCompleted = 0;

    FdoExtension->CntReadDataReq        = 0;
    FdoExtension->CntReadDataCompleted  = 0;

Done:

    DoTrace(LEVEL_INFO, TFLAG_IO, ("-ReadResourcesAllocate %!STATUS!", Status));

    return Status;
}
