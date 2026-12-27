/*
 * syna7500.h - Synaptics TD4310 RMI4 touch controller as a HID touch screen
 *
 * Target: Windows on ARM64.  Binds ACPI\SYNA7500, which the Anbernic RG Vita
 * Pro firmware (edk2-rk3576) publishes under \_SB.I2C0 as device TCH0, with the
 * I2C address the firmware found at boot (0x70, or 0x38 / 0x20) and the
 * controller's interrupt line on GPIO0_PC5.
 *
 * The controller is read over SPB (rk3xi2c) and every frame is handed to the
 * Virtual HID Framework, which enumerates the HID touch screen child that the
 * in-box HID stack then drives.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */
#pragma once

#include <ntddk.h>
#include <wdf.h>
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>
#include <spb.h>
#include <vhf.h>

#include "Rmi4Core.h"

#define SYNA_POOL_TAG    'a5yS'

/*
 * The panel is 5.5 inch 1080x1920 native portrait, and Windows' WDDM display
 * driver (maliwddm) hands Desktop Window Manager the native 1080x1920 source
 * mode without pre-rotation (Rotation.Angle = 0).  Report native portrait
 * coordinates (0..1079 x 0..1919) so Windows touch input aligns with the
 * display and automatically tracks any OS rotation setting.
 */
#define SYNA_LOGICAL_MAX_X    1079
#define SYNA_LOGICAL_MAX_Y    1919

/*
 * Active area in units of 0.1 mm (HID unit centimetre, exponent -2).  A
 * 5.5 inch 9:16 portrait panel is 68.5 x 121.8 mm.
 */
#define SYNA_PHYSICAL_MAX_X   685
#define SYNA_PHYSICAL_MAX_Y   1218

#define SYNA_REPORT_ID_TOUCH      1
#define SYNA_REPORT_ID_MAX_COUNT  2

#define SYNA_MAX_FINGERS      RMI4_MAX_FINGERS

/*
 * Poll the controller.  The interrupt line is on GPIO0_PC5, which the GPIO
 * class extension owns; a driver that only has the I2C connection cannot
 * connect to it, so the controller is polled instead.  10 ms is the interval
 * the upstream gt9271 driver uses for the same reason.
 */
#define SYNA_POLL_MS          10
#define SYNA_I2C_TIMEOUT_MS   1500

/* RMI4 I2C page select register (8-bit register offset, page via 0xFF). */
#define RMI4_REG_PAGE_SELECT  0xFFU

#include <pshpack1.h>
typedef struct _SYNA_HID_CONTACT {
    UCHAR   Flags;          /* bit 0 tip switch */
    UCHAR   ContactId;
    USHORT  X;
    USHORT  Y;
} SYNA_HID_CONTACT;

typedef struct _SYNA_HID_INPUT_REPORT {
    UCHAR           ReportId;
    SYNA_HID_CONTACT  Contact[SYNA_MAX_FINGERS];
    USHORT          ScanTime;
    UCHAR           ContactCount;
} SYNA_HID_INPUT_REPORT;

typedef struct _SYNA_HID_FEATURE_MAX_COUNT {
    UCHAR   ReportId;
    UCHAR   ContactCountMaximum;
} SYNA_HID_FEATURE_MAX_COUNT;
#include <poppack.h>

C_ASSERT(sizeof(SYNA_HID_CONTACT) == 6);
C_ASSERT(sizeof(SYNA_HID_INPUT_REPORT) == 64);

typedef struct _SYNA_POINT {
    UCHAR   Id;
    USHORT  X;
    USHORT  Y;
} SYNA_POINT;

typedef struct _SYNA_DEVICE_CONTEXT {
    WDFDEVICE       Device;
    WDFIOTARGET     SpbTarget;
    LARGE_INTEGER   SpbConnectionId;
    BOOLEAN         HaveSpb;
    WDFTIMER        Timer;
    WDFWAITLOCK     Lock;
    VHFHANDLE       Vhf;
    BOOLEAN         VhfStarted;
    BOOLEAN         Running;

    /* The controller as it was found. */
    RMI4_FUNCTION_INFO  F01;
    RMI4_FUNCTION_INFO  F12;
    RMI4_FUNCTION_INFO  F11;
    RMI4_F12_CONFIG     F12Cfg;
    UINT16              SensorMaxX;
    UINT16              SensorMaxY;
    UINT8               MaxFingers;
    UINT8               FingerStride;
    UINT8               ReportEnable;
    UINT8               Data1Offset;
    USHORT              Data1Size;
    UINT8               DataBase;        /* data register base of the sensor function */
    UINT8               CurrentPage;
    ULONG               RotationDegrees;

    /* Contacts down after the last frame sent. */
    SYNA_POINT       Down[SYNA_MAX_FINGERS];
    ULONG            DownCount;

    ULONG            ReadErrors;
    ULONG            IdlePolls;
    ULONG            ReconfigCooldown;

    /* Non-paged SPB request scratch (device context is NonPagedPool). */
    SPB_TRANSFER_LIST_AND_ENTRIES(2) SpbSeq;
    UCHAR                            SpbAddr;
    UCHAR                            SpbIoBuf[260];
} SYNA_DEVICE_CONTEXT, *PSYNA_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SYNA_DEVICE_CONTEXT, SynaGetContext)

#define SYNA_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "syna7500: " fmt "\n", __VA_ARGS__)
