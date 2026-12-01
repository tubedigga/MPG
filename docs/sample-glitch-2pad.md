# Sample Glitch — 2-pad clip app

Chassis: sample-base. App: `sample_glitch`. FW **1.4**.  
Stock map reference: Akai *MPC Sample User Guide v1.4.0 (RevA)* (Project store PDF).

## Real vs stub

| Feature | Status |
| --- | --- |
| Per-pad clip lanes + live orange playhead | **Real** |
| Full pages: **SEQ → TRIM → PITCH → CHOP → ENVS** | **Real** (prefer **B1 EDIT / B2 CHOP / B3 SEQ**; Shift+Pad1 cycle secondary) |
| Seq page: waveform + notes + playhead together | **Real** |
| Zoom + scroll (K3 / Shift+wheel / hold 16 LVL+wheel) | **Real** |
| Loop brace (K1/K2 on Seq/Chop) — clip always loops brace | **Real** |
| Mode/focus never stops other pads’ clips | **Real** |
| Shift+Pad2/3 half/double **focused** clip length | **Real** (stock HALF/DOUBLE SEQ) |
| Shift+Pad6/7 half/double **focused** clip speed | **Real** (stock HALF/DOUBLE SPEED) |
| Wheel press arms step; knobs write **step locks** (else pad defaults) | **Real** (assumed step-only overrides) |
| Pitch ±72 st, LoopAD amp/filter envs, sample loop modes | **Real** |
| Sample Select = SD browse/import (`Samples/` first) | **Real** |
| Shift+Sample Select = SAVE SAMPLE → `MPG/samples/` | **Real** |
| Shift+Pad16 / Pad FX = PROJECT (B1 save / B2 load / B3 new) | **Real** |
| Wheel press claimed (no stock exit) | **Real** |
| Delay/reverb / true granular / FX DSP / audio record | **Stub / not built** |

## Stock-aligned control map

| Control | Action |
| --- | --- |
| **B1 / B2 / B3** | Soft menu **EDIT / CHOP / SEQ** (on Seq: B2 = toggle step). Preferred page nav. |
| Pad 1–2 | Launch clip (Perform) · Seq: note entry only (no launch; no audition if clip playing) |
| Shift+Pad1 | Cycle pages for focused pad (**secondary**; never length/speed) |
| Shift+Pad2 / 3 | Half / double **focused** clip length **only** (never cycles pages) |
| Shift+Pad6 / 7 | Half / double **focused** clip speed **only** (never cycles pages) |
| Shift+Pad16 | PROJECT page |
| Sample Select | SD browser/import onto focused pad |
| Shift+Sample Select | Save focused sample WAV to `MPG/samples/` |
| SEQ / CHOP | Jump to Seq / Chop pages |
| LOOP | Launch mode · on Chop/Envs or Shift: sample loop mode |
| Pad FX | PROJECT (2-pad fallback for Pad16) |
| Data wheel | Seq: step (+auto-scroll) · Shift/16LVL+wheel: zoom · else pitch ±1 |
| Wheel press | Seq: arm step for param locks |
| K1/K2/K3 | Labeled per page; if step armed → write step locks |

Pending Ash: final soft-button menu design; confirm step locks vs pad defaults (**assumed yes**).

Host tests: `make -C tests/host`
