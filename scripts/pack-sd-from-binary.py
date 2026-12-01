#!/usr/bin/env python3
"""Pack an aarch64 Sample Glitch / sample-base binary into packaging/sd-root."""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def load_device():
    spec = importlib.util.spec_from_file_location("device", ROOT / "base" / "device.py")
    if spec is None or spec.loader is None:
        raise SystemExit("sample-base submodule missing at base/ (need device.py)")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="aarch64 ELF to stage as autorun/sample-base/sample-base")
    parser.add_argument(
        "--app",
        default="sample_glitch",
        help='value written to autorun/sample-base/app (use "starter" for upstream sample-base)',
    )
    parser.add_argument("--version", default="sample-glitch-dev")
    args = parser.parse_args()

    binary = args.binary.resolve()
    if not binary.is_file():
        raise SystemExit(f"Missing binary: {binary}")

    install = ROOT / "base" / "install"
    if not install.is_dir():
        raise SystemExit("sample-base submodule base/install missing")

    device = load_device()
    out = ROOT / "packaging" / "sd-root"
    if out.exists():
        shutil.rmtree(out)
    pkg = out / "autorun" / "sample-base"
    pkg.mkdir(parents=True)

    staged = pkg / "sample-base"
    shutil.copy2(binary, staged)
    staged.chmod(0o755)

    for name in ("restore-stock.sh", "sd-boot.sh", "sd-worker.sh", "sd-update.sh"):
        src = install / name
        if src.is_file():
            dest = pkg / name
            shutil.copy2(src, dest)
            if name.endswith(".sh"):
                dest.chmod(0o755)

    (pkg / "app").write_text(args.app + "\n")
    (pkg / "VERSION").write_text(args.version + "\n")

    lines = []
    for name in ("sample-base", "restore-stock.sh", "sd-boot.sh", "sd-worker.sh", "sd-update.sh"):
        path = pkg / name
        if path.is_file():
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            lines.append(f"{digest}  {name}")
    (pkg / "SHA256SUMS").write_text("\n".join(lines) + "\n")

    message = "Start Sample Glitch?"
    manifest = device.autorun_manifest(message)
    script = (
        "#!/bin/sh\n"
        "# Sample Glitch SD autorun (sample-base chassis)\n"
        'D=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)\n'
        '/bin/sh "$D/sample-base/sd-boot.sh" "$D/sample-base" > /run/sample-base-sd.log 2>&1 || true\n'
    )
    (out / "autorun" / "autorun.sh").write_text(script)
    (out / "autorun" / "autorun.sh").chmod(0o755)
    (out / "autorun" / "autorun.json").write_text(manifest)
    (out / "autorun" / "autorun.check").write_text(device.autorun_check(manifest, script))

    top = out / "autorun.sh"
    shutil.copy2(install / "top-autorun.sh", top)
    top.chmod(0o755)

    lic = out / "licenses"
    lic.mkdir(parents=True, exist_ok=True)
    for src, dst in (
        (ROOT / "base" / "LICENSE", lic / "LICENSE-AGPL-3.0.txt"),
        (ROOT / "base" / "THIRD_PARTY.md", lic / "THIRD_PARTY.md"),
    ):
        if src.is_file():
            shutil.copy2(src, dst)

    (out / "README-SAMPLE-GLITCH.txt").write_text(
        "Sample Glitch SD root (sample-base chassis)\n"
        f"App: {args.app}\n"
        "Deploy: ./scripts/deploy-to-sd.sh → /Volumes/MPC Sample/\n"
        "Overwrites existing autorun/ and autorun.sh (Ash confirmed OK).\n"
        "Does not wipe stock Samples/. Optional demos: MPG/samples/\n"
        "Browser opens Samples/ (preferred), samples/, MPG/samples, card top.\n"
        "Sample Select = browser. Pads 1–2 = clip cells. Wheel push = stock.\n"
    )
    print(f"Wrote {out}")


if __name__ == "__main__":
    try:
        main()
    except Exception as error:  # noqa: BLE001 — CLI boundary
        raise SystemExit(str(error)) from error
