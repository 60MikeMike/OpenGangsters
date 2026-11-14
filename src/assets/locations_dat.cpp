#include "assets/locations_dat.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace goc::assets {
namespace {

struct Cur {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t c = 0;
    bool ok = true;

    std::uint8_t u8() {
        if (c + 1 > n) { ok = false; return 0; }
        return p[c++];
    }
    std::uint16_t u16() {
        if (c + 2 > n) { ok = false; return 0; }
        std::uint16_t v; std::memcpy(&v, p + c, 2); c += 2; return v;
    }
    std::int32_t i32() {
        if (c + 4 > n) { ok = false; return 0; }
        std::int32_t v; std::memcpy(&v, p + c, 4); c += 4; return v;
    }
    void skip(std::size_t k) {
        if (c + k > n) { ok = false; return; }
        c += k;
    }
};

// sub_712290: {s32 cols; s32 rows; s32 flat[cols*rows - (cols+1)/2]} column-major;
// even columns carry rows-1 entries, odd columns rows.
bool read_grid(Cur& r, TemplateGrid& g) {
    g.cols = r.i32();
    g.rows = r.i32();
    if (!r.ok || g.cols < 0 || g.rows < 0 || g.cols > 64 || g.rows > 64) return false;
    g.grid.assign(static_cast<std::size_t>(g.cols), {});
    for (std::int32_t c = 0; c < g.cols; ++c) {
        const std::int32_t rows = g.rows - ((c & 1) == 0 ? 1 : 0);
        auto& col = g.grid[static_cast<std::size_t>(c)];
        col.resize(static_cast<std::size_t>(rows < 0 ? 0 : rows));
        for (auto& v : col) v = r.i32();
    }
    return r.ok;
}

}  // namespace

std::optional<LocationsDat> LocationsDat::parse(const std::vector<std::uint8_t>& bytes) {
    Cur r{bytes.data(), bytes.size()};
    LocationsDat d;

    const std::int32_t nA = r.i32();          // category_base table (+0x74/+0x78)
    if (!r.ok || nA < 0 || nA > 4096) return std::nullopt;
    d.cat_base_.resize(static_cast<std::size_t>(nA));
    for (auto& v : d.cat_base_) v = r.i32();

    const std::uint16_t nT = r.u16();         // +0x28 template count
    d.templates_.resize(nT);
    for (auto& t : d.templates_) {
        for (auto& v : t.views) {
            if (!read_grid(r, v)) return std::nullopt;
        }
        t.roof = r.u8();
    }

    const std::uint16_t nG = r.u16();         // rec20 build templates
    d.build_.resize(nG);
    for (auto& bt : d.build_) {
        const std::uint8_t n = r.u8();
        bt.variants.resize(n);
        for (auto& v : bt.variants) v = r.u8();
        bt.base_tile = r.u16();
        for (auto& x : bt.exits) x = r.u8();  // +0x0A..+0x0D the door table
        r.skip(2 + 2 + 1);                    // +0x0E..+0x12 unread
        if (!r.ok) return std::nullopt;
    }
    const std::uint8_t nR = r.u8();           // rec24 tile-choice groups
    d.choices_.resize(nR);
    for (auto& cg : d.choices_) {
        std::vector<std::uint16_t>* lists[3] = {&cg.tiles0, &cg.tiles1, &cg.tiles2};
        for (auto* list : lists) {
            const std::uint8_t n = r.u8();
            list->resize(n);
            for (auto& v : *list) v = r.u16();
        }
        if (!r.ok) return std::nullopt;
    }
    for (int k = 0; k < 3 && r.ok; ++k) {     // 3 x 32-byte record banks
        const std::int32_t n = r.i32();
        if (n < 0 || n > 1 << 20) return std::nullopt;
        r.skip(32ull * static_cast<std::size_t>(n));
    }
    for (auto& s : d.specials_) s = r.u16();  // +0x54..+0x5A cut caps / interior
    for (int k = 0; k < 3 && r.ok; ++k) {     // 3 u16 LUTs: tableD / tableE / tableF
        const std::int32_t n = r.i32();
        if (n < 0 || n > 1 << 20) return std::nullopt;
        std::vector<std::uint16_t>* dst =
            (k == 0) ? &d.table_d_ : (k == 1) ? &d.table_e_ : nullptr;
        if (dst) {
            dst->resize(static_cast<std::size_t>(n));
            for (auto& v : *dst) v = r.u16();
        } else {
            r.skip(2ull * static_cast<std::size_t>(n));
        }
    }

    if (!r.ok || r.c != r.n) return std::nullopt;  // cursor-exact like the probes
    return d;
}

std::optional<LocationsDat> LocationsDat::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),
                                    std::istreambuf_iterator<char>());
    return parse(bytes);
}

}  // namespace goc::assets
