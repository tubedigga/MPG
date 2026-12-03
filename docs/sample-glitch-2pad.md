# Sample Glitch — 16-pad Bank A clip app

Chassis: sample-base. App: `sample_glitch`. FW **1.4**.  
Stock map: Akai *MPC Sample User Guide v1.4.0 (RevA)*.  
**Pad Bank A:** all **16** pads are full sample+sequence cells (launch, focus, copy destination). Shift+pad stock shortcuts stay on their labeled pads (2/3/6/7/13/16).

## Rebuild

```sh
./scripts/mac-rebuild-sample-base.sh
```

Host tests: `make -C tests/host`

## Independent modes (no cross-latch)

| System | Control | Behaviour |
| --- | --- | --- |
| **Launch** | Shift+Chop | ONE SHOT vs NOTE ON. SAMPLE: gate while pad held. SEQ: gate for one step (note length), then amp release. Mid-screen confirm toast (~1s). Never mutates sample loop or amp shape. |
| **Sample loop** | Loop button | **One-shot → Forward → Ping-pong** only (Wrap/Scrub removed). New pads / new project default **One-shot**; loop only if a saved project set it. |
| **Reverse** | SAMPLE Shift+Loop | Toggle playback reverse (`Reverse ON` / `OFF` toast). SEQ Shift+Loop stays brace jump. |
| **Env loop** | Amp Shift+K1 | Discrete ADSR / ENV LOOP AD / ENV LOOP across full encoder travel (like Pitch Env Drop/Loop/Off). New pads / new project default **ADSR**. |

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
| **RECORD** (above Play) | Arm/disarm REC AUTO **without** switching SAMPLE↔SEQ — stays on the current page. While clip plays, K1–K3 writes continuous automation (not step-snapped). Held values stick across steps while latched. |
| Params | Start / end / loop point, amp A/D/S/R, semi/fine/oct, filter cut/reso/depth, filt env A/D/S. |
| **Erase + turn knob** | Clears that param across the focused pad lane. Brief white flash at the top of the graphic: `automation cleared for <param>` (~½s, does not obscure the view). |
| Playback | Continuous params glide between adjacent locks; discrete (type / chop / oct / vel) stay stepped. Live push into sounding voices — no retrigger/choke. |
| Isolation | One recorded knob = one param only. Sibling lanes never latch cutoff (or other params). |

## SAMPLE

| Gesture | Behaviour |
| --- | --- |
| **Hold Erase + pad** | Clear that pad’s **sample assignment** (focuses the pad; stops its voices; drops chops / library path). Sequence notes and pad voice params stay. Does **not** trigger the sample. |

## SEQ

| Gesture | Behaviour |
| --- | --- |
| **Hold Erase + pad** | Clear **all notes** on that pad’s sequence lane (focuses the pad). Does **not** launch/stop, and does **not** wipe the sample or pad voice params. Same note wipe as Erase+SEQ. |
| **Hold SEQ + pad** | Select that pad’s sequence for editing — does **not** start or stop it (mirrors hold SAMPLE + pad). Bare pad still launches/stops. |
| **Stop → Play** | Resumes pads that were launched; unlaunched pads stay stopped (no re-hit needed). |
| **Wheel** | Move hover (no wrap — stops at first/last sequence step, not brace), including while Shift is held. Press toggles a note at the hover step **with or without Shift** — hold Shift, drop a note, then set its lock with K1/K2 without releasing Shift. |
| **Shift + − / +** | Stock **undo / redo** (depth 32; Sample manual states no limit). Never cycles lock params. |
| **Shift + K1** | **PARAM SELECT** — pick lock param. Large param name in the bar next to SEQ. |
| **Shift + K2** | Write that lock’s value on the hover step (K2 label shows the value). |
| **K1–K3** | Brace start / brace end / zoom. While Shift: K1=PARAM SELECT, K2=value, K3=**ROTATE**. |
| **Shift + K3** | **ROTATE** notes+locks inside brace (left=earlier, right=later, one step/detent). Release → Zoom. |
| **Shift + Loop** | Jump zoomed view onto brace start–end (wheel can scroll off). SAMPLE Shift+Loop = reverse; Loop alone cycles sample loop. |
| Release Shift | Brace labels return. Accidental Sample Select during Shift is blocked / leaves browser. |
| Soft **B1** | Cycle lock **shape** over the brace (ramp up → ramp down → ×2 zigzag → random) for the current lock param. |
| Soft **B2 / B3** | **Double / half** shape resolution, then re-apply over the brace. |
| Shift graphical | While Shift+param selected, step bars fill with that param’s color-coded level; notes without that lock stay default note red. |
| **Shift+DOUBLE** (Pad3) | Duplicate content inside the current brace; push following steps later; brace expands to both copies. |

## Record

**RECORD** latches (press on / press off) — not hold-only. Never stops clips. While latched in **SEQ**, any/multiple pad hits write notes into those pads’ lanes and do **not** launch/stop; clips keep playing. Launch returns when Record is pressed off. **SAMPLE** pads still trigger the sample. Knobs still write automation while latched + clip playing.

## Mute

Hold **Mute** + pad = quantized **audio** mute/unmute for that pad (multiple pads OK). Sequence/clip **keeps running**. Release Mute = normal pad behaviour. While held, soft **B2 = Mute All** (performance cut). Dry silent; delay/reverb insert tails may remain. Per-pad mute quant default = **next bar**.

## Filter isolation

Filter page CUT bar shows **filter_base** only (not live env-modulated cutoff). Recording reso/type/atk/dep/etc. must never move cutoff. **TYPE** (K3) is automatable like CUT/RES. One knob = one automation lane.

## Copy (Shift+Erase)

Shift+Erase was free (bare Erase stays Erase+knob / Erase+SEQ). **Shift+Erase** copies the focused pad and latches copy — **release Shift**, then the **next pad press pastes** (does not launch and does not run Shift+pad shortcuts):

| Mode | Prompt | Copies | Leaves alone |
| --- | --- | --- | --- |
| **SAMPLE** | `copy sample` | sample (+ voice/chops) | sequence |
| **SEQ** | `copy sequence` | sequence lane | sample |

## Tap Tempo

Press **Tap Tempo** in any mode to latch a mid-screen BPM overlay; press again to dismiss. **Wheel** = ±1 BPM; **Shift+wheel** = ±0.1 BPM. Tap Tempo LED lit while open. **Shift+Tap Tempo** toggles the metronome (**Metro on** / **Metro off** confirm); audible quarter-note click while on and the clock is running.

## Pad FX / Knob FX

| Button | Behaviour |
| --- | --- |
| **Pad FX** | Per-pad **insert editor**. A short press toggles it (open, or back to the SAMPLE/SEQ screen you came from). Soft **B1 SLOTS / B2 PARAMS / B3 MIX**. Wheel scrolls FX catalog; click assigns into the selected slot (4 inserts). **±** reorders slots; B1 again cycles selected slot. Params automatable (RECORD). White-on-black FUI (`docs/ui-refs/`). SampQOL-style layout — refine later. |
| **Hold Pad FX + pad** | Select that pad’s effects — stay on Pad FX, same slots / params / mix page. Does **not** start, stop, or retrigger the clip, and does **not** run Shift+pad shortcuts (half/double and the rest). Releasing Pad FX leaves you on the new pad. A pad press **without** holding Pad FX triggers a **sample one-shot** only (live performance) — never launch/stop sequences. Only **SEQ** mode toggles clips via pad press. All **16** Bank A pads. |
| **Knob FX** | Stock **global send** — unimplemented for now (**never** jumps to Amp). |

Suite: Off / Delay / Reverb / Sample / Drive / Chorus / Ring. Sample is a real sample-and-hold (no lowpass, no interpolation). RATE runs from the engine sample rate down to 200 Hz. Old Crush and Decimate slots read as Sample.

## Sample Select

Root = SD **`Sample Library`** (capital S, space, Library) — not empty `Samples/`. Nested folders supported. Wheel scroll previews the focused file as the **whole raw WAV** (not a short slice; not the pad’s trim/pitch/filter/FX). Wheel click enters folder / `..` / assigns WAV and shows **sample name + “assign to pad N”** on screen. **Right knob (K3)** = preview volume (labeled bottom-right) — no Shift+wheel volume. Soft **B1 Back** goes up one directory; only at the Sample Library root does it leave the browser to the previous SAMPLE/SEQ screen.

## Project (Shift+Pad 16)

**Cold start** and **New project** are both blank. Every pad has no notes, no sample, and the fresh-pad defaults: sample loop one-shot, amp ADSR, filter and pitch env off, tune at zero, mix at the default level, inserts off. No demo pads or sequences are loaded — use Sample Select (or the host `load-demo` tool) to put audio on a pad. Rebuild `--self-test` calls that same load-demo path, then SAMPLE-auditions the pads (`pad_press_sample`); SEQ `pad_press` alone stays silent on empty clips.

**Save** does not write a file by itself.

- A project that has never been saved asks for a name. The wheel scrolls letters and numbers (hold Shift for capitals). Click enters the highlighted character. **− / +** moves onto a character already in the name; click replaces that character. **B2** or **Erase** deletes the last character. **Shift+B2** clears the name. **B3 Do It** saves. **B1** cancels.
- A project that already has a name asks **Overwrite** or **Save As**. The wheel moves left/right between them. Click commits. Overwrite writes the current name. Save As opens the same name screen, already filled with the current name, then saves under the edited name. That is how a project is renamed.

Files land in `MPG/projects/<name>.txt`.

## Layout (~2″)

Soft chips → waveform → mid status/graph → large knob values. **FUI:** bright white on black (`docs/ui-refs/`); red/orange only for record, alerts, FX highlight. **Trim**: larger wave + **single** current loop mode; **Shift+K1/K2** = zoom start/end (no zoom-level knob; keep zoomed marker on-screen); hold **Shift** soft labels: B1 **LpLock ON/OFF**, B2 **NORM** (normalize + toast), B3 Filter unchanged; **Shift+B1** = Loop Lock; **Shift+B2** = normalize start–end; **Shift+Pad13** = trim to start–end in RAM (library file safe; project save writes copy). **Chop**: stock-like — pad1 plays, further pads drop chops (max 16); soft EQ 2/4/8, Shift+B3 or K3 = 16. SEQ lock **chop #** picks slice per step. **Mix**: shrunk wave + mixer/VU. **Tune (B2):** SEM/FIN/OCT; **Shift** = pitch-env amount / ms / mode. **Filter (B3):** CUT/RES/TYPE; **FiltEnv** A/D/shape, Shift S/R/depth. **Pad FX:** hold + pad selects that pad’s FX without launch; Slots knobs no-op (never brace); Params labels always on; catalog hover orange. **SEQ:** lock curves stay on notes without Shift; velocity + chop # are lock params; Shift+K1/K2 = param/value (PARAM SELECT labels); Shift+/- = undo/redo. **Focused pad LED** clearly bright; unfocused pads dim. **Mute LED** only while held.
