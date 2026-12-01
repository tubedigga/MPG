# Sample Glitch — 2-pad clip app

Chassis: sample-base. App: `sample_glitch`. FW **1.4**.  
Stock map reference: Akai *MPC Sample User Guide v1.4.0 (RevA)*.

## Rebuild

```sh
./scripts/mac-rebuild-sample-base.sh
```

Host tests: `make -C tests/host`

## Independent modes (do not cross-latch)

| System | Control | Behaviour |
| --- | --- | --- |
| **Launch** | Shift+Chop | ONE SHOT (release does not gate off) vs NOTE ON (gate while held). Never mutates sample loop or amp shape. |
| **Sample loop** | Loop button (cycle) | ONE-SHOT → FWD → PING → WRAP → SCRUB. Live param push only — no retrigger / amp / launch change. |
| **Env loop** | Amp page Shift+K1 | ADSR → ENV LOOP AD → ENV LOOP. Uses real A/D/S/R; no sustain=0 hack on pad play. |

## Sample Select

- Opens stock `Samples/` only (full-screen large list).
- Wheel scroll = move list (no preview load).
- Wheel click = enter folder / `..` back, or load WAV onto focused pad.
- No Up/Enter/Load soft chrome — soft buttons exit to SAMPLE.

## Layout (~2″ screen)

Soft chips under B1–B3 (page + dots) → waveform → mid status/graph (large) → knob strip (large abbreviated values once).

| Mode | Mid |
| --- | --- |
| AMP | Large ADSR graph + env-loop label |
| FILTER | Large LP sweep |
| PLAY/CHOP | Single highlighted sample-loop mode; launch on second line |
| else | Large ONE SHOT / NOTE ON badge |

## Soft columns (SAMPLE)

| Soft | Pages |
| --- | --- |
| B1 | TRIM · MIX · AMP |
| B2 | TUNE · PLAY |
| B3 | FILT · FENV |

Tune: SEM / FIN / OCT. Amp: full ADSR (+ Shift release / env shape). Filter: audible LP + reso; K3 = Env Depth.
