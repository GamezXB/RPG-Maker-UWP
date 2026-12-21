# Controller, runtime settings and mkxp-z core options

This port runs **Pokemon Eternal Emerald Complete** (Pokémon Essentials v21.1, RPG Maker XP)
on the **mkxp-z libretro core**. The Xbox controller map is applied with official mkxp-z
core options, not with a Ruby script. Three small Ruby preload scripts adjust
compatibility and performance: `fixnum.rb` restores the `Fixnum`/`Bignum` constants
and sets 60 fps; `inputfix.rb` fixes Symbol key names for RGSS1 extended key queries
(Enter, Backspace, Esc and arrows); `perf.rb` adds a lazy fast path for the game's
custom `TilemapRenderer`. The files are:

| File | Purpose |
| --- | --- |
| `runtime/core_options.json` | Flat `"mkxp-z_*": "value"` map. The host must return these values from `RETRO_ENVIRONMENT_GET_VARIABLE`. |
| `runtime/input_profile.json` | Machine-readable Xbox button to libretro joypad ID map, left-stick rule, and the full game action table. |
| `runtime/game_overrides/mkxp.json` | Small, strict-JSON replacement for the game's `mkxp.json`; staged as `overrides\game\mkxp.json` and copied by the host over `LocalState\Game\mkxp.json` at startup (`deploy_xbox.py` sends it too). |
| `runtime/preload/fixnum.rb` | Preload shim staged as `overrides\preload\fixnum.rb` and copied by the host to `LocalState\System\mkxp-z\Scripts\Preload\fixnum.rb` at startup; aliases the removed Ruby 3.2+ constants `Fixnum` and `Bignum` to `Integer` and sets `Graphics.frame_rate = 60`. |
| `runtime/preload/inputfix.rb` | Preload shim staged as `overrides\preload\inputfix.rb` and copied by the host to `LocalState\System\mkxp-z\Scripts\Preload\inputfix.rb` at startup; in RGSS1/RGSS2 games it maps Symbol key names (`:RETURN`, `:BACKSPACE`, `:ESCAPE`, `:LEFT`, `:RIGHT` and 230+ other SDL scancode names) to numbers for `Input.pressex?`, `triggerex?`, `repeatex?`, `releaseex?`, `repeatcount` and `timeex?`. RGSS3 games are not changed. |
| `runtime/preload/perf.rb` | Preload script staged as `overrides\preload\perf.rb` and copied by the host to `LocalState\System\mkxp-z\Scripts\Preload\perf.rb` at startup; installs the lazy `TilemapRenderer` fast path on the first `Graphics.update`. |

Source references below are from `white-axe/mkxp-z`, branch `libretro`, commit
`1bff60b` (2026-12-20), plus Pokémon Essentials v21.1 (`Maruno17/pokemon-essentials`,
tag `v21.1`) and the fan game's own `Readme.txt` and `Plugins\`.

## 1. Xbox controller map

The map is designed around Essentials input names, not around raw RGSS button letters.
Essentials v21.1 defines (`Data/Scripts/001_Technical/004_Input.rb`):

```ruby
USE = C; BACK = B; ACTION = A; JUMPUP = X; JUMPDOWN = Y; SPECIAL = Z; AUX1 = L; AUX2 = R
```

| Xbox button | libretro joypad ID | RGSS input | Essentials input | What it does in Eternal Emerald |
| --- | --- | --- | --- | --- |
| **D-pad** or **left stick** | `UP` 4, `DOWN` 5, `LEFT` 6, `RIGHT` 7 | Up/Down/Left/Right | `UP`/`DOWN`/`LEFT`/`RIGHT` | Move, select, scroll menus. The host maps the left stick to the D-pad bits. |
| **A** | `A` 8 | `C` 13 | `USE` | Confirm, talk, interact, advance text. In the move menu this is the Enter key that shows the relearn option. |
| **B** | `B` 0 | `B` 12 | `BACK` | Cancel, go back, leave a menu (the Readme's "X to Leave"). Hold while moving to switch run/walk if you have the Running Shoes. |
| **X** | `X` 9 | `A` 11 | `ACTION` | Opens the Pause Menu in the overworld. In battle, toggles Mega Evolution / Z-Moves (the Readme's "Z" key). Also plays cries, moves bag items, toggles storage quick-move, and other context actions. |
| **Y** | `Y` 1 | `X` 14 | `JUMPUP` | Toggles Following Pokémon on/off (the Readme's "A" key; `FollowingPkmn::TOGGLE_FOLLOWER_KEY = :JUMPUP`). Jumps up one page in lists and storage boxes. |
| **View / Back** | `SELECT` 2 | `Z` 16 | `SPECIAL` | Opens the Ready Menu for the registered item and field moves (the Readme's "D" key). Changed from the core default **R3** so it does not need a stick click. |
| **LB** | `L` 10 | `L` 17 | `AUX1` | Cycles fast-forward: 1x → 1.5x → 2x → 1x (the Readme's "Q" key). `Delta Speed Up` uses `Input::AUX1`. |
| **RB** | `R` 11 | `Y` 15 **and** `R` 18 | `JUMPDOWN` + `AUX2` | Jumps down one page in lists and storage boxes (changed from **L3**). `AUX2` keeps its default RB binding, so it also turns the next page in the Book System. |
| **Menu / Start** | `START` 3 | `Alt` 23 | `ALT` | Toggles the launcher FPS counter (on by default). The button is also passed to the game as `Alt`, which Essentials leaves unused. |
| **LT** | `L2` 12 | *none* | *none* | Disabled in normal play. `Input::CTRL` is unbound to prevent the title-screen save-delete combo and debug cheats. While the on-screen keyboard is open, sends the Left arrow key (text cursor left). |
| **RT** | `R2` 13 | *none* | *none* | Disabled in normal play. `Input::SHIFT` is only for debug recompile. While the on-screen keyboard is open, sends the Right arrow key (text cursor right). |
| **L3** | `L3` 14 | *none* | *none* | Unused after `JUMPDOWN` moved to RB. |
| **R3** | `R3` 15 | *none* | *none* | Unused in normal play after `SPECIAL` moved to View. Opens or closes the on-screen keyboard. |
| **Xbox / Guide** | not exposed to UWP | — | — | System button. |

Notes:

- **Fast-forward is a cycle, not a hold.** `Delta Speed Up` increments `$GameSpeed`
  through `[1, 1.5, 2]` on each press of `Input::AUX1`. It only works while `$CanToggle`
  is true: in the overworld, and in battle during the command phase. The game's Options
  menu can also restrict speed-up to battles only. The Readme's "Q – Fast Forward Mode
  (1, 1.5, 2)" matches this behavior.
- **Menu and cancel are different buttons.** Essentials uses `ACTION` (Xbox **X**) for
  the Pause Menu and context actions, and `BACK` (Xbox **B**) for cancel/back.
- **View is the registered-item button.** This is the only face-button change from the
  core defaults. The core default put `SPECIAL` on R3, which is awkward for a frequently
  used menu.
- **LT is deliberately unbound.** Essentials v21.1 deletes all save data when
  `CTRL + BACK + DOWN` are held on the title screen (`Input::CTRL` + `Input::BACK` +
  `Input::DOWN`). It also gives debug shortcuts such as guaranteed capture and skipping
  encounters. Unbinding `CTRL` removes that risk.
- **No gamepad soft reset.** F12 soft reset is intentionally not bound. See section 5.
- **R3 controls the on-screen keyboard.** Text-entry screens open it automatically;
  R3 toggles it by hand. See section 4 for the key layout.

### How the mapping reaches the game

In the libretro build, mkxp-z reads joypad state into `joypadStates[port]` and resolves
each `Input::ButtonCode` through `mkxpDefaultButtonMapping[]` (`src/input/input-retro.cpp`).
The core option `mkxp-z_button-<RGSS code>` replaces one entry (`src/core.cpp`,
`update_core_options()`):

- `joypad-<id>-<port>` selects a RetroPad button on a port (`port` is 0-based; 0 = port 1).
- `none` disables that RGSS input for the pad.
- `default` keeps the built-in map.
- `mkxpButtonMapping` is applied after `mkxp.json` is read, so these options override
  the pad defaults without editing the game.

The complete effective map is also in `runtime/input_profile.json`. The host needs to:

1. Map the physical Xbox pad to libretro joypad state using the IDs in that file
   (View = `SELECT` 2, Menu = `START` 3; A/B/X/Y = 8/0/9/1).
2. Report the left stick as the four D-pad IDs with a deadzone (0.5 suggested).
3. Return bit `1 << id` (or 1/0 per queried ID) from the libretro `input_state`
   callback for device `RETRO_DEVICE_JOYPAD`. If the host does not advertise
   `RETRO_ENVIRONMENT_GET_INPUT_BITMASKS`, mkxp-z polls each of the 16 IDs separately,
   which is the simpler host path.
4. Supply every entry in `runtime/core_options.json` from `RETRO_ENVIRONMENT_GET_VARIABLE`.
   Without these options the core falls back to its defaults: `SPECIAL` on R3,
   `JUMPDOWN` on L3, and `CTRL`/`SHIFT` on LT/RT.

### Why the controller map uses no Ruby preload script

The mapping only needs official core options, so no Ruby script remaps input.
`Input` in mkxp-z's sandbox binding exposes read/query methods only (`press?`,
`trigger?`, `repeat?`, `release?`, `triggerex?`, `dir4`, `dir8`, and similar); it has no
Ruby setter for button-to-joypad remapping. A preload script would have to intercept
every `Input` query and would add load-order risk to a large plugin stack. Core options
are the supported remapping path in the libretro core.

## 2. `runtime/core_options.json` overrides

| Option | Value | Reason |
| --- | --- | --- |
| `mkxp-z_rgssVersion` | `1` | Fixes the engine to RPG Maker XP / RGSS1 instead of guessing. |
| `mkxp-z_subImageFix` | `enabled` | Same setting the core enables by default on OpenGL ES; avoids tile and text texture sync bugs under ANGLE. |
| `mkxp-z_enableBlitting` | `enabled` | Uses native GLES framebuffer blitting (`glBlitFramebuffer`) for the screen buffer; measured lower frame cost on the console. |
| `mkxp-z_threadedAudio` | `disabled` | The UWP host does not implement `SET_AUDIO_CALLBACK`, so the core uses its standard per-frame audio path. The core's audio callback (`audio_render`) renders into XAudio2 buffers from the main loop. |
| `mkxp-z_SESourceCount` | `16` | Raises OpenAL SE voices from 6 to 16 so battle and UI sounds do not cut each other off. Allowed range is 6–64. |
| `mkxp-z_loadFontsIntoMemory` | `enabled` | The game's `Fonts` folder is only about 0.2 MB (8 TTF files). Keeping fonts in memory avoids repeated small reads from UWP storage. |
| `mkxp-z_button-15` | `joypad-11-0` | `Input::Y` (`JUMPDOWN`) gets RB instead of L3. |
| `mkxp-z_button-16` | `joypad-2-0` | `Input::Z` (`SPECIAL`, Ready Menu) gets View/Select instead of R3. |
| `mkxp-z_button-21` | `none` | Unbinds `Input::SHIFT` (was RT; debug only). |
| `mkxp-z_button-22` | `none` | Unbinds `Input::CTRL` (was LT; stops save deletion and debug cheats). |
| `mkxp-z_scancode-6` | `button-13` | Keyboard fallback only: C key maps to `USE` (`Input::C`), an Essentials default. |
| `mkxp-z_scancode-29` | `button-11` | Keyboard fallback only: Z key maps to `ACTION` (`Input::A`). The libretro default maps Z to `USE`, which matches newer RPG Maker versions but not Essentials v21.1, where Z is the Mega/Z-Move/Pause key in this game's Readme. |
| `mkxp-z_preload-6669786e756d2e7262` | `enabled` | Enables the hosted preload script `fixnum.rb` (the suffix is the UTF-8 file name in hex). The core's default for user preload scripts is disabled, so this option is required. |
| `mkxp-z_preload-696e7075746669782e7262` | `enabled` | Enables the hosted preload script `inputfix.rb` (UTF-8 file name in hex). |
| `mkxp-z_preload-706572662e7262` | `enabled` | Enables the hosted preload script `perf.rb` (UTF-8 file name in hex). |

All keys and values were checked against `src/core-options.h` (`RETROPAD_OPTIONS` and
`BUTTON_OPTIONS` macros) and the parser in `src/core.cpp`.

### Other mkxp-z libretro core options and defaults

These are the non-binding options defined by the core. They are listed for the host and
for troubleshooting; only the overrides above are in `runtime/core_options.json`.

| Option | Default | Meaning / notes |
| --- | --- | --- |
| `mkxp-z_rgssVersion` | `inherit` | `inherit`, `default`, `1`, `2`, `3`. Restart/reset required. |
| `mkxp-z_saveStateSize` | `100` | Save-state limit in MiB (64–4096 in even steps). Only relevant if the host exposes save states. |
| `mkxp-z_debug` | `disabled` | Start in debug mode. Reset required. |
| `mkxp-z_battleTest` | `disabled` | Start in battle-test mode. Reset required. |
| `mkxp-z_frameSkip` | `disabled` | `inherit`, `enabled`, `disabled`. |
| `mkxp-z_subImageFix` | `default` | Default is enabled on OpenGL ES/ANGLE. Values: `inherit`, `default`, `enabled`, `disabled`. |
| `mkxp-z_enableBlitting` | `default` | Default is disabled on Windows, enabled elsewhere; this port sets `enabled`. Values add `inherit`. |
| `mkxp-z_textureSync` | `default` (lazy) | `default`, `eager`, `lazy`. Try `eager` if tiles or text corrupt. |
| `mkxp-z_threadedAudio` | `enabled` | `enabled` or `disabled`. Changes apply after reloading the game. This port sets `disabled` because the host has no audio-callback thread support. |
| `mkxp-z_midiChorus` | `inherit` | `inherit`, `enabled`, `disabled`. |
| `mkxp-z_midiReverb` | `inherit` | `inherit`, `enabled`, `disabled`. |
| `mkxp-z_SESourceCount` | `6` | `6`–`64`; this port sets `16`. |
| `mkxp-z_fontScale` | `1.0` | List of preset numeric values, starting at `0.75`; multiplies the game's font scale. |
| `mkxp-z_fontKerning` | `inherit` | Default enabled. `inherit`, `default`, `enabled`, `disabled`. |
| `mkxp-z_fontHinting` | `inherit` | Default `3` (none). Values `inherit`, `default`, `0` (normal), `1` (light), `2` (mono), `3` (none). |
| `mkxp-z_fontHeightReporting` | `inherit` | Default `0` (nominal). `1` (rendered) can help if descenders are clipped. |
| `mkxp-z_fontOutlineCrop` | `inherit` | Default enabled. |
| `mkxp-z_loadFontsIntoMemory` | `default` | Default disabled outside Emscripten; this port sets `enabled`. |

Binding options:

- `mkxp-z_button-<RGSS button code>`: values `default`, `none`, `button-<n>`,
  `joypad-<id>-<port>`, `lightgun-<id>-<port>`, `mouse-<id>-<port>`. Codes used here:
  11 = `A` (ACTION), 12 = `B` (BACK), 13 = `C` (USE), 14 = `X` (JUMPUP),
  15 = `Y` (JUMPDOWN), 16 = `Z` (SPECIAL), 17 = `L` (AUX1), 18 = `R` (AUX2),
  21 = SHIFT, 22 = CTRL, 23 = ALT, 25–29 = F5–F9.
- `mkxp-z_scancode-<SDL scancode>`: keyboard key to RGSS input. The keys this port sets
  are 6 (C) and 29 (Z). Other useful defaults in the core: Enter 40 and Space 44 → `USE`;
  Esc 41 and X 27 → `BACK`; D 7 → `SPECIAL`; A 4 → `JUMPUP`; S 22 → `JUMPDOWN`;
  Q 20 → `AUX1` (LB); W 26 → `AUX2` (RB); left Shift 225 → `ACTION`.
- `mkxp-z_controller-<SDL controller button>`: maps raw controller buttons exposed
  through `Input::Controller`; this game does not use them.
- Preload and postload scripts placed in `<libretro system dir>/mkxp-z/Scripts/Preload`
  or `Postload` get generated options named `mkxp-z_preload-<hex>` and
  `mkxp-z_postload-<hex>` (hex is the UTF-8 file name). Values are `default`,
  `enabled`, `disabled`. The core enables only its built-in `kgl2_wrap.rb` and
  `win32_wrap.rb` preload scripts by default; user scripts need `enabled`.
- This port ships three preload scripts, `fixnum.rb`, `inputfix.rb` and `perf.rb`.
  They are staged in the app package as `overrides\preload\fixnum.rb`,
  `overrides\preload\inputfix.rb` and `overrides\preload\perf.rb`; at startup the
  host copies them to `LocalState\System\mkxp-z\Scripts\Preload` before the core
  loads, so a fresh install has all three scripts. `deploy_xbox.py` uploads the
  same files for development runs. The host's system directory is
  `LocalState\System`, so the sandbox paths `/System/Scripts/Preload/fixnum.rb`,
  `/System/Scripts/Preload/inputfix.rb` and `/System/Scripts/Preload/perf.rb` map
  there, and the three `mkxp-z_preload-*` options above enable them.

  `fixnum.rb` runs before the game's own scripts and adds:

  ```ruby
  Fixnum = Integer unless defined?(Fixnum)
  Bignum = Integer unless defined?(Bignum)
  Graphics.frame_rate = 60
  ```

  `inputfix.rb` also runs before the game scripts. In RGSS1/RGSS2 games (where
  `Input::UP` is an Integer) it wraps `Input.pressex?`, `triggerex?`, `repeatex?`,
  `releaseex?`, `repeatcount` and `timeex?` so Symbol key names are first mapped
  to SDL scancode numbers; other arguments pass through unchanged. RGSS3 games,
  where `Input::UP` is a Symbol and the native methods already resolve Symbols as
  button codes, are not wrapped.

  `perf.rb` also loads before the game scripts, but it patches `TilemapRenderer`
  lazily on the first `Graphics.update`, after the game defines that class. The lazy
  install is needed because this game's `Main` script (413_Main.rb) uses its own
  top-level loop and never calls `rgss_main`, so the core's postload scripts never
  run for this game. The fast path:
  - tracks `Table#[]=` and `Table#resize` writes to detect map data changes;
  - reuses tile bitmaps when `TileSprite#set_bitmap` gets the same bitmap;
  - handles idle, scroll, autotile and shift frames without the original per-cell
    scan;
  - falls back to the original `TilemapRenderer#update` for map, data, tone,
    color, viewport, bridge or zoom changes, or a full refresh.

  Before patching, `perf.rb` checks that `Table`, `TileSprite#set_bitmap`, the
  required `TilemapRenderer` methods and constants, and the `Game_Map` subpixel
  constants exist. If anything is missing, it logs one
  `[perf] Tilemap fast path disabled` line and keeps the original renderer.

  The core captures preload-script options during `retro_load_game` (inside
  `init_sandbox`), so the host's option override is applied before the core decides
  which preload scripts to load.

Troubleshooting switches (edit a copy of `runtime/core_options.json` to test):

| Symptom | Try |
| --- | --- |
| Missing or corrupt tiles / text | `"mkxp-z_textureSync": "eager"` |
| Text bottoms clipped | `"mkxp-z_fontHeightReporting": "1"` |
| Text too large or too small | adjust `"mkxp-z_fontScale"` (for example `"0.9375"` or `"1.0625"`) |
| Audio crackle or gaps | try `"mkxp-z_threadedAudio": "enabled"` (the core falls back to the non-threaded path when the host declines `SET_AUDIO_CALLBACK`) |
| Sound effects cut off | raise `"mkxp-z_SESourceCount"` up to `"32"` or `"48"` |
| Save state creation fails | raise `"mkxp-z_saveStateSize"` (for example `"256"`) |

## 3. Game overrides: `runtime/game_overrides/mkxp.json`

The override is strict JSON (no comments), with only options that the libretro core
actually reads from `mkxp.json`. The app package stages it as
`overrides\game\mkxp.json`; at startup the host copies it over
`LocalState\Game\mkxp.json` before loading the core.

```json
{
  "windowTitle": "Pokemon Eternal Emerald",
  "rgssVersion": 1,
  "defScreenW": 512,
  "defScreenH": 384,
  "pathCache": true,
  "subImageFix": true,
  "midiSoundFont": "soundfont.sf2",
  "SESourceCount": 16
}
```

| Key | Why it is kept |
| --- | --- |
| `windowTitle` | Shows the fan game's name instead of the generic "Pokémon Essentials v21.1" title. |
| `rgssVersion` | Sets RGSS1 explicitly. The game uses `RGSS104E.dll` and `Data\Scripts.rxdata`. |
| `defScreenW`, `defScreenH` | Keeps the game's native 512×384 (4:3) resolution. |
| `pathCache` | Default is already `true`; kept explicit because the game has about 26,000 files and Windows-style case-insensitive lookup matters. |
| `subImageFix` | Matches the core option and original game config; works around GLES texture synchronization problems. |
| `midiSoundFont` | `soundfont.sf2` is present in the game folder. Without it, MIDI BGM is silent. |
| `SESourceCount` | Matches the core option; 16 voices for busy battles. |

Keys intentionally **not** copied or added:

- `fullscreen`, `vsync`, `syncToRefreshrate`, `fixedFramerate`: parsed by mkxp-z, but in
  the libretro core the frontend owns timing and presentation (`#ifndef MKXPZ_RETRO` in
  `src/display/graphics.cpp` and `src/eventthread.cpp`). The host must present at 60 Hz
  with vsync and scale the 512×384 frame itself.
- `fixedAspectRatio`, `smoothScaling`, `integerScalingActive`, `integerScalingLastMile`:
  standalone-window scaling options. The core exposes 512×384 with aspect ratio
  512/384 (4:3) in `retro_get_system_av_info`. The host must preserve that 4:3 ratio
  (pillarbox on 16:9) and use bilinear filtering for the upscale. Note that
  `smoothScaling` is an integer (`0` nearest, `1` bilinear, `2` bicubic, `3` Lanczos3,
  `4` xBRZ), not a boolean; `"smoothScaling": true` would be rejected as the wrong type.
- `enableReset`, `enableSettings`: only read by the standalone SDL event thread
  (`src/eventthread.cpp`). They do **nothing** in the libretro core. Host reset handling
  is covered in section 5.
- `preloadScript`: not needed, because the mapping uses core options.
- `RTP`: not needed. `Game.ini` has empty `RTP1`/`RTP2`/`RTP3`, and the game folder
  contains all of its own assets (about 1.4 GB, including `Fonts` and `Data`). If a
  different RPG Maker game needs an RTP, the libretro core looks for it under
  `<libretro system dir>/mkxp-z/RTP`, and the host must provide `GET_SYSTEM_DIRECTORY`.
- `dataPathOrg`, `dataPathApp`: the libretro core uses the host's
  `RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY` for saves (the port points this at
  `LocalState\Save`). The fan game's `Data` folder, `Graphics`, `Audio`, `Fonts`,
  `Plugins`, `PBS` and `Game.ini` stay in the game directory.

RTP and save placement in the core:

- `/Game` is the game folder union-mounted with saves (read-only assets, writes go to
  the save directory).
- `/Save` is the host's save directory.
- `/System` is the host's system directory; the core creates `/System/mkxp-z`,
  `Scripts/Preload`, `Scripts/Postload`, and `RTP` under it. The host must create or
  allow writes to `LocalState\System` and `LocalState\Save`.

## 4. On-screen keyboard and keyboard fallback

### On-screen keyboard (text entry)

Games that use `Input.text_input = true` and `Input.gets` (for example Pokémon
Essentials `pbFreeText` / `pbEnterText` and `Window_TextEntry_Keyboard`) get an
on-screen keyboard from the launcher. The core reports the text-input mode to the
launcher through a private environment call, and the launcher draws the keyboard
with OpenGL ES.

- **Opening and closing.** The keyboard opens by itself when the game turns text
  input on. It closes by itself when the game turns text input off (normally right
  after OK or Cancel). **R3** opens and closes it at any time. When the keyboard is
  closed by R3 during text entry, the game stays in text input mode and R3 opens it
  again. In normal play R3 has no game function.
- **Screen layout.** While the keyboard is open, the game view moves to the top 57%
  of the window so the text field stays visible, and the keyboard fills the bottom.
  The FPS counter stays in the top-left corner.
- **Key layout.** Two pages share a 10-column grid. The letter page has
  `QWERTYUIOP`, `ASDFGHJKL`, `SHIFT ZXCVBNM .`, and `123 SPACE DEL OK ESC`. The numbers
  and symbols page has `1234567890`, `- _ = + ! ? . , : ;`, `@ # $ % & * ( ) / \`, and
  `ABC SPACE DEL OK ESC`. The `123` / `ABC` key switches pages.
- **Moving the highlight.** D-pad or left stick moves the highlight (up/down goes to
  the nearest key in the next row; left/right wraps inside the row). Hold for auto
  repeat. The selected key is gold; a key flashes green when it sends a character.
- **Typing and editing.** **A** types the highlighted key. **B** sends Backspace.
  **X** sends a space. **Y** switches between upper and lower case; Shift starts on
  and lowers itself after the first letter unless you lock it with Y. **Start** sends
  Enter (OK). **View** sends Escape (Cancel). **LT** and **RT** send the Left and
  Right arrow keys for the text cursor. The on-screen `SHIFT`, `DEL`, `OK` and `ESC`
  keys do the same things.
- **Gamepad is masked.** While the keyboard is open, the game does not see the
  controller buttons or sticks, so typing does not move the player or open menus.
  The game still sees the keys the keyboard sends.
- **Typed text is not logged.** The launcher log records only keyboard actions such
  as `vkb: opened`, `vkb: type letter` and `vkb: closed`; it never writes the typed
  characters, so passwords stay private.
- **Symbol key names need `inputfix.rb`.** In the libretro core's sandbox, RGSS1
  games that call `Input.triggerex?(:RETURN)` or `Input.triggerex?(:BACKSPACE)` with a
  Symbol get `false`, because the sandbox resolves Symbol arguments only for RGSS3.
  `inputfix.rb` (section above) maps those Symbol names to SDL scancode numbers
  before calling the native methods. Without it, typed characters arrive but Enter,
  Backspace, Esc and the arrow keys do nothing in Essentials.

### USB keyboard fallback (optional)

If the host forwards a USB keyboard through `RETRO_DEVICE_KEYBOARD`, the core's default
scancode map already gives: arrow keys, Enter/Space = `USE`, Esc/X = `BACK`, left Shift =
`ACTION`, A = `JUMPUP` (Following toggle), S = `JUMPDOWN`, D = `SPECIAL` (Ready Menu),
Q = `AUX1` (fast-forward), W = `AUX2`. The port's two scancode overrides add the
Essentials v21.1 defaults Z = `ACTION` (Mega/Z-Move/Pause) and C = `USE`.
The host forwards USB keyboard key down/up events to the core; typed characters for
text entry come from the on-screen keyboard above.

The Readme keys therefore line up as: Z → Mega/Z-Move, Q → speed, D → Ready Menu,
A → Following toggle, Enter → relearn prompt (move menu), X → leave.

If the host does not forward keyboard state, these options have no effect and are
harmless. The F1 key-choice menu does not exist in the libretro core, and F12 is not
handled by it.

## 5. Soft-reset warning and host rules

The fan game's `Readme.txt` lists two serious soft-reset bugs:

> "If you soft reset during a Pokémon World Tournament battle instead of closing the
> game completely, experience will stop being gained in normal battles afterwards.
> Enemy trainers may also have the same number of Pokémon as the tournament format
> you selected."
>
> "If you soft reset the game and then attempt to enter the Pokémon World Tournament,
> the game may crash before the tournament menu appears."

Therefore:

- **Menu / Start toggles the launcher FPS counter**, not a reset.
- Do **not** bind `retro_reset()` or any core reset command to a controller shortcut.
- Do **not** add a Start+Select or Back+Start reset combo for this game.
- To restart, close and relaunch the app. The game saves before entering the
  tournament, so a full close/relaunch is the safe fix.
- `enableReset: false` in `mkxp.json` is not a substitute: the libretro core does not
  read that key.
- The hidden title-screen save delete combo (`CTRL + BACK + DOWN`) is unreachable on a
  controller because `CTRL` (`mkxp-z_button-22`) is set to `none`.

## 6. Verification and source notes

Checked while writing these files:

- Essentials v21.1 aliases: `Maruno17/pokemon-essentials`, tag `v21.1`,
  `Data/Scripts/001_Technical/004_Input.rb`.
- Essentials controls and save-delete combo:
  `Data/Scripts/016_UI/001_Non-interactive UI/002_UI_Controls.rb` and
  `001_UI_SplashesAndTitleScreen.rb`.
- Fan game controls: `..\pokemon\Readme.txt`; fast-forward:
  `Plugins\Delta Speed Up\_Main_Script.rb`; following toggle:
  `Plugins\Following Pokemon EX\Configuration\000_Config.rb` and
  `Script Additions\Refresh.rb`; Mega/Z-Move and Ready menu context:
  `Plugins\[DBK_000] Deluxe Battle Kit\[000] Essentials Patches\[003] Command Menu Refactor.rb`,
  `Plugins\[DBK_000] Deluxe Battle Kit\[001] Deluxe Utilities\[005] Mega Evolution.rb`,
  and `Plugins\[MUI_004] Improved Field Skills\[001] Field Skills.rb`.
- mkxp-z libretro core: `white-axe/mkxp-z`, branch `libretro`, commit `1bff60b`:
  `src/core-options.h`, `src/input/input-retro.cpp`, `src/input/keybindings.cpp`,
  `src/core.cpp`, `src/config.cpp`, `src/display/graphics.cpp`, `src/eventthread.cpp`.
- Option values and JSON syntax were validated with `tools/make_payload_config.py` and
  `python -m json.tool`.

Verified on Xbox with packages 1.0.15.0 and 1.0.17.0: the launcher loads all 14
`core_options.json` overrides, loads `fixnum.rb` and `perf.rb`, and the remapped
buttons (A/B/X/Y, View, Y, LB, RB) work in the game. In the 1.0.17.0 test both
preload files were deleted from `LocalState` before launch; the host copied them
from the package and the game booted normally. The 60 fps setting, FPS counter
toggle and tilemap fast path are covered in the README verification status.

Verified on Xbox with package 1.0.18.0: the launcher loads all 15
`core_options.json` overrides and copies `fixnum.rb`, `inputfix.rb` and `perf.rb`
from the package. On the Pokémon Eternal Emerald name-entry screen the on-screen
keyboard opened by itself, typed letters, a space and two Backspace presses reached
the game, and Start (Enter) confirmed the name, closed the keyboard and moved the
game to the intro. The `inputfix.rb` preload was verified with a temporary probe
preload in the 1.0.17.x test packages (same core, shim and keyboard code; the probe
was removed from the shipping package): for Enter, Backspace, Esc, Left and Right,
`triggerex?` with the Symbol name returned true on the key edge (same as the
integer scancode call), and `pressex?` returned true for both forms.
