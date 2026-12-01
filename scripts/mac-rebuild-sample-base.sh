#!/usr/bin/env bash
# Mac (Docker Desktop) — build current sample-base for FW 1.3 + 1.4 and pack into packaging/sd-root.
# Use this when staying on FW 1.4.0.x (Dev Mode / SDK). Cloud agents cannot qemu-build aarch64.
set -euo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
WORK="${SAMPLE_BASE_BUILD_DIR:-$HOME/sample-base-build}"

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "Run this on the iMac with Docker Desktop." >&2
  exit 1
fi
command -v docker >/dev/null || { echo "Install/start Docker Desktop first." >&2; exit 1; }
command -v git >/dev/null
command -v python3 >/dev/null

echo "=== 1) Fetch sample-base (current main = 1.3.0.12 + 1.4.0.7/1.4.0.8) ==="
if [[ ! -d "$WORK/.git" ]]; then
  git clone https://github.com/keremimo/sample-base.git "$WORK"
else
  git -C "$WORK" fetch origin
  git -C "$WORK" checkout main
  git -C "$WORK" pull --ff-only origin main
fi

echo "=== 2) Docker linux/arm64 build (official ./build.sh) ==="
(
  cd "$WORK"
  ./build.sh
  test -x build/sample-base
  # Strip a release copy like release.sh does
  cp -f build/sample-base build/sample-base.release
  docker run --rm --platform linux/arm64 -v "$WORK:/work" -w /work sample-base-builder \
    strip --strip-unneeded build/sample-base.release || strip build/sample-base.release || true
)

echo "=== 3) Ensure MPG has base/ submodule scripts for packer ==="
if [[ ! -f "$ROOT/base/device.py" ]]; then
  git -C "$ROOT" submodule update --init --recursive
fi

echo "=== 4) Pack into MPG packaging/sd-root (app=starter → Hello + pads) ==="
python3 "$ROOT/scripts/pack-sd-from-binary.py" \
  "$WORK/build/sample-base.release" \
  --app starter \
  --version "sample-base-$(git -C "$WORK" rev-parse --short=12 HEAD)-1.4"

echo "=== 5) Deploy (overwrites /Volumes/MPC Sample/autorun + autorun.sh) ==="
"$ROOT/scripts/check-sd-card.sh" || true
"$ROOT/scripts/deploy-to-sd.sh"

echo
echo "Eject card → SAMPLE → power on → Developer Mode → Yes."
echo "Expect Hello + pad tones. Wheel push → stock."
echo "If still stock: ssh root@192.168.155.1  then  cat /run/sample-base-sd.log"
