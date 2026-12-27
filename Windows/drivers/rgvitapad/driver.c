/*
 * driver.c - Anbernic RG Vita Pro onboard gamepad (GPIO3 buttons, SARADC
 *            HOME/PLAY buttons, and SPI1 analog joysticks/triggers)
 *
 * A KMDF function driver for ACPI\RKCP0B70 with vhf.sys as its lower filter.
 * By default (EnableXInput=1), exposes an Xbox 360 wired controller child
 * PDO (USB\VID_045E&PID_028E -> inbox xusb22.sys) for full XInput + joystick
 * support, while continuing to deliver Volume Up/Down via VHF Report ID 2.
 * Setting Parameters\EnableXInput=0 falls back to a full VHF HID gamepad.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "rgvitapad.h"

extern UCHAR  RgPadReportDescriptor[];
extern USHORT RgPadReportDescriptorLength;

typedef struct {
    RGPAD_BUTTON  Button;
    UINT8         Bit;
} RGPAD_GPIO_BIT;

static const RGPAD_GPIO_BIT  mGpioBits[] = {
    { RGPAD_BTN_A,         14 },   /* PB6 */
    { RGPAD_BTN_B,         15 },   /* PB7 */
    { RGPAD_BTN_X,         12 },   /* PB4 */
    { RGPAD_BTN_Y,         13 },   /* PB5 */
    { RGPAD_BTN_L1,        31 },   /* PD7 */
    { RGPAD_BTN_R1,        18 },   /* PC2 */
    { RGPAD_BTN_SELECT,    30 },   /* PD6 */
    { RGPAD_BTN_START,     27 },   /* PD3 */
    { RGPAD_BTN_THUMBL,    16 },   /* PC0 */
    { RGPAD_BTN_THUMBR,    20 },   /* PC4 */
    { RGPAD_BTN_DPAD_UP,    8 },   /* PB0 */
    { RGPAD_BTN_DPAD_DOWN,  9 },   /* PB1 */
    { RGPAD_BTN_DPAD_LEFT, 10 },   /* PB2 */
    { RGPAD_BTN_DPAD_RIGHT,11 },   /* PB3 */
    { RGPAD_BTN_L2,        17 },   /* PC1 */
    { RGPAD_BTN_R2,        19 },   /* PC3 */
    { RGPAD_BTN_MENU,       7 },   /* PA7 */
};

static const RGPAD_GPIO_BIT  mVolumeBits[] = {
    { RGPAD_CONSUMER_VOLUME_UP,   26 },  /* PD2 */
    { RGPAD_CONSUMER_VOLUME_DOWN, 25 },  /* PD1 */
};

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD       RgPadEvtDeviceAdd;
EVT_WDF_OBJECT_CONTEXT_CLEANUP  RgPadEvtDeviceCleanup;
EVT_WDF_DEVICE_PREPARE_HARDWARE RgPadEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE RgPadEvtReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY         RgPadEvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT          RgPadEvtD0Exit;
EVT_WDF_TIMER                   RgPadEvtTimer;

/* ------------------------------------------------------------- settings */

static VOID
RgPadReadDwordParam(
    _In_ WDFKEY Key,
    _In_ PCWSTR Name,
    _Inout_ PULONG Target
    )
{
    UNICODE_STRING uName;
    ULONG          val = 0;

    RtlInitUnicodeString(&uName, Name);
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &uName, &val))) {
        *Target = val;
    }
}

static VOID
RgPadLoadSettings(
    _In_ WDFDRIVER Driver,
    _Out_ PRGPAD_SETTINGS Settings
    )
{
    WDFKEY   key = NULL;
    NTSTATUS status;

    RgPadSpiInitDefaults(Settings);

    status = WdfDriverOpenParametersRegistryKey(Driver, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key);
    if (!NT_SUCCESS(status)) {
        return;
    }

    RgPadReadDwordParam(key, L"EnableXInput",    &Settings->EnableXInput);
    RgPadReadDwordParam(key, L"SwapSticks",      &Settings->SwapSticks);
    RgPadReadDwordParam(key, L"SwapAxesL",       &Settings->SwapAxesL);
    RgPadReadDwordParam(key, L"SwapAxesR",       &Settings->SwapAxesR);
    RgPadReadDwordParam(key, L"SwapTriggers",    &Settings->SwapTriggers);
    RgPadReadDwordParam(key, L"InvertLX",        &Settings->InvertLX);
    RgPadReadDwordParam(key, L"InvertLY",        &Settings->InvertLY);
    RgPadReadDwordParam(key, L"InvertRX",        &Settings->InvertRX);
    RgPadReadDwordParam(key, L"InvertRY",        &Settings->InvertRY);
    RgPadReadDwordParam(key, L"AxisScalePct",    &Settings->AxisScalePct);
    RgPadReadDwordParam(key, L"Deadzone",        &Settings->Deadzone);
    RgPadReadDwordParam(key, L"TriggerScalePct", &Settings->TriggerScalePct);
    RgPadReadDwordParam(key, L"TriggerDeadzone", &Settings->TriggerDeadzone);

    WdfRegistryClose(key);
}

/* ------------------------------------------------------------- hardware */

static
VOID
RgPadMmioWrite32(
    _In_ volatile ULONG *Base,
    _In_ ULONG Offset,
    _In_ ULONG Value
    )
{
    WRITE_VOLATILE_ULONG(Base + (Offset / sizeof(ULONG)), Value);
}

static
ULONG
RgPadMmioRead32(
    _In_ volatile ULONG *Base,
    _In_ ULONG Offset
    )
{
    return READ_VOLATILE_ULONG(Base + (Offset / sizeof(ULONG)));
}

static
VOID
RgPadSaradcClockInit(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx
    )
{
    RgPadMmioWrite32(Ctx->Cru, CRU_CLKSEL_CON58 - CRU_BASE,
                     ((0x1000U | (0xFFU << 4)) << 16) | 0x1000U | (23U << 4));
    RgPadMmioWrite32(Ctx->Cru, CRU_CLKGATE_CON13 - CRU_BASE, (0xC0U) << 16);
}

static
VOID
RgPadSaradcReset(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx
    )
{
    RgPadMmioWrite32(Ctx->Cru, CRU_SOFTRST_CON13 - CRU_BASE, 0x00400040U);
    KeStallExecutionProcessor(20);
    RgPadMmioWrite32(Ctx->Cru, CRU_SOFTRST_CON13 - CRU_BASE, 0x00400000U);
    KeStallExecutionProcessor(5);
}

static
BOOLEAN
RgPadSaradcButtonPressed(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx,
    _In_ UCHAR Channel
    )
{
    ULONG  Timeout;
    ULONG  Raw;
    ULONG  Uv;

    RgPadSaradcReset(Ctx);

    RgPadMmioWrite32(Ctx->Saradc, SARADC_T_DAS_SOC - SARADC_BASE, 0x0CU);
    RgPadMmioWrite32(Ctx->Saradc, SARADC_T_PD_SOC - SARADC_BASE, 0x20U);
    RgPadMmioWrite32(Ctx->Saradc, SARADC_INT_STATUS - SARADC_BASE, 1U);
    RgPadMmioWrite32(Ctx->Saradc, SARADC_INT_EN - SARADC_BASE, 0x00010001U);
    RgPadMmioWrite32(Ctx->Saradc, SARADC_CONV_CON - SARADC_BASE,
                     (0x3FU << 16) | 0x30U | Channel);

    for (Timeout = 0; Timeout < 500U; Timeout++) {
        if ((RgPadMmioRead32(Ctx->Saradc, SARADC_INT_STATUS - SARADC_BASE) & 1U) != 0U) {
            break;
        }
        KeStallExecutionProcessor(2);
    }

    if (Timeout >= 500U) {
        return FALSE;
    }

    RgPadMmioWrite32(Ctx->Saradc, SARADC_INT_STATUS - SARADC_BASE, 1U);
    Raw = RgPadMmioRead32(Ctx->Saradc, SARADC_DATA(Channel) - SARADC_BASE) & 0x0FFFU;
    Uv  = (ULONG)(((ULONG64)Raw * SARADC_VREF_UV) / 4095U);
    return Uv < RGPAD_PRESS_THRESHOLD_UV;
}

/* ------------------------------------------------------------------- ACPI */

static
NTSTATUS
RgPadEvalAcpiInteger(
    _In_ WDFDEVICE Device,
    _In_ PCSTR MethodName,
    _Out_ PULONG Value
    )
{
    ACPI_EVAL_INPUT_BUFFER_EX  input;
    UCHAR                      outBuf[128];
    WDF_MEMORY_DESCRIPTOR      inDesc;
    WDF_MEMORY_DESCRIPTOR      outDesc;
    PACPI_EVAL_OUTPUT_BUFFER   out;
    PACPI_METHOD_ARGUMENT      arg;
    NTSTATUS                   status;

    *Value = 0;

    RtlZeroMemory(&input, sizeof(input));
    input.Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE_EX;
    status = RtlStringCchCopyA(input.MethodName, sizeof(input.MethodName), MethodName);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlZeroMemory(outBuf, sizeof(outBuf));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, &input, (ULONG)sizeof(input));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, outBuf, (ULONG)sizeof(outBuf));
    status = WdfIoTargetSendInternalIoctlSynchronously(WdfDeviceGetIoTarget(Device), NULL,
                                                       IOCTL_ACPI_EVAL_METHOD_EX,
                                                       &inDesc, &outDesc, NULL, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    out = (PACPI_EVAL_OUTPUT_BUFFER)outBuf;
    if ((out->Signature != ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE) || (out->Count != 1)) {
        return STATUS_ACPI_INVALID_DATA;
    }

    arg = &out->Argument[0];
    if (arg->Type != ACPI_METHOD_ARGUMENT_INTEGER) {
        return STATUS_ACPI_INVALID_DATA;
    }

    if (arg->DataLength >= sizeof(ULONG)) {
        RtlCopyMemory(Value, arg->Data, sizeof(ULONG));
    } else if (arg->DataLength > 0) {
        RtlCopyMemory(Value, arg->Data, arg->DataLength);
    }

    return STATUS_SUCCESS;
}

static
BOOLEAN
RgPadReadButtonLevels(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx,
    _Out_ PULONG Levels
    )
{
    NTSTATUS  status;

    status = RgPadEvalAcpiInteger(Ctx->Device, RGPAD_BUTTONS_METHOD, Levels);
    if (!NT_SUCCESS(status)) {
        Ctx->AcpiErrors++;
        RGPAD_LOG("ACPI method %s failed 0x%08X", RGPAD_BUTTONS_METHOD, status);
        return FALSE;
    }

    return TRUE;
}

/* ------------------------------------------------------------- reporting */

static
VOID
RgPadSubmitPacket(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx,
    _In_ PVOID Report,
    _In_ ULONG Length,
    _In_ UCHAR ReportId
    )
{
    HID_XFER_PACKET packet;
    NTSTATUS        status;

    if (!Ctx->VhfStarted) {
        return;
    }

    packet.reportBuffer    = (PUCHAR)Report;
    packet.reportBufferLen = Length;
    packet.reportId        = ReportId;

    status = VhfReadReportSubmit(Ctx->Vhf, &packet);
    if (!NT_SUCCESS(status)) {
        RGPAD_LOG("VhfReadReportSubmit(id %u) failed 0x%08X", ReportId, status);
    }
}

static
VOID
RgPadSubmitGamepad(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx,
    _In_ ULONG Buttons,
    _In_ const RGPAD_ANALOG_STATE *Analog
    )
{
    RGPAD_GAMEPAD_REPORT report;

    RtlZeroMemory(&report, sizeof(report));
    report.ReportId   = RGPAD_REPORT_ID_GAMEPAD;
    report.X          = Analog->LX;
    report.Y          = Analog->LY;
    report.Rx         = Analog->RX;
    report.Ry         = Analog->RY;
    report.Z          = (Buttons & (1UL << RGPAD_BTN_L2)) ? 255U : Analog->LT;
    report.Rz         = (Buttons & (1UL << RGPAD_BTN_R2)) ? 255U : Analog->RT;
    report.Buttons[0] = (UCHAR)(Buttons & 0xFFU);
    report.Buttons[1] = (UCHAR)((Buttons >> 8) & 0xFFU);
    report.Buttons3   = (UCHAR)((Buttons >> 16) & 0x07U);
    RgPadSubmitPacket(Ctx, &report, sizeof(report), RGPAD_REPORT_ID_GAMEPAD);
}

static
VOID
RgPadSubmitConsumer(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx,
    _In_ ULONG Consumer
    )
{
    RGPAD_CONSUMER_REPORT report;

    RtlZeroMemory(&report, sizeof(report));
    report.ReportId  = RGPAD_REPORT_ID_CONSUMER;
    report.UsageBits = (UCHAR)(Consumer & 0x03U);
    RgPadSubmitPacket(Ctx, &report, sizeof(report), RGPAD_REPORT_ID_CONSUMER);
}

static
VOID
RgPadClearAllInputs(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx
    )
{
    RGPAD_ANALOG_STATE zeroAnalog;
    RtlZeroMemory(&zeroAnalog, sizeof(zeroAnalog));

    Ctx->Buttons = 0U;
    Ctx->Analog  = zeroAnalog;

    if (Ctx->XusbPdo != NULL) {
        RgPadXusbUpdate(Ctx->XusbPdo, 0U, &zeroAnalog);
    } else {
        RgPadSubmitGamepad(Ctx, 0U, &zeroAnalog);
    }

    if (Ctx->Consumer != 0U) {
        Ctx->Consumer = 0U;
        RgPadSubmitConsumer(Ctx, 0U);
    }
}

static
VOID
RgPadPoll(
    _In_ PRGPAD_DEVICE_CONTEXT Ctx
    )
{
    ULONG              Levels;
    ULONG              Buttons = 0U;
    ULONG              Consumer = 0U;
    RGPAD_ANALOG_STATE Analog;
    BOOLEAN            AnalogChanged;
    ULONG              i;

    if (!RgPadReadButtonLevels(Ctx, &Levels)) {
        return;
    }

    for (i = 0; i < (sizeof(mGpioBits) / sizeof(mGpioBits[0])); i++) {
        if ((Levels & (1UL << mGpioBits[i].Bit)) == 0U) {
            Buttons |= (1UL << mGpioBits[i].Button);
        }
    }

    for (i = 0; i < (sizeof(mVolumeBits) / sizeof(mVolumeBits[0])); i++) {
        if ((Levels & (1UL << mVolumeBits[i].Bit)) == 0U) {
            Consumer |= (1UL << mVolumeBits[i].Button);
        }
    }

    if (RgPadSaradcButtonPressed(Ctx, 1)) {
        Buttons |= (1UL << RGPAD_BTN_HOME);
    }
    if (RgPadSaradcButtonPressed(Ctx, 3)) {
        Buttons |= (1UL << RGPAD_BTN_PLAY);
    }

    /* Poll SPI1 joystick MCU; keep last valid analog values if a frame fails. */
    if (!RgPadSpiPoll(Ctx, &Analog)) {
        Analog = Ctx->Analog;
    }

    if (Consumer != Ctx->Consumer) {
        Ctx->Consumer = Consumer;
        RgPadSubmitConsumer(Ctx, Consumer);
    }

    AnalogChanged = (RtlCompareMemory(&Analog, &Ctx->Analog, sizeof(Analog)) != sizeof(Analog));
    if ((Buttons != Ctx->Buttons) || AnalogChanged) {
        Ctx->Buttons = Buttons;
        Ctx->Analog  = Analog;
        if (Ctx->XusbPdo != NULL) {
            RgPadXusbUpdate(Ctx->XusbPdo, Buttons, &Analog);
        } else {
            RgPadSubmitGamepad(Ctx, Buttons, &Analog);
        }
    }
}

VOID
RgPadEvtTimer(
    _In_ WDFTIMER Timer
    )
{
    PRGPAD_DEVICE_CONTEXT Ctx = RgPadGetContext(WdfTimerGetParentObject(Timer));

    WdfWaitLockAcquire(Ctx->Lock, NULL);
    if (Ctx->Running) {
        RgPadPoll(Ctx);
    }
    WdfWaitLockRelease(Ctx->Lock);

    if (Ctx->Running) {
        WdfTimerStart(Ctx->Timer, WDF_REL_TIMEOUT_IN_MS(RGPAD_POLL_MS));
    }
}

/* ------------------------------------------------------------------ PnP */

NTSTATUS
RgPadEvtPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PRGPAD_DEVICE_CONTEXT           Ctx = RgPadGetContext(Device);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR trans;
    PHYSICAL_ADDRESS                phys;
    ULONG                           count, i;

    UNREFERENCED_PARAMETER(ResourcesRaw);

    count = WdfCmResourceListGetCount(ResourcesTranslated);
    for (i = 0; i < count; i++) {
        trans = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (trans == NULL || trans->Type != CmResourceTypeMemory) {
            continue;
        }

        phys.QuadPart = trans->u.Memory.Start.QuadPart;

        if (phys.QuadPart == CRU_BASE) {
            Ctx->Cru = (volatile ULONG *)MmMapIoSpace(phys,
                                     trans->u.Memory.Length,
                                     MmNonCached);
            if (Ctx->Cru == NULL) {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            Ctx->CruLength = trans->u.Memory.Length;
        } else if (phys.QuadPart == SARADC_BASE) {
            Ctx->Saradc = (volatile ULONG *)MmMapIoSpace(phys,
                                       trans->u.Memory.Length,
                                       MmNonCached);
            if (Ctx->Saradc == NULL) {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            Ctx->SaradcLength = trans->u.Memory.Length;
        }
    }

    if ((Ctx->Cru == NULL) || (Ctx->Saradc == NULL)) {
        RGPAD_LOG("missing register blocks (CRU %p, SARADC %p)%s",
                  (PVOID)Ctx->Cru, (PVOID)Ctx->Saradc, "");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    RgPadSaradcClockInit(Ctx);
    RgPadSpiFindResource(Ctx, ResourcesTranslated);

    RGPAD_LOG("SARADC 0x%08X, CRU 0x%08X, GBTS buttons, SPI=%d, XInput=%u",
              SARADC_BASE, CRU_BASE, Ctx->SpiFound ? 1 : 0,
              (Ctx->XusbPdo != NULL) ? 1U : 0U);

    return STATUS_SUCCESS;
}

NTSTATUS
RgPadEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PRGPAD_DEVICE_CONTEXT Ctx = RgPadGetContext(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    RgPadSpiClose(Ctx);

    if (Ctx->Cru != NULL) {
        MmUnmapIoSpace(Ctx->Cru, Ctx->CruLength);
        Ctx->Cru = NULL;
    }
    if (Ctx->Saradc != NULL) {
        MmUnmapIoSpace(Ctx->Saradc, Ctx->SaradcLength);
        Ctx->Saradc = NULL;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
RgPadEvtD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState
    )
{
    PRGPAD_DEVICE_CONTEXT Ctx = RgPadGetContext(Device);

    UNREFERENCED_PARAMETER(PreviousState);

    WdfWaitLockAcquire(Ctx->Lock, NULL);
    Ctx->Buttons  = 0;
    Ctx->Consumer = 0;
    RtlZeroMemory(&Ctx->Analog, sizeof(Ctx->Analog));
    Ctx->Running  = TRUE;
    WdfWaitLockRelease(Ctx->Lock);

    WdfTimerStart(Ctx->Timer, WDF_REL_TIMEOUT_IN_MS(RGPAD_POLL_MS));
    return STATUS_SUCCESS;
}

NTSTATUS
RgPadEvtD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState
    )
{
    PRGPAD_DEVICE_CONTEXT Ctx = RgPadGetContext(Device);

    UNREFERENCED_PARAMETER(TargetState);

    WdfWaitLockAcquire(Ctx->Lock, NULL);
    Ctx->Running = FALSE;
    RgPadClearAllInputs(Ctx);
    WdfWaitLockRelease(Ctx->Lock);

    WdfTimerStop(Ctx->Timer, TRUE);
    return STATUS_SUCCESS;
}

VOID
RgPadEvtDeviceCleanup(
    _In_ WDFOBJECT Object
    )
{
    PRGPAD_DEVICE_CONTEXT Ctx = RgPadGetContext((WDFDEVICE)Object);

    if (Ctx->Vhf != NULL) {
        VhfDelete(Ctx->Vhf, TRUE);
        Ctx->Vhf = NULL;
    }
}

NTSTATUS
RgPadEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES        attr;
    WDF_TIMER_CONFIG             tcfg;
    WDFDEVICE                    device;
    PRGPAD_DEVICE_CONTEXT        Ctx;
    VHF_CONFIG                   vcfg;
    NTSTATUS                     status;

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = RgPadEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = RgPadEvtReleaseHardware;
    pnp.EvtDeviceD0Entry         = RgPadEvtD0Entry;
    pnp.EvtDeviceD0Exit          = RgPadEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RGPAD_DEVICE_CONTEXT);
    attr.EvtCleanupCallback = RgPadEvtDeviceCleanup;
    status = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(status)) {
        RGPAD_LOG("WdfDeviceCreate failed 0x%08X", status);
        return status;
    }

    Ctx = RgPadGetContext(device);
    Ctx->Device = device;
    RgPadLoadSettings(Driver, &Ctx->Settings);

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    status = WdfWaitLockCreate(&attr, &Ctx->Lock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_TIMER_CONFIG_INIT(&tcfg, RgPadEvtTimer);
    tcfg.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfTimerCreate(&tcfg, &attr, &Ctx->Timer);
    if (!NT_SUCCESS(status)) {
        RGPAD_LOG("WdfTimerCreate failed 0x%08X", status);
        return status;
    }

    VHF_CONFIG_INIT(&vcfg, WdfDeviceWdmGetDeviceObject(device),
                    RgPadReportDescriptorLength, RgPadReportDescriptor);
    vcfg.VhfClientContext = Ctx;
    status = VhfCreate(&vcfg, &Ctx->Vhf);
    if (!NT_SUCCESS(status)) {
        RGPAD_LOG("VhfCreate failed 0x%08X (is vhf the lower filter?)", status);
        Ctx->Vhf = NULL;
        return status;
    }

    status = VhfStart(Ctx->Vhf);
    if (!NT_SUCCESS(status)) {
        RGPAD_LOG("VhfStart failed 0x%08X", status);
        return status;
    }
    Ctx->VhfStarted = TRUE;

    if (Ctx->Settings.EnableXInput != 0U) {
        status = RgPadXusbCreatePdo(device, &Ctx->XusbPdo);
        if (!NT_SUCCESS(status)) {
            RGPAD_LOG("RgPadXusbCreatePdo failed 0x%08X; falling back to VHF HID gamepad", status);
            Ctx->XusbPdo = NULL;
        }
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

    WDF_DRIVER_CONFIG_INIT(&config, RgPadEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES,
                           &config, WDF_NO_HANDLE);
}
