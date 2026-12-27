#!/usr/bin/env python3
"""Host-side unit tests for RgVitaProTouchDxe (Rmi4Core.c) and RgVitaProGamepadDxe (GamepadCore.c)."""

import os
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RMI4_C = os.path.join(REPO, "Platform/Anbernic/Drivers/RgVitaProTouchDxe/Rmi4Core.c")
GAMEPAD_C = os.path.join(REPO, "Platform/Anbernic/Drivers/RgVitaProGamepadDxe/GamepadCore.c")
DEFAULT_INI = os.path.join(REPO, "tools/winpe-rgvitapro/config.ini")

HOST_HARNESS_C = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "Rmi4Core.h"
#include "GamepadCore.h"

static void test_rmi4_parse(void) {
    /* Query5 matches typical TD4310 Ctrl8/Ctrl23/Ctrl28 presence bits */
    /* Query5[0] = 0x07 (3 control bytes: size, reg10, reg20) -> wait: Query5[0] is size minus 1,
       Query5[1..4] are bitmasks for ctrl regs 0..31!
       ctrl8 -> byte index 2, bit 0; ctrl23 -> byte index 3, bit 7; ctrl28 -> byte index 4, bit 4. */
    UINT8 q5[5] = { 0x04, (1u << 0), (1u << 0), (1u << 7), (1u << 4) };
    RMI4_F12_CONFIG cfg;
    memset(&cfg, 0, sizeof(cfg));
    Rmi4ParseF12Query5(q5, &cfg);
    /* bits set in bytes 1..4 before target:
       bit 0 (ctrl0)=1 before bit 8 (ctrl8) -> Ctrl8Offset = 1
       bit 0,8 -> 2 before bit 23 (ctrl23) -> Ctrl23Offset = 2
       bit 0,8,23 -> 3 before bit 28 (ctrl28) -> Ctrl28Offset = 3 */
    assert(cfg.Ctrl8Offset == 1);
    assert(cfg.Ctrl23Offset == 2);
    assert(cfg.Ctrl28Offset == 3);

    /* Query5[0] == 2 must ignore Query5[3..4] (which belong to Query6) */
    UINT8 q5_short[5] = { 0x02, (1u << 0), (1u << 0) | (1u << 7), 0xFF, 0xFF };
    memset(&cfg, 0, sizeof(cfg));
    Rmi4ParseF12Query5(q5_short, &cfg);
    assert(cfg.Ctrl8Offset == 1);
    assert(cfg.Ctrl23Offset == 3);
    assert(cfg.Ctrl28Offset == 3);

    assert(Rmi4ComputeF12FingerStride(RMI4_F12_RPT_MIN_XY) == 5);
    assert(Rmi4ComputeF12FingerStride(RMI4_F12_RPT_MIN_XY | RMI4_F12_RPT_Z | RMI4_F12_RPT_WX | RMI4_F12_RPT_WY) == 8);

    /* Two fingers: Finger 0 (type=1, X=0x0210=528, Y=0x03E8=1000) and Finger 1 (type=1, X=100, Y=200) */
    UINT8 pkt[2 * 8];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x01; /* finger 0 present */
    pkt[1] = 0x10; pkt[2] = 0x02;
    pkt[3] = 0xE8; pkt[4] = 0x03;
    pkt[8] = 0x06; /* finger 1 gloved/active (non-zero type) */
    pkt[9] = 100; pkt[10] = 0;
    pkt[11] = 200; pkt[12] = 0;

    RMI4_TOUCH_SAMPLE sample;
    Rmi4ParseF12FingerPacket(pkt, 2, 8, RMI4_F12_RPT_MIN_XY | RMI4_F12_RPT_Z | RMI4_F12_RPT_WX | RMI4_F12_RPT_WY, &sample);
    assert(sample.Touching == TRUE);
    assert(sample.X == 528);
    assert(sample.Y == 1000);
    assert(sample.TouchCount == 2);

    /* Empty F12 packet -> Touching == FALSE */
    memset(pkt, 0, sizeof(pkt));
    Rmi4ParseF12FingerPacket(pkt, 2, 8, RMI4_F12_RPT_MIN_XY, &sample);
    assert(sample.Touching == FALSE);
    assert(sample.TouchCount == 0);

    /* F11 fallback test: 2 fingers -> 1 status byte + 2*5 finger bytes */
    UINT8 f11[1 + 10];
    memset(f11, 0, sizeof(f11));
    f11[0] = 0x05; /* finger 0 = 01b, finger 1 = 01b */
    f11[1] = 0x40; f11[2] = 0x20; f11[3] = 0x00; /* X=0x400=1024, Y=0x200=512 */
    Rmi4ParseF11FingerData(f11, sizeof(f11), 2, &sample);
    assert(sample.Touching == TRUE);
    assert(sample.TouchCount == 2);
    assert(sample.X == 1024);
    assert(sample.Y == 512);
}

static void test_rotation_and_vk_bounds(void) {
    UINT64 ox, oy, mx, my;
    /* Native 1080x1920 panel rotated 270 -> landscape 1920x1080 */
    RgVitaScaleAndRotateTouch(0, 0, 1080, 1920, 1080, 1920, 270, &ox, &oy, &mx, &my);
    assert(mx == 1920 && my == 1080);
    assert(ox == 1919 && oy == 0);
    assert(ox < mx && oy < my);

    RgVitaScaleAndRotateTouch(1080, 1920, 1080, 1920, 1080, 1920, 270, &ox, &oy, &mx, &my);
    assert(ox < mx && oy < my);
    assert(ox == 0 && oy == 1079);

    /* Overshoot coordinates must still stay strictly < MaxX / MaxY for VirtualKeyboardDxe */
    RgVitaScaleAndRotateTouch(2500, 3500, 1080, 1920, 1080, 1920, 0, &ox, &oy, &mx, &my);
    assert(mx == 1080 && my == 1920);
    assert(ox < mx && oy < my);

    RgVitaScaleAndRotateTouch(0, 0, 1080, 1920, 1080, 1920, 90, &ox, &oy, &mx, &my);
    assert(mx == 1920 && my == 1080);
    assert(ox == 0 && oy == 1079);

    RgVitaScaleAndRotateTouch(0, 0, 1080, 1920, 1080, 1920, 180, &ox, &oy, &mx, &my);
    assert(mx == 1080 && my == 1920);
    assert(ox == 1079 && oy == 1919);

    /* VirtualKeyboardDxe visual corner detection + 800x600 hitbox remapping */
    UINT64 vkx, vky;
    assert(RgVitaDetectVkCorner(10, 10, 1920, 1080) == 1);
    assert(RgVitaDetectVkCorner(10, 1060, 1920, 1080) == 2);
    assert(RgVitaDetectVkCorner(1900, 10, 1920, 1080) == 3);
    assert(RgVitaDetectVkCorner(1900, 1060, 1920, 1080) == 4);
    assert(RgVitaDetectVkCorner(770, 585, 1920, 1080) == 0);

    RgVitaMapVkCornerTarget(4, 1920, 1080, &vkx, &vky);
    assert(vkx == 770 && vky == 585);
    RgVitaMapVkCornerTarget(4, 1080, 1920, &vkx, &vky);
    assert(vkx == 770 && vky == 585);

    /* Toggle state and FullBottom key rect (DestX=(1920-550)/2=685, DestY=1080-200=880) */
    RGVITA_VK_MODE vkmode = RgVitaToggleVkMode(RGVITA_VK_MODE_NONE, 4);
    assert(vkmode == RGVITA_VK_MODE_FULL_BOTTOM);
    BOOLEAN is_hide = FALSE;
    assert(RgVitaPointInVkBody(vkmode, 710, 900, 1920, 1080, &is_hide) == TRUE && is_hide == FALSE);
    assert(RgVitaPointInVkBody(vkmode, 685 + 500, 880 + 120, 1920, 1080, &is_hide) == TRUE && is_hide == TRUE);
    assert(RgVitaPointInVkBody(vkmode, 685 + 20, 880 + 170, 1920, 1080, &is_hide) == TRUE && is_hide == TRUE);
    assert(RgVitaPointInVkBody(vkmode, 300, 300, 1920, 1080, &is_hide) == FALSE);
    assert(RgVitaToggleVkMode(vkmode, 4) == RGVITA_VK_MODE_NONE);

    /* At 960x540 (2x UI scale), bottom corners map cleanly to top-layout toggles
       because VirtualKeyboardDxe's 570..600 corner hitboxes exceed 540 px. */
    assert(RgVitaDetectVkCorner(10, 520, 960, 540) == 1);
    assert(RgVitaDetectVkCorner(950, 520, 960, 540) == 3);
    RgVitaMapVkCornerTarget(2, 960, 540, &vkx, &vky);
    assert(vkx == 15 && vky == 15);
    RgVitaMapVkCornerTarget(4, 960, 540, &vkx, &vky);
    assert(vkx == 770 && vky == 15);
}

static void test_gamepad_core(const char *ini_data, size_t ini_len) {
    RGVITA_GAMEPAD_CONFIG cfg;
    RGVITA_GAMEPAD_STATE st;
    RGVITA_TICK_OUTPUT out;

    RgVitaGamepadInitDefaults(&cfg);
    RgVitaGamepadResetState(&cfg, &st);
    assert(st.CursorMode == FALSE);

    /* Press A -> immediate '\r', no repeat while held */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_A, &out);
    assert(out.KeyCount == 1 && out.Keys[0].UnicodeChar == '\r');
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_A, &out);
    assert(out.KeyCount == 0);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);

    /* Press Y -> 'y' (confirm Y/N dialogs); press R2 -> F10 (Save Changes) */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_Y, &out);
    assert(out.KeyCount == 1 && out.Keys[0].UnicodeChar == 'y');
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_R2, &out);
    assert(out.KeyCount == 1 && out.Keys[0].ScanCode == 0x0014);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);

    /* D-Pad Down repeat delay = 20 ticks, rate = 3 ticks */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_DPAD_DOWN, &out);
    assert(out.KeyCount == 1 && out.Keys[0].ScanCode == 0x0002);
    for (int t = 1; t < 20; t++) {
        RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_DPAD_DOWN, &out);
        assert(out.KeyCount == 0);
    }
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_DPAD_DOWN, &out);
    assert(out.KeyCount == 1 && out.Keys[0].ScanCode == 0x0002);

    /* Power button -> Enter ('\r'), no repeat while held */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_POWER, &out);
    assert(out.KeyCount == 1 && out.Keys[0].UnicodeChar == '\r');
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_POWER, &out);
    assert(out.KeyCount == 0);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);

    /* Simultaneous VolUp + VolDown ("both button") -> F10 (0x0014), no PageUp/PageDown */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_UP | RGVITA_BTN_VOL_DOWN, &out);
    assert(out.KeyCount == 1 && out.Keys[0].ScanCode == 0x0014);
    /* Staggered release keeping VolDown held must NOT emit stray PageDown */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_DOWN, &out);
    assert(out.KeyCount == 0);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);
    assert(out.KeyCount == 0);

    /* Staggered VolUp then VolDown within chord window (20 ms apart) -> F10 only */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_UP, &out);
    assert(out.KeyCount == 0);
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_UP | RGVITA_BTN_VOL_DOWN, &out);
    assert(out.KeyCount == 1 && out.Keys[0].ScanCode == 0x0014);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);

    /* Quick 1-tick single VolUp tap flushes PageUp (0x0009) on release */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_UP, &out);
    assert(out.KeyCount == 0);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);
    assert(out.KeyCount == 1 && out.Keys[0].ScanCode == 0x0009);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);

    /* Held single VolDown commits after wait window (2 ticks) and auto-repeats */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_DOWN, &out);
    assert(out.KeyCount == 0);
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_DOWN, &out);
    assert(out.KeyCount == 0);
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_DOWN, &out);
    assert(out.KeyCount == 1 && out.Keys[0].ScanCode == 0x000A);
    for (int t = 1; t < 20; t++) {
        RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_DOWN, &out);
        assert(out.KeyCount == 0);
    }
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_VOL_DOWN, &out);
    assert(out.KeyCount == 1 && out.Keys[0].ScanCode == 0x000A);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);

    /* Toggle to mouse cursor mode via PLAY (ADC button) */
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_PLAY, &out);
    assert(out.ModeToggled == TRUE && out.CursorModeActive == TRUE);
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_PLAY, &out);
    assert(out.ModeToggled == FALSE);

    /* D-Pad Right + A click in cursor mode */
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_DPAD_RIGHT | RGVITA_BTN_A, &out);
    assert(out.PointerUpdated == TRUE);
    assert(out.PointerDeltaX > 0 && out.PointerDeltaY == 0);
    assert(out.LeftButton == TRUE && out.RightButton == FALSE);

    /* Parse shipped config.ini */
    RgVitaGamepadInitDefaults(&cfg);
    RgVitaGamepadParseConfigIni(ini_data, ini_len, &cfg);
    assert(cfg.CursorMaxSpeed == 16);
    assert(cfg.KeyModeMap[RGVITA_BTN_IDX_Y].UnicodeChar == 'y');
    assert(cfg.KeyModeMap[RGVITA_BTN_IDX_R2].ScanCode == 0x0014);
    assert(cfg.KeyModeMap[RGVITA_BTN_IDX_POWER].UnicodeChar == '\r');
    assert(cfg.KeyModeMap[RGVITA_BTN_IDX_VOL_BOTH].ScanCode == 0x0014);

    /* CursorEnabled=FALSE suppresses cursor toggle even when DefaultMode=Cursor */
    cfg.CursorEnabled = FALSE;
    RgVitaGamepadResetState(&cfg, &st);
    assert(st.CursorMode == FALSE);
    RgVitaGamepadStepTick(&cfg, &st, RGVITA_BTN_PLAY, &out);
    assert(out.ModeToggled == FALSE && st.CursorMode == FALSE);
    RgVitaGamepadStepTick(&cfg, &st, 0, &out);

    /* Override INI values dynamically */
    const char *custom_ini =
        "[General]\nDefaultMode=Cursor\nCursorSpeed=24\n"
        "[KeyMapping]\nButtonA=Space\nButtonHome=F5\nButtonPower=Escape\nVolumeBoth=F5\n"
        "[MouseMapping]\nButtonB=MouseLeft\n";
    RgVitaGamepadParseConfigIni(custom_ini, strlen(custom_ini), &cfg);
    assert(cfg.DefaultCursorMode == TRUE);
    assert(cfg.CursorMaxSpeed == 24);
    assert(cfg.KeyModeMap[RGVITA_BTN_IDX_A].UnicodeChar == ' ');
    assert(cfg.KeyModeMap[RGVITA_BTN_IDX_HOME].ScanCode == 0x000F);
    assert(cfg.KeyModeMap[RGVITA_BTN_IDX_POWER].ScanCode == 0x0017);
    assert(cfg.KeyModeMap[RGVITA_BTN_IDX_VOL_BOTH].ScanCode == 0x000F);
    assert(cfg.CursorModeMap[RGVITA_BTN_IDX_B].Type == RGVITA_ACT_MOUSE_LEFT);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *f = fopen(argv[1], "rb");
    assert(f != NULL);
    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);

    test_rmi4_parse();
    test_rotation_and_vk_bounds();
    test_gamepad_core(buf, n);
    printf("ALL RGVITAPRO INPUT CORE HOST TESTS PASSED\n");
    return 0;
}
'''

class TestRgVitaProInputCore(unittest.TestCase):
    def test_host_c_harness(self):
        with tempfile.TemporaryDirectory() as tmp:
            harness = os.path.join(tmp, "test_main.c")
            exe = os.path.join(tmp, "test_main")
            with open(harness, "w", encoding="utf-8") as f:
                f.write(HOST_HARNESS_C)
            cmd = [
                "gcc",
                "-std=gnu11",
                "-DRGVITA_HOST_TEST",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I", os.path.dirname(RMI4_C),
                "-I", os.path.dirname(GAMEPAD_C),
                harness,
                RMI4_C,
                GAMEPAD_C,
                "-o", exe,
            ]
            subprocess.check_call(cmd)
            out = subprocess.check_output([exe, DEFAULT_INI], text=True)
            self.assertIn("ALL RGVITAPRO INPUT CORE HOST TESTS PASSED", out)

if __name__ == "__main__":
    unittest.main()
