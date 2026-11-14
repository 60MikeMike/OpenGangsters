#include "assets/tooltips_dat.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

namespace goc::assets {
namespace {
// Aggregate text cap: the shipped table decodes 547 rows / 5,708 blob bytes;
// 4 MB leaves ~700x headroom while refusing the duplicated-range bomb.
constexpr std::uint64_t kMaxTotalText = 4ull << 20;
}  // namespace

std::optional<std::vector<std::string>> parse_tooltips(
    const std::vector<char>& idx, const std::vector<char>& dat) {
    if (idx.size() < 6) return std::nullopt;
    std::uint16_t cnt = 0;
    std::memcpy(&cnt, idx.data(), 2);
    // The record table must actually be present (the shipped index is
    // cursor-exact: 6 + 4*count bytes).
    if (6ull + 4ull * cnt > idx.size()) {
        std::fprintf(stderr,
                     "[tooltips] corrupt index: %u records claimed, %zu-byte "
                     "table - refused\n",
                     cnt, idx.size());
        return std::nullopt;
    }
    std::vector<std::string> out;
    out.reserve(cnt);
    std::uint64_t total = 0;
    for (std::uint16_t i = 0; i < cnt; ++i) {
        const std::size_t rec = 6 + 4u * i;
        std::uint16_t off, len;
        std::memcpy(&off, idx.data() + rec, 2);
        std::memcpy(&len, idx.data() + rec + 2, 2);
        total += len;
        if (total > kMaxTotalText) {
            std::fprintf(stderr,
                         "[tooltips] corrupt index: rows claim >%llu text "
                         "bytes - refused\n",
                         static_cast<unsigned long long>(kMaxTotalText));
            return std::nullopt;
        }
        if (static_cast<std::size_t>(off) + len <= dat.size())
            out.emplace_back(dat.data() + off, len);
        else
            out.emplace_back();
    }
    return out;
}

std::optional<std::vector<std::string>> load_tooltips(
    const std::string& idx_path, const std::string& dat_path) {
    std::ifstream fi(idx_path, std::ios::binary);
    std::ifstream fd(dat_path, std::ios::binary);
    if (!fi || !fd) return std::nullopt;
    std::vector<char> idx((std::istreambuf_iterator<char>(fi)),
                          std::istreambuf_iterator<char>());
    std::vector<char> dat((std::istreambuf_iterator<char>(fd)),
                          std::istreambuf_iterator<char>());
    return parse_tooltips(idx, dat);
}

std::optional<std::vector<std::string>> load_help(
    const std::string& idx_path, const std::string& dat_path) {
    auto topics = load_tooltips(idx_path, dat_path);
    if (!topics) return std::nullopt;
    // 0x589F90: '~' (0x7E) -> '\n' on every topic fetch.
    for (std::string& t : *topics)
        for (char& c : t)
            if (c == '~') c = '\n';
    return topics;
}

}  // namespace goc::assets
