/*
 * spi_joy.c - SPI1 joystick MCU reader for Anbernic RG Vita Pro
 *
 * Matches stock kernel.bin (0xffffffc008c76014, compatible "mcu,spi_joystick"):
 *   - 64-byte full-duplex transfer on SPI1 CS0 (1.4 MHz, mode 0, 8-bit)
 *   - TX[0..6] = { 0x5A, 0x3A, 0x66, 0x66, 0x00, 0x0D, 0x0A }, zero-padded
 *   - RX[0x20..0x21] = { 0x5A, 0x3A }
 *   - RX[0x22..0x2D] = 6 little-endian 16-bit channels (each shifted << 3)
 *   - RX[0x2E..0x2F] = 16-bit LE unsigned byte sum of RX[0x22..0x2D]
 *   - Channels: ch0,ch1 = stick A (slots 0,1); ch2,ch3 = stick B (slots 2,3);
 *               ch4 = trigger 0; ch5 = trigger 1
 *
 * Built both in kernel mode (KMDF + SPB/ResHub) and in host unit tests
 * (-DRGPAD_HOST_TEST).
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifdef RGPAD_HOST_TEST
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t  UCHAR;
typedef int16_t  SHORT;
typedef uint16_t USHORT;
typedef int32_t  LONG;
typedef uint32_t ULONG;
typedef uint8_t  BOOLEAN;
typedef void     VOID;
#define TRUE  1
#define FALSE 0
#define _In_
#define _In_reads_bytes_(n)
#define _Inout_
#define _Out_
#define RGPAD_SPI_FRAME_BYTES 64U
#define RGPAD_SPI_RX_OFFSET   0x20U
#define RGPAD_SPI_HDR0        0x5AU
#define RGPAD_SPI_HDR1        0x3AU
#define RGPAD_SPI_CAL_SAMPLES 8U
typedef struct _RGPAD_ANALOG_STATE {
    SHORT LX, LY, RX, RY;
    UCHAR LT, RT;
} RGPAD_ANALOG_STATE, *PRGPAD_ANALOG_STATE;
typedef struct _RGPAD_SETTINGS {
    ULONG EnableXInput, SwapSticks, SwapAxesL, SwapAxesR, SwapTriggers;
    ULONG InvertLX, InvertLY, InvertRX, InvertRY;
    ULONG AxisScalePct, Deadzone, TriggerScalePct, TriggerDeadzone;
} RGPAD_SETTINGS, *PRGPAD_SETTINGS;
typedef struct _RGPAD_SPI_CALIBRATION {
    BOOLEAN Calibrated;
    ULONG   SampleCount;
    LONG    Sum[6];
    SHORT   First[6];
    SHORT   Center[4];
    SHORT   TrigBase[2];
    BOOLEAN LoggedFirstFrame;
} RGPAD_SPI_CALIBRATION, *PRGPAD_SPI_CALIBRATION;
#else
#include "rgvitapad.h"
#include <spb.h>
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>
#endif

VOID
RgPadSpiInitDefaults(
    _Out_ PRGPAD_SETTINGS Settings
    )
{
    Settings->EnableXInput    = 1U;
    Settings->SwapSticks      = 0U;
    Settings->SwapAxesL       = 0U;
    Settings->SwapAxesR       = 0U;
    Settings->SwapTriggers    = 0U;
    Settings->InvertLX        = 0U;
    Settings->InvertLY        = 0U;
    Settings->InvertRX        = 0U;
    Settings->InvertRY        = 0U;
    Settings->AxisScalePct    = 100U;
    Settings->Deadzone        = 1500U;
    Settings->TriggerScalePct = 150U;
    Settings->TriggerDeadzone = 8U;
}

static SHORT
RgPadScaleStickAxis(
    _In_ SHORT Raw,
    _In_ SHORT Center,
    _In_ ULONG ScalePct,
    _In_ ULONG Deadzone,
    _In_ ULONG Invert
    )
{
    LONG Delta;
    LONG AbsVal;
    LONG Scaled;
    LONG MaxRange;

    /* Signed 16-bit wraparound difference handles both signed-0 and unsigned-midscale centers. */
    Delta = (LONG)(SHORT)((USHORT)Raw - (USHORT)Center);
    if (ScalePct < 25U) {
        ScalePct = 25U;
    } else if (ScalePct > 800U) {
        ScalePct = 800U;
    }

    Scaled = (Delta * (LONG)ScalePct) / 100L;
    AbsVal = (Scaled < 0) ? -Scaled : Scaled;

    if ((ULONG)AbsVal <= Deadzone) {
        return 0;
    }

    /* Rescale linearly past deadzone so movement starts smoothly at 0 without jumping. */
    MaxRange = 32767L - (LONG)Deadzone;
    if (MaxRange <= 0) {
        MaxRange = 1L;
    }
    Scaled = (LONG)(((long long)(AbsVal - (LONG)Deadzone) * 32767LL) / (long long)MaxRange);
    if (Scaled > 32767L) {
        Scaled = 32767L;
    }
    if (Delta < 0) {
        Scaled = -Scaled;
    }
    if (Invert != 0U) {
        Scaled = -Scaled;
    }
    return (SHORT)Scaled;
}

static UCHAR
RgPadScaleTrigger(
    _In_ SHORT Raw,
    _In_ SHORT Base,
    _In_ ULONG ScalePct,
    _In_ ULONG Deadzone
    )
{
    LONG Delta;
    LONG Val;

    Delta = (LONG)(SHORT)((USHORT)Raw - (USHORT)Base);
    if (Delta < 0) {
        Delta = -Delta;
    }
    if (ScalePct < 25U) {
        ScalePct = 25U;
    } else if (ScalePct > 800U) {
        ScalePct = 800U;
    }

    /* Full stick/trigger deflection ~32767 maps to 255. */
    Val = (LONG)(((long long)Delta * (long long)ScalePct * 255LL) / (32767LL * 100LL));
    if (Val <= (LONG)Deadzone) {
        return 0U;
    }
    if (Val > 255L) {
        Val = 255L;
    }
    return (UCHAR)Val;
}

BOOLEAN
RgPadSpiParseFrame(
    _In_reads_bytes_(Length) const UCHAR *Rx,
    _In_ ULONG Length,
    _In_ const RGPAD_SETTINGS *Settings,
    _Inout_ PRGPAD_SPI_CALIBRATION Cal,
    _Out_ PRGPAD_ANALOG_STATE Out
    )
{
    const UCHAR *P;
    USHORT       Sum = 0U;
    USHORT       Expected;
    SHORT        Ch[6];
    SHORT        A0, A1, B0, B1, T0, T1;
    ULONG        i;

    if (Length < (RGPAD_SPI_RX_OFFSET + 16U)) {
        return FALSE;
    }

    P = Rx + RGPAD_SPI_RX_OFFSET;
    if ((P[0] != RGPAD_SPI_HDR0) || (P[1] != RGPAD_SPI_HDR1)) {
        return FALSE;
    }

    for (i = 2U; i < 14U; i++) {
        Sum = (USHORT)(Sum + P[i]);
    }
    Expected = (USHORT)((USHORT)P[14] | ((USHORT)P[15] << 8));
    if (Sum != Expected) {
        return FALSE;
    }

    for (i = 0U; i < 6U; i++) {
        USHORT Raw = (USHORT)((USHORT)P[2U + i * 2U] | ((USHORT)P[3U + i * 2U] << 8));
        Ch[i] = (SHORT)(Raw << 3);
    }

    if (!Cal->Calibrated) {
        BOOLEAN Stable = TRUE;
        if (Cal->SampleCount == 0U) {
            for (i = 0U; i < 6U; i++) {
                Cal->First[i] = Ch[i];
                Cal->Sum[i]   = 0;
            }
        } else {
            for (i = 0U; i < 6U; i++) {
                LONG Diff = (LONG)(SHORT)((USHORT)Ch[i] - (USHORT)Cal->First[i]);
                if ((Diff > 2048L) || (Diff < -2048L)) {
                    Stable = FALSE;
                    break;
                }
            }
        }

        if (!Stable) {
            Cal->SampleCount = 0U;
            Out->LX = 0;
            Out->LY = 0;
            Out->RX = 0;
            Out->RY = 0;
            Out->LT = 0U;
            Out->RT = 0U;
            return TRUE;
        }

        for (i = 0U; i < 6U; i++) {
            Cal->Sum[i] += (LONG)(SHORT)((USHORT)Ch[i] - (USHORT)Cal->First[i]);
        }
        Cal->SampleCount++;

        if (Cal->SampleCount >= RGPAD_SPI_CAL_SAMPLES) {
            for (i = 0U; i < 4U; i++) {
                Cal->Center[i] = (SHORT)((USHORT)Cal->First[i] +
                                 (USHORT)(Cal->Sum[i] / (LONG)RGPAD_SPI_CAL_SAMPLES));
            }
            for (i = 0U; i < 2U; i++) {
                Cal->TrigBase[i] = (SHORT)((USHORT)Cal->First[4U + i] +
                                   (USHORT)(Cal->Sum[4U + i] / (LONG)RGPAD_SPI_CAL_SAMPLES));
            }
            Cal->Calibrated = TRUE;
        }

        Out->LX = 0;
        Out->LY = 0;
        Out->RX = 0;
        Out->RY = 0;
        Out->LT = 0U;
        Out->RT = 0U;
        return TRUE;
    }

    if (Settings->SwapSticks != 0U) {
        A0 = Ch[2]; A1 = Ch[3];
        B0 = Ch[0]; B1 = Ch[1];
        if (Settings->SwapAxesL != 0U) {
            Out->LX = RgPadScaleStickAxis(A1, Cal->Center[3], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertLX);
            Out->LY = RgPadScaleStickAxis(A0, Cal->Center[2], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertLY);
        } else {
            Out->LX = RgPadScaleStickAxis(A0, Cal->Center[2], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertLX);
            Out->LY = RgPadScaleStickAxis(A1, Cal->Center[3], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertLY);
        }
        if (Settings->SwapAxesR != 0U) {
            Out->RX = RgPadScaleStickAxis(B1, Cal->Center[1], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertRX);
            Out->RY = RgPadScaleStickAxis(B0, Cal->Center[0], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertRY);
        } else {
            Out->RX = RgPadScaleStickAxis(B0, Cal->Center[0], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertRX);
            Out->RY = RgPadScaleStickAxis(B1, Cal->Center[1], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertRY);
        }
    } else {
        A0 = Ch[0]; A1 = Ch[1];
        B0 = Ch[2]; B1 = Ch[3];
        if (Settings->SwapAxesL != 0U) {
            Out->LX = RgPadScaleStickAxis(A1, Cal->Center[1], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertLX);
            Out->LY = RgPadScaleStickAxis(A0, Cal->Center[0], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertLY);
        } else {
            Out->LX = RgPadScaleStickAxis(A0, Cal->Center[0], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertLX);
            Out->LY = RgPadScaleStickAxis(A1, Cal->Center[1], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertLY);
        }
        if (Settings->SwapAxesR != 0U) {
            Out->RX = RgPadScaleStickAxis(B1, Cal->Center[3], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertRX);
            Out->RY = RgPadScaleStickAxis(B0, Cal->Center[2], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertRY);
        } else {
            Out->RX = RgPadScaleStickAxis(B0, Cal->Center[2], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertRX);
            Out->RY = RgPadScaleStickAxis(B1, Cal->Center[3], Settings->AxisScalePct, Settings->Deadzone, Settings->InvertRY);
        }
    }

    if (Settings->SwapTriggers != 0U) {
        T0 = Ch[5]; T1 = Ch[4];
        Out->LT = RgPadScaleTrigger(T0, Cal->TrigBase[1], Settings->TriggerScalePct, Settings->TriggerDeadzone);
        Out->RT = RgPadScaleTrigger(T1, Cal->TrigBase[0], Settings->TriggerScalePct, Settings->TriggerDeadzone);
    } else {
        T0 = Ch[4]; T1 = Ch[5];
        Out->LT = RgPadScaleTrigger(T0, Cal->TrigBase[0], Settings->TriggerScalePct, Settings->TriggerDeadzone);
        Out->RT = RgPadScaleTrigger(T1, Cal->TrigBase[1], Settings->TriggerScalePct, Settings->TriggerDeadzone);
    }

    return TRUE;
}

#ifndef RGPAD_HOST_TEST

static const UCHAR mSpiTxCmd[7] = { 0x5A, 0x3A, 0x66, 0x66, 0x00, 0x0D, 0x0A };

VOID
RgPadSpiFindResource(
    _Inout_ PRGPAD_DEVICE_CONTEXT Ctx,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    ULONG Count;
    ULONG i;

    Ctx->SpiFound = FALSE;
    Ctx->SpiConnId.QuadPart = 0;

    Count = WdfCmResourceListGetCount(ResourcesTranslated);
    for (i = 0; i < Count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR desc = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (desc == NULL || desc->Type != CmResourceTypeConnection) {
            continue;
        }
        if ((desc->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_SERIAL) &&
            (desc->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_SERIAL_SPI)) {
            Ctx->SpiConnId.LowPart  = desc->u.Connection.IdLowPart;
            Ctx->SpiConnId.HighPart = desc->u.Connection.IdHighPart;
            Ctx->SpiFound = TRUE;
            RGPAD_LOG("found SPI1 connection id 0x%08X%08X",
                      (ULONG)Ctx->SpiConnId.HighPart, (ULONG)Ctx->SpiConnId.LowPart);
            break;
        }
    }

    if (!Ctx->SpiFound) {
        RGPAD_LOG("no SPI1 connection resource in _CRS; analog sticks disabled%s", "");
    }
}

VOID
RgPadSpiClose(
    _Inout_ PRGPAD_DEVICE_CONTEXT Ctx
    )
{
    if (Ctx->SpiTarget != NULL) {
        WdfIoTargetClose(Ctx->SpiTarget);
        WdfObjectDelete(Ctx->SpiTarget);
        Ctx->SpiTarget = NULL;
    }
}

static BOOLEAN
RgPadSpiEnsureOpen(
    _Inout_ PRGPAD_DEVICE_CONTEXT Ctx
    )
{
    UNICODE_STRING             path;
    WCHAR                      pathBuf[RESOURCE_HUB_PATH_CHARS];
    WDF_OBJECT_ATTRIBUTES      attr;
    WDF_IO_TARGET_OPEN_PARAMS  openParams;
    NTSTATUS                   status;
    ULONG64                    now;

    if (!Ctx->SpiFound) {
        return FALSE;
    }

    if (Ctx->SpiTarget != NULL) {
        return TRUE;
    }

    now = KeQueryInterruptTime();
    if (now < Ctx->SpiNextRetryTicks) {
        return FALSE;
    }
    Ctx->SpiNextRetryTicks = now + (ULONG64)RGPAD_SPI_RETRY_MS * 10000ULL;

    RtlInitEmptyUnicodeString(&path, pathBuf, sizeof(pathBuf));
    status = RESOURCE_HUB_CREATE_PATH_FROM_ID(&path,
                                              Ctx->SpiConnId.LowPart,
                                              Ctx->SpiConnId.HighPart);
    if (!NT_SUCCESS(status)) {
        RGPAD_LOG("RESOURCE_HUB_CREATE_PATH_FROM_ID failed 0x%08X", status);
        return FALSE;
    }

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = Ctx->Device;
    status = WdfIoTargetCreate(Ctx->Device, &attr, &Ctx->SpiTarget);
    if (!NT_SUCCESS(status)) {
        Ctx->SpiTarget = NULL;
        RGPAD_LOG("WdfIoTargetCreate(SPI) failed 0x%08X", status);
        return FALSE;
    }

    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&openParams, &path,
                                                GENERIC_READ | GENERIC_WRITE);
    openParams.ShareAccess = 0;
    openParams.CreateDisposition = FILE_OPEN;
    openParams.FileAttributes = FILE_ATTRIBUTE_NORMAL;

    status = WdfIoTargetOpen(Ctx->SpiTarget, &openParams);
    if (!NT_SUCCESS(status)) {
        if ((Ctx->SpiErrors % 10U) == 0U) {
            RGPAD_LOG("WdfIoTargetOpen(SPI %wZ) failed 0x%08X (will retry)", &path, status);
        }
        Ctx->SpiErrors++;
        WdfObjectDelete(Ctx->SpiTarget);
        Ctx->SpiTarget = NULL;
        return FALSE;
    }

    Ctx->SpiConsecutiveErrors = 0U;
    RGPAD_LOG("opened SPI1 joystick MCU target %wZ", &path);
    return TRUE;
}

BOOLEAN
RgPadSpiPoll(
    _Inout_ PRGPAD_DEVICE_CONTEXT Ctx,
    _Out_ PRGPAD_ANALOG_STATE Analog
    )
{
    UCHAR                        txBuf[RGPAD_SPI_FRAME_BYTES];
    UCHAR                        rxBuf[RGPAD_SPI_FRAME_BYTES];
    struct {
        SPB_TRANSFER_LIST        List;
        SPB_TRANSFER_LIST_ENTRY  RxEntry;
    }                            fd;
    WDF_MEMORY_DESCRIPTOR        inDesc;
    WDF_REQUEST_SEND_OPTIONS     opts;
    ULONG_PTR                    bytesTransferred = 0;
    NTSTATUS                     status;

    RtlZeroMemory(Analog, sizeof(*Analog));

    if (!RgPadSpiEnsureOpen(Ctx)) {
        return FALSE;
    }

    RtlZeroMemory(txBuf, sizeof(txBuf));
    RtlCopyMemory(txBuf, mSpiTxCmd, sizeof(mSpiTxCmd));
    RtlZeroMemory(rxBuf, sizeof(rxBuf));

    SPB_TRANSFER_LIST_INIT(&fd.List, 2);
    fd.List.Transfers[0] = SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(
                               SpbTransferDirectionToDevice,
                               0,
                               txBuf,
                               sizeof(txBuf));
    fd.RxEntry = SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(
                     SpbTransferDirectionFromDevice,
                     0,
                     rxBuf,
                     sizeof(rxBuf));

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, &fd, (ULONG)sizeof(fd));
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(50));

    status = WdfIoTargetSendIoctlSynchronously(Ctx->SpiTarget,
                                               NULL,
                                               IOCTL_SPB_FULL_DUPLEX,
                                               &inDesc,
                                               NULL,
                                               &opts,
                                               &bytesTransferred);
    if (!NT_SUCCESS(status)) {
        Ctx->SpiErrors++;
        Ctx->SpiConsecutiveErrors++;
        if ((Ctx->SpiConsecutiveErrors == 1U) || ((Ctx->SpiConsecutiveErrors % 25U) == 0U)) {
            RGPAD_LOG("IOCTL_SPB_FULL_DUPLEX failed 0x%08X (consecutive %u)",
                      status, Ctx->SpiConsecutiveErrors);
        }
        if (Ctx->SpiConsecutiveErrors >= 10U) {
            RgPadSpiClose(Ctx);
            Ctx->SpiNextRetryTicks = KeQueryInterruptTime() + (ULONG64)RGPAD_SPI_RETRY_MS * 10000ULL;
        }
        return FALSE;
    }

    Ctx->SpiConsecutiveErrors = 0U;

    if (!RgPadSpiParseFrame(rxBuf, sizeof(rxBuf), &Ctx->Settings, &Ctx->SpiCal, Analog)) {
        Ctx->SpiErrors++;
        return FALSE;
    }

    if (Ctx->SpiCal.Calibrated && !Ctx->SpiCal.LoggedFirstFrame) {
        Ctx->SpiCal.LoggedFirstFrame = TRUE;
        RGPAD_LOG("SPI1 joystick calibrated: centers=(%d,%d,%d,%d) trigBase=(%d,%d)",
                  Ctx->SpiCal.Center[0], Ctx->SpiCal.Center[1],
                  Ctx->SpiCal.Center[2], Ctx->SpiCal.Center[3],
                  Ctx->SpiCal.TrigBase[0], Ctx->SpiCal.TrigBase[1]);
    }

    return TRUE;
}

#endif /* !RGPAD_HOST_TEST */
