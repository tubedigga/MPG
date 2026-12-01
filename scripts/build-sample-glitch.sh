#!/usr/bin/env bash
# Build Sample Glitch aarch64 binary via sample-base's Docker image.
# Intended host: Ash's iMac with Docker Desktop.
# Cloud agent note: linux/arm64 qemu hit "exec format error"; proof SD uses
# upstream sample-base v0.1.0 starter instead (packaging/sd-root).
set -euo pipefail
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$ROOT"

[[ -f base/base.mk ]] || {
  echo "Missing base/ submodule. Run:" >&2
  echo "  git submodule update --init --recursive" >&2
  exit 1
}
command -v docker >/dev/null || { echo "Docker required." >&2; exit 1; }

# Fetch JUCE into ./build/deps the way Melodee does (prepare on app root).
python3 - <<'PY'
from pathlib import Path
import importlib.util
root = Path('.').resolve()
spec = importlib.util.spec_from_file_location('deps', root / 'base' / 'tools' / 'dependencies.py')
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
if hasattr(mod, 'prepare'):
    mod.prepare(root)
else:
    raise SystemExit('base/tools/dependencies.py has no prepare(); update sample-base submodule')
PY

docker build --platform linux/arm64 -t sample-base-builder base/tools
docker run --rm --platform linux/arm64 -v "$ROOT:/work" -w /work sample-base-builder \
  sh -c 'make -j$(nproc) && build/sample-glitch --self-test build/test.wav'

echo "Built: $ROOT/build/sample-glitch"
echo "Next: python3 scripts/pack-sd-from-binary.py build/sample-glitch && ./scripts/deploy-to-sd.sh"
