#include "assets/pal/palette.h"

#include <cctype>
#include <fstream>
#include <sstream>

namespace goc::assets {

std::optional<Palette> Palette::parse_jasc(const std::vector<std::uint8_t>& bytes) {
    std::string text(bytes.begin(), bytes.end());
    std::istringstream in(text);
    std::string magic, ver, count_line;
    if (!std::getline(in, magic)) return std::nullopt;
    // Strip trailing CR.
    if (!magic.empty() && magic.back() == '\r') magic.pop_back();
    if (magic != "JASC-PAL") return std::nullopt;
    std::getline(in, ver);
    std::getline(in, count_line);
    int count = 0;
    try {
        count = std::stoi(count_line);
    } catch (...) {
        return std::nullopt;
    }
    if (count <= 0 || count > 256) return std::nullopt;

    Palette pal;
    for (int i = 0; i < count; ++i) {
        std::string line;
        if (!std::getline(in, line)) break;
        std::istringstream ls(line);
        int r = 0, g = 0, b = 0;
        ls >> r >> g >> b;
        Rgba c;
        c.r = static_cast<std::uint8_t>(r);
        c.g = static_cast<std::uint8_t>(g);
        c.b = static_cast<std::uint8_t>(b);
        c.a = (i == 0) ? 0 : 255;  // index 0 = transparent
        pal.entries_[static_cast<std::size_t>(i)] = c;
    }
    return pal;
}

std::optional<Palette> Palette::load_jasc(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),
                                    std::istreambuf_iterator<char>());
    return parse_jasc(bytes);
}

}  // namespace goc::assets
