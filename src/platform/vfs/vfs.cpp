#include "platform/vfs/vfs.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <fstream>
#include <system_error>
#include <utility>

namespace goc::platform {
namespace fs = std::filesystem;

namespace {
std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
}  // namespace

Vfs::Vfs(fs::path game_root) : root_(std::move(game_root)) {}

bool Vfs::root_exists() const {
    std::error_code ec;
    return fs::is_directory(root_, ec);
}

std::optional<fs::path> Vfs::resolve(const std::string& rel) const {
    // Normalize separators, then descend one segment at a time, matching each
    // component case-insensitively (the original mixes "Graphics\Map Graphics").
    std::string norm = rel;
    std::replace(norm.begin(), norm.end(), '\\', '/');

    fs::path cur = root_;
    std::size_t start = 0;
    while (start < norm.size()) {
        std::size_t slash = norm.find('/', start);
        std::string seg = norm.substr(start, slash == std::string::npos ? std::string::npos
                                                                          : slash - start);
        start = (slash == std::string::npos) ? norm.size() : slash + 1;
        if (seg.empty() || seg == ".") continue;

        std::error_code ec;
        fs::path direct = cur / seg;
        if (fs::exists(direct, ec)) {
            cur = direct;
            continue;
        }
        // Case-insensitive scan of the current directory.
        const std::string want = to_lower(seg);
        bool found = false;
        for (fs::directory_iterator it(cur, ec), end; it != end && !ec; it.increment(ec)) {
            // string() throws on MSVC for a name the narrow code
            // page cannot hold. Such an entry cannot be the narrow `seg`
            // either, so it is passed over (one stray file used to turn every
            // lookup of a missing name in its folder into an exception).
            std::string name;
            try {
                name = it->path().filename().string();
            } catch (const std::exception&) {
                continue;
            }
            if (to_lower(std::move(name)) == want) {
                cur = it->path();
                found = true;
                break;
            }
        }
        if (!found) return std::nullopt;
    }
    return cur;
}

std::optional<std::vector<std::uint8_t>> Vfs::read(const std::string& rel) const {
    auto path = resolve(rel);
    if (!path) return std::nullopt;
    std::ifstream f(*path, std::ios::binary);
    if (!f) return std::nullopt;
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)),
                                     std::istreambuf_iterator<char>());
}

}  // namespace goc::platform
