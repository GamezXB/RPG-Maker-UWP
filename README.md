# RPG Maker XP UWP launcher

An **unofficial** x64 UWP launcher (frontend host) for RPG Maker XP games built with
Pokémon Essentials, for **Xbox Series S and Xbox Series X in Developer Mode**.

This repository contains **only the launcher**: the hand-written C++ UWP frontend
(`RPGMakerXP.exe`), the package manifest and artwork, the runtime configuration
files, and the PC-side build, package, and deploy tools. It does **not** contain the
mkxp-z libretro core (source or DLL), ANGLE, any sandbox files, or any game data.
You must supply the core DLL and ANGLE files to build a complete package; see
[Prerequisites](#prerequisites-on-the-pc).

The launcher loads a libretro core from `cores\mkxp-z_libretro.dll` in its signed
package with `LoadPackagedLibrary`. The target core is
[mkxp-z](https://github.com/white-axe/mkxp-z), branch `libretro`, commit `1bff60b`,
built for the UWP target. The launcher creates an OpenGL ES 2 context through ANGLE
(OpenGL ES on Direct3D 11) and uses XAudio2 and `Windows.Gaming.Input`.

The target test game is **Pokemon Eternal Emerald Complete** (Pokémon Essentials
v21.1, RPG Maker XP, 512×384, ~1.4 GB, ~27,000 files). The game folder is never
modified. The launcher package contains no game data; game data is uploaded to the
console's `LocalState\Game` folder or read from a USB drive.

This project is not affiliated with Nintendo, Game Freak, The Pokémon Company, or
Gotcha Gotcha Games / Enterbrain. It includes no game data and no official Pokémon
artwork. Dev Mode packages are self-signed and cannot be installed on a retail-mode
console.

## Project layout

| Path | Purpose |
| --- | --- |
| `src/host/` | UWP C++ launcher: `IFrameworkView`, ANGLE presenter, XAudio2 audio, libretro VFS, gamepad/keyboard input, error screens, logs. |
| `runtime/core_options.json` | Flat `"mkxp-z_*": "value"` overrides loaded by the launcher from the package root. |
| `runtime/input_profile.json` | Machine-readable Xbox controller to libretro joypad map. |
| `runtime/game_overrides/mkxp.json` | Small strict-JSON game config uploaded over `LocalState\Game\mkxp.json`. |
| `runtime/preload/fixnum.rb` | Ruby preload shim (`Fixnum`/`Bignum` → `Integer`) uploaded to the console. |
| `tools/build_host.py` | Builds `build/RPGMakerXP.exe` with llvm-mingw UWP clang and the ANGLE UWP headers/import libraries. |
| `tools/pack_uwp.py` | Stages `build/layout`, adds the supplied core DLL and ANGLE runtime DLLs, generates icons, packs and signs `build/RPGMakerXPUWP_<version>_x64.appx`. |
| `tools/deploy_xbox.py`, `tools/devportal.py` | Xbox Device Portal client: install package, resumable game upload, launch, screenshot, log download. |
| `tools/make_payload_config.py` | Validates the runtime JSON files and can stage them for a payload. |
| `packaging/` | `AppxManifest.xml` and generated PNG assets. |
| `docs/` | `INSTALL_XBOX.md` and `CONTROLS.md`. |

## How the launcher works

- **Core**: `RPGMakerXP.exe` loads `cores\mkxp-z_libretro.dll` from the signed package
  with `LoadPackagedLibrary`. The core runs the game's Ruby scripts and the
  graphics/audio engine. It requests hardware rendering; the launcher accepts OpenGL
  ES 2 and gives it an ANGLE GLES context and an off-screen framebuffer.
- **Video**: the core reports 512×384 (4:3). The launcher fits it as large as possible
  into the window (1440×1080 at 1080p, 2880×2160 at 4K), pillarboxed on 16:9, with
  bilinear filtering. It samples hardware frames with v=0 at the top row
  (`bottom_left_origin=false`).
- **Audio**: XAudio2 at 48 kHz stereo with a queued buffer. The core's
  `mkxp-z_threadedAudio` option is set to `disabled`; the launcher declines
  `SET_AUDIO_CALLBACK`, so the core renders audio each frame.
- **Files**: `LocalState\Game` holds the uploaded game (or the launcher scans USB
  drives `D:`–`Z:`), `LocalState\Save` holds saves, `LocalState\System` is the libretro
  system directory, and `LocalState\rpgmakerxp.log` holds the launcher/core log. The
  launcher provides a libretro VFS v4 interface.
- **Options and input**: at startup the launcher loads `core_options.json` beside the
  executable (with built-in fallbacks) and returns those values from
  `RETRO_ENVIRONMENT_GET_VARIABLE`. Eleven overrides set RGSS1, sub-image fix, audio,
  16 SE sources, in-memory fonts, and remap Y→RB, Z→View, SHIFT/CTRL off, C→USE and
  Z→ACTION on a keyboard. The 12th override enables `runtime/preload/fixnum.rb`,
  which aliases the removed Ruby `Fixnum`/`Bignum` constants to `Integer`; the game's
  old plugins need it under Ruby 3.3.

## Xbox Developer Mode limits

From Microsoft's
[UWP resource allocation docs](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/system-resource-allocation):

| Resource | App mode | Game mode (`expandedResources`) |
| --- | --- | --- |
| Foreground memory | 1 GB | 5 GB |
| Background memory | 128 MB | 128 MB (games are suspended) |
| CPU | Shared 2–4 cores | 4 exclusive + 2 shared cores |
| GPU | Up to 45% | Full available GPU |
| DirectX on Series S/X | DirectX 11 FL 11.0, DirectX 12 FL 11.0 | same |

- Xbox Series S/X run x64 packages only. Xbox One is not targeted.
- Limits do not apply under the Visual Studio debugger.
- Debug/Dev Mode notes: self-signed certificate trust (`0x800B0109` if the cert is not
  trusted), package asset sizes must match the manifest, DLLs must be inside the
  package and loaded with `LoadPackagedLibrary`, UWP has no GDI, and loopback
  networking is blocked. Only Xbox-compatible controllers are guaranteed through
  `Windows.Gaming.Input`.
- `packaging/AppxManifest.xml` requests `expandedResources` so the app runs with the
  game resource budget, plus `runFullTrust`, `broadFileSystemAccess`, and
  `removableStorage`.

## Prerequisites on the PC

- Python 3.10+ with Pillow; Windows SDK `makeappx.exe` and `signtool.exe` under
  `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64`.
- llvm-mingw UWP toolchain (`llvm-mingw-20261215-ucrt-x86_64`). Set
  `LLVM_MINGW_ROOT` to its folder; the scripts also search common locations.
- **ANGLE UWP files** (not in this repository): headers (`include\EGL\egl.h`,
  `include\GLES2\gl2.h`, and the other ANGLE headers), import libraries
  (`lib\libEGL.dll.lib`, `lib\libGLESv2.dll.lib`), and runtime DLLs
  (`runtime\libEGL.dll`, `runtime\libGLESv2.dll`). Put them in the ignored
  `third_party\angle` folder, or pass `--angle DIR` to `build_host.py` and
  `--angle-dir DIR` to `pack_uwp.py` (or set `ANGLE_ROOT` / `RPG_ANGLE_DIR`).
  The runtime DLLs must be UWP-safe ANGLE builds.
- **mkxp-z UWP core DLL** (not in this repository). Pass `--core PATH` to
  `pack_uwp.py` or set `MKXP_CORE_DLL`, or put it at the ignored
  `third_party\mkxp-z\out\mkxp-z_libretro.dll`. Use a core built for the UWP target
  (mkxp-z branch `libretro`, commit `1bff60b`). The upstream prebuilt "win64" core
  imports desktop DLLs and will **not** load in a UWP package.
- A code-signing certificate whose subject matches the manifest `Publisher`
  (`CN=TheCitadelDev`), or `RPG_SIGN_PFX` / `RPG_SIGN_CER`. Signing also requires
  `RPG_SIGN_PASS`; there is no default password. To make your own self-signed
  certificate, see `docs/INSTALL_XBOX.md`; use `--no-sign` for an unsigned test
  package.

## Build, pack, deploy

```sh
# From the repository root

# 1. Build the launcher -> build\RPGMakerXP.exe
python tools/build_host.py

# 2. Pack and sign -> build\RPGMakerXPUWP_<version>_x64.appx
#    Put ANGLE in third_party\angle and the core at
#    third_party\mkxp-z\out\mkxp-z_libretro.dll, or pass --angle-dir and --core.
python tools/pack_uwp.py

# 3. Install, upload the game, launch, screenshot, download the log
python tools/deploy_xbox.py --host <xbox-ip> --user <user> --password <password> --wait 30
```

`pack_uwp.py` stages `build\layout` with `RPGMakerXP.exe`, `cores\mkxp-z_libretro.dll`,
`core_options.json`, `input_profile.json`, `libEGL.dll`, `libGLESv2.dll`,
`AppxManifest.xml`, generated `Assets\*.png`, a short `README.txt`, and a
`cores\mkxp-z_libretro.info` marker. Use `--skip-core` only for a packing smoke test;
that package cannot run the game.

The first game upload is ~1.4 GB / ~26,000 files and is resumable. `--skip-data`
launches the installed app with the game already on the console and downloads
`LocalState\rpgmakerxp.log`. `--logs-only` only downloads the log. USB loading is
described in `docs/INSTALL_XBOX.md`.

## Controls (summary)

| Xbox | Action |
| --- | --- |
| D-pad / left stick | Move / select |
| A | Confirm, talk, interact, USE |
| B | Cancel, back, BACK |
| X | Pause menu, Mega / Z-Move, ACTION |
| Y | Following Pokémon toggle, JUMPUP, page up |
| View / Back | Registered item / Ready Menu (SPECIAL) |
| LB | Cycle fast-forward 1× → 1.5× → 2× (AUX1) |
| RB | Page down (JUMPDOWN) + next page (AUX2) |
| Menu / Start | Unused by Essentials |
| LT / RT | Unbound (CTRL/SHIFT disabled for safety) |

No soft reset shortcut is provided: the game's Readme warns that soft reset can break
the Pokémon World Tournament. Close and relaunch the app to restart. Full details are
in `docs/CONTROLS.md`.

## Documentation

- `docs/INSTALL_XBOX.md` — Dev Mode limits, build/package/deploy steps, signing
  certificate, USB fallback.
- `docs/CONTROLS.md` — controller map, runtime settings, core option reference,
  game-specific warnings.

## Verification status

The `build/shots/...` screenshots and logs named below are from the local test
console and are not included in this repository (`build/` is ignored). The tests
used a UWP-target mkxp-z core DLL and ANGLE files supplied outside this repository.

Tested on 2026-12-20 on an Xbox Series S (OS 10.0.26100.9691), package
`RPGMakerXPUWP_1.0.4.0_x64__zb34ax5fk9btt`, game data in `LocalState\Game`:

- Device Portal install and update succeed; updating from 1.0.0.0 → 1.0.1.0 →
  1.0.2.0 → 1.0.3.0 → 1.0.4.0 kept `LocalState` (game files, save folder, preload
  script, overrides).
- The launcher loads `cores\mkxp-z_libretro.dll` with `LoadPackagedLibrary`, creates
  an ANGLE ES2 context on a 1920×1080 surface (D3D11), and creates the 512×384
  frontend FBO.
- All 12 `core_options.json` overrides are applied. The core mounts the game and
  `LocalState\System`, loads `Scripts\Preload\fixnum.rb`, starts Ruby 3.3.10
  (wasm32-wasip2), and `retro_load_game` returns true (~18 s after launch).
- XAudio2 initializes at 48 kHz stereo PCM16. The 1.0.1.0 debug package (same
  engine, extra core logs) showed the title screen ("New Game / Options / Quit
  Game") about 28 s after launch. The final 1.0.2.0 package reached the title
  screen, then the game's auto-playing intro and an in-game dialog by 60 s after
  launch. The screen is upright, the text is readable, and the 4:3 image is
  fitted to 1440×1080 at 1080p.
- The 1.0.2.0 game loop ran for more than 6 minutes at 5 s averages of 57–60 fps
  (short dips to 37–54 fps during script loading/transition), and the game kept
  advancing through its intro with no crash.
- A frozen-frame bug after ~2.9 h of console uptime was caused by 64-bit overflow in
  the launcher QPC-to-microseconds conversion. It is fixed in `log_time_us()`; the
  60 s+ and 6 minute runs above were on the fixed build.
- Controller play was tested on the console with 1.0.4.0: title screen → New Game
  → intro cutscene → name entry ("Mai") → "So you're Mai?" Yes/No prompt → intro
  dialog → Littleroot Town (Mom dialog) → in-game Options menu. Button presses
  reached the game (pad mask changes in the log). The 146 five-second windows in
  the saved log have a median of 57 fps; 125 are 53–60 fps, and 21 are below
  53 fps (12 below 50 fps, minimum 31.2 fps) during loading and transitions.
- Freeze at the "So you're Mai?" Yes/No prompt (fixed in 1.0.4.0): pressing Yes
  runs event commands "Prepare for Transition" (`Graphics.freeze`), Wait, then
  "Execute Transition" (`Graphics.transition`). In the libretro core a frozen
  `Graphics.update` did not yield to the frontend, so the core clock
  (`System.uptime`) stood still and the time-based Wait never ended. The 1.0.3.0
  diagnostic build logged `gfx: update while frozen` spin counts and a stuck
  `retro_run`. The core used here carries a fix that makes a frozen update yield
  to the launcher without a redraw. The 1.0.4.0 log shows `gfx: freeze` then
  `unfreeze after transition` after the Yes press, and frames continue.
- The 1.0.5.0 launcher package was built after this test and is not installed on
  the console yet. Launcher changes since 1.0.4.0 are diagnostics only: the
  watchdog ignores the first loading frame and shared launcher status fields use
  interlocked access.

### Not verified / limits

- Saving, loading, battles, long play sessions, suspend/resume, USB game loading,
  and other fan games are not tested on the console.
- Audio output was not heard or recorded; only XAudio2 initialization and the
  absence of audio errors in the log are verified.
- The core logs a harmless Essentials version warning (`c9378cf` expected,
  `2.4.2/unknown` reported) and one unresolved `glGenerateTextureMipmap` (ES2
  fallback). Text and graphics were visible with both present.
- A build from a fresh clone needs the ANGLE files and the core DLL supplied from
  outside this repository. Only the launcher source, tools, package files, and
  configs are in this repository.
- Other RPG Maker XP fan games may need different core options or patches; only
  Pokémon Eternal Emerald Complete is the target of this port.
