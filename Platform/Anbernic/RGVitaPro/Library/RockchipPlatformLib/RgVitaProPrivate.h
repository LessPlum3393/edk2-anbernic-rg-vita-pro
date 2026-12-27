/** @file
 *
 *  Internal declarations shared within Anbernic RG Vita Pro RockchipPlatformLib.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef RGVITAPRO_PRIVATE_H_
#define RGVITAPRO_PRIVATE_H_

#include <Base.h>

#define RKI2C_CON                 0x000
#define RKI2C_CLKDIV              0x004
#define RKI2C_MRXADDR             0x008
#define RKI2C_MRXRADDR            0x00C
#define RKI2C_MTXCNT              0x010
#define RKI2C_MRXCNT              0x014
#define RKI2C_IEN                 0x018
#define RKI2C_IPD                 0x01C
#define RKI2C_TXDATA0             0x100
#define RKI2C_RXDATA0             0x200
#define RKI2C_CON_EN              BIT0
#define RKI2C_CON_MOD_TX          (0U << 1)
#define RKI2C_CON_MOD_TRX         (1U << 1)
#define RKI2C_CON_START           BIT3
#define RKI2C_CON_STOP            BIT4
#define RKI2C_CON_LASTACK         BIT5
#define RKI2C_IPD_MBTF            BIT2
#define RKI2C_IPD_MBRF            BIT3
#define RKI2C_IPD_START           BIT4
#define RKI2C_IPD_STOP            BIT5
#define RKI2C_IPD_NAK             BIT6
#define RKI2C_IPD_ALL             0x7FU

#define RGVITA_HIWORD(Mask, Val)  (((UINT32)(Mask) << 16) | (UINT32)(Val))

BOOLEAN
RgVitaProPolledI2cReadReg (
  IN  UINTN  Base,
  IN  UINT8  Addr,
  IN  UINT8  Reg,
  OUT UINT8  *Val
  );

BOOLEAN
RgVitaProPolledI2cWriteReg (
  IN UINTN  Base,
  IN UINT8  Addr,
  IN UINT8  Reg,
  IN UINT8  Val
  );

#endif
