// Graphics/Map Graphics/locations.dat — the cell CONTENT/TEMPLATE table.
// A cell's baked level array (section-2 array1[]) indexes THIS table, not the
// tile atlas: each 52-byte template is a small staggered grid of locations.tyl
// atlas indices that paints a 2-cell-wide iso patch (columns 32px apart, even
// grid columns hold rows-1 entries). Loader mirror of sub_727660 (+ grid reader
// sub_712290); layout validated cursor-exact against the retail file.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::assets {

// One view's staggered tile grid (in-mem: cols, rows, rowPtrs).
struct TemplateGrid {
    std::int32_t cols = 0;   // outer count (32px steps across)
    std::int32_t rows = 0;   // nominal rows; even columns store rows-1 entries
    // grid[c] = atlas indices, top->bottom; grid[c].size() == rows - (c even ? 1 : 0)
    std::vector<std::vector<std::int32_t>> grid;
};

// rec20 build template (reader 0x726890): the city generator's per-def
// recipe. `base_tile` is the ground-level 52-byte template; `variants` lists
// rec24 choice-group ids for the upper floors (empty = single-level def).
// `exits` = the in-memory record +10..+13 — the template's door table
// (stage 3 of 0x727660): per side 0 west, 1 south,
// 2 north, 3 east the door's cross-axis sub coordinate, 0xFF = no door
// (read by 0x6071E0 / 0x609CF0 / 0x607530; core/move/template_exits.h).
struct BuildTemplate {
    std::vector<std::uint8_t> variants;  // count byte + ids (u8 each)
    std::uint16_t base_tile = 0;         // level-0 template id
    std::array<std::uint8_t, 4> exits{{0xFF, 0xFF, 0xFF, 0xFF}};
};

// rec24 tile-choice group: the three random candidate lists the generator
// draws upper levels from (0x726C40: tiles0 = middle floors, tiles1 =
// optional penultimate, tiles2 = roof caps).
struct TileChoiceGroup {
    std::vector<std::uint16_t> tiles0;
    std::vector<std::uint16_t> tiles1;
    std::vector<std::uint16_t> tiles2;
};

// 52-byte level template: 4 views (normal / flipped / interior A / interior B)
// + the rooftop sprite id.
struct CellTemplate {
    TemplateGrid views[4];
    std::uint8_t roof = 0;
};

class LocationsDat {
public:
    static std::optional<LocationsDat> parse(const std::vector<std::uint8_t>& bytes);
    static std::optional<LocationsDat> load(const std::string& path);

    std::size_t size() const { return templates_.size(); }
    const CellTemplate& operator[](std::size_t i) const { return templates_[i]; }
    bool valid(int idx) const { return idx >= 0 && static_cast<std::size_t>(idx) < templates_.size(); }

    // Special template WORD ids (+0x54..+0x5A): cut caps + interior floor.
    const std::uint16_t* specials() const { return specials_; }

    // ---- city-generator tables (additive; citygen consumer 0x726C40) ------
    // 20-byte build templates (indexed by category_base[cat] + defId).
    const std::vector<BuildTemplate>& build_templates() const { return build_; }
    // 24-byte tile-choice groups (BuildTemplate::variants index into these).
    const std::vector<TileChoiceGroup>& choice_groups() const { return choices_; }
    // Category base offsets (+0x74 table; stock [0,95,95,95,245,...,307]).
    const std::vector<std::int32_t>& category_base() const { return cat_base_; }
    // tableD/tableE (content+0x60/+0x68): the def_tile_lo/hi random pools.
    const std::vector<std::uint16_t>& table_d() const { return table_d_; }
    const std::vector<std::uint16_t>& table_e() const { return table_e_; }

private:
    std::vector<CellTemplate> templates_;
    std::uint16_t specials_[4] = {0, 0, 0, 0};
    std::vector<BuildTemplate> build_;
    std::vector<TileChoiceGroup> choices_;
    std::vector<std::int32_t> cat_base_;
    std::vector<std::uint16_t> table_d_;
    std::vector<std::uint16_t> table_e_;
};

}  // namespace goc::assets
