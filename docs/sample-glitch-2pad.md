# Sample Glitch — 2-pad clip app

Chassis: sample-base. App: `sample_glitch`. FW **1.4**.  
Stock map reference: Akai *MPC Sample User Guide v1.4.0 (RevA)*.

## Rebuild

```sh
./scripts/mac-rebuild-sample-base.sh
```

## Locked model

| Mode | Behaviour |
| --- | --- |
| **SAMPLE** | Pad = sample trigger (ONE SHOT / NOTE ON via **Shift+Chop**, big on-screen state). Soft columns under B1/B2/B3 with **page name + three-dot cues**. Knob strip = live values only. Mid rect = ADSR graph / filter sweep / loop + play status. Mono choke per pad. |
| **SEQ** | Pad = launch/stop looping clip only (empty OK). Wheel notes. Soft chips BRACE/ZOOM/LOCK. |
| **Sample Select** | Opens stock `Samples/` only. Wheel scroll = preview; **wheel click = enter folder / commit WAV** to focused pad. Soft UP / ENTER / LOAD. |
| **PROJECT** | **Shift+Pad16** only. Pad FX unassigned. |

## Soft columns (SAMPLE)

| Soft | Pages (dots) |
| --- | --- |
| B1 | TRIM · MIX · AMP |
| B2 | TUNE · PLAY |
| B3 | FILT · FENV |

## Tune / Amp / Filter

- **Tune:** K1 semi · K2 fine · K3 octave. Shift+K = pitch envelope (amount / ms / off·drop·loop) for glitch + kick-from-noise.
- **Amp:** full ADSR (K1 A · K2 D · K3 S; Shift+K3 R). Graph in mid rect. Shift+K1 cycles ADSR/loop shapes.
- **Filter:** audible LP + resonance; K3 = Env Depth (not “loop”). FiltEnv = real envelope params.

Live knobs never retrigger other pads’ clips. Host tests: `make -C tests/host`.
