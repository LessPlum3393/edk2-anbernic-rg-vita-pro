/** @file
 *
 *  [DSDT] Synaptics TD4310 TDDI touchscreen on I2C0 for Anbernic RG Vita Pro.
 *
 *  From rk3576-anbernic-rg-vita-pro.dts:
 *    - i2c0 (i2c0m1_xfer): GPIO0_PC1/PC2
 *    - slave address: 0x70 (comment in mainline DTS; patched at ReadyToBoot via
 *      TCHA to whichever address among 0x70/0x38/0x20 answered RMI4 F01)
 *    - irq-gpio: GPIO0_PC5 (touch_int, active low, internal pull-up)
 *    - shared TDDI panel GPIOs: GPIO0_PB0 (vdd_lcd), PB1 (enable), PB5 (reset)
 *
 *  Note: RgVitaProTouchDxe patches TCHP (present flag) and TCHA (7-bit address)
 *  at ReadyToBoot after I2C probe succeeds.  DWord constants prevent iasl from
 *  folding them to 1-byte ZeroOp/OneOp so both TCHP and TCHA patch cleanly.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

Scope (I2C0) {
  Device (TCH0) {
    Name (_HID, "SYNA7500")
    Name (_CID, "PRP0001")
    Name (_UID, 0)
    Name (_DDN, "Synaptics TD4310 TDDI Touchscreen on I2C0")

    Name (TCHP, 0x10000001)
    Name (TCHA, 0x10000070)

    Method (_STA, 0, Serialized) {
      If (LEqual (And (TCHP, 1), 1)) {
        Return (0xF)
      }
      Return (0x0)
    }

    Method (_CRS, 0, Serialized) {
      Name (RBUF, ResourceTemplate () {
        I2cSerialBusV2 (0x0070, ControllerInitiated, 400000,
                        AddressingMode7Bit, "\\_SB.I2C0",
                        0x00, ResourceConsumer, I2CB, Exclusive,)
        GpioInt (Level, ActiveLow, Exclusive, PullUp, 0, "\\_SB.GPI0") { GPIO_PIN_PC5 }
        GpioIo (Shared, PullUp, 0, 0, IoRestrictionInputOnly,
                "\\_SB.GPI0", 0, ResourceConsumer) { GPIO_PIN_PC5 }
      })

      CreateWordField (RBUF, I2CB._ADR, IADR)
      Store (And (TCHA, 0x7F), IADR)
      Return (RBUF)
    }

    Name (_DSD, Package () {
      ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
      Package () {
        Package () { "compatible", Package () { "synaptics,dsx-i2c", "anbernic,rg-vita-pro-td4310" } },
      }
    })
  }
}
