/** @file
 *
 *  [DSDT] Battery fuel gauge (CW221X @ 0x64) and charger (SGM41542 @ 0x3B)
 *  on I2C6 exposed as ACPI AC Adapter (ACPI0003) and Control Method Battery
 *  (PNP0C0A) via GenericSerialBus for Anbernic RG Vita Pro.
 *
 *  Copyright (c) 2026, Anbernic RG Vita Pro EDK2 Port
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

Scope (I2C6) {
  Name (I6AV, Zero)

  Method (_REG, 2, Serialized) {
    If (LEqual (Arg0, 9)) {
      Store (Arg1, I6AV)
    }
  }

  OperationRegion (CWRG, GenericSerialBus, 0x00, 0x10)
  Field (CWRG, BufferAcc, NoLock, Preserve) {
    Connection (I2cSerialBusV2 (0x0064, ControllerInitiated, 100000,
                    AddressingMode7Bit, "\\_SB.I2C6",
                    0x00, ResourceConsumer, , Exclusive,)),
    AccessAs (BufferAcc, AttribByte),
    Offset (0x00),
    CWID, 8,
    Offset (0x02),
    CWVH, 8,
    CWVL, 8,
    CWSI, 8,
    CWSD, 8,
    CWTM, 8
  }

  OperationRegion (SGRG, GenericSerialBus, 0x00, 0x10)
  Field (SGRG, BufferAcc, NoLock, Preserve) {
    Connection (I2cSerialBusV2 (0x003B, ControllerInitiated, 100000,
                    AddressingMode7Bit, "\\_SB.I2C6",
                    0x00, ResourceConsumer, , Exclusive,)),
    AccessAs (BufferAcc, AttribByte),
    Offset (0x08),
    SG08, 8,
    Offset (0x0A),
    SG0A, 8
  }

  //
  // GenericSerialBus BufferAcc read helper: Buffer[0] = Status, Buffer[2] = Byte.
  // Returns 0..255 on success, Ones (0xFFFFFFFF) if the buffer is invalid/failed.
  //
  Method (UNPK, 1, NotSerialized) {
    If (LNotEqual (ObjectType (Arg0), 3)) {
      Return (Ones)
    }
    If (LLess (SizeOf (Arg0), 3)) {
      Return (Ones)
    }
    If (LNotEqual (DerefOf (Index (Arg0, 0)), 0)) {
      Return (Ones)
    }
    Return (DerefOf (Index (Arg0, 2)))
  }
}

Device (ADP0) {
  Name (_HID, "ACPI0003")
  Name (_UID, 0)
  Name (_PCL, Package () { \_SB.BAT0 })
  Name (LPWR, Zero)

  Method (_STA) { Return (0x0F) }

  Method (_PSR, 0, Serialized) {
    If (LNot (\_SB.I2C6.I6AV)) {
      Return (LPWR)
    }

    Store (\_SB.I2C6.UNPK (\_SB.I2C6.SG0A), Local0)
    If (LLess (Local0, 256)) {
      Store (And (ShiftRight (Local0, 7), 1), LPWR)
    }
    Return (LPWR)
  }
}

Device (BAT0) {
  Name (_HID, "PNP0C0A")
  Name (_UID, 0)
  Name (_PCL, Package () { \_SB })
  Name (LBST, Package (4) { 0x01, 0xFFFFFFFF, 2500, 3800 })

  Method (_STA) { Return (0x1F) }

  Method (_BIF, 0, NotSerialized) {
    Return (Package (13) {
      1,              // Power Unit: mAh / mA
      5000,           // Design Capacity (mAh from DTS simple-battery)
      5000,           // Last Full Charge Capacity (mAh)
      1,              // Battery Technology: Secondary (rechargeable)
      3800,           // Design Voltage (mV)
      500,            // Design Capacity of Warning (10%)
      200,            // Design Capacity of Low (4%)
      50,             // Battery Capacity Granularity 1
      50,             // Battery Capacity Granularity 2
      "RGVITA-BAT",   // Model Number
      "0001",         // Serial Number
      "LiPo",         // Battery Type
      "Anbernic"      // OEM Information
    })
  }

  Method (_BST, 0, Serialized) {
    If (LNot (\_SB.I2C6.I6AV)) {
      Return (LBST)
    }

    Store (\_SB.I2C6.UNPK (\_SB.I2C6.SG0A), Local0) // REG0A: bit7 = VBUS_GD
    Store (\_SB.I2C6.UNPK (\_SB.I2C6.SG08), Local1) // REG08: [4:3] = CHRG_STAT
    Store (\_SB.I2C6.UNPK (\_SB.I2C6.CWVH), Local2) // VCELL_H[5:0]
    Store (\_SB.I2C6.UNPK (\_SB.I2C6.CWVL), Local3) // VCELL_L[7:0]
    Store (\_SB.I2C6.UNPK (\_SB.I2C6.CWSI), Local4) // SOC_INT (0..100%)
    Store (\_SB.I2C6.UNPK (\_SB.I2C6.CWSD), Local5) // SOC_DEC (1/256 %)

    //
    // Remaining capacity in mAh: ((SOC_INT * 256 + SOC_DEC) * 5000) / 25600
    // = ((SOC_INT * 256 + SOC_DEC) * 125) / 640
    //
    If (LAnd (LLess (Local4, 101), LLess (Local5, 256))) {
      Store (Add (ShiftLeft (Local4, 8), Local5), Local6)
      Divide (Multiply (Local6, 125), 640, , Local7)
      If (LGreater (Local7, 5000)) {
        Store (5000, Local7)
      }
      Store (Local7, Index (LBST, 2))
    }

    //
    // Battery voltage in mV: 14-bit VCELL * 312.5 uV = (VCELL * 5) / 16 mV
    //
    If (LAnd (LLess (Local2, 256), LLess (Local3, 256))) {
      Store (Or (ShiftLeft (And (Local2, 0x3F), 8), Local3), Local6)
      Divide (Multiply (Local6, 5), 16, , Local7)
      If (LAnd (LGreater (Local7, 2400), LLess (Local7, 4600))) {
        Store (Local7, Index (LBST, 3))
      }
    }

    //
    // Battery state bits: bit0 Discharging, bit1 Charging, bit2 Critical
    //
    Store (0x01, Local6)
    If (LAnd (LLess (Local0, 256), LLess (Local1, 256))) {
      If (And (ShiftRight (Local0, 7), 1)) {
        Store (And (ShiftRight (Local1, 3), 3), Local7)
        If (LOr (LEqual (Local7, 1), LEqual (Local7, 2))) {
          Store (0x02, Local6)
        } Else {
          Store (0x00, Local6)
        }
      }
    }
    If (LLess (Local4, 6)) {
      Or (Local6, 0x04, Local6)
    }
    Store (Local6, Index (LBST, 0))

    // Present rate: board shunt resistance is unspecified in DTS, report unknown.
    Store (0xFFFFFFFF, Index (LBST, 1))

    Return (LBST)
  }
}

ThermalZone (BATZ) {
  Name (_STR, Unicode ("Battery Temperature (CW221X)"))
  Name (_TZP, 300)    // 30 s backup poll (Windows clamps _TZP >= 30 s); _AEI/_EVT drives instant updates
  Name (LTMP, 2982)   // 25.0 C fallback until I2C6 opregion is ready
  Name (LPAC, 0xFF)   // last observed VBUS_GD (0/1), 0xFF = uninitialized
  Name (LCST, 0xFF)   // last observed CHRG_STAT (0..3), 0xFF = uninitialized

  Method (_CRT, 0, NotSerialized) {
    Return (3432)     // 70.0 C critical threshold
  }

  //
  // Read SGM41542 VBUS_GD (REG0A[7]) and CHRG_STAT (REG08[4:3]) and notify
  // ADP0/BAT0 immediately whenever AC presence or charging state changes.
  //
  Method (SYNC, 0, Serialized) {
    If (LNot (\_SB.I2C6.I6AV)) {
      Return (Zero)
    }

    Store (\_SB.I2C6.UNPK (\_SB.I2C6.SG0A), Local2)
    Store (\_SB.I2C6.UNPK (\_SB.I2C6.SG08), Local3)
    If (LAnd (LLess (Local2, 256), LLess (Local3, 256))) {
      Store (And (ShiftRight (Local2, 7), 1), Local4)
      Store (And (ShiftRight (Local3, 3), 3), Local5)
      If (LEqual (LPAC, 0xFF)) {
        Store (Local4, LPAC)
        Store (Local5, LCST)
        If (LNotEqual (Local4, \_SB.ADP0.LPWR)) {
          Notify (\_SB.ADP0, 0x80)
          Notify (\_SB.BAT0, 0x80)
        }
      } Else {
        Store (Zero, Local6)
        If (LNotEqual (Local4, LPAC)) {
          Store (Local4, LPAC)
          Or (Local6, 0x03, Local6)
        }
        If (LNotEqual (Local5, LCST)) {
          Store (Local5, LCST)
          Or (Local6, 0x02, Local6)
        }
        If (And (Local6, 0x01)) {
          Notify (\_SB.ADP0, 0x80)
        }
        If (And (Local6, 0x02)) {
          Notify (\_SB.BAT0, 0x80)
        }
      }
    }
    Return (Zero)
  }

  Method (_TMP, 0, Serialized) {
    If (LNot (\_SB.I2C6.I6AV)) {
      Return (LTMP)
    }

    // CW221X reg 0x06: T(C) = -40 + REG * 0.5 -> tenths Kelvin = REG * 5 + 2332
    Store (\_SB.I2C6.UNPK (\_SB.I2C6.CWTM), Local0)
    If (LLess (Local0, 256)) {
      Store (Add (Multiply (Local0, 5), 2332), Local1)
      If (LAnd (LGreater (Local1, 2232), LLess (Local1, 3632))) {
        Store (Local1, LTMP)
      }
    }

    SYNC ()
    Return (LTMP)
  }
}

//
// SGM41542 charger INT pin is open-drain active-low on GPIO0_PD2 (26 = 0x1A).
// rk3xgpio implements Edge/ActiveLow interrupts via GpioClx, so ACPI _EVT
// receives plug/unplug and charge-state transitions immediately instead of
// waiting for Windows' 30 s thermal-zone polling clamp.
//
Scope (GPI0) {
  Name (_AEI, ResourceTemplate () {
    GpioInt (Edge, ActiveLow, Exclusive, PullUp, 0,
             "\\_SB.GPI0", 0, ResourceConsumer, , ) { GPIO_PIN_PD2 }
  })

  Method (_EVT, 1, Serialized) {
    If (LEqual (Arg0, GPIO_PIN_PD2)) {
      Sleep (50)
      \_SB.BATZ.SYNC ()
      Sleep (150)
      \_SB.BATZ.SYNC ()
    }
  }
}
