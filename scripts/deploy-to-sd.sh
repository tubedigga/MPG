#!/usr/bin/env bash
# Deploy Sample Glitch SD autorun to the mounted MPC Sample card on a Mac.
# Overwrites top-level autorun/ and autorun.sh (Ash confirmed OK).
# Does NOT wipe stock Samples/ — only seeds optional MPG/samples demos.
set -euo pipefail

VOLUME_NAME="${MPC_SAMPLE_VOLUME:-MPC Sample}"
VOLUME="/Volumes/${VOLUME_NAME}"
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
SD_ROOT="${SAMPLE_GLITCH_SD_ROOT:-$ROOT/packaging/sd-root}"
EXTRAS="${SAMPLE_GLITCH_CARD_EXTRAS:-$ROOT/packaging/card-extras}"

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

APP_NAME="starter"
if [[ -f "$SD_ROOT/autorun/sample-base/app" ]]; then
  APP_NAME="$(tr -d '[:space:]' < "$SD_ROOT/autorun/sample-base/app")"
fi

echo "Deploying Sample Glitch autorun → $VOLUME"
echo "  source: $SD_ROOT"
echo "  app:    $APP_NAME"
echo "  NOTE: replacing existing autorun/ and autorun.sh if present."
echo "  NOTE: stock Samples/ on the card is left alone."

rm -rf "${VOLUME}/autorun"
rm -f "${VOLUME}/autorun.sh"
rsync -a --delete "${SD_ROOT}/autorun/" "${VOLUME}/autorun/"
rsync -a "${SD_ROOT}/autorun.sh" "${VOLUME}/autorun.sh"
if [[ -d "${SD_ROOT}/licenses" ]]; then
  rsync -a --delete "${SD_ROOT}/licenses/" "${VOLUME}/licenses/"
fi
if [[ -f "${SD_ROOT}/README-SAMPLE-GLITCH.txt" ]]; then
  rsync -a "${SD_ROOT}/README-SAMPLE-GLITCH.txt" "${VOLUME}/README-SAMPLE-GLITCH.txt"
fi

# Optional demos + README under MPG/samples (merge; never delete user files).
if [[ -d "${EXTRAS}/MPG/samples" ]]; then
  mkdir -p "${VOLUME}/MPG/samples"
  rsync -a "${EXTRAS}/MPG/samples/" "${VOLUME}/MPG/samples/"
  echo "  seeded: $VOLUME/MPG/samples/ (optional demos)"
fi

# Ensure stock Samples folder exists so the browser has a preferred root.
mkdir -p "${VOLUME}/Samples"

sync
echo "Done. Eject \"$VOLUME_NAME\", insert in SAMPLE, power on."
echo "FW 1.4: Dev Mode → Yes."
if [[ "$APP_NAME" == "sample_glitch" ]]; then
  echo "Expect Sample Glitch 2-pad clip app. Sample Select = browse Samples/."
else
  echo "Packaged app is '$APP_NAME' (Hello proof). For the real app:"
  echo "  ./scripts/mac-rebuild-sample-base.sh"
fi
echo "Wheel push → stock."
