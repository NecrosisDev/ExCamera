#pragma once
// Pure TOML helpers for EMTK's two plugin settings files:
//   1. config.toml   ([[setting]] entries read/written by in-game emtk_framework.dll)
//   2. settings.toml ([[widget]] entries read/written by desktop emtk_launcher.exe)
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace fp::emtk {

struct Values {
    bool headTracking = false;
    int headTrackingPort = 4242;
    bool vrHeadset = false;
    bool startInThirdPerson = false;
    bool allowOtherHooks = false;

    bool operator==(const Values& o) const noexcept {
        return headTracking == o.headTracking && headTrackingPort == o.headTrackingPort &&
               vrHeadset == o.vrHeadset && startInThirdPerson == o.startInThirdPerson &&
               allowOtherHooks == o.allowOtherHooks;
    }
    bool operator!=(const Values& o) const noexcept { return !(*this == o); }
};

inline constexpr int clampPort(int64_t port) noexcept {
    return port < 1024 ? 1024 : (port > 65535 ? 65535 : static_cast<int>(port));
}

inline std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

inline std::string_view unquote(std::string_view s) noexcept {
    s = trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') return s.substr(1, s.size() - 2);
    return s;
}

inline bool parseBoolToken(std::string_view s, bool& out) noexcept {
    s = unquote(s);
    if (s == "true" || s == "1") { out = true; return true; }
    if (s == "false" || s == "0") { out = false; return true; }
    return false;
}

inline bool parseIntToken(std::string_view s, int64_t& out) noexcept {
    s = unquote(s);
    if (s.empty()) return false;
    bool neg = false;
    size_t i = 0;
    if (s[0] == '+' || s[0] == '-') {
        neg = s[0] == '-';
        i = 1;
    }
    if (i >= s.size()) return false;
    int64_t v = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
        if (v > 1000000) v = 1000000;
    }
    out = neg ? -v : v;
    return true;
}

inline bool applyBool(Values& v, std::string_view idOrLabel, bool b) noexcept {
    if (idOrLabel == "head_tracking" || idOrLabel == "Head Tracking (OpenTrack UDP)") {
        v.headTracking = b;
        return true;
    }
    if (idOrLabel == "vr_headset" || idOrLabel == "VR Headset (OpenXR)") {
        v.vrHeadset = b;
        return true;
    }
    if (idOrLabel == "start_in_third_person" || idOrLabel == "Start in Third Person") {
        v.startInThirdPerson = b;
        return true;
    }
    if (idOrLabel == "allow_other_hooks" || idOrLabel == "Allow Other Camera/Render Hooks") {
        v.allowOtherHooks = b;
        return true;
    }
    return false;
}

inline bool applyInt(Values& v, std::string_view idOrLabel, int64_t n) noexcept {
    if (idOrLabel == "head_tracking_port" || idOrLabel == "OpenTrack UDP Port") {
        v.headTrackingPort = clampPort(n);
        return true;
    }
    return applyBool(v, idOrLabel, n != 0);
}

inline bool applyText(Values& v, std::string_view idOrLabel, std::string_view raw) noexcept {
    bool b = false;
    if (parseBoolToken(raw, b) && applyBool(v, idOrLabel, b)) return true;
    int64_t n = 0;
    if (parseIntToken(raw, n) && applyInt(v, idOrLabel, n)) return true;
    return false;
}

// Parses [[setting]] blocks from config.toml and [[widget]] blocks from settings.toml.
inline bool parseToml(std::string_view text, Values& io) noexcept {
    bool any = false;
    enum class Block { none, setting, widget } block = Block::none;
    std::string_view currentKey{};
    std::string_view currentVal{};
    std::string_view currentDefault{};
    bool hasVal = false, hasDefault = false;

    auto flush = [&]() {
        if (currentKey.empty()) return;
        const std::string_view chosen = hasVal ? currentVal : (hasDefault ? currentDefault : std::string_view{});
        if (!chosen.empty() && applyText(io, currentKey, chosen)) any = true;
        currentKey = {};
        currentVal = {};
        currentDefault = {};
        hasVal = hasDefault = false;
    };

    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t end = text.find('\n', pos);
        std::string_view line = trim(end == std::string_view::npos ? text.substr(pos) : text.substr(pos, end - pos));
        pos = end == std::string_view::npos ? text.size() + 1 : end + 1;
        if (line.empty() || line.front() == '#') continue;
        if (line.front() == '[') {
            flush();
            if (line == "[[setting]]") block = Block::setting;
            else if (line == "[[widget]]") block = Block::widget;
            else block = Block::none;
            continue;
        }
        if (block == Block::none) continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view k = trim(line.substr(0, eq));
        std::string_view rhs = trim(line.substr(eq + 1));
        // Strip unquoted trailing comments.
        bool inQuotes = false;
        for (size_t i = 0; i < rhs.size(); ++i) {
            if (rhs[i] == '"' && (i == 0 || rhs[i - 1] != '\\')) inQuotes = !inQuotes;
            else if (!inQuotes && rhs[i] == '#') {
                rhs = trim(rhs.substr(0, i));
                break;
            }
        }
        if ((block == Block::setting && k == "id") || (block == Block::widget && k == "label"))
            currentKey = unquote(rhs);
        else if (k == "value") {
            currentVal = rhs;
            hasVal = true;
        } else if (k == "default") {
            currentDefault = rhs;
            hasDefault = true;
        }
    }
    flush();
    return any;
}

inline std::string renderConfigToml(std::string_view version, const Values& v, bool pluginEnabled = true) {
    auto tf = [](bool b) { return b ? "true" : "false"; };
    std::string s;
    s.reserve(1600);
    s += "[plugin]\n";
    s += "id = \"excamera\"\n";
    s += "name = \"ExCamera\"\n";
    s += "description = \"First-person and over-the-shoulder cameras with OpenTrack head tracking for Exanima. Press F6 to cycle views, F8 for in-game Mod Settings, or hold F7 to stop.\"\n";
    s += "version = \"";
    s.append(version.data(), version.size());
    s += "\"\n";
    s += "supported_versions = [\"0.9.5.2g\"]\n";
    s += "url = \"https://github.com/NecrosisDev/ExCamera\"\n";
    s += "enabled = ";
    s += tf(pluginEnabled);
    s += "\nexecutable = \"ExanimaFirstPerson.dll\"\n\n";
    s += "[plugin.author]\n";
    s += "name = \"NecrosisDev\"\n";
    s += "url = \"https://github.com/NecrosisDev/ExCamera\"\n\n";

    auto addBool = [&](const char* id, const char* name, const char* desc, bool def, bool val) {
        s += "[[setting]]\nid = \"";
        s += id;
        s += "\"\nname = \"";
        s += name;
        s += "\"\ndescription = \"";
        s += desc;
        s += "\"\ndefault = ";
        s += tf(def);
        s += "\nvalue = ";
        s += tf(val);
        s += "\n\n";
    };
    addBool("head_tracking", "Head Tracking (OpenTrack UDP)",
            "Receive head rotation over localhost UDP (OpenTrack).", false, v.headTracking);
    s += "[[setting]]\nid = \"head_tracking_port\"\nname = \"OpenTrack UDP Port\"\n";
    s += "description = \"Localhost UDP port for OpenTrack head-tracking packets (1024-65535).\"\n";
    s += "default = 4242\nvalue = ";
    s += std::to_string(clampPort(v.headTrackingPort));
    s += "\n\n";
    addBool("start_in_third_person", "Start in Third Person",
            "Start sessions in over-the-shoulder third-person view instead of first-person (F6 still cycles views).",
            false, v.startInThirdPerson);
    addBool("allow_other_hooks", "Allow Other Camera/Render Hooks",
            "Allow ExCamera to chain alongside other native mods or overlays that hook Exanima functions.",
            false, v.allowOtherHooks);
    return s;
}

inline std::string renderLauncherSettingsToml(const Values& v) {
    auto tf = [](bool b) { return b ? "true" : "false"; };
    std::string s;
    s.reserve(1400);
    s += "# ExCamera launcher settings (synced with config.toml and Documents\\ExCamera\\first-person.ini).\n";
    s += "# Detailed FOV, camera, combat, and visual options live in-game under F8 / Settings > ExCamera.\n\n";
    auto addCheck = [&](const char* label, const char* about, bool val) {
        s += "[[widget]]\nkind = \"checkbox\"\nlabel = \"";
        s += label;
        s += "\"\nabout = \"";
        s += about;
        s += "\"\nvalue = ";
        s += tf(val);
        s += "\n\n";
    };
    addCheck("Head Tracking (OpenTrack UDP)",
             "Receive head rotation over localhost UDP from OpenTrack.",
             v.headTracking);
    s += "[[widget]]\nkind = \"text_input\"\nlabel = \"OpenTrack UDP Port\"\n";
    s += "about = \"Localhost UDP port for OpenTrack packets (default 4242, range 1024-65535).\"\n";
    s += "value = \"";
    s += std::to_string(clampPort(v.headTrackingPort));
    s += "\"\n\n";
    addCheck("Start in Third Person",
             "Start each session in over-the-shoulder third-person view instead of first-person (press F6 in-game to cycle views).",
             v.startInThirdPerson);
    addCheck("Allow Other Camera/Render Hooks",
             "Allow ExCamera to run on top of other native mods or overlays that hook Exanima functions.",
             v.allowOtherHooks);
    return s;
}

} // namespace fp::emtk
