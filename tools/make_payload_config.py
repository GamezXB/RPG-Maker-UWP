#!/usr/bin/env python3
"""Validate and stage the Xbox runtime configuration for RPG Maker XP UWP.

The game payload is a copy of the fan game. This tool copies the Xbox-tuned
mkxp.json into a payload staging folder, and can copy the host core-options
and controller profile into a host runtime folder.

Examples:
    python tools/make_payload_config.py
    python tools/make_payload_config.py --stage build/payload --runtime-out build/runtime
    python tools/make_payload_config.py --stage build/payload --force
"""

import argparse
import json
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "runtime"
MKXP_OVERRIDE = RUNTIME / "game_overrides" / "mkxp.json"
CORE_OPTIONS = RUNTIME / "core_options.json"
INPUT_PROFILE = RUNTIME / "input_profile.json"

# Values accepted by white-axe/mkxp-z libretro for the binding options we set.
BINDING_RE = re.compile(r"^(default|none|button-\d+|joypad-\d+-\d+)$")


def load_json(path: Path) -> dict:
    if not path.is_file():
        raise SystemExit(f"missing file: {path}")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise SystemExit(f"invalid JSON in {path}: {exc}") from exc
    if not isinstance(data, dict):
        raise SystemExit(f"{path} must contain a JSON object")
    return data


def validate() -> tuple[dict, dict, dict]:
    mkxp = load_json(MKXP_OVERRIDE)
    core = load_json(CORE_OPTIONS)
    profile = load_json(INPUT_PROFILE)

    for key, value in core.items():
        if not key.startswith("mkxp-z_") or not isinstance(value, str):
            raise SystemExit(f"core option must be a string 'mkxp-z_*': {key!r}")
        if "button-" in key or "scancode-" in key or "controller-" in key:
            if not BINDING_RE.match(value):
                raise SystemExit(f"bad binding value for {key}: {value!r}")
        if "button-" in key or "scancode-" in key:
            if value.startswith("joypad-"):
                parts = value.split("-")
                if len(parts) != 3 or not all(p.isdigit() for p in parts[1:]):
                    raise SystemExit(f"bad joypad value for {key}: {value!r}")
                if int(parts[1]) > 15 or int(parts[2]) > 2:
                    raise SystemExit(f"joypad id/port out of range for {key}: {value!r}")
        if value == "button-0":
            raise SystemExit(f"button-0 is not an RGSS button: {key}")

    if profile.get("core_options_file") != CORE_OPTIONS.name:
        raise SystemExit("input_profile.json core_options_file must be core_options.json")
    if not isinstance(profile.get("bindings"), list) or not profile["bindings"]:
        raise SystemExit("input_profile.json must list controller bindings")

    if mkxp.get("rgssVersion") != 1:
        raise SystemExit("mkxp override must select RGSS version 1 (RPG Maker XP)")
    if (mkxp.get("defScreenW"), mkxp.get("defScreenH")) != (512, 384):
        raise SystemExit("mkxp override must keep the 512x384 game resolution")
    if not isinstance(mkxp.get("pathCache"), bool) or not isinstance(mkxp.get("subImageFix"), bool):
        raise SystemExit("pathCache and subImageFix must be booleans")
    return mkxp, core, profile


def copy_checked(src: Path, dst: Path, force: bool, label: str) -> None:
    if dst.exists():
        if dst.read_bytes() == src.read_bytes():
            print(f"{label}: already up to date: {dst}")
            return
        if not force:
            raise SystemExit(f"{label}: {dst} exists and differs; pass --force to replace it")
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)
    print(f"{label}: wrote {dst} ({dst.stat().st_size} bytes)")


def print_config() -> None:
    for label, path in (
        ("mkxp.json", MKXP_OVERRIDE),
        ("core_options.json", CORE_OPTIONS),
        ("input_profile.json", INPUT_PROFILE),
    ):
        data = load_json(path)
        print(f"# --- {label} ({path.relative_to(ROOT)}) ---")
        print(json.dumps(data, indent=2, ensure_ascii=False))
        print()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--stage", metavar="DIR", help="copy mkxp.json override into this game payload staging folder")
    ap.add_argument("--runtime-out", metavar="DIR", help="copy core_options.json and input_profile.json into this host runtime folder")
    ap.add_argument("--force", action="store_true", help="replace an existing staging file that differs from the runtime source")
    ap.add_argument("--print", action="store_true", help="print the effective configuration files as JSON")
    args = ap.parse_args()

    validate()
    print("config: JSON and basic option values are valid")
    print(f"core options: {len(load_json(CORE_OPTIONS))} entries in {CORE_OPTIONS.relative_to(ROOT)}")

    did_work = False
    if args.stage:
        stage = Path(args.stage)
        copy_checked(MKXP_OVERRIDE, stage / "mkxp.json", args.force, "stage")
        did_work = True

    if args.runtime_out:
        out = Path(args.runtime_out)
        out.mkdir(parents=True, exist_ok=True)
        for src in (CORE_OPTIONS, INPUT_PROFILE):
            copy_checked(src, out / src.name, args.force, "runtime")
        did_work = True

    if args.print or not did_work:
        print_config()

    return 0


if __name__ == "__main__":
    sys.exit(main())
