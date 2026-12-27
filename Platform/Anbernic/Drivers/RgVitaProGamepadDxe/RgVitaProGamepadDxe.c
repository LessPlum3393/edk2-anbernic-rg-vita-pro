/** @file
 *
 *  RgVitaProGamepadDxe.c -- Onboard GPIO3 + SARADC gamepad driver for the
 *  Anbernic RG Vita Pro (RK3576).
 *
 *  Polls all 19 GPIO3 buttons (active-low with internal pull-up) and the 2
 *  SARADC buttons (HOME on ADC ch1, PLAY on ADC ch3), exposing both:
 *    - EFI_SIMPLE_TEXT_INPUT_PROTOCOL / EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL
 *    - EFI_SIMPLE_POINTER_PROTOCOL (toggled via PLAY or customized config.ini)
 *
 *  Reads optional overrides from \EFI\Xbox360\config.ini on any mounted ESP.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Guid/ConsoleInDevice.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/GpioLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/I2cMaster.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/RockchipI2cMasterProtocol.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/SimplePointer.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>

#include "GamepadCore.h"

#define GAMEPAD_POLL_MS          20U
#define GAMEPAD_KEY_QUEUE_SIZE   32U
#define GAMEPAD_KEY_NOTIFY_SIGNATURE  SIGNATURE_32 ('g', 'p', 'k', 'n')

#define RK806_SYS_STS            0x5DU
#define RK806_SYS_STS_PWRON      BIT7

//
// RK3576 SARADC v2 registers (from Silicon/Rockchip/RK3576/Drivers/RK3576Dxe/Saradc.c)
//
#define SARADC_BASE              0x2AE00000UL
#define SARADC_CONV_CON          (SARADC_BASE + 0x000U)
#define SARADC_T_PD_SOC          (SARADC_BASE + 0x004U)
#define SARADC_T_DAS_SOC         (SARADC_BASE + 0x00CU)
#define SARADC_INT_EN            (SARADC_BASE + 0x104U)
#define SARADC_INT_STATUS        (SARADC_BASE + 0x110U)
#define SARADC_DATA(Ch)          (SARADC_BASE + 0x120U + ((Ch) * 4U))
#define CRU_CLKSEL_CON58         (0x27200000UL + 0x03E8UL)
#define CRU_CLKGATE_CON13        (0x27200000UL + 0x0834UL)
#define CRU_SOFTRST_CON13        (0x27200000UL + 0x0A34UL)
#define SARADC_VREF_UV           1800000U

#define GAMEPAD_CONFIG_PATH      L"\\EFI\\Xbox360\\config.ini"

typedef struct {
  UINT8                BtnIdx;
  UINT8                GpioPin;
} GAMEPAD_GPIO_PIN;

typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} GAMEPAD_VENDOR_DEVICE_PATH;

typedef struct {
  UINTN                    Signature;
  EFI_KEY_DATA             KeyData;
  EFI_KEY_NOTIFY_FUNCTION  Callback;
  LIST_ENTRY               NotifyEntry;
} GAMEPAD_KEY_NOTIFY;

// {a92c174e-41d0-4f1b-82c6-0f42d81e5301}
STATIC GAMEPAD_VENDOR_DEVICE_PATH  mGamepadDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0xa92c174e, 0x41d0, 0x4f1b, { 0x82, 0xc6, 0x0f, 0x42, 0xd8, 0x1e, 0x53, 0x01 } }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC CONST GAMEPAD_GPIO_PIN  mGpio3Buttons[] = {
  { RGVITA_BTN_IDX_DPAD_UP,    GPIO_PIN_PB0 },
  { RGVITA_BTN_IDX_DPAD_DOWN,  GPIO_PIN_PB1 },
  { RGVITA_BTN_IDX_DPAD_LEFT,  GPIO_PIN_PB2 },
  { RGVITA_BTN_IDX_DPAD_RIGHT, GPIO_PIN_PB3 },
  { RGVITA_BTN_IDX_A,          GPIO_PIN_PB6 },
  { RGVITA_BTN_IDX_B,          GPIO_PIN_PB7 },
  { RGVITA_BTN_IDX_X,          GPIO_PIN_PB4 },
  { RGVITA_BTN_IDX_Y,          GPIO_PIN_PB5 },
  { RGVITA_BTN_IDX_L1,         GPIO_PIN_PD7 },
  { RGVITA_BTN_IDX_R1,         GPIO_PIN_PC2 },
  { RGVITA_BTN_IDX_L2,         GPIO_PIN_PC1 },
  { RGVITA_BTN_IDX_R2,         GPIO_PIN_PC3 },
  { RGVITA_BTN_IDX_START,      GPIO_PIN_PD3 },
  { RGVITA_BTN_IDX_SELECT,     GPIO_PIN_PD6 },
  { RGVITA_BTN_IDX_MENU,       GPIO_PIN_PA7 },
  { RGVITA_BTN_IDX_THUMBL,     GPIO_PIN_PC0 },
  { RGVITA_BTN_IDX_THUMBR,     GPIO_PIN_PC4 },
  { RGVITA_BTN_IDX_VOL_DOWN,   GPIO_PIN_PD1 },
  { RGVITA_BTN_IDX_VOL_UP,     GPIO_PIN_PD2 },
};

STATIC EFI_HANDLE                         mGamepadHandle;
STATIC EFI_EVENT                          mPollTimer;
STATIC BOOLEAN                            mStopped;
STATIC BOOLEAN                            mConfigLoaded;
STATIC EFI_I2C_MASTER_PROTOCOL            *mRk806I2c;
STATIC VOID                               *mRk806I2cRegistration;

STATIC RGVITA_GAMEPAD_CONFIG              mConfig;
STATIC RGVITA_GAMEPAD_STATE               mState;

STATIC EFI_INPUT_KEY                      mKeyQueue[GAMEPAD_KEY_QUEUE_SIZE];
STATIC UINTN                              mKeyHead;
STATIC UINTN                              mKeyCount;
STATIC LIST_ENTRY                         mKeyNotifyList = INITIALIZE_LIST_HEAD_VARIABLE (mKeyNotifyList);

STATIC EFI_SIMPLE_POINTER_MODE            mPointerMode = {
  1,
  1,
  1,
  TRUE,
  TRUE
};
STATIC EFI_SIMPLE_POINTER_STATE           mPointerState;
STATIC BOOLEAN                            mPointerChanged;

STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL     mTextIn;
STATIC EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  mTextInEx;
STATIC EFI_SIMPLE_POINTER_PROTOCOL        mSimplePointer;

STATIC
VOID
EnsureSaradcClockEnabled (
  VOID
  )
{
  //
  // CRU_CLKSEL_CON58 (0x272003E8), RK3576 TRM V1.2 Part 1 and mainline
  // clk-rk3576.c COMPOSITE(CLK_SARADC, gpll_24m_p, CLKSEL_CON(58), 12, 1,
  // 4, 8):
  //   [12]   clk_saradc_sel   0 = gpll mux, 1 = xin24m
  //   [11:4] clk_saradc_div   divide by (div_con + 1)
  // Written here: xin24m / 24 = 1 MHz, the rate Linux uses, so the reading
  // does not depend on the GPLL rate.  The register takes a write-enable
  // mask in [31:16], so only the two named fields move.
  //
  MmioWrite32 (
    CRU_CLKSEL_CON58,
    ((BIT12 | (0xFFU << 4)) << 16) | BIT12 | (23U << 4)
    );

  //
  // CRU_CLKGATE_CON13 (0x27200834): bit 6 pclk_saradc_en, bit 7
  // clk_saradc_en, "when high, disable clock".  Clearing both opens the
  // gates; the write-enable mask in [31:16] keeps every other bit.
  //
  MmioWrite32 (CRU_CLKGATE_CON13, (BIT6 | BIT7) << 16);
}

STATIC
VOID
ResetSaradcController (
  VOID
  )
{
  //
  // SRST_P_SARADC is CRU SOFTRST_CON13 bit 6 (0x27200A34).  Linux and
  // U-Boot pulse it around conversions of this "v2" SARADC; U-Boot
  // quotes the Rockchip kernel: "If read other chn at anytime, then chn1
  // will error, assert controller as a workaround".  The write-enable
  // mask is in [31:16], so only bit 6 moves:
  //   0x00400040 = assert, 0x00400000 = release.
  // This is the same sequence the AML method \_SB.ADC0.RSTC runs for the
  // Windows driver (Silicon/Rockchip/RK3576/AcpiTables/Saradc.asl).
  //
  MmioWrite32 (CRU_SOFTRST_CON13, 0x00400040U);
  MicroSecondDelay (20);
  MmioWrite32 (CRU_SOFTRST_CON13, 0x00400000U);
  MicroSecondDelay (5);
}

STATIC
BOOLEAN
ReadSaradcButtonPressed (
  IN UINT32  Channel
  )
{
  UINTN   Timeout;
  UINT32  Raw;
  UINT32  Uv;

  if (Channel > 7U) {
    return FALSE;
  }

  //
  // Reset the controller before the conversion, the way Linux and U-Boot
  // do, and the way the Windows driver does through \_SB.ADC0.RSTC.
  //
  ResetSaradcController ();

  MmioWrite32 (SARADC_T_DAS_SOC, 0x0CU);
  MmioWrite32 (SARADC_T_PD_SOC, 0x20U);
  MmioWrite32 (SARADC_INT_STATUS, 1U);
  MmioWrite32 (SARADC_INT_EN, 0x00010001U);
  MmioWrite32 (SARADC_CONV_CON, (0x3FU << 16) | 0x30U | Channel);

  for (Timeout = 0; Timeout < 500U; Timeout++) {
    if ((MmioRead32 (SARADC_INT_STATUS) & 1U) != 0U) {
      break;
    }

    MicroSecondDelay (2);
  }

  if (Timeout >= 500U) {
    return FALSE;
  }

  MmioWrite32 (SARADC_INT_STATUS, 1U);
  Raw = MmioRead32 (SARADC_DATA (Channel)) & 0x0FFFU;
  Uv  = (UINT32)(((UINT64)Raw * SARADC_VREF_UV) / 4095U);
  return Uv < RGVITA_SARADC_PRESS_THRESHOLD_UV;
}

typedef struct {
  UINTN                OperationCount;
  EFI_I2C_OPERATION    Operation[2];
} RK806_PWRON_I2C_PACKET;

STATIC
EFI_I2C_MASTER_PROTOCOL *
FindRk806I2cMaster (
  VOID
  )
{
  EFI_STATUS                    Status;
  UINTN                         Count;
  EFI_HANDLE                    *Handles;
  UINTN                         Idx;
  ROCKCHIP_I2C_MASTER_PROTOCOL  *RockchipI2c;
  EFI_I2C_MASTER_PROTOCOL       *Master;

  Master = NULL;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gRockchipI2cMasterProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return NULL;
  }

  for (Idx = 0; Idx < Count; Idx++) {
    Status = gBS->HandleProtocol (Handles[Idx], &gRockchipI2cMasterProtocolGuid, (VOID **)&RockchipI2c);
    if (EFI_ERROR (Status) || (RockchipI2c->Bus != FixedPcdGet8 (PcdRk806I2cBus))) {
      continue;
    }

    Status = gBS->HandleProtocol (Handles[Idx], &gEfiI2cMasterProtocolGuid, (VOID **)&Master);
    if (EFI_ERROR (Status)) {
      Master = NULL;
    }
    break;
  }

  FreePool (Handles);
  return Master;
}

STATIC
BOOLEAN
SampleRk806PowerButtonPressed (
  VOID
  );

STATIC
VOID
EFIAPI
OnRk806I2cAvailable (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mRk806I2c = FindRk806I2cMaster ();
  if (mRk806I2c != NULL) {
    //
    // Latch Power if it is still held from turning the handheld on so
    // releasing or holding through boot does not emit a fake Enter press.
    //
    if (SampleRk806PowerButtonPressed ()) {
      mState.PrevButtons |= RGVITA_BTN_POWER;
    }

    gBS->CloseEvent (Event);
  }
}

STATIC
BOOLEAN
SampleRk806PowerButtonPressed (
  VOID
  )
{
  RK806_PWRON_I2C_PACKET  Packet;
  UINT8                   Reg;
  UINT8                   SysSts;
  EFI_STATUS              Status;

  if ((mRk806I2c == NULL) || mStopped) {
    return FALSE;
  }

  Reg                               = RK806_SYS_STS;
  SysSts                            = 0;
  Packet.OperationCount             = 2;
  Packet.Operation[0].Flags         = 0;
  Packet.Operation[0].LengthInBytes = 1;
  Packet.Operation[0].Buffer        = &Reg;
  Packet.Operation[1].Flags         = I2C_FLAG_READ;
  Packet.Operation[1].LengthInBytes = 1;
  Packet.Operation[1].Buffer        = &SysSts;

  Status = mRk806I2c->StartRequest (
                        mRk806I2c,
                        FixedPcdGet8 (PcdRk806I2cAddress),
                        (EFI_I2C_REQUEST_PACKET *)&Packet,
                        NULL,
                        NULL
                        );
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return (SysSts & RK806_SYS_STS_PWRON) != 0U;
}

STATIC
UINT32
SampleAllButtons (
  VOID
  )
{
  UINT32  Mask;
  UINTN   Idx;

  Mask = 0;
  for (Idx = 0; Idx < ARRAY_SIZE (mGpio3Buttons); Idx++) {
    // Active low with pull-up: LOW == pressed
    if (!GpioPinReadActual (3, mGpio3Buttons[Idx].GpioPin)) {
      Mask |= RGVITA_BTN_MASK (mGpio3Buttons[Idx].BtnIdx);
    }
  }

  if (ReadSaradcButtonPressed (1U)) {
    Mask |= RGVITA_BTN_HOME;
  }
  if (ReadSaradcButtonPressed (3U)) {
    Mask |= RGVITA_BTN_PLAY;
  }
  if (SampleRk806PowerButtonPressed ()) {
    Mask |= RGVITA_BTN_POWER;
  }

  return Mask;
}

STATIC
BOOLEAN
IsGamepadKeyRegistered (
  IN CONST EFI_KEY_DATA  *RegisteredData,
  IN CONST EFI_KEY_DATA  *InputData
  )
{
  if ((RegisteredData->Key.ScanCode != InputData->Key.ScanCode) ||
      (RegisteredData->Key.UnicodeChar != InputData->Key.UnicodeChar))
  {
    return FALSE;
  }

  if ((RegisteredData->KeyState.KeyShiftState != 0) &&
      (RegisteredData->KeyState.KeyShiftState != InputData->KeyState.KeyShiftState))
  {
    return FALSE;
  }

  if ((RegisteredData->KeyState.KeyToggleState != 0) &&
      (RegisteredData->KeyState.KeyToggleState != InputData->KeyState.KeyToggleState))
  {
    return FALSE;
  }

  return TRUE;
}

STATIC
VOID
PushGamepadKey (
  IN UINT16  ScanCode,
  IN CHAR16  UnicodeChar
  )
{
  EFI_KEY_DATA        KeyData;
  LIST_ENTRY          *Link;
  LIST_ENTRY          *NextLink;
  GAMEPAD_KEY_NOTIFY  *Notify;
  UINTN               Tail;

  ZeroMem (&KeyData, sizeof (KeyData));
  KeyData.Key.ScanCode            = ScanCode;
  KeyData.Key.UnicodeChar         = UnicodeChar;
  KeyData.KeyState.KeyShiftState  = EFI_SHIFT_STATE_VALID;
  KeyData.KeyState.KeyToggleState = EFI_TOGGLE_STATE_VALID;

  for (Link = GetFirstNode (&mKeyNotifyList);
       !IsNull (&mKeyNotifyList, Link);
       Link = NextLink)
  {
    NextLink = GetNextNode (&mKeyNotifyList, Link);
    Notify   = CR (Link, GAMEPAD_KEY_NOTIFY, NotifyEntry, GAMEPAD_KEY_NOTIFY_SIGNATURE);
    if ((Notify->Callback != NULL) && IsGamepadKeyRegistered (&Notify->KeyData, &KeyData)) {
      Notify->Callback (&KeyData);
    }
  }

  if (mKeyCount >= GAMEPAD_KEY_QUEUE_SIZE) {
    mKeyHead = (mKeyHead + 1U) % GAMEPAD_KEY_QUEUE_SIZE;
    mKeyCount--;
  }

  Tail            = (mKeyHead + mKeyCount) % GAMEPAD_KEY_QUEUE_SIZE;
  mKeyQueue[Tail] = KeyData.Key;
  mKeyCount++;

  if (mTextIn.WaitForKey != NULL) {
    gBS->SignalEvent (mTextIn.WaitForKey);
  }
  if (mTextInEx.WaitForKeyEx != NULL) {
    gBS->SignalEvent (mTextInEx.WaitForKeyEx);
  }
}

STATIC
VOID
EFIAPI
GamepadWaitForKeyNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mKeyCount > 0) {
    gBS->SignalEvent (Event);
  }
}

STATIC
VOID
EFIAPI
GamepadWaitForPointerNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mPointerChanged) {
    gBS->SignalEvent (Event);
  }
}

STATIC
EFI_STATUS
EFIAPI
GamepadTextInReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  mKeyHead  = 0;
  mKeyCount = 0;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GamepadTextInReadKeyStroke (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  if (Key == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (mKeyCount == 0) {
    return EFI_NOT_READY;
  }

  *Key      = mKeyQueue[mKeyHead];
  mKeyHead  = (mKeyHead + 1U) % GAMEPAD_KEY_QUEUE_SIZE;
  mKeyCount--;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GamepadTextInExReset (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN BOOLEAN                            ExtendedVerification
  )
{
  return GamepadTextInReset (&mTextIn, ExtendedVerification);
}

STATIC
EFI_STATUS
EFIAPI
GamepadTextInExReadKeyStrokeEx (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  OUT EFI_KEY_DATA                       *KeyData
  )
{
  EFI_STATUS  Status;

  if (KeyData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (KeyData, sizeof (*KeyData));
  Status = GamepadTextInReadKeyStroke (&mTextIn, &KeyData->Key);
  if (!EFI_ERROR (Status)) {
    KeyData->KeyState.KeyShiftState  = EFI_SHIFT_STATE_VALID;
    KeyData->KeyState.KeyToggleState = EFI_TOGGLE_STATE_VALID;
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
GamepadTextInExSetState (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN EFI_KEY_TOGGLE_STATE               *KeyToggleState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GamepadTextInExRegisterKeyNotify (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN  EFI_KEY_DATA                       *KeyData,
  IN  EFI_KEY_NOTIFY_FUNCTION            KeyNotificationFunction,
  OUT VOID                               **NotifyHandle
  )
{
  EFI_TPL             OldTpl;
  LIST_ENTRY          *Link;
  GAMEPAD_KEY_NOTIFY  *Node;
  GAMEPAD_KEY_NOTIFY  *NewNotify;

  if ((KeyData == NULL) || (KeyNotificationFunction == NULL) || (NotifyHandle == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  for (Link = GetFirstNode (&mKeyNotifyList);
       !IsNull (&mKeyNotifyList, Link);
       Link = GetNextNode (&mKeyNotifyList, Link))
  {
    Node = CR (Link, GAMEPAD_KEY_NOTIFY, NotifyEntry, GAMEPAD_KEY_NOTIFY_SIGNATURE);
    if ((Node->Callback == KeyNotificationFunction) &&
        (Node->KeyData.Key.ScanCode == KeyData->Key.ScanCode) &&
        (Node->KeyData.Key.UnicodeChar == KeyData->Key.UnicodeChar) &&
        (Node->KeyData.KeyState.KeyShiftState == KeyData->KeyState.KeyShiftState) &&
        (Node->KeyData.KeyState.KeyToggleState == KeyData->KeyState.KeyToggleState))
    {
      *NotifyHandle = Node;
      gBS->RestoreTPL (OldTpl);
      return EFI_SUCCESS;
    }
  }

  NewNotify = AllocateZeroPool (sizeof (GAMEPAD_KEY_NOTIFY));
  if (NewNotify == NULL) {
    gBS->RestoreTPL (OldTpl);
    return EFI_OUT_OF_RESOURCES;
  }

  NewNotify->Signature = GAMEPAD_KEY_NOTIFY_SIGNATURE;
  NewNotify->KeyData   = *KeyData;
  NewNotify->Callback  = KeyNotificationFunction;
  InsertTailList (&mKeyNotifyList, &NewNotify->NotifyEntry);
  *NotifyHandle = NewNotify;
  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GamepadTextInExUnregisterKeyNotify (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN VOID                               *NotificationHandle
  )
{
  EFI_TPL             OldTpl;
  LIST_ENTRY          *Link;
  GAMEPAD_KEY_NOTIFY  *Node;

  if (NotificationHandle == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  for (Link = GetFirstNode (&mKeyNotifyList);
       !IsNull (&mKeyNotifyList, Link);
       Link = GetNextNode (&mKeyNotifyList, Link))
  {
    Node = CR (Link, GAMEPAD_KEY_NOTIFY, NotifyEntry, GAMEPAD_KEY_NOTIFY_SIGNATURE);
    if (Node == NotificationHandle) {
      RemoveEntryList (&Node->NotifyEntry);
      FreePool (Node);
      gBS->RestoreTPL (OldTpl);
      return EFI_SUCCESS;
    }
  }

  gBS->RestoreTPL (OldTpl);
  return EFI_INVALID_PARAMETER;
}

STATIC
EFI_STATUS
EFIAPI
GamepadPointerReset (
  IN EFI_SIMPLE_POINTER_PROTOCOL  *This,
  IN BOOLEAN                      ExtendedVerification
  )
{
  ZeroMem (&mPointerState, sizeof (mPointerState));
  mPointerChanged = FALSE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GamepadPointerGetState (
  IN  EFI_SIMPLE_POINTER_PROTOCOL  *This,
  OUT EFI_SIMPLE_POINTER_STATE     *State
  )
{
  if (State == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (!mPointerChanged) {
    return EFI_NOT_READY;
  }

  *State = mPointerState;
  mPointerState.RelativeMovementX = 0;
  mPointerState.RelativeMovementY = 0;
  mPointerState.RelativeMovementZ = 0;
  mPointerChanged                 = FALSE;
  return EFI_SUCCESS;
}

STATIC
VOID
TryLoadConfigIniFromVolumes (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            Idx;

  if (mConfigLoaded) {
    return;
  }

  Handles = NULL;
  Status  = gBS->LocateHandleBuffer (
                   ByProtocol,
                   &gEfiSimpleFileSystemProtocolGuid,
                   NULL,
                   &Count,
                   &Handles
                   );
  if (EFI_ERROR (Status)) {
    return;
  }

  for (Idx = 0; Idx < Count; Idx++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
    EFI_FILE_PROTOCOL                *Root;
    EFI_FILE_PROTOCOL                *File;
    CHAR8                            Buf[8192];
    UINTN                            ReadSize;

    if (EFI_ERROR (gBS->HandleProtocol (Handles[Idx], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }

    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }

    Status = Root->Open (Root, &File, GAMEPAD_CONFIG_PATH, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR (Status)) {
      ReadSize = sizeof (Buf);
      Status   = File->Read (File, &ReadSize, Buf);
      if (!EFI_ERROR (Status) && (ReadSize > 0)) {
        RgVitaGamepadParseConfigIni (Buf, ReadSize, &mConfig);
        RgVitaGamepadResetState (&mConfig, &mState);
        mConfigLoaded = TRUE;
        DEBUG ((DEBUG_INFO, "RgVitaProGamepad: loaded %s (%u bytes)\n", GAMEPAD_CONFIG_PATH, (UINT32)ReadSize));
      }

      File->Close (File);
      Root->Close (Root);
      if (mConfigLoaded) {
        break;
      }
    } else {
      Root->Close (Root);
    }
  }

  if (Handles != NULL) {
    gBS->FreePool (Handles);
  }
}

STATIC
VOID
EnsureInputTestBootOption (
  IN EFI_HANDLE  ImageHandle
  )
{
  STATIC CONST EFI_GUID  TestFileGuid = {
    0x7c41d9a2, 0x5b8e, 0x4f03, { 0x92, 0xa1, 0x6d, 0x3c, 0x8e, 0x90, 0x14, 0xb7 }
  };
  EFI_STATUS                     Status;
  EFI_LOADED_IMAGE_PROTOCOL      *LoadedImage;
  EFI_DEVICE_PATH_PROTOCOL       *Path;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;
  EFI_BOOT_MANAGER_LOAD_OPTION   Option;
  EFI_BOOT_MANAGER_LOAD_OPTION   *Existing;
  UINTN                          ExistingCount;
  INTN                           MatchIdx;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&LoadedImage);
  if (EFI_ERROR (Status)) {
    return;
  }

  Path = DevicePathFromHandle (LoadedImage->DeviceHandle);
  if (Path == NULL) {
    return;
  }

  EfiInitializeFwVolDevicepathNode (&FileNode, &TestFileGuid);
  Path = AppendDevicePathNode (Path, (EFI_DEVICE_PATH_PROTOCOL *)&FileNode);
  if (Path == NULL) {
    return;
  }

  Status = EfiBootManagerInitializeLoadOption (
             &Option,
             LoadOptionNumberUnassigned,
             LoadOptionTypeBoot,
             LOAD_OPTION_CATEGORY_APP,
             L"RG Vita Pro Input Test",
             Path,
             NULL,
             0
             );
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    return;
  }

  Existing = EfiBootManagerGetLoadOptions (&ExistingCount, LoadOptionTypeBoot);
  MatchIdx = EfiBootManagerFindLoadOption (&Option, Existing, ExistingCount);
  EfiBootManagerFreeLoadOptions (Existing, ExistingCount);
  if (MatchIdx == -1) {
    EfiBootManagerAddLoadOptionVariable (&Option, MAX_UINTN);
  }

  EfiBootManagerFreeLoadOption (&Option);
}

STATIC
VOID
EFIAPI
OnDevicesConnected (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  TryLoadConfigIniFromVolumes ();
}

STATIC
VOID
EFIAPI
GamepadPollCallback (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT32              Buttons;
  RGVITA_TICK_OUTPUT  Out;
  UINTN               Idx;

  if (mStopped) {
    return;
  }

  Buttons = SampleAllButtons ();
  RgVitaGamepadStepTick (&mConfig, &mState, Buttons, &Out);

  for (Idx = 0; Idx < Out.KeyCount; Idx++) {
    PushGamepadKey (Out.Keys[Idx].ScanCode, (CHAR16)Out.Keys[Idx].UnicodeChar);
  }

  if (Out.ModeToggled) {
    DEBUG ((
      DEBUG_INFO,
      "RgVitaProGamepad: switched to %a mode\n",
      Out.CursorModeActive ? "CURSOR" : "KEYBOARD"
      ));
  }

  if (Out.PointerUpdated) {
    mPointerState.RelativeMovementX += Out.PointerDeltaX;
    mPointerState.RelativeMovementY += Out.PointerDeltaY;
    mPointerState.RelativeMovementZ += Out.PointerDeltaZ;
    mPointerState.LeftButton         = Out.LeftButton;
    mPointerState.RightButton        = Out.RightButton;
    mPointerChanged                  = TRUE;

    if (mSimplePointer.WaitForInput != NULL) {
      gBS->SignalEvent (mSimplePointer.WaitForInput);
    }
  }
}

STATIC
VOID
EFIAPI
GamepadExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mStopped  = TRUE;
  mRk806I2c = NULL;
  if (mPollTimer != NULL) {
    gBS->SetTimer (mPollTimer, TimerCancel, 0);
  }
}

EFI_STATUS
EFIAPI
RgVitaProGamepadEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                Status;
  EFI_EVENT                 Event;
  EFI_DEVICE_PATH_PROTOCOL  *Path;

  EnsureSaradcClockEnabled ();
  RgVitaGamepadInitDefaults (&mConfig);
  RgVitaGamepadResetState (&mConfig, &mState);

  mTextIn.Reset         = GamepadTextInReset;
  mTextIn.ReadKeyStroke = GamepadTextInReadKeyStroke;
  gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_NOTIFY, GamepadWaitForKeyNotify, NULL, &mTextIn.WaitForKey);

  mTextInEx.Reset               = GamepadTextInExReset;
  mTextInEx.ReadKeyStrokeEx     = GamepadTextInExReadKeyStrokeEx;
  mTextInEx.SetState            = GamepadTextInExSetState;
  mTextInEx.RegisterKeyNotify   = GamepadTextInExRegisterKeyNotify;
  mTextInEx.UnregisterKeyNotify = GamepadTextInExUnregisterKeyNotify;
  gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_NOTIFY, GamepadWaitForKeyNotify, NULL, &mTextInEx.WaitForKeyEx);

  if (mConfig.CursorEnabled) {
    mSimplePointer.Reset    = GamepadPointerReset;
    mSimplePointer.GetState = GamepadPointerGetState;
    mSimplePointer.Mode     = &mPointerMode;
    gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_NOTIFY, GamepadWaitForPointerNotify, NULL, &mSimplePointer.WaitForInput);

    Status = gBS->InstallMultipleProtocolInterfaces (
                    &mGamepadHandle,
                    &gEfiDevicePathProtocolGuid,
                    &mGamepadDevicePath,
                    &gEfiSimpleTextInProtocolGuid,
                    &mTextIn,
                    &gEfiSimpleTextInputExProtocolGuid,
                    &mTextInEx,
                    &gEfiSimplePointerProtocolGuid,
                    &mSimplePointer,
                    &gEfiConsoleInDeviceGuid,
                    NULL,
                    NULL
                    );
  } else {
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &mGamepadHandle,
                    &gEfiDevicePathProtocolGuid,
                    &mGamepadDevicePath,
                    &gEfiSimpleTextInProtocolGuid,
                    &mTextIn,
                    &gEfiSimpleTextInputExProtocolGuid,
                    &mTextInEx,
                    &gEfiConsoleInDeviceGuid,
                    NULL,
                    NULL
                    );
  }
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "RgVitaProGamepad: protocol install failed: %r\n", Status));
    return Status;
  }

  EfiCreateProtocolNotifyEvent (
    &gRockchipI2cMasterProtocolGuid,
    TPL_CALLBACK,
    OnRk806I2cAvailable,
    NULL,
    &mRk806I2cRegistration
    );

  Path = DevicePathFromHandle (mGamepadHandle);
  if (Path != NULL) {
    EfiBootManagerUpdateConsoleVariable (ConIn, Path, NULL);
  }

  mState.PrevButtons |= SampleAllButtons ();

  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, GamepadPollCallback, NULL, &mPollTimer);
  if (!EFI_ERROR (Status)) {
    gBS->SetTimer (mPollTimer, TimerPeriodic, EFI_TIMER_PERIOD_MILLISECONDS (GAMEPAD_POLL_MS));
  }

  gBS->CreateEventEx (
         EVT_NOTIFY_SIGNAL,
         TPL_CALLBACK,
         OnDevicesConnected,
         NULL,
         &gRockchipEventPlatformBmDevicesConnectedGuid,
         &Event
         );

  gBS->CreateEventEx (
         EVT_NOTIFY_SIGNAL,
         TPL_NOTIFY,
         GamepadExitBootServices,
         NULL,
         &gEfiEventExitBootServicesGuid,
         &Event
         );

  gBS->ConnectController (mGamepadHandle, NULL, NULL, TRUE);
  EnsureInputTestBootOption (ImageHandle);
  return EFI_SUCCESS;
}
