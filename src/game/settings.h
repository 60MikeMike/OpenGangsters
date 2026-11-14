// Persistent settings store (§D.7).
//
// The original keeps every front-end option in the registry under
// HKLM\SOFTWARE\Hothouse\Gangsters (seeder 0x5949C0 writes the lot; each
// screen re-seeds its own group when a value is missing). The recode keeps
// the same VALUE NAMES in a plain-text "key=value" file so the two stores
// stay convertible: on first run (no ini yet) the original registry values
// are imported when present.
//
// Read-miss semantics replicate the original: get(key, default) returns the
// §A.8 default and the caller's next set() persists it — a deleted file is
// simply re-seeded over time, like the original's per-screen re-seed.
#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace goc::game {

class Settings {
public:
    // Loads the file when it exists; a missing file is an empty (all-default)
    // store. When the file is absent, import_registry() is worth calling once
    // on Windows so an existing original install's options carry over.
    explicit Settings(std::filesystem::path path);

    bool loaded_from_disk() const { return loaded_; }
    const std::filesystem::path& path() const { return path_; }

    int get_int(const std::string& key, int def) const;
    std::string get_str(const std::string& key, const std::string& def) const;
    // The key is stored (the retail read-miss test: a screen re-seeds its
    // group when RegQueryValueEx fails — e.g. 0x63A950 / 0x63A550).
    bool has(const std::string& key) const { return find(key) != nullptr; }

    // Write-through: sets the value and saves the file (the original writes
    // the registry on every change — EN_CHANGE / button click).
    void set_int(const std::string& key, int v);
    void set_str(const std::string& key, const std::string& v);

    // One-shot import of the original HKLM registry group (WOW6432Node aware).
    // Imports only keys not already in the store. Returns the number of
    // values imported (0 on non-Windows or when the key is absent).
    int import_registry();

    // One registry value -> the store, by its literal name (import_registry's
    // per-value step; REG_DWORDs arrive as their decimal text). Keys already
    // in the store win, and the DEFAULT_MULTIPLAYER_* group is skipped (no
    // recode reader). Returns true when the value was stored.
    bool import_value(const std::string& name, std::string value);

    bool save() const;

    // The retail DEFAULT_SCREENRES stored the mode WIDTH literally and mapped
    // it to a fixed pair (640x480/800x600/1024x768, render_2
    // §A.3). The recode reuses the key as the window client width and pairs
    // it with the recode-new DEFAULT_SCREENRESH; an imported retail registry
    // value arrives without a height — this supplies the retail pair.
    // Non-tier widths return 0 (caller falls back to its default size).
    static int retail_screenres_height(int width) {
        switch (width) {
            case 640: return 480;
            case 800: return 600;
            case 1024: return 768;
            default: return 0;
        }
    }

private:
    const std::string* find(const std::string& key) const;
    void put(const std::string& key, std::string value);

    std::filesystem::path path_;
    bool loaded_ = false;
    // Insertion-ordered so the file stays diff-friendly.
    std::vector<std::pair<std::string, std::string>> kv_;
};

}  // namespace goc::game
