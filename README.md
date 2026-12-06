# ExCamera

**First- and third-person cameras for Exanima.** See the fight through your character's eyes, or follow them from close behind, with the game's own camera one key away.

<!-- Screenshots go here: first person in combat, third person exploring, the Settings tab. -->

**[Download the latest release](https://github.com/NecrosisDev/ExCamera/releases/latest)** — Windows x64 | Exanima 0.9.5.2g:
- **Standalone (easiest, no mod loader needed):** `ExCamera-<version>-minimal.zip` — extract anywhere and run `ExCamera.exe`.
- **EMTK plugin edition:** `ExCamera-<version>-emtk.zip` (plus `EMTK-native-b422845-win64.zip` if your EMTK `0.1.0-dev` `b422845` install does not yet have native `.dll` plugin support).
- **OpenXR preview:** `ExCamera-<version>-openxr.zip` — standalone launcher and headset runtime loader. Use the included setup guide. Headset play remains experimental.

## What it does

- **First person** with a soft aim oval: the mouse moves your aim, and the view follows as you push toward the edge.
- **Third person** that stays close, moves in for combat, and eases around pillars and passers-by instead of pumping in and out.
- **Guarding by hand,** if you want it: the game blocks for you by default. Set Combat > Blocking and aim > **Block** to **Hold RMB** and you raise your guard yourself by holding right mouse.
- **Threat markers:** soft arcs point toward attackers who are off screen or near its edge.
- **Kick and Jump keys,** unbound until you choose them under Controls > Keys.
- **Slow motion:** a key that slows the game to a quarter of its speed until you press it again, and an option that slows the game for a moment on each kill. Both are off until you set them under Controls > Keys.
- **Object handling:** pick things up, turn them freely in 3D, throw them, and drop items from your inventory onto the floor.
- **Wounds and blood:** cuts, stab holes and bruises stay on bodies where weapons got through, with blood running from fresh cuts.
- **Graphics extras,** all optional: contact shadows, focus blur, anti-aliasing, surface detail on items and armour, and a hurt and off-balance effect.
- **Texture replacements:** `.dds` files named after a game texture, in a `textures` folder beside `first-person.ini`, are used in its place. Put them there before the game starts (the folder is read once). Each must be in the same DDS format as the texture it replaces, with all mip levels.
- **Controller buttons** for Kick, Jump, Guard and Swap shoulder, unbound until you choose them under Controls > Controller.
- **Settings inside the game's own Settings window,** on the Mod Settings tab, with Apply, Cancel and Defaults. You don't need to edit a file to play; a few rarely needed values exist only in `first-person.ini`.

## Install

### Option A: Standalone Launcher (`ExCamera-<version>-minimal.zip` — Recommended for most players)

1. Extract `ExCamera-<version>-minimal.zip` anywhere and keep its files together.
2. Run `ExCamera.exe` each time you play. It starts Exanima through Steam, or attaches if the game is already running.
3. The launcher's small window closes once the mod has started, and on a normal start a line in the game's message log says ExCamera is ready and names its keys. Hold **Shift** while starting `ExCamera.exe` to reset to default settings (keeping a backup).

### Option B: EMTK Mod Loader (`ExCamera-<version>-emtk.zip`)

1. Close Exanima and EMTK. Stock **EMTK 0.1.0-dev (`b422845`)** leaves native `.dll` plugin startup disabled: download the companion `EMTK-native-b422845-win64.zip` from the same release, back up `emtk_framework.dll` and `emtk_launcher.exe`, and copy both replacements from the archive’s `install` folder into place. The companion archive includes the minimal Rust source patch, upstream commit, build instructions, licenses, and SHA-256 hashes. ([Toolkit upstream](https://github.com/ExanimaModding/Toolkit))
2. In Steam, right-click **Exanima > Manage > Browse local files**, open `mods`, and create `mods\ExCamera`.
3. Extract all files from `ExCamera-<version>-emtk.zip` directly into `mods\ExCamera` (`config.toml`, `manifest.toml`, and `ExanimaFirstPerson.dll` side by side).
4. Enable **ExCamera** in your EMTK profile and launch Exanima through EMTK.

**Updating & uninstalling:** Close the game before replacing or removing files. Your saved preferences live in `Documents\ExCamera\first-person.ini` and carry over across updates and between standalone and EMTK editions.

**Verifying downloads:** Compare `Get-FileHash <archive>.zip` in PowerShell against `SHA256SUMS.txt` on the release page.

**Works with Exanima 0.9.5.2g** on Windows x64 (Steam build 25803178, standard and Hellmode). On another game version it either refuses to start and changes nothing, or runs with a warning in the game's log when untested.

## What the DLL does on your PC

ExCamera runs inside the game process, reading game state and adjusting camera, input and OpenGL rendering in memory. It saves preferences in `Documents\ExCamera` and writes local diagnostic files (`first-person-status.json` and, after a fault, `fault-log.txt`). Optional OpenTrack head tracking listens on `127.0.0.1:4243` (loopback UDP) **only** when you turn head tracking on in Mod Settings.

Artifacts built and published by the GitHub release workflow have build provenance attestations. Verify an attested DLL with:

```powershell
gh attestation verify .\ExanimaFirstPerson.dll --repo NecrosisDev/ExCamera --signer-workflow NecrosisDev/ExCamera/.github/workflows/release.yml
```

## Keys

| Key | What it does |
| --- | --- |
| **F6** | Step through first person, third person and the game's camera. With Controls > Switching views > **F6 cycle** set to **1st/3rd only**, a tap flips the two and holding F6 for half a second shows the game's camera. After F7, F6 turns the mod back on |
| **F7** (hold 1 s) | Stop the mod and give the camera back to the game |
| **F8** | Open Settings and free the pointer; press again to close without saving. Works in first person, third person and at the title screen |
| **F9 / F10** | Lower / raise the field of view by 5°. In third person they change third person's own FOV if you gave it one |
| **F11** | Reset the field of view: 75° in first person, or third person back to "Same" |
| **Mouse wheel** | In third person: camera distance, 25 cm a notch. While holding an object: how far away you hold it. To throw it, roll the wheel away from you and let go at once |
| **Middle mouse** | Turn the view to where you are aiming |
| **Cursor Look** (the game's own key) | A press frees the pointer while exploring; press again to look around. Also frees it to click Next Fight after an arena fight |
| **Hold right mouse** | While holding an object: turn it without moving the view. This is the **Turn item** key; Controls > Keys can change it. In combat, with Block set to Hold RMB: raise your guard |

Kick, Jump, Swap shoulder and Slow motion (Controls > Keys), Flip swing side (Combat > Blocking and aim) and the controller buttons (Controls > Controller) have no key until you pick one in Mod Settings.

The game's main menu has a **First Person** page under MANUAL with the full guide.

## Optional integrations

ExCamera runs standalone with no other mods needed. If ExanimaLua (`ScriptRuntime.dll`) is also loaded, ExCamera hosts other mods' settings tabs in its Settings window and renders fire, stone skin, closing wounds, burns and severed limbs when supplied. Without ExanimaLua those parts stay off and cost nothing.

## VR (experimental)

The separate OpenXR preview includes a setup guide and remains experimental. To compile it yourself, see [CONTRIBUTING.md](CONTRIBUTING.md).

## Building from source

Windows 10/11 x64, Python 3.10+, and Visual Studio 2022 C++ Build Tools. No game files are needed to compile.

```powershell
# Standalone launcher + DLL package (build/ExCamera-<version>-minimal.zip)
python build.py --package --wx

# Launcher-free EMTK plugin package (build/emtk/ExCamera-<version>-emtk.zip)
python build.py --emtk --package --wx
```

Build options, tests, VR builds, profiling and the release process are in [CONTRIBUTING.md](CONTRIBUTING.md). How the mod fits together is in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). Changes per version are in [CHANGELOG.md](CHANGELOG.md).

## License

[MIT](LICENSE). The bundled MinHook library keeps [its own license](src/vendor/minhook/LICENSE.txt). No game files are distributed here.
