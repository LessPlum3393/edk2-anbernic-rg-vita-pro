/** @file
 *
 *  [DSDT] Onboard GPIO3 gamepad + volume buttons and GPIO2 backlight for
 *  Anbernic RG Vita Pro (RK3576).
 *
 *  From rk3576-anbernic-rg-vita-pro.dts:
 *    - gpio-keys-control + gpio-keys-volume on GPIO3 (19 active-low pins, pull-up)
 *    - gpio-backlight on GPIO2_PC4 active high
 *
 *  GKEY owns the buttons and the two ADC buttons (HOME on SARADC channel 1,
 *  PLAY on SARADC channel 3), so that one driver reports them all.  It reads
 *  the SARADC and the CRU registers that give the converter its clock and
 *  reset, and the GPIO3 pads through the GBTS method, because the GPIO3 bank
 *  itself belongs to \_SB.GPI3 (rk3xgpio, which the board LEDs also use) and
 *  two ACPI devices must not claim the same registers.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

Device (GKEY) {
  Name (_HID, "RKCP0B70")
  Name (_CID, "PRP0001")
  Name (_UID, 0)
  Name (_DDN, "Anbernic RG Vita Pro Gamepad and Volume Keys")

  Method (_CRS, 0x0, Serialized) {
    Name (RBUF, ResourceTemplate () {
      // CRU: CLKSEL_CON58, CLKGATE_CON13 and SOFTRST_CON13, the SARADC clock
      // and reset.  No other ACPI device claims the CRU.
      Memory32Fixed (ReadWrite, 0x27200000, 0x2000)
      // SARADC v2: the HOME button (channel 1) and the PLAY button
      // (channel 3).
      Memory32Fixed (ReadWrite, 0x2AE00000, 0x10000)
      // SPI1 CS0: joystick MCU (stock boot.dts mcu,spi_joystick @ 1.4 MHz, mode 0, 8-bit).
      SpiSerialBusV2 (0x0000, PolarityLow, FourWireMode, 8, ControllerInitiated,
                      1400000, ClockPolarityLow, ClockPhaseFirst,
                      "\\_SB.SPI1", 0x00, ResourceConsumer, , )
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PA7 } // MENU
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PB0 } // DPAD_UP
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PB1 } // DPAD_DOWN
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PB2 } // DPAD_LEFT
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PB3 } // DPAD_RIGHT
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PB4 } // X
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PB5 } // Y
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PB6 } // A
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PB7 } // B
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PC0 } // THUMBL
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PC1 } // L2
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PC2 } // R1
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PC3 } // R2
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PC4 } // THUMBR
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PD1 } // VOLDOWN
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PD2 } // VOLUP
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PD3 } // START
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PD6 } // SELECT
      GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly, "\\_SB.GPI3", 0, ResourceConsumer) { GPIO_PIN_PD7 } // L1
    })
    Return (RBUF)
  }

  //
  // GPIO3 EXT_PORT: the level of all 32 pads of the bank, one bit each, A0
  // first.  A pressed button pulls its pad low, so a pressed button reads 0.
  //
  // The bank belongs to \_SB.GPI3, which the board LEDs use as well, so the
  // pads are read here and not through a second claim on the same registers.
  //
  OperationRegion (GPX, SystemMemory, 0x2AE30000, 0x100)
  Field (GPX, DWordAcc, NoLock, Preserve) {
    Offset (0x70),
    EXTP, 32
  }

  // The button levels, one call for all of them.
  Method (GBTS, 0, Serialized) {
    Return (EXTP)
  }

  Name (_DSD, Package () {
    ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
    Package () {
      Package () { "compatible", Package () { "gpio-keys", "anbernic,rg-vita-pro-gamepad" } },
    }
  })

  Method (_STA) { Return (0xF) }
}

Device (BKL0) {
  Name (_HID, "RKCP0B10")
  Name (_CID, "PRP0001")
  Name (_UID, 0)
  Name (_DDN, "Anbernic RG Vita Pro Panel GPIO Backlight")

  Method (_CRS, 0x0, Serialized) {
    Name (RBUF, ResourceTemplate () {
      GpioIo (Exclusive, PullNone, 0, 0, IoRestrictionOutputOnly,
              "\\_SB.GPI2", 0, ResourceConsumer) { GPIO_PIN_PC4 }
    })
    Return (RBUF)
  }

  Name (_DSD, Package () {
    ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
    Package () {
      Package () { "compatible", Package () { "gpio-backlight" } },
      Package () { "default-on", 1 },
    }
  })

  Method (_STA) {
    If (CondRefOf (\_SB.GPU0.BLPR)) {
      If (\_SB.GPU0.BLPR) {
        Return (0x0)
      }
    }
    Return (0xF)
  }
}
