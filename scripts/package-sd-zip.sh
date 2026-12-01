#!/usr/bin/env bash
# Zip packaging/sd-root into dist/sample-glitch-autorun-sd-root.zip
set -euo pipefail
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
SD_ROOT="$ROOT/packaging/sd-root"
OUT_DIR="$ROOT/dist"
OUT="$OUT_DIR/sample-glitch-autorun-sd-root.zip"

[[ -d "$SD_ROOT/autorun" && -f "$SD_ROOT/autorun.sh" ]] || {
  echo "Missing $SD_ROOT/autorun or autorun.sh" >&2
  exit 1
}

mkdir -p "$OUT_DIR"
rm -f "$OUT"
(
  cd "$SD_ROOT"
  zip -qr "$OUT" autorun autorun.sh licenses README-SAMPLE-GLITCH.txt
)
shasum -a 256 "$OUT" | tee "$OUT.sha256"
ls -lh "$OUT"
