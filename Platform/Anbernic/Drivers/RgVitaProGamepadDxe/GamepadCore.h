/** @file
 *
 *  GamepadCore.h -- Pure C mapping, repeat, mouse acceleration, and INI config
 *  parser for Anbernic RG Vita Pro GPIO3 + SARADC onboard gamepad.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef RGVITA_GAMEPAD_CORE_H_
#define RGVITA_GAMEPAD_CORE_H_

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

typedef enum {
  RGVITA_BTN_IDX_DPAD_UP = 0,
  RGVITA_BTN_IDX_DPAD_DOWN,
  RGVITA_BTN_IDX_DPAD_LEFT,
  RGVITA_BTN_IDX_DPAD_RIGHT,
  RGVITA_BTN_IDX_A,
  RGVITA_BTN_IDX_B,
  RGVITA_BTN_IDX_X,
  RGVITA_BTN_IDX_Y,
  RGVITA_BTN_IDX_L1,
  RGVITA_BTN_IDX_R1,
  RGVITA_BTN_IDX_L2,
  RGVITA_BTN_IDX_R2,
  RGVITA_BTN_IDX_START,
  RGVITA_BTN_IDX_SELECT,
  RGVITA_BTN_IDX_MENU,
  RGVITA_BTN_IDX_THUMBL,
  RGVITA_BTN_IDX_THUMBR,
  RGVITA_BTN_IDX_VOL_DOWN,
  RGVITA_BTN_IDX_VOL_UP,
  RGVITA_BTN_IDX_HOME,
  RGVITA_BTN_IDX_PLAY,
  RGVITA_BTN_IDX_POWER,
  RGVITA_BTN_IDX_VOL_BOTH,
  RGVITA_BTN_COUNT
} RGVITA_BUTTON_INDEX;

#define RGVITA_BTN_MASK(Idx)    (1U << (Idx))

#define RGVITA_BTN_DPAD_UP      RGVITA_BTN_MASK (RGVITA_BTN_IDX_DPAD_UP)
#define RGVITA_BTN_DPAD_DOWN    RGVITA_BTN_MASK (RGVITA_BTN_IDX_DPAD_DOWN)
#define RGVITA_BTN_DPAD_LEFT    RGVITA_BTN_MASK (RGVITA_BTN_IDX_DPAD_LEFT)
#define RGVITA_BTN_DPAD_RIGHT   RGVITA_BTN_MASK (RGVITA_BTN_IDX_DPAD_RIGHT)
#define RGVITA_BTN_A            RGVITA_BTN_MASK (RGVITA_BTN_IDX_A)
#define RGVITA_BTN_B            RGVITA_BTN_MASK (RGVITA_BTN_IDX_B)
#define RGVITA_BTN_X            RGVITA_BTN_MASK (RGVITA_BTN_IDX_X)
#define RGVITA_BTN_Y            RGVITA_BTN_MASK (RGVITA_BTN_IDX_Y)
#define RGVITA_BTN_L1           RGVITA_BTN_MASK (RGVITA_BTN_IDX_L1)
#define RGVITA_BTN_R1           RGVITA_BTN_MASK (RGVITA_BTN_IDX_R1)
#define RGVITA_BTN_L2           RGVITA_BTN_MASK (RGVITA_BTN_IDX_L2)
#define RGVITA_BTN_R2           RGVITA_BTN_MASK (RGVITA_BTN_IDX_R2)
#define RGVITA_BTN_START        RGVITA_BTN_MASK (RGVITA_BTN_IDX_START)
#define RGVITA_BTN_SELECT       RGVITA_BTN_MASK (RGVITA_BTN_IDX_SELECT)
#define RGVITA_BTN_MENU         RGVITA_BTN_MASK (RGVITA_BTN_IDX_MENU)
#define RGVITA_BTN_THUMBL       RGVITA_BTN_MASK (RGVITA_BTN_IDX_THUMBL)
#define RGVITA_BTN_THUMBR       RGVITA_BTN_MASK (RGVITA_BTN_IDX_THUMBR)
#define RGVITA_BTN_VOL_DOWN     RGVITA_BTN_MASK (RGVITA_BTN_IDX_VOL_DOWN)
#define RGVITA_BTN_VOL_UP       RGVITA_BTN_MASK (RGVITA_BTN_IDX_VOL_UP)
#define RGVITA_BTN_HOME         RGVITA_BTN_MASK (RGVITA_BTN_IDX_HOME)
#define RGVITA_BTN_PLAY         RGVITA_BTN_MASK (RGVITA_BTN_IDX_PLAY)
#define RGVITA_BTN_POWER        RGVITA_BTN_MASK (RGVITA_BTN_IDX_POWER)
#define RGVITA_BTN_VOL_BOTH     RGVITA_BTN_MASK (RGVITA_BTN_IDX_VOL_BOTH)

#define RGVITA_SARADC_PRESS_THRESHOLD_UV  450000U

typedef enum {
  RGVITA_ACT_NONE = 0,
  RGVITA_ACT_KEY,
  RGVITA_ACT_MOUSE_LEFT,
  RGVITA_ACT_MOUSE_RIGHT,
  RGVITA_ACT_SCROLL_UP,
  RGVITA_ACT_SCROLL_DOWN,
  RGVITA_ACT_TOGGLE_CURSOR_MODE
} RGVITA_ACTION_TYPE;

typedef struct {
  UINT8   Type;
  UINT16  ScanCode;
  UINT16  UnicodeChar;
} RGVITA_ACTION;

typedef struct {
  RGVITA_ACTION  KeyModeMap[RGVITA_BTN_COUNT];
  RGVITA_ACTION  CursorModeMap[RGVITA_BTN_COUNT];
  BOOLEAN        CursorEnabled;
  BOOLEAN        DefaultCursorMode;
  UINT16         CursorBaseSpeed;
  UINT16         CursorMaxSpeed;
  UINT16         RepeatDelayTicks;
  UINT16         RepeatRateTicks;
} RGVITA_GAMEPAD_CONFIG;

typedef struct {
  UINT32   PrevButtons;
  UINT16   HoldTicks[RGVITA_BTN_COUNT];
  UINT16   DpadHoldTicks;
  BOOLEAN  CursorMode;
  BOOLEAN  PrevLeftBtn;
  BOOLEAN  PrevRightBtn;
  UINT32   VolPendingMask;
  UINT8    VolPendingTicks;
  UINT32   VolCommittedMask;
  BOOLEAN  VolChordLatched;
} RGVITA_GAMEPAD_STATE;

#define RGVITA_MAX_EVENTS_PER_TICK  16U

typedef struct {
  UINT16   ScanCode;
  UINT16   UnicodeChar;
} RGVITA_KEY_EVENT;

typedef struct {
  RGVITA_KEY_EVENT  Keys[RGVITA_MAX_EVENTS_PER_TICK];
  UINT8             KeyCount;
  INT32             PointerDeltaX;
  INT32             PointerDeltaY;
  INT32             PointerDeltaZ;
  BOOLEAN           LeftButton;
  BOOLEAN           RightButton;
  BOOLEAN           PointerUpdated;
  BOOLEAN           ModeToggled;
  BOOLEAN           CursorModeActive;
} RGVITA_TICK_OUTPUT;

VOID
RgVitaGamepadInitDefaults (
  OUT RGVITA_GAMEPAD_CONFIG  *Config
  );

VOID
RgVitaGamepadParseConfigIni (
  IN     CONST CHAR8            *Data,
  IN     UINTN                  Length,
  IN OUT RGVITA_GAMEPAD_CONFIG  *Config
  );

VOID
RgVitaGamepadResetState (
  IN  CONST RGVITA_GAMEPAD_CONFIG  *Config,
  OUT RGVITA_GAMEPAD_STATE         *State
  );

VOID
RgVitaGamepadStepTick (
  IN     CONST RGVITA_GAMEPAD_CONFIG  *Config,
  IN OUT RGVITA_GAMEPAD_STATE         *State,
  IN     UINT32                       PressedButtons,
  OUT    RGVITA_TICK_OUTPUT           *Output
  );

#endif
