// Retail orders-book VERB-PICKER pins (wave-7 verb-picker surface lane).
//
// Pins the finisher strip records + this lane's +5344
// resolution against ui/verb_picker.h, and (install-gated, the
// test_assets policy) against the shipped LieutenantsRightScreen.spr /
// LieutenantsLeftScreen.spr frame directories and the Tooltips.dat
// caption rows the verb identities join through.
//
// THE RESOLVED DATUM: book+5344 (the strip-variant pick) is the selected
// ORDER-CATEGORY tab, not a unit kind — 0x5E5E70 maps widget ids
// 729..732 to `+5336 = +5344 = id − 729`; 0x5B5340 re-selects the same
// pair per existing order; 0x5B1D70 computes the retail UI order id as
// base[variant] + item with bases {1,8,13,18}.
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "game/ui/verb_picker.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using namespace goc;
namespace ui = goc::game::ui;

namespace {

std::optional<assets::SpriteBank> load_iface_bank(const char* name) {
    std::error_code ec;
    const fs::path pal_p = fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal";
    const fs::path spr_p =
        fs::path(GOC_GAME_ROOT) / "Graphics" / "Interface" / "640" / name;
    if (!fs::exists(pal_p, ec) || !fs::exists(spr_p, ec)) return std::nullopt;
    auto pal = assets::Palette::load_jasc(pal_p.string());
    if (!pal) return std::nullopt;
    return assets::SpriteBank::load(spr_p.string(), *pal);
}

// Tooltips.{idx,dat} rows (the recode's verified index format: u16 count,
// u32 pad, then count x {u16 offset, u16 length}).
std::vector<std::string> load_tooltips() {
    std::error_code ec;
    const fs::path ip = fs::path(GOC_GAME_ROOT) / "Help" / "tooltips.idx";
    const fs::path dp = fs::path(GOC_GAME_ROOT) / "Help" / "tooltips.dat";
    std::vector<std::string> rows;
    if (!fs::exists(ip, ec) || !fs::exists(dp, ec)) return rows;
    std::ifstream fi(ip, std::ios::binary), fd(dp, std::ios::binary);
    std::vector<char> idx((std::istreambuf_iterator<char>(fi)),
                          std::istreambuf_iterator<char>());
    std::vector<char> dat((std::istreambuf_iterator<char>(fd)),
                          std::istreambuf_iterator<char>());
    if (idx.size() < 6) return rows;
    std::uint16_t cnt = 0;
    std::memcpy(&cnt, idx.data(), 2);
    for (std::uint16_t i = 0; i < cnt; ++i) {
        const std::size_t rec = 6 + 4u * i;
        if (rec + 4 > idx.size()) break;
        std::uint16_t off = 0, len = 0;
        std::memcpy(&off, idx.data() + rec, 2);
        std::memcpy(&len, idx.data() + rec + 2, 2);
        if (static_cast<std::size_t>(off) + len <= dat.size())
            rows.emplace_back(dat.data() + off, len);
        else
            rows.emplace_back();
    }
    return rows;
}

}  // namespace

// ---- the four strip-record variants (finisher table) --------
GOC_TEST(verb_picker_strip_variants_pin) {
    // {base fr, lit run, cover run, count} exactly as decoded from the
    // right-page-common table records +286+16k (both resolution sets).
    static const struct { std::size_t base, lit, cover; int n; } kPins[4] = {
        {28, 93, 100, 7}, {29, 30, 36, 5}, {42, 43, 48, 5}, {53, 54, 60, 6}};
    for (int k = 0; k < 4; ++k) {
        const ui::VerbCat& c = ui::kVerbCats[k];
        EXPECT_EQ(c.base_fr, kPins[k].base);
        EXPECT_EQ(c.lit_fr, kPins[k].lit);
        EXPECT_EQ(c.cover_fr, kPins[k].cover);
        EXPECT_EQ(c.count, kPins[k].n);
    }
    // Shared geometry: (324,43), offsTab-3 column (x 26, y 6+34i).
    EXPECT_EQ(ui::kVerbStripX, 324);
    EXPECT_EQ(ui::kVerbStripY, 43);
    EXPECT_EQ(ui::kVerbSlotX, 26);
    EXPECT_EQ(ui::verb_slot_y(0), 6);
    EXPECT_EQ(ui::verb_slot_y(6), 6 + 34 * 6);
    // Widget-id model: verb slots 743+i, category tabs 729+k.
    EXPECT_EQ(ui::kVerbIdBase, 743);
    EXPECT_EQ(ui::kCatIdBase, 729);
}

// ---- the +5344 resolution invariant ------------------------------------
GOC_TEST(verb_picker_5344_category_model) {
    // The retail UI order id is base[variant] + item with bases
    // {1,8,13,18} (0x5B1D70) — the strips ARE the four order categories,
    // and 0x5B5340's per-order re-selection confirms every pair.
    static const int kUiBase[4] = {1, 8, 13, 18};
    for (int k = 0; k < 4; ++k) {
        const ui::VerbCat& c = ui::kVerbCats[k];
        for (int i = 0; i < c.count; ++i)
            EXPECT_EQ(static_cast<int>(c.verbs[i].ui_id), kUiBase[k] + i);
    }
    // Category tab captions: Tooltips rows 152..155 (Business Orders /
    // Personnel Orders / Minor Crimes / Violent Crimes).
    for (int k = 0; k < 4; ++k)
        EXPECT_EQ(static_cast<int>(ui::kVerbCats[k].caption), 152 + k);
    // Left tab-strip pins: (243,44), offsTab-2 slots, LieutLeft frames
    // 83 base / 53+i lit / 57+i cover.
    EXPECT_EQ(ui::kCatColX, 243);
    EXPECT_EQ(ui::kCatColY, 44);
    EXPECT_EQ(ui::kCatSlotX, 17);
    EXPECT_EQ(ui::kCatSlotY[0], 38);
    EXPECT_EQ(ui::kCatSlotY[3], 141);
    EXPECT_EQ(ui::kCatBaseFr, static_cast<std::size_t>(83));
    EXPECT_EQ(ui::kCatLitFr, static_cast<std::size_t>(53));
    EXPECT_EQ(ui::kCatCoverFr, static_cast<std::size_t>(57));
}

// ---- verb -> sim-kind mapping (the 0x5B3892 translation joins) ----------
GOC_TEST(verb_picker_kind_mapping) {
    // Every (ui_id, sim kind) pair of the 44-case switch that lands in the
    // four strips. Caption rows: the UI-enum-ordered runs 382+id (ids 1-7)
    // and 383+id (ids 8-12) plus the Minor/Violent runs 181+/187+.
    static const struct {
        int k, i, kind, ui_id, caption;
    } kJoins[] = {
        {0, 0, 0x06, 1, 383},  {0, 1, 0x09, 2, 384},  {0, 2, 0x02, 3, 385},
        {0, 3, 0x07, 4, 386},  {0, 4, 0x05, 5, 387},  {0, 5, 0x1F, 6, 388},
        {0, 6, 0x08, 7, 389},  {1, 0, 0x01, 8, 391},  {1, 1, 0x0E, 9, 392},
        {1, 2, 0x0C, 10, 393}, {1, 3, 0x0F, 11, 394}, {1, 4, 0x00, 12, 395},
        {2, 0, 0x11, 13, 181}, {2, 1, 0x13, 14, 182}, {2, 2, 0x12, 15, 183},
        {2, 3, 0x15, 16, 184}, {2, 4, 0x14, 17, 185}, {3, 0, 0x1B, 18, 187},
        {3, 1, 0x18, 19, 188}, {3, 2, 0x1C, 20, 189}, {3, 3, 0x19, 21, 190},
        {3, 4, 0x1A, 22, 191}, {3, 5, 0x17, 23, 192},
    };
    for (const auto& j : kJoins) {
        const ui::BookVerb& v = ui::kVerbCats[j.k].verbs[j.i];
        EXPECT_EQ(static_cast<int>(v.kind), j.kind);
        EXPECT_EQ(static_cast<int>(v.ui_id), j.ui_id);
        EXPECT_EQ(static_cast<int>(v.caption), j.caption);
    }
    // Person-target verbs mirror the map-pick person switch set.
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < ui::kVerbCats[k].count; ++i) {
            const ui::BookVerb& v = ui::kVerbCats[k].verbs[i];
            const bool person = v.kind == 0x11 || v.kind == 0x13 ||
                                v.kind == 0x14 || v.kind == 0x18 ||
                                v.kind == 0x1A;
            EXPECT_EQ(v.person_target, person);
        }
}

// ---- the Explore book row (the v0.13.69 residual, item 1) ----
GOC_TEST(verb_picker_explore_row) {
    // Explore = UI id 10, caption row 393, sim kind 0x0C — Personnel
    // Orders (k=1) item 2, an area order (map pick).
    const ui::BookVerb& v = ui::kVerbCats[1].verbs[2];
    EXPECT_EQ(static_cast<int>(v.kind), 0x0C);
    EXPECT_EQ(static_cast<int>(v.ui_id), 10);
    EXPECT_EQ(static_cast<int>(v.caption), 393);
    EXPECT(v.needs_target);
    EXPECT(!v.person_target);
    EXPECT_EQ(std::string(v.name), std::string("Explore"));
}

// ---- shipped-asset joins (install-gated; skip-green when absent) --------
GOC_TEST(verb_picker_asset_frames) {
    auto right = load_iface_bank("LieutenantsRightScreen.spr");
    if (!right) { std::printf("  (no install - skip)\n"); return; }
    // Every variant's base plate is the tall strip column (~55x413) and
    // its lit/cover runs are 36x36 / 34x34 item faces.
    for (int k = 0; k < 4; ++k) {
        const ui::VerbCat& c = ui::kVerbCats[k];
        EXPECT(c.base_fr < right->size());
        EXPECT(c.lit_fr + static_cast<std::size_t>(c.count) <= right->size());
        EXPECT(c.cover_fr + static_cast<std::size_t>(c.count) <=
               right->size());
        const assets::Sprite& base = (*right)[c.base_fr];
        EXPECT(base.w >= 54 && base.w <= 56);
        EXPECT_EQ(base.h, 413);
        for (int i = 0; i < c.count; ++i) {
            const assets::Sprite& lit =
                (*right)[c.lit_fr + static_cast<std::size_t>(i)];
            const assets::Sprite& cov =
                (*right)[c.cover_fr + static_cast<std::size_t>(i)];
            EXPECT_EQ(lit.w, 36);
            EXPECT_EQ(lit.h, 36);
            EXPECT_EQ(cov.w, 34);
            EXPECT_EQ(cov.h, 34);
        }
    }
    auto left = load_iface_bank("LieutenantsLeftScreen.spr");
    if (left) {
        const assets::Sprite& plate = (*left)[ui::kCatBaseFr];
        EXPECT_EQ(plate.w, 71);
        EXPECT_EQ(plate.h, 412);
        for (int i = 0; i < 4; ++i) {
            EXPECT_EQ((*left)[ui::kCatLitFr + static_cast<std::size_t>(i)].w,
                      36);
            EXPECT_EQ(
                (*left)[ui::kCatCoverFr + static_cast<std::size_t>(i)].w, 34);
        }
    }
}

GOC_TEST(verb_picker_caption_joins) {
    auto rows = load_tooltips();
    if (rows.empty()) { std::printf("  (no install - skip)\n"); return; }
    // The caption rows carry the verb names the tables claim (the
    // fallback literals are byte-copies of the shipped rows).
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < ui::kVerbCats[k].count; ++i) {
            const ui::BookVerb& v = ui::kVerbCats[k].verbs[i];
            EXPECT(v.caption < rows.size());
            if (v.caption < rows.size())
                EXPECT_EQ(rows[v.caption], std::string(v.name));
        }
    // The four category-tab captions.
    static const char* kCat[4] = {"Business Orders", "Personnel Orders",
                                  "Minor Crimes", "Violent Crimes"};
    for (int k = 0; k < 4; ++k) {
        const std::uint16_t row = ui::kVerbCats[k].caption;
        EXPECT(row < rows.size());
        if (row < rows.size()) EXPECT_EQ(rows[row], std::string(kCat[k]));
    }
    // The one-row shift datum: row 390 is the blank between
    // the 382+id run (ids 1-7) and the 383+id run (ids 8-12).
    EXPECT(rows.size() > 395);
    if (rows.size() > 395) EXPECT_EQ(rows[390], std::string());
}
