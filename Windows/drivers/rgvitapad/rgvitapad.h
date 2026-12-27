/*
 * rgvitapad.h - Anbernic RG Vita Pro onboard gamepad (GPIO3 buttons, SARADC
 *               HOME/PLAY buttons, and SPI1 analog joysticks/triggers)
 *
 * Target: Windows on ARM64.  Binds ACPI\RKCP0B70, which the RG Vita Pro
 * firmware (edk2-rk3576) publishes as device GKEY:
 *   - 19 GPIO3 buttons + volume rocker via GBTS ACPI method
 *   - HOME (SARADC ch1) and PLAY (SARADC ch3)
 *   - Analog joysticks and triggers via SPI1 CS0 (mcu,spi_joystick @ 1.4 MHz)
 *
 * Exposes:
 *   - Consumer Control (Volume Up/Down) through vhf.sys (Report ID 2)
 *   - By default (EnableXInput=1): a static Xbox 360 wired controller child
 *     PDO (USB\VID_045E&PID_028E, USB\MS_COMP_XUSB10) driven by inbox
 *     xusb22.sys for native XInput + DirectInput support.
 *   - When EnableXInput=0: a full HID Game Pad through vhf.sys (Report ID 1)
 *     carrying 4x16-bit axes, 2x8-bit triggers, and 19 buttons.
 *
 * Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */
#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include <acpiioct.h>
#include <ntstrsafe.h>

/*
 * The WDK defines READ_VOLATILE_ULONG and WRITE_VOLATILE_ULONG for x86 and
 * x64 only.  On ARM64 a volatile access is a plain ldr or str, and the block
 * mapped with MmMapIoSpace and MmNonCached is device memory, so the memory
 * type itself orders the access.
 */
#ifndef READ_VOLATILE_ULONG
#define READ_VOLATILE_ULONG(p)      (*(volatile ULONG *)(p))
#endif
#ifndef WRITE_VOLATILE_ULONG
#define WRITE_VOLATILE_ULONG(p, v)  (*(volatile ULONG *)(p) = (ULONG)(v))
#endif

#define RGPAD_POOL_TAG    'pGvR'

/* GPIO3 bank levels read through ACPI method GBTS (avoids conflicting with GPI3). */
#define RGPAD_BUTTONS_METHOD   "GBTS"

/* RK3576 SARADC v2 (RK3576 TRM V1.2 Part 1 chapter 18). */
#define SARADC_BASE           0x2AE00000UL
#define SARADC_CONV_CON       (SARADC_BASE + 0x000UL)
#define SARADC_T_PD_SOC       (SARADC_BASE + 0x004UL)
#define SARADC_T_DAS_SOC      (SARADC_BASE + 0x00CUL)
#define SARADC_INT_EN         (SARADC_BASE + 0x104UL)
#define SARADC_INT_STATUS     (SARADC_BASE + 0x110UL)
#define SARADC_DATA(Ch)       (SARADC_BASE + 0x120UL + ((Ch) * 4UL))
#define SARADC_VREF_UV        1800000U

/* CRU (RK3576 TRM V1.2 Part 1).  Write-enable mask sits in [31:16]. */
#define CRU_BASE              0x27200000UL
#define CRU_CLKSEL_CON58      (CRU_BASE + 0x3E8UL)
#define CRU_CLKGATE_CON13     (CRU_BASE + 0x834UL)
#define CRU_SOFTRST_CON13     (CRU_BASE + 0xA34UL)

/* Active-low buttons pull SARADC below 450 mV. */
#define RGPAD_PRESS_THRESHOLD_UV  450000U

/* 16 ms (~62.5 Hz) polling interval for responsive sticks and buttons. */
#define RGPAD_POLL_MS         16U

/* SPI1 joystick MCU protocol (from stock kernel.bin 0xffffffc008c76014). */
#define RGPAD_SPI_FRAME_BYTES     64U
#define RGPAD_SPI_RX_OFFSET       0x20U
#define RGPAD_SPI_HDR0            0x5AU
#define RGPAD_SPI_HDR1            0x3AU
#define RGPAD_SPI_CAL_SAMPLES     8U
#define RGPAD_SPI_RETRY_MS        2000U

typedef enum {
    RGPAD_BTN_A = 0,
    RGPAD_BTN_B,
    RGPAD_BTN_X,
    RGPAD_BTN_Y,
    RGPAD_BTN_L1,
    RGPAD_BTN_R1,
    RGPAD_BTN_SELECT,
    RGPAD_BTN_START,
    RGPAD_BTN_THUMBL,
    RGPAD_BTN_THUMBR,
    RGPAD_BTN_HOME,
    RGPAD_BTN_DPAD_UP,
    RGPAD_BTN_DPAD_DOWN,
    RGPAD_BTN_DPAD_LEFT,
    RGPAD_BTN_DPAD_RIGHT,
    RGPAD_BTN_L2,
    RGPAD_BTN_R2,
    RGPAD_BTN_MENU,
    RGPAD_BTN_PLAY,
    RGPAD_BUTTON_COUNT
} RGPAD_BUTTON;

/* Volume rocker (Consumer Control collection). */
#define RGPAD_CONSUMER_VOLUME_UP    0
#define RGPAD_CONSUMER_VOLUME_DOWN  1

#define RGPAD_REPORT_ID_GAMEPAD     1
#define RGPAD_REPORT_ID_CONSUMER    2

typedef struct _RGPAD_ANALOG_STATE {
    SHORT   LX;
    SHORT   LY;
    SHORT   RX;
    SHORT   RY;
    UCHAR   LT;
    UCHAR   RT;
} RGPAD_ANALOG_STATE, *PRGPAD_ANALOG_STATE;

typedef struct _RGPAD_SETTINGS {
    ULONG   EnableXInput;     /* 1 = Xbox 360 PDO (xusb22.sys), 0 = VHF HID gamepad */
    ULONG   SwapSticks;       /* 0 = ch[0,1] left, ch[2,3] right; 1 = swapped */
    ULONG   SwapAxesL;        /* 0 = (ch0,ch1)=(LX,LY); 1 = swapped */
    ULONG   SwapAxesR;        /* 0 = (ch2,ch3)=(RX,RY); 1 = swapped */
    ULONG   SwapTriggers;     /* 0 = ch4=LT, ch5=RT; 1 = swapped */
    ULONG   InvertLX;
    ULONG   InvertLY;
    ULONG   InvertRX;
    ULONG   InvertRY;
    ULONG   AxisScalePct;     /* percent, default 100 (matches stock tuning=100) */
    ULONG   Deadzone;         /* default 1500 (matches stock button-adc-deadzone) */
    ULONG   TriggerScalePct;  /* percent, default 150 */
    ULONG   TriggerDeadzone;  /* 0..255, default 8 */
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

#include <pshpack1.h>
typedef struct _RGPAD_GAMEPAD_REPORT {
    UCHAR   ReportId;
    SHORT   X;                /* Left stick X  (-32767..32767) */
    SHORT   Y;                /* Left stick Y  (-32767..32767) */
    SHORT   Rx;               /* Right stick X (-32767..32767) */
    SHORT   Ry;               /* Right stick Y (-32767..32767) */
    UCHAR   Z;                /* Left trigger  (0..255)        */
    UCHAR   Rz;               /* Right trigger (0..255)        */
    UCHAR   Buttons[2];       /* buttons 1..16                 */
    UCHAR   Buttons3;         /* buttons 17..19, 5 pad bits    */
} RGPAD_GAMEPAD_REPORT;

typedef struct _RGPAD_CONSUMER_REPORT {
    UCHAR   ReportId;
    UCHAR   UsageBits;        /* bit 0 = Vol+, bit 1 = Vol-, 6 pad bits */
} RGPAD_CONSUMER_REPORT;

typedef struct _RGPAD_XINPUT_REPORT {
    UCHAR   MessageType;      /* 0x00 */
    UCHAR   PacketSize;       /* 0x14 (20 bytes) */
    UCHAR   ButtonsLo;        /* D-pad, Start, Back, LThumb, RThumb */
    UCHAR   ButtonsHi;        /* LB, RB, Guide, (reserved), A, B, X, Y */
    UCHAR   LeftTrigger;
    UCHAR   RightTrigger;
    SHORT   ThumbLX;
    SHORT   ThumbLY;
    SHORT   ThumbRX;
    SHORT   ThumbRY;
    UCHAR   Reserved[6];
} RGPAD_XINPUT_REPORT;
#include <poppack.h>

C_ASSERT(sizeof(RGPAD_GAMEPAD_REPORT) == 14);
C_ASSERT(sizeof(RGPAD_CONSUMER_REPORT) == 2);
C_ASSERT(sizeof(RGPAD_XINPUT_REPORT) == 20);

typedef struct _RGPAD_DEVICE_CONTEXT {
    WDFDEVICE       Device;
    WDFTIMER        Timer;
    WDFWAITLOCK     Lock;
    VHFHANDLE       Vhf;
    BOOLEAN         VhfStarted;
    BOOLEAN         Running;

    RGPAD_SETTINGS  Settings;

    /* Mapped CRU and SARADC register blocks. */
    volatile ULONG *Cru;
    volatile ULONG *Saradc;
    ULONG           CruLength;
    ULONG           SaradcLength;

    /* SPI1 joystick MCU SPB target. */
    BOOLEAN               SpiFound;
    LARGE_INTEGER         SpiConnId;
    WDFIOTARGET           SpiTarget;
    ULONG64               SpiNextRetryTicks;
    ULONG                 SpiConsecutiveErrors;
    RGPAD_SPI_CALIBRATION SpiCal;

    /* Optional static Xbox 360 child PDO (when Settings.EnableXInput != 0). */
    WDFDEVICE       XusbPdo;

    /* Last reported states. */
    ULONG               Buttons;          /* bit per RGPAD_BUTTON */
    ULONG               Consumer;         /* bit per RGPAD_CONSUMER_* */
    RGPAD_ANALOG_STATE  Analog;

    ULONG           ReadErrors;
    ULONG           AcpiErrors;
    ULONG           SpiErrors;
} RGPAD_DEVICE_CONTEXT, *PRGPAD_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RGPAD_DEVICE_CONTEXT, RgPadGetContext)

#define RGPAD_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rgvitapad: " fmt "\n", __VA_ARGS__)

/* spi_joy.c */
VOID
RgPadSpiInitDefaults(
    _Out_ PRGPAD_SETTINGS Settings
    );

BOOLEAN
RgPadSpiParseFrame(
    _In_reads_bytes_(Length) const UCHAR *Rx,
    _In_ ULONG Length,
    _In_ const RGPAD_SETTINGS *Settings,
    _Inout_ PRGPAD_SPI_CALIBRATION Cal,
    _Out_ PRGPAD_ANALOG_STATE Out
    );

VOID
RgPadSpiFindResource(
    _Inout_ PRGPAD_DEVICE_CONTEXT Ctx,
    _In_ WDFCMRESLIST ResourcesTranslated
    );

VOID
RgPadSpiClose(
    _Inout_ PRGPAD_DEVICE_CONTEXT Ctx
    );

BOOLEAN
RgPadSpiPoll(
    _Inout_ PRGPAD_DEVICE_CONTEXT Ctx,
    _Out_ PRGPAD_ANALOG_STATE Analog
    );

/* xusb_pdo.c */
NTSTATUS
RgPadXusbCreatePdo(
    _In_ WDFDEVICE ParentDevice,
    _Out_ WDFDEVICE *PdoOut
    );

VOID
RgPadXusbUpdate(
    _In_opt_ WDFDEVICE Pdo,
    _In_ ULONG Buttons,
    _In_ const RGPAD_ANALOG_STATE *Analog
    );
