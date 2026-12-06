ExCamera | Standalone OpenXR preview for Exanima 0.9.5.2g
Windows x64 | Experimental headset support

INSTALL
1. Extract the whole ZIP into a fresh folder. Keep openxr_loader.dll beside
   ExanimaFirstPerson.dll. Start your PC VR runtime and make sure it is the
   active OpenXR runtime. For SteamVR, check Settings > OpenXR on the desktop.
2. Turn off anti-aliasing in Exanima's own graphics settings. If you force
   anti-aliasing in your graphics driver, disable it for Exanima as well.
3. Run ExCamera.exe. Open Mod Settings with F8, set VR > VR headset to On,
   apply, then restart Exanima using ExCamera.exe. If VR is already enabled
   in your saved settings, the preview uses that setting at startup.
4. If VR stays on the monitor, check the native game log and
   first-person-status.json beside the launcher. With the runtime ready,
   apply VR headset Off, then On to retry in-game.

CONTROLS
The right-handed defaults are below. Changing VR main hand swaps the roles.
- Off-hand stick walks; main-hand stick turns and aims teleport on release.
- Grip picks up and releases eligible loose items.
- Main-hand trigger attacks or clicks in menus. Off-hand trigger modifies stabs.
- Tap the menu button for the game menu. Hold it for 1.5 seconds to recenter.
- Raise and turn the off-hand wrist to see its menu. Aim and click with the
  main hand. The wrist menu can save a diagnostic report.
- VR hand weapons and VR kick are experimental and off by default.
- Use Power casts the selected native power using the game's aim. Select a
  power and close the native power bar first. Press off-hand A on Index,
  or off-hand X on the left Touch controller (A on the right Touch controller
  with left-handed controls). Other profiles have no default binding.
- Optional trackers: assign Waist, Left Foot, and Right Foot in SteamVR,
  select Standing in F8 > VR, and recenter in gameplay. The game takes over
  the legs if a required tracker is missing.

VERIFICATION AND REPORTS
The build and game signatures were verified offline. Headset interaction,
full-body tracking, and controller casting still need live validation.
If the wrist report is unavailable, share first-person-status.json and
fault-log.txt (if present) from this folder, your headset and runtime, and
the steps you took. The OpenXR status includes tracker and cast diagnostics.

Settings are saved in Documents\ExCamera\first-person.ini. To isolate this
copy's settings, create an empty portable.txt beside ExCamera.exe before use.
