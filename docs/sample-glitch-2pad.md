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
| **Sample loop** | Loop button | **One-shot → Fwd → Ping-pong → Wrap → Scrub** (clear labels; never “loop one shot”). |
| **Env loop** | Amp Shift+K1 | ADSR / ENV LOOP AD / ENV LOOP using real A/D/S/R. |

### Sample loop modes

| Mode | Behaviour |
| --- | --- |
| **One-shot** | Play start→end once (no loop marker). |
| **Fwd** | At end, jump to **loop point** (blue / Trim K3). |
| **Ping-pong** | Bounce between **loop point** and end. |
| **Wrap** | Continuous fractional wrap in [loop point, end]. |
| **Scrub** | Micro-loop from loop point for `loop_length_ms` (default 40 ms). |

## Knob automation (stock)

| Gesture | Behaviour |
| --- | --- |
| **SEQ RECORD** (above Play) | Arm/disarm REC AUTO. While clip plays, K1–K3 writes automation on the playhead step. |
| Params | Start / end / loop point, amp A/D/S/R, semi/fine/oct, filter cut/reso/depth, filt env A/D/S. |
| **Erase + turn knob** | Prompt `Erase [param] auto?` → **B2=YES** / **B3=NO**. Clears that param across the focused pad lane. |
| Playback | Step locks push live into sounding voices — no retrigger/choke. |

## Sample Select

Opens stock `Samples/` full-screen. Wheel scroll = list; wheel click = enter / `..` / load WAV. Softs exit (no Up/Enter/Load chrome).

## Layout (~2″)

Soft chips → waveform → mid status/graph → large knob values (SEM/FIN/OCT …).
