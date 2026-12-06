// The two slow motion rows of Mod Settings: the key and the "on a kill" switch.
#include "settings_model.h"
#include "settings_presentation.h"
#include "settings_draft.h"
#include "settings_sections.h"

#include <cwchar>

#include "../test_support.hpp"

namespace {

using panel::ModSettings;
namespace setting = panel::setting;

bool both_rows_are_off_by_default() {
    const ModSettings settings;
    CHECK(settings.slowMotionKey == 0);     // no key until the player binds one
    CHECK(settings.slowMotionOnKill == false);
    CHECK(panel::settingValue(settings, setting::slowMotionKey) == L"None");
    return true;
}

bool key_row_is_a_captured_key() {
    ModSettings settings;
    const auto& info = panel::rowInfo(setting::slowMotionKey);
    CHECK(info.kind == panel::RowInfo::keyList && info.fromText);
    CHECK(std::wcscmp(info.section, L"Input") == 0 && std::wcscmp(info.key, L"SlowMotionKey") == 0);
    CHECK(!settings.step(setting::slowMotionKey, 1)); // bound by capture, never stepped
    panel::SettingsDraft draft;
    draft.begin(ModSettings{});
    CHECK(draft.capture(setting::slowMotionKey, 'T') && draft.value.slowMotionKey == 'T');
    CHECK(!draft.capture(setting::slowMotionKey, VK_F7) && draft.value.slowMotionKey == 'T'); // F6-F11 are the mod's
    CHECK(draft.capture(setting::slowMotionKey, 0) && draft.value.slowMotionKey == 0);        // Delete clears it
    // An ini can hold anything: a fixed key is dropped, and a key that another action has stays with that action.
    settings.slowMotionKey = VK_F9;
    settings.normalize();
    CHECK(settings.slowMotionKey == 0);
    settings.kickKey = 'K';
    settings.slowMotionKey = 'K';
    settings.normalize();
    CHECK(settings.kickKey == 'K' && settings.slowMotionKey == 0);
    settings.slowMotionKey = 'T';
    settings.normalize();
    CHECK(settings.slowMotionKey == 'T');
    return true;
}

bool kill_row_is_a_saved_switch() {
    ModSettings settings;
    const auto& info = panel::rowInfo(setting::slowMotionOnKill);
    CHECK(info.kind == panel::RowInfo::toggle && info.flag == &ModSettings::slowMotionOnKill);
    CHECK(std::wcscmp(info.section, L"Input") == 0 && std::wcscmp(info.key, L"SlowMotionOnKill") == 0);
    CHECK(settings.step(setting::slowMotionOnKill, 1) && settings.slowMotionOnKill);
    CHECK(!(settings == ModSettings{})); // the row is part of what Apply and Defaults compare
    CHECK(settings.step(setting::slowMotionOnKill, 1) && !settings.slowMotionOnKill);
    return true;
}

bool rows_are_listed_once_and_grey_out_without_the_hooks() {
    int listed[2] = {};
    for (int k = 0; k < panel::ownSectionTotal; ++k)
        for (int r = 0; r < panel::ownSections[k].count; ++r) {
            if (panel::ownSections[k].rows[r] == setting::slowMotionKey) ++listed[0];
            if (panel::ownSections[k].rows[r] == setting::slowMotionOnKill) ++listed[1];
        }
    CHECK(listed[0] == 1 && listed[1] == 1);
    CHECK(panel::rowCapability(setting::slowMotionKey) == panel::capSlowMotion);
    CHECK(panel::rowCapability(setting::slowMotionOnKill) == panel::capSlowMotion);
    ModSettings settings;
    CHECK(settings.inactiveReason(setting::slowMotionKey) == nullptr);
    settings.unavailable = panel::capSlowMotion; // a game build without the two hooks
    CHECK(settings.inactiveReason(setting::slowMotionKey) != nullptr);
    CHECK(settings.inactiveReason(setting::slowMotionOnKill) != nullptr);
    CHECK(settings.inactiveReason(setting::kickKey) == nullptr);
    return true;
}

// A bound key shows its name, never a number: the owner bound "/" and the row said "key 191".
bool every_keyboard_key_has_a_real_name() {
    CHECK(fp::heldKeyName(0xbf) == L"/" && fp::heldKeyName(0xdc) == L"\\" && fp::heldKeyName(0xba) == L";");
    CHECK(fp::heldKeyName(0x6f) == L"Num /" && fp::heldKeyName(0x60) == L"Num 0" && fp::heldKeyName(0x69) == L"Num 9");
    CHECK(fp::heldKeyName(0xa1) == L"Right Shift" && fp::heldKeyName(0x91) == L"Scroll Lock");
    CHECK(fp::heldKeyName('T') == L"T" && fp::heldKeyName(VK_F7) == L"F7"); // the names from before stay
    // Each key of a full keyboard: mouse buttons, control keys, digits, letters, the number pad, the
    // function keys, the left and right modifiers and the symbol keys.
    static const int ranges[][2] = {{0x01, 0x02}, {0x04, 0x06}, {0x08, 0x09}, {0x0c, 0x0d}, {0x10, 0x14}, {0x1b, 0x1b},
                                    {0x20, 0x28}, {0x2c, 0x2e}, {0x30, 0x39}, {0x41, 0x5d}, {0x60, 0x6b}, {0x6d, 0x87},
                                    {0x90, 0x91}, {0xa0, 0xa5}, {0xba, 0xc0}, {0xdb, 0xde}, {0xe2, 0xe2}};
    int numbered = 0;
    for (const auto& range : ranges)
        for (int key = range[0]; key <= range[1]; ++key) {
            const std::wstring name = fp::heldKeyName(key);
            if (name.empty() || name.rfind(L"key ", 0) == 0) ++numbered;
        }
    CHECK(numbered == 0);
    // The Settings row: the table's name, or the symbol of the player's keyboard layout when the mod
    // gives a source for it. Never "key 191".
    ModSettings settings;
    settings.slowMotionKey = 0xbf;
    CHECK(panel::settingValue(settings, setting::slowMotionKey) == L"/");
    panel::keySymbol = [](int key) -> wchar_t { return key == 0xbf ? L'-' : key == 0xba ? L' ' : L'?'; }; // a layout
    CHECK(panel::settingValue(settings, setting::slowMotionKey) == L"-"); // this layout prints "-" there
    settings.slowMotionKey = 0xba;
    CHECK(panel::settingValue(settings, setting::slowMotionKey) == L";"); // no symbol from the layout: the table
    settings.slowMotionKey = 0x6f;
    CHECK(panel::settingValue(settings, setting::slowMotionKey) == L"Num /"); // not a symbol key: never asked
    settings.slowMotionKey = 'T';
    CHECK(panel::settingValue(settings, setting::slowMotionKey) == L"T");
    panel::keySymbol = nullptr;
    return true;
}

} // namespace

int main() {
    return run_tests({
        {"both rows are off by default", both_rows_are_off_by_default},
        {"key row is a captured key", key_row_is_a_captured_key},
        {"kill row is a saved switch", kill_row_is_a_saved_switch},
        {"rows are listed once and grey out without the hooks", rows_are_listed_once_and_grey_out_without_the_hooks},
        {"every keyboard key has a real name", every_keyboard_key_has_a_real_name},
    });
}
