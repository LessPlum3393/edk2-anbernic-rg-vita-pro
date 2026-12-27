/** @file
 *
 *  Secondary System Description Table (SSDT): Anbernic RG Vita Pro status
 *  and battery LEDs on GPIO3 (for woa-rk3576 rkled, \_SB.LEDS).
 *
 *  From rk3576-anbernic-rg-vita-pro.dts gpio-leds (all GPIO_ACTIVE_HIGH):
 *    - full-led (green, power/heartbeat):     GPIO3_PA5
 *    - charging-led (amber, disk activity):   GPIO3_PA4
 *    - bat-low-led (red, off by default):     GPIO3_PA6
 *
 *  Installed when "Status LEDs for the OS" is enabled in Setup (PcdAcpiLeds).
 *  OEM Table ID MUST stay "RKLED   " for RK3576AcpiPlatformDxe matching.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "AcpiTables.h"

DefinitionBlock ("Leds.aml", "SSDT", 2, "RKCP  ", "RKLED   ", 1)
{
  External (\_SB.GPI3, DeviceObj)

  Scope (\_SB) {
    Device (LEDS) {
      Name (_HID, "RKCP1ED0")
      Name (_UID, 0)

      Method (_CRS, 0x0, Serialized) {
        Name (RBUF, ResourceTemplate () {
          GpioIo (Exclusive, PullNone, 0x0000, 0x0000, IoRestrictionOutputOnly,
                  "\\_SB.GPI3", 0x00, ResourceConsumer, ,) { GPIO_PIN_PA5 }
          GpioIo (Exclusive, PullNone, 0x0000, 0x0000, IoRestrictionOutputOnly,
                  "\\_SB.GPI3", 0x00, ResourceConsumer, ,) { GPIO_PIN_PA4 }
          GpioIo (Exclusive, PullNone, 0x0000, 0x0000, IoRestrictionOutputOnly,
                  "\\_SB.GPI3", 0x00, ResourceConsumer, ,) { GPIO_PIN_PA6 }
        })
        Return (RBUF)
      }

      Name (_DSD, Package () {
        ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
        Package () {
          Package () { "rockchip,led-active-low", Package () { 0, 0, 0 } },
          Package () { "rockchip,led-trigger",    Package () { 2, 3, 0 } },
        }
      })

      Method (_STA) { Return (0xF) }
    }
  }
}
