#include "data/names/names_dat.h"

#include <fstream>
#include <iterator>

namespace goc::data {
namespace {

// One 32-byte NUL-padded name cell -> trimmed string.
std::string cell_str(const std::uint8_t* p) {
    std::size_t n = 0;
    while (n < 32 && p[n] != 0) ++n;
    return std::string(reinterpret_cast<const char*>(p), n);
}

}  // namespace

std::optional<NamesDat> NamesDat::parse(const Bytes& d) {
    std::size_t c = 0;
    auto u32 = [&](std::uint32_t& out) -> bool {
        if (c + 4 > d.size()) return false;
        out = static_cast<std::uint32_t>(d[c]) |
              (static_cast<std::uint32_t>(d[c + 1]) << 8) |
              (static_cast<std::uint32_t>(d[c + 2]) << 16) |
              (static_cast<std::uint32_t>(d[c + 3]) << 24);
        c += 4;
        return true;
    };
    auto cells = [&](std::vector<std::string>& out, std::uint32_t n) -> bool {
        if (n > 100000 || c + 32ull * n > d.size()) return false;
        out.reserve(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            out.push_back(cell_str(d.data() + c));
            c += 32;
        }
        return true;
    };

    NamesDat out;
    std::uint32_t n_groups = 0;
    if (!u32(n_groups) || n_groups == 0 || n_groups > 64) return std::nullopt;
    out.groups_.resize(n_groups);
    for (std::uint32_t g = 0; g < n_groups; ++g) {
        std::uint32_t nm = 0, nf = 0, ns = 0;
        if (!u32(nm) || !cells(out.groups_[g].male, nm)) return std::nullopt;
        if (!u32(nf) || !cells(out.groups_[g].female, nf)) return std::nullopt;
        if (!u32(ns) || !cells(out.groups_[g].surname, ns)) return std::nullopt;
    }
    std::uint32_t n_nicks = 0;
    if (!u32(n_nicks) || !cells(out.nicks_, n_nicks)) return std::nullopt;
    if (c != d.size()) return std::nullopt;   // the walk must land on EOF
    return out;
}

std::optional<NamesDat> NamesDat::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (raw.empty()) return std::nullopt;
    try {
        return parse(decompress(raw));
    } catch (...) {
        return std::nullopt;
    }
}

std::string NamesDat::pick_full_name(std::uint32_t seed, bool female) const {
    if (groups_.empty()) return "";
    // Knuth multiplicative fan-out: three independent lanes off one seed.
    const std::uint32_t h1 = seed * 2654435761u;
    const std::uint32_t h2 = (seed ^ 0x9E3779B9u) * 2246822519u;
    const std::uint32_t h3 = (seed + 0x85EBCA6Bu) * 3266489917u;
    // General pools only (0..7 in stock data; 8+ are the big filler pools and
    // 14 the predefined-hood specials — sticking to 0..min(8,n) keeps the
    // flavor names).
    const std::size_t gn = groups_.size() < 8 ? groups_.size() : 8;
    const NameGroup& g = groups_[h1 % gn];
    const auto& fore_pool = female && !g.female.empty() ? g.female : g.male;
    if (fore_pool.empty() || g.surname.empty()) return "";
    const std::string& fore = fore_pool[h2 % fore_pool.size()];
    const std::string& sur = g.surname[h3 % g.surname.size()];
    return fore + " " + sur;
}

std::string NamesDat::pick_nickname(std::uint32_t seed) const {
    if (nicks_.empty()) return "";
    // A fourth independent lane off the same seed: the forename/surname
    // picks stay bit-identical to pick_full_name (one identity per seed
    // across every surface); the nickname rides its own hash.
    const std::uint32_t h4 = (seed ^ 0xC2B2AE35u) * 2654435761u;
    return nicks_[h4 % nicks_.size()];
}

}  // namespace goc::data
