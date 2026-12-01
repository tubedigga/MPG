# Sample import / browser paths

Ash can use samples **already on the card**. The browser is not limited to an MPG folder.

## On the Mac (card mounted)

Volume: **`/Volumes/MPC SAMPLE/`** (Finder may also show `MPC Sample` — both OK)

| Folder | Role |
| --- | --- |
| `Samples/` | Stock SAMPLE layout — **preferred** browser start |
| `samples/` | Lowercase variant, also listed |
| `MPG/samples/` | Optional drop folder; deploy seeds demo WAVs here |
| *(card top)* | Browse any other folder already on the card |

Supported files: **WAV**, **AIFF/AIF** (PCM).

## On the SAMPLE

Same relative paths under the card mount (`/media/<volume-id>/…`).

## How to load

1. Put files in `Samples/` (or `samples/`, or `MPG/samples/`).
2. Boot Sample Glitch → **Sample Select** opens the browser.
3. Wheel to move, **B2 / Top Middle** to enter a folder or load onto the focused pad.
4. **B1 / Top Left** goes up a folder.
5. At card top, shortcut rows jump to `Samples *`, `samples`, `MPG/samples`.

If those folders are empty, pads keep **built-in demo** kick/glitch tones.

## Deploy note

`./scripts/deploy-to-sd.sh` overwrites `autorun/` only. It **does not** wipe `Samples/`. It merges demos into `MPG/samples/` and ensures `Samples/` exists.
