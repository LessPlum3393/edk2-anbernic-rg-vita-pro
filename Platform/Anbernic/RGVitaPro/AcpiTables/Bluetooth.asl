/** @file
 *
 *  [DSDT] Bluetooth on UART6_M1 for Anbernic RG Vita Pro (Realtek RTL8852BE BT).
 *
 *  From stock GammaOS boot.dts (&uart6) & rk3576.dtsi:
 *    - uart6 @ 0x2ad90000, GIC_SPI 82 = GSIV 114 (level high)
 *    - pinctrl: uart6m1_xfer + uart6m1_ctsn + uart6m1_rtsn (uart-has-rtscts)
 *    - enable-gpios:      GPIO2_PB6 active high (BT,reset_gpio = <0xf9 0x0e 0>)
 *    - device-wake-gpios: GPIO2_PB5 active high (BT,wake_gpio  = <0xf9 0x0d 0>)
 *    - host-wake-gpios:   GPIO2_PC1 active high (BT,wake_host_irq = <0xf9 0x11 0>)
 *
 *  RgVitaProBluetoothInit() in RockchipPlatformLib programs UART6 clocks and
 *  muxes UART6_M1 pins and pulls/asserts the BT enable GPIOs at UEFI boot.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

Device (BTH0) {
  Name (_HID, "RKCP8852")
  Name (_CID, "PRP0001")
  Name (_UID, 0)
  Name (_DDN, "Anbernic RG Vita Pro RTL8852BE Bluetooth on UART6")

  Method (_CRS, 0x0, Serialized) {
    Name (RBUF, ResourceTemplate () {
      Memory32Fixed (ReadWrite, 0x2AD90000, 0x100)
      Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 114 }
      GpioIo (Exclusive, PullNone, 0, 0, IoRestrictionOutputOnly,
              "\\_SB.GPI2", 0, ResourceConsumer) { GPIO_PIN_PB6 }
      GpioIo (Exclusive, PullNone, 0, 0, IoRestrictionOutputOnly,
              "\\_SB.GPI2", 0, ResourceConsumer) { GPIO_PIN_PB5 }
      GpioInt (Level, ActiveHigh, Shared, PullNone, 0, "\\_SB.GPI2") { GPIO_PIN_PC1 }
    })
    Return (RBUF)
  }

  Name (_DSD, Package () {
    ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
    Package () {
      Package () { "compatible", "realtek,rtl8822cs-bt" },
      Package () { "clock-frequency", 24000000 },
      Package () { "max-speed", 1500000 },
      Package () { "uart-has-rtscts", 1 },
      Package () { "reg-shift", 2 },
      Package () { "reg-io-width", 4 },
    }
  })

  Method (_STA) { Return (0xF) }
}
