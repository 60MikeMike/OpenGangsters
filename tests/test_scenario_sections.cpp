// Scenario parse-gap round (18_scenario_files §6): sections 0/3/4/11/13/14/
// 16/19/20/21/22/23 + the section-10 force + the EXACT sections-6-9 gang walk,
// asserted against the cursor-exact output on
// every installed scene (the probe JSON values are baked into the tables
// below) and against the universal invariants of 18_scenario_files §3.3.
// Every parser used here is cursor-exact by construction: its ok flag is only
// set when the walk consumed EXACTLY the section length.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/scenario_load.h"
#include "stock_install.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// One decoded scene: container sections + block dims + the parsed content.
struct DecodedScene {
    bool file_present = false;
    bool stock = false;          // the shipped file (stock_install.h guard)
    bool decode_ok = false;
    std::uint32_t w = 0, h = 0;
    std::vector<goc::data::Section> sections;
    goc::data::ScenarioContent content;
};

DecodedScene* scene(int n) {
    static std::map<int, std::unique_ptr<DecodedScene>> cache;
    auto it = cache.find(n);
    if (it != cache.end()) return it->second.get();
    auto e = std::make_unique<DecodedScene>();
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Scenarios" /
                       ("Scene" + std::to_string(n) + ".dat");
    if (auto raw = read_file(p)) {
        e->file_present = true;
        e->stock = goctest::scene_is_stock(p.filename().string().c_str(), *raw);
        try {
            Bytes decomp = goc::data::decompress(*raw);
            goc::data::parse_sections(decomp, e->sections);
            for (const auto& s : e->sections) {
                if (s.id != 2 || s.data.size() < 16) continue;
                std::memcpy(&e->w, s.data.data() + 8, 4);
                std::memcpy(&e->h, s.data.data() + 12, 4);
            }
            if (e->w && e->h) {
                e->content = goc::data::parse_scenario_content(
                    e->sections, e->w, e->h, /*save_dialect=*/false);
                e->decode_ok = true;
            }
        } catch (const std::exception& ex) {
            std::printf("  Scene%d: decode threw %s\n", n, ex.what());
        }
    }
    DecodedScene* out = e.get();
    cache.emplace(n, std::move(e));
    return out;
}

// Oracle rows extracted --json on the
// STOCK install (re-derived 2026-11-02: rows 2 and 10 had been
// taken from the old box's 40x64 Scene2 height-mod and a 40x51 Scene1 copy
// sitting in the Scene10 slot). Every row's probe pass is 25/25.
struct OracleRow {
    int scene;
    std::uint32_t w, h;
    std::int32_t money;                     // sections 6-9, identical x4
    const char* first_vert;                 // section 13 name of line 0
    const char* first_horiz;
    std::uint32_t el, civs, typed;          // section 14 counts
    std::uint8_t b5336, b5337;              // section 0 tail bytes
    std::uint32_t d732;                     // section 0 tail dword
    std::uint32_t l8;                       // section 5 L8 occupier markers
};
const OracleRow kOracle[] = {
    {1, 40, 32, 30000, "FOUNTAIN AVE", "BUFFUM ST", 64, 80, 70, 105, 129, 26, 1510},
    {2, 40, 32, 40000, "ROSEDALE RD", "AMITY ST", 64, 74, 76, 65, 89, 19, 968},
    {3, 40, 32, 15000, "FOSTER AVE", "IVY ST", 64, 76, 74, 85, 104, 34, 1670},
    {4, 40, 32, 7000, "BURWOOD AVE", "BEARD ST", 64, 66, 84, 60, 79, 28, 660},
    {5, 40, 32, 10000, "VALLEY RD", "ANTON ST", 64, 74, 76, 40, 54, 35, 1537},
    {6, 40, 32, 15000, "BRIGHTON RD", "BURWELL ST", 64, 68, 82, 80, 139, 20, 721},
    {7, 40, 32, 10000, "FENCHURCH RD", "HONORE ST", 64, 75, 75, 50, 69, 21, 1620},
    {8, 40, 32, 50000, "SHIPMAN RD", "DUNLAP ST", 64, 68, 82, 40, 74, 7, 1132},
    {9, 40, 32, 10000, "CLEVELAND AVE", "BELLNAP ST", 64, 74, 76, 40, 84, 9, 1388},
    {10, 40, 32, 13000, "EAGLETON RD", "SAPP ST", 64, 69, 81, 100, 139, 18, 1865},
};

// The 77-byte section-14 type-record bank is byte-identical in every pristine
// file (md5 05ab0b92...); record 0 = car A tuning (probe s14_typerecs).
const std::uint8_t kTypeRec0[11] = {0x10, 0x06, 0x04, 0x02, 0x03, 0x04,
                                    0x02, 0x04, 0x18, 0x30, 0x02};
// Section 11's 376-byte quadrant plane is also byte-identical everywhere
// (md5 04696531...); first 16 bytes from the probe's s11_head.
const std::uint8_t kQuadHead[16] = {1, 1, 0, 0, 0, 0, 1, 1,
                                    1, 0, 1, 0, 0, 1, 0, 1};

}  // namespace

// --- Every section parser lands cursor-exact on every installed scene. ---
GOC_TEST(scensec_cursor_exact_all_scenes) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    int seen = 0;
    for (const OracleRow& row : kOracle) {
        DecodedScene* s = scene(row.scene);
        if (!s->file_present) continue;
        ++seen;
        EXPECT(s->decode_ok);
        if (!s->decode_ok) continue;
        const auto& x = s->content.extras;
        // ok == true means the walk consumed exactly the section length
        // (the same PASS criterion as the probe).
        EXPECT(x.global.ok);
        EXPECT(x.planes.ok);
        EXPECT(x.territories.ok);
        EXPECT(x.quadrants_ok);
        EXPECT(x.streets.ok);
        EXPECT(x.traffic.ok);
        EXPECT(x.warrants_ok);
        EXPECT(x.counts.s19_ok && x.counts.s20_ok && x.counts.s21_ok);
        EXPECT(x.doors.ok);
        EXPECT(x.campaign.ok);
        EXPECT(x.force.ok);
        EXPECT(x.gang_detail.ok);
        EXPECT(s->content.gangs_ok);
        std::printf("  Scene%d: 0/3/4/11/13/14/16/19/20/21/22/23/10/6-9 all "
                    "cursor-exact\n", row.scene);
    }
    if (seen == 0) std::printf("  [skip] no Scene*.dat present\n");
}

// --- Per-scene oracle values (probe JSON) + universal invariants. ---
GOC_TEST(scensec_oracle_values_match_probe) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    for (const OracleRow& row : kOracle) {
        DecodedScene* s = scene(row.scene);
        if (!s->file_present || !s->decode_ok) continue;
        EXPECT(s->stock);   // the pins describe the shipped files only
        if (!s->stock) continue;
        const auto& x = s->content.extras;
        EXPECT_EQ(s->w, row.w);
        EXPECT_EQ(s->h, row.h);

        // Section 0: fixed 326-byte layout; tail bytes vary per scene.
        EXPECT_EQ(x.global.b5336, row.b5336);
        EXPECT_EQ(x.global.b5337, row.b5337);
        EXPECT_EQ(x.global.d732, row.d732);
        // The 320-byte block begins with two equal dwords in every scene.
        std::uint32_t d0 = 0, d8 = 0;
        std::memcpy(&d0, x.global.state.data(), 4);
        std::memcpy(&d8, x.global.state.data() + 8, 4);
        EXPECT_EQ(d0, d8);

        // Section 3: four W*H planes.
        for (int p = 0; p < 4; ++p)
            EXPECT_EQ(x.planes.plane[static_cast<std::size_t>(p)].size(),
                      static_cast<std::size_t>(row.w) * row.h);

        // Section 4: 15 territories, 40 hood flags, exactly 10 set. Grid dims
        // VARY per territory (territory 0 = 28x50; the probe's "grid_dims"
        // reports that first pair; territory 14's border grid is 0x0) — every
        // buffer length must satisfy len == ceil(w*h/8).
        EXPECT_EQ(x.territories.territories.size(), 15u);
        if (!x.territories.territories.empty()) {
            const auto& t0 = x.territories.territories[0];
            EXPECT(t0.shape.w == 28 && t0.shape.h == 50);
            EXPECT_EQ(t0.shape.bits.size(), 175u);
        }
        for (const auto& t : x.territories.territories) {
            EXPECT_EQ(t.shape.bits.size(),
                      static_cast<std::size_t>((t.shape.w * t.shape.h + 7) / 8));
            EXPECT_EQ(t.border.bits.size(),
                      static_cast<std::size_t>((t.border.w * t.border.h + 7) / 8));
        }
        EXPECT_EQ(x.territories.hood_used.size(), 40u);
        int set = 0;
        for (std::uint8_t f : x.territories.hood_used) set += f ? 1 : 0;
        EXPECT_EQ(set, 10);

        // Section 11: static engine data, byte-identical head.
        EXPECT_EQ(std::memcmp(x.quadrants.data(), kQuadHead, 16), 0);

        // Section 13: (W+1) + (H+1) names, first of each pinned.
        EXPECT_EQ(x.streets.vertical.size(), static_cast<std::size_t>(row.w) + 1);
        EXPECT_EQ(x.streets.horizontal.size(), static_cast<std::size_t>(row.h) + 1);
        EXPECT(x.streets.vertical[0] == row.first_vert);
        EXPECT(x.streets.horizontal[0] == row.first_horiz);

        // Section 14: type-record bank + fleet counts.
        EXPECT_EQ(std::memcmp(x.traffic.type_records.data(), kTypeRec0, 11), 0);
        EXPECT_EQ(x.traffic.el_trains.size(), row.el);
        EXPECT_EQ(x.traffic.civilians.size(), row.civs);
        EXPECT_EQ(x.traffic.vehicles.size(), row.typed);
        EXPECT_EQ(x.traffic.carriages.size(), 4u);   // street-train carriages
        for (const auto& v : x.traffic.vehicles)
            EXPECT(v.kind <= 2);                     // typed pool = cars only

        // Sections 16/19/20/21/23: empty/zero in every shipped file.
        EXPECT_EQ(x.warrants.size(), 0u);
        EXPECT_EQ(x.counts.pending_events, 0u);
        EXPECT_EQ(x.counts.placed_objects, 0u);
        EXPECT_EQ(x.counts.debris, 0u);
        EXPECT_EQ(x.counts.messages, 0u);
        EXPECT_EQ(x.counts.ai_trees, 0u);
        EXPECT(!x.campaign.flag);
        EXPECT_EQ(x.campaign.campaign_index, 0);

        // Section 22: 12 + 12 doors in every shipped file.
        EXPECT_EQ(x.doors.doors21.size(), 12u);
        EXPECT_EQ(x.doors.doors22.size(), 12u);

        // Section 10: both departments present.
        EXPECT(x.force.fbi_present);
        EXPECT(x.force.police_present);

        // Sections 6-9: money identical across the four gangs (probe).
        for (const auto& gd : x.gang_detail.gangs)
            EXPECT_EQ(gd.cash, row.money);
        for (const auto& g : s->content.gangs)
            EXPECT_EQ(static_cast<std::int32_t>(g.cash), row.money);

        // Section 5 L8 count (cross-checks the shared walk stayed intact).
        std::size_t l8 = 0;
        for (const auto& m : s->content.occupiers) (void)m, ++l8;
        EXPECT(l8 >= row.l8);   // section-15 markers merge in front of L8

        std::printf("  Scene%d: money=%d streets=%zu+%zu s14=(%zu,%zu,%zu) "
                    "terr=%zu doors=%zu+%zu\n",
                    row.scene, row.money, x.streets.vertical.size(),
                    x.streets.horizontal.size(), x.traffic.el_trains.size(),
                    x.traffic.civilians.size(), x.traffic.vehicles.size(),
                    x.territories.territories.size(), x.doors.doors21.size(),
                    x.doors.doors22.size());
    }
}

// --- Scene1 gang ground truth through the EXACT sections-6-9 walk. ---
GOC_TEST(scensec_scene1_gang_exact_walk) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    DecodedScene* s = scene(1);
    if (!s->file_present || !s->decode_ok) { std::printf("  [skip] no Scene1\n"); return; }
    const auto& gd = s->content.extras.gang_detail;
    EXPECT(gd.ok);
    if (!gd.ok) return;
    EXPECT_EQ(gd.human, 0);
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(gd.colour[static_cast<std::size_t>(i)], i);   // identity map
        EXPECT_EQ(gd.ai[static_cast<std::size_t>(i)], i == 0 ? 0 : 1);
    }

    const goc::data::GangDetail& g0 = gd.gangs[0];
    EXPECT(g0.boss_first == "Vincente");
    EXPECT(g0.boss_last == "Fresco");
    EXPECT(g0.boss_nick == "Redneck");
    EXPECT(g0.display_name == "V. Fresco");
    EXPECT(g0.hq_col == 112 && g0.hq_row == 92);
    EXPECT_EQ(g0.cash, 30000);
    EXPECT_EQ(g0.reserve_cash, 19415);
    EXPECT_EQ(g0.member_count, 26);
    EXPECT(g0.has_accountant && g0.has_lawyer);
    // The attached specialist RECORDS are captured now (not just flagged):
    // both live at the HQ tile with their stream ids (probe_gangroster.py).
    EXPECT_EQ(g0.accountant.id, 16180u);
    EXPECT(g0.accountant.fine_col == 112 && g0.accountant.fine_row == 92);
    EXPECT_EQ(g0.lawyer.id, 16182u);
    // The boss AO2 overlays the gang base at the HQ tile.
    EXPECT_EQ(g0.boss.id, 2601u);
    EXPECT(g0.boss.fine_col == 112 && g0.boss.fine_row == 92);
    // Probe gang_stats Scene1 gang0: 3 lieutenants, 1 owner, 18 hoods,
    // 8 vehicles, org tree present, no reserve.
    EXPECT_EQ(g0.lieutenants.size(), 3u);
    EXPECT_EQ(g0.owners.size(), 1u);
    EXPECT_EQ(g0.hoods.size(), 18u);
    EXPECT_EQ(g0.reserve.size(), 0u);
    EXPECT_EQ(g0.vehicles.size(), 8u);
    EXPECT(g0.org_tree_nodes >= 1u);   // root-only in shipped scenes
    // gang+0x4B4 personality bytes, authored (raw stream dump).
    const std::uint8_t kProfile0[7] = {5, 2, 1, 63, 126, 191, 0};
    for (int i = 0; i < 7; ++i)
        EXPECT_EQ(g0.profile[static_cast<std::size_t>(i)], kProfile0[i]);
    // The three bit-grids stay authored at the ORIGINAL map dims: A/B at
    // block resolution (40x32; A is the mask the old heuristic anchored on),
    // C at fine resolution (200x160).
    EXPECT(g0.grid_a.w == 40 && g0.grid_a.h == 32);
    EXPECT(g0.grid_b.w == 40 && g0.grid_b.h == 32);
    EXPECT(g0.grid_c.w == 200 && g0.grid_c.h == 160);

    // Gang 3 verified end-to-end "A. Spitz".
    EXPECT(gd.gangs[3].display_name == "A. Spitz");
    // The GangDef conversion keeps the display name + authored profile.
    EXPECT(s->content.gangs.size() == 4);
    if (s->content.gangs.size() == 4) {
        EXPECT(s->content.gangs[0].name == "V. Fresco");
        EXPECT(s->content.gangs[0].human);
        EXPECT_EQ(s->content.gangs[0].profile[1], 2);
        EXPECT(s->content.gangs[3].name == "A. Spitz");
    }
    std::printf("  g0 %s \"%s\" %s cash=%d reserve=%d members=%d lieut=%zu "
                "hoods=%zu veh=%zu\n",
                g0.boss_first.c_str(), g0.boss_nick.c_str(),
                g0.boss_last.c_str(), g0.cash, g0.reserve_cash,
                g0.member_count, g0.lieutenants.size(), g0.hoods.size(),
                g0.vehicles.size());
}

// --- Section-10 force capture (Scene1 shipped counts per 18 §10). ---
GOC_TEST(scensec_scene1_section10_force) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    DecodedScene* s = scene(1);
    if (!s->file_present || !s->decode_ok) { std::printf("  [skip] no Scene1\n"); return; }
    const auto& f = s->content.extras.force;
    EXPECT(f.ok);
    if (!f.ok) return;
    // 18_scenario_files §10 Scene1: FBI = 100 staff, 0 agents; police = 68
    // sergeants + 460 loose constables; 24 dispatch queues with 148 entries.
    EXPECT_EQ(f.fbi_staff.size(), 100u);
    EXPECT_EQ(f.fbi_agents.size(), 0u);
    EXPECT_EQ(f.sergeants.size(), 68u);
    EXPECT_EQ(f.constables.size(), 460u);
    std::uint32_t queued = 0;
    for (std::uint32_t q : f.queue_depths) queued += q;
    EXPECT_EQ(queued, 148u);
    EXPECT_EQ(f.queue_depths[0], 16u);
    EXPECT_EQ(f.queue_depths[3], 22u);
    std::printf("  FBI staff=%zu police sergeants=%zu constables=%zu "
                "queued=%u squadcars=%zu\n",
                f.fbi_staff.size(), f.sergeants.size(), f.constables.size(),
                queued, f.squad_vehicles);
}

// --- Section-14 stock wired into the World's entity model (additive). ---
GOC_TEST(scensec_scene1_traffic_stock_in_world) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    DecodedScene* s = scene(1);
    if (!s->file_present || !s->decode_ok) { std::printf("  [skip] no Scene1\n"); return; }

    goc::core::World w;
    EXPECT(w.load(s->sections));
    if (!w.grid()) return;
    const auto& x = w.scenario_extras();
    EXPECT(x.traffic.ok);

    std::size_t el = 0, train = 0, civ = 0, cars = 0;
    for (const auto& e : w.entities().all()) {
        if (e.source_section != 14) continue;
        if (e.raw_tag == 8) ++el;
        else if (e.raw_tag == 9) ++train;
        else if (e.raw_tag == 13) ++cars;
        else if (e.raw_tag == 12) ++civ;
        // Placement invariant: everything wired sits inside the fine grid.
        EXPECT(e.fine_col < w.grid()->fine_width());
        EXPECT(e.fine_row < w.grid()->fine_height());
        // (sec. 3): every section-14 record, the tag-12 vans
        // too, is a vehicle body (this pin encoded them as persons).
        EXPECT(e.kind == goc::core::EntityKind::Vehicle);
    }
    EXPECT_EQ(el, 64u);       // the el-train fleet
    EXPECT_EQ(train, 1u);     // the street train master
    EXPECT_EQ(civ, 80u);      // the tag-12 vans
    EXPECT_EQ(cars, 70u);     // typed cars (adopted by road traffic)

    // Map-coupled extras mirrored onto the grid.
    EXPECT_EQ(w.grid()->street_names_vertical().size(), 41u);
    EXPECT_EQ(w.grid()->street_names_horizontal().size(), 33u);
    EXPECT(w.grid()->street_names_vertical()[0] == "FOUNTAIN AVE");
    EXPECT(!w.grid()->zone_plane(0).empty());
    EXPECT_EQ(w.grid()->zone_plane(3).size(),
              static_cast<std::size_t>(40 * 32));
    std::printf("  s14 entities: el=%zu train=%zu civ=%zu cars=%zu; "
                "streets=%zu+%zu\n", el, train, civ, cars,
                w.grid()->street_names_vertical().size(),
                w.grid()->street_names_horizontal().size());
}

// --- Tutorial routing: save-dialect detection + full World load. ---
GOC_TEST(scensec_tutorial_save_dialect_loads) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Tutorials" / "Tutorial1.dat";
    auto raw = read_file(p);
    if (!raw) { std::printf("  [skip] no Tutorial1.dat\n"); return; }

    std::vector<goc::data::Section> secs;
    try {
        Bytes decomp = goc::data::decompress(*raw);
        goc::data::parse_sections(decomp, secs);
    } catch (const std::exception& ex) {
        std::printf("  Tutorial1: decode threw %s\n", ex.what());
        EXPECT(false);
        return;
    }
    // The sniffer must pick SAVE dialect for the tutorial (18 §5.4)...
    EXPECT(goc::data::detect_save_dialect(secs, false));
    // ...and SCENARIO dialect for a stock scene.
    DecodedScene* s1 = scene(1);
    if (s1->file_present && s1->decode_ok)
        EXPECT(!goc::data::detect_save_dialect(s1->sections, true));

    goc::core::World w;
    EXPECT(w.load(secs, /*save_dialect=*/true));
    if (!w.grid()) return;
    EXPECT_EQ(w.grid()->width(), 40u);
    EXPECT_EQ(w.grid()->height(), 32u);
    EXPECT_EQ(w.gangs().size(), 4u);
    for (const auto& g : w.gangs())
        EXPECT_EQ(static_cast<std::int32_t>(g.cash), 6000);  // ctor default
    const auto& x = w.scenario_extras();
    EXPECT(x.gang_detail.ok);
    EXPECT(x.traffic.ok);
    EXPECT_EQ(x.traffic.el_trains.size(), 64u);
    EXPECT_EQ(x.traffic.civilians.size(), 259u);   // grown tutorial traffic
    EXPECT_EQ(x.traffic.vehicles.size(), 241u);
    EXPECT(x.streets.ok);
    EXPECT(x.streets.vertical[0] == "VERSAILLES RD");
    EXPECT(x.streets.horizontal[0] == "PLEASANT ST");
    EXPECT(x.doors.ok);
    EXPECT_EQ(x.doors.doors21.size(), 12u);
    EXPECT(x.territories.ok);
    EXPECT_EQ(x.territories.territories.size(), 15u);
    std::size_t placed = 0;
    for (const auto& e : w.entities().all())
        if (e.source_section == 14) ++placed;
    std::printf("  Tutorial1: 40x32 save-dialect, gangs=%zu cash=6000, "
                "s14 entities=%zu\n", w.gangs().size(), placed);
}

// --- W20: the s22 AUTHORED OFFICIALS pool (W19-9's "doors" re-adjudicated).
// Section 22's two ACTOR lists are the city's officials pools, not door
// data: tag-21 = the judges pool (OfficialPerson — ElectionRace_Begin
// 0x4BCD00 candidates; weekly step-23 replenish to Constants row 1 = 12;
// coverage_03 0x487310 courts/police notifications),
// tag-22 = the FBI-twin person class (coverage_04). Every stock scene
// ships 12+12 with authored person APPEARANCE rows, parked at the
// courthouse (Scene1 fine 106,32 = type-8 civic kind 1).
GOC_TEST(scensec_s22_officials_authored_pool) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    DecodedScene* s = scene(1);
    if (!s->file_present || !s->decode_ok) return;
    const auto& d = s->content.extras.doors;
    EXPECT(d.ok);
    EXPECT_EQ(d.doors21.size(), 12u);
    EXPECT_EQ(d.doors22.size(), 12u);
    for (const auto& dr : d.doors21) {
        EXPECT_EQ(dr.base.fine_col, 106);
        EXPECT_EQ(dr.base.fine_row, 32);
        EXPECT(dr.base.sprite_row < 1632u);   // person outfit rows
        EXPECT_EQ(dr.extra, 0u);              // tag-21 lone byte: candidate flag
        for (auto k : dr.keys) EXPECT_EQ(k, 0u);   // +0x70 dwords ship clear
    }
    // Authored ids are the scene's sequential entity ids (18651..18674).
    EXPECT_EQ(d.doors21.front().base.id, 18651u);
    EXPECT_EQ(d.doors22.back().base.id, 18674u);
    for (const auto& dr : d.doors22) {
        EXPECT_EQ(dr.base.fine_col, 106);
        EXPECT(dr.base.sprite_row < 1632u);
        // The tag-22 extra byte (+0x70): authored 128..255 band (plausibly
        // the official skill byte justice's official_skill() stands in
        // for; consumer unrecovered — stays UNCONSUMED).
        EXPECT(dr.extra >= 128u);
    }
    // The stash cell is the type-8 civic courthouse (grp6 kind 1).
    for (const auto& sec : s->sections) {
        if (sec.id != 2) continue;
        auto grid = goc::core::CityGrid::from_section2(sec.data);
        EXPECT(grid.has_value());
        if (!grid) break;
        const goc::core::Cell* c = grid->at(106, 32);
        EXPECT(c != nullptr);
        if (c) {
            EXPECT_EQ(c->type, 8);
            EXPECT_EQ(c->civic_kind, 1);
        }
        break;
    }
}

// The World seeds the authored officials cohort (source 22) at load and the
// weekly judge/attorney replenish finds the bench full (no synthetics).
GOC_TEST(scensec_s22_officials_seeded_in_world) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    DecodedScene* s = scene(1);
    if (!s->file_present || !s->decode_ok) return;
    goc::core::World w;
    if (!w.load(s->sections)) { EXPECT(false); return; }
    auto count = [&](std::uint8_t tag, int* src22 = nullptr) {
        int n = 0;
        for (const auto& e : w.entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.raw_tag == tag &&
                e.alive) {
                ++n;
                if (src22 && e.source_section == 22) ++*src22;
            }
        return n;
    };
    int j22 = 0, a22 = 0;
    const int judges = count(21, &j22);
    const int attorneys = count(22, &a22);
    std::printf("  seeded: judges=%d (authored %d) attorneys=%d (authored %d)\n",
                judges, j22, attorneys, a22);
    EXPECT_EQ(judges, 12);
    EXPECT_EQ(attorneys, 12);
    EXPECT_EQ(j22, 12);
    EXPECT_EQ(a22, 12);
    // Authored identity carried: ids + park cell + the stand anim.
    for (const auto& e : w.entities().all())
        if (e.source_section == 22) {
            EXPECT(e.id >= 18651u && e.id <= 18674u);
            EXPECT_EQ(e.fine_col, 106);
            EXPECT_EQ(e.fine_row, 32);
            // The tag-22 authored +0x70 byte is the PROSECUTOR
            // SKILL (verdict roll 0x484670 @0x48476E) — carried in
            // Entity::stealth for the seeded attorneys (Scene1 authors
            // 140..253). Judges keep the entity default (128): retail
            // never writes their trailing byte and nothing reads it.
            if (e.raw_tag == 22)
                EXPECT(e.stealth >= 140 && e.stealth <= 253);
            else
                EXPECT_EQ(static_cast<int>(e.stealth), 128);
        }
    // One weekly rollover: the replenish sees a full bench and mints none.
    w.debug_run_ticks(2600);
    EXPECT_EQ(count(21), 12);
    EXPECT_EQ(count(22), 12);
}

// Save-contract ladder: a file whose positional store lacks the cohort (a
// pre-W20 writer) loads through the count-deficit arm — the cohort is
// withdrawn and the session keeps the writer's semantics; a W20 file
// round-trips the cohort.
GOC_TEST(scensec_s22_officials_legacy_deficit_arm) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    DecodedScene* s = scene(1);
    if (!s->file_present || !s->decode_ok) return;

    // Legacy-shaped writer: a session whose store never had the cohort — a
    // Scene1 world loaded WITHOUT section 22 (exactly the pre-W20 base
    // layout; the erase-after-bind shortcut would desync the system blocks).
    std::vector<goc::data::Section> no_s22;
    for (const auto& sec : s->sections)
        if (sec.id != 22) no_s22.push_back(sec);
    goc::core::World w;
    if (!w.load(no_s22)) { EXPECT(false); return; }
    int off0 = 0;
    for (const auto& e : w.entities().all())
        if (e.source_section == 22) ++off0;
    EXPECT_EQ(off0, 0);
    const std::string legacy = goctest::temp_fixture("w20_officials_legacy");
    EXPECT(goc::core::save_world_state(w, "Scene1", legacy));

    goc::core::World w2;
    if (!w2.load(s->sections)) { EXPECT(false); return; }
    EXPECT(goc::core::load_world_state(w2, "Scene1", legacy));
    int off = 0;
    for (const auto& e : w2.entities().all())
        if (e.source_section == 22) ++off;
    std::printf("  legacy load: authored officials after arm = %d\n", off);
    EXPECT_EQ(off, 0);   // withdrawn — the writer's own bench stands

    // W20 round-trip: the cohort persists.
    goc::core::World w3;
    if (!w3.load(s->sections)) { EXPECT(false); return; }
    const std::string fresh = goctest::temp_fixture("w20_officials_fresh");
    EXPECT(goc::core::save_world_state(w3, "Scene1", fresh));
    goc::core::World w4;
    if (!w4.load(s->sections)) { EXPECT(false); return; }
    EXPECT(goc::core::load_world_state(w4, "Scene1", fresh));
    off = 0;
    for (const auto& e : w4.entities().all())
        if (e.source_section == 22) ++off;
    EXPECT_EQ(off, 24);
    std::error_code ec;
    fs::remove(legacy, ec);
    fs::remove(fresh, ec);
}

// Door-slide retirement (replaces the W20
// scensec_door_slide_window_trigger pin): retail has no garage doors -
// 0x5D8160 is the PEDESTRIAN walk-goal look-ahead,
// so a flat-cell static ignores a vehicle in the old ±96 "approach window":
// its frame byte stays the authored one with the car beside it and after
// the car leaves.
GOC_TEST(scensec_flat_statics_keep_authored_frame) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    DecodedScene* s = scene(1);
    if (!s->file_present || !s->decode_ok) return;
    goc::core::World w;
    if (!w.load(s->sections)) { EXPECT(false); return; }

    // A flat-cell static marker (Scene1 ships 13; (98,137) is one).
    auto& ev = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    int prop_i = -1;
    for (std::size_t i = 0; i < ev.size(); ++i)
        if (ev[i].kind == goc::core::EntityKind::Prop &&
            ev[i].fine_col == 98 && ev[i].fine_row == 137) {
            prop_i = static_cast<int>(i);
            break;
        }
    EXPECT(prop_i >= 0);
    if (prop_i < 0) return;
    const int frame0 =
        static_cast<int>(ev[static_cast<std::size_t>(prop_i)].frame);

    // An unbound test car parked where the old window opened the "door".
    goc::core::Entity car;
    car.id = 0xFFF00001u;
    car.kind = goc::core::EntityKind::Vehicle;
    car.raw_tag = 13;
    car.source_section = 0xFF;
    car.fine_col = 97;
    car.fine_row = 137;
    car.sub_x = 90;    // world x = 96*97+90 -> 54 units west of the door
    car.sub_y = 48;
    ev.push_back(car);
    const std::size_t car_i = ev.size() - 1;

    w.debug_run_ticks(2);
    EXPECT_EQ(static_cast<int>(w.entities().all()[static_cast<std::size_t>(
                  prop_i)].frame), frame0);

    // The car moves off: still the authored frame.
    const_cast<goc::core::EntityStore&>(w.entities())
        .all_mutable()[car_i].fine_col = 94;
    w.debug_run_ticks(2);
    EXPECT_EQ(static_cast<int>(w.entities().all()[static_cast<std::size_t>(
                  prop_i)].frame), frame0);
}

// The per-gang enable bytes city+524..527 (city[131]) are the
// section-2 header u32 @+34 read, not forced on. Every shipped
// file carries 1,1,1,1; a zeroed byte (an eliminated gang in a retail save)
// loads that gang disabled, and 0x666F40's liveOpp stops counting it.
GOC_TEST(scensec_flow12_s2_gang_enable_bytes) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    for (int n = 1; n <= 10; ++n) {
        DecodedScene* s = scene(n);
        if (!s->file_present || !s->decode_ok || !s->stock) continue;
        for (const auto& g : s->content.gangs) EXPECT(g.active);
    }
    DecodedScene* s = scene(1);
    if (!s->file_present || !s->decode_ok) return;
    std::vector<goc::data::Section> secs = s->sections;
    for (auto& sec : secs)
        if (sec.id == 2 && sec.data.size() >= 38) sec.data[34 + 2] = 0;
    const goc::data::ScenarioContent c =
        goc::data::parse_scenario_content(secs, s->w, s->h, false);
    EXPECT_EQ(c.gangs.size(), 4u);
    if (c.gangs.size() != 4) return;
    EXPECT(c.gangs[0].active);
    EXPECT(c.gangs[1].active);
    EXPECT(!c.gangs[2].active);
    EXPECT(c.gangs[3].active);
    goc::core::World w;
    if (!w.load(secs)) { EXPECT(false); return; }
    EXPECT(!w.gangs()[2].active);
    EXPECT(w.gangs()[3].active);
}

// ---------------------------------------------------------------------------
// Coverage summary (module: scenario section parsers, parse-gap round):
//  - scensec_cursor_exact_all_scenes: sections 0/3/4/11/13/14/16/19/20/21/22/
//    23 + 10 + 6-9 parse cursor-exact (consumed == length) on Scene1..10.
//  - scensec_oracle_values_match_probe: per-scene probe JSON values (section-0
//    tail bytes, street-name counts + first names, s14 fleet counts + type-
//    record bank bytes, 15x 28x50 territories + 10/40 hood flags, 12+12
//    doors, all-zero 16/19/20/21/23, per-scene gang money).
//  - scensec_scene1_gang_exact_walk: the exact walk's Scene1 fixture (boss
//    names, display names, cash/reserve/members, roster counts, 200x160
//    grids, authored personality bytes) — replaces the grid-anchor heuristic.
//  - scensec_scene1_section10_force: shipped force counts (100 FBI staff,
//    68 sergeants, 460 constables, 148 queued dispatch entries).
//  - scensec_scene1_traffic_stock_in_world: baked s14 stock lands in the
//    entity store (64+1+80+70, source 14) + grid mirrors (names/planes).
//  - scensec_tutorial_save_dialect_loads: dialect sniffing routes tutorials
//    through the save dialect; Tutorial1 loads end-to-end with 6000-cash
//    gangs and grown traffic (64/259/241).
