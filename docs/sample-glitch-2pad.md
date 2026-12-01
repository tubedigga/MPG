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
| **SAMPLE** | Pad = sample trigger (ONE SHOT / NOTE ON via Shift+Chop). Auditions **over** running clip (poly). Soft columns Trim/Mix/Amp · Tune/Play · Filter/FiltEnv; CHOP hardware; bottom = 3 knob labels; Shift+K secondaries. |
| **SEQ** | Pad = launch/stop looping clip only (empty OK). Wheel notes. |
| **Sample Select** | Opens stock `Samples/`; B2 loads focused pad. |

Live knobs never retrigger/choke clips. Host tests: `make -C tests/host`.
