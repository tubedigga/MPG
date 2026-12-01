#!/usr/bin/env bash
# Wrapper: pack aarch64 binary into packaging/sd-root
set -euo pipefail
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
BINARY="${1:?binary path required}"
APP_NAME="${2:-sample_glitch}"
exec python3 "$ROOT/scripts/pack-sd-from-binary.py" "$BINARY" --app "$APP_NAME"
