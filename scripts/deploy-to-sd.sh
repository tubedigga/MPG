#!/usr/bin/env bash
# Deploy Sample Glitch SD autorun to the mounted MPC Sample card on a Mac.
# Overwrites any existing top-level autorun/ and autorun.sh (Ash confirmed OK).
set -euo pipefail

VOLUME_NAME="${MPC_SAMPLE_VOLUME:-MPC Sample}"
VOLUME="/Volumes/${VOLUME_NAME}"
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
SD_ROOT="${SAMPLE_GLITCH_SD_ROOT:-$ROOT/packaging/sd-root}"

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "This deploy script is for the iMac (macOS). Found: $(uname -s)" >&2
  exit 1
fi

if [[ ! -d "$VOLUME" ]]; then
  echo "Card not mounted at: $VOLUME" >&2
  echo "Insert the microSD, wait for Finder, or set MPC_SAMPLE_VOLUME." >&2
  exit 1
fi

if [[ ! -d "$SD_ROOT/autorun" || ! -f "$SD_ROOT/autorun.sh" ]]; then
  echo "Missing SD root layout under: $SD_ROOT" >&2
  echo "Expected autorun/ and autorun.sh (see packaging/sd-root)." >&2
  exit 1
fi

echo "Deploying Sample Glitch autorun → $VOLUME"
echo "  source: $SD_ROOT"
echo "  NOTE: replacing existing autorun/ and autorun.sh if present."

# Replace whole trees (do not merge with a previous OS).
rm -rf "${VOLUME}/autorun"
rm -f "${VOLUME}/autorun.sh"
rsync -a --delete "${SD_ROOT}/autorun/" "${VOLUME}/autorun/"
rsync -a "${SD_ROOT}/autorun.sh" "${VOLUME}/autorun.sh"
# Optional licences / readme next to autorun (harmless on card)
if [[ -d "${SD_ROOT}/licenses" ]]; then
  rsync -a --delete "${SD_ROOT}/licenses/" "${VOLUME}/licenses/"
fi
if [[ -f "${SD_ROOT}/README-SAMPLE-GLITCH.txt" ]]; then
  rsync -a "${SD_ROOT}/README-SAMPLE-GLITCH.txt" "${VOLUME}/README-SAMPLE-GLITCH.txt"
fi

sync
echo "Done. Eject \"$VOLUME_NAME\", insert in SAMPLE, power on."
echo "FW 1.4: Dev Mode → Yes. Expect Hello + pads (multi-FW sd-worker)."
echo "If still stock: ./scripts/check-sd-card.sh then ./scripts/mac-rebuild-sample-base.sh"
