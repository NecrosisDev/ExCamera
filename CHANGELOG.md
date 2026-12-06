# Changelog

v0.4.0 (revision 61)

In the paths below, "Settings" is the Mod Settings tab of the game's Settings window (F8 opens it).

### New

- On a normal start, a line in the game's message log says ExCamera is ready and names its keys (F6, F8, F7). On an untested game version, or beside another program's hooks, a warning line shows instead. Earlier notes promised the ready line; nothing showed it.
- Threat markers: small soft arcs round the screen centre point toward anyone fighting you who is off screen or near its edge, and brighten while their swing winds up. Settings > Combat > Threat markers: Off, Combat only (the default) or Always, with its own Marker opacity. They read who the game's own fighters are targeting; nothing in the game is changed.
- The mouse wheel changes the third-person camera distance, 25 cm a notch, between 50 cm and 12 m. It eases to the new distance and is saved like any other setting. While you hold an object the wheel still changes how far away you hold it.
- Controller buttons (Settings > Controls > Controller): Kick button, Jump button, Guard button and Shoulder button for an Xbox-style controller. All four start unbound.
- Blood runs down the body before it falls. A wound no longer drips straight down through the body: its blood goes from part to part to the lowest point and falls from there. A cut forearm drips from the hand after some seconds, a deep chest wound from the feet after about two minutes, and a raised arm sends the blood to the trunk. You see the run on the body: a line of blood from the wound, over skin and over worn gear, deep red and glossy while it is fresh, browner and dull when it is dry. It stays on the limb when the limb moves. A light wound of the trunk or the head no longer drips on the floor: its blood stays on the body as a run. `BodyBloodRuns=0` under `[BloodTuning]` in `first-person.ini` gives the old drops back.
- Blood on the floor stays where it fell. Leave an area and come back, and its blood is there, drier by the time you were away: a thin film is a dry stain after some minutes, a deep pool stays wet for much longer. An arena room keeps its blood from fight to fight. The blood belongs to your save: when the game saves, the mod writes the floor blood to its own file in `Documents\ExCamera\blood` (your save file is never changed), and when you continue that save the blood is back, also after you close the game. The time while the game is closed dries nothing. If you die and continue from a checkpoint, the floor is as it was at the checkpoint, and a new game starts clean. The arena is the exception: its floor keeps the blood from fight to fight, and it is clean again when you leave the arena and come back. Wounds off removes the blood of the area you are in; the blood of the other areas stays with the save. A save that the game writes while the mod is stopped (F7) has no blood. Only floor blood is kept, not blood on walls, bodies or weapons.
- A weapon that lies or slides in a pool of blood takes blood onto its own surface. Before, it stayed clean.
- Slow motion is smooth: while time is slow, bodies moved in small jumps, because the game guessed each pose ahead of its physics. The mod now keeps the physics one step ahead, so the game blends between two known poses. The mod's own timers (the jump, the throw, the blade, the camera ease) follow game time: they are slow in slow motion and stop in a pause.
- Key rows in Settings show the key's name ("/" or "Num 0"), not "key 191".
- Slow motion (Settings > Controls > Keys, both off by default): a Slow motion key slows the game to a quarter of its speed until you press it again, and "Slow motion on a kill" slows the game for a moment each time a fighter dies, then eases back. The frame rate, the mouse and the menus keep their normal speed. `first-person-status.json` has a `slow_motion` block.
- Kick style (Settings > Controls > Keys): Classic is the game's own kick; Animated is the same kick with your body moved like a recorded kick.
- Jump is a real hop now: the upward push lasts several physics steps (about 15 cm of rise from standing, more from a run, up to 40 cm) instead of one, which the game's balance took straight back. It no longer plays the game's jump clip, so the next jump is ready after under a second instead of about two.
- A Kick or Jump press that does nothing now says why in a short message (at most one every 3 seconds): not while you are attacking, kicking or jumping; not while defending, casting, recovering or down; not until you have your balance back; not while the pointer is free; or that the key belongs to the game's own Controls. Neither needs a fighting stance or a share of your health. `first-person-status.json` counts each reason (`kick_refused`, `jump_refused`).
- F6 can switch between first and third person only: set Settings > Controls > Switching views > F6 cycle to "1st/3rd only". Then a tap flips the two views, and holding F6 for half a second shows the game's own camera. The hold is timed exactly, not to the nearest tenth of a second. The default still steps through all three.
- Knocked down in first person, the view now switches to third person so you can see where you fell, and back to first person a moment after you are up. Pressing F6 meanwhile keeps your choice. Dying never switches to third person, and if a knockdown had switched you, dying, the next round or a new scene puts you back in first person. Settings > Controls > Switching views > Knocked down can keep you in first person instead.
- Third person follows your look angle out of combat: looking down raises the camera and moves it back a little so you see the ground ahead, looking up brings it closer and lower. It eases in and out, walls still pull the camera in, and it stops while you fight. Turn it off with Settings > 3rd view > Framing > Follow look angle.
- New Swap shoulder key (Settings > Controls > Keys, unbound by default): in third person it slides the camera over your other shoulder and remembers the side. Changing the Shoulder setting's side slides too, instead of jumping.
- New Hit reaction slider (Settings > 1st view): how hard the first-person view jolts when you are hit, from 0 (still) to 100 % (as before). Hits now also tilt the view a little, as they were meant to. A VR headset view never jolts.
- New rows for two things that already ran with no setting (Settings > 1st view): Sprint FOV boost, how many degrees wider you see while sprinting (0 to 8, 0 is off), and Idle breathing, the slight sway of the view while you stand still.
- New rows for two values that could only be changed by editing `first-person.ini`: Flick damping (Settings > Controls > Mouse and movement), and Flip swing side (Settings > Combat > Blocking and aim).
- The "Hurt and off-balance" effect (Settings > Graphics > Screen effects, off by default) gains its off-balance half: besides colour draining at low health, the edges of the view darken and pulse when you are off balance. It reads the game's own balance value.
- After an arena fight you can look around again while the result window (Next Fight) is up, so you can walk over and loot your opponent. To click Next Fight or the other result buttons, press the game's own Cursor Look key to free the pointer, and press it again to look around.
- Safe start: hold Shift while starting ExCamera.exe (or start it with `--safe`) to play with default settings. Your current settings are copied to `first-person.backup-<date>-<time>.ini` beside them first. If the last session's status file reports an error of the mod's own (`mod_faults` above 0) or a Settings form the mod had to refuse (`settings_fault_at` not 0), the launcher offers the same, with a note that it may not help.
- Portable copy: put an empty `portable.txt` beside ExCamera.exe and the DLL, and that copy keeps its settings in `first-person.ini` beside it instead of `Documents\ExCamera` (for testing without touching your own settings). Safe start in such a copy backs up and resets that file.
- Native EMTK plugin package (`ExCamera-0.4.0-emtk.zip`) alongside the standalone launcher package (`ExCamera-0.4.0-minimal.zip`), including EMTK's `README.md`, `CHANGELOG.md`, `LICENSE`, `settings.toml`, and `config.toml` toggles for Head Tracking (OpenTrack UDP), VR Headset (OpenXR), Start in Third Person, and Hook Chaining.
- First-person lateral sidestep: pure `A` or `D` movement in First-Person Exploration uses Exanima's procedural lateral shuffle/sidestep footwork instead of forward walking feet.

### Changed

- F9, F10 and F11 act on the view you are in. In third person with its own FOV they change that one, and F11 sets it back to "Same". Otherwise they change the first-person FOV as before, and F11 resets it to 75.
- Sprint FOV boost eases at the same speed at any frame rate, never widens past 130 degrees, and your aim uses the same widened view the screen shows.
- Sprint FOV boost follows the game's own Run/Sprint key, whatever you bound it to in the game's Controls, and widens only while your character is actually running on it. It used to watch Shift and forward.
- F12 no longer does anything in the mod. It used to switch the wound debug view on for everyone, and it is Steam's screenshot key. A "Diagnostics key" row (Settings > Controls > Keys, unbound by default) does that job for anyone who wants it.
- Controller buttons start unbound, like the Kick and Jump keys. If you used an earlier test build where Kick was on Y and Jump on the right-stick click, bind them again under Settings > Controls > Controller. Buttons you chose yourself are kept. While every button is unbound the mod does not load or ask XInput at all.
- Alt + left mouse stabs again when Kick or Jump was bound to Alt. The game uses Alt for its thrust, and those keys took it away from the game. Kick, Jump, Swap shoulder, Flip swing side and the Diagnostics key now leave any key the game's Controls use to the game, and Settings refuses such a key for them. If you had Kick on Alt, choose another key for it.
- The mod's key rows can't share a key with each other, and a hand-edited ini that binds one key to two of them keeps only the first. A refused key now says why while "Press key..." waits, and F7 and F8 still work during that wait.
- For the same reason, an old `AttackSideKey` (Flip swing side) in `first-person.ini` that is the same key as another of the mod's keys now loads unbound. Pick a new key for it under Settings > Combat > Blocking and aim.
- Key rows in Settings show their whole name: "Turn item" and "Recenter" replace "Rotate held item" and "Recenter tracking", which were cut short with "...".
- Every tip in Settings was rewritten to fit its box; 44 of them had been cut off mid-sentence. The Focus blur tip said it softened near things; it softens far ones.
- The Kick and Jump tips state the real conditions, and Jump no longer claims to play the game's jump.
- A greyed-out setting now says why in its help line: "Not available on this game version.", "Turned off after an error. Restart the game to retry.", or "Needs Block set to Hold RMB." for Guard button while Block is Automatic.
- Removed the Lean settings, which had no key and did nothing, and 22 other settings that were always forced to one value. Their lines in an old `first-person.ini` are ignored, and nothing plays differently.
- The "Helmet edges" row is hidden. It was never finished and did nothing useful.
- The mod now waits for the game's own window, the one its graphics run in, before it starts. A splash or launcher window shown earlier is never taken for the game.
- Grip animation and VR finger bones now stay off on game versions other than the supported one, instead of guessing at a changed skeleton.
- Fire, stone skin, closing wounds, burns, severed limbs and other mods' settings tabs come from ExanimaLua. Without ExanimaLua they now cost nothing at all. If it loads after ExCamera, fire, stone skin and the wound marks are still picked up; other mods' settings tabs are looked for once, when ExCamera starts, so they show only when ExanimaLua was loaded first.
- Less work per frame: timing measurements only run during a profile capture or while the Diagnostics key view is up, and the extra texture data for surface detail is only built while Held items, Armour or Objects is on. A detail setting turned on mid-session shows on an item once the game next builds its texture.
- A clean install no longer creates a `balance` or `profiles` folder in `Documents\ExCamera`.

### Fixed

- Mod Settings: rows no longer sit too far down the page. After you scrolled down in a long section and then opened a short one (or the help text under the pointer got shorter), the page kept the old scroll position and the game drew the short page low, with no scroll bar to put it right. A page that fits now always starts at the top, another section starts at the top, and the same section keeps its place. Not seen in game yet; `settings_scroll` in `first-person-status.json` records what the page did.
- Cursor shown (the game's Cursor Look key): the mod now works the same as with the cursor hidden (guard, Kick, Jump, threat markers, sprint view, breathing, head tracking, the turn of your character). One thing differs: the pointer moves freely over the whole screen, so it reaches each button (Next Fight also), and the view turns only when you push the pointer against an edge of the screen. Your character aims toward the pointer, held to the aim oval. Before, the mod stopped its aim while the cursor showed and left the turn of your character to the game; that is the probable cause of the shake, and of a view that faced away from your character at the start of the next arena fight. Limits: a click goes where the pointer is (a button, or the game's own action in the world); the outer strip of the screen (27 pixels at 1080p) cannot be clicked; at a true screen edge one game tick turns the view by that strip's width at most. Not seen in game yet.
- The view no longer turns slowly by itself toward your aim point. Inside the aim oval the picture stays still, with the cursor hidden and with it shown; the view turns when you push against the oval's rim (cursor hidden) or against an edge of the screen (cursor shown). Middle Mouse still turns the view to where you aim (cursor hidden). Not seen in game yet.
- The F7 stop message ("ExCamera stopped (F7). Overhead restored. Press F6 to turn it back on.") now shows in the game's message log. It was sent after the mod's frame hook was gone, so it only ever reached `excamera-messages.log`.
- Stopping the mod (F7) while the game is minimised no longer ends in an error that needs a restart: the stop completes on the first frame once the game is back (it waits up to a minute). With the window in view the wait is two seconds, as before. When another program has hooked the game window after ExCamera, F7 now stops cleanly and F6 turns the mod back on.
- Resizing or moving the game window no longer recentres your aim.
- Strict parry kept one refused swing on record forever, so the opponent's next identical swing was refused even with the right drag.
- A Kick or Jump pressed just as a window opened fired when the window closed, and a refusal message could show after a later press that worked.
- Throwing a held object always became a plain drop at slow physics rates. A grab could skip part of its setup after a missed click, and dragging from the inventory restarted the grab every frame.
- Wound marks: a body whose wounds had stopped ageing was redrawn every frame, which slowed other bodies' marks. A wound the mod rejected still left blade blood and spatter, and a new wound over an old one kept the old mark.
- Focus blur was never applied when you held nothing and no detail setting was on.
- The damage flash faded faster at high frame rates; it now fades by time.
- Hits taken outside first person were saved up and jolted the view when you came back to it.
- A deep stab whose attacker died, left or changed scene mid-thrust left the weapon unable to collide.
- A weapon stowed, dropped or gone in the moment a deep stab ended could get its collision switched back on by the mod; the game's own setting now stays.
- With supersampling on, the mod restored its own drawing area instead of the game's after its pass.
- Texture replacements: a few game textures were left pointing at memory the mod had already freed.
- Defaults now restores Grip animation to Everyone, not just to You.
- The launcher offered a safe start after any error anywhere in the game. It now asks only after an error in ExCamera itself (status field `mod_faults`) or a Settings form the mod had to refuse (`settings_fault_at`).
- `fault-log.txt` now really rolls over at 256 KB.
- If `first-person.ini` can't be saved (read-only or in use), the mod says so once in game instead of failing silently.
- If the folder ExCamera is in is read-only, the mod says so once in game ("can't write first-person-status.json") and the launcher's timeout message mentions it. The mod's own files beside the DLL also work in a folder whose path is longer than 260 characters.
- Standing still in Exploration and turning the camera past the comfortable free-look arc now smoothly turns your character's facing direction and clamps neck twist instead of vibrating against the physical neck limit at 90 degrees, and fast mouse flicks (including 180â€“360 degree swipes) track unwrapped signed yaw with an elastic anatomical shoulder so they never reverse direction, ignore a full turn, or jitter at 90 degrees.
- Tapping a movement key in Third-Person Exploration now stops cleanly when released instead of keeping the character walking indefinitely, WASD direction changes blend smoothly over a short arc instead of snapping abruptly, First-Person and Third-Person Exploration no longer force the character to halt 2â€“3 feet before obstacles, and Third-Person sprinting (including `S + Shift` turning 180 degrees to sprint toward the camera) clears Exanima's `0x210` backing/walk-only brake flags so backward sprinting works cleanly.
- Fixed `"Error removing node."` (`0xC0000005` at `0xAAB6B` during scene/round cleanup when Grip animation adds 60 finger bone nodes): replaced Exanima's 32-slot fixed stack worklist in `0xAAB60` with an unbounded heap worklist alongside `nodeMove`.
- Removed the experimental mouse/stick Parry direction aiming rows and pose override while keeping `Block: Hold RMB` manual parrying intact.
- Kicks (both Classic and Animated) now preserve single-leg balance support, `standingFactor`, and soft-body Verlet part pose orthonormalization without knocking the player down or raising hot-path C++ exceptions.
- Dragging items out of containers or inventory windows onto the 3D ground now stays valid under the free cursor and drops cleanly instead of showing the invalid `"X"` cursor and snapping back into the container, and keeping the Inventory window open no longer blocks world-to-world or container-to-world moves.
- Character and weapon blood droplets and stains stay visible consistently in EMTK and standalone builds without popping on and off across camera angles or normal-mapped specular highlights.
- Exploration crouch-walking (both First Person and Third Person) now uses Exanima's procedural crouched steps instead of upright walking leg swings under bent knees.
- Cloth-wrapped weapon hafts and padded garments now use a smooth 3D thread weave instead of a Cartesian sine checkerboard bump pattern.
- Held-weapon blood stains and droplets now track the weapon mesh's real blade/shaft axis (including multi-part child blade nodes), spawn from the blade surface with near-eye clipping protection instead of screen centre, and fling cast-off droplets based on distal blade-tip swing speed.
- Character garment/chest wounds now lock to body-part tangents without rotating with camera pitch/yaw or slicing along skinned cloth flexing, and wall/prop blood spatters project cleanly onto non-floor surfaces with wet gravity streaks instead of floating in mid-air or projecting onto moving characters.
- Mod Settings vertical scrollbar thumb, scroll arrows, and click hit-box now stay centred inside their ornate scroll-track border at higher UI scales (such as 150 % / 1440p and 200 % / 4K) instead of shifting onto the right border rail.
- Kick style: Animated now admits Exanima's `0x40` centerline spine flags (`belly` and `chest`) and blends the player's unflagged pelvis directly in `bodyFrame` space instead of refusing the skeleton on step 1 and falling back to Classic.
- Holding Right Mouse Button (`Turn item`) while dragging a world object now rotates the held object cleanly in free-cursor modes (`V` Cursor Look and open Inventory/Container windows, pinning the cursor in place while turning) as well as captured look.
- Blood splatters now vary widely across fine mist specks, crowned impact splashes, asymmetric satellite sprays, and long whip-lash streaks; cast-off blood from swung and flung weapons now reaches and projects onto rough dungeon walls and static props (`ObjectDetail` no longer masks world props or occluded wall silhouettes) and splatters directly onto nearby characters' skin, clothing, and armour.
- Floor blood splatters now render at sub-centimetre (`7.5 mm`) resolution with sub-texel area conservation, immediate 16â€“24 speck `2â€“6 mm` impact mist bursts, plank-seam/stone-crevice surface pooling, `45â€“75 s` wound-driven organic corpse pools, `5â€“8` diminishing shod-boot/bare-foot bloody footprints and combat pivot scuffs, and full body/corpse-drag/weapon floor smearing & contact stainingâ€”while never projecting top-down floor stains onto characters standing over blood.
- A bloody weapon stopped dripping only when the level changed: the drips and the cast-off followed the game's stain amount, and the mod's own stain drain stops at a floor. Now the liquid on a blade is its own quantity in millilitres. A heavy hit on a long blade gives about 1 mL: about 23 drops in about 26 seconds, then none. A swing throws blood only while liquid is left. The stain stays.
- A hit that draws blood now leaves blood on the weapon where it cut, painted into the weapon's own texture: it is one shape on the mesh, on both faces of the blade, lit by the game, and it dries dark. The game's own stain stays under it.
- Blood on the floor is a liquid with a volume now. It lands as millilitres, runs to a pool by itself, and two pools that meet become one. A body, a foot, or a loose weapon on the floor only moves the blood that is there: it takes some, carries it, and leaves a film that gets thinner until its load is gone, so a trail ends and a footprint fades. A dry floor gives nothing. Blood dries to a stain that stays. Before, each pool, smear, and footprint was a painted shape: a dragged body drew solid bars without end, and a smear did not take anything from a pool.
- Bleeding lasts longer. A downed body bleeds for about 4 minutes (fast at first, then slower); it was about 1 minute. An open wound on a fighter who still stands goes on oozing while it clots, about 5 minutes for a deep cut and 2 for a light one, after the game's own bleed count has ended. A bloody blade drips for about a minute; it was about 25 seconds. `[BloodTuning]` keys: `PoolTauSec`, `WoundOozeTauSec`, `BladeDripTauSec`.
- Floor blood had a clean outline round a held weapon: the floor pass left out every pixel of the held item's mask, and the mask is wider than the item. Floor blood does not use that mask now.
- Blood on a weapon was often in the wrong place, on one face only, or missing. The mark's place came from the weapon's drawn pose, which is one frame old; in a fast swing the blade is 20 cm and more from there. Now the place comes from the weapon's pose at the moment of the hit, and the mark then goes onto the nearest place of the blade's own mesh, so both faces take it. Each mark is an uneven film with its own shape; before, each was the same teardrop.
- Blood on a weapon is now drawn by the game's own lighting for each pixel, where the weapon's shader allows it: a film with a sharp edge, beads where the blood is thin, and a wet glint. The game's own weapon stain is not drawn while this runs. Not seen in game yet. `WeaponBloodInShader=0` in `[BloodTuning]` gives the painted blood back.
- The steel of weapons and metal fittings gets grind lines, scratches, small pits, dull patches and tarnish from the game's own lighting, with nothing finer than a pixel, so it does not shimmer in motion. Each follows the item's own condition: a new, clean, good blade is almost bare, a worn one is scratched and dull, a dirty one is tarnished, and a poor one has coarse, uneven lines. The Held item detail setting is its strength.
- Blood on floors and weapons is never brighter than the game's own blood on bodies.
- Held item detail no longer paints its own steel on a held weapon: the blade is as the game draws it, with no grain in motion, and blood on it is not painted over. Grips keep their detail.
- Wet blood on a weapon now has its own shine: a small sharp glint, where it shone like the steel under it before. Dry blood is dull. A thin dried stain leaves the steel's shine. (`WeaponBloodShine=0` in `[BloodTuning]` of `first-person.ini` turns this off.)
- Blood on a weapon is now a liquid. A hit puts blood where the blade cut. It runs down the blade by gravity, leaves a thin film that dries to a stain, collects at the lowest edge, and falls as drops from there. A swing throws it off the tip. Each drop takes its volume to the floor. Before, the marks did not move and a drop could leave from a place beside the blade.
- Floor blood is gone when you turn Wounds off, and after a stop with F7.
- Blood on the floor stays wet for longer: a thin film dries in 10 minutes (it was 2), a pool in more than an hour. Real blood dries this slowly or slower. `FloorFilmDrySec` in `[BloodTuning]` of `first-person.ini` sets it; 120 gives the old time.
- The brush now cleans blood off a weapon, as it cleans dirt: the blood in the weapon's texture, the game's own stain, and the drips all go.
- Slicing and Deep stabs did nothing: the game reports a blade on a body only during a swing, and the mod measured the blade along its physics shape, which is not blade-shaped. Slicing now has its own contact test each physics step, and both use the weapon's own frame and length as the game's hit code does.
- A body that lies in a pool, is dragged through one, or is hit by flung blood now takes the game's own blood on its skin and gear: the mod asks the game's own routine for it, so it is on the mesh, moves with it, and is lit like the game's blood. These stains were painted from the screen before, and one could land on the floor beside a limb and slide with it.
- Blood that flew onto a wall could be overwritten by the next drops in the air (one store held both). Wall marks have their own store now. A drop that went to the floor no longer shows a second time at a point in the air.
- Stain sizes come from real data: a fallen drop is 13 to 22 mm wide by its fall height, impact spatter 1 to 4 mm, cast-off 4 to 8 mm, an arterial stain 5 to 20 mm; one in twenty is a heavy one. A pool's width comes from its volume at a depth of 2 mm (15 cm for a light cut, 70 cm for the heaviest wounds together); it was up to 136 cm. A weapon that strikes the floor can mark the floor.
- For testers: `[Diagnostics] WoundLog=1` writes `Documents\ExCamera\wounds\wounds-<date>-<time>.log` with one line for each hit, mark, surface contact and blade event, and `first-person-status.json` has `wound_funnel`, the count at each step from a weapon contact to a drawn mark. `[BloodTuning]` in `first-person.ini` changes the blood numbers without a new build (docs/BLOOD-TUNING.md).
- Held sword and weapon steel detail now runs fine forged/honed brushing along the blade's real lengthwise axis (`+Y`) backed by `64^3` 16-bit `C^2` 3D noise instead of a coarse gravel bump pattern, and no longer flickers, blurs, or disappears when tilting the camera across supersampled viewport offsets or angled lighting.
- Objects held with Left Mouse Button (both in normal look and in `V` Cursor Look or open Inventory/Container windows) now carry natural 3D throw inertia from cursor/camera flicks as well as chained outward scroll-wheel pushes, while still dropping gently when held steady.

### VR (experimental build)

The VR build is separate from the normal ZIP and was not tested on a headset for this release.

- New row "VR hand weapons" (experimental), off by default. On, a wielded weapon is moved by your tracked hands instead of the game's swing poses. It switches straight away; the game takes the weapon back while blocking, mid-swing or with a shield.
- New row "VR main hand" (Right or Left). Left mirrors the controls: the left hand attacks, points at menus, aims the teleport and turns, the right hand walks, stabs and holds the menus and the wrist menu, and the hip pouch moves to the right hip. It switches over once you let go of every button and stick.
- New rows for things that had no switch: VR mirror mode, VR main menu (In headset or On screen), VR teleport, VR jump, VR hip pouch, VR weapon lag (a held weapon trails your hands by its weight) and VR hand menus.
- The wrist menu has a new last line, "Save report". It puts a ZIP named `ExCamera-report-<date>-<time>.zip` on your Desktop with the mod's status file, its fault log (if there is one) and your settings, ready to send. The line says when it's saved.
- A recenter is now remembered across a restart. It was saved but never restored. It is no longer lost when the game loses focus or the mod is stopped before the headset is found, and it is put back a little later if the headset can't place it on its first frame.
- Pressing Esc, opening one of the game's windows, alt-tabbing or pressing F6 no longer recentres the headset or overwrites the remembered recenter. Only the recenter itself (the menu button held, the wrist menu, or the Recenter key while Head tracking is on) does.
- If `openxr_loader.dll` is missing beside `ExanimaFirstPerson.dll`, one message says so and play goes on on the screen. Before, nothing said why VR did not start.
- Waiting for the headset's next frame no longer holds up the mod's aim and picking on the other threads.
- F7 then F6 brings your hands, the controls, the wrist menu, teleport and picking up back along with the picture. Only the picture came back.
- A VR build played on the screen with VR headset Off keeps Slicing and Deep stabs. They only worked once a headset was live.
- With no headset or VR runtime running, the mod says so once, plays on the screen, and looks again after 5 seconds, then less often, up to once every ten minutes, so SteamVR isn't started over and over while you play without a headset. To look again at once, turn VR headset Off and On in Settings. A missing headset is no longer counted as a fault.
- When the game's picture can't be copied for the headset (for example with anti-aliasing on in the game or the driver), one message says why and the mod stops retrying every frame.
- The comfort vignette stays centred at a lower VR eye scale, and letting go of the stab trigger no longer drops a held Alt.
- The status file names a real headset session "stereo", "stereo_mirror" or "reconstruction"; it no longer says "emulated".

### For testers and builders

- The balance check, which watches every fighter's balance and logs it, is off and writes nothing unless `first-person.ini` has `[Diagnostics] BalanceShadow=1`. It keeps the logs of the newest 10 sessions. See docs/BALANCE-SHADOW.md.
- Profiling creates nothing until a `profiling.ini` asks for a capture (tools/profile.py makes one), and keeps its files beside `first-person.ini`, also in a portable copy. Reports record the commit they were built from.
- The GPU stage timings and the oval check in `first-person-status.json` read 0 unless they are being measured; `view_diagnostics_live` says whether they are.
- The status file reports `script_runtime` (ExanimaLua found or not), `mod_faults`, and the inventory placement and held-pick counters under `held`. It no longer becomes unreadable when a number is not finite.
- No `material-id-shader.log` or `camera-calibration.json` is written by a release build.
- Wound marks, pools, blood drops and floor marks, severed-limb caps, fire, held-item detail and the blood's light set use the positions the game draws with as they are (docs/render-assumptions.md, "Coordinate space of render positions"); they no longer try a second reading with the sector origin added and keep the nearer one.
- The auto-release workflow only tags from `main`, and no longer needs the placeholder version in `manifest.toml` to match.

v0.3.0 (revision 60)

This version was never published on its own; its changes ship with v0.4.0.

- Fixed hitches and stutter while a level loads.
- Removed the mod's Screen-space reflections: the game already draws its own reflections from each surface's specular data, and ours added a second, guessed one on top. An old `View/ScreenSpaceReflections` value is ignored.
- Held-item, armour and object detail take each pixel's material from the game's own item textures, no longer from colour. Objects whose textures the game doesn't compose get no detail.
- Removed Level detail: the game keeps no per-surface material for level geometry, so it could only guess from colour. An old `View/LevelDetail` value is ignored.
- Texture replacements: .dds files named after a game texture, in a textures folder beside first-person.ini, are uploaded in its place through the game's own texture upload. Settings > Graphics > Surface detail > Replacements, on by default.
- Contact shadows now darken evenly instead of fading out on bright pixels; they are a visual addition on top of the game's own occlusion.
- Wounds: cuts, stab holes and bruises now appear where weapons get through, with blood on the blade, a view jolt and a damage flash when you are hit.
- Added a Wound debug row (Settings > Graphics > Screen effects) that shows wounds, blade blood and floor spatters in neon colours.
- Added a "First Person" page to the MANUAL tab on the game's main menu, with the keys, combat and object handling. No game files on disk are changed.
- Fixed movement and turning jitter and rubber-banding.
- Fixed ghosting and black rings in contact shadows at full resolution with every graphics setting on.
- Items dragged out of open containers or bags can be dropped onto the floor.
- Holding RMB while dragging an item turns it freely.
- Fresh installs no longer lose the Mod Settings tab. The default third-person FOV now says "Same", which fits its slider; any other value too long for it is just shortened.
- Dropping an item from your inventory next to a wall tries a closer spot on the same line, instead of cancelling. If there's no clear spot, the item stays in your inventory.
- Items dropped while looking down no longer fail because of the height check, but only when your view starts above the drop height.
- Aim oval: a mouse move splits the same way on a slow frame as on fast ones.
- Clicking away while binding a key no longer binds the left mouse button.
- The mod's key rows can no longer share a key. F8 in the overhead view no longer opens Settings later. The By category switch only shows with other mods installed.
- Head tracking moved to Controls, so it can be switched off without a VR build. Slice power reaches its full 400 %.
- Removed the Lean key row, which did nothing.
- Fixed "Task fatal error" after arena rounds: moving a character between scenes overflowed a fixed list in the game once finger bones were on. Finger poses need the standard game build for this fix and stay off on others.
- World object detail is off by default, because it draws thin dark lines across furniture. Turn it on under Surface detail if you don't mind them.
- Far rooms: the game only draws rooms next to the one you're in, so a far doorway could show solid black in first person. One more room now shows through doorways. The Far rooms setting switches it off. Standard build only; Hellmode keeps the game's rule.
- Hair and headwear weighted partly to the neck no longer jitter in first person: worn pieces stay attached to the view, and hair merged into the head is hidden with it.
- A slow title load no longer shows a false "did not finish starting" error; the launcher now waits as long as the mod does.
- The launcher's errors are in plain language, and an unsupported game version says to look for a new release.
- The ZIP now includes a README.txt.
- ExCamera needs no other mod; ExanimaLua is not required.
- If the Settings integration refuses a changed native owner, restore the game's original Settings table when ownership is still proven; leave unknown replacement tables untouched.
- If the displayed-pointer sample becomes stale during a native click, fall back to the game's own pick coordinates instead of consuming the pickup. Record how often that fallback occurs.
- Dying no longer freezes the game. A hook that faulted while reading your freshly dead character used to keep its lock forever; now it lets go.
- Blood and decals stop flickering in first person with supersampling on. The depth correction was shrinking their offset to about two depth steps; it now keeps at least sixteen.
- Contact shadows and Focus blur are drawn before the UI. With supersampling they run once on the averaged image. Admitted only when every hooked function matches byte for byte, so Hellmode qualifies too.
- New rows, all off by default: Anti-aliasing, See-through (a faint outline of you wherever walls or pillars hide you in third person) and a hurt effect that drains colour at low health.
- OpenXR VR, only in `build.py --openxr-sdk` builds: contact shadows in each eye behind a "VR effects" row, a stab modifier on the left trigger, a comfort vignette (off by default), and rows for grip angle, haptics strength, panel width and panel distance. Normal builds don't contain it and play exactly as before.
- Settings gets a VR category with its own Defaults, CONTROLS is just Controls now, and the window is wider. VR also has a hands-only body mode, and can show the title level in stereo with the menu on a panel standing in it.
- Hellmode is a recognised build now, so it skips the "untested version" banner. Banners that do show wrap instead of getting cut off.
- Third-person camera stops pumping in and out when a pillar or someone walks past: after a pull-in it waits a quarter second before easing back, and eases back slower the higher Lag is set. Its follow point also rides vertical head bob more softly.
- Fewer pointless memory checks every frame and every mouse message. Same results, less asking Windows if memory is still there.
- The settings panel reads the game's GUI size from `hm_saves` on Hellmode installs instead of assuming AppData.
- `build.py --dev`: dev-only build with a readiness file for automation and a save-slot loader driven by `dev-load.ini`. Never packaged.
- VR: recentering and the wrist menu no longer write `first-person.ini` from the render thread. The session worker saves them, so the headset doesn't drop a frame on a recenter and a wrist-menu change can't overwrite a settings save made at the same moment.
- VR: a damaged `RecenterOrigin` line (nan, inf or a zero rotation) is ignored instead of handed to the headset runtime.

v0.2.3 (revision 58)

- Keep ExCamera's native keyboard Controls rows reachable by preserving scrolling while the settings integration is active.
- Make the Camera option's effect explicit: "Hide helmet and hair" toggles between hiding verified headwear and showing it when clear.
- Retain the original native Controls scroll setting when ExCamera's settings integration retires.
- Hide verified merged headwear from face and skin-weight ownership data alone; missing stable-display attributes no longer cause the native draw to reveal it.

v0.2.2 (revision 56)

- Reduce repeated mesh, picking, collision, inactive-wear and empty throw-queue work while preserving current ownership, obstruction and lifetime checks.
- Keep cue and headwear GPU resources warm across context switches, with explicit owner-context deletion and safe teardown.
- Fix first-person helmet, hair and face-covering visibility inside merged character meshes. Stabilize supported visible headwear against the displayed camera sample and render inside faces.
- Validate the actual submitted mesh instance, including shared materials, so player headwear handling does not affect other actors.
- Restore exploration Cursor Look through the game's existing Controls binding.
- Add opt-in hook profiling and render diagnostics; profiling remains off by default.
- Verified with MSVC, native contract checks and offline GPU fixtures. Actual equipment coverage, gameplay feel and FPS gains remain subject to in-game validation.

v0.2.1

### Input and native Settings

- Separate native GUI cursor/press coordinates from world-aim coordinates, retaining native hit testing, capture and checkbox activation.
- Keep arena management windows' cursor ownership tied to their lifetime rather than hover position.
- Preserve the Settings draft across focus handoffs; improve key-binding repeat/release ownership and window-handle retirement.
- Keep controller Controls Defaults from resetting hidden ExCamera keyboard options. Refresh raw-input fallback and tracking status captions without rebuilding controls or disturbing a drag.
- Use a single asynchronous, revision-tracked preferences writer so an older write cannot acknowledge a newer edit. Failed writes remain pending while the writer is active.

### Combat and held objects

- Allow a still-held attack to resume through native handling after guard is released, without replaying completed taps.
- Preserve native variant selection inside the admitted ordinary attack-family starters while retaining Manual-defense permission. Native motion, timing and equipment remain authoritative; this does not promise identical automatic-defense history.
- Match the native attack-side angle boundary without changing the camera's angle wrapping.
- Apply supported outward-wheel throw intent after native release settling, before the eligible native integration step. Preserve existing motion and native damping, gravity and collision handling; cancel stale intent on re-grab, destruction, owner changes or expiry.
- Improve held-object recovery and proportional door/hinge manipulation.
- Restrict inventory preview cancellation to an unchanged, completed ordinary transaction with a positively observed placement failure. Merchant/special and replaced transactions remain native.

### Camera and rendering

- Start collision probes at the eye and exclude the controlled character before nearest-hit selection, restoring borrowed camera state afterward. Existing camera controls and tuning are retained.
- Validate exact head, headwear, bodywear and third-person obstruction ownership before applying visibility masks. Head visibility is independent of the helmet option; changing helmet visibility invalidates stale probe results.
- Scope cover suppression and close-view rendering adjustments to the current native presentation, rather than a stale prior frame or unrelated viewport.
- Isolate the optional combat indicator's draw-buffer and viewport state, including fractional viewport coordinates and indexed blend/mask state. Unsupported or ambiguous contexts omit the cue instead of applying unsafe broadcast changes.

### Reliability and cleanup

- Strengthen optional native instruction/metadata checks and keep attack/throw capabilities independently admissible with explicit shared physics dependencies.
- Retain hook-recovery-before-cancellation ordering and generation-aware raw-input/window retirement. Broken tracking receivers retire their sample and can restart after backoff.
- Report an unconfirmed launcher activation as potentially pending, not definitely rejected.
- Remove unused standalone settings UI headers and inactive explicit-lean runtime code; retain legacy preference values for compatibility.

### Build and releases

- Add standard-library generated-table checks; normal compilation needs no game executable or assets. Python 3.8+ is required for builds/checks; native generation requires Python 3.10+ and its optional dependencies.
- Build and validate in isolated staging, serialize publication, and restore previous outputs after handled publication failures. Publication is not crash-atomic across files.
- Keep checkout paths out of batch-file bytes and command text; preserve compiler flags while explicitly handling child environment paths and UTF-8 Visual Studio discovery.
- Derive release versions from validated version tags, mark prereleases appropriately, and generate commit-based release notes. Existing releases are not overwritten.
- Run standard-library tooling regressions in both workflows before compilation. Qualify tag references in remote identity checks, local changelog ranges and comparison links so same-named branches cannot redirect them.
- Keep runtime ZIPs to the launcher, DLL and two licenses. Tests, research files and game assets are not runtime dependencies.

### Verification and remaining limits

Source/portable regression checks, standard-library tooling tests, and checks against the supplied supported game executable passed. **A full Windows/MSVC build, GitHub-hosted workflow run and live-game verification have not been performed.**

Throwing is limited to reviewed generic owned root bodies without child bodies or external attachment constraints; unsupported or interrupted cases retain native dropping. Outdoor lighting/culling symptoms still need live reproduction; the scoped rendering changes do not establish a universal outdoor fix. Preference/status writes remain best-effort under filesystem failure. See [Architecture](docs/ARCHITECTURE.md) for ownership and compatibility boundaries.
