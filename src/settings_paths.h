#pragma once
// Where the launcher finds the player's first-person.ini, the same file the DLL uses (session.inl and state.inl
// userSettingsDir). A test copy with portable.txt beside it keeps its settings beside it. Otherwise the order is
// Documents\ExCamera, the same under USERPROFILE when Windows moved Documents, then the older ExaniMate folder.
// The first that exists is read; paths[0] (else [1]) is where the DLL keeps the file from now on.
#include <string>

namespace fp {
struct SettingsCandidates {
    std::wstring paths[4];
    const std::wstring& target() const { return paths[0].empty() ? paths[1] : paths[0]; }
};
// folder ends in a path separator; docs and fallbackDocs may be empty (unknown).
inline SettingsCandidates settingsCandidates(const std::wstring& folder, bool portable, const std::wstring& docs,
                                             const std::wstring& fallbackDocs) {
    if (portable) return {{folder + L"first-person.ini", L"", L"", L""}};
    return {{
        docs.empty() ? L"" : docs + L"\\ExCamera\\first-person.ini",
        fallbackDocs.empty() ? L"" : fallbackDocs + L"\\ExCamera\\first-person.ini",
        docs.empty() ? L"" : docs + L"\\ExaniMate\\first-person.ini",
        fallbackDocs.empty() ? L"" : fallbackDocs + L"\\ExaniMate\\first-person.ini",
    }};
}
// Windows paths can be this long (in characters, with the terminator), far past MAX_PATH (260).
inline constexpr size_t longPathChars = 32768;
// A folder (ending in a separator) in the form the Windows file functions take whatever its length. A folder
// short enough that `room` more characters of file name still fit in MAX_PATH is returned exactly as given, so
// nothing changes for an ordinary install. A longer one gets the \\?\ prefix (\\?\UNC\ for a share), which
// lifts the 260-character limit for a full path with backslashes only; one that already has it is left alone.
inline std::wstring longPathForm(const std::wstring& folder, size_t room = 40) {
    if (folder.size() + room < 260 || folder.rfind(L"\\\\?\\", 0) == 0 || folder.rfind(L"\\\\.\\", 0) == 0) return folder;
    std::wstring fixed = folder;
    for (wchar_t& c : fixed)
        if (c == L'/') c = L'\\';
    if (fixed.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + fixed.substr(2);
    return L"\\\\?\\" + fixed;
}
// The same path without the prefix longPathForm adds (\\?\C:\... is C:\..., \\?\UNC\server\... is
// \\server\...); anything else as it is. For comparing a path Windows reports with one built here.
inline std::wstring withoutLongPathPrefix(const std::wstring& path) {
    if (path.rfind(L"\\\\?\\UNC\\", 0) == 0) return L"\\\\" + path.substr(8);
    if (path.rfind(L"\\\\?\\", 0) == 0) return path.substr(4);
    return path;
}
} // namespace fp
