// Native save-state tests (GOCS): roundtrip restores week, treasuries,
// entity positions and business runtime; validation rejects wrong scenes.
// v5 additions under test: grid dims/cell-count header guard, gang display
// names (the player's leader name), mid-week tick progress, and the camera
// snapshot riding the tail. v14 additions: the header body checksum
// (corrupt-body refusal), the hostility-window/perceived-power tail
// (mid-combat echo replay) and the skim_kept rider.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
#include "core/police/payroll.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool w15_fixture_requested() {
#ifdef _MSC_VER
    char* v = nullptr;
    std::size_t n = 0;
    if (_dupenv_s(&v, &n, "GOC_W15_FIXTURE") != 0 || v == nullptr)
        return false;
    const bool on = v[0] != '\0' && v[0] != '0';
    std::free(v);
    return on;
#else
    const char* v = std::getenv("GOC_W15_FIXTURE");
    return v && v[0] != '\0' && v[0] != '0';
#endif
}

// Parsed scenario sections (QA4- in-session reload test re-runs
// World::load on a LIVE world, so it needs the sections themselves).
std::optional<std::vector<goc::data::Section>> scene_sections(
    const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    auto secs = scene_sections(scene);
    if (!secs) return std::nullopt;
    goc::core::World w;
    if (!w.load(*secs)) return std::nullopt;
    return w;
}

// Deep sim digest for continuity checks: folds the week clock, the
// treasuries, the telemetry counters and every entity's kinematic + roster
// state. Two worlds that evolve through IDENTICAL sim decisions (same RNG
// draws in the same order) produce equal digests.
std::uint64_t world_digest(goc::core::World& w) {   // orders() is non-const
    std::uint64_t h = 1469598103934665603ull;
    const auto mix = [&](std::uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(w.week());
    mix(w.week_progress_ticks());
    for (const auto& g : w.gangs()) {
        mix(static_cast<std::uint64_t>(g.cash));
        mix(g.ledger.legal_income >= 0
                ? static_cast<std::uint64_t>(g.ledger.legal_income)
                : ~static_cast<std::uint64_t>(-g.ledger.legal_income));
    }
    const auto& t = w.telemetry();
    mix(static_cast<std::uint64_t>(t.kills));
    mix(static_cast<std::uint64_t>(t.arrests));
    mix(static_cast<std::uint64_t>(t.convictions));
    mix(static_cast<std::uint64_t>(t.fires));
    mix(static_cast<std::uint64_t>(t.rackets_won));
    mix(static_cast<std::uint64_t>(t.wk_kills));
    mix(static_cast<std::uint64_t>(t.wk_rackets));
    for (const auto& e : w.entities().all()) {
        mix(static_cast<std::uint64_t>(e.fine_col) |
            (static_cast<std::uint64_t>(e.fine_row) << 16) |
            (static_cast<std::uint64_t>(static_cast<std::uint8_t>(e.sub_x))
             << 32) |
            (static_cast<std::uint64_t>(static_cast<std::uint8_t>(e.sub_y))
             << 40) |
            (static_cast<std::uint64_t>(e.facing) << 48) |
            (static_cast<std::uint64_t>(e.frame) << 56));
        mix(static_cast<std::uint64_t>(e.raw_tag) |
            (static_cast<std::uint64_t>(e.alive ? 1 : 0) << 8) |
            (static_cast<std::uint64_t>(e.aboard ? 1 : 0) << 9) |
            (static_cast<std::uint64_t>(e.week_order_mode) << 10) |
            (static_cast<std::uint64_t>(e.action) << 16));
        mix(static_cast<std::uint64_t>(static_cast<std::uint32_t>(e.till)));
        mix(e.crew_leader_index1);
        mix(e.escort_officer);
    }
    mix(w.orders().active_orders());
    return h;
}

// One 1X sim tick through the real advance() path (the app's frame pump).
void run_ticks(goc::core::World& w, int n) {
    const double ts = w.scheduler().tick_seconds();
    for (int i = 0; i < n; ++i) w.advance(ts);
}

// ---- wave-15 E9/C39 fixture builder (env-gated; NOT part of the suite) ----
// GOC_W15_FIXTURE=1 writes a Scene1 GOCS save staged with the four
// human-path states the audit could not reach in deterministic windows
// (E9 live collect/raid/wage + C39 prisoner rows), so the graded raw-click
// legs load it from the vault and click the REAL surfaces:
//   * soup kitchen (122,147) owned + a stationed human manager (wage page
//     LIVE on the popup),
//   * business (112,86) racketed by the human with a compliant occupier
//     (collect LIVE),
//   * business (111,86) racketed by the human but RUN by gang 1 (raid
//     LIVE: ours via the racket arm, rival via the runner arm),
//   * one abduction held by a human captor (the diplomacy-page PRISONERS
//     rows with the four action chips).
// Save taken in PLANNING (tick 0) so the loaded session sits still while
// the chips are clicked. Test infra only — no product code path.
GOC_TEST(wave15_e9_prisoner_fixture_builder) {
    if (!w15_fixture_requested()) {
        std::printf("  (skipped: GOC_W15_FIXTURE unset)\n");
        return;
    }
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    int human = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = static_cast<int>(g);
    EXPECT(human >= 0);
    // Two live human gangsters: the kitchen manager and the captor.
    std::size_t manager = SIZE_MAX, captor = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang != human || e.raw_tag != 29) continue;
        if (manager == SIZE_MAX) { manager = i; continue; }
        captor = i;
        break;
    }
    EXPECT(manager != SIZE_MAX && captor != SIZE_MAX);
    if (manager == SIZE_MAX || captor == SIZE_MAX) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    // (a) A BUSINESS run by our stationed manager: the popup's wage page
    // (E7) gates on is_business + biz_ours + a human runner person —
    // kitchens carry no action strip, so the manager hosts on 111,88.
    goc::core::Cell* mgrbiz = grid->at_mutable(111, 88);
    EXPECT(mgrbiz != nullptr && mgrbiz->is_business());
    if (!mgrbiz) return;
    mgrbiz->runner_gang = static_cast<std::int8_t>(human);
    mgrbiz->runner_entity = static_cast<std::uint32_t>(manager) + 1;
    mgrbiz->known_mask |= static_cast<std::uint8_t>(1u << human);
    all[manager].fine_col = 111;
    all[manager].fine_row = 88;
    all[manager].identity_known_mask = 0xF;
    all[manager].wage = 40;
    // (b) Our racket, compliant occupier: collect LIVE. 113,88 = the
    // block's foreground corner master (the iso aim stays unobstructed).
    goc::core::Cell* collect = grid->at_mutable(113, 88);
    EXPECT(collect != nullptr && collect->is_business());
    if (!collect) return;
    collect->racket_gang = static_cast<std::int8_t>(human);
    collect->racket_level = 2;
    collect->biz_prot_demand = 40;
    collect->biz_till = 3000;
    collect->occ_fear[human] = 255;
    collect->known_mask |= static_cast<std::uint8_t>(1u << human);
    // (c) Our racket over a RIVAL-run business: raid LIVE.
    goc::core::Cell* raid = grid->at_mutable(111, 86);
    EXPECT(raid != nullptr && raid->is_business());
    if (!raid) return;
    raid->racket_gang = static_cast<std::int8_t>(human);
    raid->runner_gang = 1;
    raid->known_mask |= static_cast<std::uint8_t>(1u << human);
    // (d) One held prisoner: a civilian captive at the captor's side.
    std::size_t captive = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang >= 0 || e.raw_tag < 5 || e.raw_tag > 14) continue;
        captive = i;
        break;
    }
    EXPECT(captive != SIZE_MAX);
    if (captive == SIZE_MAX) return;
    all[captive].fine_col = all[captor].fine_col;
    all[captive].fine_row = all[captor].fine_row;
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(captor) + 1;
    ab.captive_index1 = static_cast<std::uint32_t>(captive) + 1;
    ab.weeks_held = 1;
    const_cast<goc::core::OrderSystem&>(w->orders())
        .abductions_mutable()
        .push_back(ab);
    // The tick prune keeps custody only while the captor runs a Kidnap
    // order — give him the holding order the organic chain would carry.
    goc::core::Order hold;
    hold.kind = goc::core::OrderKind::Kidnap;
    hold.target_index1 = ab.captive_index1;
    hold.target_id = all[captive].id;
    hold.dest_col = all[captor].fine_col;
    hold.dest_row = all[captor].fine_row;
    w->orders().assign(captor, hold);
    fs::create_directories("_tmpobj/wave15/fixtures");
    const std::string out =
        "_tmpobj/wave15/fixtures/slot9_Scene1.gocsave";
    EXPECT(goc::core::save_world_state(*w, "Scene1", out, nullptr));
    std::printf("  fixture -> %s\n", out.c_str());
}

// Combat tables so kill/shoot executors run for real (without them every
// violent order completes instantly). Static: loaded once per process.
const goc::data::HitDamageTables* combat_tables() {
    static auto t = goc::data::HitDamageTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    return t ? &*t : nullptr;
}

bool orders_match(const goc::core::Order& a, const goc::core::Order& b) {
    return a.kind == b.kind && a.flags == b.flags && a.dest_col == b.dest_col &&
           a.dest_row == b.dest_row && a.dest_sub_x == b.dest_sub_x &&
           a.dest_sub_y == b.dest_sub_y && a.target_id == b.target_id &&
           a.target_index1 == b.target_index1 && a.money == b.money &&
           a.crew == b.crew && a.patrol_radius == b.patrol_radius &&
           a.setup_mode == b.setup_mode && a.bkind == b.bkind;
}

std::vector<char> read_all(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool write_all(const std::string& path, const std::vector<char>& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(f);
}

// Downgrade a CURRENT-writer file to a legacy version stamp. The v14 writer
// puts the u32 body checksum at bytes 8..11 (right after the version dword);
// legacy dialects have no checksum field, so emulating one means rewriting
// the version AND excising those four bytes — a bare version restamp would
// leave the checksum in the stream and shift the whole legacy parse. The
// v24 writer additionally carries the generation identity in the header;
// the shared goctest::downgrade_gocs_image owns the full byte surgery
// (identity excision + checksum handling) for every ladder TU.
bool restamp_legacy(const std::string& path, std::uint32_t version) {
    std::vector<char> bytes = read_all(path);
    if (!goctest::downgrade_gocs_image(bytes, version)) return false;
    return write_all(path, bytes);
}

}  // namespace

GOC_TEST(savestate_roundtrip_restores_runtime) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Mutate: run some sim, tweak cash, roll a week, rename the leader (the
    // New Game page's set_human_gang_name path).
    w->set_ticks_per_week(500);
    w->scheduler().set_speed_level(0);
    w->debug_run_ticks(600);
    w->debug_set_gang_cash(0, 123456);
    w->set_human_gang_name("Al Cabone");
    const std::uint32_t week0 = w->week();
    const std::uint32_t gw0 = w->grid()->width();
    const std::uint32_t gh0 = w->grid()->height();
    const std::size_t gc0 = w->grid()->cell_count();
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;

    // Snapshot reference values.
    std::vector<std::pair<std::uint16_t, std::uint16_t>> pos;
    for (const auto& e : w->entities().all()) pos.push_back({e.fine_col, e.fine_row});
    const std::string tmp =
        goctest::temp_fixture("goc_savestate_test");
    const goc::core::SaveView view_in{1234.5f, -678.0f, 2.0f, true};
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp, &view_in));

    // Header peek (save-slot labels): scene + week without loading a World.
    {
        std::string pscene;
        std::uint32_t pweek = 999;
        EXPECT(goc::core::peek_save_state(tmp, &pscene, &pweek));
        EXPECT_EQ(pscene, std::string("Scene1"));
        EXPECT_EQ(pweek, week0);
    }

    // Perturb the world, then load the snapshot back.
    w->debug_run_ticks(900);
    w->debug_set_gang_cash(0, 999);
    w->set_human_gang_name("Perturbed Name");
    goc::core::SaveView view_out;
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp, &view_out));
    EXPECT_EQ(w->week(), week0);
    EXPECT_EQ(w->gangs()[0].cash, 123456);
    // Grid identity survives the round-trip (QA: "40x51 blocks" corruption
    // must be impossible — dims/cell-count are validated from the header).
    EXPECT_EQ(w->grid()->width(), gw0);
    EXPECT_EQ(w->grid()->height(), gh0);
    EXPECT_EQ(w->grid()->cell_count(), gc0);
    // Leader name restored (was leaking the scenario/registry default).
    EXPECT_EQ(w->gangs()[human].name, std::string("Al Cabone"));
    // Camera snapshot round-trips bit-exactly.
    EXPECT(view_out.present);
    EXPECT_EQ(view_out.x, view_in.x);
    EXPECT_EQ(view_out.y, view_in.y);
    EXPECT_EQ(view_out.zoom, view_in.zoom);
    const auto& all = w->entities().all();
    std::size_t moved = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].fine_col != pos[i].first || all[i].fine_row != pos[i].second)
            ++moved;
    }
    EXPECT_EQ(moved, 0u);   // positions restored exactly

    // Wrong scene name must be rejected.
    EXPECT(!goc::core::load_world_state(*w, "Scene2", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- Pre-v11 files load into a roster-spawning world -------------------------
// v11 marks that the scenario base includes the authored sections 6-9 roster
// cohort (source_section 6..9). A pre-v11 file describes a world WITHOUT it:
// the loader must erase the cohort so the positional records line up, and
// re-latch the boss/specialist links onto what remains. Emulated faithfully:
// save from a store with the cohort manually erased (the old build's world),
// stamp the header version down to 10, then load into a fresh (roster-
// spawning) world.
GOC_TEST(savestate_pre_v11_file_drops_roster_cohort) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t with_rosters = w->entities().all().size();
    std::size_t roster_n = 0;
    for (const auto& e : w->entities().all())
        if (e.source_section >= 6 && e.source_section <= 9) ++roster_n;
    EXPECT(roster_n > 0u);

    // The "old build" world: same scene, roster cohort erased by hand.
    auto old_w = load_world("Scene1");
    EXPECT(old_w.has_value());
    if (!old_w) return;
    auto& old_ents =
        const_cast<goc::core::EntityStore&>(old_w->entities()).all_mutable();
    old_ents.erase(std::remove_if(old_ents.begin(), old_ents.end(),
                                  [](const goc::core::Entity& e) {
                                      return e.source_section >= 6 &&
                                             e.source_section <= 9;
                                  }),
                   old_ents.end());
    EXPECT_EQ(old_ents.size(), with_rosters - roster_n);
    // The old build never set the specialist links at load (they exist only
    // in the roster spawn) — clear them so the emulated file carries what a
    // real pre-v11 writer would have written.
    for (auto& g : const_cast<std::vector<goc::core::GangDef>&>(old_w->gangs())) {
        g.accountant_index1 = 0;
        g.attorney_index1 = 0;
    }
    old_w->debug_set_gang_cash(0, 777777);
    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v10");
    EXPECT(goc::core::save_world_state(*old_w, "Scene1", tmp));

    // Downgrade to a v10 stamp (version rewrite + v14-checksum excision).
    EXPECT(restamp_legacy(tmp, 10));

    // Loading into a fresh roster-spawning world drops the cohort and lines
    // the positional records up with the old store.
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    EXPECT_EQ(w->entities().all().size(), with_rosters - roster_n);
    for (const auto& e : w->entities().all())
        EXPECT(e.source_section < 6 || e.source_section > 9);
    EXPECT_EQ(w->gangs()[0].cash, 777777);
    // Specialist links into the erased cohort are dropped, and the boss
    // latch falls back to the first-tag-31 rule over the surviving store.
    for (const auto& g : w->gangs()) {
        const std::size_t n = w->entities().all().size();
        EXPECT(g.accountant_index1 <= n);
        EXPECT(g.attorney_index1 <= n);
    }
    for (std::size_t g = 0; g < 4; ++g) {
        const std::uint32_t b1 = w->designated_boss_index1(g);
        EXPECT(b1 <= w->entities().all().size());
        if (b1 > 0) {
            const auto& b = w->entities().all()[b1 - 1];
            EXPECT(static_cast<int>(b.raw_tag) == 31);
            EXPECT(b.source_section < 6 || b.source_section > 9);
        }
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- save-stem sanitiser --------------------------------------
// Scene stems flow into .gocsave FILENAMES. ':' diverts the write into an
// NTFS alternate data stream (0-byte host file, payload invisible to every
// scan — silent data loss); the other Windows-illegal chars fail or corrupt
// the path. The sanitiser maps them all to '_' and leaves legal stems alone.
GOC_TEST(savestate_sanitize_stem_maps_illegal_chars) {
    using goc::core::sanitize_save_stem;
    // The two real-world victims from the QA catalogue.
    EXPECT_EQ(sanitize_save_stem("save:Week 1.011"),
              std::string("save_Week 1.011"));
    EXPECT_EQ(sanitize_save_stem("tutorial:Tutorial1"),
              std::string("tutorial_Tutorial1"));
    // Every Windows-illegal filename char + control bytes -> '_'.
    EXPECT_EQ(sanitize_save_stem("a<b>c:d\"e/f\\g|h?i*j"),
              std::string("a_b_c_d_e_f_g_h_i_j"));
    EXPECT_EQ(sanitize_save_stem(std::string("x\ty\nz")), std::string("x_y_z"));
    // Legal stems (incl. the '#'+spaces generated-city names) unchanged.
    EXPECT_EQ(sanitize_save_stem("Scene1"), std::string("Scene1"));
    EXPECT_EQ(sanitize_save_stem("New City #301268836"),
              std::string("New City #301268836"));
    EXPECT_EQ(sanitize_save_stem(""), std::string(""));
}

// The F5/autosave flow for an original-save session: filename SANITISED,
// GOCS header keeps the raw stem. The write must land in a real, non-zero,
// directory-scannable file (not an ADS carrier), peek must surface the raw
// stem, and the load must succeed against the raw stem.
GOC_TEST(savestate_ads_stem_roundtrip_via_sanitized_filename) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::string raw_stem = "save:Week 1.011";   // ADS victim unsanitised
    const fs::path dir = goctest::temp_fixture_dir("goc_savestate_ads_test");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path file =
        dir / (goc::core::sanitize_save_stem(raw_stem) + ".gocsave");
    EXPECT(goc::core::save_world_state(*w, raw_stem, file.string()));

    // Real file: present in a directory scan with the full payload (an ADS
    // write leaves a 0-byte "save" host and no .gocsave entry at all).
    bool found = false;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        if (de.path().filename() == file.filename()) {
            found = true;
            EXPECT(de.file_size(ec) > 0u);
        }
    }
    EXPECT(found);

    // Header carries the RAW stem (Continue/Load resolve the scene from it).
    std::string pscene;
    std::uint32_t pweek = 999;
    EXPECT(goc::core::peek_save_state(file.string(), &pscene, &pweek));
    EXPECT_EQ(pscene, raw_stem);

    // Load back against the raw stem; a wrong stem still rejects.
    EXPECT(goc::core::load_world_state(*w, raw_stem, file.string()));
    EXPECT(!goc::core::load_world_state(*w, "save:Week 1.012", file.string()));
    fs::remove_all(dir, ec);
}

GOC_TEST(savestate_week_progress_and_optional_view) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Advance 7 ticks into a 10-tick week, save WITHOUT a camera view.
    w->set_ticks_per_week(10);
    w->scheduler().set_speed_level(0);
    const double ts = w->scheduler().tick_seconds();
    for (int i = 0; i < 7; ++i) w->advance(ts);
    EXPECT_EQ(w->week(), 0u);
    const std::string tmp = goctest::temp_fixture("goc_savestate_prog");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Run past the boundary, reload: the save must resume 7 units into the
    // week, so exactly 3 more ticks (not 10) roll week 1.
    for (int i = 0; i < 30; ++i) w->advance(ts);
    goc::core::SaveView v;
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp, &v));
    EXPECT(!v.present);   // saved without a camera: absent, not garbage
    EXPECT_EQ(w->week(), 0u);
    w->advance(1.25 * ts);
    w->advance(1.25 * ts);
    EXPECT_EQ(w->week(), 0u);   // 9 units: one short of the boundary
    w->advance(1.25 * ts);
    EXPECT_EQ(w->week(), 1u);   // 10 units: rolls exactly on schedule

    // Week-length remap (v6): the file stored progress 7 of a 10-tick week;
    // loading into a 20-tick week must land 14 units in (fraction preserved
    // — the v0.12.1 12000->24000 week-length fix relies on this for old
    // saves), so exactly 6 more ticks roll the NEXT week. Half-tick pumps +
    // a sim_ticks() target make the count immune to accumulator residue.
    w->set_ticks_per_week(20);
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp, &v));
    EXPECT_EQ(w->week(), 0u);
    const std::uint64_t t0 = w->sim_ticks();
    int guard = 0;
    while (w->sim_ticks() - t0 < 5 && guard++ < 100) w->advance(0.5 * ts);
    EXPECT_EQ(w->week(), 0u);   // 19 units: one short of the boundary
    while (w->sim_ticks() - t0 < 6 && guard++ < 100) w->advance(0.5 * ts);
    EXPECT_EQ(w->week(), 1u);   // 20 units: rolls exactly on schedule
    std::error_code ec;
    fs::remove(tmp, ec);
}

// =============================================================================
// GOCS v13 — sim continuity (QA round-2)
// =============================================================================

// --- The active order book round-trips exactly ------------------------------
// Booked queues (current + pending, with the phase bits the executors keep in
// the flags word) must survive a save/load byte-for-byte — the loaded world
// resumes execution instead of idling for the rest of the week.
GOC_TEST(savestate_v13_order_book_roundtrip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(combat_tables());   // kill exec runs for real
    w->set_ticks_per_week(100000);   // no rollover interference
    w->scheduler().set_speed_level(0);

    // Two field units of gang 0 and a rival target.
    const auto& all = w->entities().all();
    std::size_t unit_a = SIZE_MAX, unit_b = SIZE_MAX, rival = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if ((e.raw_tag == 28 || e.raw_tag == 29) && e.gang == 0) {
            if (unit_a == SIZE_MAX) unit_a = i;
            else if (unit_b == SIZE_MAX) unit_b = i;
        } else if ((e.raw_tag == 28 || e.raw_tag == 29) && e.gang == 1 &&
                   rival == SIZE_MAX) {
            rival = i;
        }
    }
    EXPECT(unit_a != SIZE_MAX && unit_b != SIZE_MAX && rival != SIZE_MAX);
    if (unit_a == SIZE_MAX || unit_b == SIZE_MAX || rival == SIZE_MAX) return;

    // A mid-phase kill order (phase bits live in flags 10-14), a pending
    // collect, and a patrol on the second unit.
    goc::core::Order kill;
    kill.kind = goc::core::OrderKind::KillPerson;
    kill.target_index1 = static_cast<std::uint32_t>(rival) + 1;
    kill.target_id = all[rival].id;
    kill.crew = 3;
    kill.set_phase(2);
    w->orders().assign(unit_a, kill);
    goc::core::Order collect;
    collect.kind = goc::core::OrderKind::CollectProtection;
    collect.dest_col = all[unit_a].fine_col;
    collect.dest_row = all[unit_a].fine_row;
    collect.money = 777;
    w->orders().assign(unit_a, collect);
    goc::core::Order patrol;
    patrol.kind = goc::core::OrderKind::Patrol;
    patrol.patrol_radius = 9;
    patrol.flags = goc::core::kOrderWeeklyRepeat;
    w->orders().assign(unit_b, patrol);
    run_ticks(*w, 8);   // let the executors take their first legs

    // Snapshot every person's queue, save, then WRECK the live book and
    // reload in-process (the F9 path).
    struct QSnap {
        std::size_t idx;
        bool has_cur = false;
        goc::core::Order cur;
        std::vector<goc::core::Order> pending;
    };
    std::vector<QSnap> snaps;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto* q = w->orders().queue(i);
        if (!q) continue;
        QSnap s;
        s.idx = i;
        s.has_cur = q->has_current();
        if (s.has_cur) s.cur = *q->current();
        for (const auto& od : q->pending()) s.pending.push_back(od);
        snaps.push_back(std::move(s));
    }
    std::size_t live_orders = w->orders().active_orders();
    EXPECT(live_orders > 0u);

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v13_book");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    w->orders().clear(unit_a);
    w->orders().clear(unit_b);
    run_ticks(*w, 30);
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));

    EXPECT_EQ(w->orders().active_orders(), live_orders);
    std::size_t mismatches = 0;
    for (const QSnap& s : snaps) {
        const auto* q = w->orders().queue(s.idx);
        if (!q) { ++mismatches; continue; }
        if (q->has_current() != s.has_cur) { ++mismatches; continue; }
        if (s.has_cur && !orders_match(*q->current(), s.cur)) ++mismatches;
        if (q->pending_count() != s.pending.size()) { ++mismatches; continue; }
        std::size_t k = 0;
        for (const auto& od : q->pending())
            if (!orders_match(od, s.pending[k++])) ++mismatches;
    }
    EXPECT_EQ(mismatches, 0u);

    // The kill order's payload survived exactly (phase, target handle+id).
    const auto* qa = w->orders().queue(unit_a);
    EXPECT(qa && qa->has_current());
    if (qa && qa->has_current()) {
        EXPECT(qa->current()->kind == goc::core::OrderKind::KillPerson);
        EXPECT_EQ(qa->current()->target_index1,
                  static_cast<std::uint32_t>(rival) + 1);
        EXPECT_EQ(qa->current()->target_id, all[rival].id);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- Continuity: a loaded game replays the continuous timeline --------------
// The QA method, headless: run to a mid-week point, save, keep running across
// the next weekly rollover (run A). Load the save into a FRESH world and run
// the same span (run B). With the v13 tail (RNG stream, order book, meetings,
// ambient agent layers) the two evolutions must be IDENTICAL — same digests,
// no dead week. Also loads the file TWICE (run B2): byte-identical evolution.
GOC_TEST(savestate_v13_loaded_game_replays_continuous_run) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(combat_tables());
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    run_ticks(*w, 250);   // mid-week 0, agents in motion

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v13_cont");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Run A: continuous, across the week-1 rollover (AI plans + musters).
    run_ticks(*w, 300);
    const std::uint64_t digest_a = world_digest(*w);
    EXPECT_EQ(w->week(), 1u);

    // Run B: fresh world + load + the same span.
    auto wb = load_world("Scene1");
    EXPECT(wb.has_value());
    if (!wb) return;
    wb->set_combat_tables(combat_tables());
    wb->set_ticks_per_week(400);
    wb->scheduler().set_speed_level(0);
    EXPECT(goc::core::load_world_state(*wb, "Scene1", tmp));
    // No dead half-week: the restored book still holds live orders.
    EXPECT(wb->orders().active_orders() > 0u);
    run_ticks(*wb, 300);
    const std::uint64_t digest_b = world_digest(*wb);

    // Run B2: load the SAME file again into another fresh world.
    auto wc = load_world("Scene1");
    EXPECT(wc.has_value());
    if (!wc) return;
    wc->set_combat_tables(combat_tables());
    wc->set_ticks_per_week(400);
    wc->scheduler().set_speed_level(0);
    EXPECT(goc::core::load_world_state(*wc, "Scene1", tmp));
    run_ticks(*wc, 300);
    const std::uint64_t digest_c = world_digest(*wc);

    if (digest_a != digest_b) {
        std::printf("  A vs B diverged: week %u/%u g0 $%lld/$%lld "
                    "rackets %d/%d kills %d/%d\n",
                    w->week(), wb->week(),
                    static_cast<long long>(w->gangs()[0].cash),
                    static_cast<long long>(wb->gangs()[0].cash),
                    w->telemetry().wk_rackets, wb->telemetry().wk_rackets,
                    w->telemetry().wk_kills, wb->telemetry().wk_kills);
    }
    EXPECT_EQ(digest_a, digest_b);   // A == B: continuity across the load
    EXPECT_EQ(digest_b, digest_c);   // B == B2: loads are deterministic
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- Mid-combat save: the fight resumes and ends the same way ---------------
GOC_TEST(savestate_v13_mid_combat_roundtrip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(combat_tables());
    w->set_ticks_per_week(100000);
    w->scheduler().set_speed_level(0);
    // Set-up (S16, main's ruling): the opponents' opening plan is held off for the
    // staged window, in both timelines. Since 89f15a35 (the pool quota) g1's week-0
    // plan sends a Kill onto the shooter's own cell (87,37) at tick 1, and the gunfight
    // ended the staged Kill at tick 2, before the save; the round trip stayed exact.
    w->debug_skip_opening_plan();

    // Stage a fight: put a gang-0 shooter next to a gang-1 target outdoors.
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t shooter = SIZE_MAX, target = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if ((e.raw_tag == 28 || e.raw_tag == 29) && e.gang == 0 &&
            shooter == SIZE_MAX)
            shooter = i;
        if ((e.raw_tag == 28 || e.raw_tag == 29) && e.gang == 1 &&
            target == SIZE_MAX)
            target = i;
    }
    EXPECT(shooter != SIZE_MAX && target != SIZE_MAX);
    if (shooter == SIZE_MAX || target == SIZE_MAX) return;
    all[target].fine_col = all[shooter].fine_col;
    all[target].fine_row =
        static_cast<std::uint16_t>(all[shooter].fine_row + 1);

    // Re-pin: the shooter carries a pistol (+0xC4 = 9) — an unarmed
    // Kill becomes an Assault (0x4D6E40 ph0).
    all[shooter].weapon = 9;
    goc::core::Order kill;
    kill.kind = goc::core::OrderKind::KillPerson;
    kill.target_index1 = static_cast<std::uint32_t>(target) + 1;
    kill.target_id = all[target].id;
    w->orders().assign(shooter, kill);
    run_ticks(*w, 12);   // engage: chase/fire phases + cooldowns live

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v13_fight");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Continuous outcome.
    run_ticks(*w, 400);
    const bool target_alive_a = w->entities().all()[target].alive;
    const std::uint64_t digest_a = world_digest(*w);

    // Loaded outcome — identical (same rolls from the same stream position).
    auto wb = load_world("Scene1");
    EXPECT(wb.has_value());
    if (!wb) return;
    wb->set_combat_tables(combat_tables());
    wb->set_ticks_per_week(100000);
    wb->scheduler().set_speed_level(0);
    wb->debug_skip_opening_plan();   // as the continuous timeline (not saved)
    EXPECT(goc::core::load_world_state(*wb, "Scene1", tmp));
    const auto* q = wb->orders().queue(shooter);
    EXPECT(q && q->has_current() &&
           q->current()->kind == goc::core::OrderKind::KillPerson);
    run_ticks(*wb, 400);
    EXPECT_EQ(wb->entities().all()[target].alive, target_alive_a);
    EXPECT_EQ(world_digest(*wb), digest_a);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- Planning-window save keeps the AI's mustered meetings (v13) ------------
GOC_TEST(savestate_v13_planning_save_keeps_meetings) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(60);
    w->scheduler().set_speed_level(0);
    w->set_planning_enabled(true);
    int guard = 0;
    while (!w->planning() && guard++ < 400) run_ticks(*w, 1);
    EXPECT(w->planning());
    const std::size_t live_meetings = w->meetings().meetings().size();
    const std::size_t live_orders = w->orders().active_orders();

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v13_plan");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    auto wb = load_world("Scene1");
    EXPECT(wb.has_value());
    if (!wb) return;
    wb->set_ticks_per_week(60);
    wb->scheduler().set_speed_level(0);
    wb->set_planning_enabled(true);
    EXPECT(goc::core::load_world_state(*wb, "Scene1", tmp));
    EXPECT(wb->planning());   // restored INTO the halted window (v12)
    // v13: the AI's mustered meetings + the whole order book came along.
    EXPECT_EQ(wb->meetings().meetings().size(), live_meetings);
    EXPECT_EQ(wb->orders().active_orders(), live_orders);
    // The begin-week commit releases the sim exactly like the live session.
    wb->begin_working_week();
    EXPECT(!wb->planning());
    run_ticks(*wb, 10);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- Migration: a v12-shaped file loads with the documented defaults --------
// Emulated exactly like the pre-v11 test: write with the current writer,
// downgrade the header to a v12 stamp — the v12 reader path consumes the
// layout up to the planning tail and ignores the trailing v13/v14 bytes.
// The loader must fall back to the pre-v13 re-derivations: meetings reset,
// stranded meeting modes cleared, police beats re-issued, dice reseeded.
GOC_TEST(savestate_v12_file_loads_with_documented_defaults) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    run_ticks(*w, 120);
    w->debug_set_gang_cash(0, 424242);
    const std::uint32_t week0 = w->week();

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v12");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    EXPECT(restamp_legacy(tmp, 12));

    auto wb = load_world("Scene1");
    EXPECT(wb.has_value());
    if (!wb) return;
    wb->set_ticks_per_week(400);
    wb->scheduler().set_speed_level(0);
    EXPECT(goc::core::load_world_state(*wb, "Scene1", tmp));
    EXPECT_EQ(wb->week(), week0);
    EXPECT_EQ(wb->gangs()[0].cash, 424242);
    // Documented v12 defaults: no meetings, police beats re-issued (the
    // order book itself was not in the file), stranded modes cleared.
    EXPECT_EQ(wb->meetings().meetings().size(), 0u);
    EXPECT(wb->orders().active_orders() > 0u);
    for (const auto& e : wb->entities().all())
        EXPECT(e.week_order_mode < 2);
    run_ticks(*wb, 50);   // and the world runs
    std::error_code ec;
    fs::remove(tmp, ec);
}

// =============================================================================
// GOCS v14 — hostility window + body checksum + skim_kept (QA round-4 wave)
// =============================================================================

// --- v14 fields round-trip exactly -------------------------------------------
// The rolling hostility event window (gang+0x52C), perceived rival power
// (+0x594) and the person skim_kept box (+0x13C) must survive a save/load
// byte-for-byte — the root cause was exactly the window being dropped.
GOC_TEST(savestate_v14_window_power_skim_roundtrip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    run_ticks(*w, 50);

    // Distinctive values through the whole block (window rows, power,
    // skim on the first three persons).
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        for (std::size_t wk = 0; wk < 4; ++wk)
            for (std::size_t r = 0; r < 4; ++r)
                gangs[g].hostility_window[wk][r] = static_cast<std::uint8_t>(
                    r == g ? 0 : 20 * g + 4 * wk + r + 1);
        for (std::size_t r = 0; r < 4; ++r)
            gangs[g].perceived_power[r] =
                r == g ? 0 : static_cast<std::int64_t>(100000 * g + 111 * r + 7);
    }
    auto& ents =
        const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t poked = 0;
    for (std::size_t i = 0; i < ents.size() && poked < 3; ++i) {
        if (ents[i].kind != goc::core::EntityKind::Person) continue;
        ents[i].skim_kept = static_cast<std::int32_t>(1000 + 77 * i);
        ++poked;
    }
    EXPECT_EQ(poked, 3u);
    // The week-scoped digest counters (v14 tail completion): the justice
    // filed/witnessed pair and the defection counters.
    w->justice().set_filed_witnessed(3, 2);
    w->telemetry_mutable().defections = 5;
    w->telemetry_mutable().wk_defections = 1;
    const auto snap_gangs = gangs;
    std::vector<std::int32_t> snap_skim;
    for (const auto& e : ents) snap_skim.push_back(e.skim_kept);

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v14");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Perturb the live values, then load back.
    for (auto& g : gangs) {
        g.hostility_window = {};
        g.perceived_power = {};
    }
    for (auto& e : ents) e.skim_kept = -1;
    w->justice().set_filed_witnessed(0, 0);
    w->telemetry_mutable().defections = 0;
    w->telemetry_mutable().wk_defections = 0;
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    EXPECT_EQ(w->justice().filed_since_weekly(), 3);
    EXPECT_EQ(w->justice().witnessed_since_weekly(), 2);
    EXPECT_EQ(w->telemetry().defections, 5);
    EXPECT_EQ(w->telemetry().wk_defections, 1);

    std::size_t mismatches = 0;
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        if (gangs[g].hostility_window != snap_gangs[g].hostility_window)
            ++mismatches;
        if (gangs[g].perceived_power != snap_gangs[g].perceived_power)
            ++mismatches;
    }
    EXPECT_EQ(mismatches, 0u);
    const auto& all2 = w->entities().all();
    EXPECT_EQ(all2.size(), snap_skim.size());
    std::size_t skim_bad = 0;
    for (std::size_t i = 0; i < all2.size(); ++i)
        if (all2[i].skim_kept != snap_skim[i]) ++skim_bad;
    EXPECT_EQ(skim_bad, 0u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the body checksum refuses corrupt bodies -------------------------
// Round 3 proved a v13 save with 4 KB of zeroed middle loads silently. The
// v14 header checksum must refuse that file BEFORE parsing (world untouched),
// while header-level corruption keeps its existing refusal paths, and an
// intact v14 file still loads.
GOC_TEST(savestate_v14_checksum_rejects_corrupt_body) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    run_ticks(*w, 30);
    w->debug_set_gang_cash(0, 31337);

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_crc");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    const std::vector<char> good = read_all(tmp);
    EXPECT(good.size() > 20000u);   // room for the 4 KB zero-run

    // Control: the intact file loads.
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    EXPECT_EQ(w->gangs()[0].cash, 31337);

    // (a) The repro shape: 4,096 zeroed bytes mid-body. peek still
    // reads the (intact) header — the row lists — but the load refuses.
    {
        std::vector<char> bad = good;
        const std::size_t mid = bad.size() / 2;
        std::fill(bad.begin() + static_cast<std::ptrdiff_t>(mid),
                  bad.begin() + static_cast<std::ptrdiff_t>(mid + 4096),
                  static_cast<char>(0));
        EXPECT(write_all(tmp, bad));
        std::string pscene;
        std::uint32_t pweek = 9999;
        EXPECT(goc::core::peek_save_state(tmp, &pscene, &pweek));
        EXPECT_EQ(pscene, std::string("Scene1"));
        w->debug_set_gang_cash(0, 555);
        EXPECT(!goc::core::load_world_state(*w, "Scene1", tmp));
        EXPECT_EQ(w->gangs()[0].cash, 555);   // refused pre-parse: untouched
    }
    // (b) A single flipped bit in the v14 tail (last 100 bytes) refuses too.
    {
        std::vector<char> bad = good;
        bad[bad.size() - 50] = static_cast<char>(bad[bad.size() - 50] ^ 0x40);
        EXPECT(write_all(tmp, bad));
        EXPECT(!goc::core::load_world_state(*w, "Scene1", tmp));
    }
    // (c) A truncated v14 body refuses gracefully (checksum can't match).
    {
        std::vector<char> bad(good.begin(),
                              good.begin() + static_cast<std::ptrdiff_t>(
                                                 good.size() / 2));
        EXPECT(write_all(tmp, bad));
        EXPECT(!goc::core::load_world_state(*w, "Scene1", tmp));
    }
    // (d) A stored-checksum flip (bytes 8..11) refuses an INTACT body: the
    // field itself is covered by the verify.
    {
        std::vector<char> bad = good;
        bad[9] = static_cast<char>(bad[9] ^ 0x01);
        EXPECT(write_all(tmp, bad));
        EXPECT(!goc::core::load_world_state(*w, "Scene1", tmp));
    }
    // Header corruption unchanged: flipped magic refused at the magic check.
    {
        std::vector<char> bad = good;
        bad[0] = 'X';
        EXPECT(write_all(tmp, bad));
        EXPECT(!goc::core::peek_save_state(tmp, nullptr, nullptr));
        EXPECT(!goc::core::load_world_state(*w, "Scene1", tmp));
    }
    // And the intact bytes still load after all that (no false positives).
    EXPECT(write_all(tmp, good));
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- a mid-combat save replays the echo folds exactly -----------------
// The round-3 finding: a save frozen mid-week during live combat lost the
// in-flight hostility window, so the loaded run folded ZEROS at the next
// weekly think while the continuous run folded the real echo — 66/104
// divergent digest lines over 3 weeks. With the v14 tail the loaded world
// must replay the continuous timeline INCLUDING the folds: same hostility
// books, same windows, same digest, across TWO rollovers.
GOC_TEST(savestate_v14_mid_combat_window_echo_replays) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(combat_tables());
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    run_ticks(*w, 250);   // mid-week 0, agents in motion

    // In-week hostility: the kill paths' direct book bumps, plus PLANTED
    // window bytes (no in-week feed writes the window any more —
    // retail never does — but the array still rides the save and folds
    // weekly, and a v14..v51 save may carry old echo bytes).
    {
        auto& gangs =
            const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
        goc::core::gang_hostility_direct(gangs, 1, 0, 33, "qa4 kill");
        goc::core::gang_hostility_direct(gangs, 2, 1, 33, "qa4 kill");
        if (!gangs[1].human) gangs[1].hostility_window[0][0] = 32;
        if (!gangs[3].human) gangs[3].hostility_window[0][2] = 16;
        // An aged row too: a fold must re-add EVERY window week, not just
        // the head (the retail 4-row re-add).
        if (!gangs[2].human) gangs[2].hostility_window[2][1] = 48;
    }
    bool window_live = false;
    for (const auto& g : w->gangs())
        for (const auto& row : g.hostility_window)
            for (std::uint8_t v : row)
                if (v != 0) window_live = true;
    EXPECT(window_live);   // the save must capture a nonzero window

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v14_echo");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Run A: continuous, across TWO weekly rollovers (fold + age twice).
    run_ticks(*w, 700);
    EXPECT_EQ(w->week(), 2u);
    const std::uint64_t digest_a = world_digest(*w);
    std::vector<std::array<std::uint8_t, 4>> books_a;
    std::vector<std::array<std::array<std::uint8_t, 4>, 4>> windows_a;
    for (const auto& g : w->gangs()) {
        books_a.push_back(g.hostility);
        windows_a.push_back(g.hostility_window);
    }

    // Run B: fresh world + load + the same span.
    auto wb = load_world("Scene1");
    EXPECT(wb.has_value());
    if (!wb) return;
    wb->set_combat_tables(combat_tables());
    wb->set_ticks_per_week(400);
    wb->scheduler().set_speed_level(0);
    EXPECT(goc::core::load_world_state(*wb, "Scene1", tmp));
    run_ticks(*wb, 700);
    EXPECT_EQ(wb->week(), 2u);
    EXPECT_EQ(world_digest(*wb), digest_a);
    std::size_t book_mism = 0, window_mism = 0;
    const auto& gb = wb->gangs();
    EXPECT_EQ(gb.size(), books_a.size());
    for (std::size_t g = 0; g < gb.size(); ++g) {
        if (gb[g].hostility != books_a[g]) ++book_mism;
        if (gb[g].hostility_window != windows_a[g]) ++window_mism;
    }
    EXPECT_EQ(book_mism, 0u);     // the folds replayed identically
    EXPECT_EQ(window_mism, 0u);   // and the aged windows agree
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- QA4- an in-session reload replays like a fresh-process load ------
// The round-4 cert finding: F9 in a LIVE session diverged from the save's
// true continuation (50/77 digest lines, from a one-cell-shifted kill
// onward) while a fresh process replayed the same file byte-exact — the
// bare load_world_state patched the save's record sets onto the live world
// and everything outside them (cells the session burned/churned after the
// save, the justice alert queue, fire scratch) leaked through. The app now
// rebuilds the scene first (the fresh-boot chain); this test pins the CORE
// contract behind that fix: a DIRTY live World, given the boot pass
// (World::load on the same object) + the snapshot apply, must replay the
// continuous timeline checkpoint-for-checkpoint and agree with a fresh
// World given the same file. App-side residue (banners, pre-teardown
// gates, view rebuild) is exercised by the live QA drivers, not headless —
// this is the closest headless equivalent of the F9 path.
GOC_TEST(savestate_qa4cert1_in_session_reload_matches_fresh) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    goc::core::World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_combat_tables(combat_tables());
    w.set_ticks_per_week(400);
    w.scheduler().set_speed_level(0);
    run_ticks(w, 250);   // mid-week 0, agents in motion

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_qa4cert1");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    const std::size_t proj_at_save = w.fire().projectiles().size();

    // Reference continuation: digest checkpoints every 50 ticks across the
    // week-1 rollover (the span the cert's leg A covers in miniature).
    std::vector<std::uint64_t> ref;
    for (int k = 0; k < 6; ++k) {
        run_ticks(w, 50);
        ref.push_back(world_digest(w));
    }
    EXPECT_EQ(w.week(), 1u);

    // Dirty the live session PAST the reference span, the way the cert's
    // session kept living between its save and the F9: more sim (another
    // rollover's churn/AI/population drift) plus a bomb planted on a master
    // business cell — its detonation mutates cell fire/works state and
    // files alerts on cells the save's sparse record sets never mention.
    {
        std::uint16_t bc = 0, br = 0;
        bool found = false;
        for (const goc::core::Cell& c : w.grid()->cells()) {
            if (c.is_business() && c.master_col == 0xFFFF &&
                c.master_row == 0xFFFF) {
                bc = static_cast<std::uint16_t>(c.fine_col);
                br = static_cast<std::uint16_t>(c.fine_row);
                found = true;
                break;
            }
        }
        EXPECT(found);
        goc::core::DefaultRng jitter(7u);
        if (found) w.fire().spawn_projectile(3, bc, br, 1, jitter);
    }
    run_ticks(w, 320);   // fuse 166 detonates in-span; week-2 rollover runs

    // IN-SESSION reload on the SAME World object: the boot pass (scenario
    // re-load) + the snapshot apply — exactly the fixed app sequence.
    EXPECT(w.load(*secs));
    w.set_combat_tables(combat_tables());   // the app re-injects its tables
    EXPECT(goc::core::load_world_state(w, "Scene1", tmp));
    // Boot-pass invariants the bare apply leaked: no live alert backlog, no
    // projectiles beyond the save's own list.
    EXPECT(w.justice().alerts().empty());
    EXPECT_EQ(w.fire().projectiles().size(), proj_at_save);

    // The continuation replays checkpoint-for-checkpoint.
    std::size_t cp_mism = 0;
    for (int k = 0; k < 6; ++k) {
        run_ticks(w, 50);
        if (world_digest(w) != ref[static_cast<std::size_t>(k)]) ++cp_mism;
    }
    EXPECT_EQ(cp_mism, 0u);
    EXPECT_EQ(w.week(), 1u);

    // Fresh-process control: a NEW world + the same file agrees too (the
    // cert's smoke_a_freshB leg, headless).
    auto wf = load_world("Scene1");
    EXPECT(wf.has_value());
    if (!wf) return;
    wf->set_combat_tables(combat_tables());
    wf->set_ticks_per_week(400);
    wf->scheduler().set_speed_level(0);
    EXPECT(goc::core::load_world_state(*wf, "Scene1", tmp));
    run_ticks(*wf, 300);
    EXPECT_EQ(world_digest(*wf), ref.back());
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- QA4- the standalone integrity probe ------------------------------
// verify_save_state gates the in-session reload BEFORE the live scene is
// torn down: it must accept intact files (any loadable version) and refuse
// exactly what the loader's own front gates refuse — bad magic, corrupt or
// truncated v14 bodies, flipped stored checksums, missing files.
GOC_TEST(savestate_qa4cert1_verify_probe) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::string tmp =
        goctest::temp_fixture("goc_savestate_verify");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    const std::vector<char> good = read_all(tmp);
    EXPECT(goc::core::verify_save_state(tmp));   // intact v14: accepted
    {   // body byte flip: refused by the checksum
        std::vector<char> bad = good;
        bad[good.size() / 2] = static_cast<char>(bad[good.size() / 2] ^ 0x40);
        EXPECT(write_all(tmp, bad));
        EXPECT(!goc::core::verify_save_state(tmp));
    }
    {   // truncated body: refused
        std::vector<char> bad(good.begin(),
                              good.begin() + static_cast<std::ptrdiff_t>(
                                                 good.size() / 2));
        EXPECT(write_all(tmp, bad));
        EXPECT(!goc::core::verify_save_state(tmp));
    }
    {   // stored-checksum flip over an intact body: refused
        std::vector<char> bad = good;
        bad[9] = static_cast<char>(bad[9] ^ 0x01);
        EXPECT(write_all(tmp, bad));
        EXPECT(!goc::core::verify_save_state(tmp));
    }
    {   // bad magic: refused
        std::vector<char> bad = good;
        bad[0] = 'X';
        EXPECT(write_all(tmp, bad));
        EXPECT(!goc::core::verify_save_state(tmp));
    }
    // Legacy stamp (no checksum field): magic/version gate only — accepted,
    // same guarantee the loader itself has for pre-v14 files.
    EXPECT(write_all(tmp, good));
    EXPECT(restamp_legacy(tmp, 13));
    EXPECT(goc::core::verify_save_state(tmp));
    // Missing file: refused.
    std::error_code ec;
    fs::remove(tmp, ec);
    EXPECT(!goc::core::verify_save_state(tmp));
}

// --- SG4-01 (GOCS v15): eliminated gangs stay dead through BOTH topologies ---
// The round-4 soak finding: GangDef::active/elim_week rode no save version,
// so every scene-rebuilding load (fresh boot, menu load, Continue, and the
// QA4- in-session reroute) re-actived eliminated gangs — a zombie
// survived one rollover (blocking WinEliminate, feeding ghost hostility),
// then re-collapsed with the tombstone restamped to the reload week
// (soak r4b: "ELIMINATED week 6" vs the true week 5). v15 serializes the
// pair; this pins the round-trip through the in-session topology (scene
// re-load on the SAME World + snapshot), the fresh-world topology, 3+
// weekly rollovers of stay-dead, WinEliminate latchability against the
// survivors, and the documented v14 legacy default (resurrection).
GOC_TEST(savestate_v15_tombstone_survives_both_load_topologies) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    goc::core::World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_combat_tables(combat_tables());
    w.set_ticks_per_week(400);
    w.scheduler().set_speed_level(0);
    run_ticks(w, 120);

    // Broke-eliminate the first AI gang (the soak bankruptcy recipe in
    // miniature): a deep-negative treasury trips the `broke` trigger AND
    // fails every survive gate (cash >= 2000) at the next weekly sweep.
    std::size_t victim = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) { victim = g; break; }
    EXPECT(victim != SIZE_MAX);
    if (victim == SIZE_MAX) return;
    w.debug_set_gang_cash(victim, -50000);
    run_ticks(w, 400);   // crosses the week-1 rollover -> elimination sweep
    EXPECT(!w.gangs()[victim].active);
    const std::uint16_t ew = w.gangs()[victim].elim_week;
    EXPECT(ew >= 1u);

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v15_tomb");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    run_ticks(w, 200);   // keep the pre-reload session dirty

    // Topology 1 — IN-SESSION (the QA4- route): scenario re-load on
    // the same World (re-actives every authored gang), then the snapshot.
    EXPECT(w.load(*secs));
    EXPECT(w.gangs()[victim].active);   // the resurrection hazard, pre-apply
    w.set_combat_tables(combat_tables());
    EXPECT(goc::core::load_world_state(w, "Scene1", tmp));
    EXPECT(!w.gangs()[victim].active);
    EXPECT_EQ(w.gangs()[victim].elim_week, ew);
    run_ticks(w, 1200);   // three more rollovers: stays dead, week keeps
    EXPECT(!w.gangs()[victim].active);
    EXPECT_EQ(w.gangs()[victim].elim_week, ew);   // no restamp, no re-collapse

    // Topology 2 — FRESH world (fresh-process boot chain).
    auto wf = load_world("Scene1");
    EXPECT(wf.has_value());
    if (!wf) return;
    wf->set_combat_tables(combat_tables());
    wf->set_ticks_per_week(400);
    wf->scheduler().set_speed_level(0);
    EXPECT(goc::core::load_world_state(*wf, "Scene1", tmp));
    EXPECT(!wf->gangs()[victim].active);
    EXPECT_EQ(wf->gangs()[victim].elim_week, ew);
    run_ticks(*wf, 400);
    EXPECT(!wf->gangs()[victim].active);
    EXPECT_EQ(wf->gangs()[victim].elim_week, ew);
    // WinEliminate still latchable against the SURVIVORS: with the other
    // AI gangs gone too, the v15-loaded tombstone must count as dead in
    // live_opp (a zombie here blocked the latch for its window).
    {
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(wf->gangs());
        for (std::size_t g = 0; g < gangs.size(); ++g)
            if (!gangs[g].human && g != victim) gangs[g].active = false;
        EXPECT(wf->evaluate_weekly_outcome() == goc::core::Outcome::WinEliminate);
    }

    // Legacy default — a v14-stamped body resurrects (documented): the
    // version restamp keeps the checksum valid (the version dword sits
    // before the checksum field) and v14 parsing stops before the v15
    // tail, so the flags stay the scenario base's all-active.
    EXPECT(restamp_legacy(tmp, 14));
    auto wl = load_world("Scene1");
    EXPECT(wl.has_value());
    if (!wl) return;
    wl->set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(*wl, "Scene1", tmp));
    EXPECT(wl->gangs()[victim].active);          // legacy semantics
    EXPECT_EQ(wl->gangs()[victim].elim_week, 0u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- GOCS v16: the remit digest counters ride the save ------------------------
// QA round-5 baseline cert smoke (j): the SG4-02 observability counters
// (v0.13.48) had no save tail, so an in-session F9 mid-week zeroed them and
// the replayed week's `remit:` digest under-counted the pre-save span — the
// only line differing in an otherwise byte-exact war-window replay (serves
// 74 vs 99). v16 serializes the four; a v15-stamped body resets them to the
// fresh-world zeros (in-session and fresh-process loads agree either way).
GOC_TEST(savestate_v16_remit_counters_roundtrip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    run_ticks(*w, 50);

    w->telemetry_mutable().wk_collect_serves = 99;
    w->telemetry_mutable().wk_collect_refusals = 3;
    w->telemetry_mutable().wk_collect_take = 4820;
    w->telemetry_mutable().wk_shakedown_take = 1130;

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v16");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Perturb (the mid-week in-session F9 shape), then load back.
    w->telemetry_mutable().wk_collect_serves = 0;
    w->telemetry_mutable().wk_collect_refusals = 0;
    w->telemetry_mutable().wk_collect_take = 0;
    w->telemetry_mutable().wk_shakedown_take = 0;
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    EXPECT_EQ(w->telemetry().wk_collect_serves, 99);
    EXPECT_EQ(w->telemetry().wk_collect_refusals, 3);
    EXPECT_EQ(w->telemetry().wk_collect_take, 4820);
    EXPECT_EQ(w->telemetry().wk_shakedown_take, 1130);

    // Legacy default: a v15-stamped body (version dword sits before the
    // checksum field, so the restamp keeps the checksum valid; v15 parsing
    // stops before the v16 tail) resets the four to zero even when the
    // live session carries values.
    EXPECT(restamp_legacy(tmp, 15));
    w->telemetry_mutable().wk_collect_serves = 55;
    w->telemetry_mutable().wk_collect_refusals = 5;
    w->telemetry_mutable().wk_collect_take = 777;
    w->telemetry_mutable().wk_shakedown_take = 888;
    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    EXPECT_EQ(w->telemetry().wk_collect_serves, 0);
    EXPECT_EQ(w->telemetry().wk_collect_refusals, 0);
    EXPECT_EQ(w->telemetry().wk_collect_take, 0);
    EXPECT_EQ(w->telemetry().wk_shakedown_take, 0);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v17: the expansion-window fidelity pin (SG5-02) -------------------
// THE round-5 class the certified pin set structurally could not see:
// boundary autosaves and war-window saves replay byte-exact on the broken
// build, but a save taken MID-WEEK with dense in-flight movement work
// (musters walking, fetch journeys live, kerb holds engaged) reloads into
// a world that legally re-paces its collect/movement work — the journey
// walk-stall watchdog pin re-armed ("a loaded journey just re-measures"),
// handing every in-flight stall up to kWalkStallUnits of extra budget, and
// the kerb-hold flag read stale-false between heavy passes (wk-15: 39/60
// digest lines; wk-2/3 window: 44-101 lines in EVERY topology; robustness
// bisect v0.13.45-52). The v17 tail serializes the pins + hold ages + hold
// flags; this pin drives the minimal robustness shape headlessly: run into
// week 2 at 10X with journeys live, save mid-week, ride to the wk-3+ span
// — the continuous world, a fresh-load replay, and a second fresh-load
// replay must agree at every checkpoint.
GOC_TEST(savestate_v17_expansion_window_replays_continuous) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(combat_tables());
    // Diagnostic overrides (GOC_QA6_DIAG_TICKS / _TPW / _PLAN): move the
    // save moment / week length / planning policy for bisects; the default
    // is the pinned shape.
    int save_ticks = 750;
    int tpw = 3000;
    bool plan = false;
    {
        char buf[32];
        std::size_t len = 0;
        if (getenv_s(&len, buf, sizeof(buf), "GOC_QA6_DIAG_TICKS") == 0 &&
            len != 0)
            save_ticks = std::atoi(buf);
        if (getenv_s(&len, buf, sizeof(buf), "GOC_QA6_DIAG_TPW") == 0 &&
            len != 0)
            tpw = std::atoi(buf);
        if (getenv_s(&len, buf, sizeof(buf), "GOC_QA6_DIAG_PLAN") == 0 &&
            len != 0)
            plan = buf[0] == '1';
    }
    w->set_ticks_per_week(static_cast<std::uint32_t>(tpw));
    w->scheduler().set_speed_level(4);   // 10X: tick_scale 10, busy window
    // The app's autoplay runs planning-enabled with an instant auto-commit
    // at every rollover; the diag hook mirrors it for trajectory parity.
    const auto pump = [&](goc::core::World& ww, int n) {
        if (!plan) { run_ticks(ww, n); return; }
        ww.set_planning_enabled(true);
        const double ts = ww.scheduler().tick_seconds();
        for (int i = 0; i < n; ++i) {
            ww.advance(ts);
            if (ww.planning()) ww.begin_working_week();
        }
    };

    // Ride into mid-week 2: two muster rollovers behind us, collect crews
    // and fetch journeys in flight (the robustness lane's wk-2 rollover
    // +5 s save moment, headless).
    pump(*w, save_ticks);
    if (save_ticks == 750 && tpw == 3000) EXPECT_EQ(w->week(), 2u);
    std::printf("  save moment: week %u, %zu active journeys, %zu live "
                "meetings\n",
                w->week(), w->driving().active_journeys(),
                w->meetings().meetings().size());
    // The moment must carry live movement work or the pin pins nothing.
    EXPECT(w->driving().active_journeys() > 0u);

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v17_expwin");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // B loads FIRST so the save moment can be field-diffed against the
    // donor before either side runs.
    auto wb = load_world("Scene1");
    EXPECT(wb.has_value());
    if (!wb) return;
    wb->set_combat_tables(combat_tables());
    wb->set_ticks_per_week(static_cast<std::uint32_t>(tpw));
    wb->scheduler().set_speed_level(4);
    EXPECT(goc::core::load_world_state(*wb, "Scene1", tmp));
    {
        const auto& ea = w->entities().all();
        const auto& eb = wb->entities().all();
        int diffs = 0;
        for (std::size_t i = 0; i < ea.size() && i < eb.size(); ++i) {
            const auto& a = ea[i];
            const auto& b = eb[i];
            if (a.fine_col != b.fine_col || a.fine_row != b.fine_row ||
                a.sub_x != b.sub_x || a.sub_y != b.sub_y ||
                a.facing != b.facing || a.frame != b.frame ||
                a.action != b.action || a.aboard != b.aboard) {
                if (++diffs <= 8)
                    std::printf("  [t0 diff] #%zu tag %u gang %d src %02X "
                                "(%u,%u %d,%d f%u fr%u a%u ab%d) vs "
                                "(%u,%u %d,%d f%u fr%u a%u ab%d)\n",
                                i, a.raw_tag, a.gang, a.source_section,
                                a.fine_col, a.fine_row, a.sub_x, a.sub_y,
                                a.facing, a.frame, a.action,
                                a.aboard ? 1 : 0, b.fine_col, b.fine_row,
                                b.sub_x, b.sub_y, b.facing, b.frame,
                                b.action, b.aboard ? 1 : 0);
            }
        }
        std::printf("  [t0] entity diffs at load: %d; progress %llu/%llu\n",
                    diffs,
                    static_cast<unsigned long long>(w->week_progress_ticks()),
                    static_cast<unsigned long long>(
                        wb->week_progress_ticks()));
    }

    // A and B in LOCKSTEP through the fine window (both worlds at the SAME
    // tick per checkpoint, so a divergence can be field-diffed in place),
    // then the two coarse checkpoints across the rollover span.
    // GOC_QA6_DIAG_FINE overrides the fine-window chunk (25 default; a
    // larger chunk stretches the lockstep across a weekly rollover).
    int fine_chunk = 25;
    {
        char buf[16];
        std::size_t len = 0;
        if (getenv_s(&len, buf, sizeof(buf), "GOC_QA6_DIAG_FINE") == 0 &&
            len != 0)
            fine_chunk = std::atoi(buf);
    }
    std::uint64_t da1, da2, da3, db1, db2, db3;
    bool fine_reported = false;
    for (int k = 0; k < 8; ++k) {
        pump(*w, fine_chunk);
        pump(*wb, fine_chunk);
        if (!fine_reported && world_digest(*wb) != world_digest(*w)) {
            std::printf("  [diag] first fine divergence in ticks %d..%d\n",
                        k * fine_chunk + 1, (k + 1) * fine_chunk);
            fine_reported = true;
            // Fingerprint the leaking subsystem: the entity-field diff at
            // the SAME tick names the divergent agents directly.
            const auto& ea = w->entities().all();
            const auto& eb = wb->entities().all();
            int shown = 0;
            for (std::size_t i = 0; i < ea.size() && i < eb.size(); ++i) {
                const auto& a = ea[i];
                const auto& b = eb[i];
                if (a.fine_col != b.fine_col || a.fine_row != b.fine_row ||
                    a.sub_x != b.sub_x || a.sub_y != b.sub_y ||
                    a.frame != b.frame || a.action != b.action ||
                    a.till != b.till) {
                    if (++shown <= 10)
                        std::printf("    [dv] #%zu tag %u gang %d src %02X "
                                    "A(%u,%u %d,%d fr%u a%u $%d) "
                                    "B(%u,%u %d,%d fr%u a%u $%d)\n",
                                    i, a.raw_tag, a.gang, a.source_section,
                                    a.fine_col, a.fine_row, a.sub_x, a.sub_y,
                                    a.frame, a.action, a.till, b.fine_col,
                                    b.fine_row, b.sub_x, b.sub_y, b.frame,
                                    b.action, b.till);
                }
            }
            std::printf("    [dv] total divergent entities: %d\n", shown);
            // Subsystem fingerprint via the save-image section hashes.
            const auto ha = goc::core::debug_save_section_hashes(*w);
            const auto hb = goc::core::debug_save_section_hashes(*wb);
            for (std::size_t i = 0; i < ha.size() && i < hb.size(); ++i)
                if (ha[i].second != hb[i].second)
                    std::printf("    [dv] section '%s' differs\n",
                                ha[i].first.c_str());
        }
    }
    da1 = world_digest(*w);
    db1 = world_digest(*wb);
    pump(*w, 200);
    pump(*wb, 200);
    da2 = world_digest(*w);
    db2 = world_digest(*wb);
    pump(*w, 200);
    pump(*wb, 200);
    da3 = world_digest(*w);
    db3 = world_digest(*wb);

    // B2: loads are deterministic (the observable: fresh loads of
    // the same bytes may not differ from EACH OTHER).
    auto wc = load_world("Scene1");
    EXPECT(wc.has_value());
    if (!wc) return;
    wc->set_combat_tables(combat_tables());
    wc->set_ticks_per_week(static_cast<std::uint32_t>(tpw));
    wc->scheduler().set_speed_level(4);
    EXPECT(goc::core::load_world_state(*wc, "Scene1", tmp));
    pump(*wc, 8 * fine_chunk + 400);   // the exact span legs A/B covered
    const std::uint64_t dc3 = world_digest(*wc);

    if (da1 != db1 || da2 != db2 || da3 != db3)
        std::printf("  DIVERGED: ckpt1 %d ckpt2 %d ckpt3 %d (wk %u/%u "
                    "g0 $%lld/$%lld serves %d/%d)\n",
                    da1 == db1, da2 == db2, da3 == db3, w->week(),
                    wb->week(),
                    static_cast<long long>(w->gangs()[0].cash),
                    static_cast<long long>(wb->gangs()[0].cash),
                    w->telemetry().wk_collect_serves,
                    wb->telemetry().wk_collect_serves);
    EXPECT_EQ(da1, db1);   // replay tracks the continuous run...
    EXPECT_EQ(da2, db2);
    EXPECT_EQ(da3, db3);   // ...through the wk-3 rollover span
    EXPECT_EQ(db3, dc3);   // and loads agree with each other (gate)
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the planning-moment fidelity pin (the twice-learned
// mandate) -------------------------------------------------------------------
// THE round-7 class the certified pin set structurally could not see: a save
// taken INSIDE the pre-week planning halt (the parked muster window, live AI
// meetings, the held plans) must replay the committed week bit-identically
// on every fresh load, at ANY pump batching or wall pacing — the whole
// halt→commit→week chain is a pure function of (serialized state, executed
// ticks). the shape: identical-input fresh loads of one v18 planning
// fixture committed DIFFERENT weeks (a war kill in one leg only, the $2,000
// g2 cash delta, drafts 0 vs 1) while the halt itself ran zero scheduler
// ticks — non-tick state fed the commit. Retail's chain is strictly
// tick-keyed on the frame/wall axis (SG7-01 adjudication, wave-7), so any
// pump/wall sensitivity here is a deviation, never faithful.
//
// The pin drives that contract on three axes:
//   1. HALT PURITY: four parked windows with wildly different pump counts
//      and frame paces (0 / 720@60fps / 90@7.5fps / 2880@240fps) run ZERO
//      ticks and leave the commit-input state hash-identical (every
//      save-image section, hdr_meta included — fresh legs share the whole
//      header).
//   2. THE COMMITTED WEEK: each leg then commits and rides to the next halt
//      under a DIFFERENT tick batching (1-tick pumps / 8-tick bursts /
//      mixed cycles / capped catch-up slew) — four fresh loads, all-pairs
//      digest + section-hash identical (the bar).
//   3. IN-SESSION ≡ FRESH: the donor world that wrote the fixture commits
//      its own copy of the week under yet another pacing and must agree
//      with every fresh leg (QA4- extended to the planning moment;
//      hdr_meta excluded — the donor's lifetime tick counter legitimately
//      differs).
GOC_TEST(savestate_planning_moment_replay_fidelity) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(combat_tables());
    w->set_ticks_per_week(3000);
    w->scheduler().set_speed_level(4);   // 10X, the pinned baseline speed
    w->set_planning_enabled(true);
    // Ride to the week-1 rollover: the planner halts the sim inside the
    // muster window (AI weekly turns already run, meetings live).
    {
        int budget = 4000;
        const double ts = w->scheduler().tick_seconds();
        while (!w->planning() && budget-- > 0) w->advance(ts);
    }
    EXPECT(w->planning());
    EXPECT_EQ(w->week(), 1u);
    std::printf("  fixture moment: week %u halt, %zu live meetings, "
                "%zu journeys\n",
                w->week(), w->meetings().meetings().size(),
                w->driving().active_journeys());
    // The moment must carry a live muster or the pin pins nothing.
    EXPECT(!w->meetings().meetings().empty());

    const std::string tmp = goctest::temp_fixture("goc_savestate_planmoment");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Named section hashes, minus rows excluded per contract. hdr_meta
    // carries the informational lifetime tick counter (re-stamped
    // from the live scheduler, never sim-read).
    using HashRows = std::vector<std::pair<std::string, std::uint64_t>>;
    const auto hash_diff = [](const HashRows& a, const HashRows& b,
                              bool skip_hdr_meta) {
        std::string diff;
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
            if (skip_hdr_meta && a[i].first == "hdr_meta") continue;
            if (a[i].second != b[i].second) {
                if (!diff.empty()) diff += ' ';
                diff += a[i].first;
            }
        }
        return diff;
    };

    // Leg pacing plans: parked-window pump count x frame dt, then the
    // committed week's batch dt cycle (0 terminates = reuse from start).
    struct LegPlan {
        const char* name;
        int halt_pumps;
        double halt_dt;
        double week_dt[4];
    };
    static const LegPlan kLegs[4] = {
        {"A 0 parked pumps, 1-tick week pumps", 0, 0.0, {0.030, 0, 0, 0}},
        {"B 720@60fps parked, 8-tick bursts", 720, 1.0 / 60.0,
         {0.24, 0, 0, 0}},
        {"C 90@7.5fps parked, mixed batches", 90, 1.0 / 7.5,
         {0.031, 0.13, 0.19, 0.043}},
        {"D 2880@240fps parked, capped slew", 2880, 1.0 / 240.0,
         {1.0, 0, 0, 0}},
    };
    std::uint64_t digest[4] = {};
    HashRows commit_hash[4];
    HashRows week_hash[4];
    for (int leg = 0; leg < 4; ++leg) {
        auto wl = load_world("Scene1");
        EXPECT(wl.has_value());
        if (!wl) return;
        wl->set_combat_tables(combat_tables());
        wl->set_ticks_per_week(3000);
        wl->scheduler().set_speed_level(4);
        wl->set_planning_enabled(true);
        EXPECT(goc::core::load_world_state(*wl, "Scene1", tmp));
        EXPECT(wl->planning());   // restored INTO the halted window
        // v19: the fixture carries the halt's own 1X slam — the loaded
        // timeline's speed comes from the FILE, never from this leg's
        // pre-load level (set to 10X above, exactly to prove the point).
        EXPECT_EQ(wl->scheduler().speed_level(), 0);
        // The parked window: any pump count at any pace runs ZERO ticks.
        const std::uint64_t held = wl->sim_ticks();
        int parked_ticks = 0;
        for (int i = 0; i < kLegs[leg].halt_pumps; ++i)
            parked_ticks += wl->advance(kLegs[leg].halt_dt);
        EXPECT_EQ(parked_ticks, 0);
        EXPECT_EQ(wl->sim_ticks(), held);
        // The commit-input state after the parked window.
        commit_hash[leg] = goc::core::debug_save_section_hashes(*wl);
        // Commit and ride the working week to the next halt under this
        // leg's batching. Every leg re-raises 10X at week-2 tick 0 (the
        // halt slammed speed to 1X, the 0x65FA00 step-4 reset).
        wl->begin_working_week();
        wl->scheduler().set_speed_level(4);
        int budget = 6000, cyc = 0;
        while (!wl->planning() && budget-- > 0) {
            double dt = kLegs[leg].week_dt[cyc % 4];
            if (dt <= 0.0) { cyc = 0; dt = kLegs[leg].week_dt[0]; }
            wl->advance(dt);
            ++cyc;
        }
        EXPECT(wl->planning());
        EXPECT_EQ(wl->week(), 2u);
        digest[leg] = world_digest(*wl);
        week_hash[leg] = goc::core::debug_save_section_hashes(*wl);
        std::printf("  leg %s: wk %u digest %016llx\n", kLegs[leg].name,
                    wl->week(),
                    static_cast<unsigned long long>(digest[leg]));
    }

    // 1. Halt purity: the commit-input state is pump/wall-invariant.
    for (int i = 1; i < 4; ++i) {
        const std::string d = hash_diff(commit_hash[0], commit_hash[i], false);
        if (!d.empty())
            std::printf("  COMMIT-STATE DRIFT leg A vs %c: %s\n", 'A' + i,
                        d.c_str());
        EXPECT(d.empty());
    }
    // 2. The committed week: all-pairs identical (the bar, 6 pairs).
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j) {
            if (digest[i] != digest[j]) {
                std::printf("  WEEK DIVERGED %c vs %c: %s\n", 'A' + i,
                            'A' + j,
                            hash_diff(week_hash[i], week_hash[j], false)
                                .c_str());
            }
            EXPECT_EQ(digest[i], digest[j]);
        }
    // 3. In-session ≡ fresh: the donor commits its own week copy.
    w->begin_working_week();
    w->scheduler().set_speed_level(4);
    {
        int budget = 6000;
        while (!w->planning() && budget-- > 0) w->advance(0.09);
    }
    EXPECT(w->planning());
    EXPECT_EQ(w->week(), 2u);
    const std::uint64_t donor_digest = world_digest(*w);
    if (donor_digest != digest[0])
        std::printf("  DONOR DIVERGED vs leg A: %s\n",
                    hash_diff(goc::core::debug_save_section_hashes(*w),
                              week_hash[0], true)
                        .c_str());
    EXPECT_EQ(donor_digest, digest[0]);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v19: the scheduler speed level rides the save -----------------------------
// The retail city+0x16D8 byte (serialized inside retail's city block):
// a v19 load restores the FILE's speed level — the pre-load session's live
// level (boot flags, in-session fast-forward) no longer leaks into the
// loaded timeline's per-tick deltas. A v18-stamped file keeps the legacy
// inherit-the-live-speed semantics, documented in the format ledger.
GOC_TEST(savestate_v19_speed_level_roundtrip_and_legacy) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(2);   // donor saves at 4X
    run_ticks(*w, 20);
    // Pin the v20 tail to its 20-byte empty shape (no identity entries,
    // no live squads) so the corrupt arm below can address the speed
    // byte positionally — the run above may have fired identity writers.
    for (auto& e :
         const_cast<goc::core::EntityStore&>(w->entities()).all_mutable())
        e.identity_known_mask = 0;
    EXPECT(w->raid_squads().squads().empty());
    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v19_speed");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // v19 load: the file's level (2) replaces the live level (4).
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    w2->set_ticks_per_week(400);
    w2->scheduler().set_speed_level(4);
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->scheduler().speed_level(), 2);

    // Legacy (v18 stamp): the live level persists across the load.
    EXPECT(restamp_legacy(tmp, 18));
    auto w3 = load_world("Scene1");
    EXPECT(w3.has_value());
    if (!w3) return;
    w3->set_ticks_per_week(400);
    w3->scheduler().set_speed_level(3);
    EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
    EXPECT_EQ(w3->scheduler().speed_level(), 3);

    // A corrupt level byte (>4) refuses the load.
    {
        EXPECT(restamp_legacy(tmp, 19));   // restore the v19 stamp
        std::vector<char> bytes = read_all(tmp);
        // The speed byte is the LAST byte of the writer's "v19" section.
        // Located with the writer's own section ruler (debug_save_section_ends,
        // measured from the image END so the header's scene name cancels) —
        // no per-tail byte sums: a new version rung, or one slotted in at
        // integration, needs no edit here.
        std::size_t img_n = 0, v19_end = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img_n))
            if (name == "v19") v19_end = end;
        EXPECT(v19_end > 0 && img_n >= v19_end);
        EXPECT(bytes.size() > img_n - v19_end + 1);
        bytes[bytes.size() - (img_n - v19_end) - 1] = 9;   // speed
        // Checksum covers the body — recompute? No: corrupt-tail refusal
        // must come from the LEVEL gate, so keep the checksum valid by
        // rewriting it the way the writer does.
        if (bytes.size() > 12) {
            std::uint32_t h = 2166136261u;
            for (std::size_t i = 12; i < bytes.size(); ++i) {
                h ^= static_cast<std::uint8_t>(bytes[i]);
                h *= 16777619u;
            }
            std::memcpy(bytes.data() + 8, &h, 4);
        }
        EXPECT(write_all(tmp, bytes));
        // Refused at the level gate (a hand-crafted file — the checksum
        // was recomputed above; refusal is the loader's out-of-range
        // convention for tail fields, same as the v18 index gate).
        auto w4 = load_world("Scene1");
        EXPECT(w4.has_value());
        if (!w4) return;
        EXPECT(!goc::core::load_world_state(*w4, "Scene1", tmp));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v21 -> v22: the wave-12 tail ladder rung ---------------------------------
// A v21 file (the newest pre-wave-12 dialect) must load with the documented
// wave-12 defaults in BOTH topologies: calm mayor channels, no live election
// race, re-armed audit/snitch stamps, zero employed-police books, armory
// rows 6..9 empty, and the lagged diplomacy arrow seeded from the file's own
// stance matrix — never the pre-load session's live state. The v22 stamp of
// the same bytes restores everything.
GOC_TEST(savestate_v21_file_defaults_wave12_state) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    std::size_t rival = human == 0 ? 1 : 0;

    // Heat every wave-12 surface the v22 tail serializes.
    w->mayor_sentiment().hostility[rival] = 200;
    w->mayor_sentiment().counter[human] = 40;
    w->debug_set_gang_cash(human, 500000);
    EXPECT(w->politics_audit(human));                  // stamps audit_week1
    EXPECT(w->snitch_buy(human, rival) >= 0);          // stamps snitch_week1
    {
        // Employ Police enlists an officer on the RETAINED lawyer's
        // payroll — give the human a lawyer first.
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
        if (gangs[human].attorney_index1 == 0)
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].kind == goc::core::EntityKind::Person &&
                    all[i].alive && all[i].gang == static_cast<int>(human) &&
                    all[i].raw_tag != 31) {
                    all[i].raw_tag = 27;
                    gangs[human].attorney_index1 =
                        static_cast<std::uint32_t>(i) + 1;
                    break;
                }
    }
    EXPECT(w->employ_police(human));                   // books a precinct
    // S28 (main's approval; the authored words, from 3b6923d3): Scene1's human starts with word
    // 206's rifles on the rifle slot (+0x338, code 1: the loader 0x4474A0 @0x447633, the hire
    // 0x6D8D10 L39-L56), so the buy adds one to that count, not to 0.
    const std::int32_t rifles0 = w->armory(human)[6];
    EXPECT(w->buy_armory(human, 6));                   // an row (rifle)
    // Aggression: the player's own stance byte (every level writes only
    // that byte + its aggr mirror, 0x74EF40).
    w->set_player_stance(human, rival, 3);
    // The lagged snapshot updates at ROLLOVERS only: at save time it still
    // carries the fresh-scene Cease-Fire default — the v22 arm must
    // restore that serialized 2 (not re-derive from the live stance).
    EXPECT_EQ(w->rival_stance_lagged(human, rival), 2);
    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v21_ladder");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // v22 load (fresh world): everything restores.
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        w2->set_ticks_per_week(400);
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT_EQ(static_cast<int>(
                      w2->mayor_sentiment().hostility[rival]), 200);
        EXPECT_EQ(static_cast<int>(w2->mayor_sentiment().counter[human]),
                  40);
        EXPECT(!w2->politics_audit(human));   // this week's stamp restored
        EXPECT(!w2->snitch_available(human));
        EXPECT_EQ(w2->politics().employed_police[human], 1);
        EXPECT_EQ(w2->armory(human)[6], rifles0 + 1);   // S28: the bought rifle, saved
        EXPECT_EQ(static_cast<int>(w2->gangs()[human].stance[rival]), 3);
        // The SERIALIZED lagged snapshot (2), not a stance re-seed (3).
        EXPECT_EQ(w2->rival_stance_lagged(human, rival), 2);
    }

    // v21 restamp, IN-SESSION topology: load into a world whose live
    // wave-12 state is hot — the file must win with the documented
    // defaults, not the session's leftovers.
    EXPECT(restamp_legacy(tmp, 21));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        w3->set_ticks_per_week(400);
        w3->mayor_sentiment().hostility[human] = 255;   // hot session state
        w3->politics().race_active = true;
        w3->politics().employed_police[human] = 7;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        for (int g = 0; g < 4; ++g) {
            EXPECT_EQ(static_cast<int>(w3->mayor_sentiment().hostility[
                          static_cast<std::size_t>(g)]),
                      0);
            EXPECT_EQ(static_cast<int>(w3->mayor_sentiment().counter[
                          static_cast<std::size_t>(g)]),
                      0);
            EXPECT_EQ(w3->politics().employed_police[
                          static_cast<std::size_t>(g)],
                      0);
        }
        EXPECT(!w3->politics().race_active);
        EXPECT_EQ(w3->politics().principal_a_index1, 0u);
        EXPECT_EQ(w3->politics().mayor_person_index1, 0u);
        EXPECT(w3->politics_audit(human));       // stamp re-armed (once...)
        EXPECT(!w3->politics_audit(human));      // ...a week still holds
        EXPECT(w3->snitch_available(human));
        // Rows empty; the legacy six untouched by the default.
        EXPECT_EQ(w3->armory(human)[6], 0);
        EXPECT_EQ(w3->armory(human)[9], 0);
        // The lagged arrow seeds from the FILE's stance matrix (3), never
        // the pre-load session's live snapshot — the pre-v22 default.
        EXPECT_EQ(static_cast<int>(w3->gangs()[human].stance[rival]), 3);
        EXPECT_EQ(w3->rival_stance_lagged(human, rival), 3);
        // Graph-series samples empty on every history row (pre-v22 ring).
        for (const auto& hs : w3->history())
            EXPECT(hs.gang_power.empty());
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v22 -> v23: the wave-13 snitch-identity rung ------------------------------
// A v23 file restores the serialized snitch person (quality + attitude
// channels — observable through quality and the quote's price); a v22
// restamp of the same bytes keeps the FRESH SCENE-BUILD rolls, which are
// deterministic per scene, so every load topology agrees with a fresh boot.
GOC_TEST(savestate_v23_snitch_identity_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    std::size_t rival = human == 0 ? 1 : 0;
    const int q_fresh = w->snitch_quality(human);
    EXPECT(q_fresh >= 1 && q_fresh <= 3);
    const int quote_fresh = w->snitch_quote(human, rival);
    EXPECT(quote_fresh >= 0);

    const std::string tmp = goctest::temp_fixture("goc_savestate_v23_snitch");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // v23 load: the serialized identity restores (same quality + quote).
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT_EQ(w2->snitch_quality(human), q_fresh);
        EXPECT_EQ(w2->snitch_quote(human, rival), quote_fresh);
    }
    // v22 restamp: the fresh scene-build rolls stand — and they equal the
    // fresh boot's (deterministic per scene), so topologies agree.
    EXPECT(restamp_legacy(tmp, 22));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        EXPECT_EQ(w3->snitch_quality(human), q_fresh);
        EXPECT_EQ(w3->snitch_quote(human, rival), quote_fresh);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v23 -> v24: the generation-identity rung -----------------------------------
// The v24 header carries the GENERATION IDENTITY (the human gang's display
// name + the per-gang boot-seeded garage-car counts) for the "New City #"
// regeneration chain (the wave-13 v0.13.132 filed candidate). The rung:
// peek reads it from a v24 file; a v23 restamp of the same bytes reports NO
// identity and still loads through the whole pre-v24 ladder (the header
// bytes excise cleanly); the deep-legacy v13 rung crosses the checksum
// boundary too. Authored scenes carry the fields inertly (the regen chain
// only consumes them for generated-city titles).
GOC_TEST(savestate_v24_generation_identity_header_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_human_gang_name("Al Cabone");
    // The live store's boot-seeded garage cohort, per gang (what the
    // writer must record): Scene1's stock counts via the garage top-up.
    std::array<std::uint8_t, 4> want_garage{};
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 13 &&
            e.source_section == goc::core::DrivingSystem::kSeedSource &&
            e.gang >= 0 && e.gang < 4)
            ++want_garage[static_cast<std::size_t>(e.gang)];
    std::size_t total = 0;
    for (const std::uint8_t c : want_garage) total += c;
    EXPECT(total > 0);   // Scene1 seeds a non-trivial garage cohort

    const std::string tmp = goctest::temp_fixture("goc_savestate_v24_ident");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // v24 peek: identity present, leader + garage vector exact.
    {
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(tmp, &gi));
        EXPECT(gi.present);
        EXPECT_EQ(gi.leader_name, std::string("Al Cabone"));
        for (std::size_t g = 0; g < 4; ++g)
            EXPECT_EQ(static_cast<int>(gi.garages[g]),
                      static_cast<int>(want_garage[g]));
    }
    // ...and the v24 file loads (the reader walks the new header fields).
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        std::size_t human = 0;
        for (std::size_t g = 0; g < w2->gangs().size(); ++g)
            if (w2->gangs()[g].human) { human = g; break; }
        EXPECT_EQ(w2->gangs()[human].name, std::string("Al Cabone"));
    }
    // v23 restamp: no identity (present == false, probe still true), and
    // the pre-v24 parse loads the same bytes clean — the ladder holds.
    EXPECT(restamp_legacy(tmp, 23));
    {
        goc::core::SaveGenIdentity gi;
        gi.present = true;
        EXPECT(goc::core::peek_generation_identity(tmp, &gi));
        EXPECT(!gi.present);
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
    }
    // Deep-legacy rung (v13, across the checksum boundary): still loads.
    EXPECT(restamp_legacy(tmp, 13));
    {
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(tmp, &gi));
        EXPECT(!gi.present);
        auto w4 = load_world("Scene1");
        EXPECT(w4.has_value());
        if (!w4) return;
        EXPECT(goc::core::load_world_state(*w4, "Scene1", tmp));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- W23 (QA round-12 F-1): the entity-count refusal names its cause ---------
// The census guard's diagnostic ("load: REFUSED - entity count saved N vs
// live M") is CORRECT but opaque when the refused bank is a GENERATED city:
// there the mismatch means the city GENERATOR changed between writer and
// reader (the round-12 repro — a pre-W20 "New City #20260737" fixture against
// the W20 register-F census, saved 3792 vs live 3840), so the message now
// names the cause. The composer is pure (entity_count_refusal_message); this
// pins BOTH message forms and the prefix discipline, then drives the REAL
// gate to prove a count mismatch still refuses through the same return path.
GOC_TEST(savestate_w23_entity_count_refusal_names_generated_cause) {
    // Generated form: the round-12 F-1 repro numbers, cause named.
    EXPECT_EQ(goc::core::entity_count_refusal_message("New City #20260737",
                                                      3792, 3840),
              std::string("REFUSED - save from an older city generator "
                          "(entity count saved 3792 vs live 3840)"));
    // Non-generated form: the wave-13 diagnostic, byte-identical.
    EXPECT_EQ(goc::core::entity_count_refusal_message("Scene1", 3796, 3775),
              std::string("REFUSED - entity count saved 3796 vs live 3775"));
    // Prefix discipline: "New City #" classifies at position 0 ONLY — a
    // scene merely CONTAINING the phrase keeps the plain form (the app's
    // own parse is rfind(prefix, 0) == 0; the composer must agree).
    EXPECT_EQ(
        goc::core::entity_count_refusal_message("Tour of New City #1", 1, 2),
        std::string("REFUSED - entity count saved 1 vs live 2"));

    // The real gate: a live store one alien entity LARGER than the saved
    // census refuses the load — no cohort-compat arm matches a +1 surplus
    // (those fire on exact officials/rail/police-fleet DEFICITS only), so
    // this rides the guard itself; the refusal return path is unchanged.
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::string tmp = goctest::temp_fixture("goc_savestate_w23_count");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    goc::core::Entity alien;
    alien.kind = goc::core::EntityKind::Person;
    alien.source_section = 55;   // no compat arm covers this section
    alien.raw_tag = 29;
    const_cast<goc::core::EntityStore&>(w2->entities()).add(alien);
    EXPECT(!goc::core::load_world_state(*w2, "Scene1", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v24 -> v25: booked disposals + non-master ownership (wave 16) -----------
// The rung: a v25 file round-trips a booked Shut Down, a booked Sell AND a
// type-7 soup-kitchen ownership (the v3 biz section never carried type-6/7
// runner bindings — the Buy arms' latent save hole, healed by the same
// tail); a v24 restamp of the SAME bytes loads clean with the documented
// legacy defaults (no booked disposals, the kitchen binding lost).
GOC_TEST(savestate_v25_disposal_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int human = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = static_cast<int>(g);
    EXPECT(human >= 0);
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    // Two civilian business masters -> ours; book shut on one, sale on the
    // other (through the real booking APIs).
    goc::core::Cell *shut = nullptr, *sell = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (c.type != 3 || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.premises) continue;
        if (!shut) { shut = &c; continue; }
        sell = &c;
        break;
    }
    EXPECT(shut != nullptr && sell != nullptr);
    if (!shut || !sell) return;
    shut->runner_gang = static_cast<std::int8_t>(human);
    sell->runner_gang = static_cast<std::int8_t>(human);
    // W2 (main's approval): Gang_SellCell 0x6D8E60 (L81-L85) sells only with a class-28
    // occupier of the seller's gang: a live member is stationed as the runner.
    for (std::size_t i = 0; i < w->entities().all().size(); ++i) {
        const auto& p = w->entities().all()[i];
        if (p.kind == goc::core::EntityKind::Person && p.alive && p.gang == human) {
            sell->runner_entity = static_cast<std::uint32_t>(i) + 1;
            break;
        }
    }
    EXPECT(w->book_shutdown(shut->fine_col, shut->fine_row, human) ==
           goc::core::World::DisposalRefusal::Ok);
    EXPECT(w->book_sale(sell->fine_col, sell->fine_row, human) ==
           goc::core::World::DisposalRefusal::Ok);
    // A bought soup kitchen (type-7 runner binding, the v25 ownership rider).
    goc::core::Cell* kitchen = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (c.type != 7) continue;
        if (grid->charity_subkind(c.fine_col, c.fine_row) != 0) continue;
        kitchen = &c;
        break;
    }
    EXPECT(kitchen != nullptr);
    if (!kitchen) return;
    kitchen->runner_gang = static_cast<std::int8_t>(human);

    const std::string tmp = goctest::temp_fixture("goc_savestate_v25_disp");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // v25 round-trip: both books + the kitchen binding survive.
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto* s2 = w2->grid()->at(shut->fine_col, shut->fine_row);
        const auto* l2 = w2->grid()->at(sell->fine_col, sell->fine_row);
        const auto* k2 = w2->grid()->at(kitchen->fine_col, kitchen->fine_row);
        EXPECT(s2 && s2->pending_disposal() == 1);
        EXPECT(l2 && l2->pending_disposal() == 2);
        EXPECT(k2 && k2->runner_gang == human);
        // ...and the loaded books SETTLE (the weekly consumer reads the
        // restored flags — a booked shut razes after the rollover).
        w2->set_ticks_per_week(400);
        const std::uint32_t wk0 = w2->week();
        for (int i = 0; i < 4000 && w2->week() == wk0; ++i) w2->advance(0.05);
        EXPECT(w2->week() > wk0);
        const auto* s3 = w2->grid()->at(shut->fine_col, shut->fine_row);
        EXPECT(s3 && s3->type == 1 && s3->runner_gang == human);
        EXPECT(w2->telemetry().sales == 1ll);
    }
    // v24 restamp: loads clean; the legacy defaults hold (no booked
    // disposals; the kitchen binding lost exactly as v24 binaries lost it).
    EXPECT(restamp_legacy(tmp, 24));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        const auto* s2 = w3->grid()->at(shut->fine_col, shut->fine_row);
        const auto* k2 = w3->grid()->at(kitchen->fine_col, kitchen->fine_row);
        EXPECT(s2 && s2->pending_disposal() == 0);
        EXPECT(k2 && k2->runner_gang == -1);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v26 -> v27: kidnap custody flags (wave 21) ----------------------
// The rung: a v27 file round-trips REGISTERED custody (held=true — the
// retail 0x4D45B0 ph6/7 prisoner record; the kidnap order is complete and
// the captive persists for the prisoner-choice layer). A v26 restamp of
// the SAME bytes loads clean with the documented legacy default
// (held=false): the un-held entry has no live Kidnap order behind it, so
// the first tick's escort upkeep frees the captive — exactly how pre-v27
// binaries resolved their own files.
GOC_TEST(savestate_v27_custody_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities())
                    .all_mutable();
    // Captor: any live gang person; captive: a civilian marked held.
    std::size_t captor = SIZE_MAX, captive = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (captor == SIZE_MAX && e.gang >= 0 && e.raw_tag >= 26 &&
            e.raw_tag <= 31) { captor = i; continue; }
        if (captive == SIZE_MAX && e.raw_tag == 16) captive = i;
        if (captor != SIZE_MAX && captive != SIZE_MAX) break;
    }
    EXPECT(captor != SIZE_MAX && captive != SIZE_MAX);
    if (captor == SIZE_MAX || captive == SIZE_MAX) return;
    all[captive].arrested = true;
    all[captive].escort_officer = static_cast<std::uint32_t>(captor) + 1;
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(captor) + 1;
    ab.captive_index1 = static_cast<std::uint32_t>(captive) + 1;
    ab.held = true;
    ab.weeks_held = 3;
    w->orders().abductions_mutable().push_back(ab);

    const std::string tmp = goctest::temp_fixture("goc_savestate_v27_cust");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // v27 round-trip: custody survives the load AND the first sim ticks
    // (the escort upkeep honours held entries without a live order).
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT_EQ(w2->orders().abductions().size(), 1u);
        EXPECT(w2->orders().abductions()[0].held);
        EXPECT_EQ(w2->orders().abductions()[0].weeks_held, 3u);
        w2->debug_run_ticks(4);
        EXPECT_EQ(w2->orders().abductions().size(), 1u);
        EXPECT(w2->entities().all()[captive].arrested);
    }
    // v26 restamp: the legacy default (held=false) releases the captive on
    // the first tick — the pre-v27 binaries' own semantics for their files.
    EXPECT(restamp_legacy(tmp, 26));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        EXPECT_EQ(w3->orders().abductions().size(), 1u);
        EXPECT(!w3->orders().abductions()[0].held);
        w3->debug_run_ticks(4);
        EXPECT(w3->orders().abductions().empty());
        EXPECT(!w3->entities().all()[captive].arrested);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v29 tail: the GangCommand FBI words + the evasion rings -------
// The four gang +0x7C words (the 0x4F5860 accumulator), the
// accountants' 16-slot evasion rings and the zeal byte round-trip
// through the live (v31) writer, whose v29 rung sits between the v28
// and the v30/v31 rungs in both the writer and the reader; a v29
// restamp (a v29 file stops after this tail) keeps them; a v28 restamp
// loads the legacy defaults (no earlier binary kept any of them).
GOC_TEST(savestate_v29_fbi_suspicion_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const std::int16_t words[4] = {201, 0, 77, 255};
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g)
        gangs[g].fbi_suspicion = words[g];
    // One accountant-shaped ring on the first gang person.
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t acct = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && acct == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].gang >= 0)
            acct = i;
    EXPECT(acct != SIZE_MAX);
    if (acct == SIZE_MAX) return;
    all[acct].evasion_slot = 9;
    for (int k = 0; k < 16; ++k)
        all[acct].evasion_ring[static_cast<std::size_t>(k)] = k % 3 ? 40 * k : 0;
    // (c) a re-rolled zeal (the authored Scene1 byte is 156).
    EXPECT_EQ(static_cast<int>(w->justice().fbi().zeal), 156);
    w->justice().fbi().zeal = 201;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v29_fbi");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        // The live file is a v37 image ('s v32 rung after C2's v31,
        // then the v33, the v34, the v35, the v36,
        // the v37, the v38, the v39, the v40, the v41,
        // the v42, the v43, the v44, the v45, the v46)
        // with the rungs in order.
        std::ifstream f(tmp, std::ios::binary);
        char hdr[8] = {};
        f.read(hdr, 8);
        std::uint32_t stamp = 0;
        std::memcpy(&stamp, hdr + 4, 4);
        EXPECT_EQ(stamp, 103u);   // ... B13 v48, B14 v50, B17 v51, B18 v53, RT2 v54, B19 v55, B20 v56, B21 v57, B24 v58, B25 v59, S9 v60, S10 v61, R5 v62, S16 v63 (chief), S23 v64 (+0x27C), S24 v65 (section-5 free men), S26 v66 (city+0x124 reserve), R10 v67 (12 +0x84 bits), R10 v68 (class byte), R10 v69 (+0x9D live), U8 v70 (UI-TEAMNAME +352), T1 v75 (+0x70 nickname; v71-v74), S36 v76 (class-24 anchors), S37 v77 (order fronts), S38 v78 (city+0x64 mints), S40 v79 (tip marks), G2 v80 (generated roster replay), M1 v81-v83 (watch scatter, lane chain, GoTo door), S42 v84 (+0x15C parked), S43 v86 (FLAG-100; v85 unused), W4 v87 (far lane goals), G2B v88 (New Game identity, cars), W6 v89 (vacant flag), V3 v91 (generated roster draws; v90 unused), Y3 v92 (+0x40 nibbles), Y4 v93 (starting car spiral), Z1 v95 (AI buy book; v94 unused), M2 v96 (driverless traffic), M5a v97 (crew head), N1 v98 (raid +0x11C mark), O4 v100 (raid held command + F.B.I. list; v99 unused), T3 v102 (raid squad case +0xBC; v101 unused), E1 v103 (HQ + hideaway; v104 unused)
        std::size_t img_n = 0, e28 = 0, e29 = 0, e30 = 0, e31 = 0, e32 = 0,
                    e33 = 0, e34 = 0, e35 = 0, e36 = 0, e37 = 0, e38 = 0,
                    e39 = 0, e40 = 0, e41 = 0, e42 = 0, e43 = 0, e44 = 0, e45 = 0,
                    e46 = 0, e47 = 0, e48 = 0, e50 = 0, e51 = 0, e53 = 0, e54 = 0, e55 = 0, e56 = 0, e57 = 0, e58 = 0, e59 = 0, e60 = 0;
        for (const auto& [name, end] :
             goc::core::debug_save_section_ends(*w, &img_n)) {
            if (name == "v28") e28 = end;
            if (name == "v29") e29 = end;
            if (name == "v30") e30 = end;
            if (name == "v31") e31 = end;
            if (name == "v32") e32 = end;
            if (name == "v33") e33 = end;
            if (name == "v34") e34 = end;
            if (name == "v35") e35 = end;
            if (name == "v36") e36 = end;
            if (name == "v37") e37 = end;
            if (name == "v38") e38 = end;
            if (name == "v39") e39 = end;
            if (name == "v40") e40 = end;
            if (name == "v41") e41 = end;
            if (name == "v42") e42 = end;
            if (name == "v43") e43 = end;
            if (name == "v44") e44 = end;
            if (name == "v45") e45 = end;
            if (name == "v46") e46 = end;
            if (name == "v47") e47 = end;
            if (name == "v48") e48 = end;
            if (name == "v50") e50 = end;
            if (name == "v51") e51 = end;
            if (name == "v53") e53 = end;
            if (name == "v54") e54 = end;
            if (name == "v55") e55 = end;
            if (name == "v56") e56 = end;
            if (name == "v57") e57 = end;
            if (name == "v58") e58 = end;
            if (name == "v59") e59 = end;
            if (name == "v60") e60 = end;
        }
        EXPECT(e41 < e42 && e42 < e43 && e43 < e44 && e44 < e45 && e45 < e46 &&
               e46 < e47 && e47 < e48 && e48 < e50 && e50 < e51 && e51 < e53 && e53 < e54 && e54 < e55 && e55 < e56 && e56 < e57 && e57 < e58 && e58 < e59 && e59 < e60 && e60 <= img_n);
        EXPECT(e28 > 0 && e28 < e29 && e29 < e30 && e30 < e31 &&
               e31 < e32 && e32 < e33 && e33 < e34 && e34 < e35 &&
               e35 < e36 && e36 < e37 && e37 < e38 && e38 < e39 &&
               e39 < e40 && e40 < e41 && e41 < e42 && e42 < e43 &&
               e43 < e44 && e44 < e45 && e45 < e46 && e46 < e48 &&
               e48 <= img_n);
    }
    const auto expect_v29 = [&](const goc::core::World& wl) {
        for (std::size_t g = 0; g < wl.gangs().size() && g < 4; ++g)
            EXPECT_EQ(static_cast<int>(wl.gangs()[g].fbi_suspicion),
                      static_cast<int>(words[g]));
        EXPECT_EQ(static_cast<int>(wl.justice().fbi().zeal), 201);
        const auto& e2 = wl.entities().all()[acct];
        EXPECT_EQ(static_cast<int>(e2.evasion_slot), 9);
        for (int k = 0; k < 16; ++k)
            EXPECT_EQ(e2.evasion_ring[static_cast<std::size_t>(k)],
                      k % 3 ? 40 * k : 0);
    };
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));   // v33
        expect_v29(*w2);
    }
    EXPECT(restamp_legacy(tmp, 29));   // a v29 file: this tail, then stop
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        expect_v29(*w2);
    }
    EXPECT(restamp_legacy(tmp, 28));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        for (std::size_t g = 0; g < w3->gangs().size() && g < 4; ++g)
            EXPECT_EQ(static_cast<int>(w3->gangs()[g].fbi_suspicion), 0);
        EXPECT_EQ(static_cast<int>(w3->justice().fbi().zeal), 156);
        const auto& e3 = w3->entities().all()[acct];
        EXPECT_EQ(static_cast<int>(e3.evasion_slot), 0);
        for (const std::int32_t v : e3.evasion_ring) EXPECT_EQ(v, 0);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- GOCS v32: the projectiles' 0x721DD0 flight state ------
// A thrown molotov mid-flight, an incendiary mid-fuse (its arc runs at rest)
// and a scatter bomblet: the v32 rung sits after C2's v31 in the writer; every
// live field survives the round-trip and the loaded run steps on exactly like
// the continuous one; a v31 restamp stops before the tail and loads the
// objects at rest (t = 0, frame 0, no velocity) with the slot as T.
GOC_TEST(savestate_v32_projectile_flight_state_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    goc::core::DefaultRng r(9);
    w->fire().spawn_thrown_projectile(0, 100, 80, 48, 48, 104, 80, 48, 48, 0,
                                      true);
    w->fire().spawn_projectile(1, 101, 82, 0, r);
    w->fire().spawn_projectile(2, 102, 82, 0, r);
    goc::core::FireContext none;   // gridless: nothing lands on anything
    for (int k = 0; k < 9; ++k) w->fire().tick(none, r, 1);
    const std::vector<goc::core::Projectile> saved = w->fire().projectiles();
    EXPECT_EQ(saved.size(), 3u);
    if (saved.size() != 3u) return;
    EXPECT(saved[0].vel_x == 12 && saved[0].altitude > 0);
    EXPECT(saved[1].altitude > 0 && saved[1].elapsed == 9);
    {
        // The v32 rung: after v31, 4 + 13 bytes per projectile.
        std::size_t img_n = 0, e31 = 0, e32 = 0;
        for (const auto& [name, end] :
             goc::core::debug_save_section_ends(*w, &img_n)) {
            if (name == "v31") e31 = end;
            if (name == "v32") e32 = end;
        }
        EXPECT(e31 > 0 && e32 > e31);
        EXPECT_EQ(e32 - e31, 4u + 13u * saved.size());
    }

    const std::string tmp = goctest::temp_fixture("goc_savestate_v32_proj");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    const auto same = [](const goc::core::Projectile& a,
                         const goc::core::Projectile& b) {
        return a.kind == b.kind && a.col == b.col && a.row == b.row &&
               a.sub_x == b.sub_x && a.sub_y == b.sub_y && a.fuse == b.fuse &&
               a.elapsed == b.elapsed && a.owner_index1 == b.owner_index1 &&
               a.sprite == b.sprite && a.armed == b.armed &&
               a.facing == b.facing && a.frame == b.frame &&
               a.facing_flip == b.facing_flip && a.landed == b.landed &&
               a.vel_x == b.vel_x && a.vel_y == b.vel_y &&
               a.altitude == b.altitude;
    };
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto& got = w2->fire().projectiles();
        EXPECT_EQ(got.size(), saved.size());
        for (std::size_t i = 0; i < got.size() && i < saved.size(); ++i)
            EXPECT(same(got[i], saved[i]));
        // The continuation agrees step for step.
        for (int k = 0; k < 30; ++k) {
            w->fire().tick(none, r, 1);
            w2->fire().tick(none, r, 1);
            const auto& a = w->fire().projectiles();
            const auto& b = w2->fire().projectiles();
            EXPECT_EQ(a.size(), b.size());
            for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
                EXPECT(same(a[i], b[i]));
        }
    }
    // v31 restamp: the file stops before the v32 tail — at rest, t = 0, the
    // slot as T.
    EXPECT(restamp_legacy(tmp, 31));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        const auto& got = w3->fire().projectiles();
        EXPECT_EQ(got.size(), saved.size());
        for (std::size_t i = 0; i < got.size() && i < saved.size(); ++i) {
            EXPECT_EQ(got[i].fuse, saved[i].fuse);
            EXPECT_EQ(got[i].elapsed, 0);
            EXPECT_EQ(got[i].frame, 0);
            EXPECT_EQ(got[i].vel_x, 0);
            EXPECT_EQ(got[i].vel_y, 0);
            EXPECT_EQ(got[i].altitude, 0);
            EXPECT_EQ(got[i].landed, 0);
            EXPECT_EQ(got[i].col, saved[i].col);
            EXPECT_EQ(got[i].sprite, saved[i].sprite);
        }
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v33: the retail election race record ---------------------
// A live race round-trips its phase byte, the begin-week repeat, the
// mayor-org slot-1 flag, the extras in entry order, City Hall's counter
// and the drafted officials; the ruler puts the tail after v31. A v31
// restamp maps the pre-v33 shape: a live race lands on the phase the old
// week%26 cadence had reached, the campaigners stand in index order, its
// officials count as drafted, and the org restarts its counter at 4.
GOC_TEST(savestate_v33_election_race_record) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    auto& pol = w->politics();
    pol.mayor_counter = 21;
    {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    }
    EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
    pol.campaigning[3] = true;
    pol.campaigning[1] = true;
    pol.race_extras = {3, 1, -1, -1};   // entry order: 3 before 1
    pol.mayor_counter = 9;
    const auto drafted = pol.drafted;
    EXPECT(!drafted.empty());
    const std::uint32_t b1 = pol.principal_b_index1;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v33_race");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    std::size_t img_n = 0, e31 = 0, e33 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img_n)) {
        if (name == "v31") e31 = end;
        if (name == "v33") e33 = end;
    }
    EXPECT(e31 > 0 && e31 < e33 && e33 <= img_n);
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto& p2 = w2->politics();
        EXPECT_EQ(static_cast<int>(p2.race_phase), 1);
        EXPECT(p2.race_repeat);
        EXPECT(p2.principal_a_is_mayor);
        EXPECT(p2.mayor_org);
        EXPECT_EQ(p2.mayor_counter, 9);
        EXPECT_EQ(static_cast<int>(p2.race_extras[0]), 3);
        EXPECT_EQ(static_cast<int>(p2.race_extras[1]), 1);
        EXPECT_EQ(static_cast<int>(p2.race_extras[2]), -1);
        EXPECT(p2.drafted == drafted);
        EXPECT_EQ(p2.principal_b_index1, b1);
    }
    EXPECT(restamp_legacy(tmp, 31));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        w3->politics().mayor_counter = 17;   // hot session state
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        const auto& p3 = w3->politics();
        EXPECT(p3.race_active);
        // week 1 under the old cadence: 1 % 26 < 20 -> the last phase (5)
        EXPECT_EQ(static_cast<int>(p3.race_phase), 5);
        EXPECT(!p3.race_repeat);
        EXPECT(!p3.principal_a_is_mayor);
        EXPECT_EQ(p3.mayor_counter, 4);
        EXPECT_EQ(static_cast<int>(p3.race_extras[0]), 1);   // index order
        EXPECT_EQ(static_cast<int>(p3.race_extras[1]), 3);
        EXPECT(p3.drafted.size() == 1 && p3.drafted[0] == b1);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- v17 legacy default: a v16-stamped file re-arms the stall pins -----------
// The documented pre-v17 semantics: pins re-arm ("a loaded journey just
// re-measures"), hold ages zero, hold flags false. Both load topologies see
// the same defaults, so the agreement contract holds even though the
// legacy replay may legally differ from its continuous donor.
GOC_TEST(savestate_v16_file_rearms_movement_transients) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_combat_tables(combat_tables());
    w->set_ticks_per_week(3000);
    w->scheduler().set_speed_level(4);
    run_ticks(*w, 750);
    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v16_rearm");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    EXPECT(restamp_legacy(tmp, 16));   // v16 parse stops before the v17 tail

    // Two fresh loads replay identically (the defaults are deterministic).
    std::uint64_t d1 = 0, d2 = 0;
    for (int leg = 0; leg < 2; ++leg) {
        auto wl = load_world("Scene1");
        EXPECT(wl.has_value());
        if (!wl) return;
        wl->set_combat_tables(combat_tables());
        wl->set_ticks_per_week(3000);
        wl->scheduler().set_speed_level(4);
        EXPECT(goc::core::load_world_state(*wl, "Scene1", tmp));
        run_ticks(*wl, 400);
        (leg == 0 ? d1 : d2) = world_digest(*wl);
    }
    EXPECT_EQ(d1, d2);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- Pre-v14 files load with the documented defaults -------------------------
// A v13-stamped body must still load (checksum skipped entirely), and the
// window / perceived-power / skim_kept blocks must RESET to the fresh-world
// zeros even when the live session carried values — in-session F9 and a
// fresh-process load of the same old file have to agree.
GOC_TEST(savestate_v13_file_resets_window_and_skim) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    run_ticks(*w, 40);
    w->debug_set_gang_cash(0, 246810);

    const std::string tmp =
        goctest::temp_fixture("goc_savestate_v13d");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    EXPECT(restamp_legacy(tmp, 13));

    // Live session carries nonzero values (as any mid-game session would).
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    for (auto& g : gangs) {
        g.hostility_window[0][1] = 99;
        g.perceived_power[2] = 424242;
    }
    auto& ents =
        const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    for (auto& e : ents) e.skim_kept = 777;
    w->justice().set_filed_witnessed(9, 4);
    w->telemetry_mutable().defections = 3;
    w->telemetry_mutable().wk_defections = 2;

    EXPECT(goc::core::load_world_state(*w, "Scene1", tmp));
    EXPECT_EQ(w->gangs()[0].cash, 246810);   // the v13 body applied
    for (const auto& g : w->gangs()) {
        for (const auto& row : g.hostility_window)
            for (std::uint8_t v : row) EXPECT_EQ(v, 0u);
        for (std::int64_t p : g.perceived_power) EXPECT_EQ(p, 0);
    }
    for (const auto& e : w->entities().all()) EXPECT_EQ(e.skim_kept, 0);
    EXPECT_EQ(w->justice().filed_since_weekly(), 0);
    EXPECT_EQ(w->justice().witnessed_since_weekly(), 0);
    EXPECT_EQ(w->telemetry().defections, 0);
    EXPECT_EQ(w->telemetry().wk_defections, 0);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- committed legacy-version fixtures --------------------------------
// tests/data/*.gocsave — synthesized legacy headers (v9/v11/v12) + a bad-magic
// file (: full-body legacy files cannot be committed
// install-independently, and blocks original-slot stand-ins). peek must
// read the real headers; the loader must refuse the truncated bodies
// GRACEFULLY (no crash, world untouched) — the corrupt-row robustness path.
GOC_TEST(savestate_legacy_fixture_headers) {
    // GOC_TEST_DATA_DIR in the environment overrides the compile-time path,
    // so a build tree moved to another machine still finds the fixtures.
    fs::path dir(GOC_TEST_DATA_DIR);
#ifdef _MSC_VER
    char env_dir[1024]{};
    std::size_t env_len = 0;
    if (getenv_s(&env_len, env_dir, sizeof(env_dir), "GOC_TEST_DATA_DIR") == 0 &&
        env_len > 1)
        dir = env_dir;
#else
    if (const char* env_dir = std::getenv("GOC_TEST_DATA_DIR"); env_dir && *env_dir)
        dir = env_dir;
#endif
    struct Fx {
        const char* name;
        std::uint32_t week;
    };
    const Fx fixtures[] = {{"gocsave_v9_header.gocsave", 3},
                           {"gocsave_v11_header.gocsave", 7},
                           {"gocsave_v12_header.gocsave", 12}};
    for (const Fx& fx : fixtures) {
        const std::string p = (dir / fx.name).string();
        std::string scene;
        std::uint32_t week = 0;
        EXPECT(goc::core::peek_save_state(p, &scene, &week));
        EXPECT_EQ(scene, std::string("Scene1"));
        EXPECT_EQ(week, fx.week);
    }
    // Bad magic refused by the peek itself.
    EXPECT(!goc::core::peek_save_state(
        (dir / "gocsave_badmagic.gocsave").string(), nullptr, nullptr));
    // A future version is refused (v999 header).
    EXPECT(!goc::core::peek_save_state(
        (dir / "gocsave_v999_header.gocsave").string(), nullptr, nullptr));

    if (!install_present()) { std::printf("  (load half skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_set_gang_cash(0, 987654);
    for (const Fx& fx : fixtures) {
        // Truncated legacy body: refused gracefully, world untouched.
        EXPECT(!goc::core::load_world_state(
            *w, "Scene1", (dir / fx.name).string()));
        EXPECT_EQ(w->gangs()[0].cash, 987654);
    }
    EXPECT(!goc::core::load_world_state(
        *w, "Scene1", (dir / "gocsave_badmagic.gocsave").string()));
    EXPECT_EQ(w->gangs()[0].cash, 987654);
}

// --- v34 tail (c)+(d): the police payroll state --------------------
// The lawyer's +0xCC list, the officer's flag A and the
// payroll-written attitude bytes round-trip; a v31 restamp (the file stops
// before the v34 rung) loads the neutral defaults (none existed before).
// Every person the scenario stream carries keeps its M-base
// attitude pair (+0x18 hostility[4] / +0x1C fear[4], stream +14 / +18) -- the
// loader used to read it for tag-15 markers only. Scene1's gang crews and
// police ship authored bytes; PCORE records (cars, trains) have no M base
// and stay at the neutral 128s.
GOC_TEST(sim5_scene_persons_carry_authored_attitude) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int gang_moved = 0, police_moved = 0, pcore_moved = 0;
    for (const auto& e : w->entities().all()) {
        bool moved = false;
        for (std::size_t g = 0; g < 4; ++g)
            if (e.attitude_hostility[g] != 128 || e.attitude_fear[g] != 128)
                moved = true;
        if (!moved) continue;
        if (e.kind == goc::core::EntityKind::Person && e.gang >= 0) ++gang_moved;
        if (e.raw_tag == 17 || e.raw_tag == 18) ++police_moved;
        if (e.kind == goc::core::EntityKind::Vehicle) ++pcore_moved;
    }
    EXPECT(gang_moved > 0);
    EXPECT(police_moved > 0);
    EXPECT_EQ(pcore_moved, 0);
}

// GOCS v35: the persons' +0x20 crime channel round-trips; a v34
// restamp stops before the rung: persons load the scene's authored bytes. (lane
// S35): the hire candidates' attitude pairs on the same rung went with the pool.
GOC_TEST(savestate_v35_hire_attitude_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t pi = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && pi == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person) pi = i;
    EXPECT(pi != SIZE_MAX);
    if (pi == SIZE_MAX) return;
    const auto authored = all[pi].attitude_crime;
    all[pi].attitude_crime = {7, 201, 0, 255};
    const std::string tmp = goctest::temp_fixture("goc_savestate_v35_hire_att");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const std::array<std::uint8_t, 4> cw{7, 201, 0, 255};
        EXPECT(w2->entities().all()[pi].attitude_crime == cw);
    }
    EXPECT(restamp_legacy(tmp, 34));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        EXPECT(w3->entities().all()[pi].attitude_crime == authored);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- GOCS v36: the paper's event book ------------------
// A mid-week death book + a late lead round-trip; a v35 restamp stops before
// the tail and loads an empty book / no late lead.
GOC_TEST(savestate_v36_event_book_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::vector<std::uint32_t> dead;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size() && dead.size() < 3; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive)
            dead.push_back(static_cast<std::uint32_t>(i) + 1);
    EXPECT_EQ(dead.size(), std::size_t{3});
    if (dead.size() < 3) return;
    w->debug_kill_person(dead[0], 0);
    w->debug_kill_person(dead[1], 1);
    w->debug_kill_person(dead[2], 2);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v36_book");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto& b = w2->telemetry().wk_death_book;
        EXPECT_EQ(b.size(), std::size_t{3});
        for (std::size_t k = 0; k < 3 && k < b.size(); ++k) {
            EXPECT_EQ(b[k].index1, dead[k]);
            EXPECT_EQ(static_cast<int>(b[k].cause), static_cast<int>(k));
        }
    }
    EXPECT(restamp_legacy(tmp, 35));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        EXPECT(w3->telemetry().wk_death_book.empty());
        EXPECT(w3->news_late_lead().empty());
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

GOC_TEST(savestate_v34_payroll_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    std::size_t law = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && law == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(human) && all[i].raw_tag != 31)
            law = i;
    EXPECT(law != SIZE_MAX);
    if (law == SIZE_MAX) return;
    all[law].raw_tag = 27;
    gangs[human].attorney_index1 = static_cast<std::uint32_t>(law) + 1;
    // Re-pin: the officers now carry the scene's authored attitude
    // pairs (no longer the neutral 128s) — the fee / halving / pre-v34
    // expectations derive from the authored bytes.
    std::vector<std::array<std::uint8_t, 4>> h0, f0;
    for (const auto& e : all) {
        h0.push_back(e.attitude_hostility);
        f0.push_back(e.attitude_fear);
    }
    EXPECT(w->employ_police(human));
    EXPECT_EQ(all[law].payroll.size(), 1u);
    const std::uint32_t off1 = all[law].payroll[0].officer_index1;
    const int oh = h0[off1 - 1][human], of = f0[off1 - 1][human];
    const int fee = (((oh - of + 256) >> 1) >> 1) + 50;   // 0x75D3B0
    EXPECT_EQ(all[law].payroll[0].fee, fee);
    all[law].payroll[0].half_paid = true;
    all[off1 - 1].attitude_fear[human] = 77;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v34_payroll");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto& a2 = w2->entities().all();
        EXPECT_EQ(a2[law].payroll.size(), 1u);
        if (!a2[law].payroll.empty()) {
            EXPECT_EQ(a2[law].payroll[0].officer_index1, off1);
            EXPECT_EQ(a2[law].payroll[0].fee, fee);
            EXPECT(a2[law].payroll[0].half_paid);
        }
        EXPECT(goc::core::on_payroll_of(a2[off1 - 1], static_cast<int>(human)));
        EXPECT_EQ(static_cast<int>(a2[off1 - 1].attitude_hostility[human]),
                  oh - (oh >> 1));   // vt+0x6C(g, -(h >> 1))
        EXPECT_EQ(static_cast<int>(a2[off1 - 1].attitude_fear[human]), 77);
    }
    EXPECT(restamp_legacy(tmp, 31));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        const auto& a3 = w3->entities().all();
        EXPECT(a3[law].payroll.empty());
        EXPECT_EQ(static_cast<int>(a3[off1 - 1].payroll_flags), 0);
        // Pre-v34: the scene rebuild's authored pair.
        EXPECT_EQ(static_cast<int>(a3[off1 - 1].attitude_fear[human]), of);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
// 0x437DC0's code merge and the 0x439B30 line compose (code 4
// prints line 12; 5/11 name the person list, "A DEAD MAN" when empty; 6/7
// name the reporter; 12+ prints nothing).
GOC_TEST(regrade19_result_merge_and_report_text) {
    using goc::core::merge_order_result_code;
    EXPECT_EQ(merge_order_result_code(1, 0), 0);   // completed -> failed
    EXPECT_EQ(merge_order_result_code(1, 7), 7);   // completed -> a reason
    EXPECT_EQ(merge_order_result_code(0, 1), 0);   // failed stays failed
    EXPECT_EQ(merge_order_result_code(0, 5), 5);   // failed -> a reason
    EXPECT_EQ(merge_order_result_code(2, 1), 2);   // a reason sticks
    EXPECT_EQ(merge_order_result_code(2, 0), 2);
    EXPECT_EQ(merge_order_result_code(3, 3), 3);
    const std::vector<std::string> lines = {
        "We failed boss.", "Job completed boss.", "We ran out of time.",
        "We were outnumbered", "%s was killed.", "%s refused to pay.",
        "%s got hurt.", "%s was arrested.", "You didn't want us to do this.",
        "They don't want anyone yet.", "They didn't make it.",
        "%s laughed at you boss.", "I lost some hood"};
    const auto name = [](std::uint32_t i1) {
        return i1 == 7 ? std::string("Al Cabone") : std::string();
    };
    goc::core::OrderResult r;
    r.reporter_index1 = 7;
    r.code = 1;
    EXPECT(goc::core::format_order_result(r, lines, name) == "Job completed boss.");
    r.code = 4;
    EXPECT(goc::core::format_order_result(r, lines, name) == "I lost some hood");
    r.code = 7;
    EXPECT(goc::core::format_order_result(r, lines, name) == "Al Cabone was arrested.");
    r.code = 5;
    EXPECT(goc::core::format_order_result(r, lines, name) == "A DEAD MAN refused to pay.");
    r.names_index1 = {9, 7};
    EXPECT(goc::core::format_order_result(r, lines, name, 5) == "Al Cabone refused to pay.");
    r.code = 12;
    EXPECT(goc::core::format_order_result(r, lines, name).empty());
}

// The order ends feed the log (a completion = 1; a dead
// reporter files code 4 for his current and queued orders), a second end of
// the same order merges, the week end empties it and GOCS v45 round-trips it.
GOC_TEST(regrade19_result_log_fed_cleared_and_saved) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& all = w->entities().all();
    std::size_t hood = SIZE_MAX, hood2 = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.gang < 0 ||
            e.gang > 3 || !w->gangs()[static_cast<std::size_t>(e.gang)].human)
            continue;
        if (hood == SIZE_MAX) hood = i;
        else if (hood2 == SIZE_MAX) { hood2 = i; break; }
    }
    EXPECT(hood != SIZE_MAX && hood2 != SIZE_MAX);
    if (hood2 == SIZE_MAX) return;
    w->set_ticks_per_week(500);
    w->scheduler().set_speed_level(0);
    goc::core::Order adj;
    adj.kind = goc::core::OrderKind::AdjustProtection;   // executes at once
    w->orders().assign(hood, adj);
    w->debug_run_ticks(2);
    const auto& log = w->orders().result_log();
    bool done = false;
    for (const auto& r : log)
        if (r.reporter_index1 == hood + 1 &&
            r.kind == goc::core::OrderKind::AdjustProtection && r.code == 1)
            done = true;
    EXPECT(done);
    // A dead reporter: code 4 for the current order and the queued one.
    goc::core::Order go;
    go.kind = goc::core::OrderKind::GoTo;
    go.dest_col = static_cast<std::uint16_t>(all[hood2].fine_col + 40);
    go.dest_row = all[hood2].fine_row;
    w->orders().assign(hood2, go);
    goc::core::Order go2 = go;
    go2.dest_row = static_cast<std::uint16_t>(go.dest_row + 5);
    w->orders().assign(hood2, go2);
    w->debug_kill_person(static_cast<std::uint32_t>(hood2) + 1, 2);
    w->debug_run_ticks(1);
    int dead4 = 0;
    for (const auto& r : w->orders().result_log())
        if (r.reporter_index1 == hood2 + 1 && r.code == 4) ++dead4;
    EXPECT_EQ(dead4, 2);
    // A second report of the same order merges (completed 1 -> failed 0).
    const std::size_t n0 = w->orders().result_log().size();
    w->orders().log_order_result(hood, all[hood],
                                 goc::core::OrderKind::AdjustProtection,
                                 adj.dest_col, adj.dest_row, 0);
    EXPECT_EQ(w->orders().result_log().size(), n0);
    // GOCS v45 round-trip; a v42 file carries no log.
    const std::string tmp = goctest::temp_fixture("goc_regrade19_v45");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto& a = w->orders().result_log();
        const auto& b = w2->orders().result_log();
        EXPECT_EQ(a.size(), b.size());
        for (std::size_t k = 0; k < a.size() && k < b.size(); ++k) {
            EXPECT_EQ(a[k].reporter_index1, b[k].reporter_index1);
            EXPECT_EQ(static_cast<int>(a[k].code), static_cast<int>(b[k].code));
            EXPECT(a[k].kind == b[k].kind);
            EXPECT_EQ(a[k].dest_col, b[k].dest_col);
        }
    }
    EXPECT(restamp_legacy(tmp, 42));
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        EXPECT(w3->orders().result_log().empty());
    }
    // The week end empties the log.
    const std::uint32_t wk = w->week();
    run_ticks(*w, 600);
    EXPECT(w->week() > wk);
    for (const auto& r : w->orders().result_log())
        EXPECT(!(r.reporter_index1 == hood + 1 &&
                 r.kind == goc::core::OrderKind::AdjustProtection));
    std::error_code ec;
    fs::remove(tmp, ec);
}