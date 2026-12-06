// EMTK launcher (settings.toml) and in-game framework (config.toml + setting_changed_* exports) bridge.
// Included in first_person.cpp after settings.inl. Only the session worker thread touches disk.
#include "../emtk_settings.h"

static std::atomic<bool> emtkInstallDetected{false};
static std::atomic<bool> emtkStartInTp{false};
static std::atomic<bool> emtkAllowOtherHooks{false};
static std::atomic<uint64_t> emtkDirtyRevision{0};
static uint64_t emtkSavedRevision = 0;
static fp::emtk::Values emtkLastSynced{};

static bool emtkReadTextFile(const std::wstring& path, std::string& out, uint64_t* modifiedTime = nullptr) {
    out.clear();
    if (modifiedTime) *modifiedTime = 0;
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    FILETIME ft{};
    if (modifiedTime && GetFileTime(h, nullptr, nullptr, &ft))
        *modifiedTime = (uint64_t(ft.dwHighDateTime) << 32) | uint64_t(ft.dwLowDateTime);
    LARGE_INTEGER sz{};
    bool ok = false;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart >= 0 && sz.QuadPart <= 262144) {
        out.resize(static_cast<size_t>(sz.QuadPart));
        DWORD got = 0;
        ok = out.empty() || (ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size());
    }
    CloseHandle(h);
    return ok;
}

static uint64_t emtkFileWriteTime(const wchar_t* path) {
    if (!path || !path[0]) return 0;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &info)) return 0;
    return (uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32) | uint64_t(info.ftLastWriteTime.dwLowDateTime);
}

static bool emtkWriteTextAtomic(const std::wstring& path, const std::string& content) {
    std::string existing;
    if (emtkReadTextFile(path, existing) && existing == content) return true;
    const std::wstring tmp = path + L".tmp";
    const HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = content.empty() ||
                    (WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr) &&
                     written == content.size());
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

static fp::emtk::Values emtkSnapshotLive() {
    fp::emtk::Values v{};
    {
        SettingsGuard guard;
        const auto s = readLiveSettings();
        v.headTracking = s.tracking;
        v.vrHeadset = s.vrHeadset != 0;
    }
    v.headTrackingPort = fp::emtk::clampPort(int64_t(trackingReceiver.listenPort()));
    v.startInThirdPerson = emtkStartInTp.load(std::memory_order_relaxed);
    v.allowOtherHooks = emtkAllowOtherHooks.load(std::memory_order_relaxed);
    return v;
}

static void emtkApplyLive(const fp::emtk::Values& v, bool atStartup) {
    trackingReceiver.setPort(static_cast<unsigned>(fp::emtk::clampPort(v.headTrackingPort)));
    emtkStartInTp.store(v.startInThirdPerson, std::memory_order_relaxed);
    emtkAllowOtherHooks.store(v.allowOtherHooks, std::memory_order_relaxed);
    otherHooks = v.allowOtherHooks ? fp::OtherHooks::allow : fp::OtherHooks::ask;
    if (v.allowOtherHooks) InterlockedExchange(&playerApproved, 1);
    if (atStartup && v.startInThirdPerson) viewMode.store(1, std::memory_order_relaxed);
    else if (!atStartup && viewMode.load(std::memory_order_relaxed) < 2)
        viewMode.store(v.startInThirdPerson ? 1 : 0, std::memory_order_relaxed);
    {
        SettingsGuard guard;
        const auto was = readLiveSettings();
        auto next = was;
        next.tracking = v.headTracking;
        next.vrHeadset = v.vrHeadset ? 1 : 0;
        commitSettings(next, was);
    }
}

static bool emtkConfigEnabledFlag(const std::string& configText) {
    size_t pos = configText.find("enabled =");
    if (pos == std::string::npos) return true;
    const size_t eol = configText.find('\n', pos);
    const std::string_view rhs = fp::emtk::trim(
        std::string_view(configText).substr(pos + 9, eol == std::string::npos ? std::string_view::npos : eol - (pos + 9)));
    return rhs != "false";
}

// Worker thread only: called once in runSession right after loadSettings(settingsPath).
static void emtkBridgeStartup(const std::wstring& ownFolder) {
    if (ownFolder.empty()) return;
    if (settingsPath[0]) {
        const int port = int(GetPrivateProfileIntW(L"Tracking", L"Port", int(fp::trackingPort), settingsPath));
        trackingReceiver.setPort(static_cast<unsigned>(fp::emtk::clampPort(port)));
        const bool startTp = GetPrivateProfileIntW(L"Camera", L"StartInThirdPerson", 0, settingsPath) != 0;
        emtkStartInTp.store(startTp, std::memory_order_relaxed);
        if (startTp) viewMode.store(1, std::memory_order_relaxed);
    }
    emtkAllowOtherHooks.store(otherHooks == fp::OtherHooks::allow, std::memory_order_relaxed);

    const std::wstring cfgPath = ownFolder + L"config.toml";
    const std::wstring setPath = ownFolder + L"settings.toml";
    std::string cfgText, setText;
    uint64_t cfgTime = 0, setTime = 0;
    const bool hasCfg = emtkReadTextFile(cfgPath, cfgText, &cfgTime);
    const bool hasSet = emtkReadTextFile(setPath, setText, &setTime);
    if (!hasCfg && !hasSet) return;
    emtkInstallDetected.store(true, std::memory_order_relaxed);

    const uint64_t iniTime = emtkFileWriteTime(settingsPath);
    fp::emtk::Values current = emtkSnapshotLive();
    fp::emtk::Values chosen = current;
    bool overridden = false;
    if (hasSet && setTime >= cfgTime && setTime > iniTime) {
        overridden = fp::emtk::parseToml(setText, chosen);
    } else if (hasCfg && cfgTime > iniTime) {
        overridden = fp::emtk::parseToml(cfgText, chosen);
    }
    if (overridden && chosen != current) {
        emtkApplyLive(chosen, true);
        emtkDirtyRevision.fetch_add(1, std::memory_order_relaxed);
    }
    const fp::emtk::Values finalVals = emtkSnapshotLive();
    const bool pluginEnabled = hasCfg ? emtkConfigEnabledFlag(cfgText) : true;
    emtkWriteTextAtomic(cfgPath, fp::emtk::renderConfigToml(FP_BUILD, finalVals, pluginEnabled));
    emtkWriteTextAtomic(setPath, fp::emtk::renderLauncherSettingsToml(finalVals));
    emtkLastSynced = finalVals;
}

// Worker thread only: syncs EMTK files and ini-only keys when edited in-game via EMTK or F8.
static void emtkBridgePulse(const std::wstring& ownFolder) {
    if (!emtkInstallDetected.load(std::memory_order_relaxed) || ownFolder.empty()) return;
    const uint64_t rev = emtkDirtyRevision.load(std::memory_order_acquire);
    const fp::emtk::Values now = emtkSnapshotLive();
    if (rev == emtkSavedRevision && now == emtkLastSynced) return;
    if (settingsPath[0]) {
        wchar_t portBuf[16]{};
        swprintf_s(portBuf, L"%d", fp::emtk::clampPort(now.headTrackingPort));
        saveSetting(L"Tracking", L"Port", portBuf);
        saveSetting(L"Camera", L"StartInThirdPerson", now.startInThirdPerson ? L"1" : L"0");
        saveSetting(L"Compat", L"OtherHooks", now.allowOtherHooks ? L"allow" : L"ask");
    }
    const std::wstring cfgPath = ownFolder + L"config.toml";
    const std::wstring setPath = ownFolder + L"settings.toml";
    std::string cfgText;
    const bool enabled = emtkReadTextFile(cfgPath, cfgText) ? emtkConfigEnabledFlag(cfgText) : true;
    emtkWriteTextAtomic(cfgPath, fp::emtk::renderConfigToml(FP_BUILD, now, enabled));
    emtkWriteTextAtomic(setPath, fp::emtk::renderLauncherSettingsToml(now));
    emtkLastSynced = now;
    emtkSavedRevision = rev;
}

extern "C" __declspec(dllexport) void setting_changed_bool(const char* key, bool value) {
    if (!key) return;
    fp::emtk::Values v = emtkSnapshotLive();
    if (!fp::emtk::applyBool(v, key, value)) return;
    emtkApplyLive(v, false);
    emtkDirtyRevision.fetch_add(1, std::memory_order_release);
}

extern "C" __declspec(dllexport) void setting_changed_int(const char* key, int64_t value) {
    if (!key) return;
    fp::emtk::Values v = emtkSnapshotLive();
    if (!fp::emtk::applyInt(v, key, value)) return;
    emtkApplyLive(v, false);
    emtkDirtyRevision.fetch_add(1, std::memory_order_release);
}

extern "C" __declspec(dllexport) void setting_changed_float(const char* key, double value) {
    if (!key || !std::isfinite(value)) return;
    setting_changed_int(key, static_cast<int64_t>(std::llround(value)));
}

extern "C" __declspec(dllexport) void setting_changed_string(const char* key, const char* value) {
    if (!key || !value) return;
    fp::emtk::Values v = emtkSnapshotLive();
    if (!fp::emtk::applyText(v, key, value)) return;
    emtkApplyLive(v, false);
    emtkDirtyRevision.fetch_add(1, std::memory_order_release);
}

extern "C" __declspec(dllexport) bool read_setting_bool(const char* key) {
    if (!key) return false;
    const auto v = emtkSnapshotLive();
    const std::string_view k(key);
    if (k == "head_tracking") return v.headTracking;
    if (k == "vr_headset") return v.vrHeadset;
    if (k == "start_in_third_person") return v.startInThirdPerson;
    if (k == "allow_other_hooks") return v.allowOtherHooks;
    return false;
}

extern "C" __declspec(dllexport) int64_t read_setting_int(const char* key) {
    if (!key) return 0;
    const auto v = emtkSnapshotLive();
    if (std::string_view(key) == "head_tracking_port") return v.headTrackingPort;
    return read_setting_bool(key) ? 1 : 0;
}
