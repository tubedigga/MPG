# Sample Glitch — 2-pad clip app

Chassis: sample-base. App name: `sample_glitch`. FW **1.4**.

## Pads 1–2 (identical architecture)

Each pad is a clip cell: one sample, waveform edit, one-lane sequencer, launch mode.

| Control | Action |
| --- | --- |
| Pad 1 / 2 | Perform/Edit: launch per mode · **Seq: note entry** (toggle step at wheel cursor on that pad’s lane) |
| Shift + pad | Focus pad + cycle **Perform → Seq → Edit** (Seq first = note entry) |
| Data wheel | Seq: scroll step · −/+ also nudge step · Edit: pitch · **press temporarily disabled** (no stock exit; status toast only) |
| Sample Select | Browser (stock `Samples/` first) |
| SAMPLE | Global page (tempo + launch quant) |
| LOOP | Cycle launch mode on focused pad |
| SEQ | Sequencer page |
| CHOP | Sample edit page |
| − / + | Seq: half/double length · Global: tempo · else quant |
| PLAY / STOP | Master clock |
| MUTE | Mute focused clip lane |
| K1 / K2 / K3 | Start / end / pitch (or global tempo/quant) |
| Wheel | Browser cursor · seq step · pitch |
| Fader | Pad level |
| Wheel push | Return to stock (runtime) |

## Sound

Micro-sound first: huge pitch (±72 st via params), looping amp/filter envs, extreme loop modes (forward / ping-pong / wrap / scrub). Delay/reverb stubs only.

## Build / deploy (iMac)

```sh
git submodule update --init
./scripts/mac-rebuild-sample-base.sh     # Docker linux/arm64 → deploy
./scripts/check-sd-card.sh
```

Host-only tests: `make -C tests/host`
