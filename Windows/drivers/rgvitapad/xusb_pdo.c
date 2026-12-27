/*
 * xusb_pdo.c - Virtual Xbox 360 wired controller PDO for inbox xusb22.sys
 *
 * Exposes a static child PDO advertising USB\VID_045E&PID_028E and compatible
 * ID USB\MS_COMP_XUSB10 so Windows' inbox xusb22.sys binds directly and
 * presents native XInput + DirectInput/HID gamepad interfaces.
 *
 * No usbd.lib dependency is needed: this PDO handles the internal USB IOCTLs
 * (IOCTL_INTERNAL_USB_SUBMIT_URB, GET_PORT_STATUS, RESET_PORT, ENABLE_PORT,
 * CYCLE_PORT, GET_HUB_COUNT) directly.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "rgvitapad.h"
#include <usb.h>
#include <usbdi.h>
#include <usbioctl.h>

#define RGPAD_XUSB_EP_IN          0x81U
#define RGPAD_XUSB_EP_OUT         0x02U
#define RGPAD_XUSB_PIPE_IN        ((USBD_PIPE_HANDLE)(ULONG_PTR)0x00810001ULL)
#define RGPAD_XUSB_PIPE_OUT       ((USBD_PIPE_HANDLE)(ULONG_PTR)0x00020002ULL)
#define RGPAD_XUSB_CONFIG_HANDLE  ((USBD_CONFIGURATION_HANDLE)(ULONG_PTR)0x00010001ULL)
#define RGPAD_XUSB_IFACE_HANDLE   ((USBD_INTERFACE_HANDLE)(ULONG_PTR)0x00010002ULL)

/* Standard Xbox 360 wired controller descriptors (VID 045E, PID 028E, rev 0114). */
static const UCHAR mXusbDeviceDescriptor[18] = {
    0x12,       /* bLength */
    0x01,       /* bDescriptorType = DEVICE */
    0x00, 0x02, /* bcdUSB = 2.00 */
    0xFF,       /* bDeviceClass = Vendor Specific */
    0xFF,       /* bDeviceSubClass */
    0xFF,       /* bDeviceProtocol */
    0x08,       /* bMaxPacketSize0 */
    0x5E, 0x04, /* idVendor  = 0x045E (Microsoft) */
    0x8E, 0x02, /* idProduct = 0x028E (Xbox 360 Controller) */
    0x14, 0x01, /* bcdDevice = 0x0114 */
    0x01,       /* iManufacturer */
    0x02,       /* iProduct */
    0x03,       /* iSerialNumber */
    0x01        /* bNumConfigurations */
};

static const UCHAR mXusbConfigDescriptor[48] = {
    /* Configuration descriptor (9 bytes) */
    0x09, 0x02, 0x30, 0x00, 0x01, 0x01, 0x00, 0xA0, 0xFA,
    /* Interface 0 descriptor (9 bytes): FF/5D/01, 2 endpoints */
    0x09, 0x04, 0x00, 0x00, 0x02, 0xFF, 0x5D, 0x01, 0x00,
    /* Xbox 360 vendor descriptor (16 bytes) */
    0x10, 0x21, 0x10, 0x01, 0x01, 0x24, 0x81, 0x14,
    0x03, 0x00, 0x03, 0x13, 0x02, 0x00, 0x03, 0x00,
    /* Endpoint 0x81 IN (7 bytes): Interrupt, 32 bytes, 4 ms */
    0x07, 0x05, 0x81, 0x03, 0x20, 0x00, 0x04,
    /* Endpoint 0x02 OUT (7 bytes): Interrupt, 32 bytes, 8 ms */
    0x07, 0x05, 0x02, 0x03, 0x20, 0x00, 0x08
};

static const UCHAR mXusbStrLang[] = {
    0x04, 0x03, 0x09, 0x04
};

static const UCHAR mXusbStrMfg[] = {
    20, 0x03,
    'M', 0, 'i', 0, 'c', 0, 'r', 0, 'o', 0, 's', 0, 'o', 0, 'f', 0, 't', 0
};

static const UCHAR mXusbStrProd[] = {
    22, 0x03,
    'C', 0, 'o', 0, 'n', 0, 't', 0, 'r', 0, 'o', 0, 'l', 0, 'l', 0, 'e', 0, 'r', 0
};

static const UCHAR mXusbStrSerial[] = {
    16, 0x03,
    '0', 0, '0', 0, '0', 0, '0', 0, '0', 0, '0', 0, '1', 0
};

/* MS OS 1.0 string descriptor (index 0xEE). */
static const UCHAR mXusbStrMsft[] = {
    18, 0x03,
    'M', 0, 'S', 0, 'F', 0, 'T', 0, '1', 0, '0', 0, '0', 0,
    0x90, 0x00
};

/* Standard Xbox 360 capabilities reply (vendor request 0x01, wValue 0x0100, wIndex 0x0000). */
static const UCHAR mXusbCapsReply[20] = {
    0x00, 0x14, 0xFF, 0xF7, 0xFF, 0xFF, 0xC0, 0xFF,
    0xC0, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00
};

typedef struct _RGPAD_XUSB_CONTEXT {
    WDFQUEUE            PendingInQueue;
    WDFSPINLOCK         StateLock;
    RGPAD_XINPUT_REPORT LatestReport;
    BOOLEAN             HasPendingReport;
    BOOLEAN             Configured;
    ULONG               FrameNumber;
} RGPAD_XUSB_CONTEXT, *PRGPAD_XUSB_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RGPAD_XUSB_CONTEXT, RgPadXusbGetContext)

static PVOID
RgPadUrbGetBuffer(
    _In_ PVOID TransferBuffer,
    _In_ PMDL  TransferBufferMDL
    )
{
    if (TransferBuffer != NULL) {
        return TransferBuffer;
    }
    if (TransferBufferMDL != NULL) {
        return MmGetSystemAddressForMdlSafe(TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute);
    }
    return NULL;
}

static VOID
RgPadXusbBuildReport(
    _In_ ULONG Buttons,
    _In_ const RGPAD_ANALOG_STATE *Analog,
    _Out_ RGPAD_XINPUT_REPORT *Out
    )
{
    UCHAR Lo = 0U;
    UCHAR Hi = 0U;

    RtlZeroMemory(Out, sizeof(*Out));
    Out->MessageType = 0x00U;
    Out->PacketSize  = (UCHAR)sizeof(*Out);

    if (Buttons & (1UL << RGPAD_BTN_DPAD_UP))    Lo |= 0x01U;
    if (Buttons & (1UL << RGPAD_BTN_DPAD_DOWN))  Lo |= 0x02U;
    if (Buttons & (1UL << RGPAD_BTN_DPAD_LEFT))  Lo |= 0x04U;
    if (Buttons & (1UL << RGPAD_BTN_DPAD_RIGHT)) Lo |= 0x08U;
    if (Buttons & (1UL << RGPAD_BTN_START))      Lo |= 0x10U;
    if (Buttons & (1UL << RGPAD_BTN_SELECT))     Lo |= 0x20U;
    if (Buttons & (1UL << RGPAD_BTN_THUMBL))     Lo |= 0x40U;
    if (Buttons & (1UL << RGPAD_BTN_THUMBR))     Lo |= 0x80U;

    if (Buttons & (1UL << RGPAD_BTN_L1))         Hi |= 0x01U;
    if (Buttons & (1UL << RGPAD_BTN_R1))         Hi |= 0x02U;
    if (Buttons & (1UL << RGPAD_BTN_HOME))       Hi |= 0x04U;
    if (Buttons & (1UL << RGPAD_BTN_A))          Hi |= 0x10U;
    if (Buttons & (1UL << RGPAD_BTN_B))          Hi |= 0x20U;
    if (Buttons & (1UL << RGPAD_BTN_X))          Hi |= 0x40U;
    if (Buttons & (1UL << RGPAD_BTN_Y))          Hi |= 0x80U;

    Out->ButtonsLo    = Lo;
    Out->ButtonsHi    = Hi;
    Out->LeftTrigger  = (Buttons & (1UL << RGPAD_BTN_L2)) ? 255U : Analog->LT;
    Out->RightTrigger = (Buttons & (1UL << RGPAD_BTN_R2)) ? 255U : Analog->RT;
    Out->ThumbLX      = Analog->LX;
    Out->ThumbLY      = Analog->LY;
    Out->ThumbRX      = Analog->RX;
    Out->ThumbRY      = Analog->RY;
}

static NTSTATUS
RgPadXusbCompleteInRequest(
    _In_ WDFREQUEST Request,
    _In_ const RGPAD_XINPUT_REPORT *Report
    )
{
    PIRP irp = WdfRequestWdmGetIrp(Request);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    PURB urb = (PURB)stack->Parameters.Others.Argument1;
    PVOID dst;
    ULONG copyLen;

    if (urb == NULL) {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    dst = RgPadUrbGetBuffer(urb->UrbBulkOrInterruptTransfer.TransferBuffer,
                            urb->UrbBulkOrInterruptTransfer.TransferBufferMDL);
    copyLen = urb->UrbBulkOrInterruptTransfer.TransferBufferLength;
    if (copyLen > sizeof(*Report)) {
        copyLen = sizeof(*Report);
    }

    if ((dst == NULL) && (copyLen > 0)) {
        urb->UrbHeader.Status = USBD_STATUS_INVALID_PARAMETER;
        WdfRequestComplete(Request, STATUS_INSUFFICIENT_RESOURCES);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (copyLen > 0) {
        RtlCopyMemory(dst, Report, copyLen);
    }

    urb->UrbBulkOrInterruptTransfer.TransferBufferLength = copyLen;
    urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
    WdfRequestComplete(Request, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static VOID
RgPadXusbTryFlushPending(
    _In_ PRGPAD_XUSB_CONTEXT Xusb
    )
{
    for (;;) {
        RGPAD_XINPUT_REPORT report;
        BOOLEAN             haveReport = FALSE;
        WDFREQUEST          req = NULL;
        NTSTATUS            status;

        WdfSpinLockAcquire(Xusb->StateLock);
        if (Xusb->HasPendingReport) {
            report = Xusb->LatestReport;
            haveReport = TRUE;
        }
        WdfSpinLockRelease(Xusb->StateLock);

        if (!haveReport) {
            break;
        }

        status = WdfIoQueueRetrieveNextRequest(Xusb->PendingInQueue, &req);
        if (!NT_SUCCESS(status)) {
            break;
        }

        WdfSpinLockAcquire(Xusb->StateLock);
        report = Xusb->LatestReport;
        Xusb->HasPendingReport = FALSE;
        WdfSpinLockRelease(Xusb->StateLock);

        (void)RgPadXusbCompleteInRequest(req, &report);
    }
}

static VOID
RgPadXusbAbortPendingQueue(
    _In_ PRGPAD_XUSB_CONTEXT Xusb
    )
{
    for (;;) {
        WDFREQUEST req = NULL;
        NTSTATUS status = WdfIoQueueRetrieveNextRequest(Xusb->PendingInQueue, &req);
        if (!NT_SUCCESS(status)) {
            break;
        }
        PIRP irp = WdfRequestWdmGetIrp(req);
        PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
        PURB urb = (PURB)stack->Parameters.Others.Argument1;
        if (urb != NULL) {
            urb->UrbHeader.Status = USBD_STATUS_CANCELED;
            if (urb->UrbHeader.Function == URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER) {
                urb->UrbBulkOrInterruptTransfer.TransferBufferLength = 0;
            }
        }
        WdfRequestComplete(req, STATUS_CANCELLED);
    }
}

static VOID
RgPadXusbFillInterface(
    _Inout_ PUSBD_INTERFACE_INFORMATION Iface
    )
{
    Iface->Class    = 0xFF;
    Iface->SubClass = 0x5D;
    Iface->Protocol = 0x01;
    Iface->InterfaceHandle = RGPAD_XUSB_IFACE_HANDLE;

    if (Iface->NumberOfPipes >= 1) {
        Iface->Pipes[0].MaximumPacketSize   = 32;
        Iface->Pipes[0].EndpointAddress     = RGPAD_XUSB_EP_IN;
        Iface->Pipes[0].Interval            = 4;
        Iface->Pipes[0].PipeType            = UsbdPipeTypeInterrupt;
        Iface->Pipes[0].PipeHandle          = RGPAD_XUSB_PIPE_IN;
        Iface->Pipes[0].MaximumTransferSize = 32;
        Iface->Pipes[0].PipeFlags           = 0;
    }
    if (Iface->NumberOfPipes >= 2) {
        Iface->Pipes[1].MaximumPacketSize   = 32;
        Iface->Pipes[1].EndpointAddress     = RGPAD_XUSB_EP_OUT;
        Iface->Pipes[1].Interval            = 8;
        Iface->Pipes[1].PipeType            = UsbdPipeTypeInterrupt;
        Iface->Pipes[1].PipeHandle          = RGPAD_XUSB_PIPE_OUT;
        Iface->Pipes[1].MaximumTransferSize = 32;
        Iface->Pipes[1].PipeFlags           = 0;
    }
}

static NTSTATUS
RgPadXusbCopyDescriptor(
    _In_ PURB Urb,
    _In_reads_bytes_(SrcLen) const UCHAR *Src,
    _In_ ULONG SrcLen
    )
{
    PVOID dst = RgPadUrbGetBuffer(Urb->UrbControlDescriptorRequest.TransferBuffer,
                                  Urb->UrbControlDescriptorRequest.TransferBufferMDL);
    ULONG maxLen = Urb->UrbControlDescriptorRequest.TransferBufferLength;
    ULONG copyLen = (SrcLen < maxLen) ? SrcLen : maxLen;

    if ((dst == NULL) && (copyLen > 0)) {
        Urb->UrbHeader.Status = USBD_STATUS_INVALID_PARAMETER;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (copyLen > 0) {
        RtlCopyMemory(dst, Src, copyLen);
    }
    Urb->UrbControlDescriptorRequest.TransferBufferLength = copyLen;
    Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
    return STATUS_SUCCESS;
}

static NTSTATUS
RgPadXusbHandleUrb(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ PURB Urb,
    _Out_ PBOOLEAN Completed
    )
{
    PRGPAD_XUSB_CONTEXT xusb = RgPadXusbGetContext(Device);
    NTSTATUS status = STATUS_SUCCESS;

    *Completed = FALSE;

    if (Urb == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (Urb->UrbHeader.Function) {
    case URB_FUNCTION_GET_DESCRIPTOR_FROM_DEVICE:
    case URB_FUNCTION_GET_DESCRIPTOR_FROM_INTERFACE: {
        UCHAR type = Urb->UrbControlDescriptorRequest.DescriptorType;
        UCHAR idx  = Urb->UrbControlDescriptorRequest.Index;
        if (type == USB_DEVICE_DESCRIPTOR_TYPE) {
            status = RgPadXusbCopyDescriptor(Urb, mXusbDeviceDescriptor, sizeof(mXusbDeviceDescriptor));
        } else if (type == USB_CONFIGURATION_DESCRIPTOR_TYPE) {
            status = RgPadXusbCopyDescriptor(Urb, mXusbConfigDescriptor, sizeof(mXusbConfigDescriptor));
        } else if (type == USB_STRING_DESCRIPTOR_TYPE) {
            if (idx == 0) {
                status = RgPadXusbCopyDescriptor(Urb, mXusbStrLang, sizeof(mXusbStrLang));
            } else if (idx == 1) {
                status = RgPadXusbCopyDescriptor(Urb, mXusbStrMfg, sizeof(mXusbStrMfg));
            } else if (idx == 2) {
                status = RgPadXusbCopyDescriptor(Urb, mXusbStrProd, sizeof(mXusbStrProd));
            } else if (idx == 3) {
                status = RgPadXusbCopyDescriptor(Urb, mXusbStrSerial, sizeof(mXusbStrSerial));
            } else if (idx == 0xEE) {
                status = RgPadXusbCopyDescriptor(Urb, mXusbStrMsft, sizeof(mXusbStrMsft));
            } else {
                Urb->UrbHeader.Status = USBD_STATUS_STALL_PID;
                status = STATUS_UNSUCCESSFUL;
            }
        } else {
            Urb->UrbHeader.Status = USBD_STATUS_STALL_PID;
            status = STATUS_UNSUCCESSFUL;
        }
        break;
    }

    case URB_FUNCTION_SELECT_CONFIGURATION: {
        if (Urb->UrbSelectConfiguration.ConfigurationDescriptor == NULL) {
            WdfSpinLockAcquire(xusb->StateLock);
            xusb->Configured = FALSE;
            WdfSpinLockRelease(xusb->StateLock);
            RgPadXusbAbortPendingQueue(xusb);
            Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
            break;
        }
        Urb->UrbSelectConfiguration.ConfigurationHandle = RGPAD_XUSB_CONFIG_HANDLE;
        RgPadXusbFillInterface(&Urb->UrbSelectConfiguration.Interface);
        WdfSpinLockAcquire(xusb->StateLock);
        xusb->Configured = TRUE;
        xusb->HasPendingReport = TRUE;
        WdfSpinLockRelease(xusb->StateLock);
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        break;
    }

    case URB_FUNCTION_SELECT_INTERFACE: {
        RgPadXusbFillInterface(&Urb->UrbSelectInterface.Interface);
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        break;
    }

    case URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER: {
        USBD_PIPE_HANDLE pipe = Urb->UrbBulkOrInterruptTransfer.PipeHandle;
        BOOLEAN isIn = ((pipe == RGPAD_XUSB_PIPE_IN) ||
                        ((Urb->UrbBulkOrInterruptTransfer.TransferFlags & USBD_TRANSFER_DIRECTION_IN) != 0));
        if (isIn) {
            RGPAD_XINPUT_REPORT report;
            BOOLEAN haveReport = FALSE;

            WdfSpinLockAcquire(xusb->StateLock);
            if (xusb->HasPendingReport) {
                report = xusb->LatestReport;
                xusb->HasPendingReport = FALSE;
                haveReport = TRUE;
            }
            WdfSpinLockRelease(xusb->StateLock);

            if (haveReport) {
                (void)RgPadXusbCompleteInRequest(Request, &report);
                *Completed = TRUE;
                return STATUS_SUCCESS;
            }

            status = WdfRequestForwardToIoQueue(Request, xusb->PendingInQueue);
            if (NT_SUCCESS(status)) {
                *Completed = TRUE;
                return STATUS_SUCCESS;
            }
            Urb->UrbHeader.Status = USBD_STATUS_INTERNAL_HC_ERROR;
            return status;
        } else {
            /* OUT 0x02 (rumble / LED packets): accept and complete immediately. */
            Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
            status = STATUS_SUCCESS;
        }
        break;
    }

    case URB_FUNCTION_VENDOR_DEVICE:
    case URB_FUNCTION_VENDOR_INTERFACE:
    case URB_FUNCTION_CLASS_INTERFACE: {
        UCHAR  req  = Urb->UrbControlVendorClassRequest.Request;
        USHORT val  = Urb->UrbControlVendorClassRequest.Value;
        USHORT widx = Urb->UrbControlVendorClassRequest.Index;
        BOOLEAN isIn = ((Urb->UrbControlVendorClassRequest.TransferFlags & USBD_TRANSFER_DIRECTION_IN) != 0);

        if (isIn && (req == 0x01) && (val == 0x0100) && (widx == 0x0000)) {
            PVOID dst = RgPadUrbGetBuffer(Urb->UrbControlVendorClassRequest.TransferBuffer,
                                          Urb->UrbControlVendorClassRequest.TransferBufferMDL);
            ULONG maxLen = Urb->UrbControlVendorClassRequest.TransferBufferLength;
            ULONG copyLen = (sizeof(mXusbCapsReply) < maxLen) ? sizeof(mXusbCapsReply) : maxLen;
            if ((dst != NULL) && (copyLen > 0)) {
                RtlCopyMemory(dst, mXusbCapsReply, copyLen);
            }
            Urb->UrbControlVendorClassRequest.TransferBufferLength = copyLen;
            Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
            status = STATUS_SUCCESS;
        } else if (!isIn) {
            Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
            status = STATUS_SUCCESS;
        } else {
            Urb->UrbControlVendorClassRequest.TransferBufferLength = 0;
            Urb->UrbHeader.Status = USBD_STATUS_STALL_PID;
            status = STATUS_UNSUCCESSFUL;
        }
        break;
    }

    case URB_FUNCTION_CONTROL_TRANSFER: {
        Urb->UrbControlTransfer.TransferBufferLength = 0;
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        status = STATUS_SUCCESS;
        break;
    }

    case URB_FUNCTION_ABORT_PIPE:
    case URB_FUNCTION_RESET_PIPE:
    case URB_FUNCTION_SYNC_RESET_PIPE:
    case URB_FUNCTION_SYNC_CLEAR_STALL: {
        if (Urb->UrbPipeRequest.PipeHandle == RGPAD_XUSB_PIPE_IN) {
            RgPadXusbAbortPendingQueue(xusb);
        }
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        status = STATUS_SUCCESS;
        break;
    }

    case URB_FUNCTION_GET_CURRENT_FRAME_NUMBER: {
        Urb->UrbGetCurrentFrameNumber.FrameNumber = InterlockedIncrement((volatile LONG *)&xusb->FrameNumber);
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        status = STATUS_SUCCESS;
        break;
    }

    case URB_FUNCTION_GET_STATUS_FROM_DEVICE:
    case URB_FUNCTION_GET_STATUS_FROM_INTERFACE:
    case URB_FUNCTION_GET_STATUS_FROM_ENDPOINT: {
        PVOID dst = RgPadUrbGetBuffer(Urb->UrbControlGetStatusRequest.TransferBuffer,
                                      Urb->UrbControlGetStatusRequest.TransferBufferMDL);
        if ((dst != NULL) && (Urb->UrbControlGetStatusRequest.TransferBufferLength >= 2)) {
            *(PUSHORT)dst = 0;
            Urb->UrbControlGetStatusRequest.TransferBufferLength = 2;
        }
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        status = STATUS_SUCCESS;
        break;
    }

    case URB_FUNCTION_SET_FEATURE_TO_DEVICE:
    case URB_FUNCTION_SET_FEATURE_TO_INTERFACE:
    case URB_FUNCTION_SET_FEATURE_TO_ENDPOINT:
    case URB_FUNCTION_CLEAR_FEATURE_TO_DEVICE:
    case URB_FUNCTION_CLEAR_FEATURE_TO_INTERFACE:
    case URB_FUNCTION_CLEAR_FEATURE_TO_ENDPOINT: {
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        status = STATUS_SUCCESS;
        break;
    }

    default:
        RGPAD_LOG("XUSB unsupported URB function 0x%04X", Urb->UrbHeader.Function);
        Urb->UrbHeader.Status = USBD_STATUS_REQUEST_FAILED;
        status = STATUS_NOT_SUPPORTED;
        break;
    }

    return status;
}

static VOID
RgPadXusbEvtInternalIoctl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
    )
{
    WDFDEVICE device = WdfIoQueueGetDevice(Queue);
    PRGPAD_XUSB_CONTEXT xusb = RgPadXusbGetContext(device);
    PIRP irp = WdfRequestWdmGetIrp(Request);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode) {
    case IOCTL_INTERNAL_USB_SUBMIT_URB: {
        BOOLEAN completed = FALSE;
        PURB urb = (PURB)stack->Parameters.Others.Argument1;
        status = RgPadXusbHandleUrb(device, Request, urb, &completed);
        if (completed) {
            return;
        }
        break;
    }

    case IOCTL_INTERNAL_USB_GET_PORT_STATUS: {
        if (stack->Parameters.Others.Argument1 != NULL) {
            *(PULONG)stack->Parameters.Others.Argument1 = USBD_PORT_ENABLED | USBD_PORT_CONNECTED;
        }
        status = STATUS_SUCCESS;
        break;
    }

    case IOCTL_INTERNAL_USB_RESET_PORT:
    case IOCTL_INTERNAL_USB_ENABLE_PORT:
    case IOCTL_INTERNAL_USB_CYCLE_PORT: {
        WdfSpinLockAcquire(xusb->StateLock);
        xusb->HasPendingReport = TRUE;
        WdfSpinLockRelease(xusb->StateLock);
        status = STATUS_SUCCESS;
        break;
    }

    case IOCTL_INTERNAL_USB_GET_HUB_COUNT: {
        if (stack->Parameters.Others.Argument1 != NULL) {
            *(PULONG)stack->Parameters.Others.Argument1 = 1;
        }
        status = STATUS_SUCCESS;
        break;
    }

    default:
        status = STATUS_NOT_SUPPORTED;
        break;
    }

    WdfRequestComplete(Request, status);
}

static NTSTATUS
RgPadXusbEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PRGPAD_XUSB_CONTEXT xusb = RgPadXusbGetContext(Device);
    UNREFERENCED_PARAMETER(ResourcesTranslated);
    RgPadXusbAbortPendingQueue(xusb);
    return STATUS_SUCCESS;
}

NTSTATUS
RgPadXusbCreatePdo(
    _In_ WDFDEVICE ParentDevice,
    _Out_ WDFDEVICE *PdoOut
    )
{
    PWDFDEVICE_INIT              pdoInit;
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_DEVICE_PNP_CAPABILITIES  pnpCaps;
    WDF_OBJECT_ATTRIBUTES        attr;
    WDF_IO_QUEUE_CONFIG          qcfg;
    WDFDEVICE                    pdo = NULL;
    PRGPAD_XUSB_CONTEXT          xusb;
    NTSTATUS                     status;

    static const UNICODE_STRING devId      = RTL_CONSTANT_STRING(L"USB\\VID_045E&PID_028E");
    static const UNICODE_STRING hwId1      = RTL_CONSTANT_STRING(L"USB\\VID_045E&PID_028E&REV_0114");
    static const UNICODE_STRING hwId2      = RTL_CONSTANT_STRING(L"USB\\VID_045E&PID_028E");
    static const UNICODE_STRING compat1    = RTL_CONSTANT_STRING(L"USB\\MS_COMP_XUSB10");
    static const UNICODE_STRING compat2    = RTL_CONSTANT_STRING(L"USB\\Class_FF&SubClass_5D&Prot_01");
    static const UNICODE_STRING compat3    = RTL_CONSTANT_STRING(L"USB\\Class_FF&SubClass_5D");
    static const UNICODE_STRING compat4    = RTL_CONSTANT_STRING(L"USB\\Class_FF");
    static const UNICODE_STRING instanceId = RTL_CONSTANT_STRING(L"0001");
    static const UNICODE_STRING devText    = RTL_CONSTANT_STRING(L"Xbox 360 Controller for Windows");
    static const UNICODE_STRING devLoc     = RTL_CONSTANT_STRING(L"RG Vita Pro Internal Controller");
    static const UNICODE_STRING sddl       = RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)(A;;GA;;;NS)");

    *PdoOut = NULL;

    pdoInit = WdfPdoInitAllocate(ParentDevice);
    if (pdoInit == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = WdfDeviceInitAssignSDDLString(pdoInit, &sddl);
    if (!NT_SUCCESS(status)) goto fail;

    WdfDeviceInitSetDeviceType(pdoInit, FILE_DEVICE_UNKNOWN);

    status = WdfPdoInitAssignDeviceID(pdoInit, &devId);
    if (!NT_SUCCESS(status)) goto fail;

    status = WdfPdoInitAddHardwareID(pdoInit, &hwId1);
    if (!NT_SUCCESS(status)) goto fail;
    status = WdfPdoInitAddHardwareID(pdoInit, &hwId2);
    if (!NT_SUCCESS(status)) goto fail;

    status = WdfPdoInitAddCompatibleID(pdoInit, &compat1);
    if (!NT_SUCCESS(status)) goto fail;
    status = WdfPdoInitAddCompatibleID(pdoInit, &compat2);
    if (!NT_SUCCESS(status)) goto fail;
    status = WdfPdoInitAddCompatibleID(pdoInit, &compat3);
    if (!NT_SUCCESS(status)) goto fail;
    status = WdfPdoInitAddCompatibleID(pdoInit, &compat4);
    if (!NT_SUCCESS(status)) goto fail;

    status = WdfPdoInitAssignInstanceID(pdoInit, &instanceId);
    if (!NT_SUCCESS(status)) goto fail;

    status = WdfPdoInitAddDeviceText(pdoInit, &devText, &devLoc, 0x0409);
    if (!NT_SUCCESS(status)) goto fail;
    WdfPdoInitSetDefaultLocale(pdoInit, 0x0409);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceReleaseHardware = RgPadXusbEvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(pdoInit, &pnp);

    /* Never set ParentObject on a child PDO: WdfFdoAddStaticChild owns it. */
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RGPAD_XUSB_CONTEXT);
    status = WdfDeviceCreate(&pdoInit, &attr, &pdo);
    if (!NT_SUCCESS(status)) {
        goto fail;
    }

    xusb = RgPadXusbGetContext(pdo);
    RtlZeroMemory(xusb, sizeof(*xusb));
    xusb->LatestReport.MessageType = 0x00U;
    xusb->LatestReport.PacketSize  = (UCHAR)sizeof(RGPAD_XINPUT_REPORT);
    xusb->HasPendingReport = TRUE;

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = pdo;
    status = WdfSpinLockCreate(&attr, &xusb->StateLock);
    if (!NT_SUCCESS(status)) {
        WdfObjectDelete(pdo);
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qcfg, WdfIoQueueDispatchParallel);
    qcfg.EvtIoInternalDeviceControl = RgPadXusbEvtInternalIoctl;
    status = WdfIoQueueCreate(pdo, &qcfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        WdfObjectDelete(pdo);
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT(&qcfg, WdfIoQueueDispatchManual);
    qcfg.PowerManaged = WdfFalse;
    status = WdfIoQueueCreate(pdo, &qcfg, WDF_NO_OBJECT_ATTRIBUTES, &xusb->PendingInQueue);
    if (!NT_SUCCESS(status)) {
        WdfObjectDelete(pdo);
        return status;
    }

    WDF_DEVICE_PNP_CAPABILITIES_INIT(&pnpCaps);
    pnpCaps.Removable         = WdfFalse;
    pnpCaps.SurpriseRemovalOK = WdfTrue;
    pnpCaps.UniqueID          = WdfTrue;
    pnpCaps.Address           = 1;
    pnpCaps.UINumber          = 1;
    WdfDeviceSetPnpCapabilities(pdo, &pnpCaps);

    status = WdfFdoAddStaticChild(ParentDevice, pdo);
    if (!NT_SUCCESS(status)) {
        WdfObjectDelete(pdo);
        return status;
    }

    *PdoOut = pdo;
    RGPAD_LOG("created static Xbox 360 child PDO (USB\\VID_045E&PID_028E)%s", "");
    return STATUS_SUCCESS;

fail:
    if (pdoInit != NULL) {
        WdfDeviceInitFree(pdoInit);
    }
    return status;
}

VOID
RgPadXusbUpdate(
    _In_opt_ WDFDEVICE Pdo,
    _In_ ULONG Buttons,
    _In_ const RGPAD_ANALOG_STATE *Analog
    )
{
    PRGPAD_XUSB_CONTEXT xusb;
    RGPAD_XINPUT_REPORT report;

    if (Pdo == NULL) {
        return;
    }

    xusb = RgPadXusbGetContext(Pdo);
    RgPadXusbBuildReport(Buttons, Analog, &report);

    WdfSpinLockAcquire(xusb->StateLock);
    xusb->LatestReport = report;
    xusb->HasPendingReport = TRUE;
    WdfSpinLockRelease(xusb->StateLock);

    RgPadXusbTryFlushPending(xusb);
}
