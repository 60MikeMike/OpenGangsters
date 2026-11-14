// Planning-book tests: the book-map zoom model
// (ui/book_map.h — retail scrolled tile-view levels; wave-22: the armed
// -click zoom grading that carries the retail two-stage ground pick, and
// the drag/key pan clamp contract), and the U1 location-formatting
// contract (World::location_text = the 0x60C590 street grammar; no raw
// cell references reach a player surface).
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/person_chip.h"
#include "game/ui/watch_window.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;
using goc::game::StageTargetClass;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f),
              std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// True when the string looks like a raw cell pair ("... 102,57" / "Cell ..."):
// the U1 contract bans both from player-facing location lines.
bool looks_like_raw_cell(const std::string& s) {
    if (s.find("Cell") != std::string::npos) return true;
    const std::size_t comma = s.find(',');
    if (comma == std::string::npos || comma == 0 || comma + 1 >= s.size())
        return false;
    return std::isdigit(static_cast<unsigned char>(s[comma - 1])) != 0 &&
           std::isdigit(static_cast<unsigned char>(s[comma + 1])) != 0;
}

}  // namespace

// The book map's two levels: City Plan and Rooftop.
GOC_TEST(book_map_zoom_ladder) {
    using goc::game::ui::book_map_zoom;
    using goc::game::ui::kBookMapBlockZoom;
    using goc::game::ui::kBookMapPlanZoom;
    // The two retail views, no fit rung.
    EXPECT(book_map_zoom(1) == kBookMapBlockZoom);
    EXPECT(book_map_zoom(2) == kBookMapPlanZoom);
    // Scale identities: a block spans 32 px at City Plan, a cell 20 at Rooftop.
    EXPECT(std::abs(kBookMapBlockZoom * 480.0f - 32.0f) < 0.001f);
    EXPECT(std::abs(kBookMapPlanZoom * 96.0f - 20.0f) < 0.001f);
}

// Armed-click zoom grading (wave-22, ui/book_map.h): the retail two-stage
// ground pick (a City-Plan click zooms to Rooftop; the Rooftop click
// stages).
GOC_TEST(book_map_pick_zoom_grading) {
    using goc::game::ui::book_pick_zoom_step;
    // Ground keeps the retail two-stage: City Plan -> Rooftop, stage at 2.
    EXPECT_EQ(book_pick_zoom_step(StageTargetClass::Ground, 1), 2);
    EXPECT_EQ(book_pick_zoom_step(StageTargetClass::Ground, 2), -1);
    // Building/person picks stage from City Plan (22) and Rooftop.
    EXPECT_EQ(book_pick_zoom_step(StageTargetClass::KnownBuilding, 1), -1);
    EXPECT_EQ(book_pick_zoom_step(StageTargetClass::KnownBuilding, 2), -1);
    EXPECT_EQ(book_pick_zoom_step(StageTargetClass::Person, 1), -1);
    EXPECT_EQ(book_pick_zoom_step(StageTargetClass::Person, 2), -1);
}

// Book-map pan clamp (wave-22, ui/book_map.h): the RMB-drag / held-arrow
// pan contract — screen-px deltas scale by 1/zoom, an off-diamond focus
// snaps back to the nearest fine cell (the extent box's corner triangles
// are void), the focus keeps half a viewport inside the extent, and an
// axis whose viewport outsizes the map pins to centre.
// The card's portrait + slip records and the job card's furniture, read
// from the tables at 0x7A5AD6 / 0x7AA7C6 and 0x7A7F58 / 0x7ACC48.
GOC_TEST(card_portrait_and_jobcard_records) {
    namespace ui = goc::game::ui;
    EXPECT_EQ(ui::kBCardPort.x6, 47);
    EXPECT_EQ(ui::kBCardPort.y6, 62);
    EXPECT_EQ(ui::kBCardPort.x8, 59);
    EXPECT_EQ(ui::kBCardPort.y8, 73);
    EXPECT_EQ(ui::kBCardSlip.x6, 37);
    EXPECT_EQ(ui::kBCardSlip.y8, 69);
    EXPECT_EQ(ui::kBJcConfirm.x8, 277);
    EXPECT_EQ(ui::kBJcConfirm.y8, 291);
    EXPECT_EQ(ui::kBJcMen.x6, 116);
    EXPECT_EQ(ui::kBJobLine[0].x8, 77);
    EXPECT_EQ(ui::kBJobLine[3].y8, 276);
    EXPECT_EQ(ui::kRosterPieY8[7], 536);
}

// The page's flat transform round-trips a cell through window px at the
// book's fractional scales, and the record rects are the active rung's.
GOC_TEST(book_map_proj_roundtrip) {
    namespace ui = goc::game::ui;
    for (float sc : {1.0f, 1.40625f, 2.0f}) {
        for (int lvl : {1, 2}) {
            ui::BookMapProj pj;
            pj.zoom = ui::book_map_zoom(lvl);
            pj.s = sc;
            pj.cam_x = 100;
            pj.cam_y = 64;
            for (int c = 0; c < 200; c += 7) {
                const float wx = ui::book_cell_world(c);
                EXPECT_EQ(pj.cell_x(pj.px_x(wx)), c);
                EXPECT_EQ(pj.cell_y(pj.px_y(wx)), c);
            }
        }
    }
    EXPECT_EQ(ui::kBMapRight.x8, 410);
    EXPECT_EQ(ui::kBMapRight.w8, 335);
    EXPECT_EQ(ui::kBMapRight.h6, 419);
    EXPECT_EQ(ui::kBMapSpread.w8, 689);
}

GOC_TEST(book_map_qol_helpers) {
    using goc::game::ui::book_backout_step;
    using goc::game::ui::book_miss_navigates;
    using goc::game::ui::book_snap_radius;
    using goc::game::ui::book_zoom_recentre;
    // Cursor-anchored recentre: the world point under the cursor (w = c +
    // off/s) is invariant across the scale change.
    const float c0 = 5000.0f, off = 130.0f;
    const float s0 = 32.0f / 480.0f, s1 = 20.0f / 96.0f;
    const float c1 = book_zoom_recentre(c0, off, s0, s1);
    EXPECT(std::abs((c0 + off / s0) - (c1 + off / s1)) < 0.01f);
    // Zoom OUT anchors the same identity in reverse.
    const float c2 = book_zoom_recentre(c1, off, s1, s0);
    EXPECT(std::abs(c2 - c0) < 0.01f);
    // Degenerate scales are inert.
    EXPECT(book_zoom_recentre(c0, off, 0.0f, s1) == c0);
    EXPECT(book_zoom_recentre(c0, off, s0, 0.0f) == c0);
    // Miss grading: City Plan misses navigate, Rooftop misses stay real
    // denies, the intel deny keeps its teaching line at every level.
    EXPECT(book_miss_navigates(1, false));
    EXPECT(!book_miss_navigates(2, false));
    EXPECT(!book_miss_navigates(1, true));
    EXPECT(!book_miss_navigates(2, true));
    // Snap radius: Rooftop-level only (below it, misses navigate).
    EXPECT_EQ(book_snap_radius(0), 0);
    EXPECT_EQ(book_snap_radius(1), 0);
    EXPECT_EQ(book_snap_radius(2), 2);
    // Back-out ladder: staged -> re-pick (2), armed -> disarm (1),
    // nothing armed -> the caller's own close (0).
    EXPECT_EQ(book_backout_step(true, true), 2);
    EXPECT_EQ(book_backout_step(true, false), 1);
    EXPECT_EQ(book_backout_step(false, false), 0);
    EXPECT_EQ(book_backout_step(false, true), 0);
}

// Stuck-deny regression (the wave-22 cursor/click agreement): armed-hover
// liveness == "the armed click ACTS here" across the class x level matrix.
// Deny survives only where the click really refuses — void picks at City
// Plan/Rooftop (non-ground), intel denies, and Rooftop true misses. The
// pre-fix hover gate ran the exact-stage test at every rung, so the whole
// City Plan / overview read as one deny plate while a building/person verb
// was armed (the user's "locked cursor all the time" planning screen).
GOC_TEST(book_hover_live_matrix) {
    using goc::game::StageTargetClass;
    using goc::game::ui::book_hover_live;
    const auto G = StageTargetClass::Ground;
    const auto B = StageTargetClass::KnownBuilding;
    const auto P = StageTargetClass::Person;
    // Ground: City Plan zooms (void corners grade too); Rooftop stages
    // on-diamond only.
    EXPECT(book_hover_live(G, 1, false, false, false, false, false));
    EXPECT(book_hover_live(G, 1, true, false, false, false, false));
    EXPECT(book_hover_live(G, 2, true, false, false, false, false));
    EXPECT(!book_hover_live(G, 2, false, false, false, false, false));
    // Building at City Plan: stage-ok lives; a generic miss NAVIGATES
    // (live); the intel deny and the void pick stay deny.
    EXPECT(book_hover_live(B, 1, true, true, false, false, false));
    EXPECT(book_hover_live(B, 1, true, false, false, false, false));
    EXPECT(!book_hover_live(B, 1, true, false, true, false, false));
    EXPECT(!book_hover_live(B, 1, false, false, false, false, false));
    // Building at Rooftop: the exact stage or the r=2 edge snap lives;
    // true misses deny (intel or not — no navigation at full zoom).
    EXPECT(book_hover_live(B, 2, true, true, false, false, false));
    EXPECT(book_hover_live(B, 2, true, false, false, false, true));
    EXPECT(!book_hover_live(B, 2, true, false, false, false, false));
    EXPECT(!book_hover_live(B, 2, true, false, true, false, false));
    // Person: an in-range pick lives at plan + rooftop; out-of-range
    // navigates at plan (live) but denies at rooftop; the intel deny
    // denies at plan; void picks deny.
    EXPECT(book_hover_live(P, 1, true, false, false, true, false));
    EXPECT(book_hover_live(P, 2, true, false, false, true, false));
    EXPECT(book_hover_live(P, 1, true, false, false, false, false));
    EXPECT(!book_hover_live(P, 1, true, false, true, false, false));
    EXPECT(!book_hover_live(P, 2, true, false, false, false, false));
    EXPECT(!book_hover_live(P, 1, false, false, false, false, false));
}

// U1 location formatting: the public location_text is the street composer —
// street-grammar forms on a stock scene, never "Cell x,y" / bare cell pairs,
// and out-of-range coordinates degrade to "Unknown" (not a coordinate echo).
GOC_TEST(location_text_street_grammar) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int checked = 0, street_forms = 0;
    for (int fr = 10; fr < 150; fr += 23)
        for (int fc = 10; fc < 190; fc += 17) {
            const std::string s = w->location_text(fc, fr);
            EXPECT(!s.empty());
            EXPECT(!looks_like_raw_cell(s));
            ++checked;
            if (s.rfind("On ", 0) == 0 || s.rfind("In ", 0) == 0 ||
                s.find("corner") != std::string::npos ||
                s.find("between") != std::string::npos ||
                s.find(" by ") != std::string::npos)
                ++street_forms;
        }
    std::printf("  %d cells checked, %d street forms\n", checked,
                street_forms);
    EXPECT(checked > 0);
    // Scene1 ships full street names — the street grammar must dominate.
    EXPECT(street_forms >= checked * 3 / 4);
    EXPECT_EQ(w->location_text(-5, 4), std::string("Unknown"));
    EXPECT_EQ(w->location_text(4, -5), std::string("Unknown"));
}

// / L1-15: the 0x60C590 street arm's terrain forms, keyed on the
// block's +0x64 zone dword — staged by re-zoning one Scene1 block in place.
GOC_TEST(location_text_full_street_grammar_0x60C590) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& g = const_cast<goc::core::CityGrid&>(*w->grid());
    const auto& sv = g.street_names_vertical();
    const auto& sh = g.street_names_horizontal();
    const int bx = 3, by = 2;   // an interior block (top-left quadrant)
    EXPECT(static_cast<int>(g.width()) > 2 * bx &&
           static_cast<int>(g.height()) > 2 * by);
    EXPECT(sv.size() > static_cast<std::size_t>(bx + 1) &&
           sh.size() > static_cast<std::size_t>(by + 1));
    const std::size_t blk = static_cast<std::size_t>(bx) +
                            static_cast<std::size_t>(by) * g.width();
    const std::uint32_t saved = g.block_zone(blk);
    const std::string C0 = sv[bx], C1 = sv[bx + 1], R0 = sh[by],
                      R1 = sh[by + 1];
    const auto at = [&](std::uint32_t zone, int cr, int rr) {
        g.set_block_zone(blk, zone);
        return w->location_text(bx * 5 + cr, by * 5 + rr);
    };
    EXPECT_EQ(at(0x25, 1, 2), "On " + C0 + " bridge");
    EXPECT_EQ(at(0x25, 0, 4), "On " + C0 + " bridge by " + R1);
    EXPECT_EQ(at(0x28, 2, 1), std::string("On PACIFIC railroad bridge"));
    EXPECT_EQ(at(0x27, 2, 2), "On PACIFIC railroad between " + R0 + " & " + R1);
    EXPECT_EQ(at(0x13, 1, 2), "the BROOKLYN river between " + R0 + " & " + R1);
    EXPECT_EQ(at(0x14, 2, 2), "the BROOKLYN river between " + C0 + " & " + C1);
    EXPECT_EQ(at(0x14, 2, 0), "On " + R0 + " between " + C0 + " & " + C1 +
                                  " by the BROOKLYN river");
    EXPECT_EQ(at(0x15, 0, 4), "the corner of " + C0 + " & " + R1 +
                                  " by the BROOKLYN river");
    EXPECT_EQ(at(0x1C, 2, 2), "In LINCOLN park between " + R0 + ", " + C0 +
                                  ", " + R1 + " & " + C1);
    EXPECT_EQ(at(0x22, 4, 3), "On " + R0 + " by " + C1);
    // The plain-street default (zone 0 is no terrain kind).
    EXPECT_EQ(at(0, 2, 2), "the center of " + C0 + ", " + R0 + ", " + C1 +
                               " & " + R1);
    EXPECT_EQ(at(0, 0, 0), "On the corner of " + C0 + " & " + R0);
    EXPECT_EQ(at(0, 4, 2), "On " + C1 + " between " + R0 + " & " + R1);
    g.set_block_zone(blk, saved);
}

// W-A (wave 23): the spine bookmark clips' lit-state truth
// table — a red-ring face draws ONLY while its section is open (ref3: one
// ring with the hire page up; ref4: none idle). Re-pin (§4): the clips
// are Pool (right 5) / Vehicles / Weapons (right 10 with
// the section latch 2 / 1); the old "dead gun clip" is Weapons. The
// order-sheet medallion (fr99/100) lights only while the orders panel is
// open.
GOC_TEST(book_gutter_bookmark_states) {
    using goc::game::ui::bookmark_lit;
    using goc::game::ui::spine_plate_fr;
    // Idle spread (map right): nothing lit — the ref4 look.
    for (int i = 0; i < 3; ++i) EXPECT(!bookmark_lit(i, 2, 0));
    // The Hoods page (right 5, the hire-page look of ref3): clip 0 only.
    EXPECT(bookmark_lit(0, 5, 0));
    EXPECT(!bookmark_lit(1, 5, 0));
    EXPECT(!bookmark_lit(2, 5, 0));
    // Resources with the vehicle section: clip 1; weapons: clip 2.
    EXPECT(bookmark_lit(1, 10, 2) && !bookmark_lit(2, 10, 2));
    EXPECT(bookmark_lit(2, 10, 1) && !bookmark_lit(1, 10, 1));
    // Resources with no section latch (a keyboard open) lights nothing.
    for (int i = 0; i < 3; ++i) EXPECT(!bookmark_lit(i, 10, 0));
    // Spine medallion: fr99 idle, fr100 while the orders panel is up.
    EXPECT_EQ(spine_plate_fr(false), 99u);
    EXPECT_EQ(spine_plate_fr(true), 100u);
    // Authored berths (rec 0x7A62E8 + t7 offsets): base (256,287), items
    // (263,337)/(264,370)/(264,402).
    using namespace goc::game::ui;
    EXPECT_EQ(kBmBaseX, 256); EXPECT_EQ(kBmBaseY, 287);
    EXPECT_EQ(kBmItemX[0], 263); EXPECT_EQ(kBmItemY[0], 337);
    EXPECT_EQ(kBmItemX[1], 264); EXPECT_EQ(kBmItemY[1], 370);
    EXPECT_EQ(kBmItemX[2], 264); EXPECT_EQ(kBmItemY[2], 402);
}

// W-B (wave 23): the person-card authored composition — layout pins for
// the fr29 plate family berths (records 0x7A5AD6/0x7A5AE6/0x7A5B30/
// 0x7A5AF4../0x7A5B7E/0x7A5B50) and the time-dial projection (13 authored
// states fr30..fr42; the register-F whole-week reduction maps the booking
// count, full at a practical 4-order week).
GOC_TEST(book_person_card_layout) {
    using namespace goc::game::ui;
    EXPECT_EQ(kCardPlateX, 45); EXPECT_EQ(kCardPlateY, 38);
    EXPECT_EQ(kCardDialX, 216); EXPECT_EQ(kCardDialY, 65);
    EXPECT_EQ(kCardBannerX, 62); EXPECT_EQ(kCardBannerY, 46);
    EXPECT_EQ(kCardNameX, 120);
    EXPECT_EQ(kCardNameY[0], 63); EXPECT_EQ(kCardNameY[1], 78);
    EXPECT_EQ(kCardNameY[2], 93);
    EXPECT_EQ(kCardDigitX[0], 139); EXPECT_EQ(kCardDigitX[1], 179);
    EXPECT_EQ(kCardDigitX[2], 218); EXPECT_EQ(kCardDigitY, 111);
    EXPECT_EQ(kCardMoneyPlateX, 204); EXPECT_EQ(kCardMoneyPlateY, 129);
    EXPECT_EQ(kCardPayY, 132); EXPECT_EQ(kCardDemandY, 146);
    // The portrait pane sits inside the plate, left of the name box and
    // clear of the category column (x243+).
    EXPECT(kCardPortX >= kCardPlateX);
    EXPECT(kCardPortX + kCardPortS <= kCardNameX);
    // (re-pinned from the booking-count projection): the dial
    // reads the team's +0x174 share t, 0x5FF5E0 L320-324:
    // min(12, 13*((t<<6)/12000) >> 6), at least 1 when t != 0.
    EXPECT_EQ(card_dial_state(0), 0);
    EXPECT_EQ(card_dial_state(1), 1);
    EXPECT_EQ(card_dial_state(6000), 6);
    EXPECT_EQ(card_dial_state(11999), 12);
    EXPECT_EQ(card_dial_state(12000), 12);
    EXPECT_EQ(card_dial_state(-1), 0);
}

// W-B identity triple: pick_nickname rides an independent lane off the
// same seed — deterministic, and pick_full_name's first/last picks stay
// bit-identical whether or not the nickname is drawn (one identity per
// seed across every surface).
GOC_TEST(names_nickname_lane) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const auto nd = goc::data::NamesDat::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Names" / "Names.dat").string());
    EXPECT(nd.has_value());
    if (!nd) return;
    EXPECT(!nd->nicknames().empty());
    int distinct = 0;
    std::string prev;
    for (std::uint32_t seed = 1; seed <= 40; ++seed) {
        const std::string full1 = nd->pick_full_name(seed, false);
        const std::string nick1 = nd->pick_nickname(seed);
        const std::string nick2 = nd->pick_nickname(seed);
        const std::string full2 = nd->pick_full_name(seed, false);
        EXPECT(!full1.empty());
        EXPECT(!nick1.empty());
        EXPECT_EQ(nick1, nick2);      // deterministic
        EXPECT_EQ(full1, full2);      // untouched by the nickname lane
        if (nick1 != prev) { ++distinct; prev = nick1; }
    }
    // The pool actually fans out (not one constant nickname).
    EXPECT(distinct > 5);
    std::printf("  40 seeds, %d nickname changes, e.g. '%s' %s\n", distinct,
                nd->pick_nickname(7).c_str(),
                nd->pick_full_name(7, false).c_str());
}

// W-D (wave 23): the presentation ladder — the hi rung's activation gate,
// the integer-snap rule (retail 1024x768 = the 800 canvas at 1:1 with the
// authored desk surround), and the dual-berth table's authored 800 pairs
// (spot pins on the movers the record dumps exposed: the spine bookmark
// capsule drops ~50 design-px on the taller page, the confirm tray sits
// low at (355,495), the squad grid re-authors to (88,359) pitch 16).
GOC_TEST(book_presentation_ladder) {
    using namespace goc::game::ui;
    // Rung gate: 640x480 stays lo; 800x600/1024x768 go hi; 1024x784-ish
    // odd sizes too.
    EXPECT(!hi_rung_active(640, 480));
    EXPECT(!hi_rung_active(700, 500));
    EXPECT(hi_rung_active(800, 600));
    EXPECT(hi_rung_active(1024, 768));
    EXPECT(hi_rung_active(1024, 784));
    EXPECT(hi_rung_active(1920, 1200));
    // Snap: 1024x768's s8=1.28 -> 1.0 (the retail composition);
    // 1600x1200/1920x1200 -> 2.0; 1280x960's 1.6 stays fractional;
    // sub-1.0 fits keep their fraction.
    EXPECT(page_scale_snap(1.28f) == 1.0f);
    EXPECT(page_scale_snap(1.0f) == 1.0f);
    EXPECT(page_scale_snap(2.0f) == 2.0f);
    EXPECT(page_scale_snap(2.4f) == 2.0f);
    EXPECT(page_scale_snap(1.6f) == 1.6f);
    EXPECT(page_scale_snap(0.98f) == 0.98f);
    // Dual-berth movers (from the dual-column record dumps).
    EXPECT_EQ(kBBmBase.x8, 326); EXPECT_EQ(kBBmBase.y8, 409);
    EXPECT_EQ(kBBmItem[0].y8, 419); EXPECT_EQ(kBBmItem[2].y8, 501);
    EXPECT_EQ(kBOrdTray.x8, 355); EXPECT_EQ(kBOrdTray.y8, 495);
    EXPECT_EQ(kBSquadRow0.x8, 88); EXPECT_EQ(kBSquadRow0.y8, 359);
    EXPECT_EQ(kSquadRowPitch8, 16);
    EXPECT_EQ(kBCardPlate.x8, 56); EXPECT_EQ(kBCardPlate.y8, 48);
    EXPECT_EQ(kBCardName[0].x8, 146); EXPECT_EQ(kBCardName[0].y8, 78);
    EXPECT_EQ(kBCardDial.x8, 268); EXPECT_EQ(kBCardDial.y8, 82);
    EXPECT_EQ(kBSaveSlot0.x8, 187); EXPECT_EQ(kBSaveSlot0.y8, 129);
    // Re-pin (was 29): the name records @444+20i step 26 at 800
    // (22 at 640) — read from the 0x7AF078 / 0x7AA388 tables.
    EXPECT_EQ(kSaveSlotPitch8, 26);
    EXPECT_EQ(kSaveSlotPitch6, 22);
    EXPECT_EQ(kBSaveDate0.x8, 346);
    EXPECT_EQ(kOptKnobTravel6, 215); EXPECT_EQ(kOptKnobTravel8, 243);
    EXPECT_EQ(kBOptCdKnob.y8, 99);   // authored: not the SFX knob's 104
    EXPECT_EQ(kBGraphPlate.x8, 54); EXPECT_EQ(kBGraphPlate.y8, 47);
    EXPECT_EQ(kBGraphIcon0.x8, 159); EXPECT_EQ(kGraphIconPitch8, 44);
    // The roster's authored non-uniform 800 item grid.
    EXPECT_EQ(kRosterItemY8[0], 52);
    EXPECT_EQ(kRosterItemY8[7], 507);
    // 640 columns stay the certified berths.
    EXPECT_EQ(kBBmBase.x6, 256); EXPECT_EQ(kBBmBase.y6, 287);
    EXPECT_EQ(kBOrdTray.x6, 285); EXPECT_EQ(kBOrdTray.y6, 326);
    EXPECT_EQ(kRosterItemY6[0], 47); EXPECT_EQ(kRosterItemY6[7], 411);
}

// REPORTS BOOK: the column geometry + identity pins. Six tabs on
// the fr82 plate (ids 719-724), item slots on the t2 offsets under both
// rungs, lit faces fr41+t, captions = Tooltips.dat rows 146-151 (the tab
// ART pinned the base: order sheets / sheet pair / gravestone / rival /
// jail bars / recruits — the docs' "147+i" was one off).
GOC_TEST(book_reports_column_layout) {
    using namespace goc::game::ui;
    EXPECT_EQ(kRepTabs, 6);
    EXPECT_EQ(kRepBaseFr, 82u);
    EXPECT_EQ(kRepLitFr, 41u);
    EXPECT_EQ(kRepTipBase, 146);
    // 640 slots: (243+17, 82+34i-ish) — the authored t2 y offsets.
    EXPECT_EQ(kRepItemY6[0], 82);
    EXPECT_EQ(kRepItemY6[5], 253);
    for (int t = 1; t < 6; ++t) EXPECT(kRepItemY6[t] > kRepItemY6[t - 1]);
    // 800 slots: base (307,51) + t2-800 offsets {51,94,...} pitch 43.
    EXPECT_EQ(kRepItemY8[0], 102);
    EXPECT_EQ(kRepItemY8[5], 317);
    for (int t = 1; t < 6; ++t)
        EXPECT_EQ(kRepItemY8[t] - kRepItemY8[t - 1], 43);
    // The six authored captions ship in Tooltips.dat (install-gated).
    std::error_code ec;
    const fs::path ip = fs::path(GOC_GAME_ROOT) / "Help" / "Tooltips.idx";
    if (fs::exists(ip, ec)) {
        std::ifstream f(ip, std::ios::binary);
        std::vector<unsigned char> idx{std::istreambuf_iterator<char>(f),
                                       std::istreambuf_iterator<char>()};
        if (idx.size() >= 6) {
            const unsigned count = idx[0] | (idx[1] << 8);
            EXPECT(count > 151u);
        }
    }
}

// Person watch windows: the [WSS] §5.1 window hit model — 4S edge
// bands (codes 1-8 with the corner splits), the 25S close box + title
// drag band, client 9, outside 0 — and the §6.2 resize clamps (min client
// 96x96, max = the window).
GOC_TEST(watch_window_hit_model) {
    using namespace goc::game::ui;
    const float wx = 100, wy = 50;
    const int cw = 220, ch = 170, S = 1;
    const int ow = watch_outer_w(cw, S), oh = watch_outer_h(ch, S);
    EXPECT_EQ(ow, 228);   // cw + 8
    EXPECT_EQ(oh, 195);   // ch + 25
    const auto hit = [&](int dx, int dy) {
        return watch_hit_code(wx + static_cast<float>(dx),
                              wy + static_cast<float>(dy), wx, wy, cw, ch,
                              S);
    };
    // Outside.
    EXPECT_EQ(hit(-1, 10), 0);
    EXPECT_EQ(hit(ow, 10), 0);
    EXPECT_EQ(hit(10, -1), 0);
    EXPECT_EQ(hit(10, oh), 0);
    // Corner bands.
    EXPECT_EQ(hit(1, 1), 1);            // TL
    EXPECT_EQ(hit(1, oh - 1), 2);       // BL
    EXPECT_EQ(hit(ow - 1, 1), 3);       // TR
    EXPECT_EQ(hit(ow - 1, oh - 1), 4);  // BR
    // Edge bands.
    EXPECT_EQ(hit(1, 100), 5);          // L
    EXPECT_EQ(hit(ow - 1, 100), 6);     // R
    EXPECT_EQ(hit(100, 1), 7);          // T
    EXPECT_EQ(hit(100, oh - 1), 8);     // B
    // Title bar: close box spans the first 25S past the left border.
    EXPECT_EQ(hit(4 + 10, 12), 400);
    EXPECT_EQ(hit(4 + 24, 12), 400);
    EXPECT_EQ(hit(4 + 25, 12), 402);
    EXPECT_EQ(hit(150, 12), 402);
    // Client.
    EXPECT_EQ(hit(100, 100), 9);
    // Chrome-tier scale: the bands scale with S.
    EXPECT_EQ(watch_hit_code(wx + 7, wy + 100, wx, wy, cw, ch, 2), 5);
    EXPECT_EQ(watch_hit_code(wx + 9, wy + 100, wx, wy, cw, ch, 2), 9);
    // Resize clamps.
    EXPECT_EQ(watch_clamp_client(10, 1024, 8, 1), kWatchMinClient);
    EXPECT_EQ(watch_clamp_client(2000, 1024, 8, 1), 1016);
    EXPECT_EQ(watch_clamp_client(200, 1024, 8, 1), 200);
}

// Person chips: the 0x68EA80 activity-glyph table (RESOLVED — goal kind
// -> TextFont icon glyph), the recode's observable
// projection, and the 0x70E340 chip metrics.
GOC_TEST(person_chip_glyph_model) {
    using namespace goc::game::ui;
    // The retail goal switch, byte-exact (U1 table).
    EXPECT_EQ(activity_glyph_for_goal(1), kGlyphStop);
    EXPECT_EQ(activity_glyph_for_goal(2), kGlyphWalk);
    EXPECT_EQ(activity_glyph_for_goal(3), kGlyphShoot);
    EXPECT_EQ(activity_glyph_for_goal(4), kGlyphDie);
    EXPECT_EQ(activity_glyph_for_goal(9), kGlyphFire);
    EXPECT_EQ(activity_glyph_for_goal(10), kGlyphVehicle);
    EXPECT_EQ(activity_glyph_for_goal(11), kGlyphCloseCombat);
    EXPECT_EQ(activity_glyph_for_goal(5), kGlyphNone);   // Flee -> default
    EXPECT_EQ(activity_glyph_for_goal(0), kGlyphNone);
    // Glyph codes are the authored TextFont icon frames 23..29 / space 32.
    EXPECT_EQ(kGlyphVehicle, 23);
    EXPECT_EQ(kGlyphCloseCombat, 29);
    EXPECT_EQ(kGlyphNone, 32);
    // The observable projection: vehicle > order > stop; dead = Die.
    EXPECT_EQ(activity_glyph(true, true, true), kGlyphVehicle);
    EXPECT_EQ(activity_glyph(true, false, true), kGlyphWalk);
    EXPECT_EQ(activity_glyph(true, false, false), kGlyphStop);
    EXPECT_EQ(activity_glyph(false, false, false), kGlyphDie);
    // Chip metrics (0x70E340): w = max+6, h = 2*lineH+6.
    EXPECT_EQ(chip_w(40, 60), 66);
    EXPECT_EQ(chip_w(60, 40), 66);
    EXPECT_EQ(chip_h(13), 32);
}

// The player-facing planning surfaces read locations through the same
// composer: booking an order and rendering its rolodex detail goes through
// place_label/location_text — spot-check the composer output for the HQ
// cell of every gang (the cells the demo plans target).
GOC_TEST(location_text_hq_cells) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    for (const goc::core::GangDef& g : w->gangs()) {
        if (g.hq_col < 0 || g.hq_row < 0) continue;
        const std::string s = w->location_text(g.hq_col, g.hq_row);
        EXPECT(!s.empty());
        EXPECT(!looks_like_raw_cell(s));
        std::printf("  HQ (%d,%d) -> \"%s\"\n", g.hq_col, g.hq_row,
                    s.c_str());
    }
}
