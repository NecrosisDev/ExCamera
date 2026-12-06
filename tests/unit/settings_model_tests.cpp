#include "settings_model.h"
#include "settings_presentation.h"
#include "settings_draft.h"
#include "settings_sections.h"
#include "settings_paths.h"

#include <algorithm>
#include <climits>
#include <cwchar>
#include <set>
#include <type_traits>

#include "../test_support.hpp"

namespace {

using panel::ModSettings;
using panel::setting::count;

namespace short_label_probe {
struct Fallback {};
template <typename... Args>
inline Fallback settingShortLabel(Args&&...) {
    return {};
}

inline const wchar_t* get(int row) {
    using namespace panel;
    auto result = settingShortLabel(row);
    if constexpr (std::is_convertible_v<decltype(result), const wchar_t*>) {
        return result;
    } else {
        return panel::settingLabel(row);
    }
}
} // namespace short_label_probe

bool valid_ui_text(const wchar_t* text) {
    return text != nullptr && text[0] != L'\0' && std::wcscmp(text, L"(null)") != 0;
}
// Text the help box shows whole, wrapped as the Mod Settings page wraps it (panel::wrapHelp, the same call):
// three lines of 38 characters in the widened pane, five of 29 when the form kept the game's width.
bool help_fits(const wchar_t* text) {
    if (!valid_ui_text(text) || std::wcslen(text) > 110) return false;
    for (const int gain : {panel::settingsWidthGain, 0}) {
        const size_t columns = panel::helpColumns(panel::detailsWidth(gain));
        const panel::WrappedHelp wrapped = panel::wrapHelp(text, columns, panel::helpLineLimit(gain));
        if (wrapped.cut || wrapped.lines.empty() || wrapped.lines.size() > panel::helpLineLimit(gain)) return false;
        for (const std::wstring& line : wrapped.lines)
            if (line.empty() || line.size() > columns) return false;
    }
    return true;
}
bool tip_fits(int row) { return help_fits(panel::settingTip(row)); }

bool defaults_are_already_normalized() {
    ModSettings defaults, normalized;
    normalized.normalize();
    CHECK(normalized == defaults);
    for (int row = 0; row < count; ++row) {
        const auto& info = panel::rowInfo(row);
        if (info.value) {
            const int value = defaults.*info.value;
            if (info.range.count) {
                CHECK(value >= info.range.min);
                CHECK(value <= info.range.max);
            }
        }
    }
    return true;
}

bool numbers_step_and_clamp_to_their_range() {
    ModSettings settings;
    CHECK(settings.step(panel::setting::fov, 1));
    CHECK(settings.fov == 80);
    CHECK(settings.step(panel::setting::fov, 1000));
    CHECK(settings.fov == 130);
    CHECK(settings.step(panel::setting::fov, -1000));
    CHECK(settings.fov == 30);

    CHECK(settings.step(panel::setting::sensitivity, 1));
    CHECK(settings.sensitivity == 110);
    CHECK(settings.step(panel::setting::sensitivity, -1000));
    CHECK(settings.sensitivity == 10);

    // Inherited third-person FOV: one step from 0 starts from the base field of view,
    // and stepping below the minimum returns to inheritance.
    settings.fov = 75;
    CHECK(settings.step(panel::setting::tpFov, 1));
    CHECK(settings.tpFov == 80);
    settings.tpFov = 30;
    CHECK(settings.step(panel::setting::tpFov, -1));
    CHECK(settings.tpFov == 0);
    return true;
}

bool switches_and_choices_step() {
    ModSettings settings;
    CHECK(settings.step(panel::setting::hideHelmet, 1));
    CHECK(settings.hideHelmet);
    CHECK(settings.step(panel::setting::hideHelmet, 1));
    CHECK(!settings.hideHelmet);

    // Everyone -> You -> Off -> You -> Everyone.
    CHECK(settings.step(panel::setting::fingerPoses, -1));
    CHECK(settings.fingerPoses);
    CHECK(!settings.fingerPosesOthers);
    CHECK(settings.step(panel::setting::fingerPoses, -1));
    CHECK(!settings.fingerPoses);
    CHECK(!settings.fingerPosesOthers);
    CHECK(settings.step(panel::setting::fingerPoses, 1));
    CHECK(settings.fingerPoses);
    CHECK(!settings.fingerPosesOthers);
    CHECK(settings.step(panel::setting::fingerPoses, 1));
    CHECK(settings.fingerPoses);
    CHECK(settings.fingerPosesOthers);

    // Key rows are bound by capture, never stepped.
    const int oldKey = settings.rotateHeldKey;
    CHECK(!settings.step(panel::setting::rotateHeldKey, 1));
    CHECK(settings.rotateHeldKey == oldKey);
    return true;
}

bool normalize_clamps_and_repairs_values() {
    ModSettings settings;
    settings.fov = INT_MAX;
    settings.sensitivity = INT_MIN;
    settings.indicator = 7;
    settings.tpFov = 999;
    settings.crouchMode = 0;
    settings.trackingKey = VK_LBUTTON;
    settings.normalize();
    CHECK(settings.fov == 130);
    CHECK(settings.sensitivity == 10);
    CHECK(settings.indicator == 1);
    CHECK(settings.tpFov == 130);
    CHECK(settings.crouchMode == 1);
    CHECK(settings.trackingKey == 0);
    return true;
}

bool normalize_sanitizes_invalid_bindings() {
    const int invalidKeys[] = {VK_LBUTTON, VK_F7, -5, 999};
    for (int bad : invalidKeys) {
        ModSettings settings;
        settings.rotateHeldKey = bad;
        settings.kickKey = bad;
        settings.jumpKey = bad;
        settings.trackingKey = bad;
        settings.normalize();
        CHECK(settings.rotateHeldKey == 0);
        CHECK(settings.kickKey == 0);
        CHECK(settings.jumpKey == 0);
        CHECK(settings.trackingKey == 0);
    }
    return true;
}

bool f6_cycle_row_steps_saves_and_normalizes() {
    ModSettings settings;
    CHECK(settings.f6Cycle == 0);
    CHECK(settings.step(panel::setting::f6Cycle, 1));
    CHECK(settings.f6Cycle == 1);
    CHECK(settings.step(panel::setting::f6Cycle, 1));
    CHECK(settings.f6Cycle == 0);
    const auto& info = panel::rowInfo(panel::setting::f6Cycle);
    CHECK(info.key != nullptr && info.fromText && info.toText);
    CHECK(info.fromText(L"two") == 1);
    CHECK(info.fromText(L" Three ") == 0);
    CHECK(info.fromText(L"four") == panel::badText);
    CHECK(info.fromText(info.toText(1)) == 1);
    settings.f6Cycle = 7;
    settings.normalize();
    CHECK(settings.f6Cycle == 0);
    return true;
}

bool hit_reaction_row_is_a_percent_slider() {
    ModSettings settings;
    CHECK(settings.hitReaction == 100);
    CHECK(!settings.step(panel::setting::hitReaction, 1));
    CHECK(settings.step(panel::setting::hitReaction, -3));
    CHECK(settings.hitReaction == 70);
    CHECK(settings.step(panel::setting::hitReaction, -100));
    CHECK(settings.hitReaction == 0);
    settings.hitReaction = 999;
    settings.normalize();
    CHECK(settings.hitReaction == 100);
    CHECK(panel::rowInfo(panel::setting::hitReaction).key != nullptr);
    return true;
}

bool sprint_widening_row_is_a_degree_slider() {
    ModSettings settings;
    CHECK(settings.sprintFov == 4); // as before the row existed
    const auto& info = panel::rowInfo(panel::setting::sprintFov);
    CHECK(info.kind == panel::RowInfo::number && info.key != nullptr);
    CHECK(info.range.min == 0 && info.range.max == 8 && info.range.step == 1 && info.range.count == 8);
    CHECK(settings.step(panel::setting::sprintFov, 1));
    CHECK(settings.sprintFov == 5);
    CHECK(settings.step(panel::setting::sprintFov, 100));
    CHECK(settings.sprintFov == 8);
    CHECK(!settings.step(panel::setting::sprintFov, 1));
    CHECK(settings.step(panel::setting::sprintFov, -100));
    CHECK(settings.sprintFov == 0);
    CHECK(panel::settingValue(settings, panel::setting::sprintFov) == L"Off");
    settings.sprintFov = 999;
    settings.normalize();
    CHECK(settings.sprintFov == 8);
    settings.sprintFov = -5;
    settings.normalize();
    CHECK(settings.sprintFov == 0);
    panel::SettingsDraft draft;
    draft.begin(ModSettings{});
    CHECK(panel::SettingsDraft::sliderPosition(draft.value, panel::setting::sprintFov) == 0.5f);
    CHECK(draft.slider(panel::setting::sprintFov, 1.f) && draft.value.sprintFov == 8);
    CHECK(draft.slider(panel::setting::sprintFov, 0.f) && draft.value.sprintFov == 0);
    CHECK(valid_ui_text(panel::settingLabel(panel::setting::sprintFov)));
    CHECK(tip_fits(panel::setting::sprintFov));
    return true;
}

bool idle_breathing_row_is_a_saved_switch() {
    ModSettings settings;
    CHECK(settings.idleBreathing); // as before the row existed
    const auto& info = panel::rowInfo(panel::setting::idleBreathing);
    CHECK(info.checkbox() && info.key != nullptr);
    CHECK(settings.step(panel::setting::idleBreathing, 1));
    CHECK(!settings.idleBreathing);
    CHECK(!(settings == ModSettings{}));
    settings.normalize();
    CHECK(!settings.idleBreathing);
    CHECK(valid_ui_text(panel::settingLabel(panel::setting::idleBreathing)));
    CHECK(tip_fits(panel::setting::idleBreathing));
    return true;
}

// The headset switches that had no row, or only a dev file: each is a saved on/off row in a VR section, and a
// row another row overrides says so in place of its tip.
bool vr_switch_rows_are_listed_saved_and_say_what_overrides_them() {
    using namespace panel;
    const auto sectionOf = [](int row) -> const wchar_t* {
        for (int k = ownSectionTotal - ownVrSections; k < ownSectionTotal; ++k)
            for (int r = 0; r < ownSections[k].count; ++r)
                if (ownSections[k].rows[r] == row) return ownSections[k].title;
        return nullptr;
    };
    const ModSettings defaults;
    CHECK(defaults.vrMirror == 0 && defaults.vrTitleMenu == 1); // as the switches stood before they had rows
    CHECK(defaults.vrJump == 1 && defaults.vrWeaponWeight == 1 && defaults.vrTeleport == 1 && defaults.vrHandPanel == 1 && defaults.vrPouch == 1);
    for (int row : {setting::vrJump, setting::vrWeaponWeight, setting::vrTeleport, setting::vrHandPanel, setting::vrPouch,
                    setting::vrMirror, setting::vrTitleMenu, setting::vrWeapons, setting::vrMainHand}) {
        const auto& info = rowInfo(row);
        CHECK(info.editable() && info.value != nullptr && info.key != nullptr && info.fromText && info.toText);
        CHECK(std::wcscmp(info.section, L"VR") == 0);
        CHECK(sectionOf(row) != nullptr); // reachable on the VR tab
        ModSettings settings;
        const int before = settings.*info.value;
        CHECK(settings.step(row, 1) && settings.*info.value == (before ? 0 : 1));
        CHECK(info.fromText(info.toText(settings.*info.value)) == settings.*info.value); // saved and read back
        CHECK(settingValue(settings, row) != settingValue(defaults, row));
        CHECK(settings.step(row, 1) && settings == defaults);
        settings.*info.value = 7;
        settings.normalize();
        CHECK(settings.*info.value == 0 || settings.*info.value == 1);
        CHECK(valid_ui_text(settingLabel(row)) && tip_fits(row));
    }
    CHECK(std::wcscmp(rowInfo(setting::vrMirror).key, L"Mirror") == 0 && std::wcscmp(rowInfo(setting::vrTitleMenu).key, L"MainMenu") == 0);
    // The panel rows sit with the row that decides where menus are shown, and their tips name it.
    CHECK(!std::wcscmp(sectionOf(setting::vrPanelWidth), sectionOf(setting::vrHandPanel)));
    CHECK(!std::wcscmp(sectionOf(setting::vrPanelDistance), sectionOf(setting::vrHandPanel)));
    CHECK(std::wcsstr(settingTip(setting::vrPanelWidth), L"VR hand menus") != nullptr);
    CHECK(std::wcsstr(settingTip(setting::vrPanelDistance), L"hand") != nullptr);
    CHECK(tip_fits(setting::vrPanelWidth) && tip_fits(setting::vrPanelDistance));
    // Mirror mode replays one eye of the each-eye drawing only, and never draws an eye smaller.
    ModSettings settings;
    CHECK(settings.inactiveReason(setting::vrMirror) == nullptr && settings.inactiveReason(setting::vrEyeScale) == nullptr);
    settings.vrMirror = 1;
    CHECK(settings.inactiveReason(setting::vrMirror) == nullptr);
    CHECK(settings.inactiveReason(setting::vrEyeScale) != nullptr && help_fits(settings.inactiveReason(setting::vrEyeScale)));
    CHECK(std::wcsstr(settings.inactiveReason(setting::vrEyeScale), L"mirror") != nullptr);
    settings.vrRenderMode = 1;
    CHECK(settings.inactiveReason(setting::vrMirror) != nullptr && help_fits(settings.inactiveReason(setting::vrMirror)));
    CHECK(settings.inactiveReason(setting::vrEyeScale) != nullptr);
    CHECK(std::wcsstr(settings.inactiveReason(setting::vrMirror), settingValue(defaults, setting::vrRenderMode).c_str()) != nullptr);
    CHECK(!std::wcscmp(sectionOf(setting::vrMirror), sectionOf(setting::vrRenderMode)));
    CHECK(!std::wcscmp(sectionOf(setting::vrEyeScale), sectionOf(setting::vrMirror)));
    return true;
}

bool diagnostics_key_row_is_a_captured_key() {
    ModSettings settings;
    CHECK(settings.diagnosticsKey == 0); // unbound by default
    const auto& info = panel::rowInfo(panel::setting::diagnosticsKey);
    CHECK(info.kind == panel::RowInfo::keyList && info.key != nullptr && info.fromText);
    CHECK(std::wcscmp(info.section, L"Input") == 0 && std::wcscmp(info.key, L"DiagnosticsKey") == 0);
    CHECK(!settings.step(panel::setting::diagnosticsKey, 1)); // bound by capture, never stepped
    CHECK(panel::settingValue(settings, panel::setting::diagnosticsKey) == L"None");
    // F12 is an ordinary key now; F6-F11 stay the mod's own, for every key row.
    CHECK(panel::validSettingBinding(panel::setting::diagnosticsKey, VK_F12));
    CHECK(panel::validSettingBinding(panel::setting::kickKey, VK_F12));
    for (int key = VK_F6; key <= VK_F11; ++key) CHECK(!panel::validSettingBinding(panel::setting::diagnosticsKey, key));
    CHECK(!panel::validSettingBinding(panel::setting::diagnosticsKey, VK_LBUTTON));
    panel::SettingsDraft draft;
    draft.begin(ModSettings{});
    CHECK(draft.capture(panel::setting::diagnosticsKey, VK_F12) && draft.value.diagnosticsKey == VK_F12);
    CHECK(!draft.capture(panel::setting::diagnosticsKey, VK_F8) && draft.value.diagnosticsKey == VK_F12);
    CHECK(draft.capture(panel::setting::diagnosticsKey, 0) && draft.value.diagnosticsKey == 0); // Delete clears it
    // An ini can hold anything: a fixed key is dropped, and a key another action already has goes to that action.
    settings.diagnosticsKey = VK_F9;
    settings.normalize();
    CHECK(settings.diagnosticsKey == 0);
    settings.kickKey = 'K';
    settings.diagnosticsKey = 'K';
    settings.normalize();
    CHECK(settings.kickKey == 'K' && settings.diagnosticsKey == 0);
    settings.diagnosticsKey = VK_F12;
    settings.normalize();
    CHECK(settings.diagnosticsKey == VK_F12);
    CHECK(info.fromText(L"123") == VK_F12);
    CHECK(valid_ui_text(panel::settingLabel(panel::setting::diagnosticsKey)));
    CHECK(tip_fits(panel::setting::diagnosticsKey));
    CHECK(std::wcsstr(panel::settingTip(panel::setting::diagnosticsKey), L"Unbound by default") != nullptr);
    return true;
}

bool parry_direction_row_needs_manual_block() {
    ModSettings settings;
    CHECK(settings.fpDefense == 0); // Automatic: a drag picks nothing, so the row says what it needs
    CHECK(std::wcsstr(settings.inactiveReason(panel::setting::parryDirection), L"Hold RMB") != nullptr);
    CHECK(settings.inactiveReason(panel::setting::fpDefense) == nullptr);
    CHECK(settings.step(panel::setting::fpDefense, 1));
    CHECK(settings.fpDefense == 1);
    CHECK(settings.inactiveReason(panel::setting::parryDirection) == nullptr);
    CHECK(settings.step(panel::setting::parryDirection, 1)); // the value is kept while the row is inactive
    settings.step(panel::setting::fpDefense, 1);
    CHECK(settings.parryDirection == fp::parryAssisted);
    CHECK(settings.inactiveReason(panel::setting::parryDirection) != nullptr);
    // A missing or faulted manual defense still outranks the dependency.
    settings.unavailable = panel::capManualDefense;
    CHECK(std::wcsstr(settings.inactiveReason(panel::setting::parryDirection), L"game version") != nullptr);
    return true;
}

bool help_wraps_as_the_page_does() {
    // The pane's two widths: 48 characters a line widened, 36 at the game's own width.
    CHECK(panel::helpColumns(panel::detailsWidth(panel::settingsWidthGain)) == 48);
    CHECK(panel::helpColumns(panel::detailsWidth(0)) == 36);
    CHECK(panel::helpLineLimit(panel::settingsWidthGain) == 3 && panel::helpLineLimit(0) == 5);
    // Lines break at spaces, so 110 characters do not always fit three lines of 38: the length alone is no test.
    const std::wstring awkward = L"Aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa bbbbbbbbbbbbbbbbbbbbbbbbbbbbbb cccccccccccccccccccccccccccccc dddddddddddddddd";
    CHECK(awkward.size() <= 110);
    const panel::WrappedHelp cut = panel::wrapHelp(awkward, 38, 3);
    CHECK(cut.cut && cut.lines.size() == 3);
    CHECK(cut.lines[2].size() == 38 && cut.lines[2].substr(35) == L"...");
    CHECK(help_fits(awkward.c_str()));
    const std::wstring tooWide = awkward + L" eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
    CHECK(!help_fits(tooWide.c_str()));
    const panel::WrappedHelp whole = panel::wrapHelp(L"One two three four", 9, 3);
    CHECK(!whole.cut && whole.lines.size() == 3);
    CHECK(whole.lines[0] == L"One two" && whole.lines[1] == L"three" && whole.lines[2] == L"four");
    // A word longer than a line is split, not lost.
    const panel::WrappedHelp split = panel::wrapHelp(L"abcdefghijkl", 8, 3);
    CHECK(!split.cut && split.lines.size() == 2 && split.lines[0] == L"abcdefgh" && split.lines[1] == L"ijkl");
    CHECK(panel::wrapHelp(L"", 38, 3).lines.empty());
    return true;
}

bool every_tip_fits_the_help_box() {
    for (int row = 0; row < count; ++row) {
        if (!tip_fits(row)) {
            std::fprintf(stderr, "    row %d: tip does not fit the help box\n", row);
            return false;
        }
        const std::wstring tip = panel::settingTip(row);
        CHECK(tip.find(L"tamina") == std::wstring::npos); // the game has none: health and balance
        CHECK(tip.find(L".ini") == std::wstring::npos);    // Settings is where a setting is changed
        CHECK(tip.find(L"cursor") == std::wstring::npos);  // "pointer", as the neighbouring tips say
    }
    for (int row : {panel::setting::jumpKey, panel::setting::padJump, panel::setting::vrJump})
        CHECK(std::wcsstr(panel::settingTip(row), L"game's own jump") == nullptr); // the jump plays no clip
    CHECK(std::wcsstr(panel::settingTip(panel::setting::woundDebug), L"F12") == nullptr);
    // Focus blur softens far things only (view_effects.inl blurAt: nothing nearer than the lens distance).
    CHECK(std::wcsstr(panel::settingTip(panel::setting::depthOfField), L"near and") == nullptr);
    // What a greyed-out row says instead of its tip goes through the same box.
    ModSettings settings;
    for (int pass = 0; pass < 3; ++pass) {
        settings.unavailable = pass == 1 ? ~0u : 0;
        settings.faulted = pass == 2 ? ~0u : 0;
        settings.attackCue = false;
        for (int row = 0; row < count; ++row)
            if (const wchar_t* reason = settings.inactiveReason(row)) CHECK(help_fits(reason));
    }
    return true;
}

bool flick_damping_row_is_a_percent_slider() {
    ModSettings settings;
    CHECK(settings.flickCatchup == 50); // as before the row was shown
    const auto& info = panel::rowInfo(panel::setting::flickCatchup);
    CHECK(info.kind == panel::RowInfo::number);
    CHECK(std::wcscmp(info.section, L"Input") == 0 && std::wcscmp(info.key, L"FlickCatchup") == 0);
    CHECK(info.range.min == 0 && info.range.max == 100 && info.range.step == 10 && info.range.count == 10);
    CHECK(settings.step(panel::setting::flickCatchup, -100) && settings.flickCatchup == 0);
    CHECK(settings.step(panel::setting::flickCatchup, 100) && settings.flickCatchup == 100);
    settings.flickCatchup = 250;
    settings.normalize();
    CHECK(settings.flickCatchup == 100);
    CHECK(panel::settingValue(settings, panel::setting::flickCatchup) == L"100%");
    CHECK(settings.inactiveReason(panel::setting::flickCatchup) == nullptr);
    CHECK(valid_ui_text(panel::settingLabel(panel::setting::flickCatchup)));
    CHECK(tip_fits(panel::setting::flickCatchup));
    return true;
}

bool attack_side_key_row_is_a_captured_key() {
    ModSettings settings;
    CHECK(settings.attackSideKey == 0); // unbound by default, as the ini key was
    const auto& info = panel::rowInfo(panel::setting::attackSideKey);
    CHECK(info.kind == panel::RowInfo::keyList && info.fromText && !info.toText);
    CHECK(std::wcscmp(info.section, L"Input") == 0 && std::wcscmp(info.key, L"AttackSideKey") == 0);
    CHECK(info.fromText(L"70") == 'F' && info.fromText(L"0") == 0); // a virtual-key code, as the ini always held
    CHECK(!settings.step(panel::setting::attackSideKey, 1)); // bound by capture, never stepped
    CHECK(panel::settingValue(settings, panel::setting::attackSideKey) == L"None");
    // Held while the attack button is pressed: never a mouse button, never one of the mod's fixed keys.
    for (int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2, VK_F6, VK_F8, VK_F11, 255})
        CHECK(!panel::validSettingBinding(panel::setting::attackSideKey, key));
    for (int key : {0, int('F'), VK_SHIFT, VK_MENU, VK_F12, 254})
        CHECK(panel::validSettingBinding(panel::setting::attackSideKey, key));
    CHECK(panel::validSettingBinding(panel::setting::kickKey, VK_MBUTTON)); // the other rows still take one
    panel::SettingsDraft draft;
    draft.begin(ModSettings{});
    CHECK(draft.capture(panel::setting::attackSideKey, 'F') && draft.value.attackSideKey == 'F');
    CHECK(!draft.capture(panel::setting::attackSideKey, VK_RBUTTON) && draft.value.attackSideKey == 'F');
    CHECK(draft.capture(panel::setting::attackSideKey, 0) && draft.value.attackSideKey == 0); // Delete clears it
    // An ini can hold anything: a mouse button is dropped, and a key another action has stays that action's.
    settings.attackSideKey = VK_MBUTTON;
    settings.normalize();
    CHECK(settings.attackSideKey == 0);
    settings.jumpKey = 'J';
    settings.attackSideKey = 'J';
    settings.normalize();
    CHECK(settings.jumpKey == 'J' && settings.attackSideKey == 0);
    settings.attackSideKey = VK_MENU;
    settings.normalize();
    CHECK(settings.attackSideKey == VK_MENU);
    CHECK(!(settings == ModSettings{})); // a saved row: an edit is a difference
    CHECK(panel::rowCapability(panel::setting::attackSideKey) == 0);
    CHECK(valid_ui_text(panel::settingLabel(panel::setting::attackSideKey)));
    CHECK(tip_fits(panel::setting::attackSideKey));
    return true;
}

bool parry_drag_size_row_is_a_slider_that_needs_manual_block() {
    ModSettings settings;
    CHECK(settings.parryDeadZone == 40); // as the ini key defaulted
    const auto& info = panel::rowInfo(panel::setting::parryDeadZone);
    CHECK(info.kind == panel::RowInfo::number && !info.fromText && !info.toText);
    CHECK(std::wcscmp(info.section, L"Input") == 0 && std::wcscmp(info.key, L"ParryDragDeadZone") == 0);
    // The range the session clamped the ini value to.
    CHECK(info.range.min == 5 && info.range.max == 400);
    CHECK(info.range.min + info.range.step * info.range.count == info.range.max);
    CHECK(settings.step(panel::setting::parryDeadZone, 1) && settings.parryDeadZone == 45);
    CHECK(settings.step(panel::setting::parryDeadZone, -1000) && settings.parryDeadZone == 5);
    CHECK(settings.step(panel::setting::parryDeadZone, 1000) && settings.parryDeadZone == 400);
    settings.parryDeadZone = 37; // a hand-written value between steps is kept
    settings.normalize();
    CHECK(settings.parryDeadZone == 37);
    settings.parryDeadZone = 0;
    settings.normalize();
    CHECK(settings.parryDeadZone == 5);
    CHECK(panel::settingValue(settings, panel::setting::parryDeadZone) == L"5");
    panel::SettingsDraft draft;
    draft.begin(ModSettings{});
    CHECK(draft.slider(panel::setting::parryDeadZone, 0.f) && draft.value.parryDeadZone == 5);
    CHECK(draft.slider(panel::setting::parryDeadZone, 1.f) && draft.value.parryDeadZone == 400);
    // Like Parry direction: nothing to do while the game blocks for you.
    ModSettings automatic;
    CHECK(automatic.fpDefense == 0);
    CHECK(automatic.inactiveReason(panel::setting::parryDeadZone) != nullptr);
    CHECK(std::wcscmp(automatic.inactiveReason(panel::setting::parryDeadZone),
                      automatic.inactiveReason(panel::setting::parryDirection)) == 0);
    automatic.step(panel::setting::fpDefense, 1);
    CHECK(automatic.inactiveReason(panel::setting::parryDeadZone) == nullptr);
    CHECK(panel::rowCapability(panel::setting::parryDeadZone) == panel::capManualDefense);
    CHECK(valid_ui_text(panel::settingLabel(panel::setting::parryDeadZone)));
    CHECK(tip_fits(panel::setting::parryDeadZone));
    return true;
}

bool defaults_restore_everything_a_row_edits() {
    // Finger grip is one control over two saved switches: from Off or You, Defaults gives Everyone again.
    for (int steps = 1; steps <= 2; ++steps) {
        panel::SettingsDraft draft;
        draft.begin(ModSettings{});
        for (int k = 0; k < steps; ++k) draft.step(panel::setting::fingerPoses, -1);
        CHECK(panel::settingValue(draft.value, panel::setting::fingerPoses) == (steps == 1 ? L"You" : L"Off"));
        const int rows[] = {panel::setting::fingerPoses};
        draft.resetRows(rows, 1);
        CHECK(draft.value.fingerPoses && draft.value.fingerPosesOthers);
        CHECK(panel::settingValue(draft.value, panel::setting::fingerPoses) == L"Everyone");
        CHECK(draft.value == ModSettings{});
    }
    // For every row: whatever one press of its control changes, resetting that row alone puts back.
    for (int row = 0; row < count; ++row) {
        if (!panel::rowInfo(row).editable() || panel::rowHidden(row)) continue;
        for (int presses = 1; presses <= 3; ++presses)
            for (int direction : {-1, 1}) {
                panel::SettingsDraft draft;
                draft.begin(ModSettings{});
                for (int k = 0; k < presses; ++k) draft.step(row, direction);
                draft.resetRows(&row, 1);
                if (!(draft.value == ModSettings{})) {
                    std::fprintf(stderr, "    row %d: Defaults left part of it changed\n", row);
                    return false;
                }
            }
    }
    // A reset touches nothing else, and the sub-header markers a section lists are not rows.
    panel::SettingsDraft draft;
    draft.begin(ModSettings{});
    draft.step(panel::setting::fov, 1);
    draft.step(panel::setting::tpLag, 1);
    const int rows[] = {panel::subHeader, panel::setting::tpLag, panel::subHeader - 1};
    draft.resetRows(rows, 3);
    CHECK(draft.value.tpLag == ModSettings{}.tpLag && draft.value.fov != ModSettings{}.fov);
    return true;
}

bool rows_without_their_feature_are_greyed_out() {
    using namespace panel;
    // Wounds are recorded by the damage hooks: without them the marks, their neon view, the key that cycles it
    // and the hit reaction computed from a recorded hit all do nothing.
    ModSettings settings;
    settings.fpDefense = 1;
    for (int row : {setting::woundMarks, setting::woundDebug, setting::diagnosticsKey, setting::hitReaction}) {
        CHECK(settings.inactiveReason(row) == nullptr);
        CHECK(rowCapability(row) & capWounds);
    }
    settings.unavailable = capWounds;
    for (int row : {setting::woundMarks, setting::woundDebug, setting::diagnosticsKey, setting::hitReaction})
        CHECK(std::wcsstr(settings.inactiveReason(row), L"game version") != nullptr);
    CHECK(settings.inactiveReason(setting::conditionEffects) == nullptr);
    // One effect's shaders failing greys that effect's rows and no others.
    settings = ModSettings{};
    settings.faulted = capAmbientOcclusion;
    CHECK(std::wcsstr(settings.inactiveReason(setting::ambientOcclusion), L"Restart") != nullptr);
    for (int row : {setting::depthOfField, setting::edgeSmoothing, setting::lightSmoothing, setting::woundMarks})
        CHECK(settings.inactiveReason(row) == nullptr);
    settings.faulted = capFocusBlur;
    CHECK(std::wcsstr(settings.inactiveReason(setting::depthOfField), L"Restart") != nullptr);
    CHECK(settings.inactiveReason(setting::ambientOcclusion) == nullptr);
    // The finishing pass draws the other image effects, the surface detail and the wounds.
    settings.faulted = capFinish | capWoundDraw;
    for (int row : {setting::edgeSmoothing, setting::playerGhost, setting::conditionEffects, setting::heldDetail,
                    setting::armourDetail, setting::objectDetail, setting::woundMarks, setting::woundDebug,
                    setting::diagnosticsKey})
        CHECK(std::wcsstr(settings.inactiveReason(row), L"Restart") != nullptr);
    for (int row : {setting::ambientOcclusion, setting::depthOfField, setting::lightSmoothing, setting::hitReaction})
        CHECK(settings.inactiveReason(row) == nullptr);
    // What every screen effect needs still greys them all, but not Smooth light: that is a shader-source hook
    // of its own, with neither frame copies nor the effects' OpenGL entry points under it.
    settings.faulted = capViewEffects;
    for (int row : {setting::ambientOcclusion, setting::depthOfField, setting::edgeSmoothing, setting::heldDetail})
        CHECK(std::wcsstr(settings.inactiveReason(row), L"Restart") != nullptr);
    CHECK(settings.inactiveReason(setting::lightSmoothing) == nullptr);
    CHECK(rowCapability(setting::lightSmoothing) == capLightSmoothing);
    settings.faulted = capLightSmoothing; // its own hook did not take
    CHECK(std::wcsstr(settings.inactiveReason(setting::lightSmoothing), L"Restart") != nullptr);
    for (int row : {setting::ambientOcclusion, setting::depthOfField, setting::edgeSmoothing, setting::heldDetail})
        CHECK(settings.inactiveReason(row) == nullptr);
    settings.faulted = 0;
    settings.unavailable = capLightSmoothing; // the game build has no effects hook to put it in from
    CHECK(std::wcsstr(settings.inactiveReason(setting::lightSmoothing), L"game version") != nullptr);
    settings.unavailable = 0;
    // Draw distance and Object lights ride a hook the mod cannot start without: nothing takes them away.
    CHECK(rowCapability(setting::drawDistance) == 0 && rowCapability(setting::objectLights) == 0);
    // The Guard button is Hold RMB's guard on a controller: like Parry direction it needs that Block.
    settings = ModSettings{};
    CHECK(std::wcscmp(settings.inactiveReason(setting::padGuard), L"Needs Block set to Hold RMB.") == 0);
    CHECK(settings.inactiveReason(setting::padKick) == nullptr);
    settings.step(setting::fpDefense, 1);
    CHECK(settings.inactiveReason(setting::padGuard) == nullptr);
    settings.faulted = capManualDefense; // a fault still outranks the dependency
    CHECK(std::wcsstr(settings.inactiveReason(setting::padGuard), L"Restart") != nullptr);
    return true;
}

// The native elements one row takes (native_settings.cpp row and captureRowWidget).
int row_elements(int row) {
    const auto& info = panel::rowInfo(row);
    if (info.kind == panel::RowInfo::keyList) return 2; // label, key
    if (info.checkbox()) return 1;
    return info.range.count ? 3 : 2; // label, slider, value; or label, button
}

bool sections_show_every_setting_and_fit_the_form() {
    using namespace panel;
    std::set<int> listed;
    std::wstring category;
    int elements = 0;
    const auto fits = [&] {
        // The game's 44 hidden Controls elements, a full list beside the details (14 lines, and two more), the
        // details and five help lines, inside what the builder writes before it stops adding lines (160 less 4).
        return 44 + 16 + elements + 5 <= 156;
    };
    for (int k = 0; k < ownSectionTotal; ++k) {
        const OwnSection& section = ownSections[k];
        CHECK(valid_ui_text(section.category) && valid_ui_text(section.title));
        CHECK(section.count > 0 && section.count <= ownSectionRows);
        if (category != section.category) {
            CHECK(fits());
            category = section.category;
            elements = 0;
        }
        ++elements; // the section's title
        for (int r = 0; r < section.count; ++r) {
            const int row = section.rows[r];
            if (row <= subHeader) {
                CHECK(subHeader - row < int(std::size(ownHeaders)));
                ++elements;
                continue;
            }
            CHECK(row >= 0 && row < count && rowInfo(row).editable());
            CHECK(listed.insert(row).second); // one place each
            if (!rowHidden(row)) elements += row_elements(row);
        }
        // The headset's sections are the last ones (a build without the headset code leaves them out).
        CHECK((std::wcscmp(section.category, L"VR") == 0) == (k >= ownSectionTotal - ownVrSections));
    }
    CHECK(fits());
    // "No config files to edit": every saved setting, the headset's included, has a row in exactly one section
    // (one place each, above), but for the second half of Finger grip (its row edits both). A hidden row
    // (rowHidden) may be listed or not: the page skips it either way.
    for (int row = 0; row < count; ++row) {
        const auto& info = rowInfo(row);
        if (!info.editable() || !info.key) continue;
        if (row == setting::fingerPosesOthers) {
            CHECK(rowCompanion(setting::fingerPoses) == row && !listed.count(row));
            continue;
        }
        if (!listed.count(row) && !rowHidden(row)) {
            std::fprintf(stderr, "    row %d ([%ls] %ls) is in no section\n", row, info.section, info.key);
            return false;
        }
    }
    // The rows this release added sit beside the rows they belong with.
    const auto sectionOf = [](int row) -> const wchar_t* {
        for (const OwnSection& section : ownSections)
            for (int r = 0; r < section.count; ++r)
                if (section.rows[r] == row) return section.title;
        return L"";
    };
    CHECK(!std::wcscmp(sectionOf(setting::flickCatchup), sectionOf(setting::sensitivity)));
    CHECK(!std::wcscmp(sectionOf(setting::attackSideKey), sectionOf(setting::fpSwingSelection)));
    CHECK(!std::wcscmp(sectionOf(setting::parryDeadZone), sectionOf(setting::parryDirection)));
    return true;
}

bool helmet_edges_row_is_hidden_until_it_works() {
    using namespace panel;
    CHECK(rowHidden(setting::helmetVisor) == !helmetShapeDecoded);
    CHECK(rowHidden(setting::parryDirection) == !parryAimEnabled);
    CHECK(rowHidden(setting::parryDeadZone) == !parryAimEnabled);
    for (int row = 0; row < count; ++row)
        if (row != setting::helmetVisor && row != setting::parryDirection && row != setting::parryDeadZone)
            CHECK(!rowHidden(row));
    CHECK(!rowHidden(-1) && !rowHidden(subHeader));
    // Still a saved row, so an ini that has the key loads and keeps it.
    const auto& info = rowInfo(setting::helmetVisor);
    CHECK(info.editable() && std::wcscmp(info.section, L"View") == 0 && std::wcscmp(info.key, L"HelmetView") == 0);
    if (rowHidden(setting::helmetVisor)) {
        // Defaults on its section leaves a value the player cannot see alone.
        SettingsDraft draft;
        ModSettings old;
        old.helmetVisor = true;
        old.fov = 100;
        draft.begin(old);
        const int rows[] = {setting::fov, setting::helmetVisor};
        draft.resetRows(rows, 2);
        CHECK(draft.value.fov == ModSettings{}.fov && draft.value.helmetVisor);
    }
    return true;
}

bool normalize_drops_duplicate_mod_bindings() {
    ModSettings settings;
    settings.rotateHeldKey = 'R';
    settings.kickKey = 'R';
    settings.jumpKey = 'F';
    settings.swapShoulderKey = 'F';
    settings.trackingKey = 'G';
    settings.normalize();
    CHECK(settings.rotateHeldKey == 'R');
    CHECK(settings.kickKey == 0);
    CHECK(settings.jumpKey == 'F');
    CHECK(settings.swapShoulderKey == 0);
    CHECK(settings.trackingKey == 'G');

    ModSettings swap;
    CHECK(swap.swapShoulderKey == 0);
    swap.swapShoulderKey = VK_F6; // F6-F11 belong to the mod
    swap.normalize();
    CHECK(swap.swapShoulderKey == 0);
    swap.swapShoulderKey = 'Q';
    swap.normalize();
    CHECK(swap.swapShoulderKey == 'Q');
    CHECK(panel::rowInfo(panel::setting::swapShoulderKey).kind == panel::RowInfo::keyList);
    return true;
}

bool unavailable_and_faulted_rows_say_why() {
    ModSettings settings;
    CHECK(settings.inactiveReason(panel::setting::farRooms) == nullptr);
    settings.unavailable = panel::capFarRooms | panel::capViewEffects;
    CHECK(std::wcsstr(settings.inactiveReason(panel::setting::farRooms), L"game version") != nullptr);
    CHECK(std::wcsstr(settings.inactiveReason(panel::setting::ambientOcclusion), L"game version") != nullptr);
    CHECK(settings.inactiveReason(panel::setting::fingerPoses) == nullptr);
    settings.faulted = panel::capViewEffects | panel::capFingers;
    // A fault outranks a missing feature: restarting is the thing to do.
    CHECK(std::wcsstr(settings.inactiveReason(panel::setting::depthOfField), L"Restart") != nullptr);
    CHECK(std::wcsstr(settings.inactiveReason(panel::setting::fingerPosesOthers), L"Restart") != nullptr);
    CHECK(settings.inactiveReason(panel::setting::fov) == nullptr);
    // Runtime status, not a saved value: it never makes two settings differ.
    CHECK(settings == ModSettings{});
    for (int row = 0; row < count; ++row)
        if (panel::rowCapability(row)) CHECK(panel::rowInfo(row).editable());
    panel::SettingsDraft draft;
    draft.begin(ModSettings{});
    CHECK(draft.refreshStatus(settings));
    CHECK(draft.value.faulted == settings.faulted && draft.value.unavailable == settings.unavailable);
    CHECK(!draft.refreshStatus(settings));
    return true;
}

bool look_follow_row_is_a_saved_switch() {
    ModSettings settings;
    CHECK(settings.tpLookFollow);
    const auto& info = panel::rowInfo(panel::setting::tpLookFollow);
    CHECK(info.checkbox() && info.key != nullptr);
    CHECK(settings.step(panel::setting::tpLookFollow, 1));
    CHECK(!settings.tpLookFollow);
    return true;
}

bool knockdown_view_row_steps_and_saves() {
    ModSettings settings;
    CHECK(settings.fpKnockdown == 1);
    CHECK(settings.step(panel::setting::fpKnockdown, 1));
    CHECK(settings.fpKnockdown == 0);
    const auto& info = panel::rowInfo(panel::setting::fpKnockdown);
    CHECK(info.fromText(L"first") == 0 && info.fromText(L"Third") == 1 && info.fromText(L"x") == panel::badText);
    settings.fpKnockdown = 3;
    settings.normalize();
    CHECK(settings.fpKnockdown == 1);
    return true;
}

bool kick_style_row_steps_and_saves() {
    ModSettings settings;
    CHECK(settings.kickStyle == 0);
    CHECK(settings.step(panel::setting::kickStyle, 1));
    CHECK(settings.kickStyle == 1);
    const auto& info = panel::rowInfo(panel::setting::kickStyle);
    CHECK(info.key != nullptr && info.fromText(L"Animated") == 1 && info.fromText(L"classic") == 0 && info.fromText(L"x") == panel::badText);
    CHECK(panel::rowCapability(panel::setting::kickStyle) == (panel::capAnimatedKick | panel::capKick));
    settings.kickStyle = 7;
    settings.normalize();
    CHECK(settings.kickStyle == 0);
    return true;
}

bool controller_rows_step_save_and_drop_duplicates() {
    ModSettings settings;
    CHECK(settings.padKick == fp::padNone && settings.padJump == fp::padNone); // every button starts unbound
    CHECK(settings.padGuard == fp::padNone && settings.padShoulder == fp::padNone);
    CHECK(settings.step(panel::setting::padGuard, -1));
    CHECK(settings.padGuard == fp::padRight); // backwards from None wraps to the last button
    CHECK(settings.step(panel::setting::padGuard, 1));
    CHECK(settings.padGuard == fp::padNone);
    const auto& info = panel::rowInfo(panel::setting::padGuard);
    CHECK(info.kind == panel::RowInfo::choice && !wcscmp(info.section, L"Controller") && !wcscmp(info.key, L"Guard"));
    CHECK(info.fromText(L"LT") == fp::padLT && info.fromText(L"rs") == fp::padRS && info.fromText(L"x") == fp::padX);
    CHECK(info.fromText(L"lt2") == panel::badText && info.fromText(L"") == panel::badText);
    CHECK(info.fromText(info.toText(fp::padStart)) == fp::padStart);
    settings.padGuard = fp::padLB;
    settings.padShoulder = fp::padLB; // the later duplicate is unbound
    settings.padJump = 99;            // out of range
    settings.normalize();
    CHECK(settings.padGuard == fp::padLB && settings.padShoulder == fp::padNone && settings.padJump == fp::padNone);
    settings.padKick = fp::padRight; // above the other choices' 0..2 is still a button
    settings.normalize();
    CHECK(settings.padKick == fp::padRight);
    return true;
}

bool settings_file_candidates_follow_portable_mode() {
    // A portable copy: only the file beside it, which safe start then backs up and resets.
    { // the form the file functions take at any length: unchanged while a file name still fits in MAX_PATH
        const std::wstring ordinary = L"E:\\Games\\ExCamera\\";
        CHECK(fp::longPathForm(ordinary) == ordinary);
        const std::wstring fits = L"E:\\" + std::wstring(215, L'a') + L"\\"; // 219 + 40 < 260
        CHECK(fits.size() == 219 && fp::longPathForm(fits) == fits);
        const std::wstring deep = L"E:\\" + std::wstring(300, L'a') + L"\\";
        CHECK(fp::longPathForm(deep) == L"\\\\?\\" + deep);
        CHECK(fp::longPathForm(fp::longPathForm(deep)) == fp::longPathForm(deep)); // already in that form
        const std::wstring share = L"\\\\server\\share\\" + std::wstring(300, L'a') + L"\\";
        CHECK(fp::longPathForm(share) == L"\\\\?\\UNC\\server\\share\\" + std::wstring(300, L'a') + L"\\");
        CHECK(fp::longPathForm(L"E:/" + std::wstring(300, L'a') + L"/") == L"\\\\?\\" + deep); // backslashes only
        const std::wstring edge = L"E:\\" + std::wstring(216, L'a') + L"\\"; // 220 + 40 = 260: no longer fits
        CHECK(fp::longPathForm(edge) == L"\\\\?\\" + edge);
        // The launcher's injected DLL path: room for the file name only, so a full path of 259 (260 with its
        // terminator, MAX_PATH) stays as it is.
        const std::wstring launcher = L"E:\\" + std::wstring(233, L'a') + L"\\"; // 237 + 22 = 259
        CHECK(fp::longPathForm(launcher, 22) == launcher && fp::longPathForm(launcher + L"a", 22) != launcher + L"a");
        // The exe's own path (room 0): unchanged below MAX_PATH.
        const std::wstring exe = L"E:\\" + std::wstring(255, L'a'); // 258
        CHECK(fp::longPathForm(exe, 0) == exe && fp::longPathForm(exe + L"aa", 0) == L"\\\\?\\" + exe + L"aa");
        // A path Windows reports with the prefix compares with the one built without it.
        CHECK(fp::withoutLongPathPrefix(fp::longPathForm(deep)) == deep);
        CHECK(fp::withoutLongPathPrefix(fp::longPathForm(share)) == share);
        CHECK(fp::withoutLongPathPrefix(ordinary) == ordinary);
        CHECK(fp::withoutLongPathPrefix(L"\\\\.\\pipe\\x") == L"\\\\.\\pipe\\x");
    }
    const auto portable = fp::settingsCandidates(L"E:\\test\\", true, L"C:\\Docs", L"C:\\Users\\p\\Documents");
    CHECK(portable.paths[0] == L"E:\\test\\first-person.ini");
    CHECK(portable.paths[1].empty() && portable.paths[2].empty() && portable.paths[3].empty());
    CHECK(portable.target() == L"E:\\test\\first-person.ini");
    // Otherwise Documents\ExCamera first, its USERPROFILE twin, then the ExaniMate files; the target is Documents.
    const auto user = fp::settingsCandidates(L"E:\\test\\", false, L"C:\\Docs", L"C:\\Users\\p\\Documents");
    CHECK(user.paths[0] == L"C:\\Docs\\ExCamera\\first-person.ini");
    CHECK(user.paths[1] == L"C:\\Users\\p\\Documents\\ExCamera\\first-person.ini");
    CHECK(user.paths[2] == L"C:\\Docs\\ExaniMate\\first-person.ini");
    CHECK(user.target() == user.paths[0]);
    const auto noDocs = fp::settingsCandidates(L"E:\\test\\", false, L"", L"C:\\Users\\p\\Documents");
    CHECK(noDocs.paths[0].empty() && noDocs.target() == noDocs.paths[1]);
    return true;
}

bool every_row_has_valid_presentation_labels_and_tips() {
    const ModSettings defaults;
    for (int row = 0; row < count; ++row) {
        CHECK(valid_ui_text(panel::settingLabel(row)));
        CHECK(valid_ui_text(short_label_probe::get(row)));
        CHECK(valid_ui_text(panel::settingTip(row)));
        const std::wstring rendered = panel::settingValue(defaults, row);
        CHECK(rendered.find(L"(null)") == std::wstring::npos);
    }
    return true;
}

// Every row a section lists shows its label in the widened Mod Settings pane (native_settings.cpp row): a
// tick box across the details column beside its box, every other row (a key, a slider, a choice) in the label
// column. None may be cut with "...".
bool key_row_labels_fit_the_label_column() {
    constexpr int details = panel::detailsWidth(panel::settingsWidthGain);
    constexpr size_t columns = panel::labelColumns(panel::rowLabelWidth(details)),
                     tickColumns = panel::labelColumns(details - 24);
    static_assert(columns == 19, "the widened pane's label column holds 19 characters");
    int keys = 0, labelled = 0;
    bool fit = true;
    for (const panel::OwnSection& section : panel::ownSections)
        for (int r = 0; r < section.count; ++r) {
            const int row = section.rows[r];
            if (row <= panel::subHeader || panel::rowHidden(row)) continue;
            const auto& info = panel::rowInfo(row);
            const bool tick = info.kind != panel::RowInfo::keyList && info.checkbox();
            if (info.kind == panel::RowInfo::keyList) ++keys;
            if (!tick) ++labelled;
            if (std::wcslen(panel::settingLabel(row)) > (tick ? tickColumns : columns)) {
                std::printf("    row %d label too long for its %s: %ls\n", row, tick ? "tick box" : "label column",
                            panel::settingLabel(row));
                fit = false;
            }
        }
    CHECK(fit);
    CHECK(keys >= 5 && labelled > keys);
    CHECK(!std::wcscmp(panel::settingLabel(panel::setting::rotateHeldKey), L"Turn item"));
    CHECK(!std::wcscmp(panel::settingLabel(panel::setting::trackingKey), L"Recenter"));
    return true;
}

// Each form's hosted tabs hear applied or cancelled once, then closed, however the form went; an Apply that
// closed its own form keeps its draft.
bool settings_form_endings_reach_the_hosted_tabs_once() {
    using panel::FormEnding;
    int events[2]{};
    FormEnding ending;
    CHECK(ending.close(events) == 1 && events[0] == FormEnding::closed); // no form yet: nothing but closed
    ending.begin(); // Esc, the game closing the form, F7: cancelled, then closed
    CHECK(ending.close(events) == 2 && events[0] == FormEnding::cancelled && events[1] == FormEnding::closed);
    ending.begin(); // Cancel or F8, then the form goes: no second cancel
    CHECK(ending.settle() && !ending.settle());
    CHECK(ending.close(events) == 1 && events[0] == FormEnding::closed);
    ending.begin(); // Apply, then the form goes
    CHECK(ending.settle());
    CHECK(ending.close(events) == 1 && events[0] == FormEnding::closed);
    CHECK(ending.close(events) == 1); // a second close owes no cancel

    using panel::NativeApply;
    CHECK(panel::nativeApplyResult(1, true) == NativeApply::accepted);
    CHECK(panel::nativeApplyResult(1, false) == NativeApply::refused); // the draft stays editable
    CHECK(panel::nativeApplyResult(0, false) == NativeApply::accepted); // Apply closed the form itself
    CHECK(panel::nativeApplyResult(-1, false) == NativeApply::unknown);
    CHECK(panel::nativeApplyResult(-1, true) == NativeApply::unknown);
    return true;
}

} // namespace

int main() {
    return run_tests({
        {"settings form endings reach the hosted tabs once", settings_form_endings_reach_the_hosted_tabs_once},
        {"defaults are already normalized", defaults_are_already_normalized},
        {"numbers step and clamp to their range", numbers_step_and_clamp_to_their_range},
        {"switches and choices step", switches_and_choices_step},
        {"normalize clamps and repairs values", normalize_clamps_and_repairs_values},
        {"normalize sanitizes invalid bindings", normalize_sanitizes_invalid_bindings},
        {"F6 cycle row steps, saves and normalizes", f6_cycle_row_steps_saves_and_normalizes},
        {"hit reaction row is a percent slider", hit_reaction_row_is_a_percent_slider},
        {"normalize drops duplicate mod bindings", normalize_drops_duplicate_mod_bindings},
        {"unavailable and faulted rows say why", unavailable_and_faulted_rows_say_why},
        {"look-follow row is a saved switch", look_follow_row_is_a_saved_switch},
        {"sprint widening row is a degree slider", sprint_widening_row_is_a_degree_slider},
        {"idle breathing row is a saved switch", idle_breathing_row_is_a_saved_switch},
        {"VR switch rows are listed, saved and say what overrides them", vr_switch_rows_are_listed_saved_and_say_what_overrides_them},
        {"diagnostics key row is a captured key", diagnostics_key_row_is_a_captured_key},
        {"parry direction row needs manual block", parry_direction_row_needs_manual_block},
        {"help wraps as the page does", help_wraps_as_the_page_does},
        {"every tip fits the help box", every_tip_fits_the_help_box},
        {"flick damping row is a percent slider", flick_damping_row_is_a_percent_slider},
        {"attack side key row is a captured key", attack_side_key_row_is_a_captured_key},
        {"parry drag size row is a slider that needs manual block", parry_drag_size_row_is_a_slider_that_needs_manual_block},
        {"Defaults restore everything a row edits", defaults_restore_everything_a_row_edits},
        {"rows without their feature are greyed out", rows_without_their_feature_are_greyed_out},
        {"sections show every setting and fit the form", sections_show_every_setting_and_fit_the_form},
        {"helmet edges row is hidden until it works", helmet_edges_row_is_hidden_until_it_works},
        {"knockdown view row steps and saves", knockdown_view_row_steps_and_saves},
        {"kick style row steps and saves", kick_style_row_steps_and_saves},
        {"controller rows step, save and drop duplicates", controller_rows_step_save_and_drop_duplicates},
        {"settings file candidates follow portable mode", settings_file_candidates_follow_portable_mode},
        {"every row has valid presentation labels and tips", every_row_has_valid_presentation_labels_and_tips},
        {"every listed row's label fits its column", key_row_labels_fit_the_label_column},
    });
}
