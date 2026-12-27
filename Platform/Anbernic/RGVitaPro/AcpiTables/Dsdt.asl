/** @file
 *
 *  Differentiated System Description Table (DSDT) for Anbernic RG Vita Pro (RK3576).
 *
 *  Hardware topology matches mainline Linux:
 *    arch/arm64/boot/dts/rockchip/rk3576-anbernic-rg-vita-pro.dts
 *
 *  Copyright (c) 2019-2021, ARM Limited. All rights reserved.
 *  Copyright (c) Microsoft Corporation. All rights reserved.
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "AcpiTables.h"

DefinitionBlock ("Dsdt.aml", "DSDT", 2, "RKCP  ", "RK3576  ", 1)
{
  Scope (\_SB_)
  {
    include ("DsdtCommon.asl")

    // CPUs (4x Cortex-A53 + 4x Cortex-A72)
    include ("Cpu.asl")

    // PCIe0 (RTL8852BE Wi-Fi 6); RK3576AcpiPlatformDxe disables unattached PCI1
    include ("Pcie.asl")

    // 64 GB eMMC (&sdhci @ 0x2a330000)
    include ("Emmc.asl")

    // Primary microSD TF1 (&sdmmc @ 0x2a310000, CD = GPIO0_PA7)
    include ("Sdhc.asl")

    // Secondary microSD TF2 (&sdio @ 0x2a320000, GIC_SPI 252 = GSIV 284, CD = GPIO1_PC3)
    Device (SD2) {
      Name (_HID, "RKCPFE2D")
      Name (_CID, "PRP0001")
      Name (_UID, 0x1)
      Name (_DDN, "Anbernic RG Vita Pro Secondary microSD (TF2)")
      Name (_CCA, 0x0)
      Name (_S1D, 0x1)
      Name (_S2D, 0x1)
      Name (_S3D, 0x1)
      Name (_S4D, 0x1)
      Name (_STA, 0xF)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          Memory32Fixed (ReadWrite, 0x2A320000, 0x4000)
          Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 284 }
          GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly,
                  "\\_SB.GPI1", 0, ResourceConsumer) { GPIO_PIN_PC3 }
          GpioInt (Edge, ActiveBoth, Shared, PullUp, 0, "\\_SB.GPI1") { GPIO_PIN_PC3 }
        })
        Return (RBUF)
      }

      Name (_DSD, Package () {
        ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
        Package () {
          Package () { "compatible", Package () { "rockchip,rk3576-dw-mshc", "rockchip,rk3288-dw-mshc" } },
          Package () { "fifo-depth", 0x100 },
          Package () { "max-frequency", 150000000 },
          Package () { "bus-width", 4 },
          Package () { "cap-sd-highspeed", 1 },
          Package () { "no-mmc", 1 },
          Package () { "no-sdio", 1 },
          Package () { "no-1-8-v", 1 },
          Package () { "disable-wp", 1 },
        }
      })

      Device (SDMM) {
        Name (_ADR, 0x0)
        Method (_RMV) { Return (1) }
      }
    }

    // GPIO0..GPIO4 banks + pinctrl
    include ("Gpio.asl")

    // DMA0..DMA2 controllers
    include ("Dma.asl")

    // UART controllers
    include ("Uart.asl")

    // I2C0..I2C9 controllers
    include ("I2c.asl")

    // Synaptics TD4310 TDDI touchscreen on I2C0 (patched at ReadyToBoot)
    include ("Touch.asl")

    // RK806 PMIC on I2C1 @ 0x23
    Scope (I2C1) {
      Device (PMC0) {
        Name (_HID, "RKCP0806")
        Name (_CID, "PRP0001")
        Name (_UID, 0)
        Name (_CRS, ResourceTemplate () {
          I2cSerialBusV2 (0x0023, ControllerInitiated, 100000,
                          AddressingMode7Bit, "\\_SB.I2C1",
                          0x00, ResourceConsumer, , Exclusive,)
        })
        Name (_DSD, Package () {
          ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
          Package () {
            Package () { "compatible", Package () { "rockchip,rk806" } },
          }
        })
        Method (_STA) { Return (0xF) }
      }
    }

    // HYM8563 RTC on I2C6 @ 0x51
    Scope (I2C6) {
      Device (RTC0) {
        Name (_HID, "HYMB0001")
        Name (_UID, 0)
        Name (_CRS, ResourceTemplate () {
          I2cSerialBusV2 (0x0051, ControllerInitiated, 100000,
                          AddressingMode7Bit, "\\_SB.I2C6",
                          0x00, ResourceConsumer, , Exclusive,)
        })
        Method (_STA) { Return (0xF) }
      }
    }

    // SPI0..SPI4 (SFC0 _STA = 0)
    include ("Spi.asl")

    // USB: DRD0 (USB-C OTG host) + Usb2Host (EHCI/OHCI hidden for Windows via EHID=0)
    include ("Usb3Host0.asl")
    include ("Usb2Host.asl")

    // Realtek RTL8852BE Bluetooth on UART6_M1
    include ("Bluetooth.asl")

    // Onboard GPIO3 gamepad/volume buttons + GPIO2_PC4 panel backlight
    include ("Buttons.asl")

    // Battery fuel gauge (CW221X @ 0x64) + charger (SGM41542 @ 0x3B) on I2C6
    include ("Battery.asl")

    // Display VOP2 + Mali-G52 MC3
    // GPU0_BACKLIGHT_PWM_BASE: PWM1_CH3 (pwm1m2_ch3 on GPIO2_PC4, 0x2ADD3000)
#define GPU0_BACKLIGHT_PWM_BASE  0x2ADD3000
    include ("Display.asl")
    include ("Gpu.asl")

    // TSADC thermal zones TZ00..TZ02
    include ("Thermal.asl")

#if FixedPcdGetBool (PcdHdmiAudioPreset)
    include ("Sai.asl")
#endif

#if FixedPcdGetBool (PcdAnalogAudioPreset)
#define BOARD_SAI1_TX_ROUTE           0x0123
#define BOARD_SAI1_RX_ROUTE           0x0123
    include ("Sai1.asl")

#define BOARD_CODEC_I2C               "\\_SB.I2C3"
#define BOARD_CODEC_I2C_ADDR          0x10
//
// Report no jack-detect line to Windows: csaudiork3x only exposes a single
// Headphones render endpoint for SAI1 and disables all SAI1 playback (including
// the AW87391 internal speakers on LOUT2/ROUT2) whenever GPIO4_PA4 reads
// unplugged.  Omitting hp_det keeps Headphones plugged for Windows while D0Entry
// enables GPIO0_PC3 (hp_amp) so both internal speakers and headphones work.
//
#define BOARD_CODEC_NO_HPDET
#define BOARD_CODEC_AMP_GPIO          "\\_SB.GPI0"
#define BOARD_CODEC_AMP_GPIO_PIN      GPIO_PIN_PC3
#define BOARD_CODEC_OUTPUT_ROUTE      3
#define BOARD_CODEC_INPUT_SELECT      1
    Scope (I2C3) {
      include ("Es8388.asl")
    }
#endif
  }
}
