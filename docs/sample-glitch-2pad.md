# Sample Glitch — 2-pad clip app

Chassis: sample-base. App: `sample_glitch`. FW **1.4**.  
Stock map: Akai *MPC Sample User Guide v1.4.0 (RevA)*.

## Rebuild

```sh
./scripts/mac-rebuild-sample-base.sh
```

Host tests: `make -C tests/host`

## Independent modes (no cross-latch)

| System | Control | Behaviour |
| --- | --- | --- |
| **Launch** | Shift+Chop | ONE SHOT vs NOTE ON (gate). Never mutates sample loop or amp shape. |
| **Sample loop** | Loop button | **One-shot → Forward → Ping-pong** only (Wrap/Scrub removed). |
| **Env loop** | Amp Shift+K1 | ADSR / ENV LOOP AD / ENV LOOP using real A/D/S/R. |

### Sample loop modes

| Mode | Behaviour |
| --- | --- |
| **One-shot** | Play start→end once (loop point unused). |
| **Forward** | Loop **loop-point→end** (or **start→end** when loop point sits at start). |
| **Ping-pong** | Bounce **loop-point↔end** (same region as Forward). |

Independent loop point (Trim K3 / blue) is the default return whenever looping — no separate wrap mode.

## Knob automation (stock)

| Gesture | Behaviour |
| --- | --- |
| **RECORD** (above Play) | Arm/disarm REC AUTO **without** switching SAMPLE↔SEQ — stays on the current page. While clip plays, K1–K3 writes automation on the playhead step. |
| Params | Start / end / loop point, amp A/D/S/R, semi/fine/oct, filter cut/reso/depth, filt env A/D/S. |
| **Erase + turn knob** | Clears that param across the focused pad lane. Brief white flash at the top of the graphic: `automation cleared for <param>` (~½s, does not obscure the view). |
| Playback | Step locks push live into sounding voices — no retrigger/choke. |
| Isolation | One recorded knob = one param only. Sibling lanes never latch cutoff (or other params). |

## SEQ

| Gesture | Behaviour |
| --- | --- |
| **Wheel** | Move hover / press toggles note (empty or occupied). |
| **Shift + ±** | Pick lock param. Blue bar above notes shows a **specific** yellow/color label (e.g. `amp release`, not bare `release`) plus the **large current value**. No tiny P1/P2/tempo clutter. |
| **Shift + wheel** | Manual edit of selected lock on the hover step (bars move). Empty steps OK — still works after shape softs. Amp locks write amp_* only; pitch sem/fine/oct write transpose — never pitch env. |
| **K1–K3** | Always brace start / brace end / zoom — **not** remapped during Shift. |
| Release Shift | Wheel scrolls steps again. Accidental Sample Select during Shift is blocked / leaves browser. |
| Soft **B1** | Cycle lock **shape** over the brace (ramp up → ramp down → ×2 zigzag → random) for the current lock param. |
| Soft **B2 / B3** | **Double / half** shape resolution, then re-apply over the brace. |
| Shift graphical | While Shift+param selected, step bars fill with that param’s color-coded level; notes without that lock stay default note red. |
| **Shift+DOUBLE** (Pad3) | Duplicate content inside the current brace; push following steps later; brace expands to both copies. |

## Record

**RECORD** latches (press on / press off) — not hold-only. Never stops clips. While latched in **SEQ**, any/multiple pad hits write notes into those pads’ lanes and do **not** launch/stop; clips keep playing. Launch returns when Record is pressed off. **SAMPLE** pads still trigger the sample. Knobs still write automation while latched + clip playing.

## Mute

Hold **Mute** + pad = quantized **audio** mute/unmute for that pad (multiple pads OK). Sequence/clip **keeps running**. Release Mute = normal pad behaviour. While held, soft **B2 = Mute All** (performance cut). Dry silent; delay/reverb insert tails may remain. Per-pad mute quant default = **next bar**.

## Filter isolation

Filter page CUT bar shows **filter_base** only (not live env-modulated cutoff). Recording reso/atk/dep/etc. must never move cutoff. One knob = one automation lane.

## Tap Tempo

Press **Tap Tempo** in any mode to latch a mid-screen BPM overlay; press again to dismiss. **Wheel** = ±1 BPM; **Shift+wheel** = ±0.1 BPM. Tap Tempo LED lit while open.

## Pad FX / Knob FX

| Button | Behaviour |
| --- | --- |
| **Pad FX** | Per-pad **insert editor** (toggle). Soft **B1 SLOTS / B2 PARAMS / B3 MIX**. Wheel scrolls FX catalog; click assigns into the selected slot (4 inserts). **±** reorders slots; B1 again cycles selected slot. Params automatable (RECORD). White-on-black FUI (`docs/ui-refs/`). SampQOL-style layout — refine later. |
| **Knob FX** | Stock **global send** — unimplemented for now (**never** jumps to Amp). |

Suite: Off / Delay / Reverb / Crush / Drive / Decimate / Chorus / Ring.

## Sample Select

Root = SD **`Sample Library`** (capital S, space, Library) — not empty `Samples/`. Nested folders supported. Wheel scroll previews the focused file as the **whole raw WAV** (not a short slice; not the pad’s trim/pitch/filter/FX). Wheel click enters folder / `..` / assigns WAV and shows **sample name + “assign to pad N”** on screen. **Right knob (K3)** = preview volume (labeled bottom-right) — no Shift+wheel volume. Soft **B1 Back** returns to the previous SAMPLE/SEQ screen after browse/assign.

## Layout (~2″)

Soft chips → waveform → mid status/graph → large knob values. Palette: reds/greens/oranges/yellows/blues on cool charcoal (no brown/pink). **Trim**: larger wave + **single** current loop mode (One-shot *or* Forward/Ping-pong — never sticky launch ONE SHOT under it). **Chop**: big wave, tiny loop corner only (chop points later). **Mix**: shrunk wave + mixer/VU. **Tune (B2 only page):** knobs default SEM/FIN/OCT (values above knobs only); **Shift** = pitch-env amount / ms / mode (**drop / loop / off**). Mid = pitch-env graph like amp — never a SEM/FIN/OCT dump. **Play + Pitch Env pages dropped** (ONE SHOT / NOTE ON stays Shift+Chop). **Filter (B3):** page1 wave + curve, CUT/RES/TYPE (LP/HP/BP/Notch); Shift does nothing. **FiltEnv:** A/D/shape; Shift = S/R/depth. **Shift+soft**: keep normal column chips; only real secondary is Shift+B1 Loop Lock. **Wave markers / knob strip:** if start (and end/loop) are automated on the playhead step, draw at the **live** lock position — display-only via `apply_step_locks`, no second playhead / no per-sample audio cost.
