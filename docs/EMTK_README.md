# ExCamera — First-Person, Third-Person & Head Tracking for Exanima

**Version:** 0.4.0 | **Target:** Windows x64 (`Exanima 0.9.5.2g`) | **Edition:** EMTK Native Plugin

ExCamera brings physical first-person, over-the-shoulder third-person, and OpenTrack rotational head tracking to *Exanima* while keeping physics, collisions, and combat authoritative.

> **Standalone option:** If you do not use Exanima Modding Toolkit (EMTK), download `ExCamera-0.4.0-minimal.zip` instead and run `ExCamera.exe` directly with zero mod-loader setup.

---

## Quick Controls In-Game

- **`F6`** — Cycle camera views (First-Person -> Over-the-Shoulder Third-Person -> Vanilla Overhead)
- **`F8`** (or **Esc -> Settings -> ExCamera**) — Open full in-game ExCamera settings (FOV, third-person framing, combat cues, manual RMB blocking, kick style, visual effects, keybinds)
- **`F9` / `F10` / `F11`** — Decrease / Increase / Reset Field of View
- **Hold `F7` (1 second)** — Safely stop ExCamera and restore vanilla overhead mid-session (`F6` re-enables)

---

## EMTK Settings vs. In-Game Settings

Use the **Settings** tab in EMTK (or EMTK's in-game **Plugin -> Settings** panel) for session/hardware toggles:
- **Head Tracking (OpenTrack UDP)** & **OpenTrack UDP Port** (`127.0.0.1:4242` by default)
- **Start in Third Person**
- **Allow Other Camera/Render Hooks**

Headset VR requires the standalone OpenXR build.

All gameplay, camera framing, FOV, combat, keybind, and visual settings live inside Exanima's native **Settings -> ExCamera** (`F8`) menu and save automatically to `Documents\ExCamera\first-person.ini`.

---

## Installation & Native EMTK Setup

1. **One-time EMTK native plugin update:** Stock EMTK `0.1.0-dev` (`b422845`) ships with native `.dll` plugin loading and the launcher Settings view unfinished. Download `EMTK-native-b422845-win64.zip` from the ExCamera release page and copy `install\emtk_framework.dll` (and `install\emtk_launcher.exe`) into your EMTK folder after backing up the originals.
2. **Install ExCamera:** Extract `ExCamera-0.4.0-emtk.zip` into `Exanima\mods\ExCamera` so `ExanimaFirstPerson.dll`, `config.toml`, `manifest.toml`, `settings.toml`, `README.md`, `CHANGELOG.md`, and `LICENSE` sit side-by-side.
3. **Enable & Launch:** Check **ExCamera** in your EMTK profile and click **Launch**.

---

## Links

- **Releases & Source:** https://github.com/NecrosisDev/ExCamera
- **EMTK Upstream:** https://github.com/ExanimaModding/Toolkit
