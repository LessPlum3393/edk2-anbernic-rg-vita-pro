#!/bin/bash
#
# Build the Realtek RTL8852BE Wi-Fi driver (rtw89win.sys) for the Anbernic
# RG Vita Pro on Windows on ARM.
#
# The driver is the Meari "rtw89-win" project: the Linux rtw89 driver
# (third_party/rtw89) behind a Windows WiFiCx front end (driver/, wificx/),
# with the Linux kernel glue in compat/ and the 802.11 MAC in mac/.
#
# The upstream project builds with MSVC through MSBuild.  This machine has no
# MSVC ARM64 target and no WDK integration in Visual Studio, so the same
# sources are built with clang-cl and lld-link against the WDK payload
# instead, like the other drivers of this repository.
#
# Two parts have to be built with different front ends:
#
#   * The Linux side (rtw89, compat, mac) is built with plain clang for the
#     aarch64-w64-mingw32 target.  That target is the only one that lays out
#     bitfields like GCC does, and rtw89 overlays bitfield structs on firmware
#     and efuse data.  Both targets share the ARM64 calling convention, the
#     LLP64 types, the COFF relocations and the x18 reservation, so the
#     objects link into the MSVC-ABI driver.
#
#   * The Windows side (driver, wificx) is built with clang-cl.  wificx is
#     C++ and uses the WiFiCx TLV generator/parser headers of the WDK.
#
# Usage:
#   Windows/drivers/rtl8852be/build.sh
#
set -euo pipefail
unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH || true

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ -n "${MSYSTEM:-}" ] && command -v cygpath >/dev/null 2>&1; then
    HERE="$(cygpath -m "$HERE")"
fi
ROOT="$(cd "$HERE/../../.." && pwd)"
if [ -n "${MSYSTEM:-}" ] && command -v cygpath >/dev/null 2>&1; then
    ROOT="$(cygpath -m "$ROOT")"
fi
BUILD_ROOT="$ROOT/Windows/build"
OUT="$BUILD_ROOT/bin/rtl8852be"
OBJ="$BUILD_ROOT/obj/rtl8852be"

ROOT="$ROOT" . "$ROOT/Windows/build/wdk-env.sh"

# --------------------------------------------------------------------------
# The WiFiCx and NetAdapterCx class extension versions.
#
# The WDK picks them from the project properties NETADAPTER_VERSION_* and
# WIFI_VERSION_*; here they are set directly.  2.4 and 1.1 are the versions
# the upstream project uses.
# --------------------------------------------------------------------------
# WiFiCx 1.0 + NetAdapterCx 2.3 match Windows 11 22H2 (build 22621) inbox
# NetAdapterCx.sys (2.3.0) and WifiCx.sys (1.0.0) without breaking 23H2+.
NETADAPTER_VERSION="2.3"
WIFI_VERSION="1.0"

# --------------------------------------------------------------------------
# The WDK's KMDF headers do not compile with clang.
#
# wdfdevice.h forward declares "enum _WDF_REQUEST_TYPE : int;" and wdfrequest.h
# then defines the enum without a fixed underlying type.  MSVC accepts that,
# clang does not.  A copy of the two headers with the definition given the
# fixed underlying type is put in front of the include path; the copy is
# generated here so the WDK payload itself stays untouched.
# --------------------------------------------------------------------------
SHIM="$OBJ/shim"
rm -rf "$OBJ/win"
mkdir -p "$SHIM" "$OBJ/hal" "$OBJ/win" "$OUT"
cp "$WDKN/Include/wdf/kmdf/$KMDF_VER/wdf.h" "$SHIM/wdf.h"
sed -e 's|^typedef enum _WDF_REQUEST_TYPE {|#ifdef __cplusplus\ntypedef enum _WDF_REQUEST_TYPE : int {\n#else\ntypedef enum _WDF_REQUEST_TYPE {\n#endif|' \
    "$WDKN/Include/wdf/kmdf/$KMDF_VER/wdfrequest.h" > "$SHIM/wdfrequest.h"
if ! grep -q 'typedef enum _WDF_REQUEST_TYPE : int {' "$SHIM/wdfrequest.h"; then
    echo "error: the KMDF headers changed, the wdfrequest.h patch no longer applies" >&2
    exit 1
fi

INCS=(
    -I"$SHIM"
    -I"$WDKN/Include/$WDK_VER/km"
    -I"$WDKN/Include/$WDK_VER/km/crt"
    -I"$WDKN/Include/$WDK_VER/km/netcx/kmdf/adapter/$NETADAPTER_VERSION"
    -I"$WDKN/Include/$WDK_VER/km/wificx/$WIFI_VERSION"
    -I"$WDKN/Include/$WDK_VER/km/wlan/2.0"
    -I"$WDKN/Include/$WDK_VER/shared"
    -I"$WDKN/Include/wdf/kmdf/$KMDF_VER"
    -I"$SDK_ROOT/shared"
    -I"$SDK_ROOT/shared/netcx/shared/1.0"
    -I"$SDK_ROOT/um"
    -I"$SDK_ROOT/ucrt"
    -I"$VC_ROOT/include"
    -I"$HERE/compat/include"
    -I"$HERE/third_party/rtw89"
)

# NTDDI_WIN11_GA (0x0A00000F) is the oldest Windows that has the NDIS
# version this class extension needs, and it is present in Windows 11 23H2.
KMDF_MINOR="${KMDF_VER#1.}"

DEFS=(
    -D_KERNEL_MODE -D_ARM64_ -D_WIN64 -D__TARGET_ARCH_ARM64
    -DNTDDI_VERSION=0x0A00000F -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00
    -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR="$KMDF_MINOR" -DKMDF_MINIMUM_VERSION_REQUIRED="$KMDF_MINOR"
    -DNET_VERSION_MAJOR=2 -DNET_VERSION_MINOR=3
    -DWIFI_VERSION_MAJOR=1 -DWIFI_VERSION_MINOR=0
)

# The WDK headers are written for MSVC and trip a number of warnings that say
# nothing about this code.
WARN=(
    -Wno-invalid-token-paste
    -Wno-nonportable-include-path
    -Wno-ignored-attributes
    -Wno-ignored-pragma-intrinsic
    -Wno-deprecated-declarations
)

# --------------------------------------------------------------------------
# Part 1: the Linux side.
# --------------------------------------------------------------------------
HAL_SRC=(
    core mac80211 mac mac_be phy phy_be fw cam efuse efuse_be regd sar
    coex ps chan ser acpi util pci pci_be rtw8852b_common rtw8852b
    rtw8852b_table rtw8852b_rfk rtw8852b_rfk_table rtw8852be
)

# The MinGW target is used because only it can lay out bitfields like GCC
# (-mno-ms-bitfields).  Like the arm64 kernel: no FP/SIMD registers, no
# strict aliasing, wrapping signed overflow.
HALFLAGS=(
    --target=aarch64-w64-mingw32
    -c -O2 -gcodeview -std=gnu11 -ffreestanding -fno-common
    -mno-ms-bitfields -mgeneral-regs-only -fms-extensions -fno-auto-import
    -fno-stack-protector -fno-strict-aliasing -fwrapv
    -fno-delete-null-pointer-checks -ffunction-sections -fdata-sections
    -ferror-limit=0 -Wall
    -Wno-pointer-arith -Wno-gnu -Wno-microsoft -Wno-unused-parameter
    -Wno-sign-compare -Wno-missing-field-initializers -Wno-unused-function
    -Wno-unused-variable -Wno-unused-but-set-variable -Wno-format
    -Wno-implicit-fallthrough -Wno-address-of-packed-member -Wno-pointer-sign
    -Wno-incompatible-pointer-types-discards-qualifiers
    -Wno-tautological-constant-out-of-range-compare -Wno-c23-extensions
    -Wno-missing-braces -Wno-unused-const-variable
    -D__KERNEL__ -DCONFIG_RTW89_8852BE=1 -DCONFIG_RTW89_PCI=1
    -I"$HERE/compat/include" -I"$HERE/third_party/rtw89"
)

echo "== HAL: the Linux side (rtw89, compat, mac) =="
hal_objs=()
for s in "${HAL_SRC[@]}"; do
    src="$HERE/third_party/rtw89/$s.c"
    [ -f "$src" ] || { echo "error: missing $src" >&2; exit 1; }
    clang "${HALFLAGS[@]}" "$src" -o "$OBJ/hal/hal_$s.obj"
    hal_objs+=("$OBJ/hal/hal_$s.obj")
done
for s in "$HERE"/compat/*.c; do
    n=$(basename "${s%.c}")
    clang "${HALFLAGS[@]}" "$s" -o "$OBJ/hal/hal_compat_$n.obj"
    hal_objs+=("$OBJ/hal/hal_compat_$n.obj")
done
for s in "$HERE"/mac/*.c; do
    n=$(basename "${s%.c}")
    clang "${HALFLAGS[@]}" "$s" -o "$OBJ/hal/hal_mac_$n.obj"
    hal_objs+=("$OBJ/hal/hal_mac_$n.obj")
done
llvm-lib /nologo "/out:$OBJ/hal/rtw89hal.lib" "${hal_objs[@]}"
echo "   -> $OBJ/hal/rtw89hal.lib"

# --------------------------------------------------------------------------
# Part 2: the Windows side.
# --------------------------------------------------------------------------
echo "== driver: the Windows side (driver, wificx) =="
objs=()
for src in "$HERE"/driver/*.c; do
    n=$(basename "${src%.c}")
    clang-cl --target=aarch64-pc-windows-msvc -c -nologo -kernel -std:c17 \
        "${WARN[@]}" "${DEFS[@]}" "${INCS[@]}" \
        -Fo"$OBJ/win/$n.obj" "$src"
    objs+=("$OBJ/win/$n.obj")
done
for src in "$HERE"/wificx/*.cpp; do
    n=$(basename "${src%.cpp}")
    clang-cl --target=aarch64-pc-windows-msvc -c -nologo -kernel -TP -std:c++17 \
        "${WARN[@]}" "${DEFS[@]}" "${INCS[@]}" \
        -Fo"$OBJ/win/wificx_$n.obj" "$src"
    objs+=("$OBJ/win/wificx_$n.obj")
done

# --------------------------------------------------------------------------
# Part 3: link.
#
# The class extension stub libraries bind the NetAdapterCx and WiFiCx
# imports; WificxTLVGenParse.lib holds the WiFiCx TLV generator/parser
# instantiations; libcntpr.lib provides the /GS cookie helpers the TLV
# library references.
# --------------------------------------------------------------------------
echo "== link =="
link_kernel_driver "$OUT/rtw89win.sys" \
    -libpath:"$WDKN/Lib/$WDK_VER/km/ARM64" \
    -libpath:"$WDKN/Lib/wdf/kmdf/ARM64/$KMDF_VER" \
    -libpath:"$WDKN/Lib/$WDK_VER/km/ARM64/netcx/kmdf/adapter/$NETADAPTER_VERSION" \
    -libpath:"$WDKN/Lib/$WDK_VER/km/ARM64/wificx/$WIFI_VERSION" \
    -libpath:"$WDKN/Lib/$WDK_VER/km/ARM64/wlan/2.0" \
    "${objs[@]}" \
    "$OBJ/hal/rtw89hal.lib" \
    ntoskrnl.lib hal.lib wdmsec.lib ntstrsafe.lib ndis.lib \
    netadaptercxstub.lib wificxstub.lib WificxTLVGenParse.lib \
    ksecdd.lib libcntpr.lib \
    wdfdriverentry.lib wdfldr.lib bufferoverflowfastfailk.lib

echo "   -> $OUT/rtw89win.sys"
