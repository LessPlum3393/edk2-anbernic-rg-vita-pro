#!/bin/bash
#
# Build the Windows on ARM64 drivers for the Anbernic RG Vita Pro.
#
# The drivers are built with the WDK headers and import libraries, but with
# clang-cl and lld-link from the WSL toolchain instead of MSVC: this machine
# has the Windows SDK (headers, signtool) but no MSVC ARM64 target, and the
# WDK ARM64 payload is available as a nupkg.  Nothing here needs a Windows
# host compiler.
#
# Usage:
#   Windows/build/build-drivers.sh [driver ...]
#
# With no arguments every driver under Windows/drivers is built.
#
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DRIVER_ROOT="$ROOT/Windows/drivers"
BUILD_ROOT="$ROOT/Windows/build"

# --------------------------------------------------------------------------
# Locate the WDK payload: the WDK headers (km, wdf/kmdf) and the ARM64
# import libraries.  WDK_ROOT wins; otherwise the usual install locations are
# searched, including the extracted nupkg payload.
# --------------------------------------------------------------------------
find_wdk() {
    local candidate

    if [ -n "${WDK_ROOT:-}" ] && [ -d "$WDK_ROOT/Include" ]; then
        echo "$WDK_ROOT"
        return 0
    fi

    for candidate in \
        "/mnt/c/Program Files (x86)/Windows Kits/10" \
        "/mnt/c/Program Files/Windows Kits/10" \
        "$ROOT/third_party/wdk-arm64" \
        "${HOME:-/root}/wdk-arm64" \
        "/mnt/c/wdk-arm64"
    do
        [ -d "$candidate/Include" ] || continue
        if ls "$candidate"/Include/*/km >/dev/null 2>&1; then
            echo "$candidate"
            return 0
        fi
    done

    return 1
}

WDKN="$(find_wdk)" || {
    echo "error: no WDK payload found." >&2
    echo "       Set WDK_ROOT to a directory that has Include/<ver>/km and" >&2
    echo "       Lib/<ver>/km/ARM64, or install the WDK." >&2
    exit 1
}

# The Windows SDK that ships the shared headers (spb.h, reshub.h, vhf.h) and
# the VC headers clang needs.
SDK_ROOT="$(ls -d /mnt/c/Program\ Files\ \(x86\)/Windows\ Kits/10/Include/*/ 2>/dev/null | sort -V | tail -1)"
SDK_ROOT="${SDK_ROOT%/}"
if [ ! -d "$SDK_ROOT/shared" ]; then
    echo "error: Windows SDK headers not found under $SDK_ROOT" >&2
    exit 1
fi

VC_ROOT="${VC_ROOT:-/mnt/c/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/Tools/MSVC/14.51.36231}"
if [ ! -d "$VC_ROOT/include" ]; then
    VC_ROOT="$(ls -d /mnt/c/Program\ Files\ \(x86\)/Microsoft\ Visual\ Studio/*/BuildTools/VC/Tools/MSVC/*/ 2>/dev/null | sort -V | tail -1)"
    VC_ROOT="${VC_ROOT%/}"
fi

WDK_VER="$(ls "$WDKN/Include" | grep -E '^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$' | sort -V | tail -1)"

INCS=(
    -I"$WDKN/Include/$WDK_VER/km"
    -I"$WDKN/Include/$WDK_VER/km/crt"
    -I"$WDKN/Include/wdf/kmdf/1.31"
    # The WDK's own shared headers (acpiioct.h and the rest).
    -I"$WDKN/Include/$WDK_VER/shared"
    -I"$SDK_ROOT/shared"
    -I"$SDK_ROOT/um"
    -I"$SDK_ROOT/ucrt"
    -I"$VC_ROOT/include"
)

CFLAGS=(
    --target=aarch64-pc-windows-msvc
    -c -nologo
    -kernel
    -D_KERNEL_MODE -D_ARM64_ -D_WIN64 -D__TARGET_ARCH_ARM64
    -DNTDDI_VERSION=NTDDI_WIN10
    -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=31 -DKMDF_MINIMUM_VERSION_REQUIRED=31
    -std:c17
    # The WDK headers are written for MSVC: wdm.h pastes "&##_variable" in
    # ARM64_PREVENT_REGISTER_WRITEBACK, which clang rejects outright.  The
    # WDK also trips a number of pedantic warnings that say nothing about
    # this code.
    -Wno-invalid-token-paste
    -Wno-everything
)

# The KMDF framework table (WdfFunctions_01031) and the driver globals live in
# wdfdriverentry.lib; the /GS cookie and the CFG thunks live in
# bufferoverflowfastfailk.lib (GsDriverEntry is the entry point the WDK uses).
LIBPATHS=(
    -libpath:"$WDKN/Lib/$WDK_VER/km/ARM64"
    -libpath:"$WDKN/Lib/wdf/kmdf/ARM64/1.31"
)

build_driver() {
    local dir="$1"
    local name
    name="$(basename "$dir")"

    echo "== $name =="
    rm -rf "$BUILD_ROOT/obj/$name"
    mkdir -p "$BUILD_ROOT/obj/$name" "$BUILD_ROOT/bin/$name"

    #
    # Extra sources shared with the firmware.  sources.txt holds one
    # "path|defines|include-dirs" line per file, with the path relative to
    # the repository root.  The defines and include directories apply to
    # every file of this driver, so that a shared header can be included by
    # name from both sides.
    #
    local extra=()
    local extra_srcs=()
    local list="$dir/sources.txt"
    if [ -f "$list" ]; then
        local line path defs incs def inc
        while IFS= read -r line; do
            case "$line" in
                ''|'#'*) continue ;;
            esac
            path="${line%%|*}"
            defs=""
            incs=""
            case "$line" in
                *'|'*)
                    local rest="${line#*|}"
                    defs="${rest%%|*}"
                    incs="${rest#*|}"
                    ;;
            esac
            for def in ${defs//,/ }; do
                [ -n "$def" ] && extra+=("-D$def")
            done
            for inc in ${incs//,/ }; do
                [ -n "$inc" ] && extra+=("-I$ROOT/$inc")
            done
            extra_srcs+=("$ROOT/$path")
        done < "$list"
    fi

    local objs=()
    local src
    for src in "$dir"/*.c; do
        [ -e "$src" ] || continue
        local obj="$BUILD_ROOT/obj/$name/$(basename "${src%.c}").obj"
        clang-cl "${CFLAGS[@]}" "${INCS[@]}" "${extra[@]}" -Fo"$obj" "$src"
        objs+=("$obj")
    done

    for src in "${extra_srcs[@]}"; do
        local obj="$BUILD_ROOT/obj/$name/$(basename "${src%.c}").obj"
        echo "   + ${src#$ROOT/}"
        clang-cl "${CFLAGS[@]}" "${INCS[@]}" "${extra[@]}" -Fo"$obj" "$src"
        objs+=("$obj")
    done

    local link_cmd="lld-link"
    local msvc_link="$VC_ROOT/bin/Hostx64/x64/link.exe"
    if [ -x "$msvc_link" ]; then
        local win_objs=()
        local o
        for o in "${objs[@]}"; do
            win_objs+=("$(wslpath -w "$o")")
        done
        "$msvc_link" /NOLOGO /DRIVER /SUBSYSTEM:NATIVE,10.00 /MACHINE:ARM64 \
            /ENTRY:FxDriverEntry /NODEFAULTLIB /RELEASE \
            "/OUT:$(wslpath -w "$BUILD_ROOT/bin/$name/$name.sys")" \
            "/LIBPATH:$(wslpath -w "$WDKN/Lib/$WDK_VER/km/ARM64")" \
            "/LIBPATH:$(wslpath -w "$WDKN/Lib/wdf/kmdf/ARM64/1.31")" \
            "${win_objs[@]}" \
            ntoskrnl.lib hal.lib wdmsec.lib ntstrsafe.lib vhfkm.lib \
            wdfdriverentry.lib wdfldr.lib bufferoverflowfastfailk.lib libcntpr.lib
    else
        "$link_cmd" -nologo \
            -driver \
            -subsystem:native,10.00 \
            -osversion:10.0 \
            -tsaware:no \
            -machine:arm64 \
            -entry:FxDriverEntry \
            -nodefaultlib \
            -release \
            -out:"$BUILD_ROOT/bin/$name/$name.sys" \
            "${LIBPATHS[@]}" \
            "${objs[@]}" \
            ntoskrnl.lib hal.lib wdmsec.lib ntstrsafe.lib vhfkm.lib \
            wdfdriverentry.lib wdfldr.lib bufferoverflowfastfailk.lib libcntpr.lib
    fi

    echo "   -> $BUILD_ROOT/bin/$name/$name.sys"
}

DRIVERS=("$@")
if [ ${#DRIVERS[@]} -eq 0 ]; then
    mapfile -t DRIVERS < <(find "$DRIVER_ROOT" -mindepth 1 -maxdepth 1 -type d | sort)
fi

for d in "${DRIVERS[@]}"; do
    if [ ! -d "$d" ]; then
        d="$DRIVER_ROOT/$d"
    fi
    [ -d "$d" ] || { echo "error: no such driver directory: $d" >&2; exit 1; }
    # A driver that needs more than the generic path (its own sources, more
    # libraries, a different front end) brings its own build script.
    if [ -f "$d/build.sh" ]; then
        echo "== $(basename "$d") (own build script) =="
        "$d/build.sh"
        continue
    fi
    build_driver "$d"
done

echo
echo "built:"
find "$BUILD_ROOT/bin" -name '*.sys' -printf '  %p\n' 2>/dev/null || true
