# Sample Glitch — SAMPLE SD autorun path (FW **1.4.0**)

**Chassis:** sample-base (AGPL). Not pygame / EPICYCLE.  
**Ash constraint:** stay on **firmware 1.4.0.x** (Dev Mode / SDK). Do not drop to 1.3.

---

## Diagnosis: Yes → stock

That is expected with the **first** proof zip:

1. FW 1.4 shows the top-level `autorun.sh` prompt (Dev Mode) — so the card *was* seen.
2. Packaged **v0.1.0 `sd-worker.sh` only allowed stock hash `b6584cba…` (1.3.0.12)**.
3. On 1.4 it printed `Unknown stock firmware; stock left running` into `/run/sample-base-sd.log` and exited; `autorun.sh` has `|| true`, so stock stays.

**Fix shipped:** current sample-base `sd-boot.sh` / `sd-worker.sh` / `restore-stock.sh` / top `autorun.sh` (hashes for **1.3.0.12 + 1.4.0.7 + 1.4.0.8**). Same v0.1.0 binary kept until a Mac rebuild.

If Yes→stock **after** redeploying the fixed scripts, the old binary may still fail self-test/start on 1.4 — then run the Mac Docker rebuild below.

---

## Mac Terminal — check the mounted card

```sh
ls -la "/Volumes/MPC Sample"
ls -la "/Volumes/MPC Sample/autorun.sh" "/Volumes/MPC Sample/autorun"
head -n 20 "/Volumes/MPC Sample/autorun.sh"
grep -nE 'SAMPLE_BASE_TOP_AUTORUN|SAMPLE_BASE_ASKED' "/Volumes/MPC Sample/autorun.sh"
head -n 10 "/Volumes/MPC Sample/autorun/autorun.sh"
grep -nE 'EXPECTED=|b6584cba|2271252f|473fb726|Unknown stock' \
  "/Volumes/MPC Sample/autorun/sample-base/sd-worker.sh"
grep -n SAMPLE_BASE_ASKED "/Volumes/MPC Sample/autorun/sample-base/sd-boot.sh"
cat "/Volumes/MPC Sample/autorun/sample-base/app"
(cd "/Volumes/MPC Sample/autorun/sample-base" && shasum -a 256 -c SHA256SUMS)
```

Or from an MPG checkout:

```sh
./scripts/check-sd-card.sh
```

| Symptom | Meaning |
| --- | --- |
| Missing top `autorun.sh` | 1.4 never chains into `autorun/` after Yes |
| `EXPECTED=b6584cba` only | Old 1.3-only worker → redeploy fixed package |
| Three hashes incl. `473fb726…` | Worker accepts 1.4.0.8 |
| Still stock after that | Read `/run/sample-base-sd.log` over SSH |

---

## Path A — redeploy fixed scripts (do this first, ~1 min)

Pull/unzip the updated tree, then overwrite the card:

```sh
cd /path/to/MPG   # branch cursor/sample-autorun-path-7a5c
git pull
chmod +x scripts/*.sh
./scripts/check-sd-card.sh          # should still show OLD worker before deploy
./scripts/deploy-to-sd.sh           # replaces /Volumes/MPC Sample/autorun + autorun.sh
./scripts/check-sd-card.sh          # must say: OK worker accepts 1.3 + 1.4.0.7 + 1.4.0.8
```

Store zip twin:  
`/cursor/stores/bc-08768da7-ef8f-455b-a4fc-b3fb9991f659/artifacts/sample-glitch-autorun-sd-root.zip`

Then: eject → SAMPLE → power on → Dev Mode → **Yes**.  
Expect Hello + pad tones; **wheel push** → stock.

---

## Path B — Mac Docker rebuild (if A still drops to stock)

Cloud qemu **cannot** build `linux/arm64` here (`exec format error`). Build on the iMac:

```sh
cd /path/to/MPG
git submodule update --init
chmod +x scripts/mac-rebuild-sample-base.sh
./scripts/mac-rebuild-sample-base.sh
```

That script:

1. Clones/updates `~/sample-base-build` from `keremimo/sample-base` **main** (1.4-aware).
2. Runs official `./build.sh` (Docker `linux/arm64`).
3. Packs binary as `--app starter` into `packaging/sd-root/` with current multi-FW install scripts + top `autorun.sh`.
4. Runs `./scripts/deploy-to-sd.sh` → **`/Volumes/MPC Sample/`** (overwrite OK).

Manual equivalent:

```sh
git clone https://github.com/keremimo/sample-base.git ~/sample-base-build
cd ~/sample-base-build && ./build.sh
cd /path/to/MPG
python3 scripts/pack-sd-from-binary.py ~/sample-base-build/build/sample-base --app starter
./scripts/deploy-to-sd.sh
```

### SSH log if still failing

```sh
ssh root@192.168.155.1    # Dev Mode; password shown on device
cat /run/sample-base-sd.log
```

---

## Firmware notes (1.4 stay)

| | **1.4.0.7 / 1.4.0.8** (Ash) |
| --- | --- |
| Dev Mode | SHIFT+Pad 8 → Dev Enhancements → Developer Mode **on** |
| Launcher | Top-level **`autorun.sh`** (`SAMPLE_BASE_TOP_AUTORUN`) → `autorun/autorun.sh` |
| Prompt | Stock asks each boot; **Yes** sets `SAMPLE_BASE_ASKED=1` |
| Worker | Must allow hashes `2271252f…` (1.4.0.7) and `473fb726…` (1.4.0.8) |
| Audio | **44.1 kHz** only; no custom kernel modules |
| Rollback | Wheel push, or delete `autorun/` + `autorun.sh` |

`autorun.check` matters on **1.3** only; 1.4 ignores it. Do not hand-edit signed trees if you dual-boot 1.3 later.

---

## Layout after deploy

```text
/Volumes/MPC Sample/
  autorun.sh                 # 1.4 top launcher
  autorun/
    autorun.sh
    autorun.json
    autorun.check
    sample-base/
      sample-base            # aarch64 ELF
      app                    # starter
      sd-boot.sh             # SAMPLE_BASE_ASKED aware
      sd-worker.sh           # multi-FW hashes
      restore-stock.sh
      SHA256SUMS
```

**Abandoned:** pygame feeler; EPICYCLE; recommending 1.3 for Ash.
