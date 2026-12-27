/** @file
 *
 *  RK3576 "CPU Maximum Frequency" = Max: raise the two CPU rails on the
 *  RK806, then the two cluster clocks, to mainline's top operating points.
 *
 *  What is set, and where every number comes from
 *  ----------------------------------------------
 *
 *    cluster   rail                     RK806    rate       voltage
 *    A72 (B)   vdd_cpu_big_s0, BUCK1    0x1A     2208 MHz   925.0 mV
 *    A53 (L)   vdd_cpu_lit_s0, BUCK3    0x1C     2016 MHz   900.0 mV
 *
 *  - Rates and voltages: the last entries of cluster1_opp_table and
 *    cluster0_opp_table in mainline rk3576.dtsi (opp-microvolt
 *    <925000 925000 950000> and <900000 900000 950000>).  Never more.
 *  - Rails: dcdc-reg1 is vdd_cpu_big_s0 and dcdc-reg3 is vdd_cpu_lit_s0
 *    under pmic@23 on &i2c1, with regulator-min/max-microvolt 550000/950000,
 *    in all three boards' mainline device trees (rk3576-armsom-cm5.dtsi,
 *    rk3576-lckfb-tspi-3m.dts, rk3576-rock-4d.dts).
 *  - Registers: RK806_BUCK1_ON_VSEL 0x1A, RK806_BUCK3_ON_VSEL 0x1C,
 *    RK806_CHIP_NAME 0x5A, RK806_CHIP_VER 0x5B (include/linux/mfd/rk808.h).
 *    The selector is the whole byte, 500 mV + 6.25 mV per step up to 159
 *    (rk806_buck_voltage_ranges, vsel_mask 0xff, rk808-regulator.c), which
 *    is how mainline sets these rails (regulator_set_voltage_sel_regmap on
 *    the ON_VSEL register).  RK806_ID 0x8060 under RK8XX_ID_MSK 0xfff0 is
 *    the chip ID; the TaishanPi 3M's reads CHIP_NAME 0x80, VER 0x6A.
 *  - SoC variant: OTP byte 0x08 bits 4:0 (RK3576_OTP_SPECIFICATION_OFFSET in
 *    U-Boot's rk3576.c, specification-serial-number in the vendor DT), after
 *    the cpu-code at 0x02 reads 0x35 0x76.  The vendor kernel
 *    (rockchip_opp_select.c) gives 2016/2208 MHz only to the plain RK3576:
 *    RK3576S (0x13) stops at 1920/2112, RK3576J (0x0A) and RK3576M (0x0D)
 *    have their own lower tables, and mainline has no OPP for any of those
 *    rates.  So anything but a plain RK3576 stays at the default.
 *
 *  Order, and what is never written
 *  --------------------------------
 *  The cluster is already at the default rate (CpuPerf.c) when this runs.
 *  For each cluster: read the rail, raise it if it is below the target,
 *  read the selector back, wait out the ramp, and only then raise the
 *  clock.  Any failure leaves that cluster at the default rate, with its
 *  rail at or above what it was, which is the safe direction.  Nothing
 *  here lowers a voltage, so the "lower the clock before the voltage" half
 *  of the rule has no case to handle.  The only PMIC registers written are
 *  the two ON_VSEL selectors; the ramp configuration is not touched, so the
 *  wait assumes the slowest rate BUCKn_CONFIG[7:6] can select (6250 uV/us,
 *  rk806_ramp_delay_table_dcdc) plus a fixed margin.
 *
 *  The RK806 keeps its selectors across a SoC reset (seen on the TaishanPi
 *  3M for SLEEP_CONFIG0).  After a boot with Max, a warm restart into the
 *  default keeps the raised rails until the board is powered off; the log
 *  line "CpuMaxFreq: ... now" shows what they are on every boot.
 *
 *  PVTPLL
 *  ------
 *  TF-A runs both clusters from a PVTPLL (plat/rockchip/rk3576/scmi/
 *  rk3576_clk.c): a ring oscillator in the cluster's own supply whose
 *  output follows the voltage.  The SCMI rate only picks the ring length,
 *  and the A72 table uses the same length (5, 0) for 1608, 1800, 2016 and
 *  2112 MHz.  So the real frequency at a given setting is decided by the
 *  rail, and a rate read back over SCMI is TF-A's record of the request,
 *  not a measurement.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <IndustryStandard/SmBios.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/OtpLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/Rk3576TsadcLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/ArmScmiClock2Protocol.h>
#include <Protocol/I2cMaster.h>
#include <Protocol/RockchipI2cMasterProtocol.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/Smbios.h>

#include <ScmiDefinitions.h>
#include <VarStoreData.h>

#include "RK3576DxeFormSetGuid.h"
#include "CpuMaxFreq.h"

//
// RK806 (include/linux/mfd/rk808.h, drivers/regulator/rk808-regulator.c)
//
#define RK806_CHIP_NAME                0x5A
#define RK806_CHIP_VER                 0x5B
#define RK806_ID                       0x8060
#define RK8XX_ID_MSK                   0xFFF0
#define RK806_BUCK1_ON_VSEL            0x1A
#define RK806_BUCK3_ON_VSEL            0x1C
#define RK806_BUCK_UV_BASE             500000
#define RK806_BUCK_UV_STEP             6250
#define RK806_BUCK_SEL_LINEAR_MAX      159
#define RK806_BUCK_SLOWEST_RAMP_UV_US  6250

//
// regulator-min/max-microvolt of vdd_cpu_big_s0 and vdd_cpu_lit_s0.  A rail
// that reads outside this is not what the device tree describes, and is
// left alone.
//
#define CPU_RAIL_UV_MIN  550000
#define CPU_RAIL_UV_MAX  950000
#define CPU_OC_UV_MAX    1050000   // OC MAX ceiling (50 mV below RK3576 1.10 V datasheet abs max)

//
// Time added to the computed ramp before the clock goes up.  The RK806's
// own regulator-enable-ramp-delay is 400 us; this is more than twice that.
//
#define CPU_RAIL_SETTLE_US  1000
#define CPU_RAIL_STEP_WAIT_US  100
#define TSADC_CRU_EN_REG    (RK3576_TSADC_BASE + 0x01C)
#define TSADC_CPU_CHANNELS  (BIT1 | BIT2)   // sensor@1 bigcore (A72), sensor@2 litcore (A53)

//
// Direct PVTPLL registers (verified from binaries/bl31.elf and stock boot.dts)
//
#define RK3576_BIGCORE_PVTPLL_BASE  0x27258000UL
#define RK3576_LITCORE_PVTPLL_BASE  0x27260000UL
#define RK3576_PVTPLL_GCK_CFG       0x20
#define RK3576_PVTPLL_GCK_LEN       0x24
#define RK3576_PVTPLL_GCK_MISC      0x2C
#define RK3576_PVTPLL_LEN_MASK      0x1DFFU

//
// OTP (U-Boot arch/arm/mach-rockchip/rk3576/rk3576.c)
//
#define RK3576_OTP_CPU_CODE_OFFSET       0x02
#define RK3576_OTP_SPECIFICATION_OFFSET  0x08

typedef struct {
  CONST CHAR8    *Cluster;
  CONST CHAR8    *Rail;
  UINT8          VselReg;
  UINT32         ScmiClock;
  UINT64         MaxHz;
  UINT32         MaxUv;
  UINT32         OcUv;
  UINT32         OcExtremeUv;
  UINT32         OcMaxUv;
  UINTN          PvtpllBase;
  UINT32         PvtpllOcStartLen;      // quarter-stages: (length << 2) | length_frac
  UINT32         PvtpllOcTargetLen;      // OC+ quarter-stages
  UINT32         PvtpllOcMaxTargetLen;   // OC MAX quarter-stages
  UINT32         PvtpllOcMaxPlusLen;     // OC MAX+ quarter-stages (same 1050 mV rail)
} CPU_CLUSTER_MAX;

STATIC CONST CPU_CLUSTER_MAX  mClusters[] = {
  // A72: BL31 2208 MHz is 0x13; OC+ 0x12, OC MAX 0x11, OC MAX+ 0x10 (len=4 frac=0)
  { "A72 (ARMCLK_B)", "vdd_cpu_big_s0 (RK806 BUCK1)", RK806_BUCK1_ON_VSEL, SCMI_ARMCLK_B, 2208000000ULL, 925000, 925000, 1000000, 1050000, RK3576_BIGCORE_PVTPLL_BASE, (4U << 2) | 3U, (4U << 2) | 2U, (4U << 2) | 1U, (4U << 2) | 0U },
  // A53: BL31 2016 MHz is 0x18; OC+ 0x16 (2357), OC MAX 0x15 (2504), OC MAX+ 0x14 (2539)
  { "A53 (ARMCLK_L)", "vdd_cpu_lit_s0 (RK806 BUCK3)", RK806_BUCK3_ON_VSEL, SCMI_ARMCLK_L, 2016000000ULL, 900000, 925000, 1000000, 1050000, RK3576_LITCORE_PVTPLL_BASE, (6U << 2) | 0U, (5U << 2) | 2U, (5U << 2) | 1U, (5U << 2) | 0U },
};

//
// All targets must be exact selector values inside the rail's range.
//
STATIC_ASSERT ((925000 - RK806_BUCK_UV_BASE) % RK806_BUCK_UV_STEP == 0, "BUCK1 target not on a selector step");
STATIC_ASSERT ((900000 - RK806_BUCK_UV_BASE) % RK806_BUCK_UV_STEP == 0, "BUCK3 target not on a selector step");
STATIC_ASSERT ((1000000 - RK806_BUCK_UV_BASE) % RK806_BUCK_UV_STEP == 0, "CPU OC+ target not on a selector step");
STATIC_ASSERT ((1050000 - RK806_BUCK_UV_BASE) % RK806_BUCK_UV_STEP == 0, "CPU OC MAX target not on a selector step");
STATIC_ASSERT (925000 <= CPU_RAIL_UV_MAX, "CPU OC target above the rail maximum");
STATIC_ASSERT (900000 <= CPU_RAIL_UV_MAX, "BUCK3 target above the rail maximum");
STATIC_ASSERT (1000000 <= CPU_OC_UV_MAX, "CPU OC+ target above the OC rail maximum");
STATIC_ASSERT (1050000 <= CPU_OC_UV_MAX, "CPU OC MAX target above the OC rail maximum");

typedef struct {
  UINTN                OperationCount;
  EFI_I2C_OPERATION    Operation[2];
} RK806_I2C_REQUEST;

#define CPU_OC_REPORT_NAME       L"CpuOcReport"
#define CPU_OC_REPORT_SIGNATURE  SIGNATURE_32 ('C', 'P', 'O', 'C')
#define CPU_OC_REPORT_VERSION    1

#define CPU_OC_FLAG_PLAIN_RK3576  BIT0
#define CPU_OC_FLAG_TSHUT_ARMED   BIT1
#define CPU_OC_FLAG_A72_PVTPLL    BIT2
#define CPU_OC_FLAG_A53_PVTPLL    BIT3

#pragma pack(1)
typedef struct {
  UINT32    Signature;
  UINT8     Version;
  UINT8     Setting;
  UINT8     Flags;
  UINT8     Reserved;
  UINT32    A72Uv;
  UINT32    A53Uv;
  UINT32    A72PvtpllBefore;
  UINT32    A72PvtpllAfter;
  UINT32    A53PvtpllBefore;
  UINT32    A53PvtpllAfter;
  UINT32    ReportedMhz;
} CPU_OC_REPORT;
#pragma pack()

STATIC SCMI_CLOCK2_PROTOCOL   *mClock;
STATIC EFI_I2C_MASTER_PROTOCOL  *mI2c;
STATIC EFI_EVENT              mI2cNotifyEvent;
STATIC EFI_EVENT              mReadyToBootEvent;
STATIC VOID                   *mI2cRegistration;
STATIC CPU_OC_REPORT          mCpuOcReport;
STATIC UINT16                 mTargetSmbiosMhz;
STATIC UINT32                 mA53MhzStart;
STATIC UINT32                 mA53MhzAfterScmi;
STATIC UINT32                 mA53MhzAfterOcPlus;
STATIC UINT32                 mA53MhzReadyToBoot;
STATIC UINT32                 mA72RawBefore;
STATIC UINT32                 mA53RawBefore;
STATIC UINT16                 mSmbiosOldMax;
STATIC UINT16                 mSmbiosOldCur;
STATIC EFI_STATUS             mSmbiosRemoveStatus;
STATIC EFI_STATUS             mSmbiosAddStatus;
STATIC CHAR8                  mOcSkipReason[64];

STATIC UINT64                 mLastPmcr;
STATIC UINT64                 mLastPmC0;
STATIC UINT64                 mLastPmC1;
STATIC UINT64                 mLastCntDt;
STATIC UINT64                 mLastCntFreq;
STATIC UINT64                 mLastCurrentEl;
STATIC UINT64                 mLastMdcrEl2;

STATIC
UINT32
MeasureCpuMhz (
  VOID
  )
{
  UINT64  Pmcr;
  UINT64  CntEn;
  UINT64  Freq;
  UINT64  T0;
  UINT64  T1;
  UINT64  C0;
  UINT64  C1;
  UINT64  WaitTicks;

  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (mLastCurrentEl));
  if ((mLastCurrentEl & 0xC) == 0x8) {
    __asm__ volatile ("mrs %0, mdcr_el2" : "=r" (mLastMdcrEl2));
  }

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (Freq));
  mLastCntFreq = Freq;
  if (Freq == 0) {
    return 0;
  }

  __asm__ volatile ("mrs %0, pmcr_el0" : "=r" (Pmcr));
  __asm__ volatile ("mrs %0, pmcntenset_el0" : "=r" (CntEn));
  __asm__ volatile ("msr pmcr_el0, %0" :: "r" ((Pmcr & ~((UINT64)BIT5 | (UINT64)BIT3 | (UINT64)BIT1)) | (UINT64)BIT6 | (UINT64)BIT2 | (UINT64)BIT0));
  __asm__ volatile ("msr pmcntenset_el0, %0" :: "r" ((UINT64)BIT31));
  __asm__ volatile ("isb");

  WaitTicks = Freq / 100;
  __asm__ volatile ("mrs %0, cntpct_el0" : "=r" (T0));
  __asm__ volatile ("mrs %0, pmccntr_el0" : "=r" (C0));
  do {
    __asm__ volatile ("mrs %0, cntpct_el0" : "=r" (T1));
  } while ((T1 - T0) < WaitTicks);
  __asm__ volatile ("isb");
  __asm__ volatile ("mrs %0, pmccntr_el0" : "=r" (C1));
  __asm__ volatile ("mrs %0, pmcr_el0" : "=r" (mLastPmcr));

  __asm__ volatile ("msr pmcntenclr_el0, %0" :: "r" ((~CntEn) & (UINT64)BIT31));
  __asm__ volatile ("msr pmcr_el0, %0" :: "r" (Pmcr & ~((UINT64)BIT1 | (UINT64)BIT2)));
  __asm__ volatile ("isb");

  mLastPmC0  = C0;
  mLastPmC1  = C1;
  mLastCntDt = T1 - T0;

  if ((T1 <= T0) || (C1 <= C0)) {
    return 0;
  }

  return (UINT32)DivU64x64Remainder (
                   MultU64x64 (C1 - C0, Freq),
                   MultU64x64 (T1 - T0, 1000000ULL),
                   NULL
                   );
}

STATIC
VOID
WriteOcStatusToEsp (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *EfiDir;
  EFI_FILE_PROTOCOL                *File;
  CHAR8                            Buf[1024];
  UINTN                            Len;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return;
  }

  Len = AsciiSPrint (
          Buf,
          sizeof (Buf),
          "Setting=%u\r\n"
          "Flags=0x%02x (Plain=%u Tsh=%u A72Pvt=%u A53Pvt=%u)\r\n"
          "SkipReason=%a\r\n"
          "A72_Uv=%u A53_Uv=%u\r\n"
          "A72_PvtpllRawBefore=0x%08x Before=0x%04x After=0x%04x Now=0x%08x Cfg=0x%08x Misc=0x%08x\r\n"
          "A53_PvtpllRawBefore=0x%08x Before=0x%04x After=0x%04x Now=0x%08x Cfg=0x%08x Misc=0x%08x\r\n"
          "A72_CRU_304=0x%08x A72_CRU_308=0x%08x\r\n"
          "A53_CRU_300=0x%08x A53_CRU_304=0x%08x\r\n"
          "GPU_PvtpllLen=0x%08x GPU_Cfg=0x%08x GPU_ClkSel165=0x%08x\r\n"
          "A53_MeasuredMhz start=%u afterScmi=%u afterOcPlus=%u readyToBoot=%u\r\n"
          "PMU pmcr=0x%lx c0=0x%lx c1=0x%lx dt=%lu frq=%lu el=0x%lx mdcr2=0x%lx TSADC_CRU_EN=0x%08x\r\n"
          "SMBIOS target=%u oldMax=%u oldCur=%u rm=%r add=%r reported=%u\r\n",
          mCpuOcReport.Setting,
          mCpuOcReport.Flags,
          (mCpuOcReport.Flags & CPU_OC_FLAG_PLAIN_RK3576) ? 1 : 0,
          (mCpuOcReport.Flags & CPU_OC_FLAG_TSHUT_ARMED) ? 1 : 0,
          (mCpuOcReport.Flags & CPU_OC_FLAG_A72_PVTPLL) ? 1 : 0,
          (mCpuOcReport.Flags & CPU_OC_FLAG_A53_PVTPLL) ? 1 : 0,
          mOcSkipReason,
          mCpuOcReport.A72Uv,
          mCpuOcReport.A53Uv,
          mA72RawBefore,
          mCpuOcReport.A72PvtpllBefore,
          mCpuOcReport.A72PvtpllAfter,
          MmioRead32 (RK3576_BIGCORE_PVTPLL_BASE + RK3576_PVTPLL_GCK_LEN),
          MmioRead32 (RK3576_BIGCORE_PVTPLL_BASE + RK3576_PVTPLL_GCK_CFG),
          MmioRead32 (RK3576_BIGCORE_PVTPLL_BASE + RK3576_PVTPLL_GCK_MISC),
          mA53RawBefore,
          mCpuOcReport.A53PvtpllBefore,
          mCpuOcReport.A53PvtpllAfter,
          MmioRead32 (RK3576_LITCORE_PVTPLL_BASE + RK3576_PVTPLL_GCK_LEN),
          MmioRead32 (RK3576_LITCORE_PVTPLL_BASE + RK3576_PVTPLL_GCK_CFG),
          MmioRead32 (RK3576_LITCORE_PVTPLL_BASE + RK3576_PVTPLL_GCK_MISC),
          MmioRead32 (0x27238304UL),
          MmioRead32 (0x27238308UL),
          MmioRead32 (0x27240300UL),
          MmioRead32 (0x27240304UL),
          MmioRead32 (0x27268024UL),
          MmioRead32 (0x27268020UL),
          MmioRead32 (0x27200594UL),
          mA53MhzStart,
          mA53MhzAfterScmi,
          mA53MhzAfterOcPlus,
          mA53MhzReadyToBoot,
          mLastPmcr,
          mLastPmC0,
          mLastPmC1,
          mLastCntDt,
          mLastCntFreq,
          mLastCurrentEl,
          mLastMdcrEl2,
          MmioRead32 (TSADC_CRU_EN_REG),
          mTargetSmbiosMhz,
          mSmbiosOldMax,
          mSmbiosOldCur,
          mSmbiosRemoveStatus,
          mSmbiosAddStatus,
          mCpuOcReport.ReportedMhz
          );

  for (Index = 0; Index < Count; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Root   = NULL;
    Status = Fs->OpenVolume (Fs, &Root);
    if (EFI_ERROR (Status) || (Root == NULL)) {
      continue;
    }

    EfiDir = NULL;
    Status = Root->Open (Root, &EfiDir, L"\\EFI", EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR (Status) || (EfiDir == NULL)) {
      Root->Close (Root);
      continue;
    }
    EfiDir->Close (EfiDir);

    File   = NULL;
    Status = Root->Open (Root, &File, L"\\OC_STATUS.TXT", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
    if (!EFI_ERROR (Status) && (File != NULL)) {
      UINTN  WriteLen = Len;
      File->Write (File, &WriteLen, Buf);
      File->Flush (File);
      File->Close (File);
      Root->Close (Root);
      break;
    }

    Root->Close (Root);
  }

  FreePool (Handles);
}

STATIC
EFI_STATUS
Rk806Read (
  IN  UINT8  Reg,
  OUT UINT8  *Value
  )
{
  RK806_I2C_REQUEST  Request;

  Request.OperationCount             = 2;
  Request.Operation[0].Flags         = 0;
  Request.Operation[0].LengthInBytes = 1;
  Request.Operation[0].Buffer        = &Reg;
  Request.Operation[1].Flags         = I2C_FLAG_READ;
  Request.Operation[1].LengthInBytes = 1;
  Request.Operation[1].Buffer        = Value;

  return mI2c->StartRequest (
                 mI2c,
                 FixedPcdGet8 (PcdRk806I2cAddress),
                 (EFI_I2C_REQUEST_PACKET *)&Request,
                 NULL,
                 NULL
                 );
}

STATIC
EFI_STATUS
Rk806Write (
  IN UINT8  Reg,
  IN UINT8  Value
  )
{
  RK806_I2C_REQUEST  Request;
  UINT8              Buffer[2];

  Buffer[0]                          = Reg;
  Buffer[1]                          = Value;
  Request.OperationCount             = 1;
  Request.Operation[0].Flags         = 0;
  Request.Operation[0].LengthInBytes = sizeof (Buffer);
  Request.Operation[0].Buffer        = Buffer;

  return mI2c->StartRequest (
                 mI2c,
                 FixedPcdGet8 (PcdRk806I2cAddress),
                 (EFI_I2C_REQUEST_PACKET *)&Request,
                 NULL,
                 NULL
                 );
}

STATIC
UINT32
VselToUv (
  IN UINT8  Vsel
  )
{
  return RK806_BUCK_UV_BASE + (UINT32)Vsel * RK806_BUCK_UV_STEP;
}

/**
  Read a CPU rail.  Fails for a selector outside the 6.25 mV range or a
  voltage outside the rail's device tree limits.
**/
STATIC
EFI_STATUS
ReadRail (
  IN  CONST CPU_CLUSTER_MAX  *Cluster,
  OUT UINT8                  *Vsel
  )
{
  EFI_STATUS  Status;
  UINT32      MaxUv;

  Status = Rk806Read (Cluster->VselReg, Vsel);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: %a: read 0x%02x failed: %r\n", Cluster->Rail, Cluster->VselReg, Status));
    return Status;
  }

  if (*Vsel > RK806_BUCK_SEL_LINEAR_MAX) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: %a: selector 0x%02x is above 1.5 V, not a CPU rail\n", Cluster->Rail, *Vsel));
    return EFI_DEVICE_ERROR;
  }

  MaxUv = FixedPcdGetBool (PcdCpuOcSupported) ? CPU_OC_UV_MAX : CPU_RAIL_UV_MAX;
  if ((VselToUv (*Vsel) < CPU_RAIL_UV_MIN) || (VselToUv (*Vsel) > MaxUv)) {
    DEBUG ((
      DEBUG_ERROR,
      "CpuMaxFreq: %a: %u uV is outside %u..%u uV\n",
      Cluster->Rail,
      VselToUv (*Vsel),
      CPU_RAIL_UV_MIN,
      MaxUv
      ));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
BOOLEAN
CpuTshutArmed (
  VOID
  )
{
  UINT32  CruEn;

  if (!FixedPcdGetBool (PcdTsadcEnable) || !FixedPcdGetBool (PcdTsadcTshutEnable) ||
      !Rk3576TsadcIsRunning ())
  {
    return FALSE;
  }

  CruEn = MmioRead32 (TSADC_CRU_EN_REG);
  return (CruEn & TSADC_CPU_CHANNELS) == TSADC_CPU_CHANNELS;
}

/**
  Bring a rail up to TargetUv one 6.25 mV step at a time, reading each step
  back.  Never lowers it and never goes above CPU_RAIL_UV_MAX.
**/
STATIC
EFI_STATUS
RaiseRail (
  IN CONST CPU_CLUSTER_MAX  *Cluster,
  IN UINT32                 TargetUv
  )
{
  EFI_STATUS  Status;
  UINT8       Before;
  UINT8       Target;
  UINT8       Vsel;
  UINT8       After;

  UINT32      MaxUv;

  MaxUv = FixedPcdGetBool (PcdCpuOcSupported) ? CPU_OC_UV_MAX : CPU_RAIL_UV_MAX;
  if (TargetUv > MaxUv) {
    return EFI_INVALID_PARAMETER;
  }

  After  = 0;
  Status = ReadRail (Cluster, &Before);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Target = (UINT8)((TargetUv - RK806_BUCK_UV_BASE) / RK806_BUCK_UV_STEP);
  if (Before >= Target) {
    DEBUG ((
      DEBUG_ERROR,
      "CpuMaxFreq: %a: already %u uV, at or above %u uV, not written\n",
      Cluster->Rail,
      VselToUv (Before),
      TargetUv
      ));
    return EFI_SUCCESS;
  }

  for (Vsel = Before + 1; Vsel <= Target; Vsel++) {
    Status = Rk806Write (Cluster->VselReg, Vsel);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "CpuMaxFreq: %a: write 0x%02x failed: %r; putting 0x%02x back\n", Cluster->Rail, Vsel, Status, Before));
      Rk806Write (Cluster->VselReg, Before);
      return Status;
    }

    Status = Rk806Read (Cluster->VselReg, &After);
    if (EFI_ERROR (Status) || (After != Vsel)) {
      DEBUG ((
        DEBUG_ERROR,
        "CpuMaxFreq: %a: wrote 0x%02x, read back 0x%02x (%r); putting 0x%02x back\n",
        Cluster->Rail,
        Vsel,
        After,
        Status,
        Before
        ));
      Rk806Write (Cluster->VselReg, Before);
      return EFI_DEVICE_ERROR;
    }

    MicroSecondDelay (CPU_RAIL_STEP_WAIT_US);
  }

  MicroSecondDelay (CPU_RAIL_SETTLE_US);

  DEBUG ((
    DEBUG_ERROR,
    "CpuMaxFreq: %a: %u uV -> %u uV (selector 0x%02x -> 0x%02x)\n",
    Cluster->Rail,
    VselToUv (Before),
    TargetUv,
    Before,
    Target
    ));
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
RaiseClock (
  IN CONST CPU_CLUSTER_MAX  *Cluster
  )
{
  EFI_STATUS  Status;
  UINT64      Rate;

  Status = mClock->RateSet (mClock, Cluster->ScmiClock, Cluster->MaxHz);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: %a: RateSet %lu Hz failed: %r\n", Cluster->Cluster, Cluster->MaxHz, Status));
    return Status;
  }

  Rate   = 0;
  Status = mClock->RateGet (mClock, Cluster->ScmiClock, &Rate);
  DEBUG ((DEBUG_ERROR, "CpuMaxFreq: %a: now %lu Hz (%r)\n", Cluster->Cluster, Rate, Status));
  return EFI_SUCCESS;
}

STATIC
VOID
PublishCpuOcReport (
  VOID
  )
{
  EFI_STATUS  Status;

  Status = gRT->SetVariable (
                  CPU_OC_REPORT_NAME,
                  &gRK3576DxeFormSetGuid,
                  EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                  sizeof (mCpuOcReport),
                  &mCpuOcReport
                  );
  DEBUG ((DEBUG_ERROR, "CpuMaxFreq: %s flags=0x%02x reported=%u MHz (%r)\n", CPU_OC_REPORT_NAME, mCpuOcReport.Flags, mCpuOcReport.ReportedMhz, Status));
}

STATIC
UINTN
SmbiosRecordSize (
  IN EFI_SMBIOS_TABLE_HEADER  *Header
  )
{
  UINT8  *End;

  End = (UINT8 *)Header + Header->Length;
  while ((End[0] != 0) || (End[1] != 0)) {
    End++;
  }

  return (UINTN)(End - (UINT8 *)Header) + 2;
}

STATIC
VOID
UpdateSmbiosCpuSpeed (
  IN UINT16  SpeedMhz
  )
{
  EFI_STATUS               Status;
  EFI_SMBIOS_PROTOCOL      *Smbios;
  EFI_SMBIOS_HANDLE        Handle;
  EFI_SMBIOS_HANDLE        NewHandle;
  EFI_SMBIOS_TYPE          Type;
  EFI_SMBIOS_TABLE_HEADER  *Record;
  SMBIOS_TABLE_TYPE4       *Type4;
  UINTN                    Size;

  if (SpeedMhz == 0) {
    return;
  }

  Status = gBS->LocateProtocol (&gEfiSmbiosProtocolGuid, NULL, (VOID **)&Smbios);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: SMBIOS protocol unavailable: %r\n", Status));
    return;
  }

  Handle = SMBIOS_HANDLE_PI_RESERVED;
  Type   = EFI_SMBIOS_TYPE_PROCESSOR_INFORMATION;
  Status = Smbios->GetNext (Smbios, &Handle, &Type, &Record, NULL);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: SMBIOS Type 4 not found: %r\n", Status));
    return;
  }

  if (Record->Length < OFFSET_OF (SMBIOS_TABLE_TYPE4, CurrentSpeed) + sizeof (UINT16)) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: SMBIOS Type 4 too short (%u B)\n", Record->Length));
    return;
  }

  Size  = SmbiosRecordSize (Record);
  Type4 = (SMBIOS_TABLE_TYPE4 *)AllocateCopyPool (Size, Record);
  if (Type4 == NULL) {
    return;
  }

  Type4->MaxSpeed     = SpeedMhz;
  Type4->CurrentSpeed = SpeedMhz;
  mSmbiosOldMax       = ((SMBIOS_TABLE_TYPE4 *)Record)->MaxSpeed;
  mSmbiosOldCur       = ((SMBIOS_TABLE_TYPE4 *)Record)->CurrentSpeed;

  Status              = Smbios->Remove (Smbios, Handle);
  mSmbiosRemoveStatus = Status;
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: SMBIOS Type 4 remove failed: %r\n", Status));
    FreePool (Type4);
    return;
  }

  NewHandle        = Handle;
  Status           = Smbios->Add (Smbios, gImageHandle, &NewHandle, &Type4->Hdr);
  if (EFI_ERROR (Status)) {
    NewHandle = SMBIOS_HANDLE_PI_RESERVED;
    Status    = Smbios->Add (Smbios, gImageHandle, &NewHandle, &Type4->Hdr);
  }
  mSmbiosAddStatus = Status;

  FreePool (Type4);
  if (!EFI_ERROR (Status)) {
    mCpuOcReport.ReportedMhz = SpeedMhz;
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: SMBIOS Type 4 updated to %u MHz\n", SpeedMhz));
  } else {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: SMBIOS Type 4 re-add failed: %r\n", Status));
  }
}

STATIC
VOID
EFIAPI
OnCpuMaxFreqReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  mReadyToBootEvent = NULL;

  mA53MhzReadyToBoot = MeasureCpuMhz ();
  UpdateSmbiosCpuSpeed (mTargetSmbiosMhz);
  PublishCpuOcReport ();
  if (FixedPcdGetBool (PcdCpuOcSupported)) {
    WriteOcStatusToEsp ();
  }
}

/**
  Shorten a cluster's PVTPLL ring length one quarter-stage at a time using
  the exact MMIO sequence from binaries/bl31.elf.  Called only after the
  voltage rail is raised and BL31 has switched the cluster onto PVTPLL.
**/
STATIC
BOOLEAN
StepCpuPvtpll (
  IN  CONST CPU_CLUSTER_MAX  *Cluster,
  IN  UINT32                 TargetLen,
  OUT UINT32                 *OutBefore,
  OUT UINT32                 *OutAfter
  )
{
  UINT32  Before;
  UINT32  Step;
  UINT32  ReadBack;

  Before     = MmioRead32 (Cluster->PvtpllBase + RK3576_PVTPLL_GCK_LEN) & RK3576_PVTPLL_LEN_MASK;
  *OutBefore = Before;
  *OutAfter  = Before;
  if (Before != Cluster->PvtpllOcStartLen) {
    DEBUG ((
      DEBUG_ERROR,
      "CpuMaxFreq: %a: PVTPLL @ 0x%lx reads 0x%04x, expected 0x%04x; skipping direct OC\n",
      Cluster->Cluster,
      Cluster->PvtpllBase,
      Before,
      Cluster->PvtpllOcStartLen
      ));
    return FALSE;
  }

  for (Step = Before - 1; ; Step--) {
    MmioWrite32 (Cluster->PvtpllBase + RK3576_PVTPLL_GCK_LEN, (RK3576_PVTPLL_LEN_MASK << 16) | Step);
    MmioWrite32 (Cluster->PvtpllBase + RK3576_PVTPLL_GCK_MISC, 0x18U);
    MmioWrite32 (Cluster->PvtpllBase + RK3576_PVTPLL_GCK_CFG, 0x00220022U);
    MmioWrite32 (Cluster->PvtpllBase + RK3576_PVTPLL_GCK_CFG, 0x00230023U);
    MemoryFence ();
    MicroSecondDelay (100);

    ReadBack  = MmioRead32 (Cluster->PvtpllBase + RK3576_PVTPLL_GCK_LEN) & RK3576_PVTPLL_LEN_MASK;
    *OutAfter = ReadBack;
    if (ReadBack != Step) {
      DEBUG ((
        DEBUG_ERROR,
        "CpuMaxFreq: %a: PVTPLL wrote 0x%04x, read back 0x%04x; stopping\n",
        Cluster->Cluster,
        Step,
        ReadBack
        ));
      return FALSE;
    }

    if (Step == TargetLen) {
      break;
    }
  }

  DEBUG ((
    DEBUG_ERROR,
    "CpuMaxFreq: %a: PVTPLL ring 0x%04x -> 0x%04x (len=%u frac=%u)\n",
    Cluster->Cluster,
    Before,
    TargetLen,
    TargetLen >> 2,
    TargetLen & 0x3U
    ));
  return TRUE;
}

/**
  TRUE for a plain RK3576, the only variant the top OPPs are for.
**/
STATIC
BOOLEAN
IsPlainRk3576 (
  VOID
  )
{
  UINT8  CpuCode[2];
  UINT8  Specification;

  ZeroMem (CpuCode, sizeof (CpuCode));
  Specification = 0xFF;
  OtpRead (RK3576_OTP_CPU_CODE_OFFSET, sizeof (CpuCode), CpuCode);
  OtpRead (RK3576_OTP_SPECIFICATION_OFFSET, sizeof (Specification), &Specification);

  DEBUG ((
    DEBUG_ERROR,
    "CpuMaxFreq: OTP cpu-code %02x %02x, specification 0x%02x\n",
    CpuCode[0],
    CpuCode[1],
    Specification & 0x1F
    ));

  //
  // A read that did not work comes back zeroed, and a zero specification
  // is also what a plain chip has, so the cpu-code has to prove the read.
  //
  if ((CpuCode[0] != 0x35) || (CpuCode[1] != 0x76)) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: OTP does not read as an RK3576, cannot tell the variant\n"));
    return FALSE;
  }

  //
  // U-Boot prints the variant as '@' + specification when it is above 1
  // (J = 0x0A, M = 0x0D, S = 0x13); 0 and 1 are the plain RK3576.
  //
  if ((Specification & 0x1F) > 1) {
    DEBUG ((
      DEBUG_ERROR,
      "CpuMaxFreq: this is an RK3576%c, whose top OPPs are below 2016/2208 MHz and not in mainline\n",
      '@' + (Specification & 0x1F)
      ));
    return FALSE;
  }

  return TRUE;
}

STATIC
BOOLEAN
IsRk806 (
  VOID
  )
{
  UINT8  Name;
  UINT8  Ver;

  if (EFI_ERROR (Rk806Read (RK806_CHIP_NAME, &Name)) ||
      EFI_ERROR (Rk806Read (RK806_CHIP_VER, &Ver)))
  {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: no answer from the PMIC at 0x%02x\n", FixedPcdGet8 (PcdRk806I2cAddress)));
    return FALSE;
  }

  if ((((UINT32)Name << 8 | Ver) & RK8XX_ID_MSK) != RK806_ID) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: PMIC ID 0x%02x%02x is not an RK806\n", Name, Ver));
    return FALSE;
  }

  return TRUE;
}

STATIC
VOID
CpuMaxFreqRun (
  VOID
  )
{
  UINT8  Setting;
  UINT8  Vsel;
  UINTN  Index;

  Setting = PcdGet8 (PcdCpuMaxFreq);
  ZeroMem (&mCpuOcReport, sizeof (mCpuOcReport));
  mCpuOcReport.Signature = CPU_OC_REPORT_SIGNATURE;
  mCpuOcReport.Version   = CPU_OC_REPORT_VERSION;
  mCpuOcReport.Setting   = Setting;
  mTargetSmbiosMhz       = 0;
  mA53MhzStart           = MeasureCpuMhz ();
  AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), "none");

  if (FixedPcdGetBool (PcdCpuOcSupported) && (mReadyToBootEvent == NULL)) {
    EfiCreateEventReadyToBootEx (
      TPL_CALLBACK,
      OnCpuMaxFreqReadyToBoot,
      NULL,
      &mReadyToBootEvent
      );
  }

  if (!IsRk806 ()) {
    AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), "not_rk806");
    PublishCpuOcReport ();
    return;
  }

  //
  // Say what the rails are on every boot, whatever the setting: nothing
  // else in the firmware knows which voltage the default rate runs at.
  //
  for (Index = 0; Index < ARRAY_SIZE (mClusters); Index++) {
    if (!EFI_ERROR (ReadRail (&mClusters[Index], &Vsel))) {
      UINT32  Uv = VselToUv (Vsel);
      DEBUG ((DEBUG_ERROR, "CpuMaxFreq: %a: %u uV (selector 0x%02x)\n", mClusters[Index].Rail, Uv, Vsel));
      if (Index == 0) {
        mCpuOcReport.A72Uv = Uv;
      } else {
        mCpuOcReport.A53Uv = Uv;
      }
    }
  }

  mA72RawBefore                = MmioRead32 (mClusters[0].PvtpllBase + RK3576_PVTPLL_GCK_LEN);
  mA53RawBefore                = MmioRead32 (mClusters[1].PvtpllBase + RK3576_PVTPLL_GCK_LEN);
  mCpuOcReport.A72PvtpllBefore = mA72RawBefore & RK3576_PVTPLL_LEN_MASK;
  mCpuOcReport.A72PvtpllAfter  = mCpuOcReport.A72PvtpllBefore;
  mCpuOcReport.A53PvtpllBefore = mA53RawBefore & RK3576_PVTPLL_LEN_MASK;
  mCpuOcReport.A53PvtpllAfter  = mCpuOcReport.A53PvtpllBefore;

  if ((Setting != CPU_MAX_FREQ_MAX) && (Setting != CPU_MAX_FREQ_OC) &&
      (Setting != CPU_MAX_FREQ_OC_EXTREME) && (Setting != CPU_MAX_FREQ_OC_MAX) &&
      (Setting != CPU_MAX_FREQ_OC_MAX_PLUS))
  {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: setting is the default rate, nothing changed\n"));
    AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), "default_setting");
    PublishCpuOcReport ();
    return;
  }

  if (((Setting == CPU_MAX_FREQ_OC) || (Setting == CPU_MAX_FREQ_OC_EXTREME) ||
       (Setting == CPU_MAX_FREQ_OC_MAX) || (Setting == CPU_MAX_FREQ_OC_MAX_PLUS)) &&
      !FixedPcdGetBool (PcdCpuOcSupported))
  {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: OC requested but not supported on this board, staying at default\n"));
    AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), "oc_unsupported");
    PublishCpuOcReport ();
    return;
  }

  if (!IsPlainRk3576 ()) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: staying at the default rate\n"));
    AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), "not_plain_rk3576");
    PublishCpuOcReport ();
    return;
  }

  mCpuOcReport.Flags |= CPU_OC_FLAG_PLAIN_RK3576;

  if (CpuTshutArmed ()) {
    mCpuOcReport.Flags |= CPU_OC_FLAG_TSHUT_ARMED;
  } else if ((Setting == CPU_MAX_FREQ_OC) || (Setting == CPU_MAX_FREQ_OC_EXTREME) ||
             (Setting == CPU_MAX_FREQ_OC_MAX) || (Setting == CPU_MAX_FREQ_OC_MAX_PLUS))
  {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: OC refused because TSHUT is not armed on TSADC channels 1 and 2\n"));
    AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), "tshut_not_armed");
    PublishCpuOcReport ();
    return;
  }

  for (Index = 0; Index < ARRAY_SIZE (mClusters); Index++) {
    UINT32  TargetUv = ((Setting == CPU_MAX_FREQ_OC_MAX) || (Setting == CPU_MAX_FREQ_OC_MAX_PLUS)) ?
                       mClusters[Index].OcMaxUv :
                       (Setting == CPU_MAX_FREQ_OC_EXTREME) ? mClusters[Index].OcExtremeUv :
                       (Setting == CPU_MAX_FREQ_OC) ? mClusters[Index].OcUv :
                       mClusters[Index].MaxUv;

    if (EFI_ERROR (RaiseRail (&mClusters[Index], TargetUv))) {
      DEBUG ((DEBUG_ERROR, "CpuMaxFreq: %a stays at the default rate\n", mClusters[Index].Cluster));
      AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), (Index == 0) ? "a72_rail_fail" : "a53_rail_fail");
      continue;
    }

    if (Index == 0) {
      mCpuOcReport.A72Uv = TargetUv;
    } else {
      mCpuOcReport.A53Uv = TargetUv;
    }

    if (EFI_ERROR (RaiseClock (&mClusters[Index]))) {
      AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), (Index == 0) ? "a72_scmi_fail" : "a53_scmi_fail");
      continue;
    }

    if (Index == 0) {
      mTargetSmbiosMhz = 2208;
    } else {
      mA53MhzAfterScmi = MeasureCpuMhz ();
    }

    if ((Setting == CPU_MAX_FREQ_OC_EXTREME) || (Setting == CPU_MAX_FREQ_OC_MAX) ||
        (Setting == CPU_MAX_FREQ_OC_MAX_PLUS))
    {
      UINT32   Before;
      UINT32   After;
      UINT32   TargetLen;
      BOOLEAN  Ok;

      TargetLen = (Setting == CPU_MAX_FREQ_OC_MAX_PLUS) ?
                  mClusters[Index].PvtpllOcMaxPlusLen :
                  (Setting == CPU_MAX_FREQ_OC_MAX) ?
                  mClusters[Index].PvtpllOcMaxTargetLen :
                  mClusters[Index].PvtpllOcTargetLen;
      Ok = StepCpuPvtpll (&mClusters[Index], TargetLen, &Before, &After);
      if (Index == 0) {
        mCpuOcReport.A72PvtpllBefore = Before;
        mCpuOcReport.A72PvtpllAfter  = After;
        if (Ok) {
          mCpuOcReport.Flags |= CPU_OC_FLAG_A72_PVTPLL;
          mTargetSmbiosMhz    = (Setting == CPU_MAX_FREQ_OC_MAX_PLUS) ? 2616 :
                                (Setting == CPU_MAX_FREQ_OC_MAX) ? 2448 : 2304;
        } else {
          AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), "a72_pvtpll_skip_or_fail");
        }
      } else {
        mCpuOcReport.A53PvtpllBefore = Before;
        mCpuOcReport.A53PvtpllAfter  = After;
        if (Ok) {
          mCpuOcReport.Flags |= CPU_OC_FLAG_A53_PVTPLL;
        } else {
          AsciiStrCpyS (mOcSkipReason, sizeof (mOcSkipReason), "a53_pvtpll_skip_or_fail");
        }
        mA53MhzAfterOcPlus = MeasureCpuMhz ();
      }
    }
  }

  PublishCpuOcReport ();

  if ((mTargetSmbiosMhz != 0) && (mReadyToBootEvent == NULL)) {
    EfiCreateEventReadyToBootEx (
      TPL_CALLBACK,
      OnCpuMaxFreqReadyToBoot,
      NULL,
      &mReadyToBootEvent
      );
  }
}

STATIC
EFI_I2C_MASTER_PROTOCOL *
FindPmicBus (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_HANDLE                    *Handles;
  UINTN                         Count;
  UINTN                         Index;
  ROCKCHIP_I2C_MASTER_PROTOCOL  *Rockchip;
  EFI_I2C_MASTER_PROTOCOL       *Master;

  Master = NULL;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gRockchipI2cMasterProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return NULL;
  }

  for (Index = 0; Index < Count; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gRockchipI2cMasterProtocolGuid, (VOID **)&Rockchip);
    if (EFI_ERROR (Status) || (Rockchip->Bus != FixedPcdGet8 (PcdRk806I2cBus))) {
      continue;
    }

    Status = gBS->HandleProtocol (Handles[Index], &gEfiI2cMasterProtocolGuid, (VOID **)&Master);
    if (EFI_ERROR (Status)) {
      Master = NULL;
    }

    break;
  }

  FreePool (Handles);
  return Master;
}

STATIC
VOID
EFIAPI
OnI2cMasterAvailable (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mI2c = FindPmicBus ();
  if (mI2c == NULL) {
    return;   // another bus; wait for the PMIC's
  }

  gBS->CloseEvent (Event);
  mI2cNotifyEvent = NULL;

  CpuMaxFreqRun ();
}

VOID
RK3576CpuMaxFreqSetupVariables (
  VOID
  )
{
  EFI_STATUS  Status;
  UINTN       Size;
  UINT8       Var8;

  UINT8       MaxVal;

  Var8   = FixedPcdGetBool (PcdCpuMaxFreqSupported) ? 1 : 0;
  Status = gRT->SetVariable (
                  L"CpuMaxFreqSupported",
                  &gRK3576DxeFormSetGuid,
                  EFI_VARIABLE_BOOTSERVICE_ACCESS,
                  sizeof (Var8),
                  &Var8
                  );
  ASSERT_EFI_ERROR (Status);

  Var8   = (FixedPcdGetBool (PcdCpuMaxFreqSupported) && FixedPcdGetBool (PcdCpuOcSupported)) ? 1 : 0;
  Status = gRT->SetVariable (
                  L"CpuOcSupported",
                  &gRK3576DxeFormSetGuid,
                  EFI_VARIABLE_BOOTSERVICE_ACCESS,
                  sizeof (Var8),
                  &Var8
                  );
  ASSERT_EFI_ERROR (Status);

  MaxVal = FixedPcdGetBool (PcdCpuOcSupported) ? CPU_MAX_FREQ_OC_MAX_PLUS : CPU_MAX_FREQ_MAX;
  Size   = sizeof (UINT8);
  Status = gRT->GetVariable (L"CpuMaxFreq", &gRK3576DxeFormSetGuid, NULL, &Size, &Var8);
  if (EFI_ERROR (Status) || (Var8 > MaxVal)) {
    Status = PcdSet8S (PcdCpuMaxFreq, FixedPcdGet8 (PcdCpuMaxFreqDefault));
    ASSERT_EFI_ERROR (Status);
  }
}

VOID
RK3576CpuMaxFreqStart (
  IN SCMI_CLOCK2_PROTOCOL  *Clock
  )
{
  if (!FixedPcdGetBool (PcdCpuMaxFreqSupported)) {
    return;
  }

  //
  // The PMIC's bus is set up by I2cDxe, which may not have run yet.  The
  // notify fires at once for buses already there.
  //
  mClock          = Clock;
  mI2cNotifyEvent = EfiCreateProtocolNotifyEvent (
                      &gRockchipI2cMasterProtocolGuid,
                      TPL_CALLBACK,
                      OnI2cMasterAvailable,
                      NULL,
                      &mI2cRegistration
                      );
  if (mI2cNotifyEvent == NULL) {
    DEBUG ((DEBUG_ERROR, "CpuMaxFreq: could not register for the I2C bus, staying at the default rate\n"));
  }
}
