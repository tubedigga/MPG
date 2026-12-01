# Sample Glitch (MPG)

SAMPLE-class live glitch OS for the **Akai MPC Sample** — pad-as-clip-cell architecture.

**Chassis: [sample-base](https://github.com/keremimo/sample-base) (AGPL).**  
Not pygame. Not EPICYCLE. SD-card `autorun` only.

## Hardware-proof package (run this first)

`packaging/sd-root/` is a bootable SD layout using the upstream **sample-base v0.1.0** binary with `--app starter` (Hello screen + pad sine tones).

| Firmware | This zip |
| --- | --- |
| **1.4.0.7 / 1.4.0.8** (Ash) | Multi-FW boot scripts; redeploy then Mac rebuild if needed |
| **1.3.0.12** | Also accepted by the same worker |

### iMac deploy (volume **MPC Sample**)

```sh
cd /path/to/MPG
chmod +x scripts/deploy-to-sd.sh
./scripts/deploy-to-sd.sh
```

- Mount path: `/Volumes/MPC Sample/`
- **Overwrites** existing `autorun/` and `autorun.sh` (confirmed OK)
- Eject → insert in SAMPLE → power on → Hello + pads → **wheel push** = stock

Zip twin (also in the Project store): `dist/` via `./scripts/package-sd-zip.sh`

## Own Sample Glitch binary (Mac + Docker)

```sh
git submodule add https://github.com/keremimo/sample-base.git base   # once
git submodule update --init
./scripts/build-sample-glitch.sh          # Docker linux/arm64
./scripts/pack-sd-from-binary.sh build/sample-glitch
./scripts/deploy-to-sd.sh
```

For **FW 1.4** if redeploy still drops to stock after Yes:

```sh
./scripts/check-sd-card.sh
./scripts/mac-rebuild-sample-base.sh   # Docker Desktop on iMac
```

Cloud agents cannot aarch64-build here (qemu `exec format error`).

## Docs

- Studio steps + FW notes: keep a copy at Project `docs/sample-autorun-path.md`
- Product context: Sample Glitch 2-pad clip architecture (not SampQOL/DFOS clones)
