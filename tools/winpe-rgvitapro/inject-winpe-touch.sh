#!/usr/bin/env bash
# Stage unattended / driver files onto a mounted Windows ARM64 USB installer
# on Linux or WSL.  Note: offline WinPE .inf PnP database registration still
# requires Windows DISM (inject-winpe-touch.ps1) because wimlib cannot run
# Windows driver-store offline compilation; this script stages \drivers,
# \autounattend.xml, and \EFI\Xbox360\config.ini cleanly.
set -euo pipefail

usage() {
  cat >&2 <<'EOF'
Usage: inject-winpe-touch.sh <usb-mount-point> [woa-drivers-dir] [touch-driver-dir] \
       [gamepad-driver-dir] [signer-cert] [--autounattend]
EOF
  exit 1
}

[ "$#" -ge 1 ] || usage

USB_ROOT=""
WOA_DIR=""
TOUCH_DIR=""
GAMEPAD_DIR=""
SIGNER_CERT=""
AUTO=0
pos=0
for a in "$@"; do
  if [ "$a" = "--autounattend" ]; then
    AUTO=1
    continue
  fi
  pos=$((pos + 1))
  case "$pos" in
    1) USB_ROOT="${a%/}" ;;
    2) WOA_DIR="$a" ;;
    3) TOUCH_DIR="$a" ;;
    4) GAMEPAD_DIR="$a" ;;
    5) SIGNER_CERT="$a" ;;
    *) echo "Error: unexpected argument '$a'" >&2; usage ;;
  esac
done
[ -n "$USB_ROOT" ] || usage

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

[ -d "$USB_ROOT" ] || { echo "Error: mount point '$USB_ROOT' does not exist" >&2; exit 1; }

mkdir -p "$USB_ROOT/EFI/Xbox360" "$USB_ROOT/drivers"
cp -f "$SCRIPT_DIR/config.ini" "$USB_ROOT/EFI/Xbox360/config.ini"
echo "Installed $USB_ROOT/EFI/Xbox360/config.ini"

stage_drivers() {
  dir="$1"; label="$2"
  [ -n "$dir" ] || return 0
  [ -d "$dir" ] || { echo "Error: $label directory '$dir' does not exist" >&2; exit 1; }
  cp -a "$dir/." "$USB_ROOT/drivers/"
  echo "Staged $label drivers into $USB_ROOT/drivers/"
}

stage_drivers "$WOA_DIR" "woa-rk3576"
stage_drivers "$TOUCH_DIR" "touchscreen"
stage_drivers "$GAMEPAD_DIR" "gamepad"

# The certificate the drivers were signed with.  The autounattend.xml adds the
# copy in \drivers to "Trusted Publishers" during the windowsPE pass, so the
# packages install without a prompt.  It cannot go into the "Trusted Root
# Certification Authorities" store without a confirmation a setup run cannot
# give, and the kernel does not need it: with test signing on it loads a
# driver whose image carries a signature from any certificate.
if [ -n "$SIGNER_CERT" ]; then
  [ -f "$SIGNER_CERT" ] || { echo "Error: signer certificate '$SIGNER_CERT' does not exist" >&2; exit 1; }
  cp -f "$SIGNER_CERT" "$USB_ROOT/drivers/rgvitapro-signer.cer"
  echo "Staged $SIGNER_CERT into $USB_ROOT/drivers/rgvitapro-signer.cer"
fi

if [ "$AUTO" = "1" ]; then
  cp -f "$SCRIPT_DIR/autounattend.xml" "$USB_ROOT/autounattend.xml"
  echo "Installed $USB_ROOT/autounattend.xml (verify DiskID before booting)"
fi

echo ""
echo "Reminder: For touchscreen/storage inside WinPE (boot.wim index 2) without"
echo "autounattend.xml disk automation, run inject-winpe-touch.ps1 on Windows so"
echo "DISM commits the driver store into sources\\boot.wim."
