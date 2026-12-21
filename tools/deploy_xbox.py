#!/usr/bin/env python3
"""Install, deploy game data to, and inspect RPG Maker XP UWP on Xbox Dev Mode.

The package shell is installed through Xbox Device Portal. Game data is uploaded to
LocalState\\Game resumably (same-size files are skipped); Windows-only .exe/.dll files
from the PC fan game are excluded. A 1.4 GB game takes a while over Device Portal, so
a USB drive is usually faster for the first copy.

No data on the console is deleted unless --clean is passed (which uninstalls the app,
removing its LocalState, saves and uploaded game data).
"""
import argparse
import json
import os
import re
import sys
import time
import urllib.parse
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from devportal import DevicePortal, DevicePortalError  # noqa: E402

BUILD = ROOT / "build"
SHOT_DIR = BUILD / "shots"
PKG_PREFIX = "RPGMakerXPUWP"
GAME_SRC = Path(os.environ.get("RPGMAKERXP_GAME_SRC", str(ROOT.parent / "pokemon")))
LOG_NAME = "rpgmakerxp.log"
ALLOWED_TOP_DIRS = {"Audio", "Data", "Fonts", "Graphics", "PBS", "Plugins"}
SKIP_EXTENSIONS = {
    ".exe", ".dll", ".so", ".dylib", ".pdb", ".bat", ".cmd", ".com",
    ".msi", ".appx", ".msix", ".lib", ".exp", ".ilk",
}


def manifest_version():
    txt = (ROOT / "packaging" / "AppxManifest.xml").read_text(encoding="utf-8")
    m = re.search(r'<Identity[^>]*\bVersion="([0-9.]+)"', txt)
    return m.group(1) if m else "1.0.0.0"


def manifest_appx():
    return BUILD / f"{PKG_PREFIX}_{manifest_version()}_x64.appx"


def find_pkg(w, want=None):
    try:
        pkgs = w.packages()
    except Exception:  # noqa: BLE001
        pkgs = []
    cands = [p for p in pkgs if (p.get("PackageFullName") or "").startswith(PKG_PREFIX)]
    if want:
        exact = [p for p in cands if p["PackageFullName"].startswith(want)]
        if exact:
            return exact[0]

    def ver(p):
        v = p.get("Version") or {}
        return (v.get("Major", 0), v.get("Minor", 0), v.get("Build", 0), v.get("Revision", 0))
    cands.sort(key=ver, reverse=True)
    return cands[0] if cands else None


def launch_retry(w, pkg, tries=8):
    for i in range(tries):
        try:
            w.launch(pkg)
            return True
        except DevicePortalError as e:
            print(f"launch retry {i}: {e}", flush=True)
            time.sleep(6)
    raise SystemExit("launch failed after retries")


def fetch_log(w, pkg, tag="run"):
    full = pkg["PackageFullName"]
    data = w.get_file(full, "\\LocalState", LOG_NAME)
    if not data:
        print(f"{LOG_NAME}: not found")
        return
    SHOT_DIR.mkdir(parents=True, exist_ok=True)
    out = SHOT_DIR / f"rpgmakerxp_{tag}.log"
    out.write_bytes(data)
    print(f"--- {LOG_NAME} ({len(data)} bytes) -> {out}")
    txt = data.decode("utf-8", "replace")
    print(txt[-12000:])


def include_game_path(rel, is_dir=None):
    """Keep the fan game's data and config, skip Windows-only binaries/helpers."""
    rel = str(rel).replace("\\", "/").strip("/")
    if not rel:
        return True
    parts = PurePosixPath(rel).parts
    if is_dir is None:
        is_dir = rel.endswith("/")
    if is_dir:
        return parts[0] in ALLOWED_TOP_DIRS
    if len(parts) > 1:
        if parts[0] not in ALLOWED_TOP_DIRS:
            return False
    elif parts[0] in ALLOWED_TOP_DIRS:
        return False  # a file with a folder's name; skip
    if PurePosixPath(parts[-1]).suffix.lower() in SKIP_EXTENSIONS:
        return False
    return True


def scan_game_tree(game: Path):
    files = total = skipped = skipped_bytes = 0
    for here, dirs, names in os.walk(game):
        rel_here = os.path.relpath(here, game)
        rel_posix = "" if rel_here == "." else rel_here.replace(os.sep, "/")
        dirs[:] = sorted(d for d in dirs if include_game_path(f"{rel_posix}/{d}" if rel_posix else d, True))
        for name in sorted(names):
            rel = f"{rel_posix}/{name}" if rel_posix else name
            try:
                size = os.path.getsize(os.path.join(here, name))
            except OSError:
                continue
            if include_game_path(rel, False):
                files += 1
                total += size
            else:
                skipped += 1
                skipped_bytes += size
    return files, total, skipped, skipped_bytes


def push_filtered_tree(w, package_full, local, remote, log=None,
                       batch_files=200, batch_bytes=48 * 2 ** 20):
    """DevicePortal.push_tree with an include filter (matches devportal's batching/resume)."""
    log = log or w.log
    root = os.path.abspath(local)
    started = time.time()
    sent_files = sent_bytes = skipped = 0

    def allowed(rel, is_dir):
        return include_game_path(rel, is_dir)

    w.ensure_dir(package_full, remote)
    for here, dirs, files in os.walk(root):
        rel = os.path.relpath(here, root)
        rel_posix = "" if rel == "." else rel.replace(os.sep, "/")
        dirs[:] = sorted(
            d for d in dirs
            if allowed(f"{rel_posix}/{d}" if rel_posix else d, True)
        )
        target = remote if rel == "." else (remote + "\\" + rel.replace(os.sep, "\\"))
        if rel != ".":
            w.ensure_dir(package_full, target)
        have = w.listing(package_full, target) or {}
        for name in dirs:
            if name not in have:
                w.mkdir(package_full, target, name)
        todo = []
        for name in sorted(files):
            rel_file = f"{rel_posix}/{name}" if rel_posix else name
            if not allowed(rel_file, False):
                continue
            path = os.path.join(here, name)
            try:
                size = os.path.getsize(path)
            except OSError:
                continue
            if have.get(name, {}).get("FileSize") == size:
                skipped += 1
                continue
            todo.append((path, size))
        batch, batch_size = [], 0
        for path, size in todo + [(None, 0)]:
            full = (path is None or
                    (batch and (len(batch) >= batch_files or
                                batch_size + size > batch_bytes)))
            if full:
                if batch:
                    w.put_files(package_full, target, batch)
                    sent_files += len(batch)
                    sent_bytes += batch_size
                    elapsed = max(time.time() - started, 1)
                    log(f"  {sent_files} files, {sent_bytes / 2 ** 20:.0f} MB, "
                        f"{sent_bytes / 2 ** 20 / elapsed:.1f} MB/s  {target}")
                batch, batch_size = [], 0
            if path is not None:
                batch.append(path)
                batch_size += size
    return sent_files, sent_bytes, skipped, time.time() - started


def apply_runtime_overrides(w, package_full):
    """Apply optional runtime/game_overrides to LocalState\\Game."""
    overrides = ROOT / "runtime" / "game_overrides"
    applied = []
    if overrides.is_dir():
        print("applying runtime/game_overrides/ ...", flush=True)
        files, nbytes, skipped, secs = w.push_tree(
            package_full, str(overrides), "\\LocalState\\Game",
            log=lambda s: print(s, flush=True))
        print(f"overrides done: {files} files, {nbytes / 2**20:.1f} MB, {skipped} skipped, {secs:.1f}s")
        applied.append("game_overrides")
    return applied


def apply_preload_scripts(w, package_full):
    """Upload runtime/preload/*.rb to LocalState\\System\\mkxp-z\\Scripts\\Preload."""
    preload = ROOT / "runtime" / "preload"
    if not preload.is_dir():
        return []
    files = sorted(p for p in preload.iterdir() if p.is_file())
    if not files:
        return []
    remote = "\\LocalState\\System\\mkxp-z\\Scripts\\Preload"
    w.ensure_dir(package_full, remote)
    w.put_files(package_full, remote, [str(p) for p in files])
    print("applied preload scripts -> " + remote + ": " + ", ".join(p.name for p in files), flush=True)
    return [p.name for p in files]


def main():
    ap = argparse.ArgumentParser(description="Install and deploy RPG Maker XP UWP on Xbox Dev Mode")
    ap.add_argument("--host", default=os.environ.get("XBOX_HOST", ""), help="console IP or name (or XBOX_HOST)")
    ap.add_argument("--user", default=os.environ.get("XBOX_USER", ""), help="Device Portal user (or XBOX_USER)")
    ap.add_argument("--password", default=os.environ.get("XBOX_PASSWORD", ""), help="Device Portal password (or XBOX_PASSWORD)")
    ap.add_argument("--port", type=int, default=11443)
    ap.add_argument("--appx", default=str(manifest_appx()))
    ap.add_argument("--cert", default=str(BUILD / "TheCitadelDev.cer"))
    ap.add_argument("--skip-install", action="store_true")
    ap.add_argument("--clean", action="store_true", help="uninstall before install (deletes LocalState: saves + uploaded game)")
    ap.add_argument("--skip-data", action="store_true", help="do not upload the fan game this run")
    ap.add_argument("--overrides-only", action="store_true",
                    help="do not upload the game tree; only apply runtime overrides/preload scripts, then launch")
    ap.add_argument("--skip-overrides", action="store_true", help="do not apply runtime/game_overrides or runtime/preload")
    ap.add_argument("--logs-only", action="store_true")
    ap.add_argument("--wait", type=float, default=20.0)
    ap.add_argument("--shot", default=str(SHOT_DIR / "latest.png"))
    ap.add_argument("--tag", default="run")
    ap.add_argument("--game", default=str(GAME_SRC), help="fan game folder (Game.ini, Data/, Audio/, Graphics/, ...)")
    a = ap.parse_args()
    if not (a.host and a.user and a.password):
        ap.error("set --host/--user/--password or the XBOX_HOST/XBOX_USER/XBOX_PASSWORD environment variables")

    w = DevicePortal(a.host, a.user, a.password, a.port, log=lambda *x, **k: print("[dp]", *x, flush=True))
    info = w.connect()
    print("console:", info.get("ComputerName"), info.get("OSVersion"))

    if a.logs_only:
        pkg = find_pkg(w)
        if not pkg:
            raise SystemExit("package not installed")
        fetch_log(w, pkg, a.tag)
        return 0

    old = find_pkg(w)
    if old:
        try:
            w.stop(old)
            print("stopped:", old.get("PackageFullName"))
            time.sleep(2)
        except Exception as e:  # noqa: BLE001
            print("stop:", e)
    if a.clean and not a.skip_install:
        print("clean: uninstalling RPGMakerXPUWP (LocalState, saves and uploaded game data will be deleted)", flush=True)
        for _ in range(4):
            cur = find_pkg(w)
            if not cur:
                break
            full_old = cur["PackageFullName"]
            st, body = w.call("DELETE", "/api/app/packagemanager/package?package=" +
                              urllib.parse.quote(full_old))
            print("uninstall:", st, body[:120], flush=True)
            for _ in range(15):
                time.sleep(2)
                if not find_pkg(w):
                    break
        time.sleep(5)

    pkg = None
    if not a.skip_install:
        if not Path(a.appx).is_file():
            raise SystemExit(f"missing package: {a.appx} (run tools/pack_uwp.py first)")
        if not a.cert or not Path(a.cert).is_file():
            raise SystemExit(f"missing certificate: {a.cert} (run tools/pack_uwp.py or pass --cert)")
        print("installing", a.appx, "...", flush=True)
        res = w.install(a.appx, extras=(a.cert,), wait_seconds=900)
        print("install:", res)
        want = Path(a.appx).name.split("_x64")[0] + "_x64__"
        for _ in range(45):
            time.sleep(2)
            cur = find_pkg(w, want)
            if cur and (cur.get("PackageFullName") or "").startswith(want):
                pkg = cur
                break
        if not pkg:
            raise SystemExit(f"installed package {want} did not register")
        time.sleep(8)
    if not pkg:
        pkg = find_pkg(w)
    if not pkg:
        raise SystemExit("package not installed after install")
    full = pkg["PackageFullName"]
    print("package:", full, "| app:", pkg.get("PackageRelativeId"), flush=True)

    if not a.skip_data and not a.overrides_only:
        game = Path(a.game)
        if not (game / "Game.ini").is_file() or not (game / "Data" / "Scripts.rxdata").is_file():
            raise SystemExit(f"game files not found under {game} (need Game.ini and Data/Scripts.rxdata)")
        if not (game / "mkxp.json").is_file():
            print("warning: mkxp.json is missing from the game folder")
        nfiles, nbytes, skipped, skipped_bytes = scan_game_tree(game)
        print(f"payload: {nfiles} files, {nbytes / 2**20:.0f} MB to upload; "
              f"{skipped} Windows binaries/helpers skipped ({skipped_bytes / 2**20:.0f} MB)", flush=True)

        # First launch creates LocalState on a fresh install.
        launch_retry(w, pkg)
        time.sleep(4)
        try:
            w.stop(pkg)
        except Exception as e:  # noqa: BLE001
            print("stop after first launch:", e)
        time.sleep(2)
        w.ensure_dir(full, "\\LocalState\\Game")
        w.ensure_dir(full, "\\LocalState\\Save")
        w.ensure_dir(full, "\\LocalState\\System")
        print("uploading fan game to LocalState\\Game (resumable) ...", flush=True)
        files, sent_bytes, already, secs = push_filtered_tree(
            w, full, str(game), "\\LocalState\\Game", log=lambda s: print(s, flush=True))
        print(f"upload done: {files} files, {sent_bytes / 2**20:.0f} MB, {already} skipped, {secs:.1f}s")
    if not a.skip_data:
        if not a.skip_overrides:
            apply_runtime_overrides(w, full)
            apply_preload_scripts(w, full)
        w.ensure_dir(full, "\\LocalState\\Save")
        w.ensure_dir(full, "\\LocalState\\System")

    launch_retry(w, pkg)
    print(f"launched; waiting {a.wait:.0f}s ...", flush=True)
    time.sleep(a.wait)
    try:
        png = w.screenshot()
        if png:
            sp = Path(a.shot)
            sp.parent.mkdir(parents=True, exist_ok=True)
            sp.write_bytes(png)
            print("screenshot:", sp, len(png), "bytes", flush=True)
        else:
            print("screenshot: none")
    except Exception as e:  # noqa: BLE001
        print("screenshot error:", e)
    try:
        st, data = w.call("GET", "/api/taskmanager/processes")
        if st == 200:
            for p in json.loads(data).get("Processes", []):
                nm = (p.get("Name", "") + " " + p.get("PackageFullName", "")).lower()
                if "rpgmakerxp" in nm:
                    print("running:", p.get("Name"), p.get("ProcessId"), "ws(MB)=",
                          round(p.get("WorkingSetSize", 0) / 1048576, 1), flush=True)
    except Exception as e:  # noqa: BLE001
        print("process query:", e)
    fetch_log(w, pkg, tag=a.tag)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except DevicePortalError as e:
        print("DevicePortal error:", e)
        sys.exit(1)
