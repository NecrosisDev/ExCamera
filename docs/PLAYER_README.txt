ExCamera: first- and third-person camera for Exanima

Works with Exanima 0.9.5.2g on Windows (standard and Hellmode executables).
On another game version it either refuses to start and changes nothing, or
it runs, with a warning in the game's log when that version is untested.

INSTALL
1. Extract this folder anywhere. Keep its files together.
2. Run ExCamera.exe. It starts Exanima through Steam if the game isn't
   running, or attaches to a running game. The launcher's small window
   closes once the mod has started, and on a normal start a line in the
   game's message log says ExCamera is ready and names its keys. If it
   can't start, the launcher tells you why.
Run ExCamera.exe each time you play. To remove the mod, delete this folder
and Documents\ExCamera.

KEYS & CONTROLS
F6            Step through first person, third person and the game's camera.
              With Controls > Switching views > F6 cycle set to "1st/3rd only",
              a tap flips first and third person and holding F6 for half a
              second shows the game's camera. After F7, F6 turns the mod
              back on.
F7 (hold 1s)  Stop the mod and give the camera back to the game.
F8            Open Settings and free the pointer; press again to close
              without saving. Works in first person, third person and at
              the title screen.
F9 / F10      Lower / raise the field of view by 5 degrees. In third person
              they change third person's own FOV if you gave it one.
F11           Reset the field of view: 75 in first person, or third person
              back to "Same".
Mouse wheel   In third person: camera distance, 25 cm a notch.
              While holding an object: how far away you hold it. To throw
              it, roll the wheel away from you and let go at once.
Middle mouse  Turn the view to where you are aiming.
Cursor Look   The game's own key. A press shows the pointer while exploring;
              press again to hide it. With the pointer shown all works as
              before, but the pointer moves over the whole screen. Push it
              against an edge of the screen to turn the view. After an
              arena fight, press it to click Next Fight.
Hold RMB      While holding an object: turn it without moving the view.
              This is the "Turn item" key; Controls > Keys can change it.
              In combat, with Block set to "Hold RMB": raise your guard.

Kick, Jump, Swap shoulder and Slow motion (Controls > Keys), Flip swing
side (Combat > Blocking and aim) and the controller buttons (Controls >
Controller) have no key until you pick one in Mod Settings.

Slow motion: press its key to slow the game to a quarter of its speed, and
press it again for normal speed. "Slow motion on a kill" (Controls > Keys,
off by default) slows the game for a moment each time a fighter dies.

Settings are on the Mod Settings tab of the game's Settings window (F8
opens it). Pick a category (1st view, 3rd view, Graphics, Combat,
Controls), then a section. Apply saves, Cancel discards, Defaults resets
the category you are in. Your settings are saved in
Documents\ExCamera\first-person.ini and survive updates.

FIRST-PERSON AIM & COMBAT
The mouse moves your aim inside a soft oval, and the view follows as you
push toward its edge. Flick the mouse left or right before you click to
pick the side a swing starts from.
The game blocks for you by default. To guard yourself, set Combat >
Blocking and aim > Block to "Hold RMB", then hold right mouse in combat.

IN-GAME MANUAL
The MANUAL tab on the game's main menu has a First Person page with the
full guide.

IF SOMETHING GOES WRONG
Hold F7 for one second to hand the camera back to the game. Hold Shift
while starting ExCamera.exe to start with default settings; your current
settings are kept as first-person.backup-<date>-<time>.ini beside them.
Close the game fully before updating or replacing these files.
When reporting a problem, include first-person-status.json and
fault-log.txt (if there is one) from this folder. If
Documents\ExCamera has an excamera-messages.log, include that too.

License: MIT (LICENSE.txt). Bundled MinHook: LICENSE-MinHook.txt.
No game files are included.
