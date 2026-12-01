#!/usr/bin/env bash
# Resolve the mounted MPC SAMPLE card under /Volumes.
# Prints the absolute path. Accepts MPC Sample and MPC SAMPLE (Finder varies).
# Override with MPC_SAMPLE_VOLUME=<name> or MPC_SAMPLE_PATH=/Volumes/...
set -euo pipefail

if [[ -n "${MPC_SAMPLE_PATH:-}" ]]; then
  if [[ -d "$MPC_SAMPLE_PATH" ]]; then
    printf '%s\n' "$MPC_SAMPLE_PATH"
    exit 0
  fi
  echo "MPC_SAMPLE_PATH not a directory: $MPC_SAMPLE_PATH" >&2
  exit 1
fi

if [[ -n "${MPC_SAMPLE_VOLUME:-}" ]]; then
  cand="/Volumes/${MPC_SAMPLE_VOLUME}"
  if [[ -d "$cand" ]]; then
    printf '%s\n' "$cand"
    exit 0
  fi
  echo "MPC_SAMPLE_VOLUME not mounted: $cand" >&2
  exit 1
fi

for name in "MPC SAMPLE" "MPC Sample" "MPC sample"; do
  cand="/Volumes/${name}"
  if [[ -d "$cand" ]]; then
    printf '%s\n' "$cand"
    exit 0
  fi
done

# Case-insensitive scan of /Volumes (macOS volume label casing varies).
if [[ -d /Volumes ]]; then
  for cand in /Volumes/*; do
    base="$(basename -- "$cand")"
    lower="$(printf '%s' "$base" | tr '[:upper:]' '[:lower:]')"
    if [[ "$lower" == "mpc sample" && -d "$cand" ]]; then
      printf '%s\n' "$cand"
      exit 0
    fi
  done
fi

echo "Card not mounted under /Volumes (tried MPC SAMPLE and MPC Sample)." >&2
echo "Insert the microSD, wait for Finder, or set MPC_SAMPLE_VOLUME / MPC_SAMPLE_PATH." >&2
exit 1
