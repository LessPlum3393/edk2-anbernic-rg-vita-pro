/** @file
 *
 *  RgVitaProInputTest.c -- Interactive UEFI diagnostic application verifying:
 *    - Touchscreen (EFI_ABSOLUTE_POINTER_PROTOCOL) coordinates + GOP marker
 *    - Onboard & USB gamepads (EFI_SIMPLE_POINTER_PROTOCOL + SimpleTextIn)
 *    - VirtualKeyboardDxe text entry
 *
 *  Exit by pressing 'q'/'Q' (on-screen keyboard) or pressing ESC three times.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/AbsolutePointer.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimplePointer.h>

STATIC
VOID
DrawMarkerOnGop (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN UINT32                        X,
  IN UINT32                        Y,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  UINT32  W;
  UINT32  H;
  UINT32  Left;
  UINT32  Top;
  UINT32  BoxW;
  UINT32  BoxH;

  if ((Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL)) {
    return;
  }

  W = Gop->Mode->Info->HorizontalResolution;
  H = Gop->Mode->Info->VerticalResolution;
  if ((W == 0) || (H == 0)) {
    return;
  }

  Left = (X > 6U) ? (X - 6U) : 0U;
  Top  = (Y > 6U) ? (Y - 6U) : 0U;
  if (Left >= W) {
    Left = W - 1U;
  }
  if (Top >= H) {
    Top = H - 1U;
  }

  BoxW = ((Left + 13U) <= W) ? 13U : (W - Left);
  BoxH = ((Top + 13U) <= H) ? 13U : (H - Top);

  Gop->Blt (
         Gop,
         &Color,
         EfiBltVideoFill,
         0,
         0,
         Left,
         Top,
         BoxW,
         BoxH,
         0
         );
}

EFI_STATUS
EFIAPI
RgVitaProInputTestMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL   *Gop;
  EFI_HANDLE                     *AbsHandles;
  UINTN                          AbsCount;
  EFI_HANDLE                     *RelHandles;
  UINTN                          RelCount;
  UINTN                          Idx;
  INT32                          CursorX;
  INT32                          CursorY;
  UINTN                          EscCount;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  TouchPixel;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  CursorPixel;

  Gop        = NULL;
  AbsHandles = NULL;
  AbsCount   = 0;
  RelHandles = NULL;
  RelCount   = 0;
  EscCount   = 0;

  ZeroMem (&TouchPixel, sizeof (TouchPixel));
  TouchPixel.Green = 0xFF;

  ZeroMem (&CursorPixel, sizeof (CursorPixel));
  CursorPixel.Red   = 0xFF;
  CursorPixel.Green = 0x80;

  if (gST->ConOut != NULL) {
    gST->ConOut->ClearScreen (gST->ConOut);
  }

  gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop);
  if (Gop == NULL) {
    gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  }
  if ((Gop != NULL) && (Gop->Mode != NULL) && (Gop->Mode->Info != NULL)) {
    CursorX = (INT32)(Gop->Mode->Info->HorizontalResolution / 2U);
    CursorY = (INT32)(Gop->Mode->Info->VerticalResolution / 2U);
  } else {
    CursorX = 960;
    CursorY = 540;
  }

  Print (L"=== Anbernic RG Vita Pro Input Test ===\r\n");
  if ((Gop != NULL) && (Gop->Mode != NULL) && (Gop->Mode->Info != NULL)) {
    Print (
      L"Display GOP: %ux%u\r\n",
      Gop->Mode->Info->HorizontalResolution,
      Gop->Mode->Info->VerticalResolution
      );
  }

  gBS->LocateHandleBuffer (ByProtocol, &gEfiAbsolutePointerProtocolGuid, NULL, &AbsCount, &AbsHandles);
  Print (L"AbsolutePointer handles: %u\r\n", (UINT32)AbsCount);
  for (Idx = 0; Idx < AbsCount; Idx++) {
    EFI_ABSOLUTE_POINTER_PROTOCOL  *Abs;
    VOID                           *Dummy;

    if (EFI_ERROR (gBS->HandleProtocol (AbsHandles[Idx], &gEfiDevicePathProtocolGuid, &Dummy)) ||
        !EFI_ERROR (gBS->HandleProtocol (AbsHandles[Idx], &gEdkiiTouchPanelGuid, &Dummy)))
    {
      AbsHandles[Idx] = NULL;
      continue;
    }

    if (!EFI_ERROR (gBS->HandleProtocol (AbsHandles[Idx], &gEfiAbsolutePointerProtocolGuid, (VOID **)&Abs)) &&
        (Abs->Mode != NULL))
    {
      Print (
        L"  [Abs %u] Range X=[%u..%u) Y=[%u..%u)\r\n",
        (UINT32)Idx,
        (UINT32)Abs->Mode->AbsoluteMinX,
        (UINT32)Abs->Mode->AbsoluteMaxX,
        (UINT32)Abs->Mode->AbsoluteMinY,
        (UINT32)Abs->Mode->AbsoluteMaxY
        );
    }
  }

  gBS->LocateHandleBuffer (ByProtocol, &gEfiSimplePointerProtocolGuid, NULL, &RelCount, &RelHandles);
  for (Idx = 0; Idx < RelCount; Idx++) {
    VOID  *Dummy;

    if (EFI_ERROR (gBS->HandleProtocol (RelHandles[Idx], &gEfiDevicePathProtocolGuid, &Dummy))) {
      RelHandles[Idx] = NULL;
    }
  }
  Print (L"SimplePointer handles:   %u\r\n", (UINT32)RelCount);
  Print (L"\r\nControls: D-Pad/ABXY/triggers, Power, Vol+/Vol-/Vol++Vol- log [KEY],\r\n");
  Print (L"          PLAY toggles cursor (if enabled). Press 'q' or 3x ESC to exit.\r\n\r\n");

  for (;;) {
    EFI_INPUT_KEY  Key;

    if ((gST->ConIn != NULL) && !EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      Print (
        L"[KEY] Scan=0x%04x Char=0x%04x ('%c')\r\n",
        Key.ScanCode,
        Key.UnicodeChar,
        ((Key.UnicodeChar >= 0x20) && (Key.UnicodeChar < 0x7F)) ? Key.UnicodeChar : L'.'
        );

      if ((Key.UnicodeChar == L'q') || (Key.UnicodeChar == L'Q')) {
        break;
      }

      if (Key.ScanCode == SCAN_ESC) {
        EscCount++;
        if (EscCount >= 3U) {
          break;
        }
      } else {
        EscCount = 0;
      }
    }

    for (Idx = 0; Idx < AbsCount; Idx++) {
      EFI_ABSOLUTE_POINTER_PROTOCOL  *Abs;
      EFI_ABSOLUTE_POINTER_STATE     State;

      if ((AbsHandles[Idx] != NULL) &&
          !EFI_ERROR (gBS->HandleProtocol (AbsHandles[Idx], &gEfiAbsolutePointerProtocolGuid, (VOID **)&Abs)) &&
          !EFI_ERROR (Abs->GetState (Abs, &State)))
      {
        Print (
          L"[TOUCH %u] X=%u Y=%u Active=%u\r\n",
          (UINT32)Idx,
          (UINT32)State.CurrentX,
          (UINT32)State.CurrentY,
          ((State.ActiveButtons & EFI_ABSP_TouchActive) != 0U) ? 1U : 0U
          );
        if ((State.ActiveButtons & EFI_ABSP_TouchActive) != 0U) {
          DrawMarkerOnGop (Gop, (UINT32)State.CurrentX, (UINT32)State.CurrentY, TouchPixel);
        }
      }
    }

    for (Idx = 0; Idx < RelCount; Idx++) {
      EFI_SIMPLE_POINTER_PROTOCOL  *Rel;
      EFI_SIMPLE_POINTER_STATE     State;

      if ((RelHandles[Idx] != NULL) &&
          !EFI_ERROR (gBS->HandleProtocol (RelHandles[Idx], &gEfiSimplePointerProtocolGuid, (VOID **)&Rel)) &&
          !EFI_ERROR (Rel->GetState (Rel, &State)))
      {
        CursorX += State.RelativeMovementX;
        CursorY += State.RelativeMovementY;
        if (CursorX < 0) {
          CursorX = 0;
        }
        if (CursorY < 0) {
          CursorY = 0;
        }
        if ((Gop != NULL) && (Gop->Mode != NULL) && (Gop->Mode->Info != NULL)) {
          if (CursorX >= (INT32)Gop->Mode->Info->HorizontalResolution) {
            CursorX = (INT32)Gop->Mode->Info->HorizontalResolution - 1;
          }
          if (CursorY >= (INT32)Gop->Mode->Info->VerticalResolution) {
            CursorY = (INT32)Gop->Mode->Info->VerticalResolution - 1;
          }
        }

        Print (
          L"[PTR %u] Pos=(%d,%d) d=(%d,%d,%d) L=%u R=%u\r\n",
          (UINT32)Idx,
          CursorX,
          CursorY,
          State.RelativeMovementX,
          State.RelativeMovementY,
          State.RelativeMovementZ,
          State.LeftButton ? 1U : 0U,
          State.RightButton ? 1U : 0U
          );
        DrawMarkerOnGop (Gop, (UINT32)CursorX, (UINT32)CursorY, CursorPixel);
      }
    }

    gBS->Stall (20 * 1000);
  }

  if (AbsHandles != NULL) {
    gBS->FreePool (AbsHandles);
  }
  if (RelHandles != NULL) {
    gBS->FreePool (RelHandles);
  }

  return EFI_SUCCESS;
}
