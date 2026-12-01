# Sample Glitch — 2-pad clip app

Chassis: sample-base. App: `sample_glitch`. FW **1.4**.  
Stock map reference: Akai *MPC Sample User Guide v1.4.0 (RevA)* (Project store PDF).

## Real vs stub

| Feature | Status |
| --- | --- |
| **SAMPLE + SEQ** primary modes (hardware buttons, lit) | **Real** |
| Soft B1/B2/B3 Sample: TRIM/ENV/PITCH · FILT/CHOP/LAUNCH | **Real** (press SAMPLE again to flip bank) |
| Soft B1/B2/B3 Seq: BRACE / ZOOM / STEP | **Real** |
| Seq full-screen single-lane grid (no waveform) | **Real** |
| Wheel hover + press = add/toggle note | **Real** |
| Erase = erase hovered step · Erase+SEQ = clear lane | **Real** |
| Zoom/scroll (Shift+wheel / 16 LVL+wheel / K3) | **Real** |
| Sample mode: pad selects without triggering (Sample lit) | **Real** |
| Each pad has its own sequencer lane | **Real** |
| Shift+Pad2/3/6/7 stock length/speed **only** (never page cycle) | **Real** |
| Launch modes: **clip** / one-shot / gate · envelopes apply | **Real** |
| Mode/focus never stops other pads’ clips | **Real** |
| Sample Select / Shift+Sample Select / Project | **Real** |
| Wheel press claimed (no stock exit) | **Real** |
| Delay/reverb / true granular / FX DSP / audio record | **Stub / not built** |

## Control map

| Control | Action |
| --- | --- |
| **SAMPLE** | Primary Sample mode (lit). Re-press flips soft bank. Pad = select only. |
| **SEQ** | Primary Seq mode (lit). Full-screen grid for focused pad’s lane. |
| **B1 / B2 / B3** | Sample: TRIM\|ENV\|PITCH or FILT\|CHOP\|LAUNCH · Seq: BRACE\|ZOOM\|STEP |
| Pad 1–2 | Sample: select · Seq: launch clip (notes via wheel) · Pad Bank: select w/o trigger |
| Wheel | Seq: hover step · Shift/16LVL+wheel: zoom · Sample: pitch nudge |
| Wheel press | Seq: toggle note at hover · Shift+press: arm step locks |
| **Erase** | Erase hovered step note |
| **Erase + SEQ** | Clear all notes on focused pad lane |
| Shift+Pad2 / 3 | Half / double focused clip length (**only**) |
| Shift+Pad6 / 7 | Half / double focused clip speed (**only**) |
| Shift+Pad16 / Pad FX | PROJECT |
| Sample Select | SD browse/import |
| Shift+Sample Select | Save focused sample WAV → `MPG/samples/` |
| LOOP | Launch mode (clip/gate/one-shot) · on ENV/CHOP/FILT or Shift: sample loop |

### Pending Ash
- In Seq: pad presses step-record **or** wheel-only? (**implemented: wheel-only notes; pad = launch**)
- Confirm step locks vs pad defaults (**assumed step-only overrides**)

Host tests: `make -C tests/host`
