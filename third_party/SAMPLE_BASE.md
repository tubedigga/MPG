# sample-base chassis

- Upstream: https://github.com/keremimo/sample-base
- Licence: AGPL-3.0-only
- Hardware-proof binary in `packaging/sd-root/`: **v0.1.0** release, run as `--app starter`
- Firmware support of that binary: **1.3.0.12 only** (sd-worker checks stock hash `b6584cba…`)
- For 1.4.0.7 / 1.4.0.8: build current sample-base (or this repo’s Sample Glitch app) on a Mac with Docker via `./build.sh` / `./scripts/build-sample-glitch.sh`, then re-pack SD root

Do not vendor SampQOL / DFOS / MPC Simple.
