/** @file
 *
 *  Td4310DsiPanel.c: 5.5-inch 1080x1920 MIPI DSI panel (Synaptics TD4310 TDDI)
 *  on the Anbernic RG Vita Pro, publishing ROCKCHIP_DSI_PANEL_PROTOCOL.
 *
 *  Timings, lane configuration, power-up delays, rotation (270 degrees), and
 *  DCS init commands come directly from mainline Linux:
 *    - arch/arm64/boot/dts/rockchip/rk3576-anbernic-rg-vita-pro.dts
 *    - drivers/gpu/drm/panel/panel-anbernic-td4310.c
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Base.h>
#include <Uefi.h>
#include <Library/uboot-env.h>
#include <Protocol/RockchipDsiPanel.h>
#include <Library/DebugLib.h>
#include <Library/GpioLib.h>
#include <Library/PcdLib.h>
#include <Library/Rk3576PwmLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/drm_mipi_dsi.h>

#define BACKLIGHT_PWM          1
#define BACKLIGHT_CHANNEL      3
#define BACKLIGHT_PERIOD_NS    25000
#define BACKLIGHT_PERCENT_MIN  10
#define BACKLIGHT_PERCENT_MAX  100

//
// Panel sequence from panel-anbernic-td4310.c (panel_anbernic_td4310_prepare):
//   0x11 Exit Sleep Mode + 50 ms
//   0x29 Set Display On  + 50 ms
// Format consumed by DwMipiDsi2Lib: { data_type, delay_ms, payload_len, payload... }
//
STATIC UINT8  mTd4310InitSeq[] = {
  0x05, 120, 0x01, 0x11,
  0x05, 100, 0x01, 0x29
};

STATIC
EFI_STATUS
EFIAPI
Td4310DsiPanelPrepare (
  IN ROCKCHIP_DSI_PANEL_PROTOCOL  *This
  )
{
  EFI_STATUS  Status;
  UINT32      Percent;

  //
  // regulator vdd_lcd: GPIO0_PB0 active high.
  // enable-gpios:      GPIO0_PB1 active high, enable_delay = 120 ms.
  //
  GpioPinSetDirection (0, GPIO_PIN_PB0, GPIO_PIN_OUTPUT);
  GpioPinWrite (0, GPIO_PIN_PB0, TRUE);

  GpioPinSetDirection (0, GPIO_PIN_PB1, GPIO_PIN_OUTPUT);
  GpioPinWrite (0, GPIO_PIN_PB1, TRUE);

  //
  // enable2-gpios: GPIO0_PD0 active high.  The Anbernic panel driver in the
  // vendor (GammaOS) device tree drives three rails on the TD4310 TDDI:
  // enable-gpios GPIO0_PB1, enable1-gpios GPIO0_PB0 and enable2-gpios
  // GPIO0_PD0.  Mainline Linux only models the first two, so nothing else
  // claims GPIO0_PD0 on this board; drive it here so the panel and the touch
  // controller in the same TDDI come up the way the vendor firmware does.
  //
  GpioPinSetDirection (0, GPIO_PIN_PD0, GPIO_PIN_OUTPUT);
  GpioPinWrite (0, GPIO_PIN_PD0, TRUE);

  MicroSecondDelay (120 * 1000);

  //
  // reset-gpios: GPIO0_PB5 active low.
  // Assert reset (LOW) for 10 ms, then deassert (HIGH) and wait reset_delay = 220 ms.
  //
  GpioPinSetDirection (0, GPIO_PIN_PB5, GPIO_PIN_OUTPUT);
  GpioPinWrite (0, GPIO_PIN_PB5, FALSE);
  MicroSecondDelay (10 * 1000);
  GpioPinWrite (0, GPIO_PIN_PB5, TRUE);
  MicroSecondDelay (220 * 1000);

  //
  // Backlight on GPIO2_PC4: mux as pwm1m2_ch3 (fn 13, 0x2ADD3000) so Windows
  // wddm-mali-g52 identifies the internal DSI panel via GPU0.BLPR and
  // supports brightness control without switching VP0 to HDMI.
  //
  Percent = PcdGet8 (PcdDisplayBrightness);
  if (Percent < BACKLIGHT_PERCENT_MIN) {
    Percent = BACKLIGHT_PERCENT_MIN;
  } else if (Percent > BACKLIGHT_PERCENT_MAX) {
    Percent = BACKLIGHT_PERCENT_MAX;
  }

  GpioPinSetFunction (2, GPIO_PIN_PC4, 13);
  Status = Rk3576PwmStart (
             BACKLIGHT_PWM,
             BACKLIGHT_CHANNEL,
             BACKLIGHT_PERIOD_NS,
             (BACKLIGHT_PERIOD_NS * Percent) / 100,
             FALSE
             );
  if (EFI_ERROR (Status)) {
    GpioPinSetFunction (2, GPIO_PIN_PC4, 0);
    GpioPinSetDirection (2, GPIO_PIN_PC4, GPIO_PIN_OUTPUT);
    GpioPinWrite (2, GPIO_PIN_PC4, TRUE);
    This->BacklightPercent = 0;
  } else {
    This->BacklightPercent = (UINT8)Percent;
  }

  DEBUG ((
    DEBUG_INFO,
    "Td4310DsiPanel: power/enable/reset done, PWM1_CH3 backlight %u%% (%r)\n",
    Percent,
    Status
    ));

  return EFI_SUCCESS;
}

STATIC ROCKCHIP_DSI_PANEL_PROTOCOL  mTd4310DsiPanel = {
  .DsiId              = 0,
  .DsiLaneRate        = 1056000,
  .DsiLanes           = 4,
  .DsiFormat          = MIPI_DSI_FMT_RGB888,
  .DsiFlags           = MIPI_DSI_MODE_VIDEO |
                        MIPI_DSI_MODE_VIDEO_BURST |
                        MIPI_DSI_MODE_LPM |
                        MIPI_DSI_MODE_EOT_PACKET |
                        MIPI_DSI_CLOCK_NON_CONTINUOUS,
  .InitSequence       = mTd4310InitSeq,
  .InitSequenceLength = sizeof (mTd4310InitSeq),
  .NativeMode         = {
    .Vic         = 0,
    .OscFreq     = 152000,
    .HActive     = 1080,
    .HFrontPorch = 100,
    .HSync       = 4,
    .HBackPorch  = 100,
    .HSyncActive = 0,
    .VActive     = 1920,
    .VFrontPorch = 15,
    .VSync       = 5,
    .VBackPorch  = 32,
    .VSyncActive = 0,
    .DenActive   = 0,
    .ClkActive   = 0,
  },
  .Prepare            = Td4310DsiPanelPrepare,
  .Rotation           = 270,
  .Detect             = NULL,
  .BacklightPercent   = 0,
  .GopPrimary         = FALSE,
};

EFI_STATUS
AttachTd4310DsiPanel (
  VOID
  )
{
  EFI_HANDLE  Handle;

  Handle = NULL;
  return gBS->InstallMultipleProtocolInterfaces (
                &Handle,
                &gRockchipDsiPanelProtocolGuid,
                &mTd4310DsiPanel,
                NULL
                );
}
