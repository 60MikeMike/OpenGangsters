#include "game/install_paths.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include "platform/vfs/vfs.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace goc::game {
namespace fs = std::filesystem;

namespace {
std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

fs::path utf8_path(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

// "C:\Games\Gangsters\" -> "C:\Games\Gangsters"; a drive root keeps its slash.
std::string_view drop_trailing_separators(std::string_view s) {
    while (s.size() > 3 && (s.back() == '\\' || s.back() == '/')) s.remove_suffix(1);
    return s;
}
}  // namespace

std::optional<fs::path> parse_installed_ini(std::string_view text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);
    while (!text.empty()) {
        const std::size_t eol = text.find('\n');
        std::string_view line = trim(text.substr(0, eol));
        text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
        if (line.empty() || line.front() == '#' || line.front() == ';' ||
            line.front() == '[')
            continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        if (!iequals(trim(line.substr(0, eq)), "GameRoot")) continue;
        std::string_view value = trim(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        value = drop_trailing_separators(value);
        if (value.empty()) return std::nullopt;
        return utf8_path(value);
    }
    return std::nullopt;
}

bool looks_like_gangsters(const fs::path& dir) {
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) return false;
    const platform::Vfs vfs(dir);
    return vfs.resolve("Graphics/game.pal") &&
           vfs.resolve("Graphics/Map Graphics/locations.tyl") &&
           vfs.resolve("Graphics/Map Graphics/locations.dat");
}

std::optional<fs::path> first_gangsters_dir(const std::vector<fs::path>& candidates) {
    for (const auto& c : candidates)
        if (looks_like_gangsters(c)) return c;
    return std::nullopt;
}

std::optional<fs::path> read_installed_marker(const fs::path& dir) {
    if (dir.empty()) return std::nullopt;
    std::ifstream f(dir / kInstalledIniName, std::ios::binary);
    if (!f) return std::nullopt;
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    return parse_installed_ini(text).value_or(fs::path{});
}

#ifdef _WIN32
fs::path exe_dir() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        if (buf.size() >= 32768) return {};
        buf.resize(buf.size() * 2);
    }
    return fs::path(buf).parent_path();
}

namespace {
std::optional<std::wstring> reg_string(HKEY root, const wchar_t* subkey, const wchar_t* value) {
    const DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_SUBKEY_WOW6432KEY;
    DWORD bytes = 0;
    if (RegGetValueW(root, subkey, value, flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t))
        return std::nullopt;
    std::wstring s(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subkey, value, flags, nullptr, s.data(), &bytes) != ERROR_SUCCESS)
        return std::nullopt;
    s.resize(bytes / sizeof(wchar_t));
    while (!s.empty() && s.back() == L'\0') s.pop_back();
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    if (s.empty()) return std::nullopt;
    return s;
}
}  // namespace

std::vector<fs::path> registry_game_dirs() {
    struct Source {
        const wchar_t* subkey;
        const wchar_t* value;
    };
    static constexpr Source kSources[] = {
        {L"SOFTWARE\\GOG.com\\GOGGANGSTERS", L"PATH"},
        {L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Gangsters_is1",
         L"InstallLocation"},
        {L"SOFTWARE\\Hothouse\\Gangsters", L"PATH"},
    };
    std::vector<fs::path> out;
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
        for (const auto& src : kSources)
            if (auto s = reg_string(root, src.subkey, src.value)) out.emplace_back(*s);
    return out;
}

fs::path user_data_dir() {
    PWSTR raw = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)) && raw)
        out = fs::path(raw) / L"OpenGangsters";
    CoTaskMemFree(raw);
    return out;
}
#else
fs::path exe_dir() {
    std::error_code ec;
    const fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path{} : p.parent_path();
}

std::vector<fs::path> registry_game_dirs() { return {}; }

fs::path user_data_dir() {
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
        return fs::path(xdg) / "OpenGangsters";
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::path(home) / ".local" / "share" / "OpenGangsters";
    return {};
}
#endif

void adopt_legacy_data_dir(const fs::path& data) {
    if (data.empty()) return;
    std::error_code ec;
    if (fs::exists(data, ec) || ec) return;
    const fs::path legacy = data.parent_path() / "OpenGOC";
    if (!fs::is_directory(legacy, ec) || ec) return;
    fs::rename(legacy, data, ec);
}

}  // namespace goc::game
