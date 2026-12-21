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
| `runtime/game_overrides/mkxp.json` | Small strict-JSON game config; staged as `overrides\game\mkxp.json` and copied by the host over `LocalState\Game\mkxp.json` at startup. |
| `runtime/preload/fixnum.rb` | Ruby preload shim (`Fixnum`/`Bignum` → `Integer`) that also sets `Graphics.frame_rate = 60`; staged as `overrides\preload\fixnum.rb` and copied by the host to `LocalState\System\mkxp-z\Scripts\Preload` at startup. |
| `runtime/preload/inputfix.rb` | Ruby preload shim that maps RGSS1 Symbol key names (`:RETURN`, `:BACKSPACE`, `:ESCAPE`, `:LEFT`, `:RIGHT` and others) to the SDL scancode numbers the libretro core expects for `Input.triggerex?`, `Input.pressex?` and related methods; staged as `overrides\preload\inputfix.rb` and copied to `LocalState\System\mkxp-z\Scripts\Preload` at startup. |
| `runtime/preload/perf.rb` | Ruby preload script with the lazy `TilemapRenderer` fast path; staged as `overrides\preload\perf.rb` and copied by the host to `LocalState\System\mkxp-z\Scripts\Preload` at startup. |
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
- **Overrides**: the package carries `overrides\game\mkxp.json` and
  `overrides\preload\*.rb`. At startup the host copies them into `LocalState\Game`
  and `LocalState\System\mkxp-z\Scripts\Preload` before the core loads, so a fresh
  install works without `deploy_xbox.py`. The deploy tool sends the same files.
- **Options and input**: at startup the launcher loads `core_options.json` beside the
  executable (with built-in fallbacks) and returns those values from
  `RETRO_ENVIRONMENT_GET_VARIABLE`. Twelve overrides set RGSS1, sub-image fix,
  native framebuffer blitting (`mkxp-z_enableBlitting`), audio, 16 SE sources,
  in-memory fonts, and remap Y→RB, Z→View, SHIFT/CTRL off, C→USE and Z→ACTION on a
  keyboard. The other three enable the preload scripts: `fixnum.rb` aliases the
  removed Ruby `Fixnum`/`Bignum` constants to `Integer` (the game's old plugins need
  this under Ruby 3.3) and sets `Graphics.frame_rate = 60` (RGSS1 defaults to 40 fps);
  `inputfix.rb` makes RGSS1 Symbol key names work with `Input.triggerex?` and the
  other extended key queries (the libretro sandbox resolves Symbol arguments only
  for RGSS3); `perf.rb` installs the tilemap fast path on the first
  `Graphics.update`.
- **On-screen keyboard**: when a game turns on text input (`Input.text_input = true`,
  for example on a name-entry screen), the launcher opens an on-screen keyboard
  automatically. The game view moves to the top 57% of the window and the keys fill
  the bottom. Press **R3** to open or close the keyboard at any time. While it is
  open the gamepad is masked from the game: D-pad or left stick moves the highlight,
  **A** types the selected key, **B** deletes, **X** types a space, **Y** changes
  case, **Start** sends Enter/OK, **View** sends Esc/Cancel, and **LT / RT** send the
  Left / Right arrow keys for the text cursor. The `123` and `ABC` keys switch between
  the letter page and the numbers and symbols page. Shift starts on and lowers after
  the first letter unless you lock it with **Y**. The keyboard closes by itself when
  the game turns text input off. The core change that reports text input to the
  launcher is a local patch to the ignored mkxp-z source tree (`third_party/mkxp-z`).
- **Tilemap fast path**: `perf.rb` loads before the game scripts, then patches
  `TilemapRenderer` after the game defines it. Idle, scroll, autotile and shift
  frames use a Ruby fast path; map, data, tone, color, viewport, bridge and zoom
  changes call the original renderer update. The game's `Main` script uses its own
  top-level loop and never calls `rgss_main`, so the core's postload scripts never
  run for this game.
- **Frame pacing and FPS counter**: the launcher paces the core at 60 fps with a
  high-resolution waitable timer and a short spin wait. A small FPS label is drawn in
  the top-left pillarbox (green at 55 fps or more, yellow from 45 to under 55, red
  below 45). Press **Menu / Start** to toggle it. The label counts new frames from the
  core, not repeated presents.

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
`core_options.json`, `input_profile.json`, `overrides\game\mkxp.json`,
`overrides\preload\*.rb`, `libEGL.dll`, `libGLESv2.dll`, `AppxManifest.xml`, generated
`Assets\*.png`, a short `README.txt`, and a `cores\mkxp-z_libretro.info` marker. Use
`--skip-core` only for a packing smoke test; that package cannot run the game.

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
| Menu / Start | Toggle the launcher FPS counter (also sent as `Alt`, unused by Essentials) |
| LT / RT | Unbound in normal play (CTRL/SHIFT disabled for safety); with the on-screen keyboard open they move the text cursor left/right |
| R3 (right stick click) | Open or close the on-screen keyboard; unused in normal play |

On text-entry screens (such as the player name screen) the on-screen keyboard opens
by itself. The key layout and buttons are in `docs/CONTROLS.md` section 4.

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

Tested on 2026-12-21 on an Xbox Series S (OS 10.0.26100.9691) with package
`RPGMakerXPUWP_1.0.18.0_x64__zb34ax5fk9btt` installed over the previous version
(`LocalState`, saves and game data kept):

- **Virtual keyboard**: the launcher applied all 15 `core_options.json` overrides
  and copied `fixnum.rb`, `inputfix.rb` and `perf.rb` from the package at startup.
  On the Pokémon Eternal Emerald name-entry screen ("Your name?") the keyboard
  opened by itself: the log shows `vkb: core text input on` and `vkb: opened (text
  input)`. With the real Xbox controller, typed letters, a space, two Backspace
  presses and more letters all reached the game; Start (Enter) sent OK, the log
  shows `vkb: enter`, then the game turned text input off (`vkb: core text input
  off`, `vkb: closed (text input off)`) and continued to the intro. A screenshot
  shows the game view moved to the top of the screen, the full letter keyboard in
  the bottom panel, the selected key highlight, the shift key, and the FPS label.
  Earlier test packages on the same console (1.0.17.x, same keyboard code) logged
  the page switch (`vkb: page symbols`), case toggle, Esc/Cancel, LT/RT cursor
  left/right, and R3 manual open/close; the keyboard never logged typed
  characters.
- **Special keys**: a temporary probe preload in the 1.0.17.x test packages
  (removed from the shipping package) measured `Input.triggerex?` on the key edge
  with `inputfix.rb` loaded. For
  Enter, Esc, Backspace, Left and Right, the Symbol-name call and the integer
  scancode call both returned true, and `Input.pressex?` returned true for both
  forms on all five keys. Without `inputfix.rb`, the Symbol form returned false
  while the raw scancode state and integer form were already correct.
- **Final package log**: no `core[ERR]`, `core[WARN]`, exception or crash lines.
  Steady 5 s windows held 59.4–60.0 fps (about 300 new / 300 presented frames).
  Boot, intro and scene changes dipped to 25–58 fps, with `slow: retro_run` lines
  up to about 1.1 s plus the 5.7 s first-frame core start, as in the 1.0.17.0
  baseline.

Tested on 2026-12-21 on the same console with package
`RPGMakerXPUWP_1.0.17.0_x64__zb34ax5fk9btt`, game data in `LocalState\Game`:

- **Performance update**: Device Portal update kept `LocalState` (game files,
  saves, preload scripts). The launcher applies all 14 `core_options.json`
  overrides, including `mkxp-z_enableBlitting=enabled`, and copies the packaged
  overrides into `LocalState` before it loads the core. The core loads both preload
  scripts (`fixnum.rb` and `perf.rb`), sets a 60 fps target, and renders one new
  frame per presented frame (rendered fps equals shown fps).
- **Fresh preload test**: before the 1.0.17.0 launch, both `.rb` files were deleted
  from `LocalState\System\mkxp-z\Scripts\Preload` and the update was installed
  without uploading overrides. The 1.0.17.0 host copied `fixnum.rb`, `perf.rb` and
  `mkxp.json` from the package into `LocalState`, and the game booted normally.
- **Title screen**: 60.0–60.2 fps in steady 5 s windows after loading (the first
  loading windows were 58.9 and 54.1 fps).
- **Overworld, idle**: 59.9–60.0 fps in steady 5 s windows; 300 new frames and 300
  presented frames per window. Host `retro_run` averaged 15.85 ms. In one
  5,400-update window `perf.rb` logged a `TilemapRenderer#update` average of 0.13 ms,
  with 280 idle frames per 300, 20 autotile animation updates, and 0 original-update
  fallbacks.
- **Overworld, moving**: in the continuous walking/scrolling test window the game
  held 58.9 fps (296 new / 296 presented in 5 s). `TilemapRenderer#update` averaged
  1.22 ms over that window (6 idle, 255 scroll, 0 autotile-only, 34 shift, 5
  original fallbacks). Later idle windows returned to 59.9 fps. No Ruby errors
  occurred.
- **FPS counter**: the screenshot shows the label at 59.5 fps in the top-left
  corner. Pressing Menu / Start logs `hud: FPS counter off` and `hud: FPS counter
  on` and toggles the label (verified in the 60 fps test logs).
- **Final package check**: 1.0.17.0 booted to the title screen and the existing
  overworld save. Steady 5 s windows held 59.9–60.0 fps with 300 new / 300 presented
  frames; loading/transition windows dipped to 55.4–57.9 fps. The final log has no
  profiling lines, no Ruby errors, no startup exception lines and no unhandled
  crashes; the screenshot shows the 60.0 FPS label in the top-left corner. The
  detailed tilemap timing and movement numbers above come from the 1.0.15.0 test
  package, which had temporary profiling logs; 1.0.17.0 removes those logs and uses
  the same game scripts.
- **Play test**: the user played the 1.0.15.0 test package (the same fast-path
  logic) and reported that it runs well.
- **Base verification (1.0.4.0)**: Device Portal install and update kept
  `LocalState` from 1.0.0.0 through 1.0.4.0. The launcher loaded
  `cores\mkxp-z_libretro.dll` with `LoadPackagedLibrary`, created an ANGLE ES2
  context on a 1920×1080 surface (D3D11) and a 512×384 frontend FBO, and started
  Ruby 3.3.10 (wasm32-wasip2). The 1.0.1.0–1.0.2.0 runs reached the title screen,
  intro and an in-game dialog with upright video, readable text and 4:3 scaling
  (1440×1080 at 1080p). Controller play with 1.0.4.0 reached the title screen, New
  Game, intro, name entry, Littleroot Town and the Options menu; button presses
  reached the game. The 146 five-second windows in that log had a median of 57 fps.
  XAudio2 initialized at 48 kHz stereo PCM16.
- **Fixes kept from earlier builds**: a freeze at the "So you're Mai?" prompt
  (frozen `Graphics.update` did not yield to the frontend during a transition) was
  fixed in the core; a frozen-frame bug after ~2.9 h uptime (64-bit overflow in the
  launcher QPC-to-microseconds conversion) was fixed in `log_time_us()`.

### Not verified / limits

- Saving, loading, battles, long play sessions, suspend/resume, USB game loading,
  and other fan games are not tested on the console.
- The on-screen keyboard was tested on Pokémon Eternal Emerald Complete only.
  Pokémon Solar Eclipse (Essentials v19.1) was not available on the console for a
  launch test. Its text entry uses the same `Input.text_input`, `Input.gets` and
  `Input.triggerex?(:RETURN / :BACKSPACE / :ESCAPE / :LEFT / :RIGHT)` pattern that
  the core patch and `inputfix.rb` handle.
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
