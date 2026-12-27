/** @file
 *
 *  RgVitaProTouchDxe.c -- Synaptics TD4310 TDDI (RMI4 over I2C0) OS handoff driver
 *  for the Anbernic RG Vita Pro (RK3576).
 *
 *  UEFI navigation is strictly controller-only (RgVitaProGamepadDxe + UsbXbox360Dxe).
 *  This driver intentionally exposes no UEFI pointer or text input protocols so
 *  ConSplitter and boot menus never use touch or summon a virtual keyboard.
 *
 *  Instead, it configures the shared interrupt GPIO (GPIO0_PC5 input pull-up),
 *  probes the TD4310 RMI4 controller over I2C0 (0x70, fallback 0x38/0x20), and
 *  patches DSDT names TCHP / TCHA at ReadyToBoot for OS drivers.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <IndustryStandard/Acpi.h>
#include <IndustryStandard/AcpiAml.h>
#include <Library/AcpiLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/GpioLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/AcpiSystemDescriptionTable.h>
#include <Protocol/DevicePath.h>
#include <Protocol/I2cMaster.h>

#include "Rmi4Core.h"

#define TOUCH_I2C_BUS        0U
#define TOUCH_NATIVE_WIDTH   1080U
#define TOUCH_NATIVE_HEIGHT  1920U

typedef struct {
  UINTN                OperationCount;
  EFI_I2C_OPERATION    Operation[2];
} TOUCH_I2C_PACKET;

STATIC EFI_I2C_MASTER_PROTOCOL  *mI2cMaster;
STATIC BOOLEAN                  mInitialized;

STATIC UINT8                    mSlaveAddress;
STATIC UINT8                    mCurrentPage;
STATIC RMI4_FUNCTION_INFO       mF01;
STATIC RMI4_FUNCTION_INFO       mF12;
STATIC RMI4_FUNCTION_INFO       mF11;
STATIC RMI4_F12_CONFIG          mF12Cfg;
STATIC RMI4_F11_CONFIG          mF11Cfg;

//
// Raw I2C0 helpers obeying Silicon/Rockchip/Drivers/I2c/I2cDxe constraints:
//   - Count == 1: single TX or single RX
//   - Count == 2: Op[0] = TX, Op[1] = RX with I2C_FLAG_READ
//
STATIC
EFI_STATUS
TouchI2cReadRaw (
  IN  UINT8   Addr,
  IN  UINT8   Reg,
  OUT UINT8   *Buf,
  IN  UINT32  Len
  )
{
  TOUCH_I2C_PACKET  Pkt;

  if ((mI2cMaster == NULL) || (Len == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (&Pkt, sizeof (Pkt));
  Pkt.OperationCount             = 2;
  Pkt.Operation[0].Flags         = 0;
  Pkt.Operation[0].LengthInBytes = 1;
  Pkt.Operation[0].Buffer        = &Reg;
  Pkt.Operation[1].Flags         = I2C_FLAG_READ;
  Pkt.Operation[1].LengthInBytes = Len;
  Pkt.Operation[1].Buffer        = Buf;

  return mI2cMaster->StartRequest (
                       mI2cMaster,
                       Addr,
                       (EFI_I2C_REQUEST_PACKET *)&Pkt,
                       NULL,
                       NULL
                       );
}

STATIC
EFI_STATUS
TouchI2cWriteByteRaw (
  IN UINT8  Addr,
  IN UINT8  Reg,
  IN UINT8  Val
  )
{
  EFI_I2C_REQUEST_PACKET  Pkt;
  UINT8                   Tx[2];

  if (mI2cMaster == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Tx[0]                          = Reg;
  Tx[1]                          = Val;
  Pkt.OperationCount             = 1;
  Pkt.Operation[0].Flags         = 0;
  Pkt.Operation[0].LengthInBytes = 2;
  Pkt.Operation[0].Buffer        = Tx;

  return mI2cMaster->StartRequest (mI2cMaster, Addr, &Pkt, NULL, NULL);
}

STATIC
EFI_STATUS
Rmi4SetPage (
  IN UINT16  Reg16
  )
{
  UINT8       Page;
  EFI_STATUS  Status;

  Page = (UINT8)((Reg16 >> 8) & 0xFFU);
  if (Page == mCurrentPage) {
    return EFI_SUCCESS;
  }

  Status = TouchI2cWriteByteRaw (mSlaveAddress, RMI4_PAGE_SELECT_REG, Page);
  if (!EFI_ERROR (Status)) {
    mCurrentPage = Page;
  }

  return Status;
}

STATIC
EFI_STATUS
Rmi4Read (
  IN  UINT16  Reg16,
  OUT UINT8   *Buf,
  IN  UINT32  Len
  )
{
  EFI_STATUS  Status;

  Status = Rmi4SetPage (Reg16);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return TouchI2cReadRaw (mSlaveAddress, (UINT8)(Reg16 & 0xFFU), Buf, Len);
}

STATIC
EFI_STATUS
Rmi4WriteByte (
  IN UINT16  Reg16,
  IN UINT8   Val
  )
{
  EFI_STATUS  Status;

  Status = Rmi4SetPage (Reg16);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return TouchI2cWriteByteRaw (mSlaveAddress, (UINT8)(Reg16 & 0xFFU), Val);
}

STATIC
EFI_I2C_MASTER_PROTOCOL *
FindTouchI2cMaster (
  VOID
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                *Handles;
  UINTN                     Count;
  UINTN                     Index;
  EFI_DEVICE_PATH_PROTOCOL  *Path;
  EFI_I2C_MASTER_PROTOCOL   *Master;

  Handles = NULL;
  Status  = gBS->LocateHandleBuffer (
                   ByProtocol,
                   &gEfiI2cMasterProtocolGuid,
                   NULL,
                   &Count,
                   &Handles
                   );
  if (EFI_ERROR (Status)) {
    return NULL;
  }

  Master = NULL;
  for (Index = 0; Index < Count; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiDevicePathProtocolGuid, (VOID **)&Path);
    if (EFI_ERROR (Status) ||
        (Path->Type != HARDWARE_DEVICE_PATH) ||
        (Path->SubType != HW_VENDOR_DP) ||
        (*(UINTN *)((UINT8 *)Path + sizeof (VENDOR_DEVICE_PATH)) != TOUCH_I2C_BUS))
    {
      continue;
    }

    if (!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiI2cMasterProtocolGuid, (VOID **)&Master))) {
      break;
    }

    Master = NULL;
  }

  if (Handles != NULL) {
    gBS->FreePool (Handles);
  }

  return Master;
}

STATIC
EFI_STATUS
ProbeRmi4ControllerAt (
  IN UINT8  Addr
  )
{
  EFI_STATUS  Status;
  UINT8       Page;
  UINT16      PdtAddr;
  UINT8       Entry[RMI4_PDT_ENTRY_SIZE];
  UINT8       IntrIdx;
  UINT8       F01Query[21];
  UINT8       Ctrl0;
  UINT16      MaxX;
  UINT16      MaxY;

  mSlaveAddress = Addr;
  mCurrentPage  = 0xFFU;
  ZeroMem (&mF01, sizeof (mF01));
  ZeroMem (&mF12, sizeof (mF12));
  ZeroMem (&mF11, sizeof (mF11));
  ZeroMem (&mF12Cfg, sizeof (mF12Cfg));
  ZeroMem (&mF11Cfg, sizeof (mF11Cfg));

  IntrIdx = 0;
  for (Page = 0; Page < RMI4_MAX_PAGES; Page++) {
    BOOLEAN  FoundFnOnPage;

    FoundFnOnPage = FALSE;
    for (PdtAddr = RMI4_PDT_START_ADDR; PdtAddr >= RMI4_PDT_END_ADDR; PdtAddr -= RMI4_PDT_ENTRY_SIZE) {
      UINT8               FnNum;
      RMI4_FUNCTION_INFO  *Slot;

      Status = Rmi4Read ((UINT16)((Page << 8) | PdtAddr), Entry, sizeof (Entry));
      if (EFI_ERROR (Status)) {
        if ((Page > 0) && mF01.Present && (mF12.Present || mF11.Present)) {
          FoundFnOnPage = FALSE;
          break;
        }
        return Status;
      }

      FnNum = Entry[5];
      if (FnNum == 0U) {
        break;
      }

      FoundFnOnPage = TRUE;
      Slot          = NULL;
      if (FnNum == RMI4_FN_01_DEVICE_CTRL) {
        Slot = &mF01;
      } else if (FnNum == RMI4_FN_12_2D_SENSOR) {
        Slot = &mF12;
      } else if (FnNum == RMI4_FN_11_2D_SENSOR) {
        Slot = &mF11;
      }

      if (Slot != NULL) {
        Slot->QueryBase    = Entry[0];
        Slot->CmdBase      = Entry[1];
        Slot->CtrlBase     = Entry[2];
        Slot->DataBase     = Entry[3];
        Slot->IntrSrcCount = Entry[4] & 0x07U;
        Slot->FnNumber     = FnNum;
        Slot->Page         = Page;
        Slot->IrqRegOffset = IntrIdx / 8U;
        Slot->IrqMask      = (UINT8)(((1U << Slot->IntrSrcCount) - 1U) << (IntrIdx % 8U));
        Slot->Present      = TRUE;
      }

      IntrIdx = (UINT8)(IntrIdx + (Entry[4] & 0x07U));
    }

    if (!FoundFnOnPage && (Page > 0)) {
      break;
    }
  }

  if (!mF01.Present || (!mF12.Present && !mF11.Present)) {
    return EFI_NOT_FOUND;
  }

  ZeroMem (F01Query, sizeof (F01Query));
  Status = Rmi4Read ((UINT16)((mF01.Page << 8) | mF01.QueryBase), F01Query, sizeof (F01Query));
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (F01Query[0] != RMI4_VENDOR_SYNAPTICS) {
    DEBUG ((DEBUG_WARN, "RgVitaProTouch: unexpected RMI4 manufacturer 0x%02x at 0x%02x\n", F01Query[0], Addr));
    return EFI_UNSUPPORTED;
  }

  Ctrl0  = 0;
  Status = Rmi4Read ((UINT16)((mF01.Page << 8) | mF01.CtrlBase), &Ctrl0, 1);
  if (!EFI_ERROR (Status)) {
    Ctrl0 |= RMI4_F01_CTRL_CONFIGURED | RMI4_F01_CTRL_NOSLEEP;
    Ctrl0 &= ~0x03U;
    Rmi4WriteByte ((UINT16)((mF01.Page << 8) | mF01.CtrlBase), Ctrl0);
  }

  MaxX = TOUCH_NATIVE_WIDTH;
  MaxY = TOUCH_NATIVE_HEIGHT;
  if (mF12.Present) {
    UINT8  Query5[5];
    UINT8  Ctrl8[14];

    if (!EFI_ERROR (Rmi4Read ((UINT16)((mF12.Page << 8) | (mF12.QueryBase + 5U)), Query5, sizeof (Query5)))) {
      Rmi4ParseF12Query5 (Query5, &mF12Cfg);
      ZeroMem (Ctrl8, sizeof (Ctrl8));
      if (!EFI_ERROR (Rmi4Read ((UINT16)((mF12.Page << 8) | (mF12.CtrlBase + mF12Cfg.Ctrl8Offset)), Ctrl8, sizeof (Ctrl8)))) {
        MaxX = (UINT16)(Ctrl8[0] | ((UINT16)Ctrl8[1] << 8));
        MaxY = (UINT16)(Ctrl8[2] | ((UINT16)Ctrl8[3] << 8));
      }
    }
  } else {
    UINT8  F11Ctrl6To9[4];

    ZeroMem (F11Ctrl6To9, sizeof (F11Ctrl6To9));
    if (!EFI_ERROR (Rmi4Read ((UINT16)((mF11.Page << 8) | (mF11.CtrlBase + 6U)), F11Ctrl6To9, sizeof (F11Ctrl6To9)))) {
      MaxX = (UINT16)(F11Ctrl6To9[0] | ((UINT16)(F11Ctrl6To9[1] & 0x0FU) << 8));
      MaxY = (UINT16)(F11Ctrl6To9[2] | ((UINT16)(F11Ctrl6To9[3] & 0x0FU) << 8));
    }
  }

  DEBUG ((
    DEBUG_INFO,
    "RgVitaProTouch: Synaptics RMI4 @ 0x%02x (FN=0x%02x, Max=%ux%u, OS handoff only)\n",
    Addr,
    mF12.Present ? RMI4_FN_12_2D_SENSOR : RMI4_FN_11_2D_SENSOR,
    MaxX,
    MaxY
    ));

  return EFI_SUCCESS;
}

STATIC
VOID
TryInitTouchController (
  VOID
  )
{
  STATIC CONST UINT8  kCandidateAddrs[] = { 0x70U, 0x38U, 0x20U };
  EFI_STATUS          Status;
  UINTN               Idx;

  if (mInitialized) {
    return;
  }

  if (mI2cMaster == NULL) {
    mI2cMaster = FindTouchI2cMaster ();
    if (mI2cMaster == NULL) {
      return;
    }
  }

  //
  // Ensure TDDI interrupt pin is input pull-up before probing controller.
  //
  GpioPinSetFunction (0, GPIO_PIN_PC5, 0);
  GpioPinSetDirection (0, GPIO_PIN_PC5, GPIO_PIN_INPUT);
  GpioPinSetPull (0, GPIO_PIN_PC5, GPIO_PIN_PULL_UP);

  for (Idx = 0; Idx < ARRAY_SIZE (kCandidateAddrs); Idx++) {
    Status = ProbeRmi4ControllerAt (kCandidateAddrs[Idx]);
    if (!EFI_ERROR (Status)) {
      mInitialized = TRUE;
      break;
    }
  }
}

STATIC
VOID
PatchTouchAcpiName (
  IN UINT8        *Aml,
  IN UINT32       Length,
  IN CONST CHAR8  *NameSeg,
  IN UINT32       Value
  )
{
  UINTN  Index;

  for (Index = sizeof (EFI_ACPI_DESCRIPTION_HEADER);
       Index + 1 + AML_NAME_SEG_SIZE < Length;
       Index++)
  {
    if ((Aml[Index] != AML_NAME_OP) ||
        (CompareMem (&Aml[Index + 1], NameSeg, AML_NAME_SEG_SIZE) != 0))
    {
      continue;
    }

    if (Aml[Index + 1 + AML_NAME_SEG_SIZE] == AML_DWORD_PREFIX) {
      if (Index + 1 + AML_NAME_SEG_SIZE + 1 + sizeof (UINT32) <= Length) {
        CopyMem (&Aml[Index + 1 + AML_NAME_SEG_SIZE + 1], &Value, sizeof (UINT32));
      }
      return;
    }

    if ((Aml[Index + 1 + AML_NAME_SEG_SIZE] == AML_ZERO_OP) ||
        (Aml[Index + 1 + AML_NAME_SEG_SIZE] == AML_ONE_OP))
    {
      Aml[Index + 1 + AML_NAME_SEG_SIZE] = (Value != 0) ? AML_ONE_OP : AML_ZERO_OP;
      return;
    }
  }
}

STATIC
VOID
EFIAPI
TouchReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS                   Status;
  EFI_ACPI_SDT_PROTOCOL        *AcpiSdt;
  EFI_ACPI_DESCRIPTION_HEADER  *Dsdt;
  UINTN                        TableIndex;
  UINTN                        TableKey;

  TryInitTouchController ();

  Status = gBS->LocateProtocol (&gEfiAcpiSdtProtocolGuid, NULL, (VOID **)&AcpiSdt);
  if (EFI_ERROR (Status)) {
    return;
  }

  TableIndex = 0;
  Status     = AcpiLocateTableBySignature (
                 AcpiSdt,
                 EFI_ACPI_6_3_DIFFERENTIATED_SYSTEM_DESCRIPTION_TABLE_SIGNATURE,
                 &TableIndex,
                 &Dsdt,
                 &TableKey
                 );
  if (EFI_ERROR (Status)) {
    return;
  }

  PatchTouchAcpiName ((UINT8 *)Dsdt, Dsdt->Length, "TCHP", mInitialized ? 0x10000001U : 0x10000000U);
  PatchTouchAcpiName ((UINT8 *)Dsdt, Dsdt->Length, "TCHA", 0x10000000U | (UINT32)(mInitialized ? mSlaveAddress : 0x70U));
  AcpiUpdateChecksum ((UINT8 *)Dsdt, Dsdt->Length);
}

STATIC
VOID
EFIAPI
OnInitTriggerEvent (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  TryInitTouchController ();
}

EFI_STATUS
EFIAPI
RgVitaProTouchEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_EVENT  Event;

  gBS->CreateEventEx (
         EVT_NOTIFY_SIGNAL,
         TPL_CALLBACK,
         OnInitTriggerEvent,
         NULL,
         &gEfiEndOfDxeEventGroupGuid,
         &Event
         );

  gBS->CreateEventEx (
         EVT_NOTIFY_SIGNAL,
         TPL_CALLBACK,
         OnInitTriggerEvent,
         NULL,
         &gRockchipEventPlatformBmAfterConsoleGuid,
         &Event
         );

  gBS->CreateEventEx (
         EVT_NOTIFY_SIGNAL,
         TPL_CALLBACK,
         TouchReadyToBoot,
         NULL,
         &gEfiEventReadyToBootGuid,
         &Event
         );

  TryInitTouchController ();
  return EFI_SUCCESS;
}
