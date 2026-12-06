#include "settings_presentation.h"
namespace panel {
namespace {
// Key names in the panel are short; the settings schema keeps the canonical names.
std::wstring keyName(int key) {
    // A symbol key (0xBA..0xE2): the symbol that the player's keyboard layout prints for it, when the mod
    // gave a source for it (keySymbol). If not, the name of the US layout from the table.
    if (key >= 0xba && key <= 0xe2 && keySymbol)
        if (const wchar_t symbol = keySymbol(key); symbol > L' ' && symbol != 0x7f) return std::wstring(1, symbol);
    const std::wstring name = fp::heldKeyName(key);
    if (name == L"right mouse") return L"RMB";
    if (name == L"left mouse") return L"LMB";
    if (name == L"middle mouse") return L"MMB";
    if (name == L"unbound") return L"None";
    return name;
}
} // namespace

WrappedHelp wrapHelp(const std::wstring& text, size_t columns, size_t lineLimit) {
    WrappedHelp out;
    std::wstring rest = text;
    while (!rest.empty() && out.lines.size() < lineLimit) {
        size_t cut = rest.size() <= columns ? rest.size() : rest.rfind(L' ', columns);
        if (cut == std::wstring::npos || cut == 0) cut = (std::min)(columns, rest.size());
        std::wstring part = rest.substr(0, cut);
        rest.erase(0, (std::min)(rest.size(), cut + (cut < rest.size() && rest[cut] == L' ')));
        if (out.lines.size() + 1 == lineLimit && !rest.empty()) {
            part += L" " + rest;
            if (part.size() > columns) {
                part = part.substr(0, columns > 3 ? columns - 3 : 0) + L"...";
                out.cut = true;
            }
        }
        out.lines.push_back(part);
    }
    return out;
}

std::wstring settingValue(const ModSettings& settings, int id) {
    switch (id) {
    case setting::fov:
        return std::to_wstring(settings.fov) + L"\u00b0";
    case setting::sensitivity:
        return std::to_wstring(settings.sensitivity)+L"%";
    case setting::rawMouse:
        return settings.rawMouse ? (settings.rawMouseFallback ? L"On; cursor fallback" : L"on") : L"off";
    case setting::hideHelmet:
        return settings.hideHelmet ? L"Always hide" : L"Auto-hide";
    case setting::tpDistance:
        return std::to_wstring(settings.tpDistance)+L" cm";
    case setting::tpShoulder:
        return settings.tpShoulder == 0 ? L"Centre" :
        (settings.tpShoulder < 0 ? L"L " : L"R ") +
        std::to_wstring(std::abs(settings.tpShoulder)) + L" cm";
    case setting::tpHeight:
        return std::to_wstring(settings.tpHeight)+L" cm";
    case setting::tpTight:
        return settings.tpTight ? L"swap shoulder" : L"off";
    case setting::tpCombat:
        return settings.tpCombat ? L"closer and centred" : L"off";
    case setting::tpFov:
        return settings.tpFov ? std::to_wstring(settings.tpFov)+L"\u00b0" : L"Same";
    case setting::tpLag:
        return std::to_wstring(settings.tpLag)+L"%";
    case setting::tpDown:
        return settings.tpDown ? L"Follow body" : L"Follow head";
    case setting::attackCue:
        return settings.attackCue ? L"shown while a swing winds up" : L"off";
    case setting::cueSize:
        return std::to_wstring(settings.cueSize)+L"%";
    case setting::cueOpacity:
        return std::to_wstring(settings.cueOpacity)+L"%";
    case setting::threatMarkers:
        return settings.threatMarkers == 0 ? L"Off" : settings.threatMarkers == 2 ? L"Always" : L"Combat only";
    case setting::threatOpacity:
        return std::to_wstring(settings.threatOpacity)+L"%";
    case setting::cueThrust:
        return settings.cueThrust ? L"below the crosshair" : L"off";
    case setting::bladeDrag:
        return L"";
    case setting::stabSink:
        return L"";
    case setting::bladeGain:
        return std::to_wstring(settings.bladeGainPercent)+L"%";
    case setting::flickCatchup:
        return settings.flickCatchup ? std::to_wstring(settings.flickCatchup)+L"%" : L"Off";
    case setting::crouchMode:
        return settings.crouchMode==1 ? L"Hold" :
        settings.crouchMode==2 ? L"Toggle" : L"Native";
    case setting::tpCombatAim:
        return settings.tpCombatAimFree ? L"Oval" : L"Centre";
    case setting::rotateHeldKey:
        return keyName(settings.rotateHeldKey);
    case setting::kickKey:
        return keyName(settings.kickKey);
    case setting::jumpKey:
        return keyName(settings.jumpKey);
    case setting::slowMotionKey:
        return keyName(settings.slowMotionKey);
    case setting::swapShoulderKey:
        return keyName(settings.swapShoulderKey);
    case setting::diagnosticsKey:
        return keyName(settings.diagnosticsKey);
    case setting::attackSideKey:
        return keyName(settings.attackSideKey);
    case setting::parryDeadZone:
        return std::to_wstring(settings.parryDeadZone);
    case setting::fpDefense:
        return settings.fpDefense ? (settings.manualDefenseAvailable ? L"Hold RMB" : L"Automatic") : L"Automatic";
    case setting::fpSwingSelection:
        return settings.fpSwingSelection ? L"Mouse" : L"Game";
    case setting::tracking:
        return !settings.tracking ? L"Off" : settings.trackingStatus == 3 ? L"Unavailable (UDP port in use?)"
        : settings.trackingStatus == 2 ? L"OpenTrack UDP - receiving"
        : L"OpenTrack UDP - waiting";
    case setting::trackingKey:
        return keyName(settings.trackingKey);
    case setting::invertY:
        return settings.invertY ? L"On" : L"Off";
    case setting::indicator:
        return settings.indicator==2 ? L"Always" :
        settings.indicator==1 ? L"Combat only" : L"Off";
    case setting::vrIpd:
        return settings.vrIpd ? std::to_wstring(settings.vrIpd)+L" mm" : L"Headset";
    case setting::vrScale:
        return std::to_wstring(settings.vrScale)+L"/m";
    case setting::vrRenderMode:
        return settings.vrRenderMode == 2 ? L"Depth, filled" : settings.vrRenderMode == 1 ? L"Depth" : L"Each eye";
    case setting::vrHands:
        return settings.vrHands ? L"Drawn" : L"Off";
    case setting::vrPosture:
        return settings.vrPosture ? L"Seated" : L"Standing";
    case setting::vrHeadset:
        return settings.vrHeadset ? L"On" : L"Off";
    case setting::vrTurning:
        return settings.vrTurning == 1 ? L"Snap 30" : settings.vrTurning == 2 ? L"Snap 45" : settings.vrTurning == 3 ? L"Smooth" : L"Off";
    case setting::vrEffects:
        return settings.vrEffects ? L"On" : L"Off";
    case setting::vrGripAngle:
        return std::to_wstring(settings.vrGripAngle)+L"\u00b0";
    case setting::vrHaptics:
        return settings.vrHaptics ? std::to_wstring(settings.vrHaptics)+L"%" : L"Off";
    case setting::vrPanelWidth:
        return std::to_wstring(settings.vrPanelWidth)+L" cm";
    case setting::vrPanelDistance:
        return std::to_wstring(settings.vrPanelDistance)+L" cm";
    case setting::vrComfort:
        return settings.vrComfort == 2 ? L"Turn+walk" : settings.vrComfort == 1 ? L"Turning" : L"Off";
    case setting::vrBody:
        return settings.vrBody ? L"Hands only" : L"Full";
    case setting::vrHeight:
        return std::to_wstring(settings.vrHeight)+L" cm";
    case setting::vrGrabTurn:
        return settings.vrGrabTurn ? L"On" : L"Off";
    case setting::vrEyeScale:
        return std::to_wstring(settings.vrEyeScale)+L"%";
    case setting::vrGripSlide:
        return std::to_wstring(settings.vrGripSlide)+L" cm";
    case setting::vrKick:
        return settings.vrKick ? L"On" : L"Off";
    case setting::vrJump:
        return settings.vrJump ? L"On" : L"Off";
    case setting::vrWeaponWeight:
        return settings.vrWeaponWeight ? L"On" : L"Off";
    case setting::vrTeleport:
        return settings.vrTeleport ? L"On" : L"Off";
    case setting::vrHandPanel:
        return settings.vrHandPanel ? L"In hand" : L"In view";
    case setting::vrPouch:
        return settings.vrPouch ? L"On" : L"Off";
    case setting::vrFingerBones:
        return settings.vrFingerBones ? L"On" : L"Off";
    case setting::vrWeapons:
        return settings.vrWeapons ? L"On" : L"Off";
    case setting::vrMainHand:
        return settings.vrMainHand ? L"Left" : L"Right";
    case setting::vrMirror:
        return settings.vrMirror ? L"On" : L"Off";
    case setting::vrTitleMenu:
        return settings.vrTitleMenu ? L"In headset" : L"On screen";
    case setting::ambientOcclusion:
        return settings.ambientOcclusion ? std::to_wstring(settings.ambientOcclusion) + L"%" : L"Off";
    case setting::depthOfField:
        return settings.depthOfField ? std::to_wstring(settings.depthOfField) + L"%" : L"Off";
    case setting::edgeSmoothing:
        return L"";
    case setting::helmetVisor:
        return L"";
    case setting::playerGhost:
        return L"";
    case setting::fingerPoses:
        return !settings.fingerPoses ? L"Off" : settings.fingerPosesOthers ? L"Everyone" : L"You";
    case setting::fingerPosesOthers:
        return L"";
    case setting::conditionEffects:
        return L"";
    case setting::heldDetail:
        return settings.heldDetail ? std::to_wstring(settings.heldDetail) + L"%" : L"Off";
    case setting::armourDetail:
        return settings.armourDetail ? std::to_wstring(settings.armourDetail) + L"%" : L"Off";
    case setting::objectDetail:
        return settings.objectDetail ? std::to_wstring(settings.objectDetail) + L"%" : L"Off";
    case setting::woundMarks:
    case setting::woundDebug:
        return L"";
    case setting::drawDistance:
        return settings.drawDistance ? std::to_wstring(settings.drawDistance) + L" m" : L"Off";
    case setting::objectLights:
        return settings.objectLights >= 6 ? std::wstring(L"6 (game)") : std::to_wstring(settings.objectLights);
    case setting::lightSmoothing:
        return L"";
    case setting::farRooms:
        return L"";
    case setting::textureReplacements:
        return L"";
    case setting::hitReaction:
        return settings.hitReaction ? std::to_wstring(settings.hitReaction) + L"%" : L"Off";
    case setting::sprintFov:
        return settings.sprintFov ? L"+" + std::to_wstring(settings.sprintFov) + L"\u00b0" : L"Off";
    case setting::idleBreathing:
    case setting::tpLookFollow:
        return L"";
    case setting::fpKnockdown:
        return settings.fpKnockdown ? L"Show third" : L"Stay first";
    case setting::kickStyle:
        return settings.kickStyle ? L"Recorded motion" : L"Game motion";
    case setting::padKick: return fp::padButtonName(settings.padKick);
    case setting::padJump: return fp::padButtonName(settings.padJump);
    case setting::padGuard: return fp::padButtonName(settings.padGuard);
    case setting::padShoulder: return fp::padButtonName(settings.padShoulder);
    case setting::parryDirection:
        return settings.parryDirection == fp::parryAssisted ? L"Active: assist"
               : settings.parryDirection == fp::parryStrict ? L"Active: strict"
                                                            : L"Automatic";
    case setting::f6Cycle:
        return settings.f6Cycle ? L"1st/3rd only" : L"1st/3rd/game";
    default: return L"";
    }
}

const wchar_t* settingLabel(int id) {
    switch (id) {
    case setting::fov: return L"FOV";
    case setting::sensitivity: return L"Sensitivity";
    case setting::rawMouse: return L"Raw input";
    case setting::hideHelmet: return L"Headwear";
    case setting::tpDistance: return L"Distance";
    case setting::tpShoulder: return L"Shoulder";
    case setting::tpHeight: return L"Height";
    case setting::tpTight: return L"Tight spaces";
    case setting::tpCombat: return L"Combat zoom";
    case setting::tpFov: return L"FOV";
    case setting::tpLag: return L"Lag";
    case setting::tpDown: return L"Knockdown";
    case setting::attackCue: return L"Arc";
    case setting::cueSize: return L"Size";
    case setting::cueOpacity: return L"Opacity";
    case setting::cueThrust: return L"Thrusts";
    case setting::bladeDrag: return L"Slicing";
    case setting::stabSink: return L"Deep stabs";
    case setting::bladeGain: return L"Slice power";
    case setting::flickCatchup: return L"Flick damping";
    case setting::crouchMode: return L"Crouch";
    case setting::tpCombatAim: return L"Aim style";
    case setting::rotateHeldKey: return L"Turn item";
    case setting::kickKey: return L"Kick";
    case setting::jumpKey: return L"Jump";
    case setting::slowMotionKey: return L"Slow motion";
    case setting::slowMotionOnKill: return L"Slow motion on a kill";
    case setting::swapShoulderKey: return L"Swap shoulder";
    case setting::diagnosticsKey: return L"Diagnostics key";
    case setting::attackSideKey: return L"Flip swing side";
    case setting::parryDeadZone: return L"Guard span";
    case setting::sprintFov: return L"Sprint FOV boost";
    case setting::idleBreathing: return L"Idle breathing";
    case setting::tpLookFollow: return L"Follow look angle";
    case setting::fpKnockdown: return L"Knocked down";
    case setting::kickStyle: return L"Kick style";
    case setting::parryDirection: return L"Parry direction";
    case setting::threatMarkers: return L"Threat markers";
    case setting::threatOpacity: return L"Marker opacity";
    case setting::padKick: return L"Kick button";
    case setting::padJump: return L"Jump button";
    case setting::padGuard: return L"Guard button";
    case setting::padShoulder: return L"Shoulder button";
    case setting::fpDefense: return L"Block";
    case setting::fpSwingSelection: return L"Swing side";
    case setting::tracking: return L"Head tracking";
    case setting::trackingKey: return L"Recenter";
    case setting::invertY: return L"Invert Y";
    case setting::indicator: return L"Crosshair";
    case setting::vrIpd: return L"VR eye spacing";
    case setting::vrScale: return L"VR world scale";
    case setting::vrRenderMode: return L"VR rendering";
    case setting::vrHands: return L"VR hands";
    case setting::vrPosture: return L"VR posture";
    case setting::vrHeadset: return L"VR headset";
    case setting::vrTurning: return L"VR turning";
    case setting::vrEffects: return L"VR effects";
    case setting::vrGripAngle: return L"VR grip angle";
    case setting::vrHaptics: return L"VR haptics";
    case setting::vrPanelWidth: return L"VR panel width";
    case setting::vrPanelDistance: return L"VR panel depth";
    case setting::vrComfort: return L"VR vignette";
    case setting::vrBody: return L"VR body";
    case setting::vrHeight: return L"VR height";
    case setting::vrGrabTurn: return L"VR grab turn";
    case setting::vrEyeScale: return L"VR eye scale";
    case setting::vrGripSlide: return L"VR grip slide";
    case setting::vrKick: return L"VR kick";
    case setting::vrJump: return L"VR jump";
    case setting::vrWeaponWeight: return L"VR weapon lag";
    case setting::vrTeleport: return L"VR teleport";
    case setting::vrHandPanel: return L"VR hand menus";
    case setting::vrPouch: return L"VR hip pouch";
    case setting::vrFingerBones: return L"VR finger bones";
    case setting::vrWeapons: return L"VR hand weapons";
    case setting::vrMainHand: return L"VR main hand";
    case setting::vrMirror: return L"VR mirror mode";
    case setting::vrTitleMenu: return L"VR main menu";
    case setting::ambientOcclusion: return L"Contact shadows";
    case setting::depthOfField: return L"Focus blur";
    case setting::edgeSmoothing: return L"Anti-aliasing";
    case setting::helmetVisor: return L"Helmet edges";
    case setting::playerGhost: return L"See-through";
    case setting::fingerPoses: return L"Grip animation";
    case setting::fingerPosesOthers: return L"Finger poses: others";
    case setting::conditionEffects: return L"Hurt and off-balance";
    case setting::heldDetail: return L"Held items";
    case setting::armourDetail: return L"Armour";
    case setting::objectDetail: return L"Objects";
    case setting::woundMarks: return L"Wounds";
    case setting::woundDebug: return L"Wound debug";
    case setting::drawDistance: return L"Draw distance";
    case setting::objectLights: return L"Object lights";
    case setting::lightSmoothing: return L"Smooth light";
    case setting::farRooms: return L"Far rooms";
    case setting::textureReplacements: return L"Replacements";
    case setting::f6Cycle: return L"F6 cycle";
    case setting::hitReaction: return L"Hit reaction";
    default: return L"";
    }
}

const wchar_t* settingTip(int id) {
    switch (id) {
    case setting::fov: return L"How wide you see in first person. Third person uses it too unless it has its own. F9/F10 change it.";
    case setting::sensitivity: return L"How fast the view turns with the mouse. Aiming inside the oval and turning items aren't affected.";
    case setting::rawMouse: return L"Reads the mouse directly, without Windows' pointer acceleration.";
    case setting::hideHelmet: return L"Auto-hide hides your helmet and hair when they block your view. Always hide keeps them out of view.";
    case setting::tpDistance: return L"How far behind you the camera sits. Walls and things in the way still pull it closer.";
    case setting::tpShoulder: return L"Which shoulder the camera looks over, and how far off-centre.";
    case setting::tpHeight: return L"Camera height compared to your eyes. Low ceilings can limit it.";
    case setting::tpTight: return L"In narrow places the camera swaps to the open shoulder and moves in. Wall collision works either way.";
    case setting::tpCombat: return L"While fighting, the camera moves 20% closer and nearly centres behind you.";
    case setting::tpFov: return L"Third person's own field of view, or the same as first person.";
    case setting::tpLag: return L"How loosely the camera trails you when you move. 0 sticks it to you.";
    case setting::tpDown: return L"When you're knocked down, follow the body so the camera doesn't dive with your head.";
    case setting::attackCue: return L"An arc round the crosshair fills as your swing winds up, so you can time the release.";
    case setting::cueSize: return L"Arc size.";
    case setting::cueOpacity: return L"Arc opacity.";
    case setting::threatMarkers: return L"Soft arcs point toward attackers off screen or near its edge, brighter as their swing winds up.";
    case setting::threatOpacity: return L"Threat marker opacity.";
    case setting::cueThrust: return L"Shows a matching cue under the crosshair for thrusts.";
    case setting::bladeDrag: return L"Dragging a blade's edge across a body cuts it, even without a swing. Armour still protects.";
    case setting::stabSink: return L"Experimental. A thrust into bare flesh sinks in a hand's depth instead of stopping at the skin.";
    case setting::bladeGain: return L"How fast a slice counts as moving. 100% is real speed. Raise it if slow slices do nothing, lower if too deep.";
    case setting::flickCatchup: return L"First person. Slows a turn that runs far ahead of your head, so a hard flick stays in control. 0 is off.";
    case setting::crouchMode: return L"How the game's duck key (X by default) crouches. Combat, a knockdown or talking stands you up.";
    case setting::tpCombatAim: return L"Third person. Oval: the pointer moves freely and the view turns at its edge. Centre: the view turns.";
    case setting::rotateHeldKey: return L"Hold and move the mouse to turn what you're holding. The view stays still. Delete clears it.";
    case setting::kickKey: return L"Kicks. Not while attacking, defending, down, off balance or with the pointer free. Delete clears it.";
    case setting::jumpKey: return L"Pushes you up off the ground. Not while attacking, defending, down or off balance. Delete clears it.";
    case setting::slowMotionKey: return L"Press to slow the game to a quarter of its speed. Press again for normal speed. Delete clears it.";
    case setting::slowMotionOnKill: return L"Each time a fighter dies, the game slows for a moment and then returns to normal speed.";
    case setting::kickStyle: return L"Game motion uses Exanima's kick. Recorded motion adds a captured kick pose. Both use physical contact.";
    case setting::padKick: return L"Xbox-style (XInput) controller button for the kick. Y stays combat-only so Steam's inventory works.";
    case setting::padJump: return L"Xbox-style (XInput) controller button that pushes you up off the ground. Steam leaves right-stick click free.";
    case setting::padGuard: return L"Xbox-style (XInput) controller button. Hold it to raise your guard, as Hold RMB does.";
    case setting::padShoulder: return L"Third person: an Xbox-style (XInput) controller button that swaps the camera to your other shoulder.";
    case setting::parryDirection: return L"Hold RMB to raise guard and aim it with the mouse. Assisted lets the game pick near centre; Strict won't.";
    case setting::fpKnockdown: return L"Show third: when you're knocked down in first person, the view goes to third person until you're back up.";
    case setting::tpLookFollow: return L"Out of combat, looking down lifts the camera and moves it back; looking up brings it closer and lower.";
    case setting::swapShoulderKey: return L"Third person. Moves the camera to your other shoulder, unless Shoulder is centred. Delete clears it.";
    case setting::diagnosticsKey: return L"Cycles the wound and blood diagnostics: off, neon marks, blood tests. Unbound by default.";
    case setting::sprintFov: return L"First person. How many degrees wider you see while you run on the game's Run key. 0 turns it off.";
    case setting::idleBreathing: return L"First person. A slight breathing sway of the view while you stand still.";
    case setting::attackSideKey: return L"Hold while you attack to start the swing from the other side. Not a mouse button. Delete clears it.";
    case setting::parryDeadZone: return L"How far the mouse moves to sweep your active guard across its full arc. Lower reacts faster.";
    case setting::fpDefense: return L"Automatic: the game blocks for you. Hold RMB: you raise your guard yourself; reach and gear still decide.";
    case setting::fpSwingSelection: return L"Mouse: flick left or right before you click to pick the swing's side. Game: your facing decides.";
    case setting::tracking: return L"OpenTrack UDP output to 127.0.0.1. Use port 4243 or the port set in EMTK.";
    case setting::trackingKey: return L"Makes where your head is now the straight-ahead position. Your aim doesn't move. Delete clears it.";
    case setting::invertY: return L"Mouse up looks down.";
    case setting::indicator: return L"When the crosshair shows.";
    case setting::vrIpd: return L"Distance between your two eyes in VR. 0 uses the headset's own.";
    case setting::vrScale: return L"Game units per metre of real movement. 100 matches the mod's centimetre settings.";
    case setting::vrRenderMode: return L"Each eye: the world is drawn twice. Depth: drawn once, both eyes rebuilt from it. Filled patches gaps.";
    case setting::vrHands: return L"Drawn: the mod's own jointed hands, which follow your tracked fingers. Off: the game's rigid hands.";
    case setting::vrPosture: return L"Standing: you walk the room and trackers move the legs. Seated: the game's legs, never a crouch.";
    case setting::vrHeadset: return L"On starts your headset's OpenXR runtime the next time the game starts with the mod.";
    case setting::vrTurning: return L"The right stick turns your body. Snap: a fixed angle per flick. Smooth: turns while held.";
    case setting::vrEffects: return L"On draws Contact shadows in each eye, at their Graphics strength. Focus blur never runs in the headset.";
    case setting::vrGripAngle: return L"Tilts the controller's grip so a held hilt sits the way you hold it. Tracked hands are not tilted.";
    case setting::vrHaptics: return L"Strength of the controller pulses on grab, on your weapon landing and on being hit. Zero turns them off.";
    case setting::vrPanelWidth: return L"Width of the floating menu panel. With VR hand menus, only the main menu and an untracked hand use it.";
    case setting::vrPanelDistance: return L"How far ahead the floating menu panel and the status line sit. A menu held in your hand ignores it.";
    case setting::vrComfort: return L"Darkens the edges of the view while you turn smoothly, or also while you walk with the stick. Can ease nausea.";
    case setting::vrBody: return L"Hands only: hides your body and armour below the head; hands and held items stay. Full shows the body.";
    case setting::vrHeight: return L"Raises or lowers your head in the game, for a chair or a height unlike your character's.";
    case setting::vrGrabTurn: return L"Squeeze an empty hand and sweep it sideways to turn. Not with something held or a weapon drawn.";
    case setting::vrEyeScale: return L"Size each eye is drawn at. Lower is faster and softer. Only when drawing each eye, not in the depth modes.";
    case setting::vrGripSlide: return L"Slides the hand along a held weapon's hilt: positive towards the blade, negative towards the pommel.";
    case setting::vrKick: return L"Experimental. Press a stick in to kick, when you're not mid-swing or being hit. Only the foot hits.";
    case setting::vrJump: return L"On, standing: a real hop pushes your body up, when upright and not mid-swing. You land by physics.";
    case setting::vrWeaponWeight: return L"A held weapon trails your hands by its weight: a heavy axe lags a fast swing, a dagger doesn't.";
    case setting::vrTeleport: return L"Push the right stick forward to aim an arc, let go to move there. Walls stop it. Not while attacking or down.";
    case setting::vrHandPanel: return L"In hand: the inventory and menus sit on a panel in your left hand; point with the right. In view: they float.";
    case setting::vrPouch: return L"Let go of an item at your left hip to stow it; close an empty hand there to take it back.";
    case setting::vrFingerBones: return L"Experimental. Your body's own fingers bend to your tracked fingers. Shows on the full body, not Hands only.";
    case setting::vrWeapons: return L"Experimental. Your tracked hands move a wielded weapon. Not with a shield, while blocking or mid-swing.";
    case setting::vrMainHand: return L"Left mirrors the controls: the left hand attacks, points and turns; the right walks and holds the menus.";
    case setting::vrMirror: return L"The screen shows your left eye, and only the right eye is drawn again. Faster. Eye scale is not used.";
    case setting::vrTitleMenu: return L"In headset: the title screen is drawn around you with the main menu on a panel standing in it.";
    case setting::ambientOcclusion: return L"Soft shadow in corners, under objects and where things touch. High values can darken narrow gaps.";
    case setting::depthOfField: return L"Softens far things while near ones stay sharp. First person only.";
    case setting::edgeSmoothing: return L"Smooths jagged edges in one cheap pass. With Supersample on, it lightly sharpens instead.";
    case setting::helmetVisor: return L"Darkens the edges of the view in the shape of the helmet you wear: a slit, a nasal guard, an open face.";
    case setting::playerGhost: return L"Shows a faint outline of you wherever walls or pillars hide you.";
    case setting::fingerPoses: return L"Fingers wrap round hilts and items and lie flat under shields, not the game's stiff hands. Experimental.";
    case setting::fingerPosesOthers: return L"The same finger poses for every other character in the level, in play.";
    case setting::conditionEffects: return L"Colour drains at low health; edges darken and pulse when off balance. Eyes adjust between light and dark.";
    case setting::heldDetail: return L"Scratches, grain, pits and worn edges on what you hold. It only reshapes light, so an unlit blade stays dark.";
    case setting::armourDetail: return L"Plate, mail rings, leather grain and padding detail on worn gear within 6 m. Costs more than held items.";
    case setting::objectDetail: return L"The same detail on loose items, chests, doors and furniture within 6 m. Can draw thin dark lines.";
    case setting::woundMarks: return L"Cuts, stab holes and bruises stay on bodies where weapons got through, with blood running from fresh cuts.";
    case setting::woundDebug: return L"Shows wounds, blade blood and floor spatters in neon colours. The Diagnostics key cycles it too.";
    case setting::drawDistance: return L"Small props and far people past this distance aren't drawn; big things stay longer. Off draws everything.";
    case setting::objectLights: return L"Lights each object takes. The game uses six; fewer runs faster and keeps the strongest.";
    case setting::lightSmoothing: return L"Strong lights fall off in round gradients instead of squares. From the next level load.";
    case setting::textureReplacements: return L"Uses .dds textures from the textures folder in place of the game's same-named ones. From the next level.";
    case setting::farRooms: return L"Draws one more room through doorways, so far doorways aren't solid black. Turn off if it costs frame rate.";
    case setting::hitReaction: return L"First person. How hard the view jolts when a blow lands on you. 0 keeps it still; the damage flash stays.";
    case setting::f6Cycle: return L"What F6 switches. 1st/3rd/game: each press moves on. 1st/3rd only: a press flips, a hold is the game's.";
    default: return L"";
    }
}

// The help line of a row that is not greyed out: a status that the row cannot show in its caption, or the tip.
const wchar_t* settingHelp(const ModSettings& settings, int id) {
    // A tick box shows no value text, so the receiver error is told here. The row stays live: the player can untick it.
    if (id == setting::tracking && settings.tracking && settings.trackingStatus == 3)
        return L"Unavailable: the mod can't open its UDP port. Another program may use it. The mod tries again.";
    return settingTip(id);
}

} // namespace panel
