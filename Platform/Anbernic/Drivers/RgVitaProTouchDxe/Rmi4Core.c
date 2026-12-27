/** @file
 *
 *  Rmi4Core.c -- Synaptics DSX / RMI4 packet & descriptor parsing + coordinate
 *  scaling & display rotation math.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#if defined(RGVITA_WINDOWS)
#include <ntddk.h>
#elif !defined(RGVITA_HOST_TEST)
#include <Base.h>
#endif

#include "Rmi4Core.h"

UINT8
Rmi4CountSetBitsBefore (
  IN UINT32  Mask,
  IN UINT8   TargetBit
  )
{
  UINT8  Count;
  UINT8  Bit;

  Count = 0;
  for (Bit = 0; Bit < TargetBit; Bit++) {
    if (((Mask >> Bit) & 1U) != 0) {
      Count++;
    }
  }

  return Count;
}

VOID
Rmi4ParseF12Query5 (
  IN  CONST UINT8      Query5[5],
  OUT RMI4_F12_CONFIG  *Cfg
  )
{
  UINT32  PresentMask;
  UINT8   Count;
  UINT8   Idx;

  Count = Query5[0];
  if (Count > 4U) {
    Count = 4U;
  }

  PresentMask = 0;
  for (Idx = 0; Idx < Count; Idx++) {
    PresentMask |= (UINT32)Query5[1U + Idx] << (Idx * 8U);
  }

  Cfg->Ctrl8Offset  = Rmi4CountSetBitsBefore (PresentMask, 8);
  Cfg->Ctrl23Offset = Rmi4CountSetBitsBefore (PresentMask, 23);
  Cfg->Ctrl28Offset = Rmi4CountSetBitsBefore (PresentMask, 28);
}

UINT8
Rmi4ComputeF12FingerStride (
  IN UINT8  ReportEnable
  )
{
  UINT8  Stride;
  UINT8  Bit;

  Stride = 0;
  for (Bit = 0; Bit < 8; Bit++) {
    if (((ReportEnable >> Bit) & 1U) != 0) {
      Stride++;
    }
  }

  return (Stride >= 5U) ? Stride : 5U;
}

VOID
Rmi4ParseF12FingerPacket (
  IN  CONST UINT8        *FingerBuf,
  IN  UINT8              MaxFingers,
  IN  UINT8              FingerStride,
  IN  UINT8              ReportEnable,
  OUT RMI4_TOUCH_SAMPLE  *Sample
  )
{
  UINT8        Finger;
  UINT8        Count;
  BOOLEAN      HavePrimary;
  UINT16       PrimX;
  UINT16       PrimY;
  CONST UINT8  *Rec;
  UINT8        ObjStatus;
  UINT8        OffType;
  UINT8        OffXL;
  UINT8        OffXH;
  UINT8        OffYL;
  UINT8        OffYH;

  Sample->Touching   = FALSE;
  Sample->X          = 0;
  Sample->Y          = 0;
  Sample->TouchCount = 0;

  if ((FingerBuf == NULL) || (MaxFingers == 0) || (FingerStride < 5)) {
    return;
  }

  if ((ReportEnable & RMI4_F12_RPT_MIN_XY) != RMI4_F12_RPT_MIN_XY) {
    return;
  }

  OffType = 0;
  OffXL   = Rmi4CountSetBitsBefore (ReportEnable, 1);
  OffXH   = Rmi4CountSetBitsBefore (ReportEnable, 2);
  OffYL   = Rmi4CountSetBitsBefore (ReportEnable, 3);
  OffYH   = Rmi4CountSetBitsBefore (ReportEnable, 4);

  Count       = 0;
  HavePrimary = FALSE;
  PrimX       = 0;
  PrimY       = 0;

  for (Finger = 0; Finger < MaxFingers; Finger++) {
    Rec       = FingerBuf + ((UINTN)Finger * FingerStride);
    ObjStatus = Rec[OffType];
    if ((ObjStatus & 0x0FU) != 0U) {
      Count++;
      if (!HavePrimary) {
        PrimX       = (UINT16)Rec[OffXL] | ((UINT16)Rec[OffXH] << 8);
        PrimY       = (UINT16)Rec[OffYL] | ((UINT16)Rec[OffYH] << 8);
        HavePrimary = TRUE;
      }
    }
  }

  if (HavePrimary) {
    Sample->Touching   = TRUE;
    Sample->X          = PrimX;
    Sample->Y          = PrimY;
    Sample->TouchCount = Count;
  }
}

VOID
Rmi4ParseF11FingerData (
  IN  CONST UINT8        *DataBuf,
  IN  UINTN              DataLen,
  IN  UINT8              MaxFingers,
  OUT RMI4_TOUCH_SAMPLE  *Sample
  )
{
  UINT8        StatusRegs;
  UINT8        Finger;
  UINT8        FingerState;
  UINT8        Count;
  BOOLEAN      HavePrimary;
  UINT16       PrimX;
  UINT16       PrimY;
  UINTN        RecOff;
  CONST UINT8  *Rec;

  Sample->Touching   = FALSE;
  Sample->X          = 0;
  Sample->Y          = 0;
  Sample->TouchCount = 0;

  if ((DataBuf == NULL) || (MaxFingers == 0)) {
    return;
  }

  StatusRegs = (UINT8)((MaxFingers + 3U) / 4U);
  if (DataLen < StatusRegs) {
    return;
  }

  Count       = 0;
  HavePrimary = FALSE;
  PrimX       = 0;
  PrimY       = 0;

  for (Finger = 0; Finger < MaxFingers; Finger++) {
    FingerState = (DataBuf[Finger / 4U] >> ((Finger % 4U) * 2U)) & 0x03U;
    if (FingerState != 0) {
      RecOff = StatusRegs + ((UINTN)Finger * 5U);
      if ((RecOff + 5U) > DataLen) {
        break;
      }

      Count++;
      if (!HavePrimary) {
        Rec         = DataBuf + RecOff;
        PrimX       = ((UINT16)Rec[0] << 4) | (Rec[2] & 0x0FU);
        PrimY       = ((UINT16)Rec[1] << 4) | ((Rec[2] >> 4) & 0x0FU);
        HavePrimary = TRUE;
      }
    }
  }

  if (HavePrimary) {
    Sample->Touching   = TRUE;
    Sample->X          = PrimX;
    Sample->Y          = PrimY;
    Sample->TouchCount = Count;
  }
}

//
// Per-finger variant of Rmi4ParseF12FingerPacket: every finger of the report
// with its own position, not just the primary one.  The Windows driver needs
// this so that it can give every contact an id of its own.
//
UINT8
Rmi4ParseF12FingerPacketEx (
  IN  CONST UINT8  *FingerBuf,
  IN  UINT8        MaxFingers,
  IN  UINT8        FingerStride,
  IN  UINT8        ReportEnable,
  OUT RMI4_FINGER  *Fingers
  )
{
  UINT8        Finger;
  UINT8        Count;
  UINT8        OffType;
  UINT8        OffXL;
  UINT8        OffXH;
  UINT8        OffYL;
  UINT8        OffYH;
  CONST UINT8  *Rec;

  if ((FingerBuf == NULL) || (Fingers == NULL) || (MaxFingers == 0U) ||
      (FingerStride < 5U))
  {
    return 0U;
  }

  if ((ReportEnable & RMI4_F12_RPT_MIN_XY) != RMI4_F12_RPT_MIN_XY) {
    return 0U;
  }

  OffType = 0;
  OffXL   = Rmi4CountSetBitsBefore (ReportEnable, 1);
  OffXH   = Rmi4CountSetBitsBefore (ReportEnable, 2);
  OffYL   = Rmi4CountSetBitsBefore (ReportEnable, 3);
  OffYH   = Rmi4CountSetBitsBefore (ReportEnable, 4);

  Count = 0;
  for (Finger = 0; Finger < MaxFingers; Finger++) {
    Rec = FingerBuf + ((UINTN)Finger * FingerStride);

    Fingers[Finger].Present = FALSE;
    Fingers[Finger].X       = 0;
    Fingers[Finger].Y       = 0;

    if ((Rec[OffType] & 0x0FU) == 0U) {
      continue;
    }

    Fingers[Finger].Present = TRUE;
    Fingers[Finger].X       = (UINT16)Rec[OffXL] | ((UINT16)Rec[OffXH] << 8);
    Fingers[Finger].Y       = (UINT16)Rec[OffYL] | ((UINT16)Rec[OffYH] << 8);
    Count++;
  }

  return Count;
}

//
// Per-finger variant of Rmi4ParseF11FingerData.
//
UINT8
Rmi4ParseF11FingerDataEx (
  IN  CONST UINT8  *DataBuf,
  IN  UINTN        DataLen,
  IN  UINT8        MaxFingers,
  OUT RMI4_FINGER  *Fingers
  )
{
  UINT8        StatusRegs;
  UINT8        Finger;
  UINT8        FingerState;
  UINT8        Count;
  UINTN        RecOff;
  CONST UINT8  *Rec;

  if ((DataBuf == NULL) || (Fingers == NULL) || (MaxFingers == 0U)) {
    return 0U;
  }

  StatusRegs = (UINT8)((MaxFingers + 3U) / 4U);
  if (DataLen < StatusRegs) {
    return 0U;
  }

  Count = 0;
  for (Finger = 0; Finger < MaxFingers; Finger++) {
    Fingers[Finger].Present = FALSE;
    Fingers[Finger].X       = 0;
    Fingers[Finger].Y       = 0;

    FingerState = (DataBuf[Finger / 4U] >> ((Finger % 4U) * 2U)) & 0x03U;
    if (FingerState == 0U) {
      continue;
    }

    RecOff = StatusRegs + ((UINTN)Finger * 5U);
    if ((RecOff + 5U) > DataLen) {
      break;
    }

    Rec                 = DataBuf + RecOff;
    Fingers[Finger].Present = TRUE;
    Fingers[Finger].X       = ((UINT16)Rec[0] << 4) | (Rec[2] & 0x0FU);
    Fingers[Finger].Y       = ((UINT16)Rec[1] << 4) | ((Rec[2] >> 4) & 0x0FU);
    Count++;
  }

  return Count;
}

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
  )
{
  UINT32  PanelX;
  UINT32  PanelY;
  UINT32  DenX;
  UINT32  DenY;

  DenX = (SensorMaxX > 0) ? SensorMaxX : NativePanelWidth;
  DenY = (SensorMaxY > 0) ? SensorMaxY : NativePanelHeight;

  if (RawX > DenX) {
    RawX = (UINT16)DenX;
  }
  if (RawY > DenY) {
    RawY = (UINT16)DenY;
  }

  PanelX = ((UINT32)RawX * NativePanelWidth) / (DenX + 1U);
  PanelY = ((UINT32)RawY * NativePanelHeight) / (DenY + 1U);
  if (PanelX >= NativePanelWidth) {
    PanelX = NativePanelWidth - 1U;
  }
  if (PanelY >= NativePanelHeight) {
    PanelY = NativePanelHeight - 1U;
  }

  //
  // Match LcdGraphicsOutputDxe & TouchKeysDxe rotation mapping, while
  // reporting Exclusive upper bounds (Width / Height) so VirtualKeyboardDxe's
  // strict `CurrentX < AbsoluteMaxX` check never rejects edge touches.
  //
  switch (RotationDegrees) {
    case 270:
      *OutX    = (UINT64)(NativePanelHeight - 1U - PanelY);
      *OutY    = (UINT64)PanelX;
      *OutMaxX = (UINT64)NativePanelHeight;
      *OutMaxY = (UINT64)NativePanelWidth;
      break;
    case 90:
      *OutX    = (UINT64)PanelY;
      *OutY    = (UINT64)(NativePanelWidth - 1U - PanelX);
      *OutMaxX = (UINT64)NativePanelHeight;
      *OutMaxY = (UINT64)NativePanelWidth;
      break;
    case 180:
      *OutX    = (UINT64)(NativePanelWidth - 1U - PanelX);
      *OutY    = (UINT64)(NativePanelHeight - 1U - PanelY);
      *OutMaxX = (UINT64)NativePanelWidth;
      *OutMaxY = (UINT64)NativePanelHeight;
      break;
    default:
      *OutX    = (UINT64)PanelX;
      *OutY    = (UINT64)PanelY;
      *OutMaxX = (UINT64)NativePanelWidth;
      *OutMaxY = (UINT64)NativePanelHeight;
      break;
  }
}

UINT8
RgVitaDetectVkCorner (
  IN UINT64  X,
  IN UINT64  Y,
  IN UINT32  ScreenWidth,
  IN UINT32  ScreenHeight
  )
{
  CONST UINT64  CornerW = 80ULL;
  CONST UINT64  CornerH = 60ULL;
  BOOLEAN       Left;
  BOOLEAN       Right;
  BOOLEAN       Top;
  BOOLEAN       Bottom;

  if ((ScreenWidth == 0U) || (ScreenHeight == 0U)) {
    return 0U;
  }

  Left   = (X < CornerW);
  Right  = ((X + CornerW) >= (UINT64)ScreenWidth);
  Top    = (Y < CornerH);
  Bottom = ((Y + CornerH) >= (UINT64)ScreenHeight);

  /*
   * VirtualKeyboardDxe's bottom corner hitboxes sit at Y = 570..600, which
   * ConvertCoordinate() cannot reach when GOP height is <= 570 (e.g. 960x540
   * at 2x UI scale). Map bottom-corner taps to top-left/top-right so every
   * corner icon cleanly toggles SimpleTop/FullTop and matches mVkMode.
   */
  if (Left && Top) {
    return 1U;
  }
  if (Left && Bottom) {
    return (ScreenHeight <= 570U) ? 1U : 2U;
  }
  if (Right && Top) {
    return 3U;
  }
  if (Right && Bottom) {
    return (ScreenHeight <= 570U) ? 3U : 4U;
  }

  return 0U;
}

RGVITA_VK_MODE
RgVitaToggleVkMode (
  IN RGVITA_VK_MODE  CurrentMode,
  IN UINT8           Corner
  )
{
  RGVITA_VK_MODE  Target;

  switch (Corner) {
    case 1U:
      Target = RGVITA_VK_MODE_SIMPLE_TOP;
      break;
    case 2U:
      Target = RGVITA_VK_MODE_SIMPLE_BOTTOM;
      break;
    case 3U:
      Target = RGVITA_VK_MODE_FULL_TOP;
      break;
    case 4U:
      Target = RGVITA_VK_MODE_FULL_BOTTOM;
      break;
    default:
      return CurrentMode;
  }

  return (CurrentMode == Target) ? RGVITA_VK_MODE_NONE : Target;
}

VOID
RgVitaMapVkCornerTarget (
  IN  UINT8   Corner,
  IN  UINT32  ScreenWidth,
  IN  UINT32  ScreenHeight,
  OUT UINT64  *VkX,
  OUT UINT64  *VkY
  )
{
  UINT64  TargetX;
  UINT64  TargetY;

  /*
   * VirtualKeyboardDxe hardcodes its four corner hitboxes in 800x600 screen
   * coordinates (0..30, 740..800 x 0..30, 570..600) while drawing icons at
   * actual GOP corners. Map visual corner hits to the centers of those boxes
   * so ConvertCoordinate() toggles the layout at 1920x1080 or 1080x1920.
   */
  switch (Corner) {
    case 1U:
      TargetX = 15ULL;
      TargetY = 15ULL;
      break;
    case 2U:
      TargetX = 15ULL;
      TargetY = (ScreenHeight <= 570U) ? 15ULL : 585ULL;
      break;
    case 3U:
      TargetX = 770ULL;
      TargetY = 15ULL;
      break;
    case 4U:
    default:
      TargetX = 770ULL;
      TargetY = (ScreenHeight <= 570U) ? 15ULL : 585ULL;
      break;
  }

  if ((ScreenWidth > 0U) && (TargetX >= (UINT64)ScreenWidth)) {
    TargetX = (UINT64)(ScreenWidth - 1U);
  }
  if ((ScreenHeight > 0U) && (TargetY >= (UINT64)ScreenHeight)) {
    TargetY = (UINT64)(ScreenHeight - 1U);
  }

  *VkX = TargetX;
  *VkY = TargetY;
}

BOOLEAN
RgVitaPointInVkBody (
  IN  RGVITA_VK_MODE  Mode,
  IN  UINT64          X,
  IN  UINT64          Y,
  IN  UINT32          ScreenWidth,
  IN  UINT32          ScreenHeight,
  OUT BOOLEAN         *IsHideKey
  )
{
  UINT32   BodyW;
  UINT32   BodyH;
  UINT32   DestX;
  UINT32   DestY;
  UINT64   RelX;
  UINT64   RelY;
  BOOLEAN  Hide;

  if (IsHideKey != NULL) {
    *IsHideKey = FALSE;
  }

  if ((Mode == RGVITA_VK_MODE_NONE) || (ScreenWidth == 0U) || (ScreenHeight == 0U)) {
    return FALSE;
  }

  if ((Mode == RGVITA_VK_MODE_SIMPLE_TOP) || (Mode == RGVITA_VK_MODE_SIMPLE_BOTTOM)) {
    BodyW = 100U;
    BodyH = 100U;
    DestX = (ScreenWidth >= 200U) ? (((ScreenWidth / 2U) - BodyW) / 4U) : 0U;
    DestY = (Mode == RGVITA_VK_MODE_SIMPLE_TOP) ? 0U : ((ScreenHeight >= BodyH) ? (ScreenHeight - BodyH) : 0U);
  } else {
    BodyW = 550U;
    BodyH = 200U;
    DestX = (ScreenWidth >= BodyW) ? ((ScreenWidth - BodyW) / 2U) : 0U;
    DestY = (Mode == RGVITA_VK_MODE_FULL_TOP) ? 0U : ((ScreenHeight >= BodyH) ? (ScreenHeight - BodyH) : 0U);
  }

  if ((X < (UINT64)DestX) || (X >= (UINT64)(DestX + BodyW)) ||
      (Y < (UINT64)DestY) || (Y >= (UINT64)(DestY + BodyH)))
  {
    return FALSE;
  }

  if (IsHideKey != NULL) {
    RelX = X - (UINT64)DestX;
    RelY = Y - (UINT64)DestY;
    Hide = FALSE;
    if ((Mode == RGVITA_VK_MODE_SIMPLE_TOP) || (Mode == RGVITA_VK_MODE_SIMPLE_BOTTOM)) {
      /* SimpleKeyboard row 0 (Y 0..50): Esc (0..50) and Enter (50..100) hide VK */
      Hide = (RelY < 50ULL);
    } else {
      /* FullKeyboard Esc (0..75, 150..200) and Enter (475..550, 100..150) hide VK */
      Hide = ((RelX < 75ULL) && (RelY >= 150ULL) && (RelY < 200ULL)) ||
             ((RelX >= 475ULL) && (RelX < 550ULL) && (RelY >= 100ULL) && (RelY < 150ULL));
    }
    *IsHideKey = Hide;
  }

  return TRUE;
}
