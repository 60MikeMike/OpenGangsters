// Virtual file system: reads the user's original GOG install (no assets shipped),
// with a case-insensitive lookup shim for the original's mixed-case paths.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace goc::platform {

class Vfs {
public:
    // `game_root` is the GOG install dir (contains gangsters.exe, Data\, Scenarios\...).
    explicit Vfs(std::filesystem::path game_root);

    const std::filesystem::path& root() const { return root_; }
    bool root_exists() const;

    // Resolve a relative game path (e.g. "Scenarios/Scene1.dat") to an absolute
    // path on disk, matching case-insensitively. Returns nullopt if not found.
    std::optional<std::filesystem::path> resolve(const std::string& rel) const;

    // Read an entire file by relative game path. Returns nullopt if missing.
    std::optional<std::vector<std::uint8_t>> read(const std::string& rel) const;

private:
    std::filesystem::path root_;
};

}  // namespace goc::platform
