#!/bin/bash
#
# Locate the Windows Driver Kit payload and the Windows SDK, and export the
# paths the driver builds need.  Sourced by build-drivers.sh and by the
# per-driver build scripts under Windows/drivers.
#
# WDK payload layout (the extracted nupkg, or a real WDK install):
#   $WDKN/Include/<ver>/km            kernel headers
#   $WDKN/Include/wdf/kmdf/<ver>      KMDF headers
#   $WDKN/Lib/<ver>/km/ARM64          ARM64 import libraries
#   $WDKN/Lib/wdf/kmdf/ARM64/<ver>    KMDF import libraries
#
set -euo pipefail

# Convert a POSIX path to a Windows path on WSL or Git Bash/MSYS.
to_win_path() {
    if command -v wslpath >/dev/null 2>&1; then
        wslpath -w "$1"
    elif command -v cygpath >/dev/null 2>&1; then
        cygpath -w "$1"
    else
        echo "$1"
    fi
}

# On Git Bash/MSYS, clang-cl and lld-link are native Windows binaries; keep
# forward-slash Windows paths (C:/...) so -I / -Fo / -libpath flags never get
# mangled by MSYS path conversion.
to_tool_path() {
    if [ -n "${MSYSTEM:-}" ] && command -v cygpath >/dev/null 2>&1; then
        cygpath -m "$1"
    else
        echo "$1"
    fi
}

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
        "/c/Program Files (x86)/Windows Kits/10" \
        "/c/Program Files/Windows Kits/10" \
        "$ROOT/third_party/wdk-arm64" \
        "${HOME:-/root}/wdk-arm64" \
        "/mnt/c/wdk-arm64" \
        "/c/wdk-arm64"
    do
        [ -d "$candidate/Include" ] || continue
        if ls "$candidate"/Include/*/km >/dev/null 2>&1; then
            echo "$candidate"
            return 0
        fi
    done

    return 1
}

WDKN="$(to_tool_path "$(find_wdk)")" || {
    echo "error: no WDK payload found." >&2
    echo "       Set WDK_ROOT to a directory that has Include/<ver>/km and" >&2
    echo "       Lib/<ver>/km/ARM64, or install the WDK." >&2
    exit 1
}
export WDKN

# The Windows SDK that ships the shared headers (spb.h, reshub.h, vhf.h) and
# the VC headers clang needs.  SDK_ROOT and VC_ROOT may be preset by the caller
# (for example GitHub Actions on windows-latest).
if [ -n "${SDK_ROOT:-}" ] && [ -d "$SDK_ROOT/shared" ]; then
    SDK_ROOT="${SDK_ROOT%/}"
else
    SDK_ROOT="$(ls -d \
        /mnt/c/Program\ Files\ \(x86\)/Windows\ Kits/10/Include/*/ \
        /c/Program\ Files\ \(x86\)/Windows\ Kits/10/Include/*/ 2>/dev/null | sort -V | tail -1 || true)"
    SDK_ROOT="${SDK_ROOT%/}"
fi
if [ -z "$SDK_ROOT" ] || [ ! -d "$SDK_ROOT/shared" ]; then
    echo "error: Windows SDK headers not found under ${SDK_ROOT:-<unset>} (set SDK_ROOT)" >&2
    exit 1
fi
SDK_ROOT="$(to_tool_path "$SDK_ROOT")"
export SDK_ROOT

if [ -z "${VC_ROOT:-}" ] || [ ! -d "$VC_ROOT/include" ]; then
    VC_ROOT="/mnt/c/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/Tools/MSVC/14.51.36231"
fi
if [ ! -d "$VC_ROOT/include" ]; then
    VC_ROOT="$(ls -d \
        /mnt/c/Program\ Files\ \(x86\)/Microsoft\ Visual\ Studio/*/BuildTools/VC/Tools/MSVC/*/ \
        /c/Program\ Files/Microsoft\ Visual\ Studio/*/*/VC/Tools/MSVC/*/ \
        /c/Program\ Files\ \(x86\)/Microsoft\ Visual\ Studio/*/*/VC/Tools/MSVC/*/ 2>/dev/null | sort -V | tail -1 || true)"
    VC_ROOT="${VC_ROOT%/}"
fi
if [ -z "$VC_ROOT" ] || [ ! -d "$VC_ROOT/include" ]; then
    echo "error: MSVC headers not found (set VC_ROOT)" >&2
    exit 1
fi
VC_ROOT="$(to_tool_path "$VC_ROOT")"
export VC_ROOT

WDK_VER="$(ls "$WDKN/Include" | grep -E '^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$' | sort -V | tail -1)"
export WDK_VER

# The KMDF version the drivers are built against.  1.33 is what the Wi-Fi
# driver needs; the simpler drivers work with 1.31 as well.
KMDF_VER="${KMDF_VER:-1.33}"
export KMDF_VER

# Link an ARM64 KMDF kernel driver (.sys).  Uses Microsoft link.exe when
# available (emits NOT_PAGED section characteristics, DISCARDABLE INIT, and
# clean FxDriverEntry -> WDFLDR.SYS binding), with lld-link -driver fallback.
link_kernel_driver() {
    local out_sys="$1"
    shift

    local msvc_link="$VC_ROOT/bin/Hostx64/x64/link.exe"
    if [ -x "$msvc_link" ]; then
        local win_args=()
        local stage_dir=""
        local idx=0
        local a p
        for a in "$@"; do
            case "$a" in
                -out:*)
                    p="$(to_win_path "${a#-out:}")"
                    win_args+=("/OUT:$p")
                    ;;
                -libpath:*)
                    p="$(to_win_path "${a#-libpath:}")"
                    if [ "${#p}" -gt 180 ] && [ -d /mnt/c ] && [ -x /mnt/c/Windows/System32/cmd.exe ]; then
                        if [ -z "$stage_dir" ]; then
                            local tmp_win
                            tmp_win="$( (cd /mnt/c && /mnt/c/Windows/System32/cmd.exe /d /c echo '%LOCALAPPDATA%\Temp') 2>/dev/null | tr -d '\r\n')"
                            stage_dir="${tmp_win}\\edk2_wdk_$$"
                            (cd /mnt/c && /mnt/c/Windows/System32/cmd.exe /d /c mkdir "$stage_dir") >/dev/null 2>&1 || true
                        fi
                        idx=$((idx + 1))
                        local j="${stage_dir}\\l${idx}"
                        (cd /mnt/c && /mnt/c/Windows/System32/cmd.exe /d /c mklink /J "$j" "$p") >/dev/null
                        p="$j"
                    fi
                    win_args+=("/LIBPATH:$p")
                    ;;
                /mnt/*|[A-Za-z]:/*|/*)
                    p="$(to_win_path "$a")"
                    win_args+=("$p")
                    ;;
                *)
                    win_args+=("$a")
                    ;;
            esac
        done
        local rc=0
        "$msvc_link" /NOLOGO /DRIVER /SUBSYSTEM:NATIVE,10.00 /MACHINE:ARM64 \
            /ENTRY:FxDriverEntry /NODEFAULTLIB /RELEASE \
            "/OUT:$(to_win_path "$out_sys")" "${win_args[@]}" || rc=$?
        if [ -n "$stage_dir" ]; then
            local k
            for k in $(seq 1 "$idx"); do
                (cd /mnt/c && /mnt/c/Windows/System32/cmd.exe /d /c rmdir "${stage_dir}\\l${k}") >/dev/null 2>&1 || true
            done
            (cd /mnt/c && /mnt/c/Windows/System32/cmd.exe /d /c rmdir "$stage_dir") >/dev/null 2>&1 || true
        fi
        return $rc
    else
        lld-link -nologo -driver -subsystem:native,10.00 -osversion:10.0 -tsaware:no \
            -machine:arm64 -entry:FxDriverEntry -nodefaultlib -release \
            -out:"$out_sys" "$@"
    fi
}
