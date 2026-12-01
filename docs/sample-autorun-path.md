# Sample Glitch — SAMPLE SD autorun path (FW **1.4.0**)

**Chassis:** sample-base (AGPL). Not pygame / EPICYCLE.  
**Ash constraint:** stay on **firmware 1.4.0.x** (Dev Mode / SDK). Do not drop to 1.3.

**App:** `sample_glitch` (2-pad clip) once Mac-built; packaged tree may still say `starter` until rebuild.

---

## Diagnosis: Yes → stock

That is expected with the **first** proof zip:

1. FW 1.4 shows the top-level `autorun.sh` prompt (Dev Mode) — so the card *was* seen.
2. Packaged **v0.1.0 `sd-worker.sh` only allowed stock hash `b6584cba…` (1.3.0.12)**.
3. On 1.4 it printed `Unknown stock firmware; stock left running` into `/run/sample-base-sd.log` and exited; `autorun.sh` has `|| true`, so stock stays.

**Fix shipped:** current sample-base `sd-boot.sh` / `sd-worker.sh` / `restore-stock.sh` / top `autorun.sh` (hashes for **1.3.0.12 + 1.4.0.7 + 1.4.0.8**).

---

## Ash deploy — real 2-pad app

```sh
cd /path/to/MPG
git pull   # branch with Sample Glitch sources
git submodule update --init
chmod +x scripts/*.sh
# Ensure Docker is on PATH (Docker Desktop), then:
./scripts/mac-rebuild-sample-base.sh
./scripts/check-sd-card.sh
```

Card mount name may be **`MPC SAMPLE`** or `MPC Sample` — scripts accept both.

Then: eject → SAMPLE → power on → Dev Mode → **Yes**.  
Expect **Sample Glitch** (not Hello). **Sample Select** browses `Samples/`. Wheel push → stock.

Hello-only fallback: `./scripts/mac-rebuild-sample-base.sh starter`

If link fails with **file format not recognized**, wipe `build/obj` (and the binary) then rebuild — mixed Mac Mach-O / Docker ELF objects; `mac-rebuild-sample-base.sh` now cleans these first.

Redeploy without rebuild (if `packaging/sd-root` already packed):

```sh
./scripts/deploy-to-sd.sh
```

Overwrites `autorun/` + `autorun.sh`. **Keeps** stock `Samples/`. Seeds `MPG/samples/` demos.

### Samples Ash already has

See [`sample-import-paths.md`](sample-import-paths.md). Browser prefers:

1. `Samples/` (stock)
2. `samples/`
3. `MPG/samples/` (optional)
4. card top

---

## Mac Terminal — check the mounted card

```sh
./scripts/check-sd-card.sh
V=$(./scripts/resolve-mpc-volume.sh)
cat "$V/autorun/sample-base/app"   # want: sample_glitch
ls "$V/Samples" "$V/MPG/samples"
```

### SSH log if still stock

```sh
ssh root@192.168.155.1
cat /run/sample-base-sd.log
```

---

## Firmware notes (1.4 stay)

| | **1.4.0.7 / 1.4.0.8** (Ash) |
| --- | --- |
| Dev Mode | SHIFT+Pad 8 → Dev Enhancements → Developer Mode **on** |
| Launcher | Top-level **`autorun.sh`** → `autorun/autorun.sh` |
| Prompt | Stock asks each boot; **Yes** sets `SAMPLE_BASE_ASKED=1` |
| Worker | Hashes `2271252f…` (1.4.0.7) and `473fb726…` (1.4.0.8) |
| Audio | **44.1 kHz** |
| Rollback | Wheel push, or delete `autorun/` + `autorun.sh` |

---

## Layout after deploy

```text
/Volumes/MPC SAMPLE/   # or /Volumes/MPC Sample/
  autorun.sh
  autorun/sample-base/
    sample-base            # aarch64 ELF (Sample Glitch or starter)
    app                    # sample_glitch  (or starter)
    sd-boot.sh / sd-worker.sh / …
  Samples/                 # stock — browsable, not wiped
  samples/                 # optional
  MPG/samples/             # optional demos + drop folder
```

**Abandoned:** pygame feeler; EPICYCLE; recommending 1.3 for Ash.
