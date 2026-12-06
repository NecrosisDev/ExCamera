# v0.4.0 in-game checklist

Test the exact `build/ExCamera-0.4.0-minimal.zip`, extracted to a new folder. Use a truly default ini: an empty `Documents\ExCamera\first-person.ini`. Deleting the file isn't enough, because the mod then copies an old ini from `Documents\ExaniMate` if one exists.

After each section, open `first-person-status.json` (beside `ExCamera.exe`) and check:

- `mod_faults` is 0. This counts errors in ExCamera or at its hooks. Any other value blocks the release.
- `settings_fault_at` is `0x0`.
- Every feature counter and flag is zero: `view_fault`, `wound_faults`, `wound_skin_faults`, `headwear_render_faults`, `material_id_faults`, `light_smoothing_faults`, `silhouette_faults`, `fire_faults`, `attack_variant_owner_faults`, and the nested `supersampling.faults`, `blade.faults` and `fault`, `finger_bones.faults` and `fault`, `skin_merge.fault`, `motions.kick_fault` and `jump_fault`, `kick_animated.fault`, `threat_markers.read_faults` and `balance_shadow.fault`. (A flag is `false`, a counter 0.)
- `faults_seen` counts every exception in the game process, the game's own included. If it isn't 0 while `mod_faults` is 0, read `fault-log.txt` to see whose it was, and note it.

A nonzero value blocks the release even when the fallback or recovery looks healthy.

## Startup

- [ ] With the game closed, run `ExCamera.exe`. The game starts through Steam, the launcher's window closes by itself, the game's message log shows "ExCamera ready. F6 changes the view, F8 opens Settings, hold F7 to stop.", and you are in first person once a character is loaded.
- [ ] With the game already running, run `ExCamera.exe`. It attaches and the launcher's window closes.
- [ ] Close the game. Hold Shift and run `ExCamera.exe`. It asks "Start with default settings?". Yes: a `first-person.backup-<date>-<time>.ini` appears beside `first-person.ini`, and the game starts with default settings.
- [ ] With the mod already running in the game, hold Shift and run `ExCamera.exe`. It says it can't start with default settings now, and changes nothing.
- [ ] Close the game and run `ExCamera.exe --safe`: it asks the same question as Shift does.
- [ ] The launcher's own offer: if you have a `first-person-status.json` left by a session that ended with `mod_faults` above 0, run `ExCamera.exe` without Shift. It offers a start with default settings and says it may not help; No starts normally. After a clean session (`mod_faults` 0, `settings_fault_at` `0x0`) it does not ask. If no session has faulted, mark the first half not tested.
- [ ] Portable copy: put an empty `portable.txt` beside `ExCamera.exe` in a copy of the folder. That copy reads and saves `first-person.ini` beside itself, and `Documents\ExCamera\first-person.ini` is not changed. A safe start there backs up and resets that file.
- [ ] Upgrade: start with a `first-person.ini` from 0.3.0 or older (one with Lean lines and other settings this release removed), and give two of the mod's key rows the same key by hand. The mod starts with no error message, the removed lines change nothing, only the first of the two rows keeps the key, and `mod_faults` is 0.

## Views and keys

- [ ] F6 cycle on "1st/3rd/game": each F6 press goes first person, third person, the game's camera, then first person again.
- [ ] F6 cycle on "1st/3rd only": a tap flips first and third person. Hold F6: after half a second, without letting go, the view goes to the game's camera. A tap after that turns the mod back on.
- [ ] Tap F7: the message "F7 ignored. Hold F7 for one second to stop ExCamera." Hold F7 for a second: "ExCamera stopped (F7). Overhead restored. Press F6 to turn it back on." Press F6: first person is back.
- [ ] F8 opens Settings in first person, in third person and at the title screen. F8 again closes it without saving. In the game's camera and after F7, F8 does nothing, and nothing pops up later.
- [ ] First person: F10 widens by 5, F9 narrows by 5, F11 goes back to 75. The FOV row under 1st view shows the same number.
- [ ] Third person with 3rd view > Framing > FOV on "Same": F9/F10 change the first-person FOV, and third person follows it.
- [ ] Third person with its own FOV (say 90): F9/F10 change only that number; first person keeps its own. F11 sets the third-person FOV back to "Same".
- [ ] Third person, nothing held: wheel up moves the camera closer, wheel down farther, 25 cm a notch, eased both ways. It stops at 50 cm and at 1200 cm. The Distance row shows the new value, and it is still there after a restart.
- [ ] In third person, hold an object and roll the wheel: the object moves nearer or farther and the camera distance does not change.
- [ ] With Settings or the inventory open, the wheel does not move the camera.
- [ ] Middle mouse turns the view to where you are aiming.
- [ ] Cursor Look: a press frees the pointer while exploring, another press takes it back.

## First-person feel

- [ ] **Top priority, the top feel check.** Out of combat, turning the view with the mouse feels as it did in 0.3.0, at any frame rate. Try it at 60 fps and again at 144 fps (cap the frame rate, or change the graphics load). Note any difference from 0.3.0: speed, lag behind the mouse, or a jump of the view when combat starts.
- [ ] In combat, turning feels as before.
- [ ] Aim somewhere off-centre, then resize the window and switch fullscreen: the aim stays where it was, with no jump.
- [ ] Sprint FOV boost at 0: running on the game's Run key (Controls > Run/Sprint, left Shift by default) does not widen the view. At 4 and at 8 it widens by about that much while the character runs, and eases back when you let go of the key, stop or walk backwards. Holding the key while standing still does not widen it. Rebind Run/Sprint in the game's Controls: the new key widens the view and Shift no longer does.
- [ ] Idle breathing on: the view sways slightly while you stand still. Off: it is still.
- [ ] Hit reaction at 100 %: a blow jolts the view. At 0: no jolt, the damage flash still shows.
- [ ] The damage flash fades at the same speed at 60 fps and at 144 fps.
- [ ] Flick damping (Controls > Mouse and movement): flick the mouse fast in first person at 0 and at the top of the slider. The two feel different. Record how.
- [ ] Get knocked down in third person, then switch to first person: there is no jolt left over from the hits you took.
- [ ] Hair and headwear don't jitter in first person, including looking down and while running.

## Third person

- [ ] With Follow look angle on, out of combat: looking down lifts the camera and moves it back, looking up brings it closer and lower.
- [ ] Set Combat zoom off and enter combat: the camera stops following the look angle. Leave combat: it follows again.
- [ ] Bind Swap shoulder: the camera slides to the other shoulder and stays there after a restart. With Shoulder on Centre the key does nothing.
- [ ] Knocked down (Controls > Switching views) on "Show third": a knockdown in first person shows third person, then first person a moment after you are up. Dying does not switch. On "Stay first" the view stays in first person.
- [ ] Knockdown (3rd view > Camera movement) on "Follow body": the camera does not dive with your head when you fall.
- [ ] Walk past a pillar and through a doorway: the camera does not pump in and out.

## Combat

- [ ] Block on Automatic: the game blocks for you, and Guard button is grey with "Needs Block set to Hold RMB."
- [ ] Block on Hold RMB: holding right mouse in combat raises your guard, in first and in third person.
- [ ] Bind Kick. Standing in combat, it kicks. Press it mid-swing: "Kick: not while you are attacking, jumping or already kicking." Press it while down: "Kick: not while you are defending, casting, recovering or down." Press it while holding guard: record what happens. Press it while you are off balance (right after a stagger): "Kick: wait until you've got your balance back." Press it with the inventory open, then close the inventory: no kick fires late.
- [ ] Bind Jump. Standing still it hops; running it hops. The same refusals show with "Jump:".
- [ ] Try to bind Kick to Alt: Settings refuses it with "That key belongs to the game's Controls. Press another, or Esc." Alt + left mouse still thrusts.
- [ ] Compare Game motion and Recorded motion against the same opponent. Check that the planted foot holds on contact and that the recorded kick increments kick_animated.kicks.
- [ ] In exploration, walk forward, backward, sideways and diagonally, standing and crouched. In first person the body keeps its look heading. In third person it turns toward travel.
- [ ] Compare both side margins in Mod Settings. Short pages hide the scrollbar. On the longest page, scroll to the last row and operate its control.
- [ ] Bind Flip swing side. Hold it and attack: the swing starts from the other side.
- [ ] Controller (Xbox-style), Controls > Controller: bind Kick button, Jump button, Guard button and Shoulder button. Kick button kicks, but only in combat stance; out of combat it does nothing. Jump button hops. Guard button raises your guard with Block on Hold RMB. Shoulder button swaps the shoulder in third person when Shoulder is not on Centre.
- [ ] Threat markers on Combat only: with two opponents, an arc points toward the one off screen and brightens as they wind up. Out of combat there are none. Off: none. Always: they also show out of combat stance.
- [ ] The wind-up Arc fills as your swing winds up. Slicing: dragging an edge across a bare body cuts it.

## Objects

- [ ] Grab a loose item, a door and a chest lid. Each follows the pointer.
- [ ] Hold Turn item (right mouse) while holding an item: it turns, the view stays still.
- [ ] Roll the wheel while holding an item or a door: it moves nearer and farther.
- [ ] Roll the wheel away from you and let go at once: the item is thrown. A harder roll throws it farther. Try it at a low frame rate too.
- [ ] Drag an item from the inventory to the floor while looking straight down.
- [ ] Drag an item out with your back to a wall, then facing a wall from up close.
- [ ] The item never appears at the world origin, past a wall or under the floor. If a drop has no clear spot, the item stays in your inventory.
- [ ] In the status file, `held.inventory_placement_failures` stays low next to `held.inventory_placement_attempts`.

## Graphics

- [ ] Contact shadows at 50 %: corners and the ground under objects darken softly, with no rings or ghosting.
- [ ] Focus blur on, nothing held, and Held items, Armour and Objects all Off: far things are visibly soft, near ones sharp. First person only.
- [ ] Anti-aliasing: jagged edges are smoother.
- [ ] Hurt and off-balance: at low health the colour drains. When you are staggered or off balance the edges darken and pulse, and it clears when you recover.
- [ ] Wounds: cuts, stab holes and bruises show where weapons got through, with blood running from fresh cuts.
- [ ] Hit a spot that already has a wound: the new mark shows over the old one.
- [ ] With wounds on a body, change the resolution and alt-tab out and back: the wounds are still there.
- [ ] Held items at 0 and at a high value: the surface of a held weapon visibly changes. The same for Armour on worn armour. (A change shows once the game next builds the item's texture.)
- [ ] Turn the game's own Supersample setting on: first and third person draw correctly, the screen effects and wounds still show, and `supersampling.faults` is 0.
- [ ] Diagnostics key (Controls > Keys): bind it. Each press steps through the wound and blood diagnostic views and back to the normal picture. Unbind it: F12 does nothing in the mod.
- [ ] In a normal session (no Diagnostics key view up, no profile capture), `view_diagnostics_live` in the status file is `false` and every `gpu_ms_...` value is 0.
- [ ] Stand by a corpse whose wounds have dried for a few minutes: the frame rate holds, and fresh wounds on someone else still appear promptly.
- [ ] Deep stabs: land a thrust that sinks in, and have the attacker (or you) die mid-thrust. Afterwards that weapon still collides with bodies and walls.
- [ ] With the game closed, put a `.dds` replacement in `Documents\ExCamera\textures` (same DDS format as the texture it replaces, all mip levels), then start the game and load a level: the texture is replaced. It still is after a resolution change and after a level change. `texture_replaced` in the status file is above 0.
- [ ] Far rooms: read `far_rooms` in the status file, on each executable you test. `hooked`: a far doorway shows its room instead of black. `off` or `withheld`: the hook did not go in on this executable, the row is grey and far doorways stay as the game draws them. Note which you got on which executable.
- [ ] Objects detail (off by default) may draw thin dark lines on furniture. That is a known issue.
- [ ] After walking through several different areas (and levels, if you can), report `head.sector_origin_nonzero_frames` and `head.sector_origin_last_nonzero` from the status file, with the areas you visited. Any value above 0 is worth reporting even if the camera looked right.

## Settings

- [ ] Every category opens: 1st view, 3rd view, Graphics, Combat, Controls. No VR category in the normal build.
- [ ] Click through every row: no tip is cut off with "...".
- [ ] There is no Helmet edges row and no Lean row.
- [ ] Bind a key another of the mod's rows already uses: "Already used by ... Press another, or Esc." Escape cancels.
- [ ] While a row shows "Press key...", F8 closes Settings and hold F7 stops the mod.
- [ ] While binding, a left click doesn't bind the left mouse button.
- [ ] Set Grip animation to Off, press Defaults: it reads "Everyone".
- [ ] Apply saves, Cancel discards.
- [ ] Make `first-person.ini` read-only and change a setting: one message, "ExCamera can't save your settings: first-person.ini is read-only or in use." Clear the flag afterwards.
- [ ] Settings survive a game restart.
- [ ] With no other mods, Mod Settings shows no "By category" switch.
- [ ] Head tracking shows its live status while enabled, and can be switched off.

## Clean install footprint

- [ ] After a session with default settings, `Documents\ExCamera` has no `balance` folder and no `profiles` folder.
- [ ] With every Controller row on None, `pad_xinput` in the status file is `"none"`.

## With and without ExanimaLua

- [ ] Without ExanimaLua: `script_runtime` is `false`. Everything above works.
- [ ] With ExanimaLua installed: `script_runtime` is `true`, also when it loads after ExCamera. Other mods' settings tabs show in the Settings window, with the "By category" switch, when ExanimaLua was loaded before ExCamera started (the tabs are looked for once).
- [ ] If the fire or stone skin addons are installed: fire and smoke draw, and a stone-skinned character shows rock plates.

## Stop and restart

- [ ] Hold F7 until the mod stops, press F6, and repeat three times. Each time the camera comes back and the keys work.
- [ ] Stop while the game is minimised: hold F7 and minimise the game at once. When the game is back the stop finishes, with no error. F6 turns the mod back on.
- [ ] F7 with another program's overlay active (Steam's, a recorder's): hold F7. Either the mod stops and shows its stop message, or, if the status file had `swap_starved` at 1, the stop ends within about two seconds with state `restore_timeout` and a restart is needed. It must not sit in "stopping" for a minute. Record which you got.
- [ ] Run the test from a read-only folder: one in-game message says the mod can't write `first-person-status.json`, and the camera still works.

## Crash watch

- [ ] Enter and leave levels at least five times.
- [ ] Die and respawn; finish an arena round and start the next.
- [ ] Alt-tab, inventory, shop, dialogue, arena windows, knockdown and death behave normally.
- [ ] A 30-minute normal play session ends with `mod_faults` 0 and no new entry in `fault-log.txt`. Any new `0xc0000005` there blocks the release.

## VR build (experimental, needs a headset)

Test `ExCamera-0.4.0-openxr.zip` in its own folder. Nothing here has been run on a headset yet. Do the steps in order. `openxr` below is the object of that name in the status file.

After the VR steps these must also be zero or `false`, besides the list at the top: `openxr.drive_fault`, `openxr.teleport_fault`, `openxr.hand_faults`, `openxr.hand_hold_faults` and `openxr.pouch_faults`.

- [ ] 1. VR headset Off, play on the screen: Slicing and Deep stabs work, and their rows are not grey.
- [ ] 2. Set VR headset On, close the VR runtime (SteamVR), restart the game. One message: "VR: no headset or VR runtime found. Playing on the screen. Turn VR headset off and on in Settings to try again." `openxr.state` is `no_headset_retrying`, and `openxr.faults` does not climb. Leave it like that for ten minutes: the mod looks again after 5, 10, 20, 40, 80 and 160 seconds and then less often, up to every ten minutes, and SteamVR is not started again and again.
- [ ] 3. Start SteamVR while the game runs, then turn VR headset Off and On in Settings: the headset picks up within a few seconds, without waiting out the pause. (Left alone, it picks up at the next look, up to ten minutes later.)
- [ ] 4. VR main menu on "In headset": the title screen is drawn around you with the menu on a panel. On "On screen": the menu stays on the monitor.
- [ ] 5. Recenter (hold the menu button, or the wrist menu), quit, start again: the recenter is remembered. It is also still there after F7 then F6, and after starting with SteamVR closed, alt-tabbing away and back, and then starting SteamVR.
- [ ] 5a. Recenter somewhere off to one side, then press Esc, open and close the inventory, alt-tab away and back, and press F6: the world stays where it was in the headset each time (none of these recentres). Only the recenter itself moves it.
- [ ] 5b. Move `openxr_loader.dll` out of the folder, set VR headset On and start the game: one message, "VR: openxr_loader.dll is missing beside ExanimaFirstPerson.dll; playing on the screen.", and `openxr.state` is `loader_missing_beside_mod`. Put the file back.
- [ ] 6. Quit SteamVR mid-game: play falls back to the screen. Start it again, then turn VR headset Off and On in Settings: the headset comes back within a few seconds.
- [ ] 7. Turn the game's own anti-aliasing on: one message says VR needs it off, play continues on the screen, and `openxr.target_refusal` is `refused_anti_aliasing_retrying`. Turn it off again.
- [ ] 8. VR mirror mode On: the screen shows the left eye, and the headset still shows both eyes correctly.
- [ ] 9. VR vignette on, VR eye scale at 50 to 70 %: the dark ring stays centred in each eye while you turn.
- [ ] 10. VR teleport, VR jump, VR hip pouch, VR weapon lag and VR hand menus: each row switches its feature on and off. (The hip pouch needs ExanimaLua.)
- [ ] 11. Hold Alt on the keyboard, pull and release the stab trigger: Alt still counts as held.
- [ ] 12. VR hand weapons On: your hands move a wielded weapon. Off: the game's swing poses return at once.
- [ ] 13. Hold F7 to stop, then F6, with the headset on: the picture, your hands, the controls, the wrist menu, teleport and picking things up all come back, and `openxr.drive_enabled` and `openxr.physical_contacts_ready` are `true` again.
- [ ] 14. VR main hand on Left: the left hand attacks, points at menus, aims the teleport and turns; the right hand walks, stabs and holds the menus and the wrist menu; the hip pouch is on the right hip. Back on Right, everything returns.
- [ ] 15. The wrist menu's last line, Save report: it says when it has saved, and `ExCamera-report-<date>-<time>.zip` is on your Desktop with the status file, your settings and the fault log if there is one.

## Known limits in this release

- VR: while one of the game's windows is open (inventory, a menu), the world is not drawn in the headset; only the window's panel is.
- VR: the headset connection belongs to the game's drawing thread, and the controls are read on the game's input thread from what the last drawn headset frame published, so controller input can be a frame old.
- VR as a whole has not been tested on a headset for this release.
- An install folder whose path is longer than 260 characters: the mod's own files work there, but the launcher finds and loads the DLL by its plain path, so starting may still fail.
- A detail setting (Held items, Armour, Objects) turned on mid-session shows on an item only when the game next builds that item's texture.
- Objects detail can draw thin dark lines across furniture, so it is off by default.
- Helmet edges is not implemented; its row is hidden.
