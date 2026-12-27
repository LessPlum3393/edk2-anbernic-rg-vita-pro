/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    Fdo.c

Abstract:

    This module contains routines to handle the function driver
    aspect of the bus driver.

Environment:

    kernel mode only

--*/

#include "driver.h"
#include <reshub.h>
#include "fdo.tmh"

#define BTHX_VALID_WRITE_PACKET_TYPE(type) (type == HciPacketCommand || type == HciPacketAclData)
#define BTHX_VALID_READ_PACKET_TYPE(type)  (type == HciPacketEvent   || type == HciPacketAclData)

#ifdef ALLOC_PRAGMA
#pragma alloc_text (PAGE, FdoCreateOneChildDevice)
#pragma alloc_text (PAGE, FdoRemoveOneChildDevice)
#pragma alloc_text (PAGE, FdoCreateAllChildren)
#pragma alloc_text (PAGE, FdoFindConnectResources)
#pragma alloc_text (PAGE, FdoDevPrepareHardware)
#pragma alloc_text (PAGE, FdoDevReleaseHardware)
#pragma alloc_text (PAGE, FdoDevSelfManagedIoInit)
#pragma alloc_text (PAGE, FdoDevSelfManagedIoCleanup)
#pragma alloc_text (PAGE, FdoDevD0Exit)
#pragma alloc_text (PAGE, HlpInitializeFdoExtension)
#endif

//
// Child device node, PDO(s), could be enumerated statically if number of PDOs are known
// at driver start, or dynamic enuermation mechanism is used.  Both methods are presented
// in this code, but only one can be chosen using the define macro (see sources file).
//
#ifdef DYNAMIC_ENUM

typedef struct _ENABLE_PDO_CONTEXT {
    WDFDEVICE     Fdo;
} ENABLE_PDO_CONTEXT, *PENABLE_PDO_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(ENABLE_PDO_CONTEXT, GetEnablePdoWorkItemContext)

// Timeout used to delay dev node enuemeration
ULONG g_WaitToEnablePDO = 20000;  // MSec

VOID
DeviceEnablePDOWorker(
    _In_  WDFWORKITEM  _WorkItem
    )
/*++
Routine Description:

    A work item function to dynamically enuermate a PDO.

Arguments:

    _pWorkItem - work item that contains a context to help carrying out its task

Return Value:
--*/
{
    PENABLE_PDO_CONTEXT Context;
    LARGE_INTEGER    RemoteWakeTimeout;

    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP, ("+DeviceEnablePDOWorker"));
    Context = GetEnablePdoWorkItemContext(_WorkItem);

    RemoteWakeTimeout.QuadPart = WDF_REL_TIMEOUT_IN_MS(g_WaitToEnablePDO);
    KeDelayExecutionThread(KernelMode, FALSE, &RemoteWakeTimeout);

    DoTrace(LEVEL_INFO, TFLAG_PNP, ("+Complete the wait"));

    Status = FdoCreateOneChildDeviceDynamic(Context->Fdo,
                                            BT_PDO_HARDWARE_IDS,
                                            sizeof(BT_PDO_HARDWARE_IDS)/sizeof(WCHAR),
                                            BLUETOOTH_FUNC_IDS );

    WdfObjectDelete(_WorkItem);

    DoTrace(LEVEL_INFO, TFLAG_POWER, ("-DeviceEnablePDOWorker %!STATUS!", Status));

}

NTSTATUS
FdoEvtDeviceListCreatePdo(
    WDFCHILDLIST DeviceList,
    PWDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER IdentificationDescription,
    PWDFDEVICE_INIT ChildInit
    )
/*++

Routine Description:

    Called by the framework in response to Query-Device relation when
    a new PDO for a child device needs to be created.

Arguments:

    DeviceList - Handle to the default WDFCHILDLIST created by the framework as part
                 of FDO.

    IdentificationDescription - Decription of the new child device.

    ChildInit - It's a opaque structure used in collecting device settings
                and passed in as a parameter to CreateDevice.

Return Value:

    NT Status code.

--*/
{
    PPDO_IDENTIFICATION_DESCRIPTION pDesc;

    PAGED_CODE();

    pDesc = CONTAINING_RECORD(IdentificationDescription,
                              PDO_IDENTIFICATION_DESCRIPTION,
                              Header);

    return PdoCreateDynamic(WdfChildListGetDevice(DeviceList),
                            ChildInit,
                            pDesc->HardwareIds,
                            pDesc->SerialNo);
}

NTSTATUS
FdoCreateOneChildDeviceDynamic(
    _In_ WDFDEVICE  _Device,
    _In_ PWCHAR     _HardwareIds,
    _In_ size_t     _CchHardwareIds,
    _In_ ULONG      _SerialNo
    )

/*++

Routine Description:

    The trigger event has been signalled that a new device on the bus has arrived.

    We therefore create a description structure in stack, fill in information about
    the child device and call WdfChildListAddOrUpdateChildDescriptionAsPresent
    to add the device.

--*/

{
    PDO_IDENTIFICATION_DESCRIPTION Description;
    NTSTATUS         Status;

    PAGED_CODE ();

    //
    // Initialize the description with the information about the newly
    // plugged in device.
    //
    WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER_INIT(&Description.Header,
                                                     sizeof(Description));

    Description.SerialNo = _SerialNo;
    Description.CchHardwareIds = _CchHardwareIds;
    Description.HardwareIds = _HardwareIds;

    //
    // Call the framework to add this child to the childlist. This call
    // will internaly call our DescriptionCompare callback to check
    // whether this device is a new device or existing device. If
    // it's a new device, the framework will call DescriptionDuplicate to create
    // a copy of this description in nonpaged pool.
    // The actual creation of the child device will happen when the framework
    // receives QUERY_DEVICE_RELATION request from the PNP manager in
    // response to InvalidateDeviceRelations call made as part of adding
    // a new child.
    //
    Status = WdfChildListAddOrUpdateChildDescriptionAsPresent(WdfFdoGetDefaultChildList(_Device),
                                                              &Description.Header,
                                                               NULL); // AddressDescription

    if (Status == STATUS_OBJECT_NAME_EXISTS) {
        //
        // The description is already present in the list, the serial number is
        // not unique, return error.
        //
        Status = STATUS_INVALID_PARAMETER;
    }

    return Status;
}

#endif  // ifdef DYNAMIC_ENUM

NTSTATUS
FdoCreateOneChildDevice(
    _In_ WDFDEVICE  _Device,
    _In_ PWSTR      _HardwareIds,
    _In_ ULONG      _SerialNo
    )
/*++

Routine Description:

    Create a new PDO, initialize it, add it to the list of PDOs for this
    FDO bus.

Arguments:

    _Device - WDF device object

    _HardwareIDs - hardware Id for a device

    _SerialNo - Unique ID for a child DO

Returns:

    Status

--*/
{
    NTSTATUS         Status = STATUS_SUCCESS;
    BOOLEAN          IsUnique = TRUE;
    WDFDEVICE        ChildDevice;
    PPDO_EXTENSION   PdoExtension;
    PFDO_EXTENSION   FdoExtension;

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP, ("+ FdoCreateOneChildDevice() HWID: %S", _HardwareIds));

    //
    // First make sure that we don't already have another device with the
    // same serial number.
    // Framework creates a collection of all the child devices we have
    // created so far. So acquire the handle to the collection and lock
    // it before walking the item.
    //
    FdoExtension = FdoGetExtension(_Device);
    ChildDevice = NULL;

    //
    // We need an additional lock to synchronize addition because
    // WdfFdoLockStaticChildListForIteration locks against anyone immediately
    // updating the static child list (the changes are put on a queue until the
    // list has been unlocked).  This type of lock does not enforce our concept
    // of unique IDs on the bus (ie SerialNo).
    //
    // Without our additional lock, 2 threads could execute this function, both
    // find that the requested SerialNo is not in the list and attempt to add
    // it.  If that were to occur, 2 PDOs would have the same unique SerialNo,
    // which is incorrect.
    //
    // We must use a passive level lock because you can only call WdfDeviceCreate
    // at PASSIVE_LEVEL.
    //
    WdfWaitLockAcquire(FdoExtension->ChildLock, NULL);
    WdfFdoLockStaticChildListForIteration(_Device);

    while ((ChildDevice = WdfFdoRetrieveNextStaticChild(_Device,
                                                        ChildDevice,
                                                        WdfRetrieveAddedChildren)) != NULL) {
        //
        // WdfFdoRetrieveNextStaticChild returns reported and to be reported
        // children (ie children who have been added but not yet reported to PNP).
        //
        // A surprise removed child will not be returned in this list.
        //
        PdoExtension = PdoGetExtension(ChildDevice);

        //
        // It's okay to plug in another device with the same serial number
        // as long as the previous one is in a surprise-removed state. The
        // previous one would be in that state after the device has been
        // physically removed, if somebody has an handle open to it.
        //
        if (_SerialNo == PdoExtension->SerialNo) {
            IsUnique = FALSE;
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
    }

    if (IsUnique) {
        //
        // Create a new child device.  It is OK to create and add a child while
        // the list locked for enumeration.  The enumeration lock applies only
        // to enumeration, not addition or removal.
        //
        Status = PdoCreate(_Device, _HardwareIds, _SerialNo);
    }

    WdfFdoUnlockStaticChildListFromIteration(_Device);
    WdfWaitLockRelease(FdoExtension->ChildLock);

    DoTrace(LEVEL_INFO, TFLAG_PNP, ("- FdoCreateOneChildDevice() %!STATUS!", Status));

    return Status;
}

NTSTATUS
FdoRemoveOneChildDevice(
    WDFDEVICE   _Device,
    ULONG       _SerialNo
    )
/*++

Routine Description:

    The application has told us a device has departed from the bus.

    We therefore need to flag the PDO as no longer present
    and then tell Plug and Play about it.

Arguments:

    _Device - WDF device object

    _SerialNo - Unique ID for a child DO

Returns:

    Status

--*/

{
    PPDO_EXTENSION  PdoExtension;
    BOOLEAN         Found = FALSE;
    BOOLEAN         PlugOutAll;
    WDFDEVICE       ChildDevice;
    NTSTATUS        Status = STATUS_INVALID_PARAMETER;

    PAGED_CODE();

    PlugOutAll = (0 == _SerialNo) ? TRUE : FALSE;

    ChildDevice = NULL;

    WdfFdoLockStaticChildListForIteration(_Device);

    while ((ChildDevice = WdfFdoRetrieveNextStaticChild(_Device,
                                                        ChildDevice,
                                                        WdfRetrieveAddedChildren)) != NULL) {
        if (PlugOutAll) {

            Status = WdfPdoMarkMissing(ChildDevice);
            if(!NT_SUCCESS(Status)) {
                DoTrace(LEVEL_INFO, TFLAG_PNP, ("WdfPdoMarkMissing failed 0x%x\n", Status));
                break;
            }

            Found = TRUE;
        }
        else {
            PdoExtension = PdoGetExtension(ChildDevice);

            if (_SerialNo == PdoExtension->SerialNo) {

                Status = WdfPdoMarkMissing(ChildDevice);
                if(!NT_SUCCESS(Status)) {
                    DoTrace(LEVEL_INFO, TFLAG_PNP, ("WdfPdoMarkMissing failed 0x%x\n", Status));
                    break;
                }

                Found = TRUE;
                break;
            }
        }
    }

    WdfFdoUnlockStaticChildListFromIteration(_Device);

    if (Found) {
        Status = STATUS_SUCCESS;
    }

    return Status;
}

NTSTATUS
FdoCreateAllChildren(
    _In_  WDFDEVICE _Device
    )
/*++
Routine Description:

    The routine enables you to statically enumerate child device functions
    during start.

Arguments:

    _Device - WDF device object

Returns:

    Status

--*/
{
    NTSTATUS       Status;
    PFDO_EXTENSION FdoExtension;

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP, (" + FdoCreateAllChildren"));

    //
    // Bus driver enumerates all child devnode in this function.
    // Vendor Specific: retrieve all statically saved devnode info
    //     HWID, COMPATID, etc.
    //

    //
    // This sample code only enuemrate the Bluetooth function as the only
    // child device.
    //
    Status = FdoCreateOneChildDevice(_Device,
                                     BT_PDO_HARDWARE_IDS,
                                     BLUETOOTH_FUNC_IDS);

    FdoExtension = FdoGetExtension(_Device);
    if (NT_SUCCESS(Status)) {
        FdoExtension->IsRadioEnabled = TRUE;
    }

    return Status;
}


NTSTATUS
HlpInitializeFdoExtension(
    WDFDEVICE _Device
    )
/*++
Routine Description:

    This helper function initialize the device context.

Arguments:

    _Device - WDF Device object

Return Value:

    Status

--*/
{
    PFDO_EXTENSION        FdoExtension;
    WDF_OBJECT_ATTRIBUTES Attributes;
    NTSTATUS              Status;

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP,("+HlpInitializeFdoExtension"));

    FdoExtension = FdoGetExtension(_Device);
    FdoExtension->WdfDevice = _Device;

    //
    // Set Bluetooth (PDO) capabilities
    //    MaxAclTransferInSize - is used by the host to notify the Bluetooth controller
    //        in HCI_Host_Buffer_Size command to set the maximum  size of the data portion
    //        of an HCI ACL packet that will be sent from the controller to the host.
    //        BthMini will only send down an HCI read request with this data buffer size.
    //
    FdoExtension->BthXCaps.MaxAclTransferInSize = MAX_HCI_ACLDATA_SIZE;
    FdoExtension->BthXCaps.ScoSupport = ScoSupportHCIBypass;  // Only option
    FdoExtension->BthXCaps.MaxScoChannels = 1;           // Limit to 1 HCIBypass channel
    FdoExtension->BthXCaps.IsDeviceIdleCapable = TRUE;   // Disable Idle to S0 and wake
    FdoExtension->BthXCaps.IsDeviceWakeCapable = FALSE;  // Wake from Sx

    //
    // Preallocate Request
    //
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = _Device;

    FdoExtension->HardwareErrorDetected = FALSE;

    Status = WdfSpinLockCreate(&Attributes, &FdoExtension->QueueAccessLock);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" WdfSpinLockCreate failed %!STATUS!", Status));
        goto Exit;
    }

Exit:

    return Status;

}

VOID
FdoEvtDeviceDisarmWake(
    _In_  WDFDEVICE  _Device
    )
/*++
Routine Description:

    This function is invoked by the framework after the bus driver determines
    that an event has awakened the device, and after the bus driver subsequently
    completes the wait/wake IRP.

    This function perform any hardware operations that are needed to disable
    the device's ability to trigger a wake signal after the power has been lowered.

Arguments:

    _Device - WDF Device object

Return Value:

    VOID

--*/
{
    UNREFERENCED_PARAMETER(_Device);
    DoTrace(LEVEL_INFO, TFLAG_PNP,(" FdoEvtDeviceDisarmWake"));
}

NTSTATUS
FdoEvtDeviceArmWake(
    _In_  WDFDEVICE  _Device
    )
/*++
Routine Description:

    This function is invoked while the device is still in the D0 device power state,
    before the bus driver lowers the device's power state but after the framework
    has sent a wait/wake IRP on behalf of the driver.

Arguments:

    _Device - WDF Device object

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS Status = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(_Device);

    DoTrace(LEVEL_INFO, TFLAG_PNP,(" FdoEvtDeviceArmWake"));

    return Status;
}

NTSTATUS
FdoFindConnectResources(
    _In_ WDFDEVICE    _Device,
    _In_ WDFCMRESLIST _ResourcesRaw,
    _In_ WDFCMRESLIST _ResourcesTranslated
    )
/*++

Routine Description:

    This routine enuermates and finds specific connection resources and cache them.

Arguments:

    _Device - Supplies a handle to a framework device object.

    _ResourcesRaw - Supplies a handle to a collection of framework resource
        objects. This collection identifies the raw (bus-relative) hardware
        resources that have been assigned to the device.

    _ResourcesTranslated - Supplies a handle to a collection of framework
        resource objects. This collection identifies the translated
        (system-physical) hardware resources that have been assigned to the
        device. The resources appear from the CPU's point of view.

Return Value:

    NT Status code.

--*/

{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    PFDO_EXTENSION FdoExtension;
    ULONG Index;
    ULONG ResourceCount = 0;
    NTSTATUS Status;
    BOOLEAN MemoryIsFound = FALSE;
    BOOLEAN InterruptIsFound = FALSE;

    UNREFERENCED_PARAMETER(_ResourcesRaw);

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP,("+FdoFindConnectResources"));

    FdoExtension = FdoGetExtension(_Device);

    Status = STATUS_SUCCESS;

    //
    // Walk through the resource list and find and cache expected resources.
    //

    ResourceCount = WdfCmResourceListGetCount(_ResourcesTranslated);

    for (Index = 0; Index < ResourceCount; Index++)
    {
        Descriptor = WdfCmResourceListGetDescriptor(_ResourcesTranslated, Index);

        switch(Descriptor->Type)
        {
        case CmResourceTypeMemory:

            //
            // The registers of the UART that carries the radio.
            //

            MemoryIsFound = TRUE;
            FdoExtension->UartBase.QuadPart = Descriptor->u.Memory.Start.QuadPart;
            FdoExtension->UartLength = Descriptor->u.Memory.Length;

            DoTrace(LEVEL_INFO, TFLAG_PNP,(" UART registers at 0x%08x, %d bytes",
                (ULONG) Descriptor->u.Memory.Start.QuadPart, (ULONG) Descriptor->u.Memory.Length));
            break;

        case CmResourceTypeInterrupt:

            //
            // The interrupt of that UART.
            //

            InterruptIsFound = TRUE;
            FdoExtension->InterruptResource = *Descriptor;

            DoTrace(LEVEL_INFO, TFLAG_PNP,(" UART interrupt, vector %d, level %d",
                (ULONG) Descriptor->u.Interrupt.Vector, (ULONG) Descriptor->u.Interrupt.Level));
            break;

        default:
            DoTrace(LEVEL_INFO, TFLAG_PNP,(" Resource type %d not used.", Descriptor->Type));
            break;
        }

    }

    //
    // Expect to find the UART and its interrupt.
    //
    if (!MemoryIsFound || !InterruptIsFound)
    {
        Status = STATUS_NOT_FOUND;
    }

    DoTrace(LEVEL_INFO, TFLAG_PNP,("-FdoFindConnectResources ResourceCount %d, %!STATUS!", ResourceCount, Status));

    return Status;
}


NTSTATUS
FdoOpenDevice(
    _In_  WDFDEVICE _Device,
    _Out_ PBT_TRANSPORT *_pTransport
    )
/*++
Routine Description:

    Set up the wire to the radio: map the registers of the UART, connect its
    interrupt, and start the pump that carries the H5 link.

    Port note (Anbernic RG Vita Pro): the sample opens a serial port through
    a WDF IO target.  There is no serial driver for the UART of this board,
    so the driver talks to the UART itself.

Arguments:

    _Device - WDF Device object

    _pTransport - The transport that was set up

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS      Status;
    PFDO_EXTENSION FdoExtension;
    PBT_TRANSPORT Transport = NULL;

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP,("+FdoOpenDevice"));

    FdoExtension = FdoGetExtension(_Device);

    Status = BtTransportCreate(_Device,
                               FdoExtension->UartBase,
                               FdoExtension->UartLength,
                               &Transport);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" BtTransportCreate failed %!STATUS!", Status));
        goto Exit;
    }

    Status = BtTransportConnectInterrupt(Transport, &FdoExtension->InterruptResource);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" BtTransportConnectInterrupt failed %!STATUS!", Status));
        BtTransportDelete(Transport);
        goto Exit;
    }

    BtTransportSetPacketCallback(Transport, BtPacketReceived, _Device);

    Status = BtTransportStart(Transport);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" BtTransportStart failed %!STATUS!", Status));
        BtTransportDelete(Transport);
        goto Exit;
    }

    FdoExtension->Transport = Transport;
    *_pTransport = Transport;

Exit:

    DoTrace(LEVEL_INFO, TFLAG_PNP, ("-FdoOpenDevice %!STATUS!", Status));

    return Status;
}


VOID
FdoCloseDevice(
    _In_ PFDO_EXTENSION FdoExtension
    )
/*++
Routine Description:

    Take the wire to the radio down again.

Arguments:

    FdoExtension - Device context

Return Value:

    None.

--*/
{
    if (FdoExtension->Transport != NULL)
    {
        BtTransportDelete(FdoExtension->Transport);
        FdoExtension->Transport = NULL;
    }
}

NTSTATUS
FdoSetIdleSettings(
    _In_  WDFDEVICE _Device,
    _In_  IDLE_CAP_STATE   _IdleCapState
    )
/*++
Routine Description:

    This function defines how device idle (Dx) is support while system is in
    (S0) for the Serial Hci device (not its child node, which is supported
    in the PDO).

    If its Enuemrator is "ROOT" (in the case of using a Bluetooth dev board),
    its Idle support is IdleCannotWakeFromS0.  Its power capabilities are
    limited to D0 and D3; it is basically on or off, and there is no Idle
    while in S0.

    Vendor: If its Enumerator is ACPI, then it might be possible to support
    idle while in S0. This is vendor specific.

Arguments:

    _Device - WDF Device object

    IDLE_CAP_STATE - The idle capability state to enter

Return Value:

    NTSTATUS

--*/
{
    WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS  IdleSettings;
    NTSTATUS  Status = STATUS_SUCCESS;
    BOOLEAN AssignS0IdleSettings = TRUE;

    DoTrace(LEVEL_INFO, TFLAG_PNP,("+FdoSetIdleSettings"));

    switch (_IdleCapState)
    {
    case IdleCapActiveOnly:

        //
        // By default ACPI supports D0 active, and idle to D3 without remote wake.
        // While in D3, only host (e.g. IO request) can wake the device to D0.
        //
        WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS_INIT(&IdleSettings,
                                                   IdleCannotWakeFromS0);

        // Low Dx state to enter after IdleTimeout has expired and Idle is enabled.
        IdleSettings.DxState         = PowerDeviceD3;
        IdleSettings.IdleTimeout     = IdleTimeoutDefaultValue;     // Use default (~5 seconds)
        IdleSettings.IdleTimeoutType = DriverManagedIdleTimeout;    // Driver is in control (typically for out of SoC).

        // Idle to DxState is not initially disable, and do not allow user control to enable it (as this is active only).
        IdleSettings.UserControlOfIdleSettings = IdleDoNotAllowUserControl;
        IdleSettings.Enabled         = WdfFalse;

        // Do not wake from D3 to D0 due to system wake (Sx to S0); ie only host app can wake.
        IdleSettings.PowerUpIdleDeviceOnSystemWake = WdfFalse;
        break;

    case IdleCapCanWake:

        //
        // If it has a child PDO and there is a controller (GPIO) being configured to support wake,
        // this state can be supported.
        //
        // Vendor: in order to support idle in S0 for this ACPI enumerated device, specify that the device
        // can wake in S0.  For example, if it can wake from D2 in S0, this should be set in its device section:
        //
        //    Name(_S0W, 0x2)
        //
        // Additionally, the wake interrupt, e.g. HOST_WAKE, will need to be known by ACPI (instead of exposing
        // it directly to this driver as system resource); so that, ACPI will do the arming and wake on this
        // driver's behalf  with Dx state transition.
        //

        WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS_INIT(&IdleSettings,
                                                   IdleCanWakeFromS0);

        // Low Dx state to enter after IdleTimeout has expired and Idle is enabled.
        IdleSettings.DxState         = PowerDeviceD2;
        IdleSettings.IdleTimeout     = 0;                           // May want to enter D2 immediately and invoke arm wake callback.
        IdleSettings.IdleTimeoutType = DriverManagedIdleTimeout;    // Driver is in control (typically for out of SoC).

        // Idle to DxState is initially enable, but allow user control as well (e.g to turn off idle support).
        IdleSettings.UserControlOfIdleSettings = IdleAllowUserControl;
        IdleSettings.Enabled         = WdfTrue;

        //
        // Note: wiil invoke EvtDeviceArmWakeFromS0 callback  before entering DxState;
        // Driver can arm for HOST_WAKE interrrupt in the callback.
        //
        break;

    case IdleCapCanTurnOff:

        //
        // If there is no child PDO (e.g. in Radio off mode), in effect the BT radio can be turned off
        // to enter D3 state.  All unused controllers (e.g. GPIO) can be turned off, also
        // the Bluetooth function block.  While in D3 state, only host can wake the device.
        //
        // Here is one approach to prevent the FDO from entering DxState while its PDO is in Dx and there is no pending IO:
        //
        // The PDO can hold a reference on its parent to prevent the parent from going into DxState. This is done in
        // PrepareHardware with WdfDeviceStopIdle() and releasing that reference
        // in the PDO's ReleaseHardware with WdfDeviceResumeIdle(). This applies to the case when the PDO is disabled.
        // In the resource rebalancing case, the FDO may enter D3 shortly and then resume to D0.
        //

        WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS_INIT(&IdleSettings,
                                                   IdleCannotWakeFromS0);

        // Low Dx state to enter after IdleTimeout has expired and Idle is enabled.
        IdleSettings.DxState         = PowerDeviceD3;
        IdleSettings.IdleTimeout     = IdleTimeoutDefaultValue;
        IdleSettings.IdleTimeoutType = DriverManagedIdleTimeout;    // Driver is in control (typically for out of SoC).

        // Idle to DxState is initially enabled, but allow user control as well (e.g. do not turn off).
        IdleSettings.UserControlOfIdleSettings = IdleAllowUserControl;
        IdleSettings.Enabled         = WdfTrue;

         // Do not wake from D3 to D0 due to system wake (Sx to S0); ie only host app can wake.
        IdleSettings.PowerUpIdleDeviceOnSystemWake = WdfFalse;
        break;

    default:
        AssignS0IdleSettings = FALSE;
        break;
    }

    if (AssignS0IdleSettings)
    {
        Status = WdfDeviceAssignS0IdleSettings(_Device,
                                               &IdleSettings);
    }

    DoTrace(LEVEL_INFO, TFLAG_PNP,("-FdoSetIdleSettings %!STATUS!", Status));
    return Status;
}

NTSTATUS
FdoDevPrepareHardware(
    _In_  WDFDEVICE     _Device,
    _In_  WDFCMRESLIST  _ResourcesRaw,
    _In_  WDFCMRESLIST  _ResourcesTranslated
    )
/*++
Routine Description:

    This PnP CB function allocate hardware related resource allocation and
    perform device initialization.

Arguments:

    _Device - WDF Device object

    _ResourcesRaw - (Not referenced)

    _ResourcesTranslated - (Not referenced)

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS       Status;
    PFDO_EXTENSION FdoExtension;
    PBT_TRANSPORT  Transport = NULL;

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP,("+FdoDevPrepareHardware"));

    FdoExtension = FdoGetExtension(_Device);

    //
    // Find the registers and the interrupt of the UART that carries the radio.
    //
    Status = FdoFindConnectResources(_Device,
                                     _ResourcesRaw,
                                     _ResourcesTranslated);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" Failed to find the resources of the UART %!STATUS!", Status));
        goto Exit;
    }

    //
    // Initialize content of this device extension
    //
    Status = HlpInitializeFdoExtension(_Device);

    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" HlpInitializeFdoExtension failed %!STATUS!", Status));
        goto Exit;
    }

    //
    // Bring the wire to the radio up.
    //
    Status = FdoOpenDevice(_Device, &Transport);

    if (!NT_SUCCESS(Status) || Transport == NULL)
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" FdoOpenDevice failed %!STATUS!", Status));
        goto Exit;
    }

    //
    // Wait for the three wire link to come up.
    //
    Status = BtTransportWaitForLink(Transport, 5000);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" The H5 link did not come up %!STATUS!", Status));
        goto Exit;
    }

    DoTrace(LEVEL_INFO, TFLAG_PNP, (" The H5 link is up"));

    //
    // Send the firmware the radio needs.
    //
    Status = FdoDownloadFirmware(_Device);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" FdoDownloadFirmware failed %!STATUS!", Status));
        goto Exit;
    }

    FdoExtension->DeviceInitialized = TRUE;

    //
    // Set device's idle configuration if it is capable
    //
    Status = FdoSetIdleSettings(_Device,
                                IdleCapCanTurnOff);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" FdoSetIdleSettings failed %!STATUS!", Status));
        // goto Exit;
    }

    //
    // Perform static PDO enumertion by reading child device info saved in the registry.
    // But the info needs to be populated first by acquired supported device for supported
    // child devices.
    //
    Status = FdoCreateAllChildren(_Device);

Exit:

    DoTrace(LEVEL_INFO, TFLAG_PNP, ("-FdoDevPrepareHardware %!STATUS!", Status));

    return Status;
}


NTSTATUS
FdoDownloadFirmware(
    _In_ WDFDEVICE _Device
    )
/*++
Routine Description:

    Send the firmware the radio needs.  The file sits next to the driver,
    where the driver reads it.

Arguments:

    _Device - WDF Device object

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS  Status;
    PUCHAR    Firmware = NULL;
    ULONG     FirmwareLength = 0;

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP, ("+FdoDownloadFirmware"));

    Status = BtFileReadFromDriverDirectory(_Device, BTFIRMWARE_FILE_NAME, &Firmware, &FirmwareLength);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" Could not read the firmware %!STATUS!", Status));
        goto Exit;
    }

    DoTrace(LEVEL_INFO, TFLAG_PNP, (" Firmware %s, %d bytes", BTFIRMWARE_FILE_NAME, (ULONG) FirmwareLength));

    Status = BtFirmwareDownload(FdoGetExtension(_Device)->Transport, Firmware, FirmwareLength);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_PNP, (" BtFirmwareDownload failed %!STATUS!", Status));
        goto Exit;
    }

Exit:

    if (Firmware != NULL)
    {
        ExFreePoolWithTag(Firmware, 'pFwT');
    }

    DoTrace(LEVEL_INFO, TFLAG_PNP, ("-FdoDownloadFirmware %!STATUS!", Status));

    return Status;
}

NTSTATUS
FdoDevReleaseHardware(
    _In_  WDFDEVICE     _Device,
    _In_  WDFCMRESLIST  _ResourcesTranslated
    )
/*++
Routine Description:

    This PnP CB function free resource allocated in FdoDevPrepareHardware.

Arguments:

    _Device - WDF Device object

    _ResourcesTranslated - (Not referenced)

Return Value:

    NTSTATUS

--*/
{
    PFDO_EXTENSION FdoExtension;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(_ResourcesTranslated);

    DoTrace(LEVEL_INFO, TFLAG_PNP,("+PnpReleaseHardware"));

    FdoExtension = FdoGetExtension(_Device);

    FdoExtension->DeviceInitialized = FALSE;

    FdoCloseDevice(FdoExtension);

    return STATUS_SUCCESS;
}


NTSTATUS
FdoDevSelfManagedIoInit(
    _In_  WDFDEVICE  _Device
)
/*++
Routine Description:

    This PnP CB function is invoked once and will perform IO related resource allocation
    and start the read pump.

Arguments:

    _Device - WDF Device object

Return Value:

    NTSTATUS

--*/
{
    NTSTATUS       Status;
    PFDO_EXTENSION FdoExtension;

    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP,("+FdoDevSelfManagedIoInit"));

    //
    // Preallocate resources needed to perform read opeations
    //
    Status = ReadResourcesAllocate(_Device);

    if (!NT_SUCCESS(Status)) {
        DoTrace(LEVEL_ERROR, TFLAG_IO, (" ReadResourcesAllocate failed %!STATUS!", Status));
        goto Exit;
    }

Exit:

    return Status;
}

VOID
FdoDevSelfManagedIoCleanup(
    _In_  WDFDEVICE  _Device
    )
/*++
Routine Description:

    This PnP CB function is invoked once and will be used here to free resource
    that was alocated in its corresponding SelfMagedInit fucntion.

Arguments:

    _Device - WDF Device object

Return Value:

    none

--*/
{
    PAGED_CODE();

    DoTrace(LEVEL_INFO, TFLAG_PNP,("+FdoDevSelfManagedIoCleanup"));

    //
    // Cancel and free resources
    //
    ReadResourcesFree(_Device);

    return;
}

NTSTATUS
FdoDevD0Entry(
    _In_   WDFDEVICE              _Device,
    _In_   WDF_POWER_DEVICE_STATE _PreviousState
    )
/*++
Routine Description:

    This PnP CB function is invoked after device has enter D0 (working) state. Most
    of initilization of hardware is already performed in PrepareHardware CB but will
    be performed again if the device was resume from non-D0 state.

Arguments:

    _Device - WDF Device object

    PreviousState - Next power state it is entering from D0

Return Value:

    NTSTATUS

--*/
{
    PFDO_EXTENSION FdoExtension = FdoGetExtension(_Device);
    NTSTATUS       Status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(_PreviousState);

    DoTrace(LEVEL_INFO, TFLAG_UART, ("+FdoDevD0Entry"));

    // Reset error count upon resume to D0
    FdoExtension->OutOfSyncErrorCount = 0;

    // Initialize serial port settings if re-enter D0
    if (!IsDeviceInitialized(FdoExtension)) {

        PBT_TRANSPORT  Transport = FdoExtension->Transport;

        if (Transport != NULL) {

            //
            // The registers of the UART do not necessarily survive a
            // suspend, because the clock of the block is gated while the
            // system is asleep.  The speed and the character format are
            // written again, so that the radio is spoken to in the same way
            // after a resume as before it.
            //
            BtUartConfigure(Transport->Uart, BTTRANSPORT_BAUD_RATE, TRUE);
            BtUartFlush(Transport->Uart);
            BtUartEnableReceive(Transport->Uart);
        }

        //
        // The radio keeps its state across a suspend as long as it stays
        // powered, and the firmware of this board leaves it powered, so the
        // transport does not have to be set up again here.  The link is not
        // synchronised again either: the radio would answer the sync
        // request, but its own sequence numbers would no longer be the ones
        // it expects, and the link would break in a way that is harder to
        // recover from than the one it replaces.
        //
        FdoExtension->DeviceInitialized = TRUE;
    }

Done:

    DoTrace(LEVEL_INFO, TFLAG_UART, ("-FdoDevD0Entry %!STATUS!", Status));

    return Status;
}

NTSTATUS
FdoDevD0Exit(
    _In_   WDFDEVICE              _Device,
    _In_   WDF_POWER_DEVICE_STATE _TargetState
    )
/*++
Routine Description:

    This PnP CB function is invoked when device has exited D0 (working) state.
    It stops the queue and can be restarted later, and mark the device uninitialize
    and will be initialized again when resumes to D0.

Arguments:

    _Device - WDF Device object

    _TargetState - Next power state it is entering from D0

Return Value:

    NTSTATUS

--*/
{
    PFDO_EXTENSION FdoExtension = FdoGetExtension(_Device);

    PAGED_CODE();

    UNREFERENCED_PARAMETER(_TargetState);

    DoTrace(LEVEL_INFO, TFLAG_UART, ("+FdoDevD0Exit D0-> D%d", _TargetState-WdfPowerDeviceD0));

    //
    // The radio keeps running while the system is suspended, so the
    // transport stays as it is; only the flag that says the device is ready
    // is cleared.
    //
    FdoExtension->DeviceInitialized = FALSE;

    DoTrace(LEVEL_INFO, TFLAG_UART, ("-FdoDevD0Exit"));

    return STATUS_SUCCESS;
}

NTSTATUS
HCIContextValidate(
    ULONG _Index,
    PBTHX_HCI_READ_WRITE_CONTEXT _HCIContext
    )
/*++
Routine Description:

    This function validate the incoming data context and print out (WPP) trace.

Arguments:

    _Index - count number of HCI command/event/data that has been completed (0 based).
    _HCIContext - Context to be valdiated

Return Value:

    NTSTATUS - STATUS_SUCCESS or STATUS_INVALID_PARAMETER

--*/
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    DoTrace(LEVEL_INFO, TFLAG_HCI,("+HCIContextValidate"));

    switch ((BTHX_HCI_PACKET_TYPE) _HCIContext->Type)
    {
    case HciPacketCommand:
        {
            PHCI_COMMAND_PACKET HciCommand = (PHCI_COMMAND_PACKET) _HCIContext->Data;
            DoTrace(LEVEL_INFO, TFLAG_HCI, (" -> HCI Command [%d] OpCode: 0x%x, nParams: %d ---->",
                _Index,
                HciCommand->Opcode,
                HciCommand->ParamsCount));

            for (Index = 0; Index < MinToPrint((ULONG) HciCommand->ParamsCount, MAX_COMMAND_PARAMS_TO_DISPLAY); Index++)
            {
                DoTrace(LEVEL_INFO, TFLAG_HCI, ("    [%d] 0x%.2x",
                    Index, HciCommand->Params[Index]));
            }

            if (!WithinRange(MIN_HCI_CMD_SIZE, _HCIContext->DataLen, MAX_HCI_CMD_SIZE))
            {
                Status = STATUS_INVALID_PARAMETER;
                DoTrace(LEVEL_ERROR, TFLAG_HCI,(" HciPacketCommand %!STATUS!", Status));
                break;
            }
        }
        break;

    case HciPacketEvent:
        {
            PHCI_EVENT_PACKET HciEvent = (PHCI_EVENT_PACKET) _HCIContext->Data;
            DoTrace(LEVEL_INFO, TFLAG_HCI, (" <- HCI Event [%d] EventCode: 0x%x (%S), nParams: %d",
                    _Index,
                    HciEvent->EventCode,
                    HciEvent->EventCode == CommandComplete ? L"Complete" :
                    HciEvent->EventCode == CommandStatus ? L"Status(Async)!!" : L"??",
                    HciEvent->ParamsCount));

            // Note if CommandStatus is returned, there will be another event to complete this command.

            for (Index = 0; Index < MinToPrint((ULONG) HciEvent->ParamsCount, MAX_EVENT_PARAMS_TO_DISPLAY); Index++)
            {
                DoTrace(LEVEL_VERBOSE, TFLAG_HCI, ("    [%d] 0x%.2x",
                        Index, HciEvent->Params[Index]));
            }

            if (!WithinRange(MIN_HCI_EVENT_SIZE, _HCIContext->DataLen, MAX_HCI_EVENT_SIZE))
            {
                Status = STATUS_INVALID_PARAMETER;
                DoTrace(LEVEL_ERROR, TFLAG_HCI,(" HciPacketEvent %!STATUS!", Status));
                break;
            }
        }
        break;

    case HciPacketAclData:
        {
            PHCI_ACLDATA_PACKET AclData = (PHCI_ACLDATA_PACKET) _HCIContext->Data;
            DoTrace(LEVEL_INFO, TFLAG_HCI, (" HCI Data [%d] (Handle:0x%x, PB:%x, BC:%x, Length:%d)",
                _Index,
                AclData->ConnectionHandle,
                AclData->PBFlag,
                AclData->BCFlag,
                AclData->DataLength));

            for (Index = 0; Index < (ULONG) (AclData->DataLength > 8 ? 8 : AclData->DataLength); Index++)
            {
                DoTrace(LEVEL_VERBOSE, TFLAG_HCI, ("    [%d] 0x%.2x",
                        Index, AclData->Data[Index]));
            }

            if (!WithinRange(1, AclData->DataLength, MAX_HCI_ACLDATA_SIZE))
            {
                Status = STATUS_INVALID_PARAMETER;
                DoTrace(LEVEL_ERROR, TFLAG_HCI,(" HciPacketAclData data (%d) exceeds its max %d, %!STATUS!",
                        AclData->DataLength, MAX_HCI_ACLDATA_SIZE, Status));
                break;
            }
        }
        break;

    default:
        DoTrace(LEVEL_ERROR, TFLAG_HCI, (" Packet type %d unexpected!", _HCIContext->Type));
        Status = STATUS_INVALID_PARAMETER;
        break;
    }

    NT_ASSERT(NT_SUCCESS(Status) && L"Invlaid data is detected!");

    DoTrace(LEVEL_INFO, TFLAG_HCI,("-HCIContextValidate %!STATUS!", Status));

    return Status;
}


NTSTATUS
FdoWriteDeviceIO(
    _In_  WDFREQUEST      _RequestFromBthport,
    _In_  WDFDEVICE       _Device,
    _In_  PFDO_EXTENSION  _FdoExtension,
    _In_  PBTHX_HCI_READ_WRITE_CONTEXT _HCIContext
    )
/*++

Routine Description:

    This function send an HCI packet to target device.

Arguments:

    _RequestFromBthport - Request from upper layer that initiate this transfer
    _Device - WDF Device Object
    _FdoExtension - Device's context
    _HCIContext - Context used to process this HCI

Return Value:

    NTSTATUS

--*/
{
    WDFMEMORY   ReqOutMemory = NULL;
    PULONG      OutBuffer = NULL;
    size_t      OutBufferSize = 0;
    ULONG       BytesWritten = 0;
    NTSTATUS    Status;
    PBT_TRANSPORT Transport;

    DoTrace(LEVEL_INFO, TFLAG_DATA,("+FdoWriteDeviceIO"));

    Status = STATUS_SUCCESS;

    if (!IsDeviceInitialized(_FdoExtension))
    {
        Status = STATUS_DEVICE_NOT_READY;
        DoTrace(LEVEL_ERROR, TFLAG_IO, (" FdoWriteDeviceIO: cannot attach IO %!STATUS!", Status));
        goto Complete;
    }

    Transport = _FdoExtension->Transport;
    if (Transport == NULL)
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto Complete;
    }

    if (_HCIContext->Type == (UCHAR) HciPacketCommand)
    {
        InterlockedIncrement(&_FdoExtension->CntCommandCompleted);
    }
    else
    {
        InterlockedIncrement(&_FdoExtension->CntWriteDataCompleted);
    }

    //
    // The packet type travels in the header of the transport frame, not in
    // the data itself, so only the payload goes to the radio.
    //
    Status = BtTransportSend(Transport,
                             _HCIContext->Type,
                             (PUCHAR) &_HCIContext->Data,
                             _HCIContext->DataLen);
    if (!NT_SUCCESS(Status))
    {
        DoTrace(LEVEL_ERROR, TFLAG_IO, (" BtTransportSend failed %!STATUS!", Status));
        goto Complete;
    }

    //
    // Tell the caller how many bytes of the packet went out.
    //
    Status = WdfRequestRetrieveOutputMemory(_RequestFromBthport, &ReqOutMemory);
    if (NT_SUCCESS(Status))
    {
        OutBuffer = (PULONG) WdfMemoryGetBuffer(ReqOutMemory, &OutBufferSize);
        if (OutBufferSize >= sizeof(ULONG))
        {
            *OutBuffer = _HCIContext->DataLen;
            BytesWritten = sizeof(ULONG);
        }
    }

Complete:

    //
    // The request is completed here, so the caller is told that it is taken
    // care of: STATUS_PENDING is a success code, so it does not complete it
    // a second time.
    //
    WdfRequestCompleteWithInformation(_RequestFromBthport, Status, BytesWritten);

    DoTrace(LEVEL_INFO, TFLAG_IO, ("-FdoWriteDeviceIO %!STATUS!", Status));

    return STATUS_PENDING;
}

VOID
FdoIoQuDeviceControl(
    _In_  WDFQUEUE     _Queue,
    _In_  WDFREQUEST   _Request,
    _In_  size_t       _OutputBufferLength,
    _In_  size_t       _InputBufferLength,
    _In_  ULONG        _IoControlCode
    )
/*++

Routine Description:

    This routine is the dispatch routine for device control requests.

Arguments:

    _Queue - Handle to the framework queue object that is associated
            with the I/O request.
    _Request - Handle to a framework request object.

    _OutputBufferLength - length of the request's output buffer,
                        if an output buffer is available.
    _InputBufferLength - length of the request's input buffer,
                        if an input buffer is available.

    _IoControlCode - the driver-defined or system-defined I/O control code
                    (IOCTL) that is associated with the request.

Return Value:

   VOID

--*/
{
    WDFMEMORY   ReqInMemory = NULL, ReqOutMemory = NULL;
    PVOID   InBuffer = NULL, OutBuffer = NULL;
    size_t  InBufferSize = 0, OutBufferSize = 0;
    PFDO_EXTENSION   FdoExtension;
    NTSTATUS    Status = STATUS_SUCCESS;
    WDFDEVICE   Device;
    BOOLEAN CompleteRequest = FALSE;
    ULONG ControlCode = (_IoControlCode & 0x00003ffc) >> 2;
    BTHX_HCI_PACKET_TYPE PacketType;
    PBTHX_HCI_READ_WRITE_CONTEXT HCIContext;

    DoTrace(LEVEL_INFO, TFLAG_IOCTL,("+IoDeviceControl - InBufLen:%d, OutBufLen:%d",
        (ULONG) _InputBufferLength, (ULONG) _OutputBufferLength));

    Device = WdfIoQueueGetDevice(_Queue);

    FdoExtension = FdoGetExtension(Device);

    if (_InputBufferLength)
    {
        Status = WdfRequestRetrieveInputMemory(_Request, &ReqInMemory);
        if (NT_SUCCESS(Status))
        {
            InBuffer = WdfMemoryGetBuffer(ReqInMemory, &InBufferSize);
        }
    }

    if (_OutputBufferLength)
    {
        Status = WdfRequestRetrieveOutputMemory(_Request, &ReqOutMemory);
        if (NT_SUCCESS(Status))
        {
            OutBuffer = WdfMemoryGetBuffer(ReqOutMemory, &OutBufferSize);
        }
    }

    switch (_IoControlCode)
    {
    case IOCTL_BTHX_WRITE_HCI:
        DoTrace(LEVEL_INFO, TFLAG_IOCTL,(" IOCTL_BTHX_WRITE_HCI ---------->"));
        // Validate input and output parameters
        if (!InBuffer || InBufferSize < sizeof(BTHX_HCI_READ_WRITE_CONTEXT) ||
            !OutBuffer || OutBufferSize != sizeof(BTHX_HCI_PACKET_TYPE))
        {
            Status = STATUS_INVALID_PARAMETER;
            DoTrace(LEVEL_ERROR, TFLAG_IOCTL,(" IOCTL_BTHX_WRITE_HCI %!STATUS!", Status));
            break;
        }

        HCIContext = (PBTHX_HCI_READ_WRITE_CONTEXT) InBuffer;

        PacketType = (BTHX_HCI_PACKET_TYPE) HCIContext->Type;

        if (!BTHX_VALID_WRITE_PACKET_TYPE(PacketType))
        {
            Status = STATUS_INVALID_PARAMETER;
            DoTrace(LEVEL_ERROR, TFLAG_IOCTL,(" Mismach Write HCI packet type and IOCTL %!STATUS!", Status));
            break;
        }

        if (PacketType == HciPacketCommand)
        {
            InterlockedIncrement(&FdoExtension->CntCommandReq);
        }
        else
        {
            InterlockedIncrement(&FdoExtension->CntWriteDataReq);
        }

        Status = FdoWriteDeviceIO(_Request,
                                  Device,
                                  FdoExtension,
                                  HCIContext);
        break;

    case IOCTL_BTHX_READ_HCI:
        DoTrace(LEVEL_INFO, TFLAG_IOCTL,(" IOCTL_BTHX_READ_HCI <----------"));
        // Validate input and output parameters
        if (!InBuffer || InBufferSize != sizeof(BTHX_HCI_PACKET_TYPE) ||
            !OutBuffer || OutBufferSize < sizeof(BTHX_HCI_READ_WRITE_CONTEXT))
        {
            Status = STATUS_INVALID_PARAMETER;
            DoTrace(LEVEL_ERROR, TFLAG_IOCTL,(" IOCTL_BTHX_READ_HCI %!STATUS!", Status));
            break;
        }

        PacketType = *((BTHX_HCI_PACKET_TYPE *) InBuffer);

        if (!BTHX_VALID_READ_PACKET_TYPE(PacketType))
        {
            Status = STATUS_INVALID_PARAMETER;
            DoTrace(LEVEL_ERROR, TFLAG_IOCTL,(" IOCTL_BTHX_READ_HCI %!STATUS!", Status));
            break;
        }

        if (PacketType == HciPacketEvent)
        {
            WdfSpinLockAcquire(FdoExtension->QueueAccessLock);
              // Queue the new request to preserve sequential order
              Status = WdfRequestForwardToIoQueue(_Request, FdoExtension->ReadEventQueue);
              if (NT_SUCCESS(Status))
              {
                  InterlockedIncrement(&FdoExtension->EventQueueCount);
                  InterlockedIncrement(&FdoExtension->CntEventReq);
              }
            WdfSpinLockRelease(FdoExtension->QueueAccessLock);

            if (NT_SUCCESS(Status))
            {
                Status = ReadRequestComplete(FdoExtension,
                                             HciPacketEvent,
                                             0, NULL,
                                             FdoExtension->ReadEventQueue,
                                             &FdoExtension->EventQueueCount,
                                             &FdoExtension->ReadEventList,
                                             &FdoExtension->EventListCount);
            }

        }
        else if (PacketType == HciPacketAclData)
        {
            WdfSpinLockAcquire(FdoExtension->QueueAccessLock);
              // Queue the new request to preserve sequential order
              Status = WdfRequestForwardToIoQueue(_Request, FdoExtension->ReadDataQueue);
              if (NT_SUCCESS(Status))
              {
                  InterlockedIncrement(&FdoExtension->DataQueueCount);
                  InterlockedIncrement(&FdoExtension->CntReadDataReq);
              }
            WdfSpinLockRelease(FdoExtension->QueueAccessLock);

            if (NT_SUCCESS(Status))
            {
                Status = ReadRequestComplete(FdoExtension,
                                             HciPacketAclData,
                                             0, NULL,
                                             FdoExtension->ReadDataQueue,
                                             &FdoExtension->DataQueueCount,
                                             &FdoExtension->ReadDataList,
                                             &FdoExtension->DataListCount);
            }
        }
        else
        {
            Status = STATUS_INVALID_PARAMETER;
            DoTrace(LEVEL_ERROR, TFLAG_IOCTL,(" IOCTL_BTHX_READ_HCI %!STATUS!", Status));
            break;
        }
        break;

    case IOCTL_BTHX_GET_VERSION:
        CompleteRequest = TRUE;
        DoTrace(LEVEL_INFO, TFLAG_IOCTL,("IOCTL_BTHX_GET_VERSION"));

        if (OutBuffer && OutBufferSize >= sizeof(BTHX_VERSION))
        {
            RtlCopyMemory(OutBuffer, &Microsoft_BTHX_DDI_Version, sizeof(BTHX_VERSION));
            WdfRequestCompleteWithInformation(_Request, Status, sizeof(BTHX_VERSION));
            return;
        }
        else
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        break;

    case IOCTL_BTHX_SET_VERSION:
        CompleteRequest = TRUE;
        DoTrace(LEVEL_INFO, TFLAG_IOCTL,("IOCTL_BTHX_SET_VERSION"));

        if (InBuffer && InBufferSize >= sizeof(BTHX_VERSION))
        {
            BTHX_VERSION SupportedVersion = *((BTHX_VERSION *)InBuffer);

            DoTrace(LEVEL_INFO, TFLAG_IOCTL,("IOCTL_BTHX_SET_VERSION 0x%x", SupportedVersion.Version));

            WdfRequestComplete(_Request, Status);
            return;
        }
        else
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        break;

    case IOCTL_BTHX_QUERY_CAPABILITIES:
        CompleteRequest = TRUE;
        DoTrace(LEVEL_INFO, TFLAG_IOCTL,("IOCTL_BTHX_QUERY_CAPABILITIES"));

        if (OutBuffer && OutBufferSize >= sizeof(BTHX_CAPABILITIES))
        {
            BTHX_CAPABILITIES *pCaps = (BTHX_CAPABILITIES *) OutBuffer;

            RtlCopyMemory(pCaps, &FdoExtension->BthXCaps, sizeof(BTHX_CAPABILITIES));
            WdfRequestCompleteWithInformation(_Request, Status, sizeof(BTHX_CAPABILITIES));
            return;
        }
        else
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        break;

    //
    // This IOCTL is used to support radio on/off feature by doing the following
    //    1. Power up/down the Bluetooth radio function, and
    //    2. Add/remove a PDO for Bluetooth devnode;
    //
    case IOCTL_BUSENUM_SET_RADIO_ONOFF_VENDOR_SPECFIC:
        CompleteRequest = TRUE;
        DoTrace(LEVEL_INFO, TFLAG_IOCTL,("IOCTL_BUSENUM_SET_RADIO_ONOFF_VENDOR_SPECFIC"));
        if (InBuffer && InBufferSize >= sizeof(BOOLEAN)) {
            BOOLEAN IsRadioEnabled = *((BOOLEAN *) InBuffer);

            if (IsRadioEnabled) {
                if (!FdoExtension->IsRadioEnabled) {

                    //
                    // 1. Power up the Bluetooth function of this device;
                    //
                    Status = DevicePowerOn(Device);

                    if (NT_SUCCESS(Status)) {

                        //
                        // 2. Create a PDO for the Bluetooth devnode;
                        //
                        Status = FdoCreateOneChildDevice(Device,
                                                         BT_PDO_HARDWARE_IDS,
                                                         BLUETOOTH_FUNC_IDS);
                        if (NT_SUCCESS(Status)) {
                            FdoExtension->IsRadioEnabled = TRUE;
                        }
                    }
                    DoTrace(LEVEL_INFO, TFLAG_IOCTL,(" EnableRadio %!STATUS!", Status));
                }
                else {
                    Status = STATUS_SUCCESS;
                    DoTrace(LEVEL_WARNING, TFLAG_IOCTL,(" Already enabled!"));
                }
            }
            else {
                if (FdoExtension->IsRadioEnabled) {

                    //
                    // 1. Remove the PDO for the Bluetooth devnode;
                    //
                    Status = FdoRemoveOneChildDevice(Device,
                                                     BLUETOOTH_FUNC_IDS);
                    if (NT_SUCCESS(Status)) {
                        FdoExtension->IsRadioEnabled = FALSE;

                        //
                        // 2. Power down the Bluetooth function (at least the antenna) of this device;
                        //
                        Status = DevicePowerOff(Device);
                    }

                    DoTrace(LEVEL_INFO, TFLAG_IOCTL,(" DisableRadio %!STATUS!", Status));
                }
                else {
                    Status = STATUS_SUCCESS;
                    DoTrace(LEVEL_WARNING, TFLAG_IOCTL,(" Already disabled!"));
                }
            }
        }
        else {
            Status = STATUS_INVALID_PARAMETER;
        }
        break;

    default:
        DoTrace(LEVEL_INFO, TFLAG_IOCTL,(" IOCTL_(0x%x, Func %d)", _IoControlCode, ControlCode));
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    if (!NT_SUCCESS(Status) || CompleteRequest)
    {
        WdfRequestComplete(_Request, Status);
    }

    return;
}
