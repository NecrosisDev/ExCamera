ExCamera | First- and third-person cameras for Exanima (EMTK Plugin Edition)
Windows x64 | Exanima 0.9.5.2g | Requires EMTK with native plugin support

Note: If you do not use EMTK, download ExCamera-<version>-minimal.zip instead
and run ExCamera.exe directly with no mod-loader setup required.

1. Prepare EMTK for native (.dll) plugins (one-time step)
   Stock EMTK 0.1.0-dev (commit b422845) leaves native .dll plugin startup and
   launcher plugin settings unfinished. If you are on stock EMTK 0.1.0-dev
   (b422845), download EMTK-native-b422845-win64.zip from the same ExCamera
   release page, back up emtk_framework.dll and emtk_launcher.exe in your EMTK
   folder, and replace them with install\emtk_framework.dll and
   install\emtk_launcher.exe (full source patch, build commands, licenses, and
   SHA-256 hashes are included in that companion archive).

2. Install ExCamera into Exanima\mods
   - Close Exanima and EMTK.
   - In Steam, right-click Exanima > Manage > Browse local files.
   - Open mods and create an ExCamera folder (mods\ExCamera).
   - Copy all files from this ZIP directly into mods\ExCamera so config.toml,
     manifest.toml, settings.toml, README.md, CHANGELOG.md, LICENSE, and
     ExanimaFirstPerson.dll sit side by side.
   - Enable ExCamera in your EMTK profile (use EMTK's Settings tab to toggle
     Head Tracking if needed) and launch Exanima through EMTK.

First session
Load a character. Press F6 to cycle views. Press F8 for Mod Settings.
Hold F7 for one second to stop the mod during play (press F6 to re-enable).

Update or remove
Close the game before replacing files. To update, replace the files in
mods\ExCamera. To uninstall, remove mods\ExCamera. Your saved preferences live
in Documents\ExCamera\first-person.ini.

Troubleshooting
- Extra nested folder: ensure Extract All did not create mods\ExCamera\ExCamera.
- Silent skip at launch: verify emtk_framework.dll has native plugin support
  installed and ExCamera is checked in your active EMTK profile.

Releases & source: https://github.com/NecrosisDev/ExCamera/releases
EMTK upstream:     https://github.com/ExanimaModding/Toolkit
