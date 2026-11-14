// The headless dump drivers (app_dumps.h), moved verbatim out of
// app.cpp (the --dump-citygen writer from generate_scene, the --dump-help
// print, the --dump-portraits sheet, the --dump-menu page-token parse).
#include "game/app_dumps.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "assets/heads/heads.h"
#include "core/map/city_gen.h"
#include "game/app.h"
#include "game/ui/fb_rgba.h"
#include "game/ui/scaled_blit.h"
#include "present/views/iso_view.h"
#include "util/png.h"

namespace goc::game {

bool tooling_launch(const AppConfig& cfg) {
    return !cfg.dump_png.empty() || !cfg.dump_menu_png.empty() ||
           !cfg.dump_clipboard_png.empty() ||
           !cfg.dump_portraits_png.empty() || !cfg.dump_citygen.empty() ||
           cfg.dump_help_topic >= 0 || !cfg.qa_script.empty() ||
           cfg.autoplay || cfg.max_frames > 0;
}

bool write_citygen_dump(const std::string& path,
                        const core::CityGenParams& params,
                        const core::CityGenResult& result) {
    // Machine-readable block map for the Python oracle
    // (check): one line per block.
#ifdef _MSC_VER
    std::FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "w") != 0) f = nullptr;
#else
    std::FILE* f = std::fopen(path.c_str(), "w");
#endif
    if (!f) return false;
    std::fprintf(f, "seed %u w %d h %d layout %d\n", params.seed,
                 params.width, params.height, result.layout);
    std::fprintf(f, "centre %d %d\n", result.centre_bx, result.centre_by);
    std::fprintf(f, "rail %d station %d\n", result.rail_col,
                 result.station_row);
    std::fprintf(f, "avenues %d %d %d %d / %d %d %d %d\n",
                 result.avenue_cols[0], result.avenue_cols[1],
                 result.avenue_cols[2], result.avenue_cols[3],
                 result.avenue_rows[0], result.avenue_rows[1],
                 result.avenue_rows[2], result.avenue_rows[3]);
    for (const core::CityGenPoi& q : result.pois)
        std::fprintf(f, "poi %d %d %d\n", q.content, q.bx, q.by);
    std::fprintf(f, "vertices %zu\n", result.vertex_slots.size());
    const core::CityGrid& gg = result.grid;
    for (std::uint32_t by = 0; by < gg.height(); ++by) {
        for (std::uint32_t bx = 0; bx < gg.width(); ++bx) {
            const std::size_t blk =
                static_cast<std::size_t>(by) * gg.width() + bx;
            std::fprintf(f, "b %u %u %u %u\n", bx, by, gg.block_zone(blk),
                         gg.cells()[blk * 25 + 12].land_value);
        }
    }
    // QA rider: the civic purchasables (type-6 warehouses / type-7
    // charities with sub-kind) so scripted raw clicks can aim at Buy
    // Premises targets on generated cities without pixel archaeology.
    for (const core::Cell& c : gg.cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type == 6)
            std::fprintf(f, "civic 6 %u %u -\n", c.fine_col, c.fine_row);
        else if (c.type == 7)
            std::fprintf(f, "civic 7 %u %u %d\n", c.fine_col, c.fine_row,
                         gg.charity_subkind(c.fine_col, c.fine_row));
    }
    std::fclose(f);
    std::printf("[citygen] block map -> %s\n", path.c_str());
    return true;
}

void print_help_topic(const std::vector<std::string>& topics, int topic) {
    if (topic >= 0 && static_cast<std::size_t>(topic) < topics.size() &&
        !topics[static_cast<std::size_t>(topic)].empty()) {
        std::printf("[help] topic %d:\n%s\n", topic,
                    topics[static_cast<std::size_t>(topic)].c_str());
    } else {
        // 0x589F90's own miss string.
        std::printf("[help] topic %d: Sorry, No help available on this "
                    "topic.\n",
                    topic);
    }
}

int write_portrait_sheet(const assets::HeadsCatalog& heads,
                         const std::string& path) {
    const int cell = 64, cols = 8;
    const int n = static_cast<int>(heads.heads().size());
    // Gender-correct outfits (QA P2a): forcing the male gang-suit class 6
    // onto female heads rolls the female wardrobe's only class-6 pool -
    // the msf.spr blouses, whose authored black lavaliere neck-ribbon
    // reads as a "9"/"P" glyph at 64px (art verified against the 800-res
    // msf.spr). In-game females are citizens (occ 0x1C/0x1D -> class 1),
    // so dress them that way here.
    std::vector<char> is_female(heads.heads().size(), 0);
    for (const auto& g : heads.categories())
        for (std::uint32_t fh : g.female_heads)
            if (fh < is_female.size()) is_female[fh] = 1;
    const int rows = (n + cols - 1) / cols;
    present::Framebuffer pfb;
    pfb.w = cols * (cell + 2);
    pfb.h = rows * (cell + 2);
    pfb.px.assign(static_cast<std::size_t>(pfb.w) * pfb.h,
                  goc::assets::Rgba{24, 24, 28, 255});
    for (int i = 0; i < n; ++i) {
        assets::Appearance a;
        a.head = static_cast<std::uint32_t>(i);
        a.outfit_class = is_female[static_cast<std::size_t>(i)] ? 1 : 6;
        a.seed = 1 + static_cast<std::uint32_t>(i);
        const assets::Sprite pt = heads.compose(a, cell);
        if (pt.w <= 0) continue;
        ui::draw_sprite_scaled(pfb, pt, (i % cols) * (cell + 2),
                               (i / cols) * (cell + 2), cell, cell);
    }
    const std::vector<std::uint8_t> prgba = ui::fb_to_rgba(pfb, false);
    util::write_png_rgba(path, pfb.w, pfb.h, prgba);
    std::printf("[app] dumped %d portraits to %s\n", n, path.c_str());
    return n;
}

MenuDumpPage parse_menu_dump_page(const std::string& token) {
    MenuDumpPage d;
    if (token == "scenarios") d.page = MenuPage::Scenarios;
    else if (token == "scenarios1") {
        // R5 verification: first scenario row selected so the description
        // panel renders in the dump. (Row 0 = the first authored scenario
        // since the wave-11 R2 list purge — the generated-city start moved
        // to the New Game page.)
        d.page = MenuPage::Scenarios;
        d.sel = 0;
    }
    else if (token.rfind("load", 0) == 0) {
        // "load" / "loadN": N = selected row, so the retail-slot peek panel
        // renders in the dump (the scenarios1 pattern).
        d.page = MenuPage::LoadGame;
        if (token.size() > 4) d.sel = std::clamp(token[4] - '0', 0, 9);
    }
    else if (token == "hof") d.page = MenuPage::HallOfFame;
    else if (token == "hof2") {
        d.page = MenuPage::HallOfFame;
        d.hof_page = 1;
    }
    else if (token == "newgame") d.page = MenuPage::NewGame;
    else if (token == "details") d.page = MenuPage::ChangeDetails;
    else if (token == "options") d.page = MenuPage::GameOptions;
    else if (token == "shortgame") d.page = MenuPage::ShortGame;
    else if (token == "advanced") d.page = MenuPage::AdvancedOptions;
    else if (token == "tutorials") d.page = MenuPage::Tutorials;
    else if (token == "tutorials1") {
        // First tutorial row selected -> desc panel + Load enabled.
        d.page = MenuPage::Tutorials;
        d.sel = 0;
    }
    else if (token.rfind("briefing", 0) == 0) {
        // "briefing" / "briefingN": slide N of the Tutorial1 deck with the
        // narration gate already open (headless dumps have no audio; the
        // armed state is the button-bearing frame).
        d.page = MenuPage::Briefing;
        d.briefing = 0;
        if (token.size() > 8) d.briefing = std::atoi(token.c_str() + 8);
    }
    return d;
}

}  // namespace goc::game
