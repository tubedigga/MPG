#!/usr/bin/env bash
# Mac (Docker Desktop) — build Sample Glitch (or upstream starter) for FW 1.4 and deploy.
# Cloud agents cannot qemu-build aarch64 (exec format error).
set -euo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
MODE="${1:-sample_glitch}" # sample_glitch | starter

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "Run this on the iMac with Docker Desktop." >&2
  exit 1
fi
command -v docker >/dev/null || { echo "Install/start Docker Desktop first." >&2; exit 1; }
command -v git >/dev/null
command -v python3 >/dev/null

git -C "$ROOT" submodule update --init --recursive
python3 "$ROOT/scripts/gen-demo-wavs.py"

# Wipe host/Docker-mixed objects before aarch64 link. Accidental native Mac
# g++/cc into build/obj leaves Mach-O .o files; Docker then fails with
# "file format not recognized" at collect2/ld.
wipe_stale_build() {
  local dir="$1"
  shift
  echo "=== Cleaning stale build artifacts in $dir ==="
  (
    cd "$dir"
    rm -rf build/obj "$@"
  )
}

if [[ "$MODE" == "starter" ]]; then
  WORK="${SAMPLE_BASE_BUILD_DIR:-$HOME/sample-base-build}"
  echo "=== Starter Hello fallback via upstream sample-base ==="
  if [[ ! -d "$WORK/.git" ]]; then
    git clone https://github.com/keremimo/sample-base.git "$WORK"
  else
    git -C "$WORK" fetch origin
    git -C "$WORK" checkout main
    git -C "$WORK" pull --ff-only origin main
  fi
  wipe_stale_build "$WORK" build/sample-base build/sample-base.release
  (
    cd "$WORK"
    ./build.sh
    test -x build/sample-base
    cp -f build/sample-base build/sample-base.release
    docker run --rm --platform linux/arm64 -v "$WORK:/work" -w /work sample-base-builder \
      strip --strip-unneeded build/sample-base.release || strip build/sample-base.release || true
  )
  python3 "$ROOT/scripts/pack-sd-from-binary.py" \
    "$WORK/build/sample-base.release" \
    --app starter \
    --version "sample-base-$(git -C "$WORK" rev-parse --short=12 HEAD)-1.4"
else
  echo "=== Sample Glitch 2-pad app (sample-base submodule) ==="
  wipe_stale_build "$ROOT" build/sample-glitch
  chmod +x "$ROOT/scripts/build-sample-glitch.sh"
  "$ROOT/scripts/build-sample-glitch.sh"
  test -x "$ROOT/build/sample-glitch"
  docker run --rm --platform linux/arm64 -v "$ROOT:/work" -w /work sample-base-builder \
    strip --strip-unneeded build/sample-glitch || true
  python3 "$ROOT/scripts/pack-sd-from-binary.py" \
    "$ROOT/build/sample-glitch" \
    --app sample_glitch \
    --version "sample-glitch-$(git -C "$ROOT" rev-parse --short=12 HEAD)"
fi

"$ROOT/scripts/check-sd-card.sh" || true
"$ROOT/scripts/deploy-to-sd.sh"

echo
echo "Eject card → SAMPLE → power on → Developer Mode → Yes."
if [[ "$MODE" == "starter" ]]; then
  echo "Expect Hello + pad tones."
else
  echo "Expect Sample Glitch: pads 1–2, Sample Select browses Samples/."
fi
echo "Wheel push → stock."
echo "Volume name may be MPC SAMPLE or MPC Sample — deploy resolves both."
echo "If still stock: ssh root@192.168.155.1  then  cat /run/sample-base-sd.log"
echo
echo "Usage: $0 [sample_glitch|starter]"
echo "Need Docker on PATH (open Docker Desktop first)."
