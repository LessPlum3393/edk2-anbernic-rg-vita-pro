/** @file
 *
 *  GamepadCore.c -- Hardware-agnostic button mapping, key repeat, cursor speed
 *  ramping, and \EFI\Xbox360\config.ini parser for Anbernic RG Vita Pro.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef RGVITA_HOST_TEST
#include <Base.h>
#include <Library/BaseMemoryLib.h>
#include <Protocol/SimpleTextIn.h>
#endif

#include "GamepadCore.h"

#define RGVITA_SCAN_NULL       0x0000U
#define RGVITA_SCAN_UP         0x0001U
#define RGVITA_SCAN_DOWN       0x0002U
#define RGVITA_SCAN_RIGHT      0x0003U
#define RGVITA_SCAN_LEFT       0x0004U
#define RGVITA_SCAN_HOME       0x0005U
#define RGVITA_SCAN_END        0x0006U
#define RGVITA_SCAN_INSERT     0x0007U
#define RGVITA_SCAN_DELETE     0x0008U
#define RGVITA_SCAN_PAGE_UP    0x0009U
#define RGVITA_SCAN_PAGE_DOWN  0x000AU
#define RGVITA_SCAN_F1         0x000BU
#define RGVITA_SCAN_F2         0x000CU
#define RGVITA_SCAN_F3         0x000DU
#define RGVITA_SCAN_F4         0x000EU
#define RGVITA_SCAN_F5         0x000FU
#define RGVITA_SCAN_F6         0x0010U
#define RGVITA_SCAN_F7         0x0011U
#define RGVITA_SCAN_F8         0x0012U
#define RGVITA_SCAN_F9         0x0013U
#define RGVITA_SCAN_F10        0x0014U
#define RGVITA_SCAN_F11        0x0015U
#define RGVITA_SCAN_F12        0x0016U
#define RGVITA_SCAN_ESC        0x0017U

STATIC
RGVITA_ACTION
MakeKey (
  IN UINT16  ScanCode,
  IN UINT16  UnicodeChar
  )
{
  RGVITA_ACTION  Act;

  Act.Type        = RGVITA_ACT_KEY;
  Act.ScanCode    = ScanCode;
  Act.UnicodeChar = UnicodeChar;
  return Act;
}

STATIC
RGVITA_ACTION
MakeType (
  IN UINT8  Type
  )
{
  RGVITA_ACTION  Act;

  Act.Type        = Type;
  Act.ScanCode    = 0;
  Act.UnicodeChar = 0;
  return Act;
}

STATIC
CHAR8
AsciiLower (
  IN CHAR8  Ch
  )
{
  if ((Ch >= 'A') && (Ch <= 'Z')) {
    return (CHAR8)(Ch - 'A' + 'a');
  }

  return Ch;
}

STATIC
BOOLEAN
AsciiEqIgnoreCase (
  IN CONST CHAR8  *A,
  IN CONST CHAR8  *B
  )
{
  while ((*A != '\0') && (*B != '\0')) {
    if (AsciiLower (*A) != AsciiLower (*B)) {
      return FALSE;
    }

    A++;
    B++;
  }

  return (*A == '\0') && (*B == '\0');
}

STATIC
BOOLEAN
ParseUnsignedInt (
  IN  CONST CHAR8  *Str,
  OUT UINT32       *Value
  )
{
  UINT32   Acc;
  BOOLEAN  Seen;

  Acc  = 0;
  Seen = FALSE;
  while ((*Str >= '0') && (*Str <= '9')) {
    Seen = TRUE;
    Acc  = Acc * 10U + (UINT32)(*Str - '0');
    Str++;
  }

  if (!Seen || (*Str != '\0')) {
    return FALSE;
  }

  *Value = Acc;
  return TRUE;
}

STATIC
BOOLEAN
ParseActionValue (
  IN  CONST CHAR8    *Val,
  OUT RGVITA_ACTION  *OutAct
  )
{
  if (AsciiEqIgnoreCase (Val, "None") || AsciiEqIgnoreCase (Val, "Disabled")) {
    *OutAct = MakeType (RGVITA_ACT_NONE);
    return TRUE;
  }

  if (AsciiEqIgnoreCase (Val, "Up") || AsciiEqIgnoreCase (Val, "UpArrow")) {
    *OutAct = MakeKey (RGVITA_SCAN_UP, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Down") || AsciiEqIgnoreCase (Val, "DownArrow")) {
    *OutAct = MakeKey (RGVITA_SCAN_DOWN, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Left") || AsciiEqIgnoreCase (Val, "LeftArrow")) {
    *OutAct = MakeKey (RGVITA_SCAN_LEFT, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Right") || AsciiEqIgnoreCase (Val, "RightArrow")) {
    *OutAct = MakeKey (RGVITA_SCAN_RIGHT, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Enter") || AsciiEqIgnoreCase (Val, "Return")) {
    *OutAct = MakeKey (RGVITA_SCAN_NULL, '\r');
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Esc") || AsciiEqIgnoreCase (Val, "Escape")) {
    *OutAct = MakeKey (RGVITA_SCAN_ESC, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Space") || AsciiEqIgnoreCase (Val, "SpaceBar")) {
    *OutAct = MakeKey (RGVITA_SCAN_NULL, ' ');
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Tab")) {
    *OutAct = MakeKey (RGVITA_SCAN_NULL, '\t');
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Backspace") || AsciiEqIgnoreCase (Val, "Back")) {
    *OutAct = MakeKey (RGVITA_SCAN_NULL, '\b');
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "PageUp") || AsciiEqIgnoreCase (Val, "PgUp")) {
    *OutAct = MakeKey (RGVITA_SCAN_PAGE_UP, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "PageDown") || AsciiEqIgnoreCase (Val, "PgDn")) {
    *OutAct = MakeKey (RGVITA_SCAN_PAGE_DOWN, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Home")) {
    *OutAct = MakeKey (RGVITA_SCAN_HOME, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "End")) {
    *OutAct = MakeKey (RGVITA_SCAN_END, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Delete") || AsciiEqIgnoreCase (Val, "Del")) {
    *OutAct = MakeKey (RGVITA_SCAN_DELETE, 0);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "Insert") || AsciiEqIgnoreCase (Val, "Ins")) {
    *OutAct = MakeKey (RGVITA_SCAN_INSERT, 0);
    return TRUE;
  }

  if ((AsciiLower (Val[0]) == 'f') && (Val[1] >= '1') && (Val[1] <= '9')) {
    UINT32  FNum;

    if (ParseUnsignedInt (Val + 1, &FNum) && (FNum >= 1U) && (FNum <= 12U)) {
      *OutAct = MakeKey ((UINT16)(RGVITA_SCAN_F1 + (FNum - 1U)), 0);
      return TRUE;
    }
  }

  if (AsciiEqIgnoreCase (Val, "MouseLeft") || AsciiEqIgnoreCase (Val, "LeftClick")) {
    *OutAct = MakeType (RGVITA_ACT_MOUSE_LEFT);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "MouseRight") || AsciiEqIgnoreCase (Val, "RightClick")) {
    *OutAct = MakeType (RGVITA_ACT_MOUSE_RIGHT);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "ScrollUp")) {
    *OutAct = MakeType (RGVITA_ACT_SCROLL_UP);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "ScrollDown")) {
    *OutAct = MakeType (RGVITA_ACT_SCROLL_DOWN);
    return TRUE;
  }
  if (AsciiEqIgnoreCase (Val, "ToggleMode") || AsciiEqIgnoreCase (Val, "MouseToggle")) {
    *OutAct = MakeType (RGVITA_ACT_TOGGLE_CURSOR_MODE);
    return TRUE;
  }

  if ((Val[0] >= 0x20) && (Val[0] < 0x7F) && (Val[1] == '\0')) {
    *OutAct = MakeKey (RGVITA_SCAN_NULL, (UINT16)(UINT8)Val[0]);
    return TRUE;
  }

  return FALSE;
}

STATIC
INT32
ButtonIndexFromIniKey (
  IN CONST CHAR8  *Key
  )
{
  if (AsciiEqIgnoreCase (Key, "DPadUp") || AsciiEqIgnoreCase (Key, "Up")) {
    return RGVITA_BTN_IDX_DPAD_UP;
  }
  if (AsciiEqIgnoreCase (Key, "DPadDown") || AsciiEqIgnoreCase (Key, "Down")) {
    return RGVITA_BTN_IDX_DPAD_DOWN;
  }
  if (AsciiEqIgnoreCase (Key, "DPadLeft") || AsciiEqIgnoreCase (Key, "Left")) {
    return RGVITA_BTN_IDX_DPAD_LEFT;
  }
  if (AsciiEqIgnoreCase (Key, "DPadRight") || AsciiEqIgnoreCase (Key, "Right")) {
    return RGVITA_BTN_IDX_DPAD_RIGHT;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonA") || AsciiEqIgnoreCase (Key, "A")) {
    return RGVITA_BTN_IDX_A;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonB") || AsciiEqIgnoreCase (Key, "B")) {
    return RGVITA_BTN_IDX_B;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonX") || AsciiEqIgnoreCase (Key, "X")) {
    return RGVITA_BTN_IDX_X;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonY") || AsciiEqIgnoreCase (Key, "Y")) {
    return RGVITA_BTN_IDX_Y;
  }
  if (AsciiEqIgnoreCase (Key, "LeftBumper") || AsciiEqIgnoreCase (Key, "LeftShoulder") || AsciiEqIgnoreCase (Key, "L1")) {
    return RGVITA_BTN_IDX_L1;
  }
  if (AsciiEqIgnoreCase (Key, "RightBumper") || AsciiEqIgnoreCase (Key, "RightShoulder") || AsciiEqIgnoreCase (Key, "R1")) {
    return RGVITA_BTN_IDX_R1;
  }
  if (AsciiEqIgnoreCase (Key, "LeftTrigger") || AsciiEqIgnoreCase (Key, "L2")) {
    return RGVITA_BTN_IDX_L2;
  }
  if (AsciiEqIgnoreCase (Key, "RightTrigger") || AsciiEqIgnoreCase (Key, "R2")) {
    return RGVITA_BTN_IDX_R2;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonStart") || AsciiEqIgnoreCase (Key, "Start")) {
    return RGVITA_BTN_IDX_START;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonBack") || AsciiEqIgnoreCase (Key, "Back") || AsciiEqIgnoreCase (Key, "ButtonSelect") || AsciiEqIgnoreCase (Key, "Select")) {
    return RGVITA_BTN_IDX_SELECT;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonGuide") || AsciiEqIgnoreCase (Key, "ButtonMenu") || AsciiEqIgnoreCase (Key, "Menu")) {
    return RGVITA_BTN_IDX_MENU;
  }
  if (AsciiEqIgnoreCase (Key, "LeftThumb") || AsciiEqIgnoreCase (Key, "ThumbL") || AsciiEqIgnoreCase (Key, "L3")) {
    return RGVITA_BTN_IDX_THUMBL;
  }
  if (AsciiEqIgnoreCase (Key, "RightThumb") || AsciiEqIgnoreCase (Key, "ThumbR") || AsciiEqIgnoreCase (Key, "R3")) {
    return RGVITA_BTN_IDX_THUMBR;
  }
  if (AsciiEqIgnoreCase (Key, "VolumeDown") || AsciiEqIgnoreCase (Key, "ButtonVolDown")) {
    return RGVITA_BTN_IDX_VOL_DOWN;
  }
  if (AsciiEqIgnoreCase (Key, "VolumeUp") || AsciiEqIgnoreCase (Key, "ButtonVolUp")) {
    return RGVITA_BTN_IDX_VOL_UP;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonHome") || AsciiEqIgnoreCase (Key, "HomeButton")) {
    return RGVITA_BTN_IDX_HOME;
  }
  if (AsciiEqIgnoreCase (Key, "ButtonPlay") || AsciiEqIgnoreCase (Key, "PlayButton")) {
    return RGVITA_BTN_IDX_PLAY;
  }
  if (AsciiEqIgnoreCase (Key, "Power") || AsciiEqIgnoreCase (Key, "ButtonPower") || AsciiEqIgnoreCase (Key, "PowerButton")) {
    return RGVITA_BTN_IDX_POWER;
  }
  if (AsciiEqIgnoreCase (Key, "VolBoth") || AsciiEqIgnoreCase (Key, "VolumeBoth") || AsciiEqIgnoreCase (Key, "ButtonVolBoth")) {
    return RGVITA_BTN_IDX_VOL_BOTH;
  }

  return -1;
}

VOID
RgVitaGamepadInitDefaults (
  OUT RGVITA_GAMEPAD_CONFIG  *Config
  )
{
  UINTN  Idx;

  for (Idx = 0; Idx < RGVITA_BTN_COUNT; Idx++) {
    Config->KeyModeMap[Idx]    = MakeType (RGVITA_ACT_NONE);
    Config->CursorModeMap[Idx] = MakeType (RGVITA_ACT_NONE);
  }

  //
  // Keyboard / menu navigation mode (active by default)
  //
  Config->KeyModeMap[RGVITA_BTN_IDX_DPAD_UP]    = MakeKey (RGVITA_SCAN_UP, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_DPAD_DOWN]  = MakeKey (RGVITA_SCAN_DOWN, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_DPAD_LEFT]  = MakeKey (RGVITA_SCAN_LEFT, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_DPAD_RIGHT] = MakeKey (RGVITA_SCAN_RIGHT, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_A]          = MakeKey (RGVITA_SCAN_NULL, '\r');
  Config->KeyModeMap[RGVITA_BTN_IDX_B]          = MakeKey (RGVITA_SCAN_ESC, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_X]          = MakeKey (RGVITA_SCAN_NULL, ' ');
  Config->KeyModeMap[RGVITA_BTN_IDX_Y]          = MakeKey (RGVITA_SCAN_NULL, 'y');
  Config->KeyModeMap[RGVITA_BTN_IDX_L1]         = MakeKey (RGVITA_SCAN_PAGE_UP, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_R1]         = MakeKey (RGVITA_SCAN_PAGE_DOWN, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_L2]         = MakeKey (RGVITA_SCAN_NULL, '\b');
  Config->KeyModeMap[RGVITA_BTN_IDX_R2]         = MakeKey (RGVITA_SCAN_F10, 0);    // Save Changes hotkey
  Config->KeyModeMap[RGVITA_BTN_IDX_START]      = MakeKey (RGVITA_SCAN_NULL, '\r');
  Config->KeyModeMap[RGVITA_BTN_IDX_SELECT]     = MakeKey (RGVITA_SCAN_F1, 0);   // UEFI Shell hotkey
  Config->KeyModeMap[RGVITA_BTN_IDX_MENU]       = MakeKey (RGVITA_SCAN_F2, 0);   // UEFI Setup hotkey
  Config->KeyModeMap[RGVITA_BTN_IDX_THUMBL]     = MakeType (RGVITA_ACT_MOUSE_LEFT);
  Config->KeyModeMap[RGVITA_BTN_IDX_THUMBR]     = MakeKey (RGVITA_SCAN_F4, 0);   // MaskROM hotkey
  Config->KeyModeMap[RGVITA_BTN_IDX_VOL_DOWN]   = MakeKey (RGVITA_SCAN_PAGE_DOWN, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_VOL_UP]     = MakeKey (RGVITA_SCAN_PAGE_UP, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_HOME]       = MakeKey (RGVITA_SCAN_ESC, 0);
  Config->KeyModeMap[RGVITA_BTN_IDX_PLAY]       = MakeType (RGVITA_ACT_TOGGLE_CURSOR_MODE);
  Config->KeyModeMap[RGVITA_BTN_IDX_POWER]      = MakeKey (RGVITA_SCAN_NULL, '\r');
  Config->KeyModeMap[RGVITA_BTN_IDX_VOL_BOTH]   = MakeKey (RGVITA_SCAN_F10, 0);

  //
  // Pointer / mouse cursor mode (D-Pad moves EFI_SIMPLE_POINTER_PROTOCOL)
  //
  Config->CursorModeMap[RGVITA_BTN_IDX_A]       = MakeType (RGVITA_ACT_MOUSE_LEFT);
  Config->CursorModeMap[RGVITA_BTN_IDX_B]       = MakeType (RGVITA_ACT_MOUSE_RIGHT);
  Config->CursorModeMap[RGVITA_BTN_IDX_X]       = MakeKey (RGVITA_SCAN_NULL, ' ');
  Config->CursorModeMap[RGVITA_BTN_IDX_Y]       = MakeKey (RGVITA_SCAN_NULL, '\t');
  Config->CursorModeMap[RGVITA_BTN_IDX_L1]      = MakeType (RGVITA_ACT_SCROLL_UP);
  Config->CursorModeMap[RGVITA_BTN_IDX_R1]      = MakeType (RGVITA_ACT_SCROLL_DOWN);
  Config->CursorModeMap[RGVITA_BTN_IDX_L2]      = MakeType (RGVITA_ACT_MOUSE_RIGHT);
  Config->CursorModeMap[RGVITA_BTN_IDX_R2]      = MakeType (RGVITA_ACT_MOUSE_LEFT);
  Config->CursorModeMap[RGVITA_BTN_IDX_START]   = MakeKey (RGVITA_SCAN_NULL, '\r');
  Config->CursorModeMap[RGVITA_BTN_IDX_SELECT]  = MakeKey (RGVITA_SCAN_F1, 0);
  Config->CursorModeMap[RGVITA_BTN_IDX_MENU]    = MakeKey (RGVITA_SCAN_F2, 0);
  Config->CursorModeMap[RGVITA_BTN_IDX_THUMBL]  = MakeType (RGVITA_ACT_MOUSE_LEFT);
  Config->CursorModeMap[RGVITA_BTN_IDX_THUMBR]  = MakeType (RGVITA_ACT_MOUSE_RIGHT);
  Config->CursorModeMap[RGVITA_BTN_IDX_VOL_DOWN] = MakeKey (RGVITA_SCAN_PAGE_DOWN, 0);
  Config->CursorModeMap[RGVITA_BTN_IDX_VOL_UP]  = MakeKey (RGVITA_SCAN_PAGE_UP, 0);
  Config->CursorModeMap[RGVITA_BTN_IDX_HOME]    = MakeKey (RGVITA_SCAN_ESC, 0);
  Config->CursorModeMap[RGVITA_BTN_IDX_PLAY]    = MakeType (RGVITA_ACT_TOGGLE_CURSOR_MODE);
  Config->CursorModeMap[RGVITA_BTN_IDX_POWER]   = MakeKey (RGVITA_SCAN_NULL, '\r');
  Config->CursorModeMap[RGVITA_BTN_IDX_VOL_BOTH] = MakeKey (RGVITA_SCAN_F10, 0);

  Config->CursorEnabled     = TRUE;
  Config->DefaultCursorMode = FALSE;
  Config->CursorBaseSpeed   = 4U;
  Config->CursorMaxSpeed    = 20U;
  Config->RepeatDelayTicks  = 20U;   // 20 * 20 ms = 400 ms
  Config->RepeatRateTicks   = 3U;    // 3 * 20 ms = 60 ms
}

STATIC
UINTN
TrimSpan (
  IN  CONST CHAR8  *Buf,
  IN  UINTN        Start,
  IN  UINTN        End,
  OUT CHAR8        *Out,
  IN  UINTN        OutCap
  )
{
  UINTN  Len;

  while ((Start < End) && ((Buf[Start] == ' ') || (Buf[Start] == '\t') || (Buf[Start] == '\r'))) {
    Start++;
  }
  while ((End > Start) && ((Buf[End - 1U] == ' ') || (Buf[End - 1U] == '\t') || (Buf[End - 1U] == '\r'))) {
    End--;
  }

  Len = End - Start;
  if (Len >= OutCap) {
    Len = OutCap - 1U;
  }

  for (UINTN i = 0; i < Len; i++) {
    Out[i] = Buf[Start + i];
  }
  Out[Len] = '\0';
  return Len;
}

VOID
RgVitaGamepadParseConfigIni (
  IN     CONST CHAR8            *Data,
  IN     UINTN                  Length,
  IN OUT RGVITA_GAMEPAD_CONFIG  *Config
  )
{
  UINTN    Pos;
  BOOLEAN  InMouseSection;

  if ((Data == NULL) || (Length == 0) || (Config == NULL)) {
    return;
  }

  Pos            = 0;
  InMouseSection = FALSE;

  while (Pos < Length) {
    UINTN  LineStart;
    UINTN  LineEnd;
    UINTN  CommentEnd;
    CHAR8  Line[128];
    UINTN  LineLen;
    UINTN  EqIdx;
    CHAR8  Key[64];
    CHAR8  Val[64];

    LineStart = Pos;
    while ((Pos < Length) && (Data[Pos] != '\n')) {
      Pos++;
    }
    LineEnd = Pos;
    if ((Pos < Length) && (Data[Pos] == '\n')) {
      Pos++;
    }

    CommentEnd = LineStart;
    while ((CommentEnd < LineEnd) && (Data[CommentEnd] != '#') && (Data[CommentEnd] != ';')) {
      CommentEnd++;
    }

    LineLen = TrimSpan (Data, LineStart, CommentEnd, Line, sizeof (Line));
    if (LineLen == 0U) {
      continue;
    }

    if ((Line[0] == '[') && (Line[LineLen - 1U] == ']')) {
      CHAR8  Section[64];

      TrimSpan (Line, 1U, LineLen - 1U, Section, sizeof (Section));
      InMouseSection = AsciiEqIgnoreCase (Section, "MouseMapping") ||
                       AsciiEqIgnoreCase (Section, "CursorMapping");
      continue;
    }

    EqIdx = 0;
    while ((EqIdx < LineLen) && (Line[EqIdx] != '=')) {
      EqIdx++;
    }
    if (EqIdx >= LineLen) {
      continue;
    }

    TrimSpan (Line, 0, EqIdx, Key, sizeof (Key));
    TrimSpan (Line, EqIdx + 1U, LineLen, Val, sizeof (Val));
    if ((Key[0] == '\0') || (Val[0] == '\0')) {
      continue;
    }

    if (AsciiEqIgnoreCase (Key, "CursorSpeed") || AsciiEqIgnoreCase (Key, "MouseSpeed")) {
      UINT32  Num;

      if (ParseUnsignedInt (Val, &Num) && (Num >= 1U) && (Num <= 64U)) {
        Config->CursorMaxSpeed  = (UINT16)Num;
        Config->CursorBaseSpeed = (UINT16)((Num >= 4U) ? (Num / 3U) : 1U);
      }
      continue;
    }

    if (AsciiEqIgnoreCase (Key, "DefaultMode")) {
      Config->DefaultCursorMode = AsciiEqIgnoreCase (Val, "Cursor") ||
                                  AsciiEqIgnoreCase (Val, "Mouse");
      continue;
    }

    if (AsciiEqIgnoreCase (Key, "ModeToggleButton")) {
      INT32  BtnIdx;

      BtnIdx = ButtonIndexFromIniKey (Val);
      if (BtnIdx >= 0) {
        Config->KeyModeMap[BtnIdx]    = MakeType (RGVITA_ACT_TOGGLE_CURSOR_MODE);
        Config->CursorModeMap[BtnIdx] = MakeType (RGVITA_ACT_TOGGLE_CURSOR_MODE);
      }
      continue;
    }

    {
      INT32          BtnIdx;
      RGVITA_ACTION  Act;

      BtnIdx = ButtonIndexFromIniKey (Key);
      if ((BtnIdx >= 0) && ParseActionValue (Val, &Act)) {
        if (InMouseSection) {
          Config->CursorModeMap[BtnIdx] = Act;
        } else {
          Config->KeyModeMap[BtnIdx] = Act;
        }
      }
    }
  }
}

VOID
RgVitaGamepadResetState (
  IN  CONST RGVITA_GAMEPAD_CONFIG  *Config,
  OUT RGVITA_GAMEPAD_STATE         *State
  )
{
  UINTN  Idx;

  State->PrevButtons      = 0;
  State->DpadHoldTicks    = 0;
  State->CursorMode       = ((Config != NULL) && Config->CursorEnabled) ? Config->DefaultCursorMode : FALSE;
  State->PrevLeftBtn      = FALSE;
  State->PrevRightBtn     = FALSE;
  State->VolPendingMask   = 0;
  State->VolPendingTicks  = 0;
  State->VolCommittedMask = 0;
  State->VolChordLatched  = FALSE;
  for (Idx = 0; Idx < RGVITA_BTN_COUNT; Idx++) {
    State->HoldTicks[Idx] = 0;
  }
}

#define RGVITA_VOL_MASK              (RGVITA_BTN_VOL_UP | RGVITA_BTN_VOL_DOWN)
#define RGVITA_VOL_CHORD_WAIT_TICKS  2U

STATIC
UINT32
ResolveVolumeChord (
  IN     CONST RGVITA_ACTION   *ActiveMap,
  IN OUT RGVITA_GAMEPAD_STATE  *State,
  IN     UINT32                PressedButtons
  )
{
  UINT32  RawVol;
  UINT32  Resolved;

  if (ActiveMap[RGVITA_BTN_IDX_VOL_BOTH].Type == RGVITA_ACT_NONE) {
    State->VolPendingMask   = 0;
    State->VolPendingTicks  = 0;
    State->VolCommittedMask = 0;
    State->VolChordLatched  = FALSE;
    return PressedButtons;
  }

  RawVol   = PressedButtons & RGVITA_VOL_MASK;
  Resolved = PressedButtons & ~RGVITA_VOL_MASK;

  if (RawVol == RGVITA_VOL_MASK) {
    State->VolChordLatched  = TRUE;
    State->VolPendingMask   = 0;
    State->VolPendingTicks  = 0;
    State->VolCommittedMask = 0;
    return Resolved | RGVITA_BTN_VOL_BOTH;
  }

  if (State->VolChordLatched) {
    if (RawVol == 0U) {
      State->VolChordLatched = FALSE;
    }

    return Resolved;
  }

  if ((State->VolCommittedMask != 0U) && ((RawVol & State->VolCommittedMask) != 0U)) {
    return Resolved | (RawVol & State->VolCommittedMask);
  }

  if (RawVol != 0U) {
    if (State->VolPendingMask == RawVol) {
      State->VolPendingTicks++;
      if (State->VolPendingTicks >= RGVITA_VOL_CHORD_WAIT_TICKS) {
        State->VolCommittedMask = RawVol;
        State->VolPendingMask   = 0;
        State->VolPendingTicks  = 0;
        Resolved               |= RawVol;
      }
    } else {
      State->VolCommittedMask = 0;
      State->VolPendingMask   = RawVol;
      State->VolPendingTicks  = 0;
    }

    return Resolved;
  }

  State->VolCommittedMask = 0;
  if (State->VolPendingMask != 0U) {
    Resolved              |= State->VolPendingMask;
    State->VolPendingMask  = 0;
    State->VolPendingTicks = 0;
  }

  return Resolved;
}

STATIC
BOOLEAN
IsRepeatableButton (
  IN UINTN  BtnIdx
  )
{
  return (BtnIdx == RGVITA_BTN_IDX_DPAD_UP) ||
         (BtnIdx == RGVITA_BTN_IDX_DPAD_DOWN) ||
         (BtnIdx == RGVITA_BTN_IDX_DPAD_LEFT) ||
         (BtnIdx == RGVITA_BTN_IDX_DPAD_RIGHT) ||
         (BtnIdx == RGVITA_BTN_IDX_L1) ||
         (BtnIdx == RGVITA_BTN_IDX_R1) ||
         (BtnIdx == RGVITA_BTN_IDX_VOL_DOWN) ||
         (BtnIdx == RGVITA_BTN_IDX_VOL_UP);
}

STATIC
VOID
PushKeyOut (
  IN OUT RGVITA_TICK_OUTPUT  *Output,
  IN     UINT16              ScanCode,
  IN     UINT16              UnicodeChar
  )
{
  if (Output->KeyCount >= RGVITA_MAX_EVENTS_PER_TICK) {
    return;
  }

  Output->Keys[Output->KeyCount].ScanCode    = ScanCode;
  Output->Keys[Output->KeyCount].UnicodeChar = UnicodeChar;
  Output->KeyCount++;
}

VOID
RgVitaGamepadStepTick (
  IN     CONST RGVITA_GAMEPAD_CONFIG  *Config,
  IN OUT RGVITA_GAMEPAD_STATE         *State,
  IN     UINT32                       PressedButtons,
  OUT    RGVITA_TICK_OUTPUT           *Output
  )
{
  UINTN                Idx;
  CONST RGVITA_ACTION  *ActiveMap;
  BOOLEAN              NextLeft;
  BOOLEAN              NextRight;
  UINT32               DpadMask;

  Output->KeyCount         = 0;
  Output->PointerDeltaX    = 0;
  Output->PointerDeltaY    = 0;
  Output->PointerDeltaZ    = 0;
  Output->LeftButton       = FALSE;
  Output->RightButton      = FALSE;
  Output->PointerUpdated   = FALSE;
  Output->ModeToggled      = FALSE;
  if (!Config->CursorEnabled) {
    State->CursorMode = FALSE;
  }
  Output->CursorModeActive = State->CursorMode;

  ActiveMap      = State->CursorMode ? Config->CursorModeMap : Config->KeyModeMap;
  PressedButtons = ResolveVolumeChord (ActiveMap, State, PressedButtons);
  NextLeft       = FALSE;
  NextRight      = FALSE;

  for (Idx = 0; Idx < RGVITA_BTN_COUNT; Idx++) {
    BOOLEAN        IsDown;
    BOOLEAN        WasDown;
    BOOLEAN        Fire;
    RGVITA_ACTION  Act;

    IsDown  = ((PressedButtons & RGVITA_BTN_MASK (Idx)) != 0U);
    WasDown = ((State->PrevButtons & RGVITA_BTN_MASK (Idx)) != 0U);
    Act     = ActiveMap[Idx];

    if (!IsDown) {
      State->HoldTicks[Idx] = 0;
      continue;
    }

    if (Act.Type == RGVITA_ACT_MOUSE_LEFT) {
      NextLeft = TRUE;
      continue;
    }
    if (Act.Type == RGVITA_ACT_MOUSE_RIGHT) {
      NextRight = TRUE;
      continue;
    }

    if (WasDown) {
      State->HoldTicks[Idx]++;
    } else {
      State->HoldTicks[Idx] = 0;
    }

    if (Act.Type == RGVITA_ACT_TOGGLE_CURSOR_MODE) {
      if (Config->CursorEnabled && !WasDown) {
        State->CursorMode        = !State->CursorMode;
        Output->ModeToggled      = TRUE;
        Output->CursorModeActive = State->CursorMode;
      }
      continue;
    }

    if (Act.Type == RGVITA_ACT_SCROLL_UP) {
      if (!WasDown || ((State->HoldTicks[Idx] % 2U) == 0U)) {
        Output->PointerDeltaZ -= 1;
      }
      continue;
    }
    if (Act.Type == RGVITA_ACT_SCROLL_DOWN) {
      if (!WasDown || ((State->HoldTicks[Idx] % 2U) == 0U)) {
        Output->PointerDeltaZ += 1;
      }
      continue;
    }

    if (Act.Type == RGVITA_ACT_KEY) {
      Fire = !WasDown;
      if (!Fire && IsRepeatableButton (Idx) &&
          (State->HoldTicks[Idx] >= Config->RepeatDelayTicks) &&
          (((State->HoldTicks[Idx] - Config->RepeatDelayTicks) % Config->RepeatRateTicks) == 0U))
      {
        Fire = TRUE;
      }

      if (Fire) {
        PushKeyOut (Output, Act.ScanCode, Act.UnicodeChar);
      }
    }
  }

  //
  // Cursor mode movement via D-Pad with progressive speed ramp
  //
  DpadMask = PressedButtons & (RGVITA_BTN_DPAD_UP | RGVITA_BTN_DPAD_DOWN |
                               RGVITA_BTN_DPAD_LEFT | RGVITA_BTN_DPAD_RIGHT);
  if (State->CursorMode && (DpadMask != 0U)) {
    INT32  Speed;

    State->DpadHoldTicks++;
    Speed = (INT32)Config->CursorBaseSpeed + (INT32)(State->DpadHoldTicks / 3U);
    if (Speed > (INT32)Config->CursorMaxSpeed) {
      Speed = (INT32)Config->CursorMaxSpeed;
    }

    if ((DpadMask & RGVITA_BTN_DPAD_LEFT) != 0U) {
      Output->PointerDeltaX -= Speed;
    }
    if ((DpadMask & RGVITA_BTN_DPAD_RIGHT) != 0U) {
      Output->PointerDeltaX += Speed;
    }
    if ((DpadMask & RGVITA_BTN_DPAD_UP) != 0U) {
      Output->PointerDeltaY -= Speed;
    }
    if ((DpadMask & RGVITA_BTN_DPAD_DOWN) != 0U) {
      Output->PointerDeltaY += Speed;
    }
  } else {
    State->DpadHoldTicks = 0;
  }

  Output->LeftButton  = NextLeft;
  Output->RightButton = NextRight;
  Output->PointerUpdated =
    (Output->PointerDeltaX != 0) ||
    (Output->PointerDeltaY != 0) ||
    (Output->PointerDeltaZ != 0) ||
    (NextLeft != State->PrevLeftBtn) ||
    (NextRight != State->PrevRightBtn);

  State->PrevButtons  = PressedButtons;
  State->PrevLeftBtn  = NextLeft;
  State->PrevRightBtn = NextRight;
}
