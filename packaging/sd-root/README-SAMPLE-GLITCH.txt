Sample Glitch — first SAMPLE hardware proof (sample-base chassis)
================================================================

This SD root starts the upstream sample-base **starter** app (Hello screen +
pad sine tones). It is AGPL-3.0 via keremimo/sample-base v0.1.0.

Chassis: sample-base (AGPL). Not pygame. Not EPICYCLE.

Firmware
--------
- **1.3.0.12**: supported by this packaged binary (required for this zip).
- **1.4.0.7 / 1.4.0.8**: NOT supported by this binary. Rebuild on a Mac with
  Docker from the Sample Glitch / sample-base tree (see docs).

Install (or use scripts/deploy-to-sd.sh on the iMac)
---------------------------------------------------
1. Mount the card. Volume name: **MPC Sample** → `/Volumes/MPC Sample/`.
2. Existing `autorun/` / `autorun.sh` on the card WILL BE REPLACED (Ash OK).
3. Copy this zip's `autorun/` and `autorun.sh` to `/Volumes/MPC Sample/`.
4. Eject, insert in SAMPLE, power on.
5. On 1.3: stock runs, then starter takes over (Hello + pads).
6. Push the **wheel** to return to stock until next boot.

Source: https://github.com/keremimo/sample-base (v0.1.0 binary)
Sample Glitch product path: tubedigga/MPG
