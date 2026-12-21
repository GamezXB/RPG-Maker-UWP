#!/usr/bin/env python3
"""Stage, pack and sign the RPG Maker XP UWP package for Xbox Dev Mode.

The package is a runtime shell: it contains RPGMakerXP.exe, the mkxp-z libretro
core, ANGLE UWP runtime DLLs and app assets. It does NOT contain the fan game;
deploy_xbox.py uploads the game to LocalState\\Game on the console.

This repository contains only the launcher. The mkxp-z libretro core DLL and the
ANGLE runtime DLLs are not in the repository; supply them when packing.

Expected inputs:
  build/RPGMakerXP.exe                                  (or --exe / RPGMAKERXP_EXE)
  mkxp-z_libretro.dll                                   (or --core / MKXP_CORE_DLL)
  ANGLE UWP runtime libEGL.dll + libGLESv2.dll          (--angle-dir / RPG_ANGLE_DIR)
  signing cert CN=TheCitadelDev                         (auto-located, or RPG_SIGN_PFX)

Use --skip-core only for a packaging smoke test: that package will not run.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
LAYOUT = BUILD / "layout"
PACKAGING = ROOT / "packaging"
ASSETS = PACKAGING / "Assets"
APP_NAME = "RPG Maker XP UWP"
PKG_PREFIX = "RPGMakerXPUWP"
EXE_NAME = "RPGMakerXP.exe"
CORE_NAME = "mkxp-z_libretro.dll"
CORE_REL = Path("cores") / CORE_NAME
CORE_INFO_REL = Path("cores") / "mkxp-z_libretro.info"
ASSET_FILES = [
    "Square310x310Logo.png",
    "Square150x150Logo.png",
    "Square44x44Logo.png",
    "Wide310x150Logo.png",
    "StoreLogo.png",
    "SplashScreen.png",
]
KITS = Path(os.environ.get(
    "RPGMAKERXP_WINDOWS_KITS_BIN",
    os.environ.get("RPG_WINDOWS_KITS_BIN", r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64"),
))

CORE_INFO = """# libretro core info marker for diagnostics. The UWP frontend loads the DLL directly.
display_name = "RPG Maker XP/VX/VX Ace (mkxp-z)"
categories = "Game engine"
authors = "The mkxp-z authors"
corename = "mkxp-z"
supported_extensions = "ini|json|rxproj|rvproj|rvproj2|mkxpz|zip|7z"
license = "GPLv2"
systemname = "RPG Maker XP/VX/VX Ace Game Engine"
hw_render = "true"
required_hw_api = "OpenGL Core >= 2.0 | OpenGL ES >= 2.0"
needs_fullpath = "true"
description = "Open-source runtime for RPG Maker XP, VX and VX Ace games, including Pokemon Essentials fan games."
"""


def manifest_version() -> str:
    txt = (PACKAGING / "AppxManifest.xml").read_text(encoding="utf-8")
    m = re.search(r'<Identity[^>]*\bVersion="([0-9.]+)"', txt)
    if not m:
        raise SystemExit("no Identity Version in packaging/AppxManifest.xml")
    return m.group(1)


def output_appx() -> Path:
    return BUILD / f"{PKG_PREFIX}_{manifest_version()}_x64.appx"


def find_signing_dir() -> Path:
    for env_name in ("RPGMAKERXP_SIGN_DIR", "RPG_SIGN_DIR", "MKXP_SIGN_DIR"):
        value = os.environ.get(env_name)
        if value and (Path(value) / "TheCitadelDev.pfx").is_file():
            return Path(value)
    cands = [ROOT / "signing"]
    for cand in cands:
        if (cand / "TheCitadelDev.pfx").is_file():
            return cand
    return ROOT / "signing"


def find_angle_dir() -> Path | None:
    """Return a folder that contains both libEGL.dll and libGLESv2.dll."""
    cands = []
    for env_name in ("RPGMAKERXP_ANGLE_DIR", "RPG_ANGLE_DIR", "MKXP_ANGLE_DIR"):
        value = os.environ.get(env_name)
        if value:
            cands.append(Path(value))
    cands += [
        ROOT / "third_party" / "angle" / "runtime",
        ROOT / "third_party" / "angle" / "runtime" / "x64",
        ROOT / "third_party" / "angle" / "bin" / "x64",
        ROOT / "build" / "angle",
    ]
    for cand in cands:
        if (cand / "libEGL.dll").is_file() and (cand / "libGLESv2.dll").is_file():
            return cand
    return None


def _gradient(size: int, top=(16, 24, 46), bottom=(30, 42, 78)):
    from PIL import Image
    im = Image.new("RGB", (size, size), top)
    px = im.load()
    for y in range(size):
        t = y / max(size - 1, 1)
        row = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3))
        for x in range(size):
            px[x, y] = row
    return im


def make_icon(size: int):
    """A generic compass/map emblem. No official Pokemon or RPG Maker artwork."""
    from PIL import Image, ImageDraw
    S = size * 2  # supersample for clean edges
    im = _gradient(S)
    d = ImageDraw.Draw(im)
    # Faint map grid
    grid = (34, 49, 86)
    step = S // 8
    for i in range(1, 8):
        d.line([(i * step, 0), (i * step, S)], fill=grid, width=max(1, S // 512))
        d.line([(0, i * step), (S, i * step)], fill=grid, width=max(1, S // 512))
    # Diagonal ribbons
    d.polygon([(0, S * 0.70), (S * 0.70, 0), (S * 0.92, 0), (0, S * 0.92)], fill=(42, 118, 142))
    d.polygon([(0, S * 0.84), (S * 0.84, 0), (S * 0.90, 0), (0, S * 0.90)], fill=(245, 196, 91))
    d.rounded_rectangle([S * 0.05, S * 0.05, S * 0.95, S * 0.95], radius=S * 0.11, outline=(58, 76, 122), width=max(2, S // 64))
    cx = cy = S // 2
    # Gold diamond ring (compass / RPG tile)
    r = S * 0.335
    gold = (245, 196, 91)
    pale = (255, 231, 166)
    navy = (22, 32, 60)
    d.polygon([(cx, cy - r), (cx + r, cy), (cx, cy + r), (cx - r, cy)], fill=gold)
    r2 = r * 0.78
    d.polygon([(cx, cy - r2), (cx + r2, cy), (cx, cy + r2), (cx - r2, cy)], fill=navy)
    r3 = r * 0.48
    d.polygon([(cx, cy - r3), (cx + r3, cy), (cx, cy + r3), (cx - r3, cy)], fill=pale)
    r4 = r * 0.22
    d.polygon([(cx, cy - r4), (cx + r4, cy), (cx, cy + r4), (cx - r4, cy)], fill=(222, 66, 68))
    # Small map-tile accents at the four corners of the inner diamond
    dot = S * 0.024
    for dx, dy in [(-0.53, 0), (0.53, 0), (0, -0.53), (0, 0.53)]:
        d.ellipse([cx + dx * S - dot, cy + dy * S - dot, cx + dx * S + dot, cy + dy * S + dot], fill=gold)
    # Sparkles
    for fx, fy, fs in [(0.18, 0.18, 0.018), (0.82, 0.24, 0.012), (0.20, 0.80, 0.012)]:
        x, y, s = S * fx, S * fy, S * fs
        d.polygon([(x, y - s), (x + s * 0.35, y - s * 0.35), (x + s, y), (x + s * 0.35, y + s * 0.35),
                   (x, y + s), (x - s * 0.35, y + s * 0.35), (x - s, y), (x - s * 0.35, y - s * 0.35)], fill=pale)
    return im.resize((size, size), Image.LANCZOS)


def _font(size: int, bold: bool = True):
    from PIL import ImageFont
    names = ["seguisb.ttf", "segoeuib.ttf"] if bold else ["segoeui.ttf"]
    names += ["DejaVuSans-Bold.ttf"] if bold else ["DejaVuSans.ttf"]
    for name in names:
        for base in (Path(r"C:\Windows\Fonts"), Path("/usr/share/fonts/truetype/dejavu")):
            try:
                return ImageFont.truetype(str(base / name), size)
            except OSError:
                pass
    return ImageFont.load_default()


def _controller(d: ImageDraw.ImageDraw, x: int, y: int, w: int, h: int):
    """Small generic controller emblem."""
    from PIL import ImageDraw
    b = max(2, w // 48)
    d.rounded_rectangle([x, y + h * 0.22, x + w, y + h * 0.86], radius=int(h * 0.3),
                        fill=(43, 58, 105), outline=(245, 196, 91), width=b)
    d.rounded_rectangle([x + w * 0.17, y + h * 0.51, x + w * 0.37, y + h * 0.57], radius=b, fill=(240, 235, 220))
    d.rounded_rectangle([x + w * 0.25, y + h * 0.39, x + w * 0.29, y + h * 0.69], radius=b, fill=(240, 235, 220))
    d.ellipse([x + w * 0.62, y + h * 0.42, x + w * 0.72, y + h * 0.57], fill=(222, 66, 68))
    d.ellipse([x + w * 0.75, y + h * 0.58, x + w * 0.85, y + h * 0.73], fill=(245, 196, 91))


def make_assets(assets: Path):
    from PIL import Image, ImageDraw
    assets.mkdir(parents=True, exist_ok=True)
    icon = make_icon(512)
    icon.save(assets / "Square310x310Logo.png")
    icon.resize((150, 150), Image.LANCZOS).save(assets / "Square150x150Logo.png")
    icon.resize((50, 50), Image.LANCZOS).save(assets / "StoreLogo.png")
    icon.resize((44, 44), Image.LANCZOS).save(assets / "Square44x44Logo.png")

    # Wide tile (620x300, scaled to 310x150 by the shell).
    W, H = 620, 300
    wide = _gradient(W, (14, 21, 42), (26, 38, 72))
    wd = ImageDraw.Draw(wide)
    wd.polygon([(0, 0), (225, 0), (105, H), (0, H)], fill=(38, 96, 120))
    wd.polygon([(W, H), (W, 80), (W - 150, H)], fill=(19, 28, 54))
    wide.paste(icon.resize((154, 154), Image.LANCZOS), (16, 73))
    wd.text((196, 96), "RPG MAKER", font=_font(50, True), fill=(240, 235, 220))
    wd.text((196, 148), "XP UWP", font=_font(50, True), fill=(245, 196, 91))
    _controller(wd, 430, 120, 170, 118)
    wd.text((196, 218), "XBOX DEV MODE  •  UNOFFICIAL RUNTIME", font=_font(19, False), fill=(170, 190, 225))
    wide.resize((310, 150), Image.LANCZOS).save(assets / "Wide310x150Logo.png")

    # Splash screen 620x300
    splash = _gradient(W, (12, 19, 38), (22, 33, 64))
    sd = ImageDraw.Draw(splash)
    sd.polygon([(0, 0), (360, 0), (0, H)], fill=(28, 68, 92))
    sd.polygon([(W, H), (W, 110), (430, H)], fill=(17, 25, 48))
    for i in range(5):
        y = 24 + i * 54
        sd.line([(24, y), (W - 24, y)], fill=(30, 43, 78), width=1)
    splash.paste(icon.resize((172, 172), Image.LANCZOS), (224, 28))
    sd.text((310, 228), "RPG MAKER XP UWP", font=_font(36, True), fill=(240, 235, 220), anchor="mm")
    sd.text((310, 268), "UNOFFICIAL RUNTIME  •  XBOX DEV MODE", font=_font(16, False), fill=(245, 196, 91), anchor="mm")
    splash.save(assets / "SplashScreen.png")


def ensure_assets():
    if not all((ASSETS / name).is_file() for name in ASSET_FILES):
        make_assets(ASSETS)


def find_tool(name: str, kits: Path = KITS) -> str:
    for env_name in (f"RPGMAKERXP_{name.upper()}", f"RPG_{name.upper()}"):
        value = os.environ.get(env_name)
        if value and Path(value).is_file():
            return value
    path = kits / f"{name}.exe"
    if path.is_file():
        return str(path)
    found = shutil.which(name)
    if found:
        return found
    raise SystemExit(f"{name}.exe not found (looked in {kits}); set RPGMAKERXP_{name.upper()} or install the Windows SDK")


def stage_overrides(layout: Path) -> list[str]:
    """Copy optional runtime overrides/config if present, without failing when absent."""
    runtime = ROOT / "runtime"
    staged = []
    for name in ("core_options.json", "input_profile.json"):
        if (runtime / name).is_file():
            shutil.copy2(runtime / name, layout / name)
            staged.append(name)
    if (runtime / "game_overrides").is_dir():
        dest = layout / "overrides" / "game"
        shutil.copytree(runtime / "game_overrides", dest)
        staged.append("overrides/game/")
    if (runtime / "preload").is_dir():
        dest = layout / "overrides" / "preload"
        shutil.copytree(runtime / "preload", dest)
        staged.append("overrides/preload/")
    return staged


def resolve_core(args) -> Path | None:
    if args.skip_core:
        return None
    candidates = []
    if args.core:
        candidates.append(Path(args.core))
    if os.environ.get("MKXP_CORE_DLL"):
        candidates.append(Path(os.environ["MKXP_CORE_DLL"]))
    candidates += [
        ROOT / "third_party" / "mkxp-z" / "out" / CORE_NAME,
        BUILD / "core" / CORE_NAME,
    ]
    for cand in candidates:
        if cand.is_file():
            return cand
    expected = ROOT / "third_party" / "mkxp-z" / "out" / CORE_NAME
    raise SystemExit(
        f"missing mkxp-z libretro core DLL (not included in this launcher repository).\n"
        f"Pass --core PATH, set MKXP_CORE_DLL, or put a UWP-built core at {expected}.\n"
        "Use --skip-core only for a packaging smoke test; that package cannot run the game."
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=f"Stage, pack and sign {APP_NAME}")
    ap.add_argument("--exe", default=os.environ.get("RPGMAKERXP_EXE", str(BUILD / EXE_NAME)),
                    help="path to the built UWP host executable (default: build/RPGMakerXP.exe)")
    ap.add_argument("--core", default="", help="path to mkxp-z_libretro.dll (or set MKXP_CORE_DLL)")
    ap.add_argument("--skip-core", action="store_true",
                    help="smoke-test packing only: omit the core DLL (the package will not run the game)")
    ap.add_argument("--angle-dir", default="", help="folder containing UWP libEGL.dll and libGLESv2.dll")
    ap.add_argument("--no-sign", action="store_true", help="skip signtool (unsigned smoke package)")
    ap.add_argument("--no-assets", action="store_true", help="do not regenerate artwork that is already present")
    args = ap.parse_args()

    # Resolve inputs before clearing the layout (the layout itself may hold ANGLE DLLs).
    exe = Path(args.exe)
    if not exe.is_file():
        raise SystemExit(f"missing host executable: {exe}\nBuild it with tools/build_host.py, or pass --exe PATH.")
    core = resolve_core(args)
    angle_dir = None
    if args.angle_dir:
        cand = Path(args.angle_dir)
        if (cand / "libEGL.dll").is_file() and (cand / "libGLESv2.dll").is_file():
            angle_dir = cand
    if angle_dir is None:
        angle_dir = find_angle_dir()
    if angle_dir is None:
        raise SystemExit(
            "missing ANGLE UWP runtime DLLs (libEGL.dll, libGLESv2.dll); they are not\n"
            "included in this launcher repository. Pass --angle-dir DIR, set RPG_ANGLE_DIR,\n"
            "or put them in third_party/angle/runtime (ignored by git)."
        )

    sign_dir = find_signing_dir()
    pfx = Path(os.environ.get("RPG_SIGN_PFX", os.environ.get("MKXP_SIGN_PFX", str(sign_dir / "TheCitadelDev.pfx"))))
    cer = Path(os.environ.get("RPG_SIGN_CER", os.environ.get("MKXP_SIGN_CER", str(sign_dir / "TheCitadelDev.cer"))))
    pfx_pass = os.environ.get("RPG_SIGN_PASS") or os.environ.get("MKXP_SIGN_PASS")
    if not args.no_sign and not pfx.is_file():
        raise SystemExit(f"missing signing certificate: {pfx} (set RPG_SIGN_PFX / RPG_SIGN_CER / RPG_SIGN_PASS or use --no-sign)")
    if not args.no_sign and not pfx_pass:
        raise SystemExit("RPG_SIGN_PASS is not set (needed to sign with the PFX; or use --no-sign)")

    if args.no_assets and not all((ASSETS / name).is_file() for name in ASSET_FILES):
        raise SystemExit(f"missing generated assets in {ASSETS} (run without --no-assets)")
    ensure_assets()

    if LAYOUT.exists():
        shutil.rmtree(LAYOUT)
    (LAYOUT / "cores").mkdir(parents=True, exist_ok=True)
    shutil.copy2(exe, LAYOUT / EXE_NAME)
    # Always ship a harmless README next to the executable.
    (LAYOUT / "README.txt").write_text(
        "RPG Maker XP UWP (Xbox Dev Mode)\r\n"
        "Unofficial RPG Maker XP runtime for Pokemon fan games. Not affiliated with Nintendo,\r\n"
        "Game Freak, The Pokemon Company, or Gotcha Gotcha Games / Enterbrain.\r\n\r\n"
        "This package contains NO game data. The fan game must be copied to\r\n"
        "LocalState\\Game on the console (deploy_xbox.py does this) or placed on a USB drive.\r\n"
        "Saves live in LocalState\\Save. Logs are written to LocalState\\rpgmakerxp.log.\r\n"
        "See docs/INSTALL_XBOX.md and docs/CONTROLS.md in the project for setup and controls.\r\n",
        encoding="utf-8",
    )
    if core is not None:
        shutil.copy2(core, LAYOUT / CORE_REL)
        print(f"core: {core} ({core.stat().st_size / 1048576:.1f} MB)")
    else:
        print("core: OMITTED (--skip-core smoke package; this build cannot run the game)")
    (LAYOUT / CORE_INFO_REL).write_text(CORE_INFO, encoding="utf-8")
    for dll in ("libEGL.dll", "libGLESv2.dll"):
        shutil.copy2(angle_dir / dll, LAYOUT / dll)
    print(f"ANGLE: {angle_dir}")
    shutil.copy2(PACKAGING / "AppxManifest.xml", LAYOUT / "AppxManifest.xml")
    shutil.copytree(ASSETS, LAYOUT / "Assets")
    overrides = stage_overrides(LAYOUT)
    if overrides:
        print("runtime overrides staged: " + ", ".join(overrides))

    out = output_appx()
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        out.unlink()
    makeappx = find_tool("makeappx")
    r = subprocess.run([makeappx, "pack", "/d", str(LAYOUT), "/p", str(out), "/o"],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(r.stdout.strip())
    if r.returncode != 0:
        print("makeappx failed", file=sys.stderr)
        return r.returncode

    if not args.no_sign:
        signtool = find_tool("signtool")
        r = subprocess.run([signtool, "sign", "/fd", "SHA256", "/f", str(pfx), "/p", pfx_pass,
                            "/d", APP_NAME, str(out)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print(r.stdout.strip())
        if r.returncode != 0:
            print("signtool failed", file=sys.stderr)
            return r.returncode
        if cer.is_file():
            shutil.copy2(cer, BUILD / "TheCitadelDev.cer")
            print(f"certificate: {BUILD / 'TheCitadelDev.cer'}")
        else:
            print(f"note: certificate .cer not found next to PFX ({cer}); deploy_xbox.py needs --cert or a trusted dev cert")
    else:
        print("signing: skipped (--no-sign)")

    print(f"package: {out} ({out.stat().st_size / 1048576:.1f} MB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
