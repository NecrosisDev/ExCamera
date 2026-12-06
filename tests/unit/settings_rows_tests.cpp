// Tests for the defects of the Mod Settings rows audit of 2026-12-04.
// Each test names the rule that it holds. settings_model_tests.cpp holds the older row tests.
#include "settings_model.h"
#include "settings_presentation.h"
#include "settings_draft.h"
#include "settings_sections.h"

#include <cstdio>
#include <cwchar>
#include <set>
#include <string>

#include "../test_support.hpp"

namespace {

using panel::ModSettings;
using panel::SettingsDraft;
namespace setting = panel::setting;

// The same rule as tip_fits in settings_model_tests.cpp: the help box shows the text whole at both pane widths.
bool help_fits(const wchar_t* text) {
    if (!text || !text[0] || std::wcslen(text) > 110) return false;
    for (const int gain : {panel::settingsWidthGain, 0}) {
        const size_t columns = panel::helpColumns(panel::detailsWidth(gain));
        const panel::WrappedHelp wrapped = panel::wrapHelp(text, columns, panel::helpLineLimit(gain));
        if (wrapped.cut || wrapped.lines.empty()) return false;
    }
    return true;
}
bool has(const wchar_t* text, const wchar_t* part) { return text && std::wcsstr(text, part) != nullptr; }

constexpr int padRows[] = {setting::padKick, setting::padJump, setting::padGuard, setting::padShoulder};
int ModSettings::* const padMembers[] = {&ModSettings::padKick, &ModSettings::padJump, &ModSettings::padGuard,
                                         &ModSettings::padShoulder};

// Audit item 1. A click on a controller row goes to the next button that no other controller row holds.
bool controller_row_steps_past_the_buttons_of_the_other_rows() {
    // The audit case: Kick holds A. Jump must go from None to B, not back to None.
    {
        SettingsDraft draft;
        ModSettings start;
        start.padKick = fp::padA;
        draft.begin(start);
        CHECK(draft.step(setting::padJump, 1));
        CHECK(draft.value.padJump == fp::padB && draft.value.padKick == fp::padA);
        CHECK(draft.step(setting::padJump, -1) && draft.value.padJump == fp::padNone);
        CHECK(draft.step(setting::padJump, -1) && draft.value.padJump == fp::padRight);
    }
    // Each row, each direction, with the other three rows bound: one full turn shows each free button one
    // time and None one time, and the other rows do not change.
    const int others[] = {fp::padA, fp::padLT, fp::padRight};
    for (int subject = 0; subject < 4; ++subject)
        for (const int direction : {1, -1}) {
            ModSettings start;
            int next = 0;
            for (int k = 0; k < 4; ++k)
                if (k != subject) start.*padMembers[k] = others[next++];
            SettingsDraft draft;
            draft.begin(start);
            std::set<int> seen;
            const int freeValues = fp::padButtonCount - 3; // 13 free buttons and None
            for (int click = 0; click < freeValues; ++click) {
                CHECK(draft.step(padRows[subject], direction));
                const int value = draft.value.*padMembers[subject];
                CHECK(value >= fp::padNone && value < fp::padButtonCount);
                for (const int taken : others) CHECK(value != taken);
                CHECK(seen.insert(value).second);
                for (int k = 0; k < 4; ++k)
                    if (k != subject) CHECK(draft.value.*padMembers[k] == start.*padMembers[k]);
            }
            CHECK(int(seen.size()) == freeValues && seen.count(fp::padNone) == 1);
            CHECK(draft.value.*padMembers[subject] == fp::padNone); // one full turn ends where it started
        }
    // The pure rule: a value out of range starts from None, and with no other row each button is a stop.
    CHECK(fp::padNextFree(99, 1, nullptr, 0) == fp::padA);
    CHECK(fp::padNextFree(-4, -1, nullptr, 0) == fp::padRight);
    CHECK(fp::padNextFree(fp::padRight, 1, nullptr, 0) == fp::padNone);
    const int heldAB[] = {fp::padA, fp::padB};
    CHECK(fp::padNextFree(fp::padNone, 1, heldAB, 2) == fp::padX);
    CHECK(fp::padNextFree(fp::padX, -1, heldAB, 2) == fp::padNone);
    return true;
}

// Audit item 2. Recenter takes its key from the game entirely, as Kick, Jump and Slow motion do. Only Turn
// item shares a key with the game.
bool each_key_row_but_turn_item_refuses_a_key_of_the_game() {
    for (const int row : {setting::trackingKey, setting::kickKey, setting::jumpKey, setting::slowMotionKey,
                          setting::swapShoulderKey, setting::diagnosticsKey, setting::attackSideKey})
        CHECK(panel::wholeKeyRow(row));
    CHECK(!panel::wholeKeyRow(setting::rotateHeldKey));
    int keyRows = 0;
    for (int row = 0; row < setting::count; ++row) {
        const bool key = panel::rowInfo(row).kind == panel::RowInfo::keyList;
        keyRows += key;
        if (!key) CHECK(!panel::wholeKeyRow(row));
        else CHECK(panel::wholeKeyRow(row) == (row != setting::rotateHeldKey));
    }
    CHECK(keyRows == 8);
    CHECK(!panel::wholeKeyRow(-1) && !panel::wholeKeyRow(setting::count));
    return true;
}

// Audit item 20. A word that a row does not know keeps the default of the row.
bool wrong_word_in_the_settings_file_keeps_the_default() {
    CHECK(panel::iniSwitch(L"on") == 1 && panel::iniSwitch(L"ON") == 1 && panel::iniSwitch(L" 1 ") == 1);
    CHECK(panel::iniSwitch(L"off") == 0 && panel::iniSwitch(L"Off ") == 0 && panel::iniSwitch(L"0") == 0);
    for (const wchar_t* wrong : {L"banana", L"onn", L"only", L"10", L"yes", L"", L"o"})
        CHECK(panel::iniSwitch(wrong) == panel::badText);
    CHECK(panel::iniSwitch(nullptr) == panel::badText);
    const ModSettings defaults;
    int defaultOn = 0;
    for (int row = 0; row < setting::count; ++row) {
        const panel::RowInfo& info = panel::rowInfo(row);
        if (!info.value || !info.fromText || !info.toText || info.kind != panel::RowInfo::choice) continue;
        for (const wchar_t* wrong : {L"banana", L"xyzzy", L"?"}) {
            const int read = info.fromText(wrong);
            if (read != panel::badText && read != defaults.*info.value) {
                std::fprintf(stderr, "    row %d ([%ls] %ls): the wrong word \"%ls\" loads as %d\n", row, info.section,
                             info.key, wrong, read);
                return false;
            }
        }
        // The word that the mod writes is read back as the same value.
        CHECK(info.fromText(info.toText(defaults.*info.value)) == defaults.*info.value);
        if (info.fromText == panel::iniSwitch) {
            CHECK(info.fromText(info.toText(0)) == 0 && info.fromText(info.toText(1)) == 1);
            defaultOn += defaults.*info.value == 1;
        }
    }
    CHECK(defaultOn == 6); // VR jump, weapon lag, teleport, hand menus, hip pouch, main menu
    for (const int row : {setting::vrJump, setting::vrWeaponWeight, setting::vrTeleport, setting::vrHandPanel,
                          setting::vrPouch, setting::vrTitleMenu})
        CHECK(panel::rowInfo(row).fromText(L"banana") == panel::badText);
    return true;
}

// Audit items 4, 5, 9, 10, 11 and 12. A row that does nothing in the current state is greyed out, and its
// reason names the other row by the label that the page shows.
bool row_that_does_nothing_is_greyed_out_with_a_reason() {
    ModSettings settings;
    settings.scriptRuntimeAvailable = true;
    for (const int row : {setting::threatOpacity, setting::bladeGain, setting::hitReaction, setting::vrJump,
                          setting::vrPouch, setting::cueSize, setting::vrFingerBones, setting::kickStyle})
        CHECK(settings.inactiveReason(row) == nullptr);

    // Item 9: the reason names the row "Arc".
    settings.attackCue = false;
    for (const int row : {setting::cueSize, setting::cueOpacity, setting::cueThrust}) {
        const wchar_t* reason = settings.inactiveReason(row);
        CHECK(has(reason, panel::settingLabel(setting::attackCue)) && !has(reason, L"wind-up") && help_fits(reason));
    }
    settings.attackCue = true;

    // Item 5: Marker opacity needs Threat markers.
    settings.threatMarkers = 0;
    CHECK(has(settings.inactiveReason(setting::threatOpacity), panel::settingLabel(setting::threatMarkers)));
    CHECK(help_fits(settings.inactiveReason(setting::threatOpacity)));
    CHECK(settings.inactiveReason(setting::threatMarkers) == nullptr); // the row that turns it on stays live
    for (const int mode : {1, 2}) {
        settings.threatMarkers = mode;
        CHECK(settings.inactiveReason(setting::threatOpacity) == nullptr);
        // The reason gives the two values by the text that the row shows.
        ModSettings off;
        off.threatMarkers = 0;
        CHECK(has(off.inactiveReason(setting::threatOpacity), panel::settingValue(settings, setting::threatMarkers).c_str()));
    }

    // Item 11: Slice power needs Slicing or Deep stabs.
    settings.bladeDrag = false;
    CHECK(settings.inactiveReason(setting::bladeGain) == nullptr); // Deep stabs still uses it
    settings.bladeDrag = true;
    settings.stabSink = false;
    CHECK(settings.inactiveReason(setting::bladeGain) == nullptr); // Slicing still uses it
    settings.bladeDrag = false;
    const wchar_t* blade = settings.inactiveReason(setting::bladeGain);
    CHECK(has(blade, panel::settingLabel(setting::bladeDrag)) && has(blade, panel::settingLabel(setting::stabSink)));
    CHECK(help_fits(blade));
    CHECK(settings.inactiveReason(setting::bladeDrag) == nullptr && settings.inactiveReason(setting::stabSink) == nullptr);
    settings.unavailable = panel::capBlades; // a missing feature is told before the dependency
    CHECK(has(settings.inactiveReason(setting::bladeGain), L"game version"));
    settings.unavailable = 0;

    // Item 12: Hit reaction does nothing while the headset shows the game. The draft follows that status.
    settings.headsetLive = true;
    CHECK(has(settings.inactiveReason(setting::hitReaction), L"headset") && help_fits(settings.inactiveReason(setting::hitReaction)));
    {
        ModSettings live;
        live.headsetLive = true;
        CHECK(live == ModSettings{}); // never a difference between two settings
        SettingsDraft draft;
        draft.begin(ModSettings{});
        CHECK(draft.value.inactiveReason(setting::hitReaction) == nullptr);
        CHECK(draft.refreshStatus(live) && draft.value.headsetLive);
        CHECK(draft.value.inactiveReason(setting::hitReaction) != nullptr);
        CHECK(!draft.refreshStatus(live));
        live.headsetLive = false;
        CHECK(draft.refreshStatus(live) && draft.value.inactiveReason(setting::hitReaction) == nullptr);
    }
    settings.headsetLive = false;

    // Item 10: VR jump needs the Standing posture.
    settings.vrPosture = 1;
    const wchar_t* jump = settings.inactiveReason(setting::vrJump);
    CHECK(has(jump, panel::settingLabel(setting::vrPosture)) && help_fits(jump));
    CHECK(has(jump, panel::settingValue(ModSettings{}, setting::vrPosture).c_str())); // "Standing"
    CHECK(settings.inactiveReason(setting::vrPosture) == nullptr);
    settings.vrPosture = 0;

    // Item 4: the hip pouch needs ScriptRuntime.dll.
    settings.scriptRuntimeAvailable = false;
    CHECK(has(settings.inactiveReason(setting::vrPouch), L"ScriptRuntime.dll") && help_fits(settings.inactiveReason(setting::vrPouch)));
    CHECK(settings.inactiveReason(setting::vrTeleport) == nullptr); // no other row needs it
    return true;
}

// Audit items 13 and 14. VR finger bones and Kick style have the capability of the code that they use.
bool finger_bones_and_kick_style_follow_their_capability() {
    CHECK(panel::rowCapability(setting::vrFingerBones) == panel::capFingers);
    CHECK(panel::rowCapability(setting::vrFingerBones) == panel::rowCapability(setting::fingerPoses));
    ModSettings settings;
    settings.unavailable = panel::capFingers;
    CHECK(has(settings.inactiveReason(setting::vrFingerBones), L"game version"));
    settings.unavailable = 0;
    settings.faulted = panel::capFingers;
    CHECK(has(settings.inactiveReason(setting::vrFingerBones), L"Restart"));
    settings.faulted = 0;
    // Kick style: no kick group, no row. The leg drive alone is not sufficient.
    settings.unavailable = panel::capKick;
    CHECK(has(settings.inactiveReason(setting::kickStyle), L"game version"));
    CHECK(has(settings.inactiveReason(setting::kickKey), L"game version"));
    settings.unavailable = panel::capAnimatedKick;
    CHECK(has(settings.inactiveReason(setting::kickStyle), L"game version"));
    CHECK(settings.inactiveReason(setting::kickKey) == nullptr); // the kick itself does not need the leg drive
    settings.unavailable = 0;
    settings.faulted = panel::capKick;
    CHECK(has(settings.inactiveReason(setting::kickStyle), L"Restart"));
    return true;
}

// Each reason fits the help box, in each state that this audit added.
bool each_greyed_reason_fits_the_help_box() {
    ModSettings settings;
    settings.attackCue = false;
    settings.threatMarkers = 0;
    settings.bladeDrag = settings.stabSink = false;
    settings.headsetLive = true;
    settings.vrPosture = 1;
    settings.vrRenderMode = 1;
    int reasons = 0;
    for (int row = 0; row < setting::count; ++row)
        if (const wchar_t* reason = settings.inactiveReason(row)) {
            ++reasons;
            if (!help_fits(reason)) {
                std::fprintf(stderr, "    row %d: the reason does not fit the help box: %ls\n", row, reason);
                return false;
            }
        }
    CHECK(reasons >= 10);
    return true;
}

// Audit items 3 and 15. One form for each text.
bool value_texts_and_tips_use_one_form() {
    // Item 3: the Guard button holds the guard. It does not aim it.
    CHECK(!has(panel::settingTip(setting::padGuard), L"stick") && !has(panel::settingTip(setting::padGuard), L"aims"));
    CHECK(help_fits(panel::settingTip(setting::padGuard)));

    ModSettings settings;
    settings.tpShoulder = 0;
    settings.tpCombatAimFree = false;
    CHECK(panel::settingValue(settings, setting::tpShoulder) == L"Centre"); // "Centre", as Aim style and the tips
    CHECK(panel::settingValue(settings, setting::tpCombatAim) == L"Centre");
    settings.vrEyeScale = 100;
    CHECK(panel::settingValue(settings, setting::vrEyeScale) == L"100%"); // no space before "%"
    settings.vrGripAngle = -15;
    CHECK(panel::settingValue(settings, setting::vrGripAngle) == L"-15\u00b0"); // the degree sign, as FOV
    CHECK(panel::settingValue(settings, setting::fov).back() == L'\u00b0');
    // A percent row whose tip says that 0 turns it off shows "Off" at 0.
    settings.flickCatchup = 0;
    settings.vrHaptics = 0;
    settings.hitReaction = 0;
    CHECK(panel::settingValue(settings, setting::flickCatchup) == L"Off");
    CHECK(panel::settingValue(settings, setting::vrHaptics) == L"Off");
    CHECK(panel::settingValue(settings, setting::hitReaction) == L"Off");
    settings.flickCatchup = 10;
    settings.vrHaptics = 10;
    CHECK(panel::settingValue(settings, setting::flickCatchup) == L"10%");
    CHECK(panel::settingValue(settings, setting::vrHaptics) == L"10%");
    // Crosshair and Threat markers have the same three states and the same three texts.
    for (const int mode : {0, 1, 2}) {
        settings.indicator = settings.threatMarkers = mode;
        CHECK(panel::settingValue(settings, setting::indicator) == panel::settingValue(settings, setting::threatMarkers));
    }
    settings.indicator = 1;
    CHECK(panel::settingValue(settings, setting::indicator) == L"Combat only");
    // The tip of VR hand menus names its two states by the texts that the row shows.
    for (const int mode : {0, 1}) {
        settings.vrHandPanel = mode;
        const std::wstring shown = panel::settingValue(settings, setting::vrHandPanel) + L":";
        CHECK(has(panel::settingTip(setting::vrHandPanel), shown.c_str()));
    }
    CHECK(help_fits(panel::settingTip(setting::vrHandPanel)));
    // No shown text has a space before "%", the word "deg", or the spelling "Center".
    for (int pass = 0; pass < 2; ++pass) {
        ModSettings shown;
        if (pass) { // each number row at its lowest value
            for (int row = 0; row < setting::count; ++row) {
                const panel::RowInfo& info = panel::rowInfo(row);
                if (info.value && info.range.count) shown.*info.value = info.range.min;
            }
            shown.tpCombatAimFree = false;
        }
        for (int row = 0; row < setting::count; ++row) {
            const std::wstring value = panel::settingValue(shown, row);
            const std::wstring tip = panel::settingTip(row);
            for (const wchar_t* bad : {L" %", L" deg", L"Center"})
                // A tip can have the word "degrees". Only a value must not have " deg".
                if (value.find(bad) != std::wstring::npos || (bad[1] != L'd' && tip.find(bad) != std::wstring::npos)) {
                    std::fprintf(stderr, "    row %d: the text has \"%ls\": %ls | %ls\n", row, bad, value.c_str(), tip.c_str());
                    return false;
                }
        }
    }
    return true;
}

// Audit item 18. A tick box shows no value text, so the help line tells the receiver error. The row stays
// live, because the player must be able to untick it.
bool head_tracking_error_reaches_the_help_line() {
    ModSettings settings;
    const wchar_t* tip = panel::settingTip(setting::tracking);
    CHECK(panel::rowInfo(setting::tracking).checkbox());
    CHECK(panel::settingHelp(settings, setting::tracking) == tip); // off
    settings.trackingStatus = 3;
    CHECK(panel::settingHelp(settings, setting::tracking) == tip); // an old status while the row is off
    settings.tracking = true;
    const wchar_t* error = panel::settingHelp(settings, setting::tracking);
    CHECK(error != tip && has(error, L"UDP") && has(error, L"Unavailable") && help_fits(error));
    CHECK(settings.inactiveReason(setting::tracking) == nullptr);
    CHECK(settings.inactiveReason(setting::trackingKey) == nullptr);
    for (const int status : {0, 1, 2}) {
        settings.trackingStatus = status;
        CHECK(panel::settingHelp(settings, setting::tracking) == tip);
    }
    // Each other row shows its tip.
    settings.trackingStatus = 3;
    for (int row = 0; row < setting::count; ++row)
        if (row != setting::tracking) CHECK(panel::settingHelp(settings, row) == panel::settingTip(row));
    // The draft follows the status of the receiver while the form is open.
    SettingsDraft draft;
    ModSettings live;
    live.tracking = true;
    draft.begin(live);
    live.trackingStatus = 3;
    CHECK(draft.refreshStatus(live));
    CHECK(panel::settingHelp(draft.value, setting::tracking) == error);
    return true;
}

} // namespace

int main() {
    return run_tests({
        {"a controller row steps past the buttons of the other rows", controller_row_steps_past_the_buttons_of_the_other_rows},
        {"each key row but Turn item refuses a key of the game", each_key_row_but_turn_item_refuses_a_key_of_the_game},
        {"a wrong word in the settings file keeps the default", wrong_word_in_the_settings_file_keeps_the_default},
        {"a row that does nothing is greyed out with a reason", row_that_does_nothing_is_greyed_out_with_a_reason},
        {"finger bones and kick style follow their capability", finger_bones_and_kick_style_follow_their_capability},
        {"each greyed reason fits the help box", each_greyed_reason_fits_the_help_box},
        {"value texts and tips use one form", value_texts_and_tips_use_one_form},
        {"the head tracking error reaches the help line", head_tracking_error_reaches_the_help_line},
    });
}
