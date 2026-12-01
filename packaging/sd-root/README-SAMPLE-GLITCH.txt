Sample Glitch — SAMPLE hardware proof (sample-base chassis)
===========================================================

Chassis: sample-base (AGPL). Binary: sample-base v0.1.0 --app starter.
Boot scripts: current sample-base install/ (accepts FW 1.3.0.12, 1.4.0.7, 1.4.0.8).

If Yes on the autorun prompt dropped you into stock: the first proof zip's
sd-worker only allowed 1.3.0.12. Redeploy this tree (overwrites autorun).

Mac:
  ./scripts/check-sd-card.sh
  ./scripts/deploy-to-sd.sh

Volume: /Volumes/MPC Sample/
