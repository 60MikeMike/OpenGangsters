// P2 tests — CityGrid business-field capture + game/cell_info selection panel +
// IsoView screen<->cell projection. Ground truth
// (§1.8-1.10 panel fields/strings, §2 projection inverse, §3 econ join, §5 checklist).
// All file-dependent cases guard on the GOC_GAME_ROOT install and skip when absent.
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "assets/tyl/tyl.h"
#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/cell_info.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

bool have_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct SceneLoad {
    bool file_found = false;
    std::optional<goc::core::CityGrid> grid;
};

SceneLoad load_scene_grid(int scene_no) {
    SceneLoad r;
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Scenarios" /
                       ("Scene" + std::to_string(scene_no) + ".dat");
    auto raw = read_file(p);
    if (!raw) return r;
    r.file_found = true;
    try {  // decompress() throws on a malformed tree
        Bytes decomp = goc::data::decompress(*raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        const goc::data::Section* s2 = nullptr;
        for (const auto& s : secs)
            if (s.id == 2) s2 = &s;
        if (s2 == nullptr) return r;
        r.grid = goc::core::CityGrid::from_section2(s2->data);
    } catch (const std::exception& e) {
        std::printf("  [note] Scene%d.dat failed to decode: %s\n", scene_no, e.what());
    }
    return r;
}

std::optional<goc::data::EconomicsTable> load_econ() {
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx");
    if (!raw) return std::nullopt;
    Bytes dec = goc::data::xtx_decode(*raw);
    return goc::data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
}

bool contains(const std::string& s, const char* sub) {
    return s.find(sub) != std::string::npos;
}

// Independent structural check of a money string: '-' only for negatives, then a
// single '$', then digit groups — first group 1..3 digits, every later group exactly
// 3 (comma-separated) — and the digits with commas stripped spell |value| exactly.
bool money_ok(const std::string& s, long long value) {
    std::size_t i = 0;
    if (value < 0) {
        if (s.empty() || s[0] != '-') return false;
        i = 1;
    }
    if (i >= s.size() || s[i] != '$') return false;
    ++i;
    std::string digits;
    std::size_t group = 0;
    bool first_group = true;
    for (; i < s.size(); ++i) {
        const char ch = s[i];
        if (ch == ',') {
            if (group == 0 || group > 3) return false;
            if (!first_group && group != 3) return false;
            first_group = false;
            group = 0;
        } else if (ch >= '0' && ch <= '9') {
            digits.push_back(ch);
            if (++group > 3) return false;
        } else {
            return false;
        }
    }
    if (group == 0) return false;                  // empty digit run / trailing comma
    if (!first_group && group != 3) return false;  // last group must be a full triple
    const long long mag = value < 0 ? -value : value;  // callers never pass LLONG_MIN
    return digits == std::to_string(mag);
}

// Focus a fresh camera on the cell's CENTRE, then invert back. The
// centre is IsoView::cell_centre_view (retail 0x7380D0); it
// was cell_to_iso + (48, 16), 48 px left of and 65 px below it.
bool roundtrip_centre(const goc::present::IsoView& view, const goc::present::Framebuffer& fb,
                      int fc, int fr, float zoom, int& out_c, int& out_r) {
    float sx = 0.0f, sy = 0.0f;
    goc::present::IsoView::cell_centre_view(fc, fr, sx, sy);
    goc::present::Camera cam;
    cam.pan(sx, sy);  // zoom is 1 here
    if (zoom != 1.0f) cam.set_zoom(zoom);  // set after pan so the focus is preserved
    return view.screen_to_cell(fb.w * 0.5f, fb.h * 0.5f, fb, cam, out_c, out_r);
}

}  // namespace

// ---------------------------------------------------------------------------
// format_money (port of sub_6A3C50, spec §1.10)
// ---------------------------------------------------------------------------

GOC_TEST(p2cell_format_money_edges) {
    using goc::game::format_money;
    EXPECT(format_money(0) == "$0");
    EXPECT(format_money(1) == "$1");
    EXPECT(format_money(999) == "$999");
    EXPECT(format_money(1000) == "$1,000");  // exactly at the first grouping boundary
    EXPECT(format_money(1001) == "$1,001");
    EXPECT(format_money(9999) == "$9,999");
    EXPECT(format_money(999999) == "$999,999");
    EXPECT(format_money(1000000) == "$1,000,000");
    EXPECT(format_money(2147483647) == "$2,147,483,647");  // INT_MAX
    EXPECT(format_money(-1) == "-$1");
    EXPECT(format_money(-85) == "-$85");
    EXPECT(format_money(-999) == "-$999");
    EXPECT(format_money(-1000) == "-$1,000");
    EXPECT(format_money(-1234567) == "-$1,234,567");
    EXPECT(format_money(-2147483647) == "-$2,147,483,647");
    // NOTE (not asserted): format_money(INT_MIN) negates via `long`, which is 32-bit
    // on Windows (LLP64) — signed overflow / wrong output for that single input.
}

GOC_TEST(p2cell_format_money_grouping_structure) {
    // Grouping is every 3 digits with a single leading '$' ('-$' for negatives):
    // validate structurally over every power-of-ten boundary and a deterministic
    // pseudo-random spread of the full int range.
    std::vector<long long> vals;
    for (long long m : {0LL, 1LL, 9LL, 10LL, 99LL, 100LL, 999LL, 1000LL, 9999LL, 10000LL,
                        99999LL, 100000LL, 999999LL, 1000000LL, 9999999LL, 10000000LL,
                        99999999LL, 100000000LL, 999999999LL, 1000000000LL, 2147483647LL}) {
        vals.push_back(m);
        if (m != 0) vals.push_back(-m);
    }
    std::uint32_t x = 0xC0FFEEu;  // LCG: deterministic, full-range int spread
    for (int k = 0; k < 300; ++k) {
        x = x * 1664525u + 1013904223u;
        const int v = static_cast<int>(x);
        if (v == INT_MIN) continue;  // skip the one UB input (32-bit long negation)
        vals.push_back(v);
    }
    int bad = 0;
    for (long long v : vals) {
        const std::string s = goc::game::format_money(static_cast<int>(v));
        const bool ok = money_ok(s, v);
        EXPECT(ok);
        if (!ok && ++bad <= 5)
            std::printf("  [bad money] %lld -> \"%s\"\n", v, s.c_str());
    }
}

// ---------------------------------------------------------------------------
// security_label (spec §3.3: 0 None | 1-4 Low | 5-8 Medium | 9-14 High | >14 Very High)
// ---------------------------------------------------------------------------

GOC_TEST(p2cell_security_label_boundaries) {
    using goc::game::security_label;
    EXPECT(security_label(0) == "None");
    EXPECT(security_label(1) == "Low");
    EXPECT(security_label(4) == "Low");
    EXPECT(security_label(5) == "Medium");
    EXPECT(security_label(8) == "Medium");
    EXPECT(security_label(9) == "High");
    EXPECT(security_label(14) == "High");
    EXPECT(security_label(15) == "Very High");
}

// ---------------------------------------------------------------------------
// CityGrid business-field capture, every stock scene (spec §3.1/§4.1)
// ---------------------------------------------------------------------------

GOC_TEST(p2cell_citygrid_business_fields_all_scenes) {
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    auto econ = load_econ();
    if (econ) {
        EXPECT_EQ(econ->size(), 171u);  // stock Economics.xtx: 171 legal businesses
    } else {
        std::printf("  [note] Economics.xtx missing - name sub-checks skipped\n");
    }

    for (int sn = 1; sn <= 10; ++sn) {
        SceneLoad sl = load_scene_grid(sn);
        if (!sl.file_found) { std::printf("  [skip] missing Scene%d.dat\n", sn); continue; }
        EXPECT(sl.grid.has_value());
        if (!sl.grid) continue;
        const goc::core::CityGrid& grid = *sl.grid;

        std::size_t biz = 0, with_kind = 0, kind_oob = 0, name_bad = 0;
        std::size_t links = 0, half_links = 0, off_block = 0, missing_master = 0;
        std::size_t master_not_biz = 0, nonbiz_links = 0;
        for (const auto& c : grid.cells()) {
            const bool linked = (c.master_col != 0xFFFF) || (c.master_row != 0xFFFF);
            if (!c.is_business()) {
                // Informational: the original redirects only types 3/9 (spec §1.4);
                // links on other types would make make_cell_info redirect where the
                // original leaves the click unchanged.
                if (linked) ++nonbiz_links;
                continue;
            }
            ++biz;
            if (c.biz_kind != 0x80) {
                ++with_kind;
                if (c.biz_kind >= 171) {
                    if (kind_oob < 3)
                        std::printf("    [bad kind] Scene%d (%u,%u) kind=%u\n", sn,
                                    static_cast<unsigned>(c.fine_col),
                                    static_cast<unsigned>(c.fine_row),
                                    static_cast<unsigned>(c.biz_kind));
                    ++kind_oob;
                } else if (econ && (c.biz_kind >= econ->size() ||
                                    (*econ)[c.biz_kind].name.empty())) {
                    if (name_bad < 3)
                        std::printf("    [unnamed kind] Scene%d (%u,%u) kind=%u\n", sn,
                                    static_cast<unsigned>(c.fine_col),
                                    static_cast<unsigned>(c.fine_row),
                                    static_cast<unsigned>(c.biz_kind));
                    ++name_bad;
                }
            }
            if (linked) {
                ++links;
                if (c.master_col == 0xFFFF || c.master_row == 0xFFFF) {
                    ++half_links;  // parser sets both together; a half link is corruption
                    continue;
                }
                const bool same_block = (c.master_col / 5 == c.fine_col / 5) &&
                                        (c.master_row / 5 == c.fine_row / 5);
                if (!same_block) {
                    if (off_block < 3)
                        std::printf("    [off-block master] Scene%d (%u,%u) -> (%u,%u)\n", sn,
                                    static_cast<unsigned>(c.fine_col),
                                    static_cast<unsigned>(c.fine_row),
                                    static_cast<unsigned>(c.master_col),
                                    static_cast<unsigned>(c.master_row));
                    ++off_block;
                    continue;
                }
                const goc::core::Cell* m = grid.at(c.master_col, c.master_row);
                if (m == nullptr) ++missing_master;
                else if (!m->is_business()) ++master_not_biz;
            }
        }

        std::printf("  Scene%d: %zu biz cells, %zu with kind, %zu master links "
                    "(non-biz links: %zu)\n",
                    sn, biz, with_kind, links, nonbiz_links);
        EXPECT(biz > 0);
        EXPECT(with_kind > 0);  // baked business kinds exist in every stock scene
        EXPECT_EQ(kind_oob, 0u);        // kind must index the 171-row table
        EXPECT_EQ(name_bad, 0u);        // and that row must carry a real name
        EXPECT_EQ(half_links, 0u);
        EXPECT_EQ(off_block, 0u);       // master must stay inside the 5x5 block
        EXPECT_EQ(missing_master, 0u);  // and resolve to an in-grid cell
        // Diagnostic only (not required by the format): a BusinessB's master is
        // expected to be a business master itself.
        if (master_not_biz != 0)
            std::printf("  [note] Scene%d: %zu business master links point at "
                        "non-business cells\n", sn, master_not_biz);
    }
}

// ---------------------------------------------------------------------------
// make_cell_info (spec §4.2, checklist §5)
// ---------------------------------------------------------------------------

GOC_TEST(p2cell_cellinfo_out_of_grid_nullopt) {
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    SceneLoad sl = load_scene_grid(1);
    if (!sl.file_found) { std::printf("  [skip] no Scene1.dat\n"); return; }
    EXPECT(sl.grid.has_value());
    if (!sl.grid) return;
    const goc::core::CityGrid& grid = *sl.grid;
    auto econ = load_econ();
    goc::data::EconomicsTable dummy;  // out-of-grid path never touches the table
    const goc::data::EconomicsTable& e = econ ? *econ : dummy;

    const int fw = static_cast<int>(grid.fine_width());
    const int fh = static_cast<int>(grid.fine_height());
    const std::pair<int, int> outside[] = {
        {-1, 0}, {0, -1}, {-1, -1}, {-1000000, 5}, {5, -1000000},
        {fw, 0}, {0, fh}, {fw, fh}, {fw + 1000, fh + 1000}, {INT_MIN, 0}, {0, INT_MAX},
    };
    for (const auto& [x, y] : outside)
        EXPECT(!goc::game::make_cell_info(grid, e, x, y).has_value());
    // In-grid corners exist (the parser emits all 25 sub-cells of every block).
    EXPECT(goc::game::make_cell_info(grid, e, 0, 0).has_value());
    EXPECT(goc::game::make_cell_info(grid, e, fw - 1, fh - 1).has_value());
}

GOC_TEST(p2cell_cellinfo_business_names_match_econ) {
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    auto econ = load_econ();
    if (!econ) { std::printf("  [skip] no Economics.xtx\n"); return; }
    SceneLoad sl = load_scene_grid(1);
    if (!sl.file_found) { std::printf("  [skip] no Scene1.dat\n"); return; }
    EXPECT(sl.grid.has_value());
    if (!sl.grid) return;
    const goc::core::CityGrid& grid = *sl.grid;

    int named = 0, vacant = 0;
    for (const auto& c : grid.cells()) {
        if (named >= 25 && vacant >= 1) break;
        // Masters only: the info of a master joins its OWN biz_kind, so the econ-name
        // equality is exact (secondaries are covered by the redirect test below).
        if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const bool valid_kind = c.biz_kind != 0x80 && c.biz_kind < econ->size();
        if (valid_kind && named < 25) {
            auto info = goc::game::make_cell_info(grid, *econ, c.fine_col, c.fine_row);
            EXPECT(info.has_value());
            if (!info) continue;
            EXPECT(info->is_business);
            EXPECT(!info->kind_name.empty());
            EXPECT(info->kind_name == (*econ)[c.biz_kind].name);  // §3.1 file-order join
            EXPECT_EQ(info->profit, static_cast<int>(c.biz_profit));
            EXPECT_EQ(info->bankrupt, c.biz_till < 0);
            EXPECT_EQ(info->type, static_cast<int>(c.kind_code));  // panel +0x1B0
            EXPECT(!info->empty);
            EXPECT_EQ(info->security, 0);  // runtime-only field: 0 at load (spec §3.2)
            EXPECT(info->security_text == "None");
            EXPECT_EQ(info->value, (*econ)[c.biz_kind].setup_cost);  // P2 placeholder
            if (named == 0)
                std::printf("  e.g. (%u,%u) kind=%u \"%s\" profit=%d\n",
                            static_cast<unsigned>(c.fine_col),
                            static_cast<unsigned>(c.fine_row),
                            static_cast<unsigned>(c.biz_kind), info->kind_name.c_str(),
                            info->profit);
            ++named;
        } else if (c.biz_kind == 0x80 && vacant < 1) {
            auto info = goc::game::make_cell_info(grid, *econ, c.fine_col, c.fine_row);
            EXPECT(info.has_value());
            if (info) {
                EXPECT(info->is_business);
                EXPECT(info->empty);
                // Spec §"kind mapping": kind 0x80 / out-of-table -> "(no business)".
                EXPECT(info->kind_name == "(no business)");
            }
            ++vacant;
        }
    }
    EXPECT(named > 0);
    if (vacant == 0)
        std::printf("  [note] no vacant (kind=0x80) master business in Scene1\n");
}

GOC_TEST(p2cell_cellinfo_type_oneliners) {
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    auto econ = load_econ();
    goc::data::EconomicsTable dummy;  // one-liner paths never touch the table
    const goc::data::EconomicsTable& e = econ ? *econ : dummy;

    // Substrings are chosen to be stable across the spec/impl casing difference
    // (impl says "you cannot make money", spec/original says "You cannot ...").
    bool got8 = false, got10 = false, got12 = false, got_road = false;
    for (int sn = 1; sn <= 9 && !(got8 && got10 && got12 && got_road); ++sn) {
        SceneLoad sl = load_scene_grid(sn);
        if (!sl.file_found || !sl.grid) continue;
        const goc::core::CityGrid& grid = *sl.grid;
        for (const auto& c : grid.cells()) {
            if (got8 && got10 && got12 && got_road) break;
            // Only link-free cells: resolve_master must leave them in place.
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            const char* want = nullptr;
            if (!got10 && c.type == 10) want = "outside the city limit";
            else if (!got8 && c.type == 8) want = "cannot make money";
            else if (!got12 && c.type == 12) want = "alley";
            else if (!got_road && c.cls == goc::core::CellClass::Road) want = "";
            else continue;

            auto info = goc::game::make_cell_info(grid, e, c.fine_col, c.fine_row);
            EXPECT(info.has_value());
            if (!info) continue;
            EXPECT(!info->is_business);
            EXPECT(!info->type_text.empty());
            if (want[0] != '\0') {
                EXPECT(contains(info->type_text, want));
                if (c.type == 10) got10 = true;
                else if (c.type == 8) got8 = true;
                else got12 = true;
            } else {
                // Roads carry a named card so the live popup can title them
                // (QA defect: every road click said "City ground").
                EXPECT(info->kind_name == "Street");
                EXPECT(info->type_text == "Just a city street.");
                got_road = true;
            }
            std::printf("  Scene%d (%u,%u) type=%u: \"%s\"\n", sn,
                        static_cast<unsigned>(c.fine_col), static_cast<unsigned>(c.fine_row),
                        static_cast<unsigned>(c.type), info->type_text.c_str());
        }
    }
    if (!got10) std::printf("  [note] no link-free type-10 cell found in Scenes 1-9\n");
    if (!got8) std::printf("  [note] no link-free type-8 cell found in Scenes 1-9\n");
    if (!got12) std::printf("  [note] no link-free type-12 cell found in Scenes 1-9\n");
    if (!got_road) std::printf("  [note] no link-free road cell found in Scenes 1-9\n");
}

// ---------------------------------------------------------------------------
// resolve_master (spec §1.4 types 3/9 redirect)
// ---------------------------------------------------------------------------

GOC_TEST(p2cell_resolve_master_terminal_and_idempotent) {
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    SceneLoad sl = load_scene_grid(1);
    if (!sl.file_found) { std::printf("  [skip] no Scene1.dat\n"); return; }
    EXPECT(sl.grid.has_value());
    if (!sl.grid) return;
    const goc::core::CityGrid& grid = *sl.grid;

    int secondaries = 0, terminal = 0, idempotent = 0, self_checked = 0;
    for (const auto& c : grid.cells()) {
        if (!c.is_business()) continue;
        if (c.master_col == 0xFFFF && c.master_row == 0xFFFF) {
            if (self_checked < 5) {
                // A master/standalone business resolves to itself.
                EXPECT(goc::game::resolve_master(grid, c) == &c);
                ++self_checked;
            }
            continue;
        }
        if (secondaries >= 300) continue;  // 300 secondaries is plenty of coverage
        ++secondaries;
        const goc::core::Cell* m = goc::game::resolve_master(grid, c);
        EXPECT(m != nullptr);
        if (m == nullptr) continue;
        if (m->master_col == 0xFFFF && m->master_row == 0xFFFF) {
            ++terminal;
        } else if (secondaries - terminal <= 3) {
            std::printf("    [chained master] (%u,%u) -> (%u,%u) -> (%u,%u)\n",
                        static_cast<unsigned>(c.fine_col), static_cast<unsigned>(c.fine_row),
                        static_cast<unsigned>(m->fine_col), static_cast<unsigned>(m->fine_row),
                        static_cast<unsigned>(m->master_col),
                        static_cast<unsigned>(m->master_row));
        }
        // Idempotency: resolving the resolved cell must be a fixed point.
        const goc::core::Cell* m2 = goc::game::resolve_master(grid, *m);
        EXPECT(m2 == m);
        if (m2 == m) ++idempotent;
    }
    EXPECT(secondaries > 0);  // Scene1 has multi-tile businesses
    EXPECT_EQ(terminal, secondaries);    // every master is itself link-free
    EXPECT_EQ(idempotent, secondaries);  // resolve(resolve(x)) == resolve(x)
    EXPECT(self_checked > 0);
    std::printf("  %d secondaries checked, %d terminal masters\n", secondaries, terminal);
}

GOC_TEST(p2cell_cellinfo_secondary_matches_master) {
    // Checklist §5.2: clicking any secondary tile of a multi-tile business must
    // produce the SAME panel data as clicking its master tile.
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    SceneLoad sl = load_scene_grid(1);
    if (!sl.file_found) { std::printf("  [skip] no Scene1.dat\n"); return; }
    EXPECT(sl.grid.has_value());
    if (!sl.grid) return;
    const goc::core::CityGrid& grid = *sl.grid;
    auto econ = load_econ();
    goc::data::EconomicsTable dummy;
    const goc::data::EconomicsTable& e = econ ? *econ : dummy;

    int compared = 0;
    for (const auto& c : grid.cells()) {
        if (!c.is_business()) continue;
        if (c.master_col == 0xFFFF && c.master_row == 0xFFFF) continue;
        const goc::core::Cell* m = goc::game::resolve_master(grid, c);
        if (m == &c) continue;  // broken-link fallback; covered by the grid test
        auto a = goc::game::make_cell_info(grid, e, c.fine_col, c.fine_row);
        auto b = goc::game::make_cell_info(grid, e, m->fine_col, m->fine_row);
        EXPECT(a.has_value() && b.has_value());
        if (!a || !b) continue;
        EXPECT(a->kind_name == b->kind_name);
        EXPECT_EQ(a->profit, b->profit);
        EXPECT_EQ(a->type, b->type);
        EXPECT_EQ(a->is_business, b->is_business);
        EXPECT_EQ(a->bankrupt, b->bankrupt);
        EXPECT_EQ(a->empty, b->empty);
        if (++compared >= 40) break;
    }
    EXPECT(compared > 0);
    std::printf("  %d secondary/master info pairs compared\n", compared);
}

// ---------------------------------------------------------------------------
// IsoView screen<->cell projection (spec §2)
// ---------------------------------------------------------------------------

GOC_TEST(p2cell_iso_roundtrip_spread) {
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    SceneLoad sl = load_scene_grid(1);
    if (!sl.file_found) { std::printf("  [skip] no Scene1.dat\n"); return; }
    EXPECT(sl.grid.has_value());
    if (!sl.grid) return;
    const goc::core::CityGrid& grid = *sl.grid;
    goc::assets::TileBank empty;      // screen_to_cell never touches tiles
    goc::assets::LocationsDat notpl;  // ... nor templates
    goc::present::IsoView view(grid, empty, notpl);
    goc::present::Framebuffer fb;
    fb.w = 800;
    fb.h = 600;

    const int fw = static_cast<int>(grid.fine_width());
    const int fh = static_cast<int>(grid.fine_height());
    std::vector<std::pair<int, int>> cells = {
        {0, 0}, {1, 0}, {0, 1}, {1, 1}, {2, 3}, {7, 5},           // near the origin
        {fw - 1, 0}, {0, fh - 1},                                  // far edges
        {fw - 1, fh - 1}, {fw - 2, fh - 1}, {fw - 1, fh - 2},      // max corner
        {fw - 2, fh - 2}, {fw / 2, fh / 2}, {fw / 3, (2 * fh) / 3},
    };
    for (int fc = 0; fc < fw; fc += 23)
        for (int fr = 0; fr < fh; fr += 17) cells.emplace_back(fc, fr);

    int total = 0, exact = 0;
    for (const auto& [fc, fr] : cells) {
        int gc = -999, gr = -999;
        const bool ok = roundtrip_centre(view, fb, fc, fr, 1.0f, gc, gr);
        EXPECT(ok);
        if (!ok) {
            std::printf("    [no hit] cell (%d,%d)\n", fc, fr);
            continue;
        }
        EXPECT(std::abs(gc - fc) <= 1 && std::abs(gr - fr) <= 1);
        ++total;
        if (gc == fc && gr == fr) ++exact;
    }
    // Zoomed camera exercises the (screen - view/2)/zoom + focus inverse too.
    const std::pair<int, int> zoom_cells[] = {{0, 0}, {fw / 2, fh / 2}, {fw - 1, fh - 1}};
    for (float z : {0.5f, 2.0f}) {
        for (const auto& [fc, fr] : zoom_cells) {
            int gc = -999, gr = -999;
            const bool ok = roundtrip_centre(view, fb, fc, fr, z, gc, gr);
            EXPECT(ok);
            if (ok) EXPECT(std::abs(gc - fc) <= 1 && std::abs(gr - fr) <= 1);
        }
    }
    std::printf("  %d/%d centre round-trips exact (grid %dx%d fine)\n", exact, total, fw, fh);
}

GOC_TEST(p2cell_iso_far_offmap_click_false) {
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    SceneLoad sl = load_scene_grid(1);
    if (!sl.file_found) { std::printf("  [skip] no Scene1.dat\n"); return; }
    EXPECT(sl.grid.has_value());
    if (!sl.grid) return;
    const goc::core::CityGrid& grid = *sl.grid;
    goc::assets::TileBank empty;
    goc::assets::LocationsDat notpl;
    goc::present::IsoView view(grid, empty, notpl);
    goc::present::Framebuffer fb;
    fb.w = 800;
    fb.h = 600;
    int gc = 0, gr = 0;

    // Focus the origin cell; the far top-left screen corner maps hundreds of cells
    // past the map's edge -> "outside the city".
    // (cell centres through IsoView::cell_centre_view
    // they were cell_to_iso + (48, 16).)
    goc::present::Camera cam;
    cam.pan(96.0f, -49.0f);  // centre of cell (0,0)
    EXPECT(!view.screen_to_cell(0.0f, 0.0f, fb, cam, gc, gr));

    // Focus the max corner; the far bottom-right screen corner is likewise outside.
    const int fw = static_cast<int>(grid.fine_width());
    const int fh = static_cast<int>(grid.fine_height());
    float sx = 0.0f, sy = 0.0f;
    goc::present::IsoView::cell_centre_view(fw - 1, fh - 1, sx, sy);
    goc::present::Camera cam2;
    cam2.pan(sx, sy);
    EXPECT(!view.screen_to_cell(static_cast<float>(fb.w - 1), static_cast<float>(fb.h - 1),
                                fb, cam2, gc, gr));
}

GOC_TEST(p2cell_iso_offmap_edge_strip_floor_rounding) {
    // Spec §2.2/§2.3 mandates floor(x + 0.5) rounding and explicitly forbids (int)
    // truncation, "which is wrong for negative iso coordinates left of the map
    // origin". A click whose nearest cell is off-map (fc or fr = -1) must return
    // false ("outside the city limit", checklist §5.1). With (int) truncation the
    // negative half-open cells around the origin would snap to border cells.
    //
    // RE-PINNED (same probes, same expectations; the focus moved):
    // the inverse is retail's 0x7381B0, wx = ix/2 - (iy + 49), wy = ix/2 +
    // (iy + 49), cell = floor(w / 96); cell (0,0)'s centre is view (96,-49)
    // (IsoView::cell_centre_view; it was taken as iso (48,16), 48 px left of
    // and 65 px below it).
    if (!have_install()) { std::printf("  [skip] no install\n"); return; }
    SceneLoad sl = load_scene_grid(1);
    if (!sl.file_found) { std::printf("  [skip] no Scene1.dat\n"); return; }
    EXPECT(sl.grid.has_value());
    if (!sl.grid) return;
    const goc::core::CityGrid& grid = *sl.grid;
    goc::assets::TileBank empty;
    goc::assets::LocationsDat notpl;
    goc::present::IsoView view(grid, empty, notpl);
    goc::present::Framebuffer fb;
    fb.w = 800;
    fb.h = 600;
    goc::present::Camera cam;
    cam.pan(96.0f, -49.0f);  // focus the centre of cell (0,0)
    int gc = -2, gr = -2;

    // 60 px straight up from the (0,0) centre: view (96,-109) -> map
    // (108,-12) -> fr = floor(-12/96) = -1 (off-map). Truncation would give
    // fr = 0 -> (1,0).
    bool ok = view.screen_to_cell(fb.w * 0.5f, fb.h * 0.5f - 60.0f, fb, cam, gc, gr);
    if (ok)
        std::printf("  [bug] off-map-top click snapped to (%d,%d): int truncation vs "
                    "floor(x+0.5), spec 2.3\n", gc, gr);
    EXPECT(!ok);

    // 130 px left: view (-34,-49) -> map (-17,-17) -> fc = floor(-17/96) = -1
    // (off-map). Truncation would give fc=0 -> snaps to the border column.
    ok = view.screen_to_cell(fb.w * 0.5f - 130.0f, fb.h * 0.5f, fb, cam, gc, gr);
    if (ok)
        std::printf("  [bug] off-map-left click snapped to (%d,%d): int truncation vs "
                    "floor(x+0.5), spec 2.3\n", gc, gr);
    EXPECT(!ok);
}

// ---------------------------------------------------------------------------
// Coverage summary (12 GOC_TEST cases, prefix p2cell_):
//  - format_money: exact strings for 0, negatives, the 1,000 boundary and INT_MAX,
//    plus structural sign/'$'/3-digit-grouping validation over ~340 deterministic
//    values (INT_MIN skipped: 32-bit `long` negation in the impl is UB for it).
//  - security_label: all tier boundaries 0,1,4,5,8,9,14,15.
//  - CityGrid section-2 capture on Scenes 1..10: business cells with valid kinds
//    (<171) exist, every kind names a real Economics row, master links stay inside
//    the 5x5 block and resolve to an in-grid cell (all ten stock scenes
//    asserted); master-points-at-non-business and links on
//    non-business cells are counted and printed (informational, not asserted).
//  - make_cell_info: nullopt for out-of-grid coords (negative/overflow/just-past-
//    edge); business masters join econ[biz_kind].name with profit/till/type/value
//    passthrough; vacant (0x80) businesses; type 8/10/12 one-liners and the
//    named "Street" card for roads.
//  - resolve_master: secondaries resolve to link-free (terminal) masters,
//    idempotent, masters/standalones self-resolve; secondary and master CellInfo
//    are field-identical (checklist §5.2).
//  - IsoView: cell_centre_view -> screen_to_cell centre round-trip within ±1 over
//    corners/edges/a 23x17 lattice at zoom 0.5/1/2; far off-map clicks -> false.
//  - KNOWN-FAIL (intentional): p2cell_iso_offmap_edge_strip_floor_rounding encodes
//    spec §2.3 floor(x+0.5) semantics; the impl's static_cast<int> truncation snaps
//    clicks just outside the left/top map edges onto border cells.
// ---------------------------------------------------------------------------
