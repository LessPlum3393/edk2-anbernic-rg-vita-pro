#!/bin/bash
#
# Build the Bluetooth transport bus driver for the Anbernic RG Vita Pro.
#
# The driver is the Microsoft "Bluetooth Serial HCI Bus Driver" sample
# (windows-driver-samples, bluetooth/serialhcibus), which implements the
# Bluetooth Extensibility transport DDIs over a UART, so that the inbox
# Bluetooth stack (bthmini) can talk to a radio that is not on USB.
#
# The upstream sample builds with MSVC through MSBuild.  This machine has no
# MSVC ARM64 target and no WDK integration in Visual Studio, so the same
# sources are built with clang-cl and lld-link against the WDK payload, the
# same way the other drivers of this repository are built.
#
# Usage:
#   Windows/drivers/rgvitabt/build.sh
#
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ -n "${MSYSTEM:-}" ] && command -v cygpath >/dev/null 2>&1; then
    HERE="$(cygpath -m "$HERE")"
fi
ROOT="$(cd "$HERE/../../.." && pwd)"
if [ -n "${MSYSTEM:-}" ] && command -v cygpath >/dev/null 2>&1; then
    ROOT="$(cygpath -m "$ROOT")"
fi
SRC="$HERE/src"
BUILD_ROOT="$ROOT/Windows/build"
OUT="$BUILD_ROOT/bin/rgvitabt"
OBJ="$BUILD_ROOT/obj/rgvitabt"

ROOT="$ROOT" . "$ROOT/Windows/build/wdk-env.sh"

rm -rf "$OBJ"
mkdir -p "$OBJ" "$OUT"

# --------------------------------------------------------------------------
# The header names of the sample do not match the case of the files on disk,
# and the WSL file system is case sensitive:
#
#   "io.h"          is Io.h
#   "debugdef.h"    is Debugdef.h
#   <BthXDDI.h>     is bthxddi.h in the WDK
#   <POPPACK.H>     is poppack.h in the Windows SDK
#   <PSHPACK1.H>    is pshpack1.h in the Windows SDK
#
# The build puts a directory with the names the sources ask for in front of
# the include path.
# --------------------------------------------------------------------------
SHIM="$OBJ/shim"
mkdir -p "$SHIM"
cp "$SRC/Io.h" "$SHIM/io.h"
cp "$SRC/Debugdef.h" "$SHIM/debugdef.h"
cp "$WDKN/Include/$WDK_VER/km/bthxddi.h" "$SHIM/BthXDDI.h"
cp "$SDK_ROOT/shared/poppack.h" "$SHIM/POPPACK.H"
cp "$SDK_ROOT/shared/pshpack1.h" "$SHIM/PSHPACK1.H"

# The stub .tmh headers of the sample.
bash "$HERE/make-tmh.sh" > /dev/null

INCS=(
    -I"$SHIM"
    -I"$SRC"
    -I"$WDKN/Include/$WDK_VER/km"
    -I"$WDKN/Include/$WDK_VER/km/crt"
    -I"$WDKN/Include/$WDK_VER/shared"
    -I"$WDKN/Include/wdf/kmdf/$KMDF_VER"
    -I"$SDK_ROOT/shared"
    -I"$SDK_ROOT/um"
    -I"$SDK_ROOT/ucrt"
    -I"$VC_ROOT/include"
)

KMDF_MINOR="${KMDF_VER#1.}"

DEFS=(
    -D_KERNEL_MODE -D_ARM64_ -D_WIN64 -D__TARGET_ARCH_ARM64
    -DNTDDI_VERSION=0x0A00000F -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00
    -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR="$KMDF_MINOR" -DKMDF_MINIMUM_VERSION_REQUIRED="$KMDF_MINOR"
    -DRESHUB_USE_HELPER_ROUTINES
)

WARN=(
    -Wno-invalid-token-paste
    -Wno-nonportable-include-path
    -Wno-ignored-attributes
    -Wno-ignored-pragma-intrinsic
    -Wno-deprecated-declarations
    -Wno-gnu-zero-variadic-macro-arguments
    -Wno-unused-variable
    -Wno-unused-but-set-variable
    -Wno-unused-function
    -Wno-unused-parameter
    -Wno-switch
    -Wno-sign-compare
    -Wno-missing-field-initializers
    -Wno-microsoft
)

echo "== driver: the Bluetooth transport bus driver =="
objs=()
for src in "$SRC"/driver.c "$SRC"/Fdo.c "$SRC"/io.c "$SRC"/pdo.c "$SRC"/device.c \
           "$SRC"/btuart.c "$SRC"/bth5.c "$SRC"/bttransport.c "$SRC"/btfirmware.c "$SRC"/btfile.c; do
    n=$(basename "${src%.c}")
    clang-cl --target=aarch64-pc-windows-msvc -c -nologo -kernel -std:c17 \
        "${WARN[@]}" "${DEFS[@]}" "${INCS[@]}" \
        -Fo"$OBJ/$n.obj" "$src"
    objs+=("$OBJ/$n.obj")
done

echo "== link =="
link_kernel_driver "$OUT/rgvitabt.sys" \
    -libpath:"$WDKN/Lib/$WDK_VER/km/ARM64" \
    -libpath:"$WDKN/Lib/wdf/kmdf/ARM64/$KMDF_VER" \
    "${objs[@]}" \
    ntoskrnl.lib hal.lib wdmsec.lib ntstrsafe.lib wdm.lib \
    wdfdriverentry.lib wdfldr.lib bufferoverflowfastfailk.lib libcntpr.lib

echo "   -> $OUT/rgvitabt.sys"
