#!/usr/bin/env bash
# Diagnose Sample Glitch / sample-base autorun layout on the mounted card.
set -euo pipefail
VOLUME_NAME="${MPC_SAMPLE_VOLUME:-MPC Sample}"
V="/Volumes/${VOLUME_NAME}"

echo "=== volume ==="
ls -la "$V" || { echo "NOT MOUNTED: $V"; exit 1; }

echo
echo "=== top-level (1.4 needs autorun.sh here) ==="
ls -la "$V/autorun.sh" "$V/autorun" 2>&1 || true

echo
echo "=== head top autorun.sh ==="
if [[ -f "$V/autorun.sh" ]]; then
  head -n 20 "$V/autorun.sh"
  echo "---"
  grep -n 'SAMPLE_BASE_TOP_AUTORUN\|SAMPLE_BASE_ASKED\|autorun/autorun.sh' "$V/autorun.sh" || echo "(markers missing — wrong top script)"
else
  echo "MISSING top-level autorun.sh — on FW 1.4 stock will not start our chain after Yes."
fi

echo
echo "=== autorun/ chain ==="
ls -la "$V/autorun" 2>&1 || true
ls -la "$V/autorun/sample-base" 2>&1 || true

echo
echo "=== head autorun/autorun.sh ==="
head -n 10 "$V/autorun/autorun.sh" 2>&1 || true

echo
echo "=== app + VERSION ==="
cat "$V/autorun/sample-base/app" 2>&1 || true
cat "$V/autorun/sample-base/VERSION" 2>&1 || true

echo
echo "=== sd-worker firmware allow-list (must list three hashes for 1.4) ==="
if [[ -f "$V/autorun/sample-base/sd-worker.sh" ]]; then
  grep -nE 'EXPECTED=|b6584cba|2271252f|473fb726|Unknown stock' "$V/autorun/sample-base/sd-worker.sh" || true
  if grep -q '^EXPECTED=b6584cba' "$V/autorun/sample-base/sd-worker.sh"; then
    echo "DIAGNOSIS: 1.3.0.12-ONLY worker. On FW 1.4 Yes→stock. Redeploy fixed package."
  elif grep -q '473fb7260e597e61cc55d9d30595eb9d9aa1304ff1b88960e633ad19457dc91a' "$V/autorun/sample-base/sd-worker.sh"; then
    echo "OK: worker accepts 1.3.0.12 + 1.4.0.7 + 1.4.0.8."
  else
    echo "WARN: unexpected sd-worker.sh — inspect manually."
  fi
else
  echo "MISSING sd-worker.sh"
fi

echo
echo "=== sd-boot SAMPLE_BASE_ASKED (1.4 re-Yes) ==="
grep -n 'SAMPLE_BASE_ASKED\|sample-base-sd-started' "$V/autorun/sample-base/sd-boot.sh" 2>&1 || true

echo
echo "=== SHA256SUMS check (local) ==="
(cd "$V/autorun/sample-base" && shasum -a 256 -c SHA256SUMS) 2>&1 || true

echo
echo "=== binary ==="
file "$V/autorun/sample-base/sample-base" 2>&1 || true
ls -lh "$V/autorun/sample-base/sample-base" 2>&1 || true

echo
echo "=== autorun.check (1.3 salted digest; 1.4 ignores) ==="
wc -c "$V/autorun/autorun.check" 2>&1 || true
cat "$V/autorun/autorun.check" 2>&1 || true

echo
echo "If still Yes→stock after a fixed redeploy: USB-C SSH and read /run/sample-base-sd.log"
echo "  ssh root@192.168.155.1   # FW 1.4 Dev Mode, password on device"
echo "  cat /run/sample-base-sd.log"
