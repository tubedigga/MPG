# Sample Glitch (MPG)

SAMPLE-class live glitch OS for the **Akai MPC Sample** — pad-as-clip-cell architecture.

**Chassis: [sample-base](https://github.com/keremimo/sample-base) (AGPL).**  
Not pygame. Not EPICYCLE. SD-card `autorun` only. Stay on **FW 1.4.0.x**.

## What runs

2 identical pads (clip cells): waveform + edit, one-lane clip sequencer, launch modes
(toggle / gate / one-shot), free-running master clock, global or per-pad launch quant.
Micro-sound voice (huge pitch, looping envs, extreme loops).

**Sample browser** (Sample Select) sees existing card audio:

| Path on `/Volumes/MPC SAMPLE/` (or `MPC Sample`) | Role |
| --- | --- |
| `Samples/` | Stock SAMPLE layout (**preferred**) |
| `samples/` | Lowercase variant |
| `MPG/samples/` | Optional drop folder (demos seeded here) |
| card top | Navigate anywhere else on the card |

WAV + AIFF. Built-in demos if nothing is found.

## Mac deploy

```sh
cd /path/to/MPG
git submodule update --init
chmod +x scripts/*.sh
./scripts/mac-rebuild-sample-base.sh          # Docker → sample_glitch → SD
# or, if packaging/sd-root already has a binary:
./scripts/deploy-to-sd.sh
```

- Volume: **`/Volumes/MPC SAMPLE/`** or `MPC Sample` (overwrite `autorun/` OK; `Samples/` kept)
- Eject → SAMPLE → Dev Mode → **Yes**
- Wheel push → stock

FW 1.4 Hello-only fallback: `./scripts/mac-rebuild-sample-base.sh starter`

## Host checks (no device)

```sh
make -C tests/host
python3 scripts/gen-demo-wavs.py
```

## Docs

- `docs/sample-autorun-path.md` — FW 1.4 autorun / Yes→stock
- `docs/sample-import-paths.md` — where Ash drops / browses samples
- `docs/sample-glitch-2pad.md` — app controls
