#include "game/settings.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace goc::game {

namespace {
std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
}  // namespace

Settings::Settings(std::filesystem::path path) : path_(std::move(path)) {
    std::ifstream f(path_);
    if (!f) return;
    loaded_ = true;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        if (key.empty()) continue;
        put(key, trim(line.substr(eq + 1)));
    }
}

const std::string* Settings::find(const std::string& key) const {
    for (const auto& [k, v] : kv_)
        if (k == key) return &v;
    return nullptr;
}

void Settings::put(const std::string& key, std::string value) {
    for (auto& [k, v] : kv_)
        if (k == key) {
            v = std::move(value);
            return;
        }
    kv_.emplace_back(key, std::move(value));
}

int Settings::get_int(const std::string& key, int def) const {
    const std::string* v = find(key);
    if (!v) return def;
    char* end = nullptr;
    const long r = std::strtol(v->c_str(), &end, 10);
    return (end && *end == '\0' && end != v->c_str()) ? static_cast<int>(r)
                                                      : def;
}

std::string Settings::get_str(const std::string& key,
                              const std::string& def) const {
    const std::string* v = find(key);
    return v ? *v : def;
}

void Settings::set_int(const std::string& key, int v) {
    put(key, std::to_string(v));
    save();
}

void Settings::set_str(const std::string& key, const std::string& v) {
    put(key, v);
    save();
}

bool Settings::save() const {
    std::error_code ec;
    if (path_.has_parent_path())
        std::filesystem::create_directories(path_.parent_path(), ec);
    std::ofstream f(path_, std::ios::trunc);
    if (!f) return false;
    f << "# OpenGOC settings (original registry value names,\n";
    f << "# HKLM\\SOFTWARE\\Hothouse\\Gangsters; docs/re/deep/06 A.8)\n";
    for (const auto& [k, v] : kv_) f << k << "=" << v << "\n";
    return static_cast<bool>(f);
}

int Settings::import_registry() {
#ifdef _WIN32
    // The original is 32-bit: its key lands in the WOW6432Node view on a
    // 64-bit OS. KEY_WOW64_32KEY reads that view from either process kind.
    HKEY key = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Hothouse\\Gangsters", 0,
                      KEY_READ | KEY_WOW64_32KEY, &key) != ERROR_SUCCESS)
        return 0;
    int imported = 0;
    for (DWORD i = 0;; ++i) {
        char name[256];
        DWORD name_len = sizeof(name);
        BYTE data[512];
        DWORD data_len = sizeof(data);
        DWORD type = 0;
        const LONG rc = RegEnumValueA(key, i, name, &name_len, nullptr, &type,
                                      data, &data_len);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;
        if (type == REG_DWORD && data_len >= sizeof(DWORD)) {
            DWORD v = 0;
            std::memcpy(&v, data, sizeof(DWORD));
            if (import_value(name, std::to_string(static_cast<int>(v))))
                ++imported;
        } else if (type == REG_SZ) {
            data[data_len < sizeof(data) ? data_len : sizeof(data) - 1] = 0;
            if (import_value(name, reinterpret_cast<const char*>(data)))
                ++imported;
        }
    }
    RegCloseKey(key);
    if (imported > 0) save();
    return imported;
#else
    return 0;
#endif
}

bool Settings::import_value(const std::string& name, std::string value) {
    // Names bind literally, the way every exe path binds them:
    // DEFAULT_SECONDNAME is the surname (+2603) and DEFAULT_NICKNAME the
    // nickname (+2617) for the reads (0x636C60 L95-96), the EN_CHANGE writes
    // (0x63C090 L972-982) and the restore (0x647710 L31-32); the caption is
    // "%s \"%s\" %s" (first, +2617, +2603). This install's registry holds
    // SECONDNAME=Hothouse / NICKNAME=Drake, which retail shows verbatim as
    // Louie "Drake" Hothouse — the old v0.13.23 swap at import diverged.
    if (name.rfind("DEFAULT_MULTIPLAYER_", 0) == 0) return false;
    if (find(name)) return false;   // ini value wins over the registry
    put(name, std::move(value));
    return true;
}

}  // namespace goc::game
