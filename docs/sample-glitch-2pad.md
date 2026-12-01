# Sample Glitch — 2-pad clip app

Chassis: sample-base. App: `sample_glitch`. FW **1.4**.  
Stock map reference: Akai *MPC Sample User Guide v1.4.0 (RevA)* (Project store PDF).

## Real vs stub

| Feature | Status |
| --- | --- |
| **SAMPLE + SEQ** primary modes (hardware buttons, lit) | **Real** |
| Soft B1/B2/B3 Sample: TRIM/ENV/PITCH · FILT/CHOP/LAUNCH | **Real** (press SAMPLE again to flip bank) |
| Soft B1/B2/B3 Seq: BRACE / ZOOM / LOCK | **Real** |
| Seq full-screen single-lane grid (no waveform) | **Real** |
| Wheel hover + press = toggle note (**pads never enter notes**) | **Real** |
| **Erase alone = reserved** (does not erase step) | **Real** |
| **Erase+SEQ** = clear entire focused lane | **Real** |
| **Shift+Erase** = copy selection/hover · **Shift+wheel-press** = paste | **Real** |
| **Seq-hold + wheel** = multi-select | **Real** |
| Zoom/scroll (Shift+wheel / 16 LVL+wheel / K3) | **Real** |
| Sample mode: pad selects without triggering (Sample lit) | **Real** |
| Seq pads: launch only (never note entry) | **Real** |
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
| **SEQ** | Primary Seq mode (lit). Hold + wheel = multi-select. |
| **B1 / B2 / B3** | Sample: TRIM\|ENV\|PITCH or FILT\|CHOP\|LAUNCH · Seq: BRACE\|ZOOM\|LOCK |
| Pad 1–2 | Sample: select · Seq: **launch only** (never notes) · Pad Bank: select w/o trigger |
| Wheel | Seq: hover step · Seq-hold+wheel: multi-select · Shift/16LVL+wheel: zoom |
| Wheel press | Seq: **toggle note** at hover |
| **Shift + wheel press** | **Paste** clipboard at hover (cleaner than Shift+Erase+press) |
| **Erase** | **Reserved** alone — does **not** erase hovered step |
| **Erase + SEQ** | Clear **all** notes on focused pad lane |
| **Shift + Erase** | **Copy** selection (or hovered step if no range) |
| Shift+Pad2 / 3 | Half / double focused clip length (**only**) |
| Shift+Pad6 / 7 | Half / double focused clip speed (**only**) |
| Shift+Pad16 / Pad FX | PROJECT |
| Sample Select | SD browse/import |
| Shift+Sample Select | Save focused sample WAV → `MPG/samples/` |
| LOOP | Launch mode (clip/gate/one-shot) · on ENV/CHOP/FILT or Shift: sample loop |

### Pending Ash
- Confirm step locks vs pad defaults (**assumed step-only overrides**)

Host tests: `make -C tests/host`
