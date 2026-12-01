# Sample Glitch — 2-pad clip app

Chassis: sample-base. App name: `sample_glitch`. FW **1.4**.

## What is real (testable micro-sound slice)

| Feature | Status |
| --- | --- |
| 2 clip pads (launch, mute, quant) | **Real** |
| Seq note entry + live orange playhead | **Real** |
| Mode cycle Perform→Seq→Edit; **never stops clip/clock** | **Real** |
| Clear on-screen mode badge + knob name/value labels | **Real** |
| Micro start/end chop (K1/K2 Perform/Seq; waveform braces) | **Real** |
| Snappy/looping amp env (LoopAD; Edit K1) | **Real** |
| Looping filter env + cutoff (Edit K2; amount/move coupled) | **Real** |
| Extreme pitch **±72 st** (Perform/Edit K3; wheel ±1 st) | **Real** |
| Sample loop modes: one-shot / forward / ping-pong / wrap / scrub | **Real** (LOOP on Edit or Shift+LOOP) |
| Pad launch modes: toggle / gate / one-shot | **Real** (LOOP on Perform/Seq) |
| CHOP / Shift+pad → Edit affordance on screen | **Real** |
| Wheel press claimed (no stock exit) | **Real** (status toast only) |
| Browser + demo samples | **Real** |
| Delay / reverb mix fields | **Stub** (no DSP yet) |
| True granular engine | **Not built** (scrub is short forward loop, not grains) |

## Pads 1–2

| Control | Action |
| --- | --- |
| Pad 1 / 2 | Perform/Edit: launch · **Seq: note entry** at wheel cursor |
| Shift + pad | Focus + cycle **PERFORM → SEQ → EDIT** (badge; **clips keep playing**) |
| CHOP | Enter **EDIT** (chop/sound design) |
| LOOP | Perform/Seq: **launch** mode · Edit or Shift+LOOP: **sample loop** mode |
| Data wheel | Seq: step · Edit/Perform: pitch ±1 st · **press disabled** (no stock exit) |
| K1 / K2 / K3 | **Labeled on screen.** Perform: Start / End / Pitch±72 · Edit: AmpEnv / Filt / Pitch±72 · Seq: Start / End / Step |
| Fader | Pad level |
| SAMPLE | Global (tempo + launch quant) |
| PLAY / STOP | Master clock |
| SEQ | Sequencer page |

## Sound design intent

Micro-sound first: huge pitch (aliasing OK), looping amp/filter envelopes, extreme loop modes, tight start/end windows. Delay/reverb are stubs only.

## Build / deploy (iMac)

```sh
git submodule update --init
./scripts/mac-rebuild-sample-base.sh     # Docker linux/arm64 → deploy
./scripts/check-sd-card.sh
```

Host-only tests: `make -C tests/host`
