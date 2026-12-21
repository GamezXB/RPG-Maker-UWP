#!/usr/bin/env python3
"""Build the RPG Maker XP UWP libretro frontend host (x64, Xbox Dev Mode).

Uses the llvm-mingw UWP toolchain and ANGLE UWP headers/import libraries.
ANGLE is not included in this repository; place it in third_party/angle (ignored
by git), pass --angle, or set ANGLE_ROOT. The mkxp-z core DLL is loaded at
runtime with LoadPackagedLibrary, so the host links without it.
Output: build/RPGMakerXP.exe

Examples:
  python tools/build_host.py
  python tools/build_host.py --llvm "C:/path/to/llvm-mingw" -j 8 --clean --verbose
"""
import argparse
import concurrent.futures
import glob
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "src" / "host"
BUILD = ROOT / "build"
OBJ = BUILD / "obj_host"
EXE = BUILD / "RPGMakerXP.exe"
SOURCES = ["platform.cpp", "audio.cpp", "render.cpp", "vfs.cpp", "main.cpp"]


def find_llvm(explicit: str = "") -> Path:
    cands = []
    if explicit:
        cands.append(Path(explicit))
    env = os.environ.get("LLVM_MINGW_ROOT")
    if env:
        cands.append(Path(env))
    patterns = [
        str(ROOT / "_work" / "llvm-mingw" / "llvm-mingw-*"),
        os.path.expandvars(r"%LOCALAPPDATA%\Microsoft\WinGet\Packages\MartinStorsjo.LLVM-MinGW*\llvm-mingw-*"),
        r"C:\llvm-mingw\llvm-mingw-*",
        r"C:\Program Files\llvm-mingw\llvm-mingw-*",
    ]
    for pat in patterns:
        cands += [Path(p) for p in sorted(glob.glob(pat), reverse=True)]
    for c in cands:
        if (c / "bin" / "x86_64-w64-mingw32uwp-clang.exe").exists() and \
           (c / "bin" / "x86_64-w64-mingw32uwp-clang++.exe").exists():
            return c
    raise SystemExit("llvm-mingw UWP toolchain not found; pass --llvm or set LLVM_MINGW_ROOT "
                     "(need bin/x86_64-w64-mingw32uwp-clang++.exe)")


def find_angle(explicit: str = "") -> Path:
    cands = []
    if explicit:
        cands.append(Path(explicit))
    env = os.environ.get("ANGLE_ROOT")
    if env:
        cands.append(Path(env))
    cands.append(ROOT / "third_party" / "angle")
    for c in cands:
        if (c / "include" / "EGL" / "egl.h").exists() and (c / "lib" / "libEGL.dll.lib").exists() and \
           (c / "lib" / "libGLESv2.dll.lib").exists():
            return c
    raise SystemExit("ANGLE UWP headers/libs not found; pass --angle or set ANGLE_ROOT "
                     "(need include/EGL/egl.h, lib/libEGL.dll.lib, lib/libGLESv2.dll.lib)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Build RPGMakerXP.exe (UWP libretro host)")
    ap.add_argument("--llvm", default="", help="llvm-mingw root (or LLVM_MINGW_ROOT)")
    ap.add_argument("--angle", default="", help="ANGLE root (or ANGLE_ROOT)")
    ap.add_argument("-j", "--jobs", type=int, default=min(8, os.cpu_count() or 4))
    ap.add_argument("--clean", action="store_true")
    ap.add_argument("--verbose", action="store_true")
    a = ap.parse_args()

    llvm = find_llvm(a.llvm)
    angle = find_angle(a.angle)
    cc = llvm / "bin" / "x86_64-w64-mingw32uwp-clang.exe"
    cxx = llvm / "bin" / "x86_64-w64-mingw32uwp-clang++.exe"
    print(f"toolchain: {llvm}", flush=True)
    print(f"angle:     {angle}", flush=True)

    missing = [s for s in SOURCES if not (HOST / s).is_file()]
    missing += [n for n in ("host.h", "libretro.h", "menu_font.h", "vkb.h") if not (HOST / n).is_file()]
    if missing:
        raise SystemExit("missing host sources: " + ", ".join(missing))

    if a.clean:
        shutil.rmtree(OBJ, ignore_errors=True)
    OBJ.mkdir(parents=True, exist_ok=True)
    BUILD.mkdir(parents=True, exist_ok=True)

    flags = [
        "-O2", "-std=gnu++17", "-fms-extensions", "-fno-exceptions", "-fno-rtti", "-w",
        "-DUNICODE", "-D_UNICODE", "-DRPGMAKERXP_UWP=1",
        f"-I{HOST}",
        f"-I{angle / 'include'}",
    ]
    env = os.environ.copy()
    env["PATH"] = str(llvm / "bin") + os.pathsep + env.get("PATH", "")

    jobs = []
    for name in SOURCES:
        src = HOST / name
        obj = OBJ / (name + ".o")
        cmd = [str(cxx)] + flags + ["-MMD", "-MF", str(obj) + ".d", "-c", str(src), "-o", str(obj)]
        jobs.append((name, obj, cmd))

    t0 = time.time()
    print(f"build: compiling {len(jobs)} host sources, {a.jobs} jobs", flush=True)
    failures = []

    def run(job):
        name, obj, cmd = job
        r = subprocess.run(cmd, cwd=str(ROOT), env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        return name, r.returncode, r.stdout.decode("utf-8", "replace")

    with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
        for name, rc, out in ex.map(run, jobs):
            if rc != 0:
                failures.append((name, out))
                print(f"FAIL {name}", flush=True)
            elif a.verbose:
                print(f"ok   {name}", flush=True)
    for name, out in failures:
        print(f"\n===== {name} =====\n{out[:8000]}")
    if failures:
        print(f"build: {len(failures)} compile failure(s)")
        return 1
    print(f"build: compiled {len(jobs)} sources in {time.time() - t0:.1f}s", flush=True)

    objs = [str(o) for _, o, _ in jobs]
    winpthread = llvm / "x86_64-w64-mingw32" / "lib" / "libwinpthread.a"
    link = [str(cxx), "-static", "-municode", "-mwindows", "-o", str(EXE)] + objs + [
        str(angle / "lib" / "libEGL.dll.lib"),
        str(angle / "lib" / "libGLESv2.dll.lib"),
    ]
    if winpthread.exists():
        link.append(str(winpthread))
    link += ["-lxaudio2_8", "-lm"]

    t1 = time.time()
    r = subprocess.run(link, cwd=str(ROOT), env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = r.stdout.decode("utf-8", "replace")
    if r.returncode != 0:
        print("build: LINK FAILED\n" + out[:12000])
        return r.returncode
    if out.strip() and a.verbose:
        print(out[:4000])
    if not EXE.is_file():
        print("build: link reported success but output is missing")
        return 1
    print(f"build: linked {EXE} ({EXE.stat().st_size / 1024:.0f} KiB, {time.time() - t1:.1f}s)", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
