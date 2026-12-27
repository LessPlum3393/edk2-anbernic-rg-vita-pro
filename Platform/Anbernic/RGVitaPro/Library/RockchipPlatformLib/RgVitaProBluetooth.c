/** @file
 *
 *  RgVitaProBluetooth.c -- Realtek RTL8852BE combo UART Bluetooth init on UART6_M1.
 *
 *  From stock GammaOS boot.dts (&uart6) & rk3576-pinctrl.dtsi:
 *    - uart6m1_xfer: GPIO2_PD3 (RX, fn 9, pull-up), GPIO2_PD2 (TX, fn 9, pull-up)
 *    - uart6m1_ctsn: GPIO2_PD5 (fn 9), uart6m1_rtsn: GPIO2_PD4 (fn 9)
 *    - enable-gpios:      GPIO2_PB6 active high (BT,reset_gpio = <0xf9 0x0e 0>)
 *    - device-wake-gpios: GPIO2_PB5 active high (BT,wake_gpio  = <0xf9 0x0d 0>)
 *    - host-wake-gpios:   GPIO2_PC1 active high, pull-up (BT,wake_host_irq = <0xf9 0x11 0>)
 *
 *  UART6 clocks (from Silicon/Rockchip/RK3576/Drivers/RK3576Dxe/Pin40.c):
 *    - CLKSEL_CON(65) [10:8]=3 (xin24m 24 MHz), div [7:0]=0
 *    - PCLK_UART6: CRU_CLKGATE_CON(13) / CRU_SOFTRST_CON(13) bit 15
 *    - SCLK_UART6: CRU_CLKGATE_CON(15) / CRU_SOFTRST_CON(15) bit 2
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Base.h>
#include <Library/DebugLib.h>
#include <Library/GpioLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Soc.h>

VOID
RgVitaProBluetoothInit (
  VOID
  )
{
  //
  // Route 24 MHz xin24m to UART6, ungate clocks and release resets.
  //
  MmioWrite32 (CRU_CLKSEL_CON (65), (0x7FFU << 16) | (3U << 8) | 0U);
  MmioWrite32 (CRU_CLKGATE_CON (13), (BIT15 << 16));
  MmioWrite32 (CRU_CLKGATE_CON (15), (BIT2 << 16));
  MmioWrite32 (CRU_SOFTRST_CON (13), (BIT15 << 16));
  MmioWrite32 (CRU_SOFTRST_CON (15), (BIT2 << 16));

  //
  // UART6 M1 pins (function 9).
  //
  GpioPinSetFunction (2, GPIO_PIN_PD2, 9);   // TX
  GpioPinSetPull (2, GPIO_PIN_PD2, GPIO_PIN_PULL_UP);
  GpioPinSetFunction (2, GPIO_PIN_PD3, 9);   // RX
  GpioPinSetPull (2, GPIO_PIN_PD3, GPIO_PIN_PULL_UP);
  GpioPinSetFunction (2, GPIO_PIN_PD4, 9);   // RTSn
  GpioPinSetPull (2, GPIO_PIN_PD4, GPIO_PIN_PULL_NONE);
  GpioPinSetFunction (2, GPIO_PIN_PD5, 9);   // CTSn
  GpioPinSetPull (2, GPIO_PIN_PD5, GPIO_PIN_PULL_NONE);

  //
  // BT control GPIOs.
  //
  GpioPinSetFunction (2, GPIO_PIN_PC1, 0);   // host_wake (input pull-up)
  GpioPinSetDirection (2, GPIO_PIN_PC1, GPIO_PIN_INPUT);
  GpioPinSetPull (2, GPIO_PIN_PC1, GPIO_PIN_PULL_UP);

  GpioPinSetFunction (2, GPIO_PIN_PB5, 0);   // BT,wake_gpio (device_wake)
  GpioPinSetDirection (2, GPIO_PIN_PB5, GPIO_PIN_OUTPUT);
  GpioPinWrite (2, GPIO_PIN_PB5, TRUE);

  GpioPinSetFunction (2, GPIO_PIN_PB6, 0);   // BT,reset_gpio (active-high enable/reset)
  GpioPinSetDirection (2, GPIO_PIN_PB6, GPIO_PIN_OUTPUT);
  GpioPinWrite (2, GPIO_PIN_PB6, FALSE);
  MicroSecondDelay (20 * 1000);
  GpioPinWrite (2, GPIO_PIN_PB6, TRUE);
  MicroSecondDelay (150 * 1000);

  DEBUG ((DEBUG_INFO, "RgVitaProBluetooth: UART6_M1 initialized, BT_RST (PB6) pulsed high, BT_WAKE (PB5) high\n"));
}
