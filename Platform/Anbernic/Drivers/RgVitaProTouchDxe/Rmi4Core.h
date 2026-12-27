/** @file
 *
 *  Rmi4Core.h -- Pure C Synaptics DSX / RMI4 descriptor, report parsing, and
 *  panel-to-screen rotation helpers (shared between RgVitaProTouchDxe and host tests).
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef RGVITA_RMI4_CORE_H_
#define RGVITA_RMI4_CORE_H_

//
// The core is built three ways: as part of the UEFI driver (Base.h types),
// as part of the host test (stdint types), and as part of the Windows on
// ARM64 driver (ntddk types).  RGVITA_WINDOWS selects the third one.
//
#ifdef RGVITA_HOST_TEST
#ifndef RGVITA_HOST_TYPES_
#define RGVITA_HOST_TYPES_
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef int32_t   INT32;
typedef size_t    UINTN;
typedef bool      BOOLEAN;
typedef char      CHAR8;
#ifndef TRUE
#define TRUE   true
#define FALSE  false
#endif
#ifndef VOID
#define VOID   void
#endif
#ifndef CONST
#define CONST  const
#endif
#ifndef STATIC
#define STATIC static
#endif
#ifndef IN
#define IN
#define OUT
#endif
#endif
#endif

#ifdef RGVITA_WINDOWS
//
// The Windows headers have no UINTN; the kernel spells it SIZE_T.
//
#ifndef UINTN
typedef SIZE_T UINTN;
#endif
#endif

#define RMI4_PAGE_SELECT_REG       0xFFU
#define RMI4_PDT_START_ADDR        0xE9U
#define RMI4_PDT_END_ADDR          0x05U
#define RMI4_PDT_ENTRY_SIZE        6U
#define RMI4_MAX_PAGES             4U
#define RMI4_VENDOR_SYNAPTICS      0x01U

#define RMI4_FN_01_DEVICE_CTRL     0x01U
#define RMI4_FN_11_2D_SENSOR       0x11U
#define RMI4_FN_12_2D_SENSOR       0x12U

#define RMI4_F01_STATUS_UNCONFIGURED  0x80U
#define RMI4_F01_CTRL_CONFIGURED      0x80U
#define RMI4_F01_CTRL_NOSLEEP         0x04U

#define RMI4_F12_RPT_TYPE          (1U << 0)
#define RMI4_F12_RPT_X_LSB         (1U << 1)
#define RMI4_F12_RPT_X_MSB         (1U << 2)
#define RMI4_F12_RPT_Y_LSB         (1U << 3)
#define RMI4_F12_RPT_Y_MSB         (1U << 4)
#define RMI4_F12_RPT_Z             (1U << 5)
#define RMI4_F12_RPT_WX            (1U << 6)
#define RMI4_F12_RPT_WY            (1U << 7)
#define RMI4_F12_RPT_MIN_XY        (RMI4_F12_RPT_TYPE | RMI4_F12_RPT_X_LSB | RMI4_F12_RPT_X_MSB | RMI4_F12_RPT_Y_LSB | RMI4_F12_RPT_Y_MSB)

#define RMI4_MAX_FINGERS           10U

typedef struct {
  UINT8    QueryBase;
  UINT8    CmdBase;
  UINT8    CtrlBase;
  UINT8    DataBase;
  UINT8    IntrSrcCount;
  UINT8    FnNumber;
  UINT8    Page;
  UINT8    IrqRegOffset;
  UINT8    IrqMask;
  BOOLEAN  Present;
} RMI4_FUNCTION_INFO;

typedef struct {
  UINT8    Data1Offset;
  UINT8    Ctrl8Offset;
  UINT8    Ctrl23Offset;
  UINT8    Ctrl28Offset;
  UINT8    ReportEnable;
  UINT8    FingerStride;
  UINT8    MaxFingers;
  UINT16   MaxX;
  UINT16   MaxY;
} RMI4_F12_CONFIG;

typedef struct {
  UINT8    MaxFingers;
  UINT8    StatusRegCount;
  UINT16   MaxX;
  UINT16   MaxY;
} RMI4_F11_CONFIG;

typedef struct {
  BOOLEAN  Touching;
  UINT16   X;
  UINT16   Y;
  UINT8    TouchCount;
} RMI4_TOUCH_SAMPLE;

//
// One finger of a report.  The Windows driver needs every finger with its own
// position, so that Windows can track a contact id across frames; the UEFI
// touch driver only ever shows the primary contact and uses the plain
// RMI4_TOUCH_SAMPLE above.
//
typedef struct {
  BOOLEAN  Present;
  UINT16   X;
  UINT16   Y;
} RMI4_FINGER;

typedef enum {
  RGVITA_VK_MODE_NONE = 0,
  RGVITA_VK_MODE_SIMPLE_TOP,
  RGVITA_VK_MODE_SIMPLE_BOTTOM,
  RGVITA_VK_MODE_FULL_TOP,
  RGVITA_VK_MODE_FULL_BOTTOM
} RGVITA_VK_MODE;

UINT8
Rmi4CountSetBitsBefore (
  IN UINT32  Mask,
  IN UINT8   TargetBit
  );

VOID
Rmi4ParseF12Query5 (
  IN  CONST UINT8      Query5[5],
  OUT RMI4_F12_CONFIG  *Cfg
  );

UINT8
Rmi4ComputeF12FingerStride (
  IN UINT8  ReportEnable
  );

VOID
Rmi4ParseF12FingerPacket (
  IN  CONST UINT8        *FingerBuf,
  IN  UINT8              MaxFingers,
  IN  UINT8              FingerStride,
  IN  UINT8              ReportEnable,
  OUT RMI4_TOUCH_SAMPLE  *Sample
  );

VOID
Rmi4ParseF11FingerData (
  IN  CONST UINT8        *DataBuf,
  IN  UINTN              DataLen,
  IN  UINT8              MaxFingers,
  OUT RMI4_TOUCH_SAMPLE  *Sample
  );

//
// Per-finger variants of the two parsers above.  Both fill Fingers[0..MaxFingers-1]
// and return how many of them are down.
//
UINT8
Rmi4ParseF12FingerPacketEx (
  IN  CONST UINT8  *FingerBuf,
  IN  UINT8        MaxFingers,
  IN  UINT8        FingerStride,
  IN  UINT8        ReportEnable,
  OUT RMI4_FINGER  *Fingers
  );

UINT8
Rmi4ParseF11FingerDataEx (
  IN  CONST UINT8  *DataBuf,
  IN  UINTN        DataLen,
  IN  UINT8        MaxFingers,
  OUT RMI4_FINGER  *Fingers
  );

VOID
RgVitaScaleAndRotateTouch (
  IN  UINT16  RawX,
  IN  UINT16  RawY,
  IN  UINT16  SensorMaxX,
  IN  UINT16  SensorMaxY,
  IN  UINT16  NativePanelWidth,
  IN  UINT16  NativePanelHeight,
  IN  UINT16  RotationDegrees,
  OUT UINT64  *OutX,
  OUT UINT64  *OutY,
  OUT UINT64  *OutMaxX,
  OUT UINT64  *OutMaxY
  );

UINT8
RgVitaDetectVkCorner (
  IN UINT64  X,
  IN UINT64  Y,
  IN UINT32  ScreenWidth,
  IN UINT32  ScreenHeight
  );

RGVITA_VK_MODE
RgVitaToggleVkMode (
  IN RGVITA_VK_MODE  CurrentMode,
  IN UINT8           Corner
  );

VOID
RgVitaMapVkCornerTarget (
  IN  UINT8   Corner,
  IN  UINT32  ScreenWidth,
  IN  UINT32  ScreenHeight,
  OUT UINT64  *VkX,
  OUT UINT64  *VkY
  );

BOOLEAN
RgVitaPointInVkBody (
  IN  RGVITA_VK_MODE  Mode,
  IN  UINT64          X,
  IN  UINT64          Y,
  IN  UINT32          ScreenWidth,
  IN  UINT32          ScreenHeight,
  OUT BOOLEAN         *IsHideKey
  );

#endif
