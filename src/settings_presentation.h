#pragma once
#include "settings_model.h"
#include <algorithm>
#include <vector>
namespace panel {
std::wstring settingValue(const ModSettings& settings,int id);
// The symbol that the keyboard layout prints for a symbol key, or 0. The mod sets it (native_settings.cpp);
// without it a key row shows the US name. This file stays free of the keyboard API.
inline wchar_t (*keySymbol)(int key) = nullptr;
const wchar_t* settingLabel(int id);
const wchar_t* settingTip(int id);
// The text under the details for a row that is not greyed out: the tip, or a status that replaces it.
const wchar_t* settingHelp(const ModSettings& settings, int id);

// The Mod Settings page's details column (native_settings.cpp hostedRows): the list takes one quarter of the
// pane, the details the rest. gain is what the form was widened by: settingsWidthGain, or 0 when the game's
// frames did not read as the game builds them and the form kept its own width.
inline constexpr int settingsWidthGain = 100;
constexpr int categoryWidth(int gain) { return (std::max)(92, (354 + gain) / 4 - 4); }
constexpr int detailsX(int gain) { return 16 + categoryWidth(gain) + 8; }
constexpr int detailsWidth(int gain) { return 370 + gain - detailsX(gain); }
// A labelled row (a key, a slider, a choice) gives its label one quarter of the details column, at about 7 units a
// character of the native font: 19 characters in the widened pane, 14 in the narrow one. A longer label is cut
// with "..." (native_settings.cpp fitLabel), so the key rows' labels are held to the widened budget by a test.
constexpr int rowLabelWidth(int columnWidth) { return columnWidth * 2 / 5; }
constexpr size_t labelColumns(int width) { return size_t(width / 7 > 4 ? width / 7 : 4); }
// The help under the details (a row's tip, why it is greyed out, a refused key) wraps at words, about 7 units
// a character: three lines in the widened pane (48 characters each), five in the narrow one (36).
constexpr size_t helpColumns(int width) { return size_t(width / 7 > 8 ? width / 7 : 8); }
constexpr size_t helpLineLimit(int gain) { return gain > 0 ? 3 : 5; }
struct WrappedHelp {
    std::vector<std::wstring> lines;
    bool cut = false; // the text did not fit: the last line ends in "..."
};
WrappedHelp wrapHelp(const std::wstring& text, size_t columns, size_t lineLimit);
} // namespace panel
