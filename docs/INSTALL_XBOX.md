# RPG Maker XP UWP — Xbox install guide

`RPGMakerXPUWP` is an **unofficial** x64 UWP launcher for RPG Maker XP games built with
Pokémon Essentials, packaged for **Xbox Series S and Xbox Series X in Developer Mode**.
This repository contains **only the launcher**: the host frontend, package manifest and
artwork, runtime configs, and PC-side tools. The mkxp-z libretro core and ANGLE are
**not** in this repository; supply them when you build the package. The package contains
**no game data and no official Pokémon artwork**. You supply the fan game folder (for
example `..\pokemon`, "Pokemon Eternal Emerald Complete").

This project is not affiliated with Nintendo, Game Freak, The Pokémon Company, or
Gotcha Gotcha Games / Enterbrain. RPG Maker XP and Pokémon are trademarks of their
owners. Dev Mode packages are self-signed and cannot be installed on a retail-mode
console.

---

## 1. What you need

- An Xbox Series S or Xbox Series X with **Developer Mode** enabled. Activating Dev
  Mode uses the Xbox Dev Mode app and a Microsoft/Partner Center developer account,
  and Microsoft charges a one-time activation fee. Check the current price and terms
  in the Dev Mode app or on Microsoft's developer site.
- Developer Mode enabled in **Xbox Dev Home**, with **Remote Access / Device Portal**
  turned on, a Device Portal user name and password, and the console IP address shown
  on the console. The PC and console must be on the same network.
- A Windows PC with Python 3.10+ and Pillow (`pip install pillow`) plus the Windows
  SDK `makeappx.exe` and `signtool.exe` (Windows Kits `10.0.26100.0` x64 is used by
  default).
- The built launcher (`build/RPGMakerXP.exe`, from `tools/build_host.py`), the ANGLE
  UWP headers, import libraries, and runtime DLLs (`libEGL.dll`, `libGLESv2.dll`), and
  a UWP-built mkxp-z libretro core DLL (`mkxp-z_libretro.dll`). ANGLE and the core are
  not in this repository; see the project README.
- A code-signing certificate (or use `--no-sign` for an inspection-only package).
- The fan game folder (`..\pokemon`) with at least `Game.ini`, `mkxp.json`,
  `Data\Scripts.rxdata`, `Data\*.rxdata`, `Graphics\`, and `Audio\`.

While the console is in Developer Mode, retail games are not available. Use
**Switch to retail** in Dev Home to play normal Xbox titles. Switching back to Dev
Mode does not remove installed Dev Mode apps.

---

## 2. Xbox Dev Mode limits

Microsoft documents the UWP resource budgets for Xbox One and Xbox Series X|S in
[System resources for UWP apps and games on Xbox One](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/system-resource-allocation).
These limits apply to packages launched normally (for example from Dev Home or Device
Portal). They do **not** apply while an app is running under the Visual Studio
debugger, so a debugger run is not a valid memory or performance test.

| Resource | App mode (default) | Game mode (`expandedResources`) |
| --- | --- | --- |
| Foreground memory | **1 GB** maximum | **5 GB** maximum |
| Background memory | 128 MB | 128 MB (games are suspended/terminated in the background) |
| CPU | Shared 2–4 cores (depends on other apps/games) | **4 exclusive + 2 shared cores** |
| GPU | Shared, up to 45% of the GPU | **Full available GPU cycles** |
| DirectX on Xbox Series S/X | DirectX 11 FL 11.0, DirectX 12 FL 11.0 | DirectX 11 FL 11.0, DirectX 12 FL 11.0 |
| DirectX on Xbox One | DirectX 11 FL 10.1, DirectX 12 not supported | DirectX 11 FL 10.1, DirectX 12 FL 11.0 |
| Architecture | x64 only | x64 only |

Key points for this port:

- `packaging/AppxManifest.xml` declares
  `<rescap:Capability Name="expandedResources" />`, so the app runs as a **game** and
  can use the 5 GB / 4+2 core / full GPU budget instead of the 1 GB app budget.
  Installing the package is not enough by itself on every console: if the Xbox shows
  a choice or lets you change an app's type, set **App type = Game** in Dev Home /
  Device Portal. The launcher logs its working-set size so you can verify memory use.
- Series S is designed for **1440p** output and Series X for **4K**. The runtime draws
  the game at its native **512×384** and scales it with the aspect ratio preserved, so
  extra resolution costs little.
- The port uses ANGLE (OpenGL ES on Direct3D 11) and Direct3D 11 UWP APIs. That is
  within the Series S/X Feature Level 11.0 budget. Xbox One is not the target and is
  not tested; its lower limits and DirectX feature levels may cause failures.
- UWP restrictions that matter here: DLLs must be inside the signed package and
  loaded from the package (the core is staged at `cores\mkxp-z_libretro.dll`); only
  Xbox-compatible controllers are guaranteed with `Windows.Gaming.Input`; loopback
  networking and many desktop Win32 APIs are unavailable. This port does not need
  networking, and it uses the app's `LocalState` folder or a USB drive for files.
- Retail mode on a console cannot install this self-signed package. There is no store
  listing and no retail-mode workaround in this project.

References:
[Microsoft Learn resource limits](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/system-resource-allocation) ·
[DirectX and UWP on Xbox Series X|S (Chuck Walbourn)](https://walbourn.github.io/directx-and-uwp-on-xbox-series-x-s) ·
[Game Mode / `expandedResources`](https://walbourn.github.io/directx-and-uwp-on-xbox-one/).

---

## 3. Build and pack on the PC

Run from the project root:

```sh
# 1. Build the UWP launcher executable -> build\RPGMakerXP.exe
#    Put ANGLE in third_party\angle (ignored by git), pass --angle DIR,
#    or set ANGLE_ROOT. See the README for the required ANGLE layout.
python tools/build_host.py

# 2. Stage, pack and sign -> build\RPGMakerXPUWP_<version>_x64.appx
#    Put the UWP core at third_party\mkxp-z\out\mkxp-z_libretro.dll (ignored by git),
#    or pass --core PATH / set MKXP_CORE_DLL. The upstream desktop core will NOT work.
#    Put the ANGLE runtime DLLs in third_party\angle\runtime, pass --angle-dir,
#    or set RPG_ANGLE_DIR.
python tools/pack_uwp.py
```

`pack_uwp.py`:

- stages `build\layout` with `RPGMakerXP.exe`, the supplied
  `cores\mkxp-z_libretro.dll`, `core_options.json`, `input_profile.json`, the
  runtime override files (`overrides\game\mkxp.json`, `overrides\preload\*.rb`),
  `libEGL.dll`, `libGLESv2.dll`, `AppxManifest.xml`, generated `Assets\*.png`, a
  short `README.txt`, and a `cores\mkxp-z_libretro.info` marker;
- takes the core from `--core` or `MKXP_CORE_DLL` (or the ignored
  `third_party\mkxp-z\out\mkxp-z_libretro.dll`);
- finds the ANGLE UWP runtime in `--angle-dir`, `RPG_ANGLE_DIR`, or the ignored
  `third_party\angle\runtime` (`libEGL.dll` and `libGLESv2.dll`);
- signs with the `TheCitadelDev` certificate (set `RPG_SIGN_PFX`, `RPG_SIGN_CER`,
  `RPG_SIGN_PASS`, or place the `.pfx` and `.cer` in the ignored `signing\`
  folder; signing requires `RPG_SIGN_PASS` and has no default password), and copies
  `TheCitadelDev.cer` to `build\TheCitadelDev.cer`;
- packs the manifest version as `build\RPGMakerXPUWP_<version>_x64.appx`.

Useful flags:

| Flag | Purpose |
| --- | --- |
| `--exe PATH` | Use a host executable other than `build\RPGMakerXP.exe`. |
| `--core PATH` | Use a specific UWP `mkxp-z_libretro.dll` (also `MKXP_CORE_DLL`). |
| `--angle-dir DIR` | Use specific UWP `libEGL.dll` / `libGLESv2.dll` files. |
| `--skip-core` | Smoke-test packing only. The package is **not runnable** without the core. |
| `--no-sign` | Make an unsigned package for inspection only. |
| `--no-assets` | Keep the existing PNGs in `packaging\Assets`. |

### Create a signing certificate

The manifest publisher (`CN=TheCitadelDev`) must match the certificate subject. To
make your own self-signed certificate, run this in PowerShell from the repository
root:

```powershell
$cert = New-SelfSignedCertificate -Type Custom -Subject "CN=TheCitadelDev" `
  -KeyUsage DigitalSignature -KeyExportPolicy Exportable -FriendlyName "RPGMakerXP UWP Dev" `
  -CertStoreLocation "Cert:\CurrentUser\My" `
  -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3","2.5.29.19={text}")
$pw = ConvertTo-SecureString -String "change-me" -Force -AsPlainText
New-Item -ItemType Directory -Force signing | Out-Null
Export-PfxCertificate -Cert $cert -FilePath "signing\TheCitadelDev.pfx" -Password $pw | Out-Null
Export-Certificate -Cert $cert -FilePath "signing\TheCitadelDev.cer" | Out-Null
```

Then set the password and pack (in Git Bash):

```sh
export RPG_SIGN_PASS="change-me"
python tools/pack_uwp.py
```

The `signing\` folder is ignored by git. Keep the `.pfx` and its password private.
To use another name, change `Publisher` in `packaging\AppxManifest.xml` and the
certificate subject together. `pack_uwp.py --no-sign` makes an unsigned package
for inspection only. New certificates must be trusted on the Xbox Dev Mode console
before installation; `deploy_xbox.py` sends the certificate from
`build\TheCitadelDev.cer` (or `--cert PATH`) when it installs the package.

To change the version, edit `<Identity ... Version="..."/>` in
`packaging\AppxManifest.xml` before packing.

The package never includes the 1.4 GB fan game. It stays small so install/update is
fast, and the game is uploaded to the console's `LocalState\Game` folder (or read from
USB).

---

## 4. Install and deploy to the Xbox

Set the console address and Device Portal login (or pass `--host`, `--user`,
`--password`):

```sh
set XBOX_HOST=192.168.1.50
set XBOX_USER=dev
set XBOX_PASSWORD=your-dev-portal-password
python tools/deploy_xbox.py --wait 30
```

What `deploy_xbox.py` does:

1. Stops an older `RPGMakerXPUWP` install if one is running.
2. Installs `build\RPGMakerXPUWP_<version>_x64.appx` with
   `build\TheCitadelDev.cer` as the trust certificate through Device Portal.
3. Launches the app once to create `LocalState`, then stops it.
4. Creates `LocalState\Game`, `LocalState\Save`, and `LocalState\System`.
5. Uploads the fan game to `LocalState\Game` with resume support. Files already on the
   console with the same size are skipped. Only these folders are uploaded:
   `Audio`, `Data`, `Fonts`, `Graphics`, `PBS`, `Plugins`. Top-level data/config files
   (`Game.ini`, `mkxp.json`, `soundfont.sf2`, `Readme.txt`, and other non-executable
   files) are uploaded too. Windows-only `Game.exe`, `RGSS104E.dll`,
   `x64-msvcrt-ruby310.dll`, `zlib1.dll`, and helper `.exe` files are skipped because
   the Xbox runs the mkxp-z core instead.
6. The launcher applies the packaged overrides on every start: it copies
   `overrides\game\mkxp.json` to `LocalState\Game\mkxp.json` and
   `overrides\preload\*.rb` to `LocalState\System\mkxp-z\Scripts\Preload` before
   loading the core, so a fresh install has the game config and preload scripts.
   `deploy_xbox.py` also uploads the same files from `runtime\game_overrides\` and
   `runtime\preload\` when present. Core options (`core_options.json`) are packaged
   beside `RPGMakerXP.exe` and loaded by the launcher at startup.
7. Launches the app, waits, saves a screenshot to `build\shots\latest.png`, prints the
   process working set (MB), and downloads `LocalState\rpgmakerxp.log` to
   `build\shots\rpgmakerxp_<tag>.log`.

The first game upload is about **1.4 GB / ~26,000 files**. Device Portal upload can
be slow (tens of minutes at a few MB/s). The transfer is resumable: if it is
interrupted, run the same command again. For a faster first copy, use the USB method
below.

### CLI options

| Option | Meaning |
| --- | --- |
| `--host`, `--user`, `--password`, `--port` | Device Portal connection (`https://<host>:11443`). Defaults come from `XBOX_HOST`, `XBOX_USER`, `XBOX_PASSWORD`. |
| `--appx PATH` | Install a specific `.appx` (default: manifest version under `build\`). |
| `--cert PATH` | Dev certificate `.cer` uploaded with the package (default: `build\TheCitadelDev.cer`). |
| `--game PATH` | Fan game folder to upload (default: `..\pokemon`, or `RPGMAKERXP_GAME_SRC`). |
| `--skip-install` | Use the already-installed package; only upload/launch. |
| `--skip-data` | Do not upload game data or overrides; just launch and capture logs (the launcher still installs the packaged overrides). |
| `--overrides-only` | Do not upload the game tree; only apply runtime overrides/preload scripts, then launch. |
| `--skip-overrides` | Upload game data but skip uploading `runtime\game_overrides` and `runtime\preload` (the launcher still installs the packaged overrides). |
| `--clean` | Uninstall the package first. **Deletes `LocalState`, including saves and uploaded game data.** |
| `--logs-only` | Only download and print `LocalState\rpgmakerxp.log`. |
| `--wait SECONDS` | Wait before screenshot/log capture (default 20). |
| `--shot PATH`, `--tag NAME` | Screenshot output path and log tag. |

Examples:

```sh
# Re-run after uploading already finished (fast, launches only)
python tools/deploy_xbox.py --wait 30

# Only grab the latest log after a manual test
python tools/deploy_xbox.py --logs-only --tag after-boot

# Fresh start: removes saves and uploaded game data, then reinstalls everything
python tools/deploy_xbox.py --clean --wait 30
```

---

## 5. USB drive fallback

If Device Portal upload is too slow, put the game on a USB drive:

1. Format the drive as **NTFS** (recommended for UWP read/write permissions; exFAT
   may work on some consoles but is less reliable for app access).
2. On the PC, copy the prepared game data (the same filtered folders/files listed
   above) into a folder named `pokemon` or `Game` at the **root of the USB drive**,
   for example `E:\pokemon\Game.ini`, `E:\pokemon\Data\...`, `E:\pokemon\Graphics\...`.
   You can also place it under `E:\Games\pokemon`. Do not copy the Windows `.exe` or
   `.dll` files; they are not used.
3. Eject the drive safely, connect it to the Xbox, and start **RPG Maker XP UWP**.
   The host looks for game data in `LocalState\Game`, the package folder, and attached
   USB drives (`D:`–`Z:`) at the drive root or in a short folder such as `Game`,
   `pokemon`, or `Games\pokemon`. If it cannot find the game, the launcher screen and
   `LocalState\rpgmakerxp.log` show what it looked for.
4. Saves and settings always stay in `LocalState\Save`, even when game data comes from
   USB. Back up saves before uninstalling the app or using `--clean`.

A USB copy avoids uploading 1.4 GB through Device Portal, but the app package still
needs to be installed once.

---

## 6. Saves, logs and data locations

| Item | Console path | PC copy made by `deploy_xbox.py` |
| --- | --- | --- |
| Fan game data | `LocalState\Game` | uploaded from `..\pokemon` |
| Saves | `LocalState\Save` | use Device Portal File Explorer, or add tooling |
| Runtime log | `LocalState\rpgmakerxp.log` | `build\shots\rpgmakerxp_<tag>.log` |
| Screenshot | — | `build\shots\latest.png` |
| Package / cert | installed by Device Portal | `build\RPGMakerXPUWP_<version>_x64.appx`, `build\TheCitadelDev.cer` |

Console paths are inside the app's LocalAppData:
`\\LocalState\...` as seen by Device Portal's file API. To back up saves, open Device
Portal → **File Explorer** → select **RPG Maker XP UWP** → `LocalState\Save`, or
download the files with the portal's file API. To back up the fan game after edits,
the original remains in the PC folder; `LocalState\Game` is a copy on the console.

---

## 7. First launch and controls

Start **RPG Maker XP UWP** from Dev Home or the Xbox apps list. If the game data is
missing, the host shows a launcher/help screen with the expected folder layout instead
of crashing. A small FPS counter is drawn in the top-left corner by default; press
**Menu / Start** to toggle it. On text-entry screens (such as the player name
screen) an on-screen keyboard opens by itself; press **R3** to open or close it by
hand. Controller mapping, the keyboard layout, fast-forward, and in-game shortcuts
are in [`CONTROLS.md`](CONTROLS.md).

If the screen stays black, wait 10–20 seconds for the Ruby core to load the large
plugin set, then fetch the log with:

```sh
python tools/deploy_xbox.py --logs-only --tag black-screen
```

---

## 8. Troubleshooting

| Symptom | What to check |
| --- | --- |
| `0x800B0109` / certificate not trusted during install | Install `build\TheCitadelDev.cer` with the package (`--cert`) or trust it in Xbox Device Portal → Certificates. The manifest publisher is `CN=TheCitadelDev`; the PFX and CER must match. |
| `Device Portal rejected the login (HTTP 401)` | Use the Device Portal user/password from Dev Home, not the Microsoft account password. Set `XBOX_USER` / `XBOX_PASSWORD` or pass `--user`/`--password`. |
| Device Portal stops answering after a deploy | Reboot the console (Xbox button → **Restart console**), wait for Dev Mode to come back, then run `deploy_xbox.py` again. Avoid `--clean` unless you accept losing LocalState/saves. |
| Install fails on `Microsoft.VCLibs.140.00` | Install the x64 UWP Visual C++ runtime dependency (`Microsoft.VCLibs.x64.14.00.appx`) through Device Portal or Dev Home, then retry. |
| App installs but exits or shows an error about the core | Make sure the package was packed **without** `--skip-core` and contains `cores\mkxp-z_libretro.dll`. Re-run `python tools/pack_uwp.py`, reinstall, and check `rpgmakerxp.log`. |
| "Game data not found" / launcher screen | Upload the game (`python tools/deploy_xbox.py`, after stopping `--clean` runs) or use the USB layout. Verify `LocalState\Game\Game.ini`, `mkxp.json`, and `Data\Scripts.rxdata` exist. |
| Low memory / allocation failure | Confirm **App type = Game** so `expandedResources` applies (5 GB budget), close other running apps, and check the logged working set. Without Game mode the limit is 1 GB. |
| Works in Visual Studio debugger, fails from Dev Home | Debugger runs ignore the 1 GB/5 GB budgets and other checks. Always test with Device Portal/Dev Home as described here. |
| Core loads but game stops during a specific feature | Fetch `--logs-only`; the mkxp-z VFS puts saves in `LocalState\Save` and provides no Windows DLL loading or online play. |
| Changing the app version | Bump `<Identity ... Version>` in `packaging\AppxManifest.xml`, re-run `pack_uwp.py`, then `deploy_xbox.py` (without `--clean` to keep saves). |

If you need a completely fresh state, remember that `--clean`, uninstalling through
Dev Home, or resetting Dev Mode removes `LocalState` and therefore saves and uploaded
game data. Keep a backup of `LocalState\Save` first.
