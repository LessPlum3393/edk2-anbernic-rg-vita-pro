/** @file
 *
 *  RockchipPlatformLib.c -- Board initialization for the Anbernic RG Vita Pro (RK3576).
 *
 *  All pin numbers, regulators, clocks and peripheral buses match mainline Linux:
 *    arch/arm64/boot/dts/rockchip/rk3576-anbernic-rg-vita-pro.dts
 *    arch/arm64/boot/dts/rockchip/rk3576-pinctrl.dtsi
 *
 *  Copyright (c) 2021, Rockchip Limited.
 *  Copyright (c) 2023-2025, Mario Balanica <mariobalanica02@gmail.com>
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Base.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/GpioLib.h>
#include <Library/RK806.h>
#include <Library/PcdLib.h>
#include <Library/RockchipPlatformLib.h>
#include <Library/TimerLib.h>
#include <Soc.h>
#include <VarStoreData.h>

VOID
RgVitaProAnalogAudioInit (
  VOID
  );

VOID
RgVitaProBluetoothInit (
  VOID
  );

EFI_STATUS
AttachTd4310DsiPanel (
  VOID
  );

//
// Mainline DeviceTree/Mainline.inf FILE_GUID:
//   b2f4c7e1-8d3a-4b19-9c25-7a1d4f6e8032
//
STATIC CONST EFI_GUID  mMainlineDtbFileGuid = {
  0xb2f4c7e1, 0x8d3a, 0x4b19, { 0x9c, 0x25, 0x7a, 0x1d, 0x4f, 0x6e, 0x80, 0x32 }
};

//
// PMU1CRU registers for I2C0 (PMU domain)
//
#define PMU1CRU_CLKSEL_CON6       (PMU1CRU_BASE + 0x300 + 6 * 4)
#define PMU1CRU_GATE_CON5         (PMU1CRU_BASE + 0x800 + 5 * 4)

#include "RgVitaProPrivate.h"

//
// Standalone polled RK I2C helpers (HUSB311 @ 0x4e, SGM41542 @ 0x3b, CW221X @ 0x64 on I2C6)
//

#define HUSB311_I2C_ADDR          0x4E
#define TCPC_CC_STATUS            0x1D
#define TCPC_POWER_STATUS         0x1E
#define TCPC_CC_LOOKING4CONN      BIT5
#define TCPC_CC_CONNECT_RESULT    BIT4
#define TCPC_CC_STATE_MASK        0x03U
#define TCPC_CC_RD                0x02U
#define TCPC_PWR_VBUS_PRES        BIT2

#define SGM41542_I2C_ADDR         0x3B
#define SGM41542_REG01            0x01
#define SGM41542_OTG_CONFIG       BIT5
#define SGM41542_REG05            0x05
#define SGM41542_WATCHDOG_MASK    (BIT5 | BIT4)

#define CW221X_I2C_ADDR           0x64
#define CW221X_REG_IC_VERSION     0x00
#define CW221X_IC_VERSION_ID      0xA0
#define CW221X_REG_VCELL_H        0x02
#define CW221X_REG_VCELL_L        0x03
#define CW221X_REG_SOC_INT        0x04
#define CW221X_REG_MODE_CONFIG    0x08
#define CW221X_MODE_ACTIVE        0x00
#define CW221X_MODE_SLEEP         0xF0

//
// RK806 regulator configuration matching rk3576-anbernic-rg-vita-pro.dts.
// Note: DCDC10 is vdd_ddr_s0 (0.55-1.2V) managed by DDR SPL; leave it untouched.
//
STATIC struct regulator_init_data  mRk806InitData[] = {
  RK8XX_VOLTAGE_INIT (MASTER_BUCK1,   800000),   /* vdd_cpu_big_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_BUCK2,   750000),   /* vdd_npu_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_BUCK3,   800000),   /* vdd_cpu_lit_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_BUCK4,  3300000),   /* vcc_3v3_s3 */
  RK8XX_VOLTAGE_INIT (MASTER_BUCK5,   750000),   /* vdd_gpu_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_BUCK7,   750000),   /* vdd_logic_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_BUCK8,  1800000),   /* vcc_1v8_s3 */

  RK8XX_VOLTAGE_INIT (MASTER_PLDO1,  1800000),   /* vcca_1v8_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_PLDO2,  1800000),   /* vcca1v8_pldo2_s0 (saradc vref) */
  RK8XX_VOLTAGE_INIT (MASTER_PLDO3,  1200000),   /* vdda_1v2_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_PLDO4,  3300000),   /* vcca_3v3_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_PLDO5,  3300000),   /* vccio_sd_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_PLDO6,  1800000),   /* vcca1v8_pldo6_s3 */

  RK8XX_VOLTAGE_INIT (MASTER_NLDO1,   750000),   /* vdd_0v75_s3 */
  RK8XX_VOLTAGE_INIT (MASTER_NLDO2,   850000),   /* vdda_ddr_pll_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_NLDO3,   750000),   /* vdda0v75_hdmi_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_NLDO4,   850000),   /* vdda_0v85_s0 */
  RK8XX_VOLTAGE_INIT (MASTER_NLDO5,   750000),   /* vdda_0v75_s0 */
};

STATIC
BOOLEAN
PolledI2cWait (
  IN UINTN   Base,
  IN UINT32  Bits
  )
{
  UINTN   Us;
  UINT32  Ipd;

  for (Us = 0; Us < 10000; Us++) {
    Ipd = MmioRead32 (Base + RKI2C_IPD);
    if ((Ipd & RKI2C_IPD_NAK) != 0) {
      MmioWrite32 (Base + RKI2C_IPD, RKI2C_IPD_NAK);
      return FALSE;
    }

    if ((Ipd & Bits) != 0) {
      MmioWrite32 (Base + RKI2C_IPD, Bits);
      return TRUE;
    }

    MicroSecondDelay (1);
  }

  return FALSE;
}

STATIC
VOID
PolledI2cStop (
  IN UINTN  Base
  )
{
  MmioWrite32 (Base + RKI2C_IPD, RKI2C_IPD_ALL);
  MmioWrite32 (Base + RKI2C_CON, RKI2C_CON_EN | RKI2C_CON_STOP);
  PolledI2cWait (Base, RKI2C_IPD_STOP);
  MmioWrite32 (Base + RKI2C_CON, 0);
}

BOOLEAN
RgVitaProPolledI2cReadReg (
  IN  UINTN  Base,
  IN  UINT8  Addr,
  IN  UINT8  Reg,
  OUT UINT8  *Val
  )
{
  BOOLEAN  Ok;

  MmioWrite32 (Base + RKI2C_IPD, RKI2C_IPD_ALL);
  MmioWrite32 (Base + RKI2C_MRXADDR, BIT24 | ((UINT32)Addr << 1) | 1U);
  MmioWrite32 (Base + RKI2C_MRXRADDR, BIT24 | (UINT32)Reg);
  MmioWrite32 (
    Base + RKI2C_CON,
    RKI2C_CON_EN | RKI2C_CON_MOD_TRX | RKI2C_CON_START | RKI2C_CON_LASTACK
    );
  Ok = PolledI2cWait (Base, RKI2C_IPD_START);
  if (Ok) {
    MmioWrite32 (Base + RKI2C_CON, RKI2C_CON_EN | RKI2C_CON_MOD_TRX | RKI2C_CON_LASTACK);
    MmioWrite32 (Base + RKI2C_MRXCNT, 1);
    Ok = PolledI2cWait (Base, RKI2C_IPD_MBRF);
    if (Ok) {
      *Val = (UINT8)MmioRead32 (Base + RKI2C_RXDATA0);
    }
  }

  PolledI2cStop (Base);
  return Ok;
}

BOOLEAN
RgVitaProPolledI2cWriteReg (
  IN UINTN  Base,
  IN UINT8  Addr,
  IN UINT8  Reg,
  IN UINT8  Val
  )
{
  BOOLEAN  Ok;

  MmioWrite32 (Base + RKI2C_IPD, RKI2C_IPD_ALL);
  MmioWrite32 (
    Base + RKI2C_TXDATA0,
    ((UINT32)Addr << 1) | ((UINT32)Reg << 8) | ((UINT32)Val << 16)
    );
  MmioWrite32 (Base + RKI2C_CON, RKI2C_CON_EN | RKI2C_CON_MOD_TX | RKI2C_CON_START);
  Ok = PolledI2cWait (Base, RKI2C_IPD_START);
  if (Ok) {
    MmioWrite32 (Base + RKI2C_CON, RKI2C_CON_EN | RKI2C_CON_MOD_TX);
    MmioWrite32 (Base + RKI2C_MTXCNT, 3);
    Ok = PolledI2cWait (Base, RKI2C_IPD_MBTF);
  }

  PolledI2cStop (Base);
  return Ok;
}

STATIC
VOID
ProbeCw221xFuelGauge (
  VOID
  )
{
  UINT8  Id;
  UINT8  Mode;
  UINT8  Soc;
  UINT8  VcellH;
  UINT8  VcellL;

  Id = 0;
  if (!RgVitaProPolledI2cReadReg (I2C6_BASE, CW221X_I2C_ADDR, CW221X_REG_IC_VERSION, &Id) ||
      (Id != CW221X_IC_VERSION_ID))
  {
    DEBUG ((DEBUG_INFO, "RGVitaPro FuelGauge: CW221X ID=0x%02x (skip)\n", Id));
    return;
  }

  Mode = 0;
  if (RgVitaProPolledI2cReadReg (I2C6_BASE, CW221X_I2C_ADDR, CW221X_REG_MODE_CONFIG, &Mode) &&
      (Mode == CW221X_MODE_SLEEP))
  {
    RgVitaProPolledI2cWriteReg (I2C6_BASE, CW221X_I2C_ADDR, CW221X_REG_MODE_CONFIG, CW221X_MODE_ACTIVE);
    MicroSecondDelay (10000);
  }

  Soc    = 0;
  VcellH = 0;
  VcellL = 0;
  RgVitaProPolledI2cReadReg (I2C6_BASE, CW221X_I2C_ADDR, CW221X_REG_SOC_INT, &Soc);
  RgVitaProPolledI2cReadReg (I2C6_BASE, CW221X_I2C_ADDR, CW221X_REG_VCELL_H, &VcellH);
  RgVitaProPolledI2cReadReg (I2C6_BASE, CW221X_I2C_ADDR, CW221X_REG_VCELL_L, &VcellL);
  DEBUG ((
    DEBUG_INFO,
    "RGVitaPro FuelGauge: CW221X SOC=%u%% VCELL=%umV Mode=0x%02x\n",
    Soc,
    (((UINT32)(VcellH & 0x3FU) << 8) | VcellL) * 5U / 16U,
    Mode
    ));
}

STATIC
USB_TYPEC_ORIENTATION
ProbeTypeCAndManageVbus (
  VOID
  )
{
  UINT32                 SavedClkSel;
  UINT32                 SavedClkDiv;
  UINT8                  CcStatus;
  UINT8                  PwrStatus;
  UINT8                  SgmReg01;
  UINT8                  Cc1;
  UINT8                  Cc2;
  BOOLEAN                SinkOnCc1;
  BOOLEAN                SinkOnCc2;
  USB_TYPEC_ORIENTATION  Orientation;

  I2cIomux (6);

  SavedClkSel = MmioRead32 (CRU_CLKSEL_CON (57)) & (0x3U << 10);
  SavedClkDiv = MmioRead32 (I2C6_BASE + RKI2C_CLKDIV);

  //
  // Select GPLL/6 (~200 MHz) and divider 31/31 -> ~390 kHz SCL.
  //
  MmioWrite32 (CRU_CLKSEL_CON (57), RGVITA_HIWORD (0x3U << 10, 0));
  MmioWrite32 (I2C6_BASE + RKI2C_CLKDIV, (31U << 16) | 31U);
  MmioWrite32 (I2C6_BASE + RKI2C_IEN, 0);

  Orientation = UsbTypeCOrientationUnknown;
  CcStatus    = 0;
  PwrStatus   = 0;

  if (RgVitaProPolledI2cReadReg (I2C6_BASE, HUSB311_I2C_ADDR, TCPC_CC_STATUS, &CcStatus) &&
      RgVitaProPolledI2cReadReg (I2C6_BASE, HUSB311_I2C_ADDR, TCPC_POWER_STATUS, &PwrStatus))
  {
    Cc1 = CcStatus & TCPC_CC_STATE_MASK;
    Cc2 = (CcStatus >> 2) & TCPC_CC_STATE_MASK;

    if ((Cc1 != 0) && (Cc2 == 0)) {
      Orientation = UsbTypeCOrientationNormal;
    } else if ((Cc2 != 0) && (Cc1 == 0)) {
      Orientation = UsbTypeCOrientationReverse;
    }

    //
    // Enable SGM41542 5V OTG boost only when HUSB311 has settled as a Source
    // facing a Sink (CONNECT_RESULT == 0, Rd on exactly one CC line) and no
    // external VBUS is present. Never back-drive against a host or charger.
    //
    SinkOnCc1 = (Cc1 == TCPC_CC_RD) && (Cc2 != TCPC_CC_RD);
    SinkOnCc2 = (Cc2 == TCPC_CC_RD) && (Cc1 != TCPC_CC_RD);

    if (RgVitaProPolledI2cReadReg (I2C6_BASE, SGM41542_I2C_ADDR, SGM41542_REG01, &SgmReg01)) {
      if (((CcStatus & TCPC_CC_LOOKING4CONN) == 0) &&
          ((CcStatus & TCPC_CC_CONNECT_RESULT) == 0) &&
          (SinkOnCc1 || SinkOnCc2) &&
          ((PwrStatus & TCPC_PWR_VBUS_PRES) == 0))
      {
        if ((SgmReg01 & SGM41542_OTG_CONFIG) == 0) {
          RgVitaProPolledI2cWriteReg (
            I2C6_BASE,
            SGM41542_I2C_ADDR,
            SGM41542_REG01,
            SgmReg01 | SGM41542_OTG_CONFIG
            );
          MicroSecondDelay (20000);
          DEBUG ((DEBUG_INFO, "RGVitaPro Type-C: sink detected (CC=0x%02x), OTG 5V boost enabled\n", CcStatus));
        }
      } else if ((SgmReg01 & SGM41542_OTG_CONFIG) != 0) {
        RgVitaProPolledI2cWriteReg (
          I2C6_BASE,
          SGM41542_I2C_ADDR,
          SGM41542_REG01,
          SgmReg01 & (UINT8)(~SGM41542_OTG_CONFIG)
          );
      }
    }

    DEBUG ((
      DEBUG_INFO,
      "RGVitaPro Type-C: HUSB311 CC=0x%02x PWR=0x%02x -> orientation=%u\n",
      CcStatus,
      PwrStatus,
      (UINT32)Orientation
      ));
  }

  //
  // SGM41542 charger INT pin is open-drain active-low on GPIO0_PD2; enable
  // internal pull-up so ACPI _AEI/_EVT receives clean falling-edge events.
  //
  GpioPinSetFunction (0, GPIO_PIN_PD2, 0);
  GpioPinSetDirection (0, GPIO_PIN_PD2, GPIO_PIN_INPUT);
  GpioPinSetPull (0, GPIO_PIN_PD2, GPIO_PIN_PULL_UP);

  //
  // Disable SGM41542 I2C watchdog timer (REG05[5:4] = 00) so charger
  // settings do not reset after 40 seconds without a host OS charger driver.
  //
  {
    UINT8  SgmReg05;

    SgmReg05 = 0;
    if (RgVitaProPolledI2cReadReg (I2C6_BASE, SGM41542_I2C_ADDR, SGM41542_REG05, &SgmReg05) &&
        ((SgmReg05 & SGM41542_WATCHDOG_MASK) != 0))
    {
      (VOID)RgVitaProPolledI2cWriteReg (
              I2C6_BASE,
              SGM41542_I2C_ADDR,
              SGM41542_REG05,
              SgmReg05 & (UINT8)(~SGM41542_WATCHDOG_MASK)
              );
    }
  }

  ProbeCw221xFuelGauge ();

  MmioWrite32 (I2C6_BASE + RKI2C_IPD, RKI2C_IPD_ALL);
  MmioWrite32 (I2C6_BASE + RKI2C_CLKDIV, SavedClkDiv);
  MmioWrite32 (CRU_CLKSEL_CON (57), RGVITA_HIWORD (0x3U << 10, SavedClkSel));
  return Orientation;
}

/*
 * SdmmcIoMux: microSD slot 1 (sdmmc0 @ 0x2a310000) and microSD slot 2 (sdio/sdmmc1 @ 0x2a320000)
 */
VOID
EFIAPI
SdmmcIoMux (
  VOID
  )
{
  // Ungate SDGMAC root, SDMMC0 and SDMMC1 clocks
  MmioWrite32 (CRU_CLKGATE_CON (42), RGVITA_HIWORD (BIT0 | BIT11 | BIT12, 0));
  MmioWrite32 (CRU_CLKGATE_CON (43), RGVITA_HIWORD (BIT1 | BIT2, 0));

  // Slot 1: sdmmc0 (GPIO2 PA0..PA5, GPIO0 PA7, all function 1)
  GpioPinSetFunction (2, GPIO_PIN_PA0, 1);
  GpioPinSetFunction (2, GPIO_PIN_PA1, 1);
  GpioPinSetFunction (2, GPIO_PIN_PA2, 1);
  GpioPinSetFunction (2, GPIO_PIN_PA3, 1);
  GpioPinSetFunction (2, GPIO_PIN_PA4, 1);
  GpioPinSetFunction (2, GPIO_PIN_PA5, 1);
  GpioPinSetFunction (0, GPIO_PIN_PA7, 1);
  GpioPinSetPull (0, GPIO_PIN_PA7, GPIO_PIN_PULL_UP);

  // Slot 2: sdmmc1m0 on &sdio (GPIO1 PB4..PB7, PC0, PC1, PC3, all function 2)
  GpioPinSetFunction (1, GPIO_PIN_PB4, 2);
  GpioPinSetFunction (1, GPIO_PIN_PB5, 2);
  GpioPinSetFunction (1, GPIO_PIN_PB6, 2);
  GpioPinSetFunction (1, GPIO_PIN_PB7, 2);
  GpioPinSetFunction (1, GPIO_PIN_PC0, 2);
  GpioPinSetFunction (1, GPIO_PIN_PC1, 2);
  GpioPinSetFunction (1, GPIO_PIN_PC3, 2);
  GpioPinSetPull (1, GPIO_PIN_PC3, GPIO_PIN_PULL_UP);

  // vcc3v3_sd_s0: GPIO0_PB6 active high (shared 3.3V card power for both slots)
  GpioPinSetFunction (0, GPIO_PIN_PB6, 0);
  GpioPinSetDirection (0, GPIO_PIN_PB6, GPIO_PIN_OUTPUT);
  GpioPinWrite (0, GPIO_PIN_PB6, TRUE);

  // vcc_sdio: GPIO0_PB4 active high = 3.3V signalling on TF2 (&sdio)
  GpioPinSetFunction (0, GPIO_PIN_PB4, 0);
  GpioPinSetDirection (0, GPIO_PIN_PB4, GPIO_PIN_OUTPUT);
  GpioPinWrite (0, GPIO_PIN_PB4, TRUE);
}

/*
 * SdhciEmmcIoMux: 64 GB eMMC (sdhci @ 0x2a330000)
 */
VOID
EFIAPI
SdhciEmmcIoMux (
  VOID
  )
{
  MmioWrite32 (CRU_CLKGATE_CON (33), RGVITA_HIWORD (BIT0 | BIT1 | BIT8 | BIT9 | BIT10 | BIT11 | BIT12, 0));

  GpioPinSetFunction (1, GPIO_PIN_PA0, 1);
  GpioPinSetFunction (1, GPIO_PIN_PA1, 1);
  GpioPinSetFunction (1, GPIO_PIN_PA2, 1);
  GpioPinSetFunction (1, GPIO_PIN_PA3, 1);
  GpioPinSetFunction (1, GPIO_PIN_PA4, 1);
  GpioPinSetFunction (1, GPIO_PIN_PA5, 1);
  GpioPinSetFunction (1, GPIO_PIN_PA6, 1);
  GpioPinSetFunction (1, GPIO_PIN_PA7, 1);
  GpioPinSetFunction (1, GPIO_PIN_PB0, 1);
  GpioPinSetFunction (1, GPIO_PIN_PB1, 1);
  GpioPinSetFunction (1, GPIO_PIN_PB2, 1);
  GpioPinSetFunction (1, GPIO_PIN_PB3, 1);
}

VOID
EFIAPI
EdpEnableBacklight (
  IN UINT32   Id,
  IN BOOLEAN  Enable
  )
{
}

VOID
EFIAPI
GmacIomux (
  IN UINT32  Id
  )
{
}

VOID
EFIAPI
GmacIoPhyReset (
  IN UINT32   Id,
  IN BOOLEAN  Enable
  )
{
}

VOID
EFIAPI
Rk806SpiIomux (
  VOID
  )
{
}

VOID
EFIAPI
Rk806Configure (
  VOID
  )
{
  UINTN  Index;

  RK806Init ();
  RK806PinSetFunction (MASTER, 1, 0);
  RK806PinSetFunction (MASTER, 2, 0);
  RK806PinSetFunction (MASTER, 3, 0);

  for (Index = 0; Index < ARRAY_SIZE (mRk806InitData); Index++) {
    RK806RegulatorInit (mRk806InitData[Index]);
  }
}

VOID
EFIAPI
SetCPULittleVoltage (
  IN UINT32  Microvolts
  )
{
  struct regulator_init_data  CpuLit = RK8XX_VOLTAGE_INIT (MASTER_BUCK3, Microvolts);

  RK806RegulatorInit (CpuLit);
}

VOID
EFIAPI
NorFspiIomux (
  VOID
  )
{
}

VOID
EFIAPI
NorFspiEnableClock (
  UINT32  *CruBase
  )
{
}

VOID
EFIAPI
I2cIomux (
  UINT32  id
  )
{
  switch (id) {
    case 0:
      /* i2c0m1: Synaptics DSX touch (0x70): GPIO0_PC1 (SCL fn9), PC2 (SDA fn9) */
      /* Ensure clk_i2c0 is on 200 MHz (mux 0) matching PcdI2cClockFrequency. */
      MmioWrite32 (PMU1CRU_CLKSEL_CON6, RGVITA_HIWORD (0x3U << 7, 0));
      MmioWrite32 (PMU1CRU_GATE_CON5, RGVITA_HIWORD (BIT1 | BIT2, 0));
      GpioPinSetFunction (0, GPIO_PIN_PC1, 9);
      GpioPinSetFunction (0, GPIO_PIN_PC2, 9);
      GpioPinSetPull (0, GPIO_PIN_PC1, GPIO_PIN_PULL_NONE);
      GpioPinSetPull (0, GPIO_PIN_PC2, GPIO_PIN_PULL_NONE);
      break;
    case 1:
      /* i2c1m0: RK806 PMIC (0x23): GPIO0_PB2/PB3 fn11 */
      GpioPinSetFunction (0, GPIO_PIN_PB2, 11);
      GpioPinSetFunction (0, GPIO_PIN_PB3, 11);
      break;
    case 3:
      /* i2c3m0: ES8388 + AW87391: GPIO4_PB5 (SCL fn11), PB4 (SDA fn11) */
      MmioWrite32 (CRU_CLKSEL_CON (57), RGVITA_HIWORD (0x3U << 4, 0));
      MmioWrite32 (CRU_CLKGATE_CON (12), RGVITA_HIWORD (BIT2 | BIT14, 0));
      GpioPinSetFunction (4, GPIO_PIN_PB5, 11);
      GpioPinSetFunction (4, GPIO_PIN_PB4, 11);
      GpioPinSetPull (4, GPIO_PIN_PB5, GPIO_PIN_PULL_NONE);
      GpioPinSetPull (4, GPIO_PIN_PB4, GPIO_PIN_PULL_NONE);
      break;
    case 6:
      /* i2c6m3: SGM41542/HUSB311/HYM8563/CW221X: GPIO4_PC6/PC7 fn11 */
      MmioWrite32 (CRU_CLKSEL_CON (57), RGVITA_HIWORD (0x3U << 10, 0));
      MmioWrite32 (CRU_CLKGATE_CON (12), RGVITA_HIWORD (BIT5, 0));
      MmioWrite32 (CRU_CLKGATE_CON (13), RGVITA_HIWORD (BIT1, 0));
      GpioPinSetFunction (4, GPIO_PIN_PC6, 11);
      GpioPinSetFunction (4, GPIO_PIN_PC7, 11);
      GpioPinSetPull (4, GPIO_PIN_PC6, GPIO_PIN_PULL_NONE);
      GpioPinSetPull (4, GPIO_PIN_PC7, GPIO_PIN_PULL_NONE);
      break;
    default:
      break;
  }
}

VOID
EFIAPI
UsbPortPowerEnable (
  VOID
  )
{
  ProbeTypeCAndManageVbus ();
}

VOID
EFIAPI
Usb2PhyResume (
  VOID
  )
{
  MmioWrite32 (CRU_CLKGATE_CON (47), 0xFFFF0000);

  MmioWrite32 (USB2PHY0_BASE + 0x0010, 0x20000000);
  MmioWrite32 (USB2PHY1_BASE + 0x0010, 0x20000000);

  MmioWrite32 (CRU_SOFTRST_CON (28), 0x00030003);
  MicroSecondDelay (10);
  MmioWrite32 (CRU_SOFTRST_CON (28), 0x00030000);
  MicroSecondDelay (150);

  MmioWrite32 (USB2PHY0_BASE + 0x000C, 0x0F000900);
  MmioWrite32 (USB2PHY1_BASE + 0x000C, 0x0F000900);
  MmioWrite32 (USB2PHY0_BASE + 0x0010, 0x00180010);
  MmioWrite32 (USB2PHY1_BASE + 0x0010, 0x00180010);

  MmioWrite32 (USB2PHY0_BASE + 0x0000, 0x01FF0000);
  MmioWrite32 (USB2PHY1_BASE + 0x0000, 0x01FF0000);

  MmioWrite32 (CRU_SOFTRST_CON (28), 0x00030003);
  MicroSecondDelay (10);
  MmioWrite32 (CRU_SOFTRST_CON (28), 0x00030000);
  MicroSecondDelay (150);
  MicroSecondDelay (2000);

  ProbeTypeCAndManageVbus ();
}

USB_TYPEC_ORIENTATION
EFIAPI
UsbTypeCGetOrientation (
  IN UINT32  Port
  )
{
  if (Port != 0) {
    return UsbTypeCOrientationUnknown;
  }

  return ProbeTypeCAndManageVbus ();
}

EFI_STATUS
EFIAPI
UsbTypeCDpAltModeEnter (
  IN  UINT32              Port,
  OUT USB_TYPEC_DP_STATE  *State
  )
{
  if (State != NULL) {
    State->Active        = FALSE;
    State->Hpd           = FALSE;
    State->PinAssignment = '-';
    State->Orientation   = UsbTypeCOrientationUnknown;
  }

  return EFI_UNSUPPORTED;
}

/*
 * PCIe0 (RTL8852BE Wi-Fi 6):
 *   vcc_wifi   : GPIO1_PD2 (active high)
 *   wifi_en_h  : GPIO0_PC6 (active high rfkill shutdown-gpios)
 *   PERST#     : GPIO2_PB4 (active-low physical; Enable=TRUE -> LOW)
 */
VOID
EFIAPI
PcieIoInit (
  UINT32  Segment
  )
{
  if (Segment != 0) {
    return;
  }

  GpioPinSetFunction (1, GPIO_PIN_PD2, 0);
  GpioPinSetDirection (1, GPIO_PIN_PD2, GPIO_PIN_OUTPUT);

  GpioPinSetFunction (0, GPIO_PIN_PC6, 0);
  GpioPinSetDirection (0, GPIO_PIN_PC6, GPIO_PIN_OUTPUT);

  GpioPinSetFunction (2, GPIO_PIN_PB4, 0);
  GpioPinSetDirection (2, GPIO_PIN_PB4, GPIO_PIN_OUTPUT);
}

VOID
EFIAPI
PciePowerEn (
  UINT32   Segment,
  BOOLEAN  Enable
  )
{
  if (Segment != 0) {
    return;
  }

  GpioPinWrite (1, GPIO_PIN_PD2, Enable);
  GpioPinWrite (0, GPIO_PIN_PC6, Enable);
}

VOID
EFIAPI
PciePeReset (
  UINT32   Segment,
  BOOLEAN  Enable
  )
{
  if (Segment != 0) {
    return;
  }

  GpioPinWrite (2, GPIO_PIN_PB4, !Enable);
}

VOID
EFIAPI
HdmiTxIomux (
  IN UINT32  Id
  )
{
  if (Id != 0) {
    return;
  }

  MmioWrite32 (CRU_CLKGATE_CON (61), 0x3F0D0000);
  MmioWrite32 (CRU_CLKGATE_CON (62), 0x00030000);
  MmioWrite32 (CRU_CLKGATE_CON (63), 0x700B0000);
  MmioWrite32 (CRU_CLKGATE_CON (64), 0x03800000);

  MmioWrite32 (PMU1CRU_BASE + 0x800,      (BIT1 << 16));
  MmioWrite32 (PMU1CRU_BASE + 0x800 + 4,  (BIT13 << 16));
  MmioWrite32 (PMU1CRU_BASE + 0x800 + 20, (BIT0 << 16));

  MmioWrite32 (0x26032000U, ((BIT6 | BIT5) << 16) | (BIT6 | BIT5));
  MicroSecondDelay (100);

  MmioWrite32 (CRU_SOFTRST_CON (64), (BIT9 << 16));
  MmioWrite32 (CRU_SOFTRST_CON (75), (BIT1 << 16));
  MmioWrite32 (PMU1CRU_BASE + 0xA04, (BIT13 << 16));
  MicroSecondDelay (5000);
}

VOID
EFIAPI
PwmFanIoSetup (
  VOID
  )
{
}

VOID
EFIAPI
PwmFanSetSpeed (
  IN UINT32  Percentage
  )
{
}

/*
 * Status LEDs on GPIO3 (all active high):
 *   PA4 = amber (charging), PA5 = green (power/full), PA6 = red (alarm)
 */
VOID
EFIAPI
PlatformInitLeds (
  VOID
  )
{
  GpioPinSetFunction (3, GPIO_PIN_PA4, 0);
  GpioPinWrite (3, GPIO_PIN_PA4, FALSE);
  GpioPinSetDirection (3, GPIO_PIN_PA4, GPIO_PIN_OUTPUT);

  GpioPinSetFunction (3, GPIO_PIN_PA5, 0);
  GpioPinWrite (3, GPIO_PIN_PA5, TRUE);
  GpioPinSetDirection (3, GPIO_PIN_PA5, GPIO_PIN_OUTPUT);

  GpioPinSetFunction (3, GPIO_PIN_PA6, 0);
  GpioPinWrite (3, GPIO_PIN_PA6, FALSE);
  GpioPinSetDirection (3, GPIO_PIN_PA6, GPIO_PIN_OUTPUT);
}

VOID
EFIAPI
PlatformSetStatusLed (
  IN BOOLEAN  Enable
  )
{
  GpioPinWrite (3, GPIO_PIN_PA5, Enable);
}

CONST EFI_GUID *
EFIAPI
PlatformGetDtbFileGuid (
  IN UINT32  CompatMode
  )
{
  if (CompatMode == FDT_COMPAT_MODE_MAINLINE) {
    return &mMainlineDtbFileGuid;
  }

  return NULL;
}

STATIC
VOID
InitGamepadAndTouchPins (
  VOID
  )
{
  STATIC CONST UINT8  kGpio3InputPins[] = {
    GPIO_PIN_PA7,  // MENU
    GPIO_PIN_PB0,  // DPAD-UP
    GPIO_PIN_PB1,  // DPAD-DOWN
    GPIO_PIN_PB2,  // DPAD-LEFT
    GPIO_PIN_PB3,  // DPAD-RIGHT
    GPIO_PIN_PB4,  // X
    GPIO_PIN_PB5,  // Y
    GPIO_PIN_PB6,  // A
    GPIO_PIN_PB7,  // B
    GPIO_PIN_PC0,  // THUMBL
    GPIO_PIN_PC1,  // L2
    GPIO_PIN_PC2,  // R1
    GPIO_PIN_PC3,  // R2
    GPIO_PIN_PC4,  // THUMBR
    GPIO_PIN_PD1,  // VOLUMEDOWN
    GPIO_PIN_PD2,  // VOLUMEUP
    GPIO_PIN_PD3,  // START
    GPIO_PIN_PD6,  // SELECT
    GPIO_PIN_PD7,  // L1
  };
  UINTN               Index;

  for (Index = 0; Index < ARRAY_SIZE (kGpio3InputPins); Index++) {
    GpioPinSetFunction (3, kGpio3InputPins[Index], 0);
    GpioPinSetDirection (3, kGpio3InputPins[Index], GPIO_PIN_INPUT);
    GpioPinSetPull (3, kGpio3InputPins[Index], GPIO_PIN_PULL_UP);
  }

  //
  // SPI1 M2 clocks + iomux for the joystick/LED MCU bus (rk3576-pinctrl.dtsi spi1m2).
  //
  MmioWrite32 (CRU_CLKSEL_CON (71), RGVITA_HIWORD (0x3U, 0));
  MmioWrite32 (CRU_CLKGATE_CON (15), RGVITA_HIWORD (BIT14, 0));
  MmioWrite32 (CRU_CLKGATE_CON (16), RGVITA_HIWORD (BIT3, 0));
  GpioPinSetFunction (3, GPIO_PIN_PC5, 10);  // spi1_miso_m2
  GpioPinSetFunction (3, GPIO_PIN_PC6, 10);  // spi1_mosi_m2
  GpioPinSetFunction (3, GPIO_PIN_PC7, 10);  // spi1_clk_m2
  GpioPinSetFunction (3, GPIO_PIN_PD0, 10);  // spi1m2_csn0

  //
  // adc-power-ctl0: GPIO0_PD3, active high.  The vendor (GammaOS) device
  // tree gives the "singleadc-joypad" node this property; it switches on the
  // analog multiplexer in front of the SARADC, so the analog stick axes only
  // exist once this is high.  Mainline Linux does not model it and nothing
  // else on this board claims GPIO0_PD3.
  //
  GpioPinSetFunction (0, GPIO_PIN_PD3, 0);
  GpioPinSetDirection (0, GPIO_PIN_PD3, GPIO_PIN_OUTPUT);
  GpioPinWrite (0, GPIO_PIN_PD3, TRUE);

  //
  // Synaptics touch interrupt GPIO0_PC5 (input pull-up).
  //
  GpioPinSetFunction (0, GPIO_PIN_PC5, 0);
  GpioPinSetDirection (0, GPIO_PIN_PC5, GPIO_PIN_INPUT);
  GpioPinSetPull (0, GPIO_PIN_PC5, GPIO_PIN_PULL_UP);
}

VOID
EFIAPI
PlatformEarlyInit (
  VOID
  )
{
  EFI_STATUS  Status;

  I2cIomux (0);
  I2cIomux (1);
  I2cIomux (3);
  I2cIomux (6);

  InitGamepadAndTouchPins ();
  RgVitaProBluetoothInit ();

  if (FixedPcdGetBool (PcdAnalogAudioPreset)) {
    RgVitaProAnalogAudioInit ();
  }

  Status = AttachTd4310DsiPanel ();
  DEBUG ((DEBUG_INFO, "RGVitaPro PlatformEarlyInit: DSI panel protocol -> %r\n", Status));
}

EFI_STATUS
EFIAPI
PlatformSdioWifiInit (
  VOID
  )
{
  return EFI_UNSUPPORTED;
}

CONST PIN40_CONFIG *
EFIAPI
PlatformGetPin40Config (
  VOID
  )
{
  return NULL;
}
