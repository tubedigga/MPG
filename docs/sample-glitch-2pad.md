# Sample Glitch — 2-pad clip app

Chassis: sample-base. App: `sample_glitch`. FW **1.4**.  
Stock map reference: Akai *MPC Sample User Guide v1.4.0 (RevA)* (Project store PDF).

## Real vs stub

| Feature | Status |
| --- | --- |
| **SAMPLE + SEQ** primary modes (hardware buttons, lit) | **Real** |
| Soft B1/B2/B3 stock columns: Trim/Mix/Amp · Tune/Play · Filt/FiltEnv | **Real** |
| Soft chips = **current** page row (not forever TRIM/ENV/PITCH footer) | **Real** |
| Shift+soft secondaries (Loop Lock / Launch / FiltEnv) | **Real** |
| Bottom screen = active-page K1/K2/K3 labels only | **Real** |
| Live knob→voice param push (no retrigger/choke) | **Real** |
| Soft B1/B2/B3 Seq: BRACE / ZOOM / LOCK | **Real** |
| Seq full-screen single-lane grid (no waveform) | **Real** |
| Wheel hover + press = toggle note (**pads never enter notes**) | **Real** |
| **Erase alone = reserved** (does not erase step) | **Real** |
| **Erase+SEQ** = clear entire focused lane | **Real** |
| Multi-select / copy / paste | **Deferred** |
| Zoom/scroll (Shift+wheel / 16 LVL+wheel / K3) | **Real** |
| SAMPLE pads: ONE SHOT default · Shift+Chop NOTE ON (visible) | **Real** |
| Hold SAMPLE+pad = select without trigger | **Real** |
| SAMPLE pads never launch the sequencer | **Real** |
| Seq pads: clip launch only (never note entry) | **Real** |
| Each pad has its own sequencer lane | **Real** |
| Shift+Pad2/3/6/7 stock length/speed **only** (never page cycle) | **Real** |
| Launch modes: **clip** / one-shot / gate · envelopes apply | **Real** |
| Mode/focus never stops other pads’ clips | **Real** |
| Sample Select / Shift+Sample Select / Project | **Real** |
| Wheel press claimed (no stock exit) | **Real** |
| Delay/reverb / true granular / FX DSP / audio record | **Stub / not built** |

## SAMPLE soft map (stock-aligned)

| Soft | Cycles |
| --- | --- |
| **B1** | Trim → Mix → Amp Env |
| **B2** | Tune (±72 st) → Play/Launch |
| **B3** | Filter → Filt Env |
| **CHOP** | Hardware toggle (slice start/end + loop mode) |

Shift+B1 Loop Lock · Shift+B2 Play+cycle launch · Shift+B3 Filt Env.

### Active-page knobs (examples)

| Page | K1 | K2 | K3 |
| --- | --- | --- | --- |
| Trim | Start | End | Loop point |
| Amp Env | Attack | Decay | AmpLoop (glitch) |
| Tune | Semi ±72 | Fine | Pitch |
| Filter | Cutoff | Reso | Type/amount |
| Play | Launch mode | Loop mode | Quant |

## Control map

| Control | Action |
| --- | --- |
| **SAMPLE** | Primary Sample mode (lit). Pad = select only. |
| **SEQ** | Primary Seq mode (lit). |
| **B1 / B2 / B3** | Sample: cycle column pages · Seq: BRACE\|ZOOM\|LOCK |
| Pad 1–2 | SAMPLE: one-shot / NOTE ON play · hold SAMPLE+pad: select · SEQ: **clip launch only** |
| Shift+Chop | Toggle NOTE ON (gate) for focused pad — on-screen badge |
| Wheel | Seq: hover step · Shift/16LVL+wheel: zoom · Sample: pitch nudge |
| Wheel press | Seq: **toggle note** · Shift+press: arm step locks |
| **Erase** | **Reserved** alone |
| **Erase + SEQ** | Clear **all** notes on focused pad lane |
| Shift+Pad2 / 3 | Half / double focused clip length (**only**) |
| Shift+Pad6 / 7 | Half / double focused clip speed (**only**) |

### Pending Ash
- Multi-select / copy / paste (deferred)
- Confirm step locks vs pad defaults (**assumed SEQ+LOCK only**)

Host tests: `make -C tests/host`
