#include "data/xtx/actions_table.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "data/xtx/xtx.h"

namespace goc::data {

std::optional<ActionsTable> ActionsTable::parse(const std::string& text) {
    // Integer token reader with '#'-to-EOL comments (sub_40170D semantics).
    std::vector<int> v;
    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n && v.size() < static_cast<std::size_t>(kRows * kCols)) {
        const char c = text[i];
        if (c == '#') {
            while (i < n && text[i] != '\n') ++i;
        } else if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            std::size_t j = i + 1;
            while (j < n && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
            v.push_back(std::atoi(text.substr(i, j - i).c_str()));
            i = j;
        } else {
            ++i;
        }
    }
    if (v.size() < static_cast<std::size_t>(kRows * kCols)) return std::nullopt;
    ActionsTable t;
    t.t_.resize(static_cast<std::size_t>(kRows * kCols));
    for (std::size_t k = 0; k < t.t_.size(); ++k)
        t.t_[k] = (v[k] < 0) ? 0xFFFF : static_cast<std::uint16_t>(v[k]);
    return t;
}

std::optional<ActionsTable> ActionsTable::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                  std::istreambuf_iterator<char>()};
    if (raw.empty()) return std::nullopt;
    std::vector<std::uint8_t> dec = xtx_decode(raw);
    return parse(std::string(dec.begin(), dec.end()));
}

std::uint8_t ActionsTable::anim_for(int anim_set, int action) const {
    if (action < 0 || action >= kCols) return 0;
    std::uint16_t v = raw(anim_set, action);
    if (v == 0xFFFF) {
        for (int r = 0; r < kRows; ++r) {
            const std::uint16_t cand = t_[static_cast<std::size_t>(r * kCols + action)];
            if (cand != 0xFFFF) { v = cand; break; }
        }
    }
    if (v == 0xFFFF) return 0;
    return static_cast<std::uint8_t>(v);
}

}  // namespace goc::data
