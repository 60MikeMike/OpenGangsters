// P2 selection/panel tests: the CityGrid captures business kind/profit/till from
// section 2, and make_cell_info joins it with Economics into panel-ready text.
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/cell_info.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {
std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
}  // namespace

GOC_TEST(money_formatter) {
    EXPECT(goc::game::format_money(0) == "$0");
    EXPECT(goc::game::format_money(1234567) == "$1,234,567");
    EXPECT(goc::game::format_money(-85) == "-$85");
    EXPECT(goc::game::format_money(2500) == "$2,500");
}

GOC_TEST(security_labels) {
    EXPECT(goc::game::security_label(0) == "None");
    EXPECT(goc::game::security_label(3) == "Low");
    EXPECT(goc::game::security_label(15) == "Very High");
}

GOC_TEST(citygrid_captures_business_kinds) {
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Scenarios";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  [skip] no install\n"); return; }
    auto raw = read_file(dir / "Scene1.dat");
    if (!raw) return;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    const goc::data::Section* s2 = nullptr;
    for (const auto& s : secs) if (s.id == 2) s2 = &s;
    auto grid = goc::core::CityGrid::from_section2(s2->data);
    EXPECT(grid.has_value());
    if (!grid) return;

    // Some business cells should carry a valid kind byte (< 171, != 0x80).
    std::size_t biz = 0, with_kind = 0;
    for (const auto& c : grid->cells()) {
        if (c.is_business()) {
            ++biz;
            if (c.biz_kind != 0x80 && c.biz_kind < 171) ++with_kind;
        }
    }
    EXPECT(biz > 0);
    EXPECT(with_kind > 0);  // baked business kinds present in stock DAT
    std::printf("  Scene1: %zu business cells, %zu with a valid kind byte\n", biz, with_kind);
}

GOC_TEST(cellinfo_names_a_business) {
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Scenarios";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  [skip] no install\n"); return; }
    auto raw = read_file(dir / "Scene1.dat");
    auto eraw = read_file(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx");
    if (!raw || !eraw) { std::printf("  [skip] missing files\n"); return; }
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    const goc::data::Section* s2 = nullptr;
    for (const auto& s : secs) if (s.id == 2) s2 = &s;
    auto grid = goc::core::CityGrid::from_section2(s2->data);
    Bytes edec = goc::data::xtx_decode(*eraw);
    auto econ = goc::data::EconomicsTable::parse(std::string(edec.begin(), edec.end()));
    EXPECT(grid.has_value());
    EXPECT(econ.has_value());
    if (!grid || !econ) return;

    // Find the first business cell with a valid kind and confirm make_cell_info names it.
    int named = 0;
    for (const auto& c : grid->cells()) {
        if (c.is_business() && c.biz_kind != 0x80 && c.biz_kind < econ->size()) {
            auto info = goc::game::make_cell_info(*grid, *econ, c.fine_col, c.fine_row);
            if (info && info->is_business && !info->kind_name.empty() &&
                info->kind_name != "(no business)") {
                ++named;
                if (named == 1) {
                    std::printf("  e.g. (%u,%u) = \"%s\" profit=%d\n", c.fine_col, c.fine_row,
                                info->kind_name.c_str(), info->profit);
                }
            }
            if (named >= 50) break;
        }
    }
    EXPECT(named > 0);
}
