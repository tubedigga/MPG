# Sample Glitch — SAMPLE SD autorun path

**Status:** first hardware-proof package ready for Ash on the iMac.  
**Chassis chosen:** **sample-base (AGPL)** — not pygame, not EPICYCLE.  
**Cloud build:** sample-base / JUCE aarch64 **could not be built** in the agent env (Docker up, but `linux/arm64` containers hit qemu `exec format error`). Proof package uses the official **sample-base v0.1.0** release binary with `--app starter`.

---

## What you get

| Deliverable | Where |
| --- | --- |
| SD root layout | Repo `packaging/sd-root/` and zip `artifacts/sample-glitch-autorun-sd-root.zip` |
| Mac deploy | `scripts/deploy-to-sd.sh` → **`/Volumes/MPC Sample/`** (overwrites `autorun/` + `autorun.sh`) |
| Sample Glitch App scaffold | `src/sample_glitch/` (Hello + 2-pad tone emphasis; needs Mac Docker build) |
| This doc | Project store + repo |

On device the proof shows **Hello**, plays **sine tones on pad hits**, stops stock via sample-base’s session unit, **wheel push** returns to stock.

---

## Firmware: 1.3 vs 1.4

| | **1.3.0.12** | **1.4.0.7 / 1.4.0.8** |
| --- | --- | --- |
| How autorun starts | Stock runs `autorun/autorun.sh` when `autorun.check` matches salted SHA-256 of `autorun.json` + `autorun.sh` | Developer Mode on; stock offers top-level **`autorun.sh`**; Yes runs it |
| This proof zip | **Works** (binary + `sd-worker` pin stock hash `b6584cba…`) | **Will not start** — v0.1.0 worker rejects unknown stock; rebuild from current sample-base |
| Top `autorun.sh` | Harmless if present | Required (we ship sample-base `install/top-autorun.sh`) |
| Dev Mode | Not required for card autorun | **Required** — SHIFT+Pad 8 → Dev Enhancements (Beta) → Developer Mode |
| Audio / drivers | sample-base may load helper modules | Stay **44.1 kHz**; custom kernel modules generally unavailable |

**Recommendation for first proof:** stay on **1.3.0.12**. Move to 1.4 only after a Mac Docker rebuild of current sample-base (or Sample Glitch) that includes the multi-firmware `sd-worker.sh`.

Do not hand-edit files inside a signed `autorun/` tree on 1.3 without regenerating `autorun.check`.

---

## Exact steps — Ash on iMac

### A. Deploy the hardware-proof zip (today)

1. Mount the microSD. Volume name must be **`MPC Sample`** so the path is:
   ```text
   /Volumes/MPC Sample/
   ```
2. Get the tree (either):
   - Clone/pull **tubedigga/MPG** branch with `packaging/sd-root/`, **or**
   - Unzip Project store  
     `/cursor/stores/bc-08768da7-ef8f-455b-a4fc-b3fb9991f659/artifacts/sample-glitch-autorun-sd-root.zip`
3. From the MPG checkout:
   ```sh
   chmod +x scripts/deploy-to-sd.sh
   ./scripts/deploy-to-sd.sh
   ```
   Override volume only if needed: `MPC_SAMPLE_VOLUME='MPC Sample' ./scripts/deploy-to-sd.sh`
4. Script **deletes and replaces** existing `/Volumes/MPC Sample/autorun` and `autorun.sh` (confirmed OK).
5. Eject the card in Finder. Insert in SAMPLE. Power on.
6. Stock boots, then sample-base **starter** takes over: Hello screen; hit pads for tones.
7. **Push the wheel** → stock until next boot. Remove/rename `autorun` (+ `autorun.sh`) to uninstall.

### B. Rebuild Sample Glitch binary for 1.4 (when ready)

Needs **Docker Desktop** on the iMac (sample-base’s official path).

```sh
cd /path/to/MPG
git submodule add https://github.com/keremimo/sample-base.git base   # once
git submodule update --init
./scripts/build-sample-glitch.sh
./scripts/pack-sd-from-binary.sh build/sample-glitch
./scripts/deploy-to-sd.sh
```

On 1.4: enable Developer Mode first; answer **Yes** when stock asks to run the card script.

### C. Optional: zip without git

```sh
./scripts/package-sd-zip.sh
# → dist/sample-glitch-autorun-sd-root.zip
```

---

## Blockers (agent env)

| Blocker | Impact | Workaround |
| --- | --- | --- |
| No working aarch64 userspace (qemu exec format error) | Cannot compile JUCE/sample-base here | Ship upstream v0.1.0 binary; Ash builds on Mac |
| Docker daemon not systemd-managed | Had to start `dockerd` manually | Mac Docker Desktop is the real build host |
| GitHub push may 403 on tubedigga/MPG | Repo delivery | Store zip + docs under Project agent store |
| v0.1.0 = 1.3.0.12 only | 1.4 proof blocked until rebuild | Documented above |

Minimal pure-C aarch64 fallback was **not** required: sample-base release binary already proves display + pads. Prefer staying on sample-base for drivers (DRM panel, ALSA, surface MIDI, stock recovery).

---

## Layout on the card after deploy

```text
/Volumes/MPC Sample/
  autorun.sh                 # 1.4 top launcher (SAMPLE_BASE_TOP_AUTORUN)
  autorun/
    autorun.sh               # chains to sample-base/sd-boot.sh
    autorun.json
    autorun.check            # 1.3 salted digest — do not edit
    sample-base/
      sample-base            # aarch64 ELF (v0.1.0)
      app                    # "starter" in this proof
      sd-boot.sh
      sd-worker.sh           # stops ac50, runs app from /run
      restore-stock.sh
      SHA256SUMS
      VERSION
  licenses/                  # AGPL / JUCE / third_party
  README-SAMPLE-GLITCH.txt
```

---

## Product notes

- First vertical slice remains **2-pad clip architecture** (edit / seq / launch quant) — this package is only the **boot + Hello + pad tone** gate.
- Closed OSes (SampQOL, DFOS, MPC Simple) stay UX references only.
- USB-C live deploy (`device.py`) is next once SSH/Dev Mode workflow is comfortable.

**Abandoned:** pygame host feeler; EPICYCLE.
