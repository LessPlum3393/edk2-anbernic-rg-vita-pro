/** @file
 *
 *  RgVitaProAudio.c -- ES8388 codec on I2C3 + SAI1_M0 + Headphone Amp/Detect
 *  and AW87391 speaker amplifier bus clocks/pins on Anbernic RG Vita Pro.
 *
 *  From rk3576-anbernic-rg-vita-pro.dts:
 *    - i2c3 (i2c3m0_xfer): GPIO4_PB5 (SCL, fn 11), GPIO4_PB4 (SDA, fn 11)
 *      es8388 @ 0x10, aw87391_pa_l @ 0x58, aw87391_pa_r @ 0x5b
 *    - sai1 (sai1m0): GPIO4 PA2 (mclk), PA3 (sclk), PA5 (lrck), PA7 (sdo0),
 *      PB3 (sdi0), all fn 1; 12.288 MHz mclk (256 fs)
 *    - hp_amp: GPIO0_PC3 active high; hp_det: GPIO4_PA4 active high, pull-up
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Base.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/GpioLib.h>
#include <Library/TimerLib.h>
#include <Soc.h>

#include "RgVitaProPrivate.h"

#define AUD_CRU_BASE              0x27200000UL
#define AUD_CRU_CPLL_CON0         (AUD_CRU_BASE + 0x01A0)
#define AUD_CRU_GPLL_CON0         (AUD_CRU_BASE + 0x01C0)
#define AUD_CRU_MODE_CON00        (AUD_CRU_BASE + 0x0280)
#define AUD_CRU_GPLL_MODE_SHIFT   2
#define AUD_CRU_CPLL_MODE_SHIFT   8
#define AUD_CRU_CLKSEL_CON14      (AUD_CRU_BASE + 0x0338)
#define AUD_CRU_CLKSEL_CON15      (AUD_CRU_BASE + 0x033C)
#define AUD_CRU_CLKSEL_CON46      (AUD_CRU_BASE + 0x03B8)
#define AUD_CRU_CLKSEL_CON57      (AUD_CRU_BASE + 0x03E4)
#define AUD_CRU_GATE_CON01        (AUD_CRU_BASE + 0x0804)
#define AUD_CRU_GATE_CON07        (AUD_CRU_BASE + 0x081C)
#define AUD_CRU_GATE_CON08        (AUD_CRU_BASE + 0x0820)
#define AUD_CRU_GATE_CON09        (AUD_CRU_BASE + 0x0824)
#define AUD_CRU_GATE_CON12        (AUD_CRU_BASE + 0x0830)
#define AUD_CRU_GATE_CON19        (AUD_CRU_BASE + 0x084C)

#define AUD_IOC_MISC_CON0         0x26046400UL

#define AUD_PMU_BASE              0x27380000UL
#define AUD_PMU_PWR_CON           (AUD_PMU_BASE + 0x0210)
#define AUD_PMU_IDLE_REQ          (AUD_PMU_BASE + 0x0114)
#define AUD_PMU_IDLE_ACK          (AUD_PMU_BASE + 0x0120)
#define AUD_PMU_IDLE_STS          (AUD_PMU_BASE + 0x0128)
#define AUD_PMU_REPAIR_STATUS     (AUD_PMU_BASE + 0x0570)
#define AUD_PD_AUDIO_PWR          BIT8
#define AUD_PD_AUDIO_REQ          BIT0
#define AUD_PD_AUDIO_IDLE         BIT16

#define AUD_OSC_HZ                24000000U
#define AUD_MCLK_HZ               (256U * 48000U)
#define AUD_FRAC1_SEL_GPLL        0
#define AUD_FRAC1_SEL_CPLL        1
#define AUD_SAI1_SRC_SEL_FRAC1    2

#define AUD_HIWORD(Mask, Val)     (((UINT32)(Mask) << 16) | (UINT32)(Val))

STATIC
UINT32
AudioPllRate (
  IN UINTN  Con0,
  IN UINTN  ModeShift
  )
{
  UINT32  Con0Val;
  UINT32  Con1Val;
  UINT32  M;
  UINT32  P;
  UINT32  S;
  INT16   K;
  UINT64  Rate;

  if (((MmioRead32 (AUD_CRU_MODE_CON00) >> ModeShift) & 0x3) != 1) {
    return 0;
  }

  Con0Val = MmioRead32 (Con0);
  Con1Val = MmioRead32 (Con0 + 4);
  K       = (INT16)(MmioRead32 (Con0 + 8) & 0xFFFF);

  if ((Con0Val & BIT15) != 0) {
    return 0;
  }

  M = Con0Val & 0x3FF;
  P = Con1Val & 0x3F;
  S = (Con1Val >> 6) & 0x7;
  if ((M == 0) || (P == 0)) {
    return 0;
  }

  Rate = (UINT64)AUD_OSC_HZ * M;
  if (K >= 0) {
    Rate += ((UINT64)AUD_OSC_HZ * (UINT32)K) >> 16;
  } else {
    Rate -= ((UINT64)AUD_OSC_HZ * (UINT32)(-K)) >> 16;
  }

  Rate = DivU64x32 (Rate, P << S);
  if (Rate > MAX_UINT32) {
    return 0;
  }

  return (UINT32)Rate;
}

STATIC
BOOLEAN
AudioExactFraction (
  IN  UINT32  ParentHz,
  IN  UINT32  TargetHz,
  OUT UINT16  *Num,
  OUT UINT16  *Den
  )
{
  UINT32  A;
  UINT32  B;
  UINT32  T;
  UINT32  Q;

  if ((ParentHz == 0) || (TargetHz == 0) || (ParentHz < TargetHz)) {
    return FALSE;
  }

  A = TargetHz;
  B = ParentHz;
  while (B != 0) {
    T = A % B;
    A = B;
    B = T;
  }

  Q = ParentHz / A;
  if (Q > 0xFFFFU) {
    return FALSE;
  }

  *Num = (UINT16)(TargetHz / A);
  *Den = (UINT16)Q;
  return TRUE;
}

STATIC
VOID
AudioPowerDomain (
  VOID
  )
{
  UINTN    Timeout;
  BOOLEAN  Powered;
  BOOLEAN  Idle;

  Powered = (MmioRead32 (AUD_PMU_REPAIR_STATUS) & AUD_PD_AUDIO_PWR) != 0;
  Idle    = (MmioRead32 (AUD_PMU_IDLE_STS) & AUD_PD_AUDIO_IDLE) != 0;
  if (Powered && !Idle) {
    return;
  }

  if (!Powered) {
    MmioWrite32 (AUD_PMU_PWR_CON, AUD_HIWORD (AUD_PD_AUDIO_PWR, 0));
    for (Timeout = 10000; Timeout > 0; Timeout--) {
      if ((MmioRead32 (AUD_PMU_REPAIR_STATUS) & AUD_PD_AUDIO_PWR) != 0) {
        break;
      }
      MicroSecondDelay (1);
    }
  }

  MmioWrite32 (AUD_PMU_IDLE_REQ, AUD_HIWORD (AUD_PD_AUDIO_REQ, 0));
  for (Timeout = 10000; Timeout > 0; Timeout--) {
    if (((MmioRead32 (AUD_PMU_IDLE_ACK) & AUD_PD_AUDIO_IDLE) == 0) &&
        ((MmioRead32 (AUD_PMU_IDLE_STS) & AUD_PD_AUDIO_IDLE) == 0))
    {
      break;
    }
    MicroSecondDelay (1);
  }
}

STATIC
BOOLEAN
AudioSetMclk (
  VOID
  )
{
  UINT32  Gpll;
  UINT32  Cpll;
  UINT32  Parent;
  UINT16  Num;
  UINT16  Den;
  UINT32  Sel;

  Gpll = AudioPllRate (AUD_CRU_GPLL_CON0, AUD_CRU_GPLL_MODE_SHIFT);
  Cpll = AudioPllRate (AUD_CRU_CPLL_CON0, AUD_CRU_CPLL_MODE_SHIFT);

  if (AudioExactFraction (Gpll, AUD_MCLK_HZ, &Num, &Den)) {
    Sel    = AUD_FRAC1_SEL_GPLL;
    Parent = Gpll;
  } else if (AudioExactFraction (Cpll, AUD_MCLK_HZ, &Num, &Den)) {
    Sel    = AUD_FRAC1_SEL_CPLL;
    Parent = Cpll;
  } else {
    DEBUG ((DEBUG_WARN, "RgVitaProAudio: no exact 12.288 MHz from GPLL %u / CPLL %u\n", Gpll, Cpll));
    return FALSE;
  }

  MmioWrite32 (AUD_CRU_GATE_CON07, AUD_HIWORD (BIT1, 0));
  MmioWrite32 (AUD_CRU_CLKSEL_CON15, AUD_HIWORD (0x3, Sel));
  MmioWrite32 (AUD_CRU_CLKSEL_CON14, (Num << 16) | Den);
  MmioWrite32 (AUD_CRU_GATE_CON01, AUD_HIWORD (BIT11, 0));

  MmioWrite32 (AUD_CRU_CLKSEL_CON46, AUD_HIWORD (0xFFF, AUD_SAI1_SRC_SEL_FRAC1 << 8));
  MmioWrite32 (AUD_CRU_GATE_CON08, AUD_HIWORD (BIT4 | BIT5 | BIT6, 0));
  MmioWrite32 (AUD_CRU_GATE_CON09, AUD_HIWORD (BIT13, 0));
  MmioWrite32 (AUD_IOC_MISC_CON0, AUD_HIWORD (BIT1, 0));

  DEBUG ((DEBUG_INFO, "RgVitaProAudio: mclk_sai1 = %u * %u / %u\n", Parent, Num, Den));
  return TRUE;
}

#define AW87391_REG_ID          0x00
#define AW87391_CHIP_ID         0xC1
#define AW87391_PA_L_ADDR       0x58
#define AW87391_PA_R_ADDR       0x5B

STATIC CONST UINT8  mAw87391InitSeq[][2] = {
  { 0x64, 0x3A },
  { 0x02, 0x58 }, // CP OVP 8.50V + vendor bits [7:4]=5
  { 0x04, 0x47 }, // Stock kernel.bin (0x18b7158/0x18b71d8): AK1_S_016 | AGC2PO 1200mW
  { 0x05, 0x4E }, // RK_S_20_48 | AK2_S_41 | AK2F_S_41
  { 0x5D, 0x00 },
  { 0x5E, 0xB4 },
  { 0x5F, 0x30 },
  { 0x60, 0x39 },
  { 0x61, 0x10 },
  { 0x62, 0x03 },
  { 0x63, 0x7D },
  { 0x65, 0xA0 },
  { 0x66, 0x21 },
  { 0x67, 0x41 },
  { 0x68, 0x3B },
  { 0x6E, 0x00 },
  { 0x6F, 0x00 },
  { 0x70, 0x00 },
  { 0x71, 0x00 },
  { 0x72, 0x34 },
  { 0x73, 0x06 },
  { 0x74, 0x10 },
  { 0x75, 0x00 },
  { 0x7A, 0x00 },
  { 0x7B, 0x00 },
  { 0x7C, 0x00 },
  { 0x7D, 0x00 },
  { 0x03, 0x00 }, // 12 dB pre-enable gain
  { 0x01, 0x07 }, // EN_PA | EN_CP | EN_SW
  { 0x01, 0x3F }, // VER_SEL_LOW | EN_ADAP | EN_2X | EN_SPK | EN_PA | EN_CP | EN_SW
  { 0x03, 0x02 }, // Stock kernel.bin: 18 dB active gain
};

STATIC
VOID
InitAw87391Amp (
  IN UINT8  Addr
  )
{
  UINT8  ChipId;
  UINTN  Index;

  ChipId = 0;
  if (!RgVitaProPolledI2cReadReg (I2C3_BASE, Addr, AW87391_REG_ID, &ChipId) ||
      (ChipId != AW87391_CHIP_ID))
  {
    DEBUG ((DEBUG_WARN, "RgVitaProAudio: AW87391 @ 0x%02x ID=0x%02x (skip)\n", Addr, ChipId));
    return;
  }

  // Soft-reset before programming the stock gain/AGC table.
  (VOID)RgVitaProPolledI2cWriteReg (I2C3_BASE, Addr, AW87391_REG_ID, 0xAA);
  MicroSecondDelay (2000);

  for (Index = 0; Index < ARRAY_SIZE (mAw87391InitSeq); Index++) {
    if (!RgVitaProPolledI2cWriteReg (
           I2C3_BASE,
           Addr,
           mAw87391InitSeq[Index][0],
           mAw87391InitSeq[Index][1]
           ))
    {
      DEBUG ((
        DEBUG_WARN,
        "RgVitaProAudio: AW87391 @ 0x%02x write reg 0x%02x failed\n",
        Addr,
        mAw87391InitSeq[Index][0]
        ));
      return;
    }

    if (mAw87391InitSeq[Index][0] == 0x01) {
      MicroSecondDelay (2000);
    }
  }

  MicroSecondDelay (5000);
  DEBUG ((DEBUG_INFO, "RgVitaProAudio: AW87391 @ 0x%02x initialized (stock 18dB/1200mW)\n", Addr));
}

VOID
RgVitaProAnalogAudioInit (
  VOID
  )
{
  UINT32  SavedClkDiv;

  AudioPowerDomain ();

  //
  // Ungate I2C3 (GATE_CON12 bits 2, 14; 200 MHz gpll/6 mux CLKSEL_CON57[5:4]=0)
  // and aclk_dmac0 (GATE_CON19 bit 1).
  //
  MmioWrite32 (AUD_CRU_CLKSEL_CON57, AUD_HIWORD (0x3U << 4, 0));
  MmioWrite32 (AUD_CRU_GATE_CON12, AUD_HIWORD (BIT2 | BIT14, 0));
  MmioWrite32 (AUD_CRU_GATE_CON19, AUD_HIWORD (BIT1, 0));

  if (!AudioSetMclk ()) {
    return;
  }

  // SAI1 M0: MCLK PA2, SCLK PA3, LRCK PA5, SDO0 PA7, SDI0 PB3
  GpioPinSetFunction (4, GPIO_PIN_PA2, 1);
  GpioPinSetFunction (4, GPIO_PIN_PA3, 1);
  GpioPinSetFunction (4, GPIO_PIN_PA5, 1);
  GpioPinSetFunction (4, GPIO_PIN_PA7, 1);
  GpioPinSetFunction (4, GPIO_PIN_PB3, 1);

  // I2C3 M0: SCL GPIO4_PB5 (fn 11), SDA GPIO4_PB4 (fn 11)
  GpioPinSetFunction (4, GPIO_PIN_PB5, 11);
  GpioPinSetFunction (4, GPIO_PIN_PB4, 11);
  GpioPinSetPull (4, GPIO_PIN_PB5, GPIO_PIN_PULL_NONE);
  GpioPinSetPull (4, GPIO_PIN_PB4, GPIO_PIN_PULL_NONE);

  // Assert spk-con-gpio (GPIO4_PB1, active high from stock boot.dts) before
  // talking to the left/right AW87391 Smart-K speaker amplifiers on I2C3.
  GpioPinSetFunction (4, GPIO_PIN_PB1, 0);
  GpioPinSetDirection (4, GPIO_PIN_PB1, GPIO_PIN_OUTPUT);
  GpioPinWrite (4, GPIO_PIN_PB1, TRUE);
  MicroSecondDelay (200 * 1000); // stock rockchip,pre-power-on-delay-ms = 200

  // Enable left/right AW87391 Smart-K speaker amplifiers on I2C3 for OSes without an AW87391 driver
  SavedClkDiv = MmioRead32 (I2C3_BASE + RKI2C_CLKDIV);
  MmioWrite32 (I2C3_BASE + RKI2C_CLKDIV, (31U << 16) | 31U);
  MmioWrite32 (I2C3_BASE + RKI2C_IEN, 0);
  InitAw87391Amp (AW87391_PA_L_ADDR);
  InitAw87391Amp (AW87391_PA_R_ADDR);
  MmioWrite32 (I2C3_BASE + RKI2C_IPD, RKI2C_IPD_ALL);
  MmioWrite32 (I2C3_BASE + RKI2C_CLKDIV, SavedClkDiv);

  // hp_det: GPIO4_PA4 input pull-up; hp_amp: GPIO0_PC3 output low until OS enables
  GpioPinSetFunction (4, GPIO_PIN_PA4, 0);
  GpioPinSetDirection (4, GPIO_PIN_PA4, GPIO_PIN_INPUT);
  GpioPinSetPull (4, GPIO_PIN_PA4, GPIO_PIN_PULL_UP);

  GpioPinSetFunction (0, GPIO_PIN_PC3, 0);
  GpioPinSetDirection (0, GPIO_PIN_PC3, GPIO_PIN_OUTPUT);
  GpioPinWrite (0, GPIO_PIN_PC3, FALSE);
}
