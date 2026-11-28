// Police raid squad machine pins (wave-8 squads
// lane): the weekly heat trigger now musters a VISIBLE squad at the precinct
// instead of resolving the raid abstractly at dispatch.
//   1. lifecycle: heat >= 3 -> squad forms (leader + <= 7 more, reserve
//      draft), premises still standing while the squad travels; assembly ->
//      EXECUTE runs the raid resolution (teardown + 4-week front closure +
//      0x4F6ED0 occupant wanted-flags + 0x585CB0 arrest pairing) and files
//      the notify-22 telegram routed POLICE ("The police are raiding my
//      site!", record type 4 — the v0.13.67 staged builder gone live);
//      squad returns and disbands, officers re-rostered (shepherd).
//   2. the no-force fallback: with no officer able to muster the round-2
//      abstract resolution still fires (same-tick teardown + Msg_FbiRaid —
//      the staged 0x4F6ED0 off-screen channel), so degenerate maps keep the
//      raid pressure valve.
//   3. integration guards: mustered members are off the alert/arrest
//      dispatcher pools; justice custody pins unchanged (the cuffed
//      occupant lands in custody through the existing ArrestEscort chain).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/traffic.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::RaidSquad;
using goc::core::RaidSquadPhase;
using goc::core::Telegram;
using goc::core::TelegramKind;
using goc::data::Bytes;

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

std::size_t human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// Precinct anchors: cells where >= 4 officers stack (the recode's station
// registry heuristic — seed_police_duty's stack rule).
std::vector<std::pair<int, int>> station_cells(const goc::core::World& w) {
    std::vector<std::pair<int, int>> stacks;   // {packed cell, count}
    std::vector<int> counts;
    for (const Entity& e : w.entities().all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag < 17 || e.raw_tag > 20) continue;
        const std::pair<int, int> key{e.fine_col, e.fine_row};
        bool found = false;
        for (std::size_t i = 0; i < stacks.size(); ++i)
            if (stacks[i] == key) { ++counts[i]; found = true; break; }
        if (!found) { stacks.push_back(key); counts.push_back(1); }
    }
    std::vector<std::pair<int, int>> out;
    for (std::size_t i = 0; i < stacks.size(); ++i)
        if (counts[i] >= 4) out.push_back(stacks[i]);
    return out;
}

// Give `gang` an OPERATIONAL illegal premises on a free civilian business
// master cell (install lands status 4 = under construction; the raid
// trigger only raids status 0). Prefers a host 8..24 cells from a precinct
// so the lifecycle pin watches a REAL travel + assembly (not the travel
// watchdog); falls back to the first free master. Returns the host cell.
Cell* install_operational_premises(goc::core::World& w, int gang) {
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    const auto stations = station_cells(w);
    const auto near_station = [&](const Cell& c) {
        for (const auto& s : stations) {
            const int d = std::max(std::abs(s.first - (int)c.fine_col),
                                   std::abs(s.second - (int)c.fine_row));
            if (d >= 8 && d <= 24) return true;
        }
        return false;
    };
    for (int pass = 0; pass < 2; ++pass) {
        for (Cell& c : grid.cells_mutable()) {
            if (!c.is_business() || c.premises) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (c.closed_weeks != 0) continue;
            if (pass == 0 && !near_station(c)) continue;
            if (!w.install_premises(c.fine_col, c.fine_row, 12, gang, 500))
                continue;
            c.premises->status = 0;   // operational (construction done)
            return &c;
        }
    }
    return nullptr;
}

// Re-pin: the raid arm is 0x4F5AE0's state-4 branch on a racket
// row, not the retired ">= 3 open crimes" heat trigger. Seed the SOLVED FBI
// racket event 0x4F7750 files for the host's type-12 premises (row 57).
void seed_racket_case(goc::core::World& w, const Cell& host, int gang) {
    goc::core::CrimeEvent c;
    c.serial = w.justice().next_serial();
    w.justice().set_next_serial(c.serial + 1);
    c.order_type = 57;   // 0x4F7750: illegal type 12 -> row 57
    c.state = goc::core::CrimeState::Solved;
    c.owner = 1;         // FBI docket
    c.gang = gang;
    c.suspicion = 100;
    c.col = static_cast<std::uint16_t>(host.fine_col);
    c.row = static_cast<std::uint16_t>(host.fine_row);
    w.justice().crimes_mutable().push_back(c);
}

// The retired trigger's input: `n` pending street crimes charging `gang`.
void seed_heat(goc::core::World& w, int gang, int n) {
    auto& crimes = w.justice().crimes_mutable();
    for (int k = 0; k < n; ++k) {
        goc::core::CrimeEvent c;
        c.serial = w.justice().next_serial();
        w.justice().set_next_serial(c.serial + 1);
        c.order_type = 0x12;
        c.state = goc::core::CrimeState::Pending;
        c.gang = gang;
        c.suspicion = 100;
        crimes.push_back(c);
    }
}

std::vector<Telegram> drain(goc::core::World& w) {
    std::vector<Telegram> out = w.telegram_feed().composed();
    w.telegram_feed().composed().clear();
    return out;
}

int count_msg(const std::vector<Telegram>& v, const std::string& msg) {
    int n = 0;
    for (const Telegram& t : v)
        if (t.message == msg) ++n;
    return n;
}

// GOC_QA_FORCE_RAID is read PER CALL (the SG9-03 hardening), so tests can
// set it around one staged pass. ALWAYS clear before the test returns —
// the rest of the suite must never see the knob. On Windows _putenv_s with
// "" removes the variable.
void set_force_raid_env(const char* v) {
#if defined(_WIN32)
    _putenv_s("GOC_QA_FORCE_RAID", v);
#else
    if (v && v[0])
        setenv("GOC_QA_FORCE_RAID", v, 1);
    else
        unsetenv("GOC_QA_FORCE_RAID");
#endif
}

// First active AI gang (the multi-gang staging partner).
int ai_gang_of(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && !w.gangs()[g].human)
            return static_cast<int>(g);
    return -1;
}

// The knob's pending crimes charging `gang`: suspect-bound to live
// same-gang members, pairwise-distinct (kind, cell, suspects) triples —
// nothing for the docket dedupe to merge, nothing for the no-perps prune
// to drop (the SG9-03 contract).
void expect_knob_crimes_survive_shape(const goc::core::World& w, int gang) {
    const auto& all = w.entities().all();
    std::vector<const goc::core::CrimeEvent*> mine;
    for (const auto& c : w.justice().crimes())
        if (c.gang == gang && c.state == goc::core::CrimeState::Pending)
            mine.push_back(&c);
    EXPECT(mine.size() >= 3u);
    for (const auto* c : mine) {
        EXPECT(!c->suspects.empty());
        for (std::uint32_t s1 : c->suspects) {
            EXPECT(s1 > 0 && s1 <= all.size());
            if (s1 == 0 || s1 > all.size()) continue;
            EXPECT(all[s1 - 1].alive);
            EXPECT_EQ(all[s1 - 1].gang, gang);
        }
    }
    for (std::size_t i = 0; i < mine.size(); ++i)
        for (std::size_t j = i + 1; j < mine.size(); ++j) {
            const bool dupe = mine[i]->order_type == mine[j]->order_type &&
                              mine[i]->col == mine[j]->col &&
                              mine[i]->row == mine[j]->row &&
                              mine[i]->suspects == mine[j]->suspects;
            EXPECT(!dupe);
        }
}

}  // namespace

// --- 1: the full lifecycle — form, travel, execute (+telegram), return. ---
GOC_TEST(police_raid_squad_lifecycle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));

    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;
    const std::uint16_t tc = static_cast<std::uint16_t>(host->fine_col);
    const std::uint16_t tr = static_cast<std::uint16_t>(host->fine_row);

    // A hood standing ON the site: the 0x4F6ED0 occupant flag + the
    // 0x585CB0 arrest pairing surface.
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    std::size_t occupant;
    {
        Entity e;
        e.id = 0xEE200001u;
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.source_section = 0xFF;
        e.gang = hg;
        e.loyalty = 200;
        e.fine_col = tc;
        e.fine_row = tr;
        ents.add(e);
        occupant = ents.size() - 1;
    }

    w->debug_run_ticks(2);   // settle boot state
    drain(*w);

    seed_racket_case(*w, *host, hg);   // Re-pin
    w->debug_run_police_raids();

    // The squad formed at a precinct; the site still stands (no abstract
    // same-tick teardown any more).
    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    if (w->raid_squads().squads().empty()) return;
    {
        const RaidSquad& sq = w->raid_squads().squads().front();
        EXPECT_EQ(sq.target_col, tc);
        EXPECT_EQ(sq.target_row, tr);
        EXPECT(sq.phase == RaidSquadPhase::Travel);
        EXPECT(!sq.members.empty());
        EXPECT(sq.members.size() <= 8u);   // 0x4F6ED0: leader + up to 7
        // Members are live police drafted from the reserve.
        for (const auto& m : sq.members) {
            const Entity& e = ents.all()[m.index1 - 1];
            EXPECT(e.raw_tag == 17 || e.raw_tag == 18);
            EXPECT(e.alive);
            EXPECT(w->raid_squads().is_member(m.index1 - 1));
        }
        std::printf("  squad %u: %zu officers -> (%u,%u)\n", sq.id,
                    sq.members.size(), sq.target_col, sq.target_row);
    }
    EXPECT(host->premises.has_value());   // travel phase: site untouched
    // Re-running the weekly trigger while the squad is en route stacks
    // nothing (no second squad, no abstract fallback teardown).
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    EXPECT(host->premises.has_value());

    // Drive the sim until the squad executes (travel + assembly are
    // pathing-speed dependent; the quarter-week watchdog bounds it).
    // Drain the feed each burst — the undrained composed cap (128) must
    // never swallow the raid telegram under ambient message noise.
    std::vector<Telegram> collected;
    bool executed = false;
    for (int burst = 0; burst < 80 && !executed; ++burst) {
        w->debug_run_ticks(100);
        auto got = drain(*w);
        collected.insert(collected.end(), got.begin(), got.end());
        // X6 (main's approval): the work books window bit 0x80 (0x584940);
        // the weekly 0x557A40 -> 0x557AF0 razes the cell.
        executed = host->pending_disposal() == 1;
    }
    EXPECT(executed);
    EXPECT(host->premises.has_value() && host->pending_disposal() == 1);
    EXPECT_EQ(static_cast<int>(host->pending_disposal()), 1);   // raze booked
    // The occupant turned wanted (0x4F6ED0 site flags).
    EXPECT(ents.all()[occupant].wanted);

    // The staged police-raid builder went LIVE: verbatim string + record
    // type 4 (0x480A90), site-reporter composition.
    {
        w->debug_run_ticks(1);   // builder drain for the execute tick
        auto got = drain(*w);
        collected.insert(collected.end(), got.begin(), got.end());
        // X6 (main's approval): the raiding detail is tag 20, so 0x4C9A60
        // case 22 files 0x480C60 Msg_FbiRaid (record type 5).
        EXPECT_EQ(count_msg(collected, "The F.B.I. are raiding my site!"), 1);
        EXPECT_EQ(count_msg(collected, "The police are raiding my site!"), 0);
        for (const Telegram& t : collected)
            if (t.message == "The F.B.I. are raiding my site!") {
                EXPECT_EQ(static_cast<int>(t.type), 5);
                EXPECT_EQ(t.cell_c, static_cast<int>(tc));
                EXPECT_EQ(t.cell_r, static_cast<int>(tr));
            }
    }

    // Return/disband: officers walk home (or escort captives); the squad
    // object retires within its return watchdog.
    bool disbanded = false;
    for (int burst = 0; burst < 100 && !disbanded; ++burst) {
        w->debug_run_ticks(100);
        disbanded = w->raid_squads().squads().empty();
    }
    EXPECT(disbanded);
    // Justice/arrest integration unchanged: the paired arrest runs the
    // existing ArrestEscort chain — the occupant is cuffed, escorted, or
    // already banked in custody (never left wanted-and-ignored with
    // officers idle).
    const Entity& occ = ents.all()[occupant];
    EXPECT(occ.custody || occ.arrested || occ.wanted);
    std::printf("  occupant: wanted %d arrested %d custody %d\n",
                occ.wanted ? 1 : 0, occ.arrested ? 1 : 0,
                occ.custody ? 1 : 0);
}

// --- the GOCS v20 squad-registry rider: a mid-raid load RESUMES ----------
// (ledger2 row 6 — the v0.13.85 transience staging retired; the round-9
// fr4c "loaded save re-arms instead of resuming" behavior upgrades to a
// true resume: registry + member holds ride the save, the raid executes
// on the LOADED world with no re-trigger.)
GOC_TEST(police_raid_squad_v20_mid_raid_resume) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));
    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;
    const std::uint16_t tc = static_cast<std::uint16_t>(host->fine_col);
    const std::uint16_t tr = static_cast<std::uint16_t>(host->fine_row);
    w->debug_run_ticks(2);
    seed_racket_case(*w, *host, hg);   // Re-pin
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    if (w->raid_squads().squads().empty()) return;
    w->debug_run_ticks(60);   // mid-TRAVEL: officers on their walk legs
    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    EXPECT(host->premises.has_value());
    const RaidSquad donor = w->raid_squads().squads().front();
    const std::uint32_t donor_next = w->raid_squads().next_id();
    const std::uint64_t donor_pump = w->raid_squads().pump_tick();

    const std::string path =
        goctest::temp_fixture("goc_squads_v20_resume");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));

    // v20 load: the registry rides — same squad, same roster, same phase.
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(w2->raid_squads().squads().size(), 1u);
    if (w2->raid_squads().squads().empty()) return;
    {
        const RaidSquad& sq = w2->raid_squads().squads().front();
        EXPECT_EQ(sq.id, donor.id);
        EXPECT_EQ(static_cast<int>(sq.stagger),
                  static_cast<int>(donor.stagger));
        EXPECT(sq.phase == donor.phase);
        EXPECT_EQ(sq.target_col, donor.target_col);
        EXPECT_EQ(sq.target_row, donor.target_row);
        EXPECT_EQ(sq.station_col, donor.station_col);
        EXPECT_EQ(sq.station_row, donor.station_row);
        EXPECT_EQ(sq.target_gang, donor.target_gang);
        EXPECT_EQ(sq.ticks, donor.ticks);
        EXPECT_EQ(sq.members.size(), donor.members.size());
        for (std::size_t k = 0; k < sq.members.size() &&
                                k < donor.members.size(); ++k) {
            EXPECT_EQ(sq.members[k].index1, donor.members[k].index1);
            EXPECT_EQ(sq.members[k].arrived ? 1 : 0,
                      donor.members[k].arrived ? 1 : 0);
        }
        EXPECT_EQ(w2->raid_squads().next_id(), donor_next);
        EXPECT_EQ(w2->raid_squads().pump_tick(), donor_pump);
        // ride: the ride state rides the v20 registry too.
        EXPECT_EQ(sq.car_index1, donor.car_index1);
        EXPECT_EQ(sq.riding ? 1 : 0, donor.riding ? 1 : 0);
        // Mid-travel state came along: a RIDING squad (the fleet-car ride)
        // resumes with its members hidden in the occupant bank (aboard, no
        // walk order — the leader drives his v13 ride journey); a WALKING
        // squad (the no-fleet-car fallback) keeps each member mid-order in the
        // v13 order book. Either way the continuous timeline is restored.
        if (sq.riding) {
            std::size_t aboard = 0;
            for (const auto& m : sq.members)
                if (m.index1 != 0 &&
                    w2->entities().all()[m.index1 - 1].aboard)
                    ++aboard;
            // The passengers ride hidden; the leader is on foot only during
            // his walk-to-the-car beat, hidden aboard once the drive begins —
            // so >= members-1 (the driver joins the hidden bank mid-drive).
            EXPECT(aboard >= sq.members.size() - 1);
        } else {
            for (const auto& m : sq.members) {
                const auto* q = w2->orders().queue(m.index1 - 1);
                EXPECT(q != nullptr && q->has_current());
            }
        }
    }
    // The RESUME: the loaded squad executes the raid with NO re-trigger
    // (no seed_heat, no debug_run_police_raids on this world).
    Cell* host2 = const_cast<goc::core::CityGrid&>(*w2->grid())
                      .at_mutable(tc, tr);
    EXPECT(host2 != nullptr && host2->premises.has_value());
    bool executed = false;
    for (int burst = 0; burst < 120 && !executed; ++burst) {
        w2->debug_run_ticks(100);
        executed = host2 && host2->pending_disposal() == 1;   // X6 (main's approval)
    }
    EXPECT(executed);
    if (host2) {
        EXPECT(host2->premises.has_value() && host2->pending_disposal() == 1);
        EXPECT_EQ(static_cast<int>(host2->pending_disposal()), 1);
    }
    // ... and the squad retires through its normal Return machinery.
    bool disbanded = false;
    for (int burst = 0; burst < 120 && !disbanded; ++burst) {
        w2->debug_run_ticks(100);
        disbanded = w2->raid_squads().squads().empty();
    }
    EXPECT(disbanded);

    // Pre-v20 (a v19 restamp of the same bytes): the registry stays empty
    // — the documented self-heal semantics (the fr4c behavior; the walk
    // legs still ride the order book and the weekly upkeep sweeps them).
    {
        std::vector<char> bytes;
        {
            std::ifstream f(path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>());
        }
        EXPECT(bytes.size() > 12);
        EXPECT(goctest::downgrade_gocs_image(bytes, 19));
        {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", path));
        EXPECT(w3->raid_squads().squads().empty());
    }
    // Corrupt-fleet row: a member index1 past the store refuses.
    {
        EXPECT(goc::core::save_world_state(*w, "Scene1", path));
        std::vector<char> bytes;
        {
            std::ifstream f(path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>());
        }
        // The LAST member record's index1 sits 5 bytes from the end of the
        // v20 squad block (u32 index1 + u8 arrived closes the final squad
        // record). Every later tail follows it — sum them on the live
        // world the way the writer does (the v19 ladder test's formula):
        // v22 (69 fixed + 16 stances + hire tags + abduction actions +
        // armory rows + the graph-series ring) + v23 snitch (20) + v25
        // disposals/ownership + v26 rail/hof + v27 custody flags.
        // Located with the writer's own section ruler (debug_save_section_ends,
        // measured from the image END so the header's scene name cancels) —
        // no per-tail byte sums: a new version rung, or one slotted in at
        // integration, needs no edit here.
        std::size_t img_n = 0, v20_end = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img_n))
            if (name == "v20") v20_end = end;
        EXPECT(v20_end > 0 && img_n >= v20_end);
        const std::size_t tails = img_n - v20_end;   // every tail after v20
        EXPECT(bytes.size() > tails + 5 + 12);
        const std::uint32_t huge = 0x7FFFFFFFu;
        std::memcpy(bytes.data() + bytes.size() - 5 - tails, &huge, 4);
        // Keep the body checksum valid so the refusal comes from the
        // INDEX gate, not the CRC (the loader's tail-field convention).
        std::uint32_t h = 2166136261u;
        for (std::size_t i = 12; i < bytes.size(); ++i) {
            h ^= static_cast<std::uint8_t>(bytes[i]);
            h *= 16777619u;
        }
        std::memcpy(bytes.data() + 8, &h, 4);
        {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        auto w4 = load_world("Scene1");
        EXPECT(w4.has_value());
        if (!w4) return;
        EXPECT(!goc::core::load_world_state(*w4, "Scene1", path));
    }
    std::error_code ec;
    fs::remove(path, ec);
}

// --- the police-car ride (ledger2 row 5) — the squad boards the
// precinct fleet car, rides to the site as a unit, dismounts, raids, and
// rides home. ---
GOC_TEST(police_raid_squad_rides_police_car) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // The fleet is seeded at load: one police-liveried car per precinct
    // (source kPoliceSource, tag-13, sprite_row 17 — the retail model-17
    // police car), parked as scenery until a raid rides it.
    std::size_t fleet = 0;
    for (const Entity& e : w->entities().all())
        if (e.kind == EntityKind::Vehicle && e.raw_tag == 13 &&
            e.source_section == goc::core::TrafficSystem::kPoliceSource &&
            (e.id >> 24) != 0xFBu) {   // The backup squads' 16 are not the raid fleet
            ++fleet;
            EXPECT_EQ(e.sprite_row, 17u);   // the police-car appearance row
            EXPECT_EQ(e.gang, -1);
        }
    std::printf("  police fleet seeded: %zu cars (%zu precincts)\n", fleet,
                station_cells(*w).size());
    EXPECT(fleet > 0u);
    EXPECT_EQ(fleet, station_cells(*w).size());

    const int hg = static_cast<int>(human_gang(*w));
    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;

    w->debug_run_ticks(2);
    drain(*w);
    seed_racket_case(*w, *host, hg);   // Re-pin
    w->debug_run_police_raids();

    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    if (w->raid_squads().squads().empty()) return;
    // The squad boarded a fleet car and is riding (leader drives, members
    // hidden in the occupant bank).
    {
        const RaidSquad& sq = w->raid_squads().squads().front();
        EXPECT(sq.car_index1 != 0);
        EXPECT(sq.riding);
        std::size_t aboard = 0;
        for (const auto& m : sq.members)
            if (m.index1 != 0 && w->entities().all()[m.index1 - 1].aboard)
                ++aboard;
        std::printf("  squad %u boards car #%u; %zu/%zu members hidden aboard\n",
                    sq.id, sq.car_index1, aboard, sq.members.size());
        // Every non-leader member rides hidden; the leader drives visibly.
        EXPECT_EQ(aboard, sq.members.size() - 1);
        if (sq.car_index1 != 0 &&
            sq.car_index1 <= w->entities().all().size()) {
            const Entity& car = w->entities().all()[sq.car_index1 - 1];
            EXPECT_EQ(car.source_section,
                      goc::core::TrafficSystem::kPoliceSource);
            EXPECT(car.driver_index1 != 0);   // the leader at the wheel
        }
    }

    // Drive the sim: the ride completes, the squad disembarks together at the
    // site, assembles (assembly REQUIRES every member arrived — "officers
    // arrive together"), and executes (premises torn down). The premises can
    // only fall once the whole squad reached the site.
    bool executed = false;
    for (int burst = 0; burst < 120 && !executed; ++burst) {
        w->debug_run_ticks(100);
        executed = host->pending_disposal() == 1;   // X6 (main's approval)
    }
    EXPECT(executed);
    EXPECT(host->premises.has_value() && host->pending_disposal() == 1);
    EXPECT_EQ(static_cast<int>(host->pending_disposal()), 1);
    std::printf("  executed=%d (squad assembled + raided the ridden site)\n",
                executed ? 1 : 0);

    // Return + disband: the squad rides the fleet car home (or walks) and
    // retires. No officer is left stranded aboard once the lifecycle ends.
    bool disbanded = false;
    for (int burst = 0; burst < 140 && !disbanded; ++burst) {
        w->debug_run_ticks(100);
        disbanded = w->raid_squads().squads().empty();
    }
    EXPECT(disbanded);
    std::size_t stranded = 0;
    for (const Entity& e : w->entities().all())
        if (e.kind == EntityKind::Person && e.aboard && e.raw_tag >= 17 &&
            e.raw_tag <= 18)
            ++stranded;
    EXPECT_EQ(stranded, 0u);
    // The driver invariant held throughout (no car moved with nobody driving).
    EXPECT_EQ(w->driving().driverless_moves, 0LL);
}

// --- the ride RESUMES across a mid-travel save/load (the v20 squad registry
// + the v13 journey/aboard layers round-trip the whole ride). ---
GOC_TEST(police_raid_ride_midtravel_save_load_resumes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));
    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;

    w->debug_run_ticks(2);
    drain(*w);
    seed_racket_case(*w, *host, hg);   // Re-pin
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    if (w->raid_squads().squads().empty()) return;

    // Run a few ticks so the squad is genuinely mid-ride, then quicksave.
    w->debug_run_ticks(120);
    const bool mid_ride = w->raid_squads().any_live() &&
                          w->raid_squads().squads().front().riding;
    std::printf("  mid-ride at save: squads=%zu riding=%d\n",
                w->raid_squads().squads().size(), mid_ride ? 1 : 0);

    const std::string tmp =
        goctest::temp_fixture("goc_police_ride_midtravel");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Fresh world + load: v20 RESUMES the squad registry (retail city+0x2A8);
    // the fleet car (positional), the leader's ride journey (v13) and the
    // riders' aboard flags (v13) all round-trip, so the ride continues from
    // where it was and the raid still lands — no wedge, no crash, no
    // driverless car.
    auto wb = load_world("Scene1");
    EXPECT(wb.has_value());
    if (!wb) return;
    EXPECT(goc::core::load_world_state(*wb, "Scene1", tmp));
    EXPECT_EQ(wb->raid_squads().squads().size(), 1u);   // v20: resumed
    if (mid_ride && !wb->raid_squads().squads().empty()) {
        const RaidSquad& sq = wb->raid_squads().squads().front();
        EXPECT(sq.riding);              // the ride survived the round-trip
        EXPECT(sq.car_index1 != 0);
        std::printf("  post-load: squad %u riding=%d car#%u\n", sq.id,
                    sq.riding ? 1 : 0, sq.car_index1);
    }
    // The resumed ride carries the raid to completion (the site the save
    // captured mid-approach still falls), then disbands cleanly.
    Cell* hb = const_cast<goc::core::CityGrid&>(*wb->grid())
                   .at_mutable(host->fine_col, host->fine_row);
    bool executed = false, disbanded = false;
    for (int burst = 0; burst < 200 && !disbanded; ++burst) {
        wb->debug_run_ticks(100);
        if (hb && hb->pending_disposal() == 1) executed = true;   // X6 (main's approval)
        disbanded = wb->raid_squads().squads().empty();
    }
    EXPECT(executed);
    EXPECT(disbanded);
    std::size_t stranded = 0;
    for (const Entity& e : wb->entities().all())
        if (e.kind == EntityKind::Person && e.aboard && e.raw_tag >= 17 &&
            e.raw_tag <= 18)
            ++stranded;
    EXPECT_EQ(stranded, 0u);
    EXPECT_EQ(wb->driving().driverless_moves, 0LL);
    std::printf("  resumed ride executed=%d disbanded=%d stranded=%zu\n",
                executed ? 1 : 0, disbanded ? 1 : 0, stranded);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- 2: the no-force fallback keeps the abstract resolution. ------------
GOC_TEST(police_raid_no_force_fallback) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));

    // Remove the entire force: no officer can muster.
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    for (Entity& e : ents.all_mutable())
        if (e.kind == EntityKind::Person && e.raw_tag >= 17 &&
            e.raw_tag <= 20)
            e.alive = false;

    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;

    w->debug_run_ticks(2);
    drain(*w);
    seed_racket_case(*w, *host, hg);   // Re-pin
    w->debug_run_police_raids();

    // No squad — the round-2 abstract resolution fired instead: same-tick
    // teardown + the staged FBI channel telegram (0x480C60).
    EXPECT(w->raid_squads().squads().empty());
    // X6 (main's approval): the same 0x584940 tail books the raze.
    EXPECT(host->premises.has_value() && host->pending_disposal() == 1);
    EXPECT_EQ(static_cast<int>(host->pending_disposal()), 1);
    w->debug_run_ticks(1);   // builder drain
    const auto got = drain(*w);
    EXPECT_EQ(count_msg(got, "The F.B.I. are raiding my site!"), 1);
    EXPECT_EQ(count_msg(got, "The police are raiding my site!"), 0);
}

// --- 3: SG9-03 multi-gang staging — 2 concurrent squads on demand, ------
// suspect-bound seeds that survive the justice pass, and the SG9-04
// staffed plant (arrest pairing finally exercised through the knob).
GOC_TEST(police_raid_force_knob_multi_gang_staging) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));
    const int ai = ai_gang_of(*w);
    EXPECT(ai >= 0);
    if (ai < 0) return;

    w->debug_run_ticks(2);   // settle boot state
    drain(*w);

    // "hg,ai" gang-list grammar: stage BOTH gangs at ONE weekly pass.
    char list[16];
    std::snprintf(list, sizeof(list), "%d,%d", hg, ai);
    set_force_raid_env(list);
    w->debug_run_police_raids();
    set_force_raid_env("");   // the knob must never leak into later tests

    // The round-9 un-stageable axis: TWO squads live at the same pass.
    EXPECT_EQ(w->raid_squads().squads().size(), 2u);
    if (w->raid_squads().squads().size() != 2u) return;
    const RaidSquad* sq_h = nullptr;
    const RaidSquad* sq_a = nullptr;
    for (const RaidSquad& sq : w->raid_squads().squads()) {
        if (sq.target_gang == hg) sq_h = &sq;
        if (sq.target_gang == ai) sq_a = &sq;
    }
    EXPECT(sq_h != nullptr);
    EXPECT(sq_a != nullptr);
    if (!sq_h || !sq_a) return;
    // Distinct sites, disjoint officer sets (the cross-contamination
    // guard the round-9 concurrency ask wanted exercised).
    EXPECT(sq_h->target_col != sq_a->target_col ||
           sq_h->target_row != sq_a->target_row);
    EXPECT(!sq_h->members.empty());
    EXPECT(!sq_a->members.empty());
    for (const auto& m1 : sq_h->members)
        for (const auto& m2 : sq_a->members)
            EXPECT(m1.index1 != m2.index1);
    std::printf("  squads: %zu+%zu officers -> (%u,%u) g%d / (%u,%u) g%d\n",
                sq_h->members.size(), sq_a->members.size(), sq_h->target_col,
                sq_h->target_row, hg, sq_a->target_col, sq_a->target_row, ai);

    // Both plants staffed (SG9-04): a live same-gang occupant stands AT
    // each target cell before the squads arrive.
    const auto& all = w->entities().all();
    std::size_t occ_h = SIZE_MAX;
    for (int g : {hg, ai}) {
        const RaidSquad* sq = g == hg ? sq_h : sq_a;
        std::size_t found = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.on_map()) continue;
            if (e.gang != g || e.raw_tag < 26 || e.raw_tag > 31) continue;
            if (e.fine_col == sq->target_col && e.fine_row == sq->target_row)
                found = i;
        }
        EXPECT(found != SIZE_MAX);
        if (g == hg) occ_h = found;
    }

    // Suspect-bound, dedupe-proof seeds for BOTH gangs...
    EXPECT(w->justice().open_crimes_against(hg) >= 3);
    EXPECT(w->justice().open_crimes_against(ai) >= 3);
    expect_knob_crimes_survive_shape(*w, hg);
    expect_knob_crimes_survive_shape(*w, ai);

    // ...and they SURVIVE a full weekly justice pass (the round-9 killer:
    // 2 deduped + 1 dropped "no perps" — heat died before any reload).
    {
        auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
        goc::core::DefaultRng rng(4242);
        w->justice().weekly_tick(ents, &gangs, rng);
    }
    EXPECT(w->justice().open_crimes_against(hg) >= 3);
    EXPECT(w->justice().open_crimes_against(ai) >= 3);
    expect_knob_crimes_survive_shape(*w, hg);
    expect_knob_crimes_survive_shape(*w, ai);

    // Run both lifecycles to EXECUTE; collect telegrams per burst.
    Cell* host_h = const_cast<goc::core::CityGrid&>(*w->grid())
                       .at_mutable(sq_h->target_col, sq_h->target_row);
    Cell* host_a = const_cast<goc::core::CityGrid&>(*w->grid())
                       .at_mutable(sq_a->target_col, sq_a->target_row);
    EXPECT(host_h != nullptr);
    EXPECT(host_a != nullptr);
    if (!host_h || !host_a) return;
    std::vector<Telegram> collected;
    bool both_executed = false;
    for (int burst = 0; burst < 120 && !both_executed; ++burst) {
        w->debug_run_ticks(100);
        auto got = drain(*w);
        collected.insert(collected.end(), got.begin(), got.end());
        // X6 (main's approval): the work books window bit 0x80 (0x584940).
        both_executed = host_h->pending_disposal() == 1 && host_a->pending_disposal() == 1;
    }
    EXPECT(both_executed);
    EXPECT_EQ(static_cast<int>(host_h->pending_disposal()), 1);
    EXPECT_EQ(static_cast<int>(host_a->pending_disposal()), 1);

    // SG9-04: the staffed human-site occupant was flagged AND an arrest
    // was dispatched on him — an officer holds ArrestEscort on the
    // occupant, or the escort already banked him (arrested/custody). The
    // arm 12/12 round-9 lifecycles never saw fire.
    EXPECT(occ_h != SIZE_MAX);
    if (occ_h != SIZE_MAX) {
        const Entity& occ = all[occ_h];
        EXPECT(occ.wanted);
        bool escort_live = false;
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].raw_tag < 17 || all[i].raw_tag > 20) continue;
            const goc::core::OrderQueue* q = w->orders().queue(i);
            if (!q || !q->has_current()) continue;
            const goc::core::Order* o = q->current();
            if (o->kind == goc::core::OrderKind::ArrestEscort &&
                o->target_index1 == static_cast<std::uint32_t>(occ_h) + 1)
                escort_live = true;
        }
        EXPECT(escort_live || occ.arrested || occ.custody);
        std::printf("  occupant: wanted %d escort %d arrested %d custody %d\n",
                    occ.wanted ? 1 : 0, escort_live ? 1 : 0,
                    occ.arrested ? 1 : 0, occ.custody ? 1 : 0);
    }

    // The SP notify gate under multi-staging: exactly ONE raid telegram
    // (the human site) despite two executed raids.
    {
        w->debug_run_ticks(1);   // builder drain
        auto got = drain(*w);
        collected.insert(collected.end(), got.begin(), got.end());
        // X6 (main's approval): 0x480C60, the tag-20 detail's notify 22.
        EXPECT_EQ(count_msg(collected, "The F.B.I. are raiding my site!"), 1);
    }

    // Both squads retire; officers re-roster.
    bool disbanded = false;
    for (int burst = 0; burst < 100 && !disbanded; ++burst) {
        w->debug_run_ticks(100);
        disbanded = w->raid_squads().squads().empty();
    }
    EXPECT(disbanded);
}

// --- 4: SG9-03 heat persistence — a knob-staged MID-RAID save reloads ----
// with its heat alive and the raid RE-ARMS without re-setting the knob
// (round 9's fr4b lost the raid outright: the loading session needed the
// knob re-set — fr4c — because the suspect-less seeds died at the first
// justice pass). NOTE (same-wave join): GOCS v20 (the knownness/orders
// lane) RESUMES a mid-raid squad from the save outright — this pin is
// about the LEGACY topology the fr4b/fr4c reports described, so the image
// is restamped v19 below (pre-v20 self-heal semantics verbatim); the v20
// resume itself is pinned by police_raid_squad_v20_mid_raid_resume.
GOC_TEST(police_raid_force_knob_heat_survives_reload) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));

    w->debug_run_ticks(2);
    drain(*w);

    // Legacy grammar back-compat: "1" stages the first human gang, once.
    set_force_raid_env("1");
    w->debug_run_police_raids();
    set_force_raid_env("");

    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    if (w->raid_squads().squads().empty()) return;
    const std::uint16_t tc = w->raid_squads().squads().front().target_col;
    const std::uint16_t tr = w->raid_squads().squads().front().target_row;
    EXPECT_EQ(w->raid_squads().squads().front().target_gang, hg);
    EXPECT(w->justice().open_crimes_against(hg) >= 3);
    expect_knob_crimes_survive_shape(*w, hg);

    // The TRUE mid-travel image (fr4's shape): squad formed, officers en
    // route, premises standing, 3 pending crimes — saved NOW.
    w->debug_run_ticks(30);
    const std::string tmp = goctest::temp_fixture("goc_qa9lt_forceraid");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    // Restamp the image v19 — the LEGACY (pre-v20) topology this pin
    // documents; a v20 load would RESUME the squad instead and the
    // self-heal/re-arm chain below would never run (see the NOTE above).
    {
        std::vector<char> img;
        {
            std::ifstream f(tmp, std::ios::binary);
            img.assign(std::istreambuf_iterator<char>(f),
                       std::istreambuf_iterator<char>());
        }
        EXPECT(img.size() > 12);
        EXPECT(goctest::downgrade_gocs_image(img, 19));
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(img.data(), static_cast<std::streamsize>(img.size()));
    }

    // Fresh world, NO knob in the loading session (the fr4b topology).
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return;
    }
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    // Squads are session state — the world loads squad-free (documented).
    EXPECT(w2->raid_squads().squads().empty());
    // The seeds rode the save suspect-bound; heat alive.
    EXPECT(w2->justice().open_crimes_against(hg) >= 3);
    expect_knob_crimes_survive_shape(*w2, hg);
    // The staged premises rode the save too (the re-arm target).
    const Cell* host = w2->grid()->at(tc, tr);
    EXPECT(host != nullptr);
    EXPECT(host && host->premises.has_value());

    // Let the loaded officers finish their serialized walk legs (the
    // documented self-heal: they arrive, find nothing to do, and go idle —
    // draft-eligible again). The quarter-week travel watchdog bounds the
    // leg; no week rolls (24000-tick weeks).
    w2->debug_run_ticks(6200);

    // The raid RE-ARMS from the saved SOLVED FBI racket row — no knob set
    // (re-pin: the arm is 0x4F5AE0's state 4, which the next
    // justice pass carries to court, so the re-arm runs before it).
    w2->debug_run_police_raids();
    EXPECT_EQ(w2->raid_squads().squads().size(), 1u);
    if (!w2->raid_squads().squads().empty()) {
        const RaidSquad& sq = w2->raid_squads().squads().front();
        EXPECT_EQ(sq.target_gang, hg);
        EXPECT_EQ(sq.target_col, tc);
        EXPECT_EQ(sq.target_row, tr);
        std::printf("  re-armed post-load: squad %u -> (%u,%u), %zu "
                    "officers\n",
                    sq.id, sq.target_col, sq.target_row, sq.members.size());
    }

    // THE fr4b pin: the first post-load justice pass keeps the heat
    // (round 9: "crime #1 dropped, no perps" + 2 deduped — heat gone).
    {
        auto& ents = const_cast<goc::core::EntityStore&>(w2->entities());
        auto& gangs =
            const_cast<std::vector<goc::core::GangDef>&>(w2->gangs());
        goc::core::DefaultRng rng(20260901);
        w2->justice().weekly_tick(ents, &gangs, rng);
    }
    EXPECT(w2->justice().open_crimes_against(hg) >= 3);
    expect_knob_crimes_survive_shape(*w2, hg);

    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- 0x4F7750 racket events, the 0x4F5AE0 racket branch, and the
// state-4 raid arm that replaced the invented ">= 3 open crimes" trigger. --
namespace {
std::size_t add_manager(goc::core::World& w, Cell& host, int gang) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    Entity m;
    m.id = 0xEE13B000u;
    m.kind = EntityKind::Person;
    m.raw_tag = 28;
    m.source_section = 0xFF;
    m.gang = gang;
    m.loyalty = 200;
    m.fine_col = static_cast<std::uint16_t>(host.fine_col);
    m.fine_row = static_cast<std::uint16_t>(host.fine_row);
    ents.add(m);
    host.runner_entity = static_cast<std::uint32_t>(ents.size());
    return ents.size() - 1;
}

std::vector<const goc::core::CrimeEvent*> fbi_rows_at(
    const goc::core::World& w, const Cell& host) {
    std::vector<const goc::core::CrimeEvent*> out;
    for (const auto& c : w.justice().crimes())
        if (c.owner == 1 && c.col == host.fine_col && c.row == host.fine_row)
            out.push_back(&c);
    return out;
}
}  // namespace

GOC_TEST(police_law13b_racket_event_filed_once_per_premises) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));
    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;
    const std::size_t mi = add_manager(*w, *host, hg);

    // Still in its setup term (count > 0 = no 0x100 operational bit): no file.
    host->premises->count = 2;
    host->premises->status = 4;
    w->debug_run_premises_cell(*host);
    EXPECT(fbi_rows_at(*w, *host).empty());

    // Operational: ONE row 57 (type 12), state 1, value = premises +0x44,
    // suspect = the occupier, his gang byte.
    host->premises->count = 0;
    host->premises->status = 0;
    host->premises->suspicion = 77;
    w->debug_run_premises_cell(*host);
    auto rows = fbi_rows_at(*w, *host);
    EXPECT_EQ(rows.size(), 1u);
    if (rows.empty()) return;
    EXPECT_EQ(static_cast<int>(rows[0]->order_type), 57);
    EXPECT(rows[0]->state == goc::core::CrimeState::Pending);
    EXPECT_EQ(rows[0]->suspicion, 77);
    EXPECT_EQ(rows[0]->gang, hg);
    EXPECT_EQ(rows[0]->suspects.size(), 1u);
    if (!rows[0]->suspects.empty())
        EXPECT_EQ(rows[0]->suspects[0], static_cast<std::uint32_t>(mi + 1));

    // The live event dedupes the next week's report.
    w->debug_run_premises_cell(*host);
    EXPECT_EQ(fbi_rows_at(*w, *host).size(), 1u);
    // A DROPPED (state 3) event does not: the premises files afresh.
    for (auto& c : w->justice().crimes_mutable())
        if (c.owner == 1 && c.col == host->fine_col && c.row == host->fine_row)
            c.state = goc::core::CrimeState::Dropped;
    w->debug_run_premises_cell(*host);
    EXPECT_EQ(fbi_rows_at(*w, *host).size(), 2u);
}

GOC_TEST(police_law13b_racket_branch_manager_contest) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));
    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;
    const std::size_t mi = add_manager(*w, *host, hg);
    host->premises->count = 0;
    w->debug_run_premises_cell(*host);
    EXPECT_EQ(fbi_rows_at(*w, *host).size(), 1u);
    if (fbi_rows_at(*w, *host).empty()) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    w->justice().set_grid(w->grid());
    w->justice().fbi().zeal = 150;
    const auto row_state = [&] {
        return fbi_rows_at(*w, *host).front()->state;
    };
    const auto set_value = [&] {
        for (auto& c : w->justice().crimes_mutable())
            if (c.owner == 1 && c.col == host->fine_col &&
                c.row == host->fine_row)
                c.suspicion = 100;
        w->justice().fbi().pressure[static_cast<std::size_t>(hg)] = 20;
    };
    // 100 + 150 + 20 = 270 vs Organisation + Business + 180 = 130 + 180.
    set_value();
    ents.all_mutable()[mi].organisation = 130;
    ents.all_mutable()[mi].business = 0;
    goc::core::DefaultRng rng(13);
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT(row_state() == goc::core::CrimeState::Pending);
    // 270 > 60 + 29 + 180 = 269: the investigation opens (0x4F6BC0).
    set_value();
    ents.all_mutable()[mi].organisation = 60;
    ents.all_mutable()[mi].business = 29;
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT(row_state() == goc::core::CrimeState::Investigating);
}

GOC_TEST(police_law13b_raid_arm_is_the_solved_racket_row) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = static_cast<int>(human_gang(*w));
    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;
    w->debug_run_ticks(2);
    // The retired trigger's input raids nothing now.
    seed_heat(*w, hg, 5);
    w->debug_run_police_raids();
    EXPECT(w->raid_squads().squads().empty());
    EXPECT(host->premises.has_value());
    // A PENDING racket row is not state 4: still nothing.
    seed_racket_case(*w, *host, hg);
    for (auto& c : w->justice().crimes_mutable())
        if (c.owner == 1 && c.order_type == 57)
            c.state = goc::core::CrimeState::Pending;
    w->debug_run_police_raids();
    EXPECT(w->raid_squads().squads().empty());
    // Solved: the squad musters for the premises.
    for (auto& c : w->justice().crimes_mutable())
        if (c.owner == 1 && c.order_type == 57)
            c.state = goc::core::CrimeState::Solved;
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    if (!w->raid_squads().squads().empty()) {
        EXPECT_EQ(w->raid_squads().squads().front().target_col,
                  static_cast<std::uint16_t>(host->fine_col));
        EXPECT_EQ(w->raid_squads().squads().front().target_row,
                  static_cast<std::uint16_t>(host->fine_row));
    }
}
