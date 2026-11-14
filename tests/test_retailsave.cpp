// Retail-save import lane: oracle-vs-C++
// parity for the slot-metadata peek + the runtime-overlay capture, the
// week-import surface, import determinism, and graceful refusal of the
// corrupt/contaminated slot classes (must never crash).
//
// Fixtures: the install's Tutorial1/3 (.dat) — genuine 1998 retail-build
// save-dialect containers (b2r291098; 18_scenario_files §5.4), stable on
// disk, unlike the volatile "Saved Games" slots. Pin constants come from
// (accounting 24/24 cursor-exact on both).
// Install-guarded: no install => skip (suite stays green).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "data/scenario/scenario_load.h"
#include "data/scenario/section15.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

std::optional<Bytes> read_raw(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes{std::istreambuf_iterator<char>(f),
                 std::istreambuf_iterator<char>()};
}

std::optional<Bytes> tutorial_raw(int n) {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Tutorials" /
                       ("Tutorial" + std::to_string(n) + ".dat");
    std::error_code ec;
    if (!fs::exists(p, ec)) return std::nullopt;
    return read_raw(p);
}

std::optional<std::vector<goc::data::Section>> split(const Bytes& raw) {
    try {
        Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        return secs;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

const goc::data::Section* find(const std::vector<goc::data::Section>& secs,
                               std::uint8_t id) {
    for (const auto& s : secs)
        if (s.id == id) return &s;
    return nullptr;
}

}  // namespace

// ---- slot metadata peek (oracle: probe_retailsave.py Tutorial1/3) ---------
GOC_TEST(retailsave_peek_slot_metadata_oracle_parity) {
    auto t1 = tutorial_raw(1);
    if (!t1) { std::printf("  (skipped: no install)\n"); return; }
    const goc::data::RetailSaveInfo i1 = goc::data::peek_retail_save_file(*t1);
    EXPECT(i1.ok);
    EXPECT(i1.save_dialect);
    EXPECT(i1.retail_build);
    EXPECT_EQ(i1.version, std::string("V1.0b2r291098-01(E)"));
    EXPECT_EQ(i1.width, 40u);
    EXPECT_EQ(i1.height, 32u);
    EXPECT_EQ(i1.week, 0u);
    EXPECT_EQ(i1.rng_seed, 0x0AAEu);
    EXPECT_EQ(i1.human_gang, 0);
    EXPECT_EQ(i1.gang_name, std::string("L. Drake"));
    EXPECT_EQ(i1.gang_cash, 6000);
    EXPECT_EQ(i1.members, 6);
    EXPECT_EQ(i1.mayor_gang, -1);

    auto t3 = tutorial_raw(3);
    EXPECT(t3.has_value());
    if (!t3) return;
    const goc::data::RetailSaveInfo i3 = goc::data::peek_retail_save_file(*t3);
    EXPECT(i3.ok);
    EXPECT_EQ(i3.week, 1u);            // authored one week in — the import pin
    EXPECT_EQ(i3.rng_seed, 0x7539u);
    EXPECT_EQ(i3.gang_name, std::string("L. Drake"));
    EXPECT_EQ(i3.gang_cash, 8168);
    EXPECT_EQ(i3.members, 7);
    EXPECT_EQ(i3.mayor_gang, -1);
}

// ---- gang runtime-overlay capture (GangDetail extensions) ------------------
GOC_TEST(retailsave_gang_runtime_overlay_oracle_parity) {
    auto t3raw = tutorial_raw(3);
    if (!t3raw) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = split(*t3raw);
    EXPECT(secs.has_value());
    if (!secs) return;
    goc::data::GangSections gs =
        goc::data::parse_gang_sections(*secs, /*save_dialect=*/true);
    EXPECT(gs.ok);
    const goc::data::GangDetail& g0 = gs.gangs[0];
    EXPECT_EQ(g0.boss_first, std::string("Louie"));
    EXPECT_EQ(g0.boss_last, std::string("Drake"));
    EXPECT_EQ(g0.boss_nick, std::string("Hothouse"));
    // Runtime latches (+1227..+1229, +1256): zero in every 1998 fixture —
    // the capture positions are what the oracle pins.
    EXPECT_EQ(g0.runs_for_office, 0);
    EXPECT_EQ(g0.is_mayor, 0);
    EXPECT_EQ(g0.convicted, 0);
    EXPECT_EQ(g0.straight_weeks, 0u);
    // Weekly ledger rows +1264..+1284 (oracle: [634,2880,0,805,0,0,541,541,0]).
    static const std::int32_t kT3G0Ledger[9] = {634, 2880, 0,   805, 0,
                                                0,   541,  541, 0};
    for (int i = 0; i < 9; ++i)
        EXPECT_EQ(g0.ledger[static_cast<std::size_t>(i)], kT3G0Ledger[i]);
    // Heat block +1324: all-zero in the fixtures.
    for (int i = 0; i < 16; ++i)
        EXPECT_EQ(g0.heat[static_cast<std::size_t>(i)], 0);
    EXPECT_EQ(g0.cash, 8168);
    EXPECT_EQ(g0.reserve_cash, 5890);   // +0x518 AI reserve funds
    EXPECT_EQ(g0.member_count, 7);

    auto t1raw = tutorial_raw(1);
    EXPECT(t1raw.has_value());
    if (!t1raw) return;
    auto secs1 = split(*t1raw);
    EXPECT(secs1.has_value());
    if (!secs1) return;
    goc::data::GangSections gs1 = goc::data::parse_gang_sections(*secs1, true);
    EXPECT(gs1.ok);
    static const std::int32_t kT1G0Ledger[9] = {1034, -300, 0, 921, 0,
                                                0,    0,    0, 0};
    for (int i = 0; i < 9; ++i)
        EXPECT_EQ(gs1.gangs[0].ledger[static_cast<std::size_t>(i)],
                  kT1G0Ledger[i]);
}

// ---- section-18 report/stats capture (oracle parity + roster-item walk) ----
GOC_TEST(retailsave_section18_report_oracle_parity) {
    auto t1raw = tutorial_raw(1);
    if (!t1raw) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = split(*t1raw);
    EXPECT(secs.has_value());
    if (!secs) return;
    const goc::data::Section* s18 = find(*secs, 18);
    EXPECT(s18 != nullptr);
    if (!s18) return;
    goc::data::Section18Report rep =
        goc::data::parse_section18(s18->data, /*save_dialect=*/true);
    EXPECT(rep.ok);
    EXPECT_EQ(rep.strings.size(), 13u);        // D11 head
    if (!rep.strings.empty())
        EXPECT_EQ(rep.strings[0], std::string("We failed boss."));
    EXPECT_EQ(rep.roster_items, 0u);
    EXPECT_EQ(rep.mgr200, 1u);
    EXPECT_EQ(rep.mgr201, 749u);
    EXPECT_EQ(rep.stats_rows_used, 2);
    // Row pins (oracle stats_rows[0][:10] / [1][0]).
    static const std::int32_t kRow0[10] = {7157, 1, 4, 140, 0,
                                           0,    7157, 1, 4, 127};
    for (int i = 0; i < 10; ++i)
        EXPECT_EQ(rep.stats_rows[0][static_cast<std::size_t>(i)], kRow0[i]);
    EXPECT_EQ(rep.stats_rows[1][0], 15075);
    // The save-dialect head is load-bearing: a scenario-dialect read of the
    // same payload must desync (D11 negative control).
    EXPECT(!goc::data::parse_section18(s18->data, false).ok);

    // Tutorial3 carries a REAL 24-item roster (the only shipped fixture) —
    // the item walk must be cursor-exact through all of them.
    auto t3raw = tutorial_raw(3);
    EXPECT(t3raw.has_value());
    if (!t3raw) return;
    auto secs3 = split(*t3raw);
    EXPECT(secs3.has_value());
    if (!secs3) return;
    const goc::data::Section* s18c = find(*secs3, 18);
    EXPECT(s18c != nullptr);
    if (!s18c) return;
    goc::data::Section18Report rep3 =
        goc::data::parse_section18(s18c->data, true);
    EXPECT(rep3.ok);
    EXPECT_EQ(rep3.roster_items, 24u);
    EXPECT_EQ(rep3.mgr200, 2u);
    EXPECT_EQ(rep3.mgr201, 749u);
    EXPECT_EQ(rep3.stats_rows[1][0], 21310);
    EXPECT_EQ(rep3.stats_rows_used, 2);
}

// ---- week import through the existing public World surfaces ---------------
// (the exact glue load_scene runs for save-dialect sessions: start_week from
// the section-2 header -> debug_set_week, whose contract — only the label
// moves, the next rollover lands a full week later — IS the import contract.)
GOC_TEST(retailsave_week_import_via_existing_apis) {
    auto t3raw = tutorial_raw(3);
    if (!t3raw) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = split(*t3raw);
    EXPECT(secs.has_value());
    if (!secs) return;
    goc::core::World w;
    EXPECT(w.load(*secs, /*save_dialect=*/true));
    EXPECT(w.grid() != nullptr);
    if (!w.grid()) return;
    EXPECT_EQ(w.week(), 0u);                    // scenario-shaped boot
    EXPECT_EQ(w.grid()->start_week(), 1u);      // the retail overlay word
    // city+0x16E0 = the section-2 header word +20
    // (the 0x450F80 load @0x4514E8) - the raw word, byte-exact.
    {
        const goc::data::Section* sec2 = find(*secs, 2);
        static const Bytes kEmpty;
        const Bytes& s2 = sec2 ? sec2->data : kEmpty;
        const std::uint32_t raw =
            s2.size() >= 24 ? static_cast<std::uint32_t>(s2[20]) |
                                  (static_cast<std::uint32_t>(s2[21]) << 8) |
                                  (static_cast<std::uint32_t>(s2[22]) << 16) |
                                  (static_cast<std::uint32_t>(s2[23]) << 24)
                            : 0u;
        EXPECT_EQ(w.grid()->appearance_seed(), raw);
        std::printf("  (T3 city+0x16E0 = %u)\n", raw);
    }
    const std::uint32_t wk = w.grid()->start_week();
    if (wk != 0 && wk < 100000) w.debug_set_week(wk);
    EXPECT_EQ(w.week(), 1u);                    // imported calendar
    // No gang carries the +1228 mayor latch in the fixtures.
    const auto& gd = w.scenario_extras().gang_detail;
    EXPECT(gd.ok);
    for (int g = 0; g < 4; ++g)
        EXPECT_EQ(gd.gangs[static_cast<std::size_t>(g)].is_mayor, 0);
    // The captured section-18 history rides scenario_extras for the filed
    // graphs-history consumer.
    EXPECT(w.scenario_extras().report.ok);
    EXPECT_EQ(w.scenario_extras().report.strings.size(), 13u);
}

// ---- the filed appliers (wave-6 world-state lane) --------------
// apply_retail_overlay(): week + RNG reseed (s2 header), ledger rows,
// latches, and the section-18 graphs history — parity vs the oracle pins.
GOC_TEST(retailsave_apply_overlay_parity) {
    auto t3raw = tutorial_raw(3);
    if (!t3raw) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = split(*t3raw);
    EXPECT(secs.has_value());
    if (!secs) return;
    goc::core::World w;
    EXPECT(w.load(*secs, /*save_dialect=*/true));
    if (!w.grid()) return;
    w.apply_retail_overlay();
    // Week (s2+42) applies through the overlay now.
    EXPECT_EQ(w.week(), 1u);
    // Ledger rows +1264..+1296 -> the GangLedger lanes in +0x4F0 block
    // order (oracle: [634,2880,0,805,0,0,541,541,0]).
    const goc::core::GangLedger& l = w.gangs()[0].ledger;
    EXPECT_EQ(l.legal_income, 634);
    EXPECT_EQ(l.illegal_income, 2880);
    EXPECT_EQ(l.sales_income, 0);
    EXPECT_EQ(l.wages_paid, 805);
    EXPECT_EQ(l.purchases_paid, 0);
    EXPECT_EQ(l.protection_paid, 0);
    EXPECT_EQ(l.setup_paid, 541);
    EXPECT_EQ(l.levy_base, 541);
    EXPECT_EQ(l.levy_taken, 0);
    // Graphs history: mgr200 = 2 rows (oldest first) -> weeks {0,1}; the
    // money column is the retail series (row1 g0 = 21310, the oracle pin).
    EXPECT_EQ(w.history().size(), 2u);
    if (w.history().size() == 2) {
        EXPECT_EQ(w.history()[0].week, 0u);
        EXPECT_EQ(w.history()[1].week, 1u);
        EXPECT(w.history()[1].gang_cash.size() >= 1);
        if (!w.history()[1].gang_cash.empty())
            EXPECT_EQ(w.history()[1].gang_cash[0], 21310);
    }
    // Latches: zero in every 1998 fixture — the appliers must PRESERVE the
    // zeros (no spurious campaign/conviction/straight state).
    EXPECT_EQ(w.politics().mayor_gang, -1);
    for (int g = 0; g < 4; ++g)
        EXPECT(!w.politics().campaigning[static_cast<std::size_t>(g)]);
    EXPECT_EQ(w.straight_weeks(), 0);
    EXPECT_EQ(w.outcome(), goc::core::Outcome::None);
    // RNG reseed (s2+0 = 0x7539): two applied worlds agree on
    // every section hash, and the applied stream differs from the
    // unapplied boot stream (the reseed demonstrably landed).
    goc::core::World w2;
    EXPECT(w2.load(*secs, true));
    w2.apply_retail_overlay();
    goc::core::World w0;
    EXPECT(w0.load(*secs, true));   // no overlay: boot seed stream
    const auto ha = goc::core::debug_save_section_hashes(w);
    const auto hb = goc::core::debug_save_section_hashes(w2);
    const auto h0 = goc::core::debug_save_section_hashes(w0);
    EXPECT_EQ(ha.size(), hb.size());
    bool applied_equal = true, differs_from_boot = false;
    for (std::size_t i = 0; i < ha.size() && i < hb.size(); ++i) {
        if (ha[i].second != hb[i].second) applied_equal = false;
        if (i < h0.size() && ha[i].second != h0[i].second)
            differs_from_boot = true;
    }
    EXPECT(applied_equal);
    EXPECT(differs_from_boot);

    // The +1324 applier (ledger2 row 17, identity: save
    // +1324..+1339 = gang+0x52C, the 4-week x 4-rival hostility-EVENT
    // window). Authentic retail saves carry ZEROS here by construction
    // (the +16 writer 0x462530 has no live call site), so on the fixtures
    // the applier must land exactly the fresh-world zeros — zero deltas.
    for (const auto& g : w.gangs())
        for (const auto& row : g.hostility_window)
            for (std::uint8_t b : row) EXPECT_EQ(static_cast<int>(b), 0);
    // A MODDED file's non-zero block imports through the same map
    // (row-major: week rows 0..3 x rivals 0..3, row 0 = current week).
    // Staged on the parsed capture — nothing binary is committed (the
    // harness fixture rule).
    {
        auto& extras =
            const_cast<goc::data::ScenarioExtras&>(w.scenario_extras());
        for (int i = 0; i < 16; ++i)
            extras.gang_detail.gangs[0].heat[static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>(i + 1);
        w.apply_retail_overlay();
        for (std::size_t wk = 0; wk < 4; ++wk)
            for (std::size_t rv = 0; rv < 4; ++rv)
                EXPECT_EQ(
                    static_cast<int>(w.gangs()[0].hostility_window[wk][rv]),
                    static_cast<int>(wk * 4 + rv + 1));
    }
}

// ---- import determinism: same file -> same world state digest --------------
GOC_TEST(retailsave_import_determinism) {
    auto t1raw = tutorial_raw(1);
    if (!t1raw) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = split(*t1raw);
    EXPECT(secs.has_value());
    if (!secs) return;
    goc::core::World a, b;
    EXPECT(a.load(*secs, true));
    EXPECT(b.load(*secs, true));
    const auto ha = goc::core::debug_save_section_hashes(a);
    const auto hb = goc::core::debug_save_section_hashes(b);
    EXPECT_EQ(ha.size(), hb.size());
    std::size_t mismatches = 0;
    for (std::size_t i = 0; i < ha.size() && i < hb.size(); ++i) {
        if (ha[i].second != hb[i].second) {
            ++mismatches;
            std::printf("  hash mismatch: %s\n", ha[i].first.c_str());
        }
    }
    EXPECT_EQ(mismatches, 0u);
}

// ---- graceful refusal: the corrupt/contaminated classes -------------
GOC_TEST(retailsave_corrupt_slots_refuse_gracefully) {
    auto t1raw = tutorial_raw(1);
    if (!t1raw) { std::printf("  (skipped: no install)\n"); return; }

    // (a) truncated container (the zz_trunc class): codec must throw, the
    // peek must refuse — never crash.
    Bytes trunc(t1raw->begin(), t1raw->begin() + 8192);
    EXPECT(!goc::data::peek_retail_save_file(trunc).ok);

    // (b) mid-stream bit rot (the contaminated-slot class): flip a byte run
    // inside the Huffman stream. Depending on where the rot lands the codec
    // throws OR the section walk desyncs — both must resolve to a refusal.
    Bytes rot = *t1raw;
    for (std::size_t off = rot.size() / 2; off < rot.size() / 2 + 64; ++off)
        rot[off] ^= 0xA5;
    const goc::data::RetailSaveInfo ri = goc::data::peek_retail_save_file(rot);
    if (ri.ok) {
        // Astronomically unlikely (the rot landed in dead stream space) —
        // but if it parses, it must still look like the real file.
        EXPECT_EQ(ri.width, 40u);
    } else {
        EXPECT(!ri.ok);
    }

    // (c) zero-byte "slot" (the 0-byte ADS-carrier class).
    EXPECT(!goc::data::peek_retail_save_file(Bytes{}).ok);

    // (d) scenario-dialect mislabel (a Scene file in a slot): the peek must
    // classify it — save_dialect false, retail build false — not garble.
    const fs::path scene1 =
        fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::error_code ec;
    if (fs::exists(scene1, ec)) {
        auto sraw = read_raw(scene1);
        EXPECT(sraw.has_value());
        if (sraw) {
            const goc::data::RetailSaveInfo si =
                goc::data::peek_retail_save_file(*sraw);
            EXPECT(si.ok);                  // parses fine — as a SCENARIO
            EXPECT(!si.save_dialect);
            EXPECT(!si.retail_build);
            EXPECT_EQ(si.week, 0u);
        }
    }
}

// ---- the volatile install slots (opportunistic; never a crash) -------------
GOC_TEST(retailsave_install_slots_parse_or_refuse) {
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Saved Games";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  (skipped: no install)\n"); return; }
    int seen = 0, parsed = 0;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        const std::string ext = e.path().extension().string();
        if (ext.size() < 3 || ext.size() > 4 || ext[0] != '.' || ext[1] != '0')
            continue;
        auto raw = read_raw(e.path());
        if (!raw) continue;
        ++seen;
        // Contaminated or healthy, the peek must resolve without
        // crashing; a healthy retail slot must carry sane dims + a week.
        const goc::data::RetailSaveInfo info =
            goc::data::peek_retail_save_file(*raw);
        if (info.ok) {
            ++parsed;
            EXPECT_EQ(info.width, 40u);
            EXPECT(info.height == 32u || info.height == 51u ||
                   info.height == 64u);   // stock + known height mods
            EXPECT(info.week < 10000u);
            std::printf("  slot %s: week %u, '%s' $%lld%s\n",
                        e.path().filename().string().c_str(), info.week,
                        info.gang_name.c_str(),
                        static_cast<long long>(info.gang_cash),
                        info.retail_build ? "" : " (non-retail build)");
        } else {
            std::printf("  slot %s: REFUSED (contaminated/corrupt class)\n",
                        e.path().filename().string().c_str());
        }
    }
    std::printf("  install slots: %d seen, %d parsed\n", seen, parsed);
}
