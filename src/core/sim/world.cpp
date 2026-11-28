#include "core/sim/world.h"

#include <algorithm>
#include <functional>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <unordered_map>

#include "core/economy/gang_finance.h"
#include "core/economy/lot_churn.h"
#include "core/entity/person_class.h"   // CLASS30-READERS
#include "core/map/city_gen.h"
#include "core/map/gang_host.h"
#include "core/map/ring_walk.h"
#include "core/move/river_course.h"
#include "core/sim/command_tabs.h"   // CLASS30-READERS group D
#include "core/sim/election.h"
#include "core/police/payroll.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/person_identity.h"
#include "core/sim/save_state.h"
#include "data/scenario/scenario_load.h"

namespace goc::core {
namespace {

// (QA round 4): the AI purchase lanes' treasury floor. The +0x518
// budget brake caps the weekly SPEND RATE, but it refills from
// last week's snapshot — at a starved start (money 3000 / hoods 10) the
// weapons lane could legally drain the live treasury to double digits
// and the week's fixed drains (running costs) finished below $0: a
// self-inflicted broke elimination (round-3 soak run 4, g1 wk 5 / g3
// wk 7). Purchases now stop at the $500 survival cushion — the same
// line as the dump-assets broke trigger, so the downsizing sweep gets a
// week to react before insolvency. The human's bankruptcy drains (wages
// + business running costs) are untouched: the DEFEAT-BANKRUPT QA
// recipe still converges through the human's own books.
constexpr std::int64_t kAiPurchaseFloor = 500;

// The ONE encoding of the relations_ display mirror
// — Alliance 2 / Peace 1 / Cease-fire 0 / Aggression -1 / War -2 (= 2 -
// stance). The mirror has no reader in the game or present layers (only
// World::relation() for tests and the GOCS lane); its three writers used
// three different codes (the load: Peace 0 and Cease-fire = Aggression =
// -1; the stance pass: Alliance 1, Peace 0; the player setter: this one).
inline std::int8_t relation_display_code(std::uint8_t stance) {
    return static_cast<std::int8_t>(2 - (stance > 4 ? 4 : stance));
}

// The accountant (26) and the lawyer (27). Retail keeps them in the gang's
// +0x488 / +0x48C slots, on none of the lists its teams are made from (the lieutenant
// lists and the pool roster +0x13C, 0x6D4690 step 4). The recode's "field unit" tests
// were tag 28 / 29 / 31 or source 0xFF (hired at run time), and hire() gives the
// human's specialists source 0xFF: they were mustered, crewed and armed as hoods.
inline bool gang_specialist(const Entity& e) {
    return e.raw_tag == 26 || e.raw_tag == 27;
}

// The sim stream's seed on a fresh World and at every scene build.
constexpr std::uint32_t kBootSeed = 0x12345678u;

}  // namespace

World::World() : rng_(std::make_unique<DefaultRng>(kBootSeed)) {}


// (The W20 "door slide" tick — every flat-cell Prop flipping frame 0/1 while
// a vehicle sat within ±96 world-x — is retired, no
// garage doors exist in retail. 0x5D8160 is the PEDESTRIAN walk-goal
// look-ahead (its gate walks a walker's goal stack,
// type 2 = WALK, and 0 of the 1,996 tag-16 rows pass it at load in any of
// the 24 install files); the recode's tick had no retail counterpart — the
// same class as the retired junction signals, RA2-06. Props now keep their
// authored frame byte.)

// (1), the newspaper blocks' offices, blocks in row-major order. A live
// retail Scene1 reads these at org+204, in this order: (128,36) (68,51) (166,63) (91,113).
static std::vector<std::pair<std::int16_t, std::int16_t>> scan_newspaper_offices(const CityGrid& grid) {
    std::vector<std::pair<std::int16_t, std::int16_t>> out;
    for (std::uint32_t by = 0; by < grid.height(); ++by)
        for (std::uint32_t bx = 0; bx < grid.width(); ++bx) {
            bool is_paper = false;
            for (int k = 0; k < 25 && !is_paper; ++k) {
                const Cell* c = grid.at(5 * bx + static_cast<std::uint32_t>(k % 5),
                                        5 * by + static_cast<std::uint32_t>(k / 5));
                is_paper = c && c->type == 3 && c->master_col == 0xFFFF &&
                           c->master_row == 0xFFFF && c->biz_kind == 139;
            }
            if (!is_paper) continue;
            std::int16_t oc = -1, or_ = -1;
            for (int i = 1; i <= 3 && oc < 0; ++i)
                for (int n = 1; n <= 3 && oc < 0; ++n) {
                    const std::uint32_t col = 5 * bx + static_cast<std::uint32_t>(n);
                    const std::uint32_t row = 5 * by + static_cast<std::uint32_t>(i);
                    const Cell* c = grid.at(col, row);
                    if (c && c->type == 3 && c->master_col == 0xFFFF &&
                        c->master_row == 0xFFFF) {
                        oc = static_cast<std::int16_t>(col);
                        or_ = static_cast<std::int16_t>(row);
                    }
                }
            out.emplace_back(oc, or_);
        }
    return out;
}

bool World::load(const std::vector<goc::data::Section>& sections, bool save_dialect) {
    const goc::data::Section* s2 = nullptr;
    for (const auto& s : sections) if (s.id == 2) s2 = &s;
    if (!s2) return false;
    // The chiefs' posts: the head of section 2's 37 x Pos6 bank (city+9200), 102
    // bytes into the 324-byte header. Scene1 reads (96,52) and (126,62), as retail's cells.
    for (int which = 0; which < 2; ++which) {
        const std::size_t at = 102 + 6 * static_cast<std::size_t>(which);
        if (s2->data.size() >= at + 4)
            justice_.set_chief_post(which, s2->data[at] | (s2->data[at + 1] << 8),
                                    s2->data[at + 2] | (s2->data[at + 3] << 8));
    }
    // The mayor's post, the bank's third entry (city+9212, 0x4BD310 L209). The
    // F.B.I. head's is its second (city+9206, 0x4F3EA0 L61-68).
    official_post_ = {OfficialPost{}, OfficialPost{}};
    if (s2->data.size() >= 118) {
        official_post_[0] = {s2->data[114] | (s2->data[115] << 8), s2->data[116] | (s2->data[117] << 8)};
        official_post_[1] = {s2->data[108] | (s2->data[109] << 8), s2->data[110] | (s2->data[111] << 8)};
    }
    // Authored scenes seed garages from their own sections 6-9 counts — a
    // stale v24 override from a prior generated session must not leak in.
    garage_seed_override_.reset();
    synth_rail_fleet_ = false;   // scenario stock only (W19-1)
    hoods_used_.fill(0);         // re-seeded from s4 below (W19-2)
    // W19-3 HoF feeds: fresh session; the authored bases re-seed below.
    for (auto& b : hof_base_) b.fill(0);
    hof_lifetime_legal_.fill(0);
    hof_lifetime_illegal_.fill(0);
    career_stamp_ = 0;   // the app stamps per career; core stays 0

    auto grid = CityGrid::from_section2(s2->data);
    if (!grid) return false;
    grid_ = std::move(*grid);

    // Parse the non-map sections into the neutral model (gangs, entities, objective).
    goc::data::ScenarioContent content = goc::data::parse_scenario_content(
        sections, grid_->width(), grid_->height(), save_dialect);
    gangs_ = std::move(content.gangs);
    victory_ = content.victory;
    extras_ = std::move(content.extras);

    // Map-coupled extras mirror onto the grid: the section-3 zone/overlay
    // planes and the section-13 street names (UI/AI consumers read the grid).
    if (extras_.planes.ok) grid_->set_zone_planes(extras_.planes.plane);
    if (extras_.streets.ok)
        grid_->set_street_names(extras_.streets.vertical,
                                extras_.streets.horizontal);
    // (PLANNER-5F2F60 (a)): section 0's river band bytes -> city+5336 /
    // +5337 (0x657D90 L645-L650), the band 0x5F2F60 dispatches the car
    // planner on. The move systems read it through RiverCourse.
    if (extras_.global.ok)
        grid_->set_river_band(extras_.global.b5336, extras_.global.b5337);
    // W19-2: the parsed s4 hood-used flags finally reach their consumer —
    // the Hoods.xtx +0x00 runtime byte (40 flags,
    // exactly 10 pre-consumed in every stock file). The weekly recruit
    // refresh skips used hoods; hires mark them; GOCS v26 round-trips.
    if (extras_.territories.ok) {
        const auto& hu = extras_.territories.hood_used;
        for (std::size_t i = 0; i < hoods_used_.size() && i < hu.size(); ++i)
            hoods_used_[i] = hu[i] ? 1 : 0;
    }

    entities_.clear();
    for (const Entity& e : content.buildings) entities_.add(e);
    for (const Entity& e : content.mobiles) entities_.add(e);

    // Section-14 baked traffic stock -> the entity model (additive, source
    // tag 14): the viaduct train + tram fleet are adopted by the RailSystem
    // movers (W19-1 — finalize_load appends their runtime carriages and
    // binds); the tag-12 vans and the typed cars by the road-traffic system.
    if (extras_.traffic.ok) {
        const auto add14 = [&](const goc::data::MobileRecord& m, EntityKind kind) {
            if (m.fine_col >= grid_->fine_width() ||
                m.fine_row >= grid_->fine_height())
                return;   // unplaced / outside the (possibly grown) map
            Entity e;
            e.id = m.id;
            e.kind = kind;
            e.raw_tag = m.tag;
            e.source_section = 14;
            e.gang = -1;
            e.fine_col = m.fine_col;
            e.fine_row = m.fine_row;
            e.type_index = m.kind;
            e.sub_x = m.sub_x;
            e.sub_y = m.sub_y;
            e.sprite_row = m.sprite_row;
            e.facing = m.facing;
            e.frame = m.frame;
            e.detail = m.detail;
            e.anim_id = m.anim_id;
            // (I9): the person record's home cell +0x3E/+0x3F (the
            // civ16 weekly 0x5D1EC0 gates and teleports onto it).
            e.home_col = m.home_col;
            e.home_row = m.home_row;
            // Section 14 carries the K21 stop bit too (retail Scene1
            // keeps 9 vans and 9 cars of its lane lists standing).
            e.pcore_suppressed = m.suppressed;
            entities_.add(e);
        };
        add14(extras_.traffic.street_train, EntityKind::Vehicle);
        for (const auto& t : extras_.traffic.el_trains)
            add14(t, EntityKind::Vehicle);
        // (sec. 3): section 14's tag-12 records are the van
        // class (Resources row "van"): sprite word 8/16/17/18 from
        // the furniture atlas, typeRec 3, driven on road lanes at 3 px every
        // tick. Live retail Scene1: 100% of their moving samples on the road
        // lanes. They were bound as persons and strolled the cells on foot.
        for (const auto& c : extras_.traffic.civilians)
            add14(c, EntityKind::Vehicle);
        for (const auto& v : extras_.traffic.vehicles)
            add14(v, EntityKind::Vehicle);
    }

    // Seed occupier presence + attitudes + racket state onto master business
    // cells from the tag-15 occupier markers. Both
    // sources arrive here (section-15 master list first, then section-5 L8 —
    // the city's own business-occupier list); together they mark 100% of the
    // stock masters (probe_commerce.py ownership), so EVERY business resolves
    // to an owner person carrying the 4 per-gang attitude stats.
    for (const goc::data::MobileRecord& m : content.occupiers) {
        const Cell* c0 = grid_->at(m.fine_col, m.fine_row);
        if (!c0) continue;
        std::uint32_t mc = m.fine_col, mr = m.fine_row;
        if (c0->master_col != 0xFFFF || c0->master_row != 0xFFFF) {
            mc = c0->master_col;
            mr = c0->master_row;
        }
        Cell* c = grid_->at_mutable(mc, mr);
        if (!c) continue;
        c->occupied = 1;
        for (int g = 0; g < 4; ++g) {
            c->occ_hostility[g] = m.hostility[g];
            c->occ_fear[g] = m.fear[g];
        }
        if (m.racket_owner >= 1 && m.racket_owner <= 4) {
            c->racket_gang = static_cast<std::int8_t>(m.racket_owner - 1);
            c->racket_level = 1;
        }
    }

    // (1): section-5 L4 = the four class-35 NEWSPAPER organisations
    // (the city+0x44 list; the old "gang supply depots" label
    // was wrong). Each keeps its office fine cell (Pos6 +0xCC/+0xCE) and its
    // M-base attitude pair for the kind-139 Newspaper buy bonus (0x4CC8F0).
    newspaper_orgs_.clear();
    spy_records_ = content.spies;   // Appended in finalize_load
    free_men_records_ = content.free_men;   // S24: likewise, after the spies
    reporter_org_records_ = content.newspaper_orgs;   // likewise
    reporter_records_ = content.newspaper_reporters;
    for (const goc::data::MobileRecord& d : content.newspaper_orgs) {
        NewspaperOrg org;
        org.office_col = d.office_col;
        org.office_row = d.office_row;
        for (std::size_t k = 0; k < 4; ++k) {
            org.hostility[k] = d.hostility[k];
            org.fear[k] = d.fear[k];
        }
        newspaper_orgs_.push_back(org);
    }
    // The depot distribution/liquidation machine's per-gang anchors: the
    // retail depot record (city+0x84A4 + 0x8C*g, step 33) has no
    // pinned position source, so the newspaper orgs' four positions (one per
    // map quadrant) stay the documented stand-in the machine was built on.
    // Owner-gang bits come from the actor's +0x64 pack; records without them
    // fall back to slot order.
    depot_anchor_.fill(DepotAnchor{});
    {
        std::size_t next_slot = 0;
        for (const goc::data::MobileRecord& d : content.newspaper_orgs) {
            std::size_t slot;
            if (d.gang >= 0 && d.gang <= 3 &&
                depot_anchor_[static_cast<std::size_t>(d.gang)].col < 0) {
                slot = static_cast<std::size_t>(d.gang);
            } else {
                while (next_slot < 4 && depot_anchor_[next_slot].col >= 0)
                    ++next_slot;
                if (next_slot >= 4) break;
                slot = next_slot;
            }
            depot_anchor_[slot] = {static_cast<std::int16_t>(d.fine_col),
                                   static_cast<std::int16_t>(d.fine_row)};
        }
    }
    // Mirror the anchors onto the per-gang depot records (the stage arrays
    // the weekly distribution/liquidation machine runs on — gang_finance).
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        gangs_[g].depot = GangDepot{};
        if (depot_anchor_[g].col >= 0) {
            gangs_[g].depot.col = static_cast<std::uint16_t>(depot_anchor_[g].col);
            gangs_[g].depot.row = static_cast<std::uint16_t>(depot_anchor_[g].row);
        }
        gangs_[g].ledger = GangLedger{};
    }

    // ---- scenario/victory lane ----------------------------------------------
    // Authored gang rosters (sections 6-9) -> live entities (§3.9,
    // 18_scenario_files §6-9). The exact walk captures the boss AO2,
    // both lieutenant lists, the owner teams, both hood lists and the
    // attached accountant/lawyer specialists — previously data-only, so gang
    // personnel were absent at scenario start and scenes whose section 15
    // ships no tag-31 units left the LoseKilled latch dead. Tags map to the
    // recode's role model (31 leader / 28 crew-leader / 29 hood / 26 / 27);
    // members whose PLACE13 is unplaced muster at the HQ tile. Spawned AFTER
    // the section-14/15 cohorts with source_section 6+g so a pre-v11 GOCS
    // load can erase exactly this cohort without shifting anything before it
    // (save_state.cpp). Authored VEHICLES stay entity-less: every stock
    // record is an UNPLACED garage car —
    // DrivingSystem::seed_gang_garages consumes the counts in
    // finalize_load(). The mixed reserve list stays data-only (dormant pool;
    // stock scenes ship none).
    std::array<std::uint32_t, 4> authored_boss1{};
    if (extras_.gang_detail.ok) {
        const auto spawn_member = [&](const goc::data::MobileRecord& m,
                                      std::uint8_t tag,
                                      std::size_t g) -> std::uint32_t {
            const GangDef& gd = gangs_[g];
            int fc = m.fine_col, fr = m.fine_row;
            if (m.fine_col == 0xFFFF || m.fine_row == 0xFFFF ||
                m.fine_col >= grid_->fine_width() ||
                m.fine_row >= grid_->fine_height()) {
                if (gd.hq_col < 0 || gd.hq_row < 0) return 0;  // nowhere to stand
                fc = gd.hq_col;
                fr = gd.hq_row;
            }
            Entity e;
            e.id = m.id;
            e.kind = EntityKind::Person;
            e.raw_tag = tag;
            e.source_section = static_cast<std::uint8_t>(6 + g);
            e.gang = static_cast<int>(g);
            e.fine_col = static_cast<std::uint16_t>(fc);
            e.fine_row = static_cast<std::uint16_t>(fr);
            e.type_index = m.kind;
            e.sub_x = m.sub_x;
            e.sub_y = m.sub_y;
            e.sprite_row = m.sprite_row;
            e.facing = m.facing;
            e.frame = m.frame;
            e.detail = m.detail;
            e.anim_id = m.anim_id;
            e.stealth = m.stealth;
            e.intimidation = m.intimidation;
            e.firearms = m.firearms;
            e.business = m.business;
            e.organisation = m.organisation;
            goc::data::apply_person_bytes(e, m);
            // The stream's per-gang attitude pair (+0x18 / +0x1C).
            for (std::size_t k = 0; k < 4; ++k) {
                e.attitude_hostility[k] = m.hostility[k];
                e.attitude_fear[k] = m.fear[k];
                e.attitude_crime[k] = m.crime[k];
            }
            entities_.add(e);
            return static_cast<std::uint32_t>(entities_.size());  // index + 1
        };
        for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
            const goc::data::GangDetail& d = extras_.gang_detail.gangs[g];
            // W19-3: the authored HoF baselines (+1232..+1248, the s6-9
            // five-dword block — authored per gang: Scene1 g0 ships
            // {0, 6, 26, 66019, 1117} row 12). (+1264/+1268
            // are the current week's ledger lanes — they
            // seed the live ledger below, which the crime composite reads;
            // the old lifetime seed here counted them twice.)
            for (int b = 0; b < 5; ++b)
                hof_base_[g][static_cast<std::size_t>(b)] =
                    d.hof_base[static_cast<std::size_t>(b)];
            // The boss AO2 (stream kind 30) is the sim's designated gang
            // leader; the latch override after finalize_load() anchors
            // LoseKilled + the succession trigger on him.
            authored_boss1[g] = spawn_member(d.boss, 31, g);
            std::vector<std::uint32_t> lieutenant1;
            for (const goc::data::MobileRecord& m : d.lieutenants)
                lieutenant1.push_back(spawn_member(m, 28, g));
            for (const goc::data::MobileRecord& m : d.owners)
                spawn_member(m, 28, g);
            for (const goc::data::MobileRecord& m : d.hoods)
                spawn_member(m, 29, g);
            // The hoods nested in a lieutenant's lists. Retail's
            // first wage bill (Scene1 3138 / 2604 / 2931 / 3417) only sums
            // with them; gang 3 ships 20 of its 26 people this way.
            for (const goc::data::GangDetail::CrewHood& c : d.crew_hoods) {
                const std::uint32_t h1 = spawn_member(c.record, 29, g);
                if (h1 != 0 && c.lieutenant < lieutenant1.size())
                    entities_.all_mutable()[h1 - 1].crew_leader_index1 =
                        lieutenant1[c.lieutenant];
            }
            // Attached specialists (0x110/0x128; stock gangs 0-2 carry both
            // — 18_scenario_files §6-9): the finance skim reads the tag-26
            // member, the verdict defence reads attorney_index1.
            if (d.has_accountant)
                gangs_[g].accountant_index1 = spawn_member(d.accountant, 26, g);
            if (d.has_lawyer)
                gangs_[g].attorney_index1 = spawn_member(d.lawyer, 27, g);
        }
    }
    // ---- end scenario/victory lane -------------------------------------------

    // Live economy state from section 1 (records with current CC/NP/owned + tables).
    econ_state_.reset();
    economy_.reset();
    for (const auto& s : sections) {
        if (s.id != 1) continue;
        if (auto st = goc::data::EconState::parse_section1(s.data, save_dialect)) {
            econ_state_ = std::make_unique<goc::data::EconState>(std::move(*st));
            economy_ = std::make_unique<Economy>(*econ_state_);
        }
        break;
    }

    finalize_load();

    // The authored FBI zeal — the FIRST byte of the section-10 tag-34
    // walk, right after its u32 present flag (FBIForce_Load 0x4467F0 ->
    // 0x44AB30 reads one byte into dept+4 before the roster). Stock: Scene1
    // 156, Scene2 131, Scene3 194, Scene4 156, Scene5 158, Scene6 152,
    // Scene7-9 156, Scene10 196 (t_fbi34).
    for (const auto& s : sections) {
        if (s.id != 10) continue;
        if (s.data.size() >= 5 &&
            (s.data[0] | s.data[1] | s.data[2] | s.data[3]) != 0)
            justice_.fbi().zeal = s.data[4];
        break;
    }

    // ---- scenario/victory lane ----------------------------------------------
    // The authored bosses take the designated-boss latches: the first-tag-31
    // scan in finalize_load() can land on a section-15 field unit — or on
    // nothing at all for scenes whose s15 ships no tag-31 — while the real
    // GameOver subject is the sections 6-9 boss.
    {
        bool any = false;
        for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
            if (authored_boss1[g] != 0) {
                gang_boss_index1_[g] = authored_boss1[g];
                any = true;
            }
        if (any) {
            std::size_t human = 0;
            for (std::size_t g = 0; g < gangs_.size(); ++g)
                if (gangs_[g].human) { human = g; break; }
            if (human < 4) human_boss_index1_ = gang_boss_index1_[human];
        }
        // CLASS30-READERS: the readers' copies of the authored commands.
        justice_.set_gang_commands(gang_boss_index1_);
        meetings_.set_gang_commands(gang_boss_index1_);
    }
    // ---- end scenario/victory lane -------------------------------------------

    // The paper's +1260 milestone latches (s6-9 record), the
    // authored command names, and mgr[201] (s18; 0 -> computed at the first
    // milestone run). A fresh scene has no lead yet.
    news_latch_.fill(0);
    news_authored_boss1_ = authored_boss1;
    for (auto& nm : news_boss_names_) nm = {};
    if (extras_.gang_detail.ok)
        for (std::size_t g = 0; g < 4; ++g) {
            const goc::data::GangDetail& d = extras_.gang_detail.gangs[g];
            news_latch_[g] = d.news_latch;
            news_boss_names_[g] = {d.boss_first, d.boss_nick, d.boss_last};
        }
    news_city_blocks_ = extras_.report.ok ? extras_.report.mgr201 : 0;
    news_lead_ = NewsLead{};
    news_late_lead_ = NewsLead{};
    news_front_page_ = NewsLead{};
    news_justice_lead_ = NewsLead{};
    news_law_lines_.clear();
    news_crime_lines_.clear();
    news_book_.clear();
    news_week_bosses_.fill(0);
    top_six_ = TopSix{};   // Empty until the first rollover

    // ---- [gang-AI/diplomacy] authored gang detail application -------------
    // Sections 6-9 PART A rows 19/22/25/7:
    // the war/stance matrix at gang+1211, the per-stance aggression bytes at
    // +0x4C7, reserve funds +0x518 and the 6 armory dwords +0x32C are parsed
    // into GangDetail but were never APPLIED — every gang started at the
    // Cease-fire/128 defaults and Scene1's scripted three-vs-one opening
    // (gangs 0-2 Alliance, all at War with gang 3 — oracle
    //) was lost. Runs after finalize_load() so the
    // armory store exists; GOCS loads overwrite this with live state later.
    if (extras_.gang_detail.ok) {
        // Hostility book seeds = the stance anchors; the
        // stream ships no hostility bytes (+0x81E snapshots are ctor-zero).
        static const std::uint8_t kStanceAnchor[5] = {106, 139, 172, 205, 238};
        const std::size_t n = gangs_.size();
        for (std::size_t i = 0; i < n && i < 4; ++i) {
            const goc::data::GangDetail& d =
                extras_.gang_detail.gangs[i];
            GangDef& g = gangs_[i];
            for (std::size_t j = 0; j < 4; ++j) {
                std::uint8_t st =
                    static_cast<std::uint8_t>((d.war[0] >> (8 * j)) & 0xFF);
                if (st > kStanceWar) st = kStanceWar;
                // The authored PENDING row (war[1] = +0x4BF), the row
                // 0x6DDE60 commits (e.g. the election task's reset).
                std::uint8_t pend =
                    static_cast<std::uint8_t>((d.war[1] >> (8 * j)) & 0xFF);
                if (pend > kStanceWar) pend = kStanceWar;
                g.pending_stance[j] = pend;
                if (j == i) {
                    // The SELF byte is not filler — it is the anchor
                    // every rival's quiet-week decay reads (0x6DD950
                    // @0x6DDAE4; the scenario loader keeps the authored
                    // word, the setup 0x6CBE10 never runs on scenario
                    // loads). No book seed / display mirror for self.
                    g.stance[j] = st;
                    g.stance_aggr[j] =
                        static_cast<std::uint8_t>((d.war[3] >> (8 * j)) & 0xFF);
                    continue;
                }
                g.stance[j] = st;
                g.hostility[j] = kStanceAnchor[st];
                // +0x81E is ctor-zero on a scenario load. The first
                // 0x6DD950 pass therefore reads the authored row as a rise: a
                // band-0 gang halves it and the ladder lands on Peace. Measured
                // in retail Scene1: 232 -> 116, every AI stance 1
                // after the first pass, from a War opening.
                g.hostility_snapshot[j] = 0;
                // +0x4C7 aggression bytes ship stale ("12/7 mixes ...
                // rewritten from stances by the first weekly
                // pass") — applied verbatim, exactly like retail's loader.
                g.stance_aggr[j] =
                    static_cast<std::uint8_t>((d.war[3] >> (8 * j)) & 0xFF);
                // Diplomacy-page display mirror (relation matrix).
                if (relations_.size() == n * n && j < n)
                    relations_[i * n + j] = relation_display_code(st);
            }
            // Reserve funds +0x518 -> the AI planner spend cap (+0x518 is
            // the same slot the weekly finance pass maintains).
            g.ledger.ai_budget = d.reserve_cash;
            // The 6 budget dwords @+298 ARE the armory stocks +0x32C..+0x340
            // (row 7: Scene1 g0 = 2,10,3,3,6,3), read in order by the
            // gang loader 0x4474A0 (@0x4475E2..@0x447669). S28:
            // each word holds one gun code (the hire 0x6D8D10 L39-L56, the dispatch
            // arming 0x6DBFE0 L905-L960, cmd27 0x683270): +0x32C twin pistols (10),
            // +0x330 pistol (9), +0x334 shotgun (2), +0x338 rifle (1), +0x33C tommy
            // (3), +0x340 the bombs (kArmoryBomb). So each lands on that gun's
            // slot (gun_armory_slot); the load used to write word 203 + k into slot
            // k, so twin pistols read as pistols, rifles as a sedan, tommies as
            // bombs. The other slots start empty.
            static constexpr int kStockWordSlot[6] = {
                kArmoryTwinPistols, kArmoryPistol, kArmoryShotgun,
                kArmoryRifle,       kArmoryTommy,  kArmoryBomb};
            if (armories_.size() >= (i + 1) * kArmorySlots)
                for (int s = 0; s < 6; ++s)
                    armories_[i * kArmorySlots +
                              static_cast<std::size_t>(kStockWordSlot[s])] =
                        d.budgets[static_cast<std::size_t>(s)];
        }
    }
    // ---- [/gang-AI/diplomacy] ---------------------------------------------
    bind_stock_rackets();
    bind_stock_hosts();
    compute_power_share();   // Scenario start (0x654C50 @0x6565AE)
    rebase_news_digest();    // The world-side week digest
    return true;
}

// The stock gang protection rackets. Section 12
// step 1's OptId #2 is the cell+0x30 RACKET word (0x42E520 this[12]; vt+0xB0
// 0x526560 returns it; vt+0x60 0x61FCA0 "protected by gang g" tests cell+0x07
// in 1..10 and [word + 248] == g). Each id resolves (0x4022FC -> 0x664E30,
// entity by id) to a GangCommand — a sections 6-9 AO2 base id — and the
// racket gang is that command's +248 byte (stock: its section index, pinned
// by tests/test_ownership.cpp). Retail keeps no per-cell racket LEVEL: the
// demand/extortion paths read the racket gang's block tier byte
// block+0x79+g raw (0x4DD9C0 L119/L177, 0x4C9820 L44), which the recode
// stamps onto Cell::racket_level (2 on every stock block). The stream write
// is DIRECT — no Cell_SetOccupier install runs, so no 0x5260EA block-centre
// reveal: the knownness the binding implies is the authored cell nibble
// (Lot-pack byte 0, 0x5243B0), which carries the racket gang's bit on every
// stock racket cell (Scene1 434/434) and the block-centre bit on 8 of 434 —
// hence the bind sets the own-cell bit only and runs after finalize_load()'s
// install-replay seeds. Secondary 3/9 cells forward +0xB0 to their master
// (0x6B78B0 through cell+0x6C), so a word on one would be shadowed (none in
// stock). Scenario dialect only (saves keep the occupier-bit path above).
void World::bind_stock_rackets() {
    const auto& links = extras_.cell_links;
    const auto& gd = extras_.gang_detail;
    if (!grid_ || !links.ok || !gd.ok) return;
    for (const goc::data::Section12CellLink& l : links.links) {
        if (!l.has_racket) continue;
        int g = -1;
        for (const goc::data::GangDetail& d : gd.gangs)
            if (d.boss.id == l.racket_id) {
                g = d.gang_index;
                break;
            }
        if (g < 0 || g > 3 || static_cast<std::size_t>(g) >= gangs_.size())
            continue;   // unresolved id / out-of-range +248 byte
        Cell* c = grid_->at_mutable(l.fine_col, l.fine_row);
        if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
        const auto* tiers =
            grid_->block_prot_levels(l.fine_col / 5u, l.fine_row / 5u);
        c->racket_gang = static_cast<std::int8_t>(g);
        c->racket_level = tiers ? (*tiers)[static_cast<std::size_t>(g)] : 0;
        c->known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
    }
}

// Section 12's OptId #1 is the cell+0x2C occupier that
// vt+0xA8 (0x525700) returns. On a gang's front it names the gang's tag-28 owner
// (the live Scene1 read at (112,91): host tag 28, wage 97, gang 0), and 0x627A20
// then earns the business its income instead of the bare running cost.
void World::bind_stock_hosts() {
    const auto& links = extras_.cell_links;
    const auto& gd = extras_.gang_detail;
    if (!grid_ || !links.ok || !gd.ok) return;
    auto& all = entities_.all_mutable();
    for (const goc::data::Section12CellLink& l : links.links) {
        if (!l.has_occupier) continue;
        Cell* c = grid_->at_mutable(l.fine_col, l.fine_row);
        if (!c || !c->is_business() || c->master_col != 0xFFFF ||
            c->master_row != 0xFFFF)
            continue;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.id != l.occupier_id || e.kind != EntityKind::Person) continue;
            if (e.source_section >= 6 && e.source_section <= 9 && e.raw_tag == 28 &&
                e.gang >= 0) {
                c->runner_gang = static_cast<std::int8_t>(e.gang);
                c->runner_entity = static_cast<std::uint32_t>(i) + 1;
            }
            break;
        }
    }
}

// Install a procedurally generated city (core/map/city_gen output). The
// generator produces the same in-memory model the scenario parse phase does;
// this entry then runs the identical post-load bind tail, so every sim
// system (economy, justice, traffic, orders) operates on the generated city
// exactly as it would on an authored one (deep-RE 16 §8: both paths converge
// on one runtime representation).
bool World::load_generated(CityGrid&& grid, data::EconState&& econ,
                           std::vector<GangDef>&& gangs,
                           std::vector<Entity>&& entities,
                           const VictoryInfo& victory,
                           const std::array<int, 4>* garage_seed) {
    // v24 generation identity: an explicit garage vector (a save's recorded
    // counts) overrides whatever gang_detail a previously loaded scenario
    // left in extras_ — the wave-13 topology-drift source (see finalize_load).
    if (garage_seed)
        garage_seed_override_ = *garage_seed;
    else
        garage_seed_override_.reset();
    // A generated city has no scenario file. Whatever scene this World held
    // before (a menu session boots Scene1 first) left its capture in extras_, and
    // finalize_load seeds the section-22 officials and the garages from it: the city
    // took Scene1's 24 judges and attorneys at Scene1's courthouse cell and Scene1's
    // garage stock, so its store differed from a --new-game boot of the same seed.
    // The mayor's and the F.B.I. head's posts are section 2's as well (official_post:
    // col -1 here), and so are the chiefs' (E1-8: JusticeSystem::clear keeps them,
    // because World::load sets them ahead of that clear).
    extras_ = data::ScenarioExtras{};
    official_post_ = {OfficialPost{}, OfficialPost{}};
    justice_.set_chief_post(0, -1, -1);
    justice_.set_chief_post(1, -1, -1);
    spy_records_.clear();   // No authored spies on a generated city
    free_men_records_.clear();   // S24: nor a section 5
    reporter_org_records_.clear();   // Citygen spawns its own (below)
    reporter_records_.clear();
    synth_rail_fleet_ = true;   // generated cities get the equivalent stock
    hoods_used_.fill(0);        // fresh city: all 40 named hoods available
    for (auto& b : hof_base_) b.fill(0);   // W19-3: no authored career bases
    hof_lifetime_legal_.fill(0);
    hof_lifetime_illegal_.fill(0);
    career_stamp_ = 0;
    // No authored latches / names; mgr[201] computes at first use.
    news_latch_.fill(0);
    news_authored_boss1_.fill(0);
    for (auto& nm : news_boss_names_) nm = {};
    news_city_blocks_ = 0;
    news_lead_ = NewsLead{};
    news_late_lead_ = NewsLead{};
    news_front_page_ = NewsLead{};
    news_justice_lead_ = NewsLead{};
    news_law_lines_.clear();
    news_crime_lines_.clear();
    news_book_.clear();
    news_week_bosses_.fill(0);
    top_six_ = TopSix{};   // Empty until the first rollover
    grid_ = std::move(grid);
    gangs_ = std::move(gangs);
    victory_ = victory;
    // Review 2026-11 the New Game "Businesses" value (the app stages
    // DEFAULT_TERRITORY on victory.starting_blocks) — 0x6566A0's per-gang
    // racket grant around each HQ (city_gen grant_starting_businesses; it
    // skips what the generator's warm-up churn converted, so the retail
    // step-29 order holds). RNG-free: every load topology agrees.
    grant_starting_businesses(*grid_, gangs_, victory.starting_blocks);
    // (1): citygen step 18 (0x654C50, 065/00654C50.txt
    // L533-570) builds one class-35 newspaper org per newspaper POI and
    // sets its office (+0xCC/+0xCE) to the first cell of the POI block's
    // interior 3x3 — rows i = 1..3 outer, cols n = 1..3 inner (block[i +
    // 5n]) — whose vt+0x20 is 3 and which has no master (a master itself):
    // +0xCC = n + 5bx, +0xCE = i + 5by. The kind-139 settle_buy key then
    // matches all four. Reduction: the recode's generator hands World no
    // POI table, so the newspaper blocks are the blocks holding a kind-139
    // (Newspaper) business master, in block row-major order; the org's
    // attitude pair keeps the neutral 128s (0x6EFA50's seed is unread).
    newspaper_orgs_.clear();
    for (const auto& at : scan_newspaper_offices(*grid_)) {
        NewspaperOrg org;
        org.office_col = at.first;
        org.office_row = at.second;
        newspaper_orgs_.push_back(org);
    }
    entities_.clear();
    for (const Entity& e : entities) entities_.add(e);
    // Depot anchors: the generator parks each gang's depot at its HQ.
    depot_anchor_.fill(DepotAnchor{});
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        if (gangs_[g].depot.col != 0xFFFF) {
            depot_anchor_[g] = {static_cast<std::int16_t>(gangs_[g].depot.col),
                                static_cast<std::int16_t>(gangs_[g].depot.row)};
        }
    }
    econ_state_ = std::make_unique<goc::data::EconState>(std::move(econ));
    economy_ = std::make_unique<Economy>(*econ_state_);
    // Game_SetupNewCity 0x654C50 closes its city build with the
    // ownership census 0x669390 (L1432) — the generator zeroes the owned
    // words, so the starting holdings count from week 1. (A scenario load
    // keeps its authored section-1 words until the first weekly census.)
    run_ownership_census();
    finalize_load();
    // S25: 0x654C50 runs the recruitment-site supply 0x661160 while it builds the city
    // (sub_4012F8 at L1351, the LABEL_275 arm), so a generated city has its free men from
    // the start; a scenario saves the supply's placement in section 5 instead. The
    // recode ran it first at the week-0 rollover: week 0's Recruit sweeps found nobody.
    (void)run_recruit_supply();
    compute_power_share();   // Scenario start (0x654C50 @0x6565AE)
    rebase_news_digest();    // The world-side week digest
    return true;
}

// Rail mover bind (W19-1), shared by finalize_load and the GOCS loader. The
// authored +388 line bytes ride along when the store's tag-8 fleet is the
// s14 one (the stale-extras guard: a generated city keeps whatever scenario
// loaded before it in extras_, so counts must agree before the bytes bind).
void World::rebind_rail() {
    if (!grid_) return;
    std::vector<std::uint8_t> lines;
    if (extras_.traffic.ok) {
        lines.reserve(extras_.traffic.el_trains.size());
        for (const auto& t : extras_.traffic.el_trains)
            lines.push_back(t.line);
    }
    std::size_t tag8 = 0;
    for (const Entity& e : entities_.all())
        if (e.kind == EntityKind::Vehicle && e.raw_tag == 8) ++tag8;
    if (tag8 != lines.size()) lines.clear();
    rail_.bind(entities_, *grid_, lines);
}

// (sweep A1 / A4 / A5, B1 / B7, C5 / C7). The app builds one World and loads
// every game into it (game/app.cpp; Session calls load / load_generated), so a member
// that no load path rebuilds carries the last game into the next. Each of these reads
// as it does on a fresh World once this has run.
void World::reset_session_state() {
    // A1: the rivals' planner. The opening plan (World::advance) is due again
    // and starts from no task tree and the ctor's read of each rival (0x6DEC60: the
    // income task id 56, empty lists). A GOCS load that follows puts its own trees and
    // ids back, and advance() skips the plan when it finds a tree.
    opening_plan_checked_ = false;
    for (GangStrategy& s : strategies_) s = GangStrategy{};
    for (auto& row : intel_)
        for (RivalIntel& in : row) in = RivalIntel{};
    ai_attack_notes_.clear();
    // A1: the street look's "alive last tick" latch re-latches from the store it
    // finds (run_street_looks sizes it); the bark queue is the last game's street.
    look_alive_prev_.clear();
    street_look_barks_.clear();
    raid_barks_.clear();   // RAID-TICK: the sound-12 queue is the last game's too
    // A4: a lieutenant's area is keyed by an entity index of the old store.
    lieutenant_areas_.clear();
    // Gang +0x27C, the people up for recruitment, hold indices of the old store
    // too, and a new game's command starts with an empty list (0x6CAB20). They stayed the
    // last game's, so the new game's first turn released them (0x6D6070 L89-L107) onto
    // its reserve city+0x124 (r4_a1 / r4_a2 read it once RIDER-POOL moved game X).
    for (auto& l : recruit_lists_) l.clear();
    // A5: the death marks are per slot of the old store; the backup squads hold
    // its indices (the weekly upkeep that clears them does not run in every world).
    death_marked_.clear();
    backup_squads_.clear();
    backup_dirty_ = false;
    // A5: the police registry. seed_police_duty rebuilds it, but seed_police_cars
    // runs ahead of it and parks the backup cars round the department HQ it reads
    // from police_stations_: the last game's stations, on a World that had one.
    police_stations_.clear();
    police_duty_.clear();
    police_pulled_.clear();
    police_details_.clear();
    // The grid sits in one std::optional for the World's life, so a new city has the
    // old city's address, and the movers know a new grid by its pointer (set_grid).
    // MovementSystem::bind takes no grid: its pedestrian walk cache stayed the last
    // city's, so the load bound agents by the old map and every walk after it read
    // the old map's pavements. Handing each mover no grid first drops the caches.
    movement_.set_grid(nullptr);
    traffic_.set_grid(nullptr);
    driving_.set_grid(nullptr);
    // The systems whose own bind / clear keeps part of the last game (each is
    // rebuilt from the store further down, so a fresh object loses nothing):
    //   rail_      the private run-start LCG, the tram queue counter and the
    //              train's run words (GOCS v26 / v30);
    //   meetings_  the next meeting id;
    //   orders_    the week its cell order flags were last cleared (a new
    //              game's week 0 then read as a week change and cleared the
    //              scene's flags on the first tick), the fight alternator and
    //              the bout records (GOCS v40 / v60).
    // What the app set on the order system is carried over; set_world and the
    // meetings' telemetry sink are re-seated by finalize_load.
    rail_ = RailSystem{};
    meetings_ = MeetingSystem{};
    meetings_.set_crime_table(crime_table_);   // U7: the crew prune's manpower column
    {
        const bool close_combat = orders_.close_combat();
        orders_ = OrderSystem{};
        orders_.set_close_combat(close_combat);
        orders_.set_crime_table(crime_table_);
    }
    // A5: the pages of the last game's closed week.
    for (auto& row : stance_lagged_) row.fill(kStanceCeaseFire);
    news_death_lines_.clear();
    // A5: the person-brain alternator (city+0x86F8, ctor 0) and the sim stream, so a
    // scene starts the same whatever the process ran before it. The retail-save
    // overlay and the GOCS loader then set the stream their own way, as before.
    heavy_phase_ = false;
    rng_->seed(kBootSeed);
}

// The shared post-load bind tail (scenario load + generated new game).
void World::finalize_load() {
    reset_session_state();   // Ahead of every draw and every bind below
    week_ = 0;
    // Rebase against the scheduler's lifetime tick count (it is never reset), so a
    // reload doesn't instantly roll phantom weeks from the previous scenario's ticks.
    week_tick_base_ = scheduler_.tick_count();
    last_week_ = WeeklyReport{};
    outcome_ = Outcome::None;
    // Fresh sessions boot into the working week; the GOCS v12 loader
    // restores a saved planning halt + held plans after this.
    phase_ = GamePhase::Working;
    week_plans_.assign(gangs_.size(), WeekPlan{});
    // Scenario boots run at the EconomyTables ctor default 100% regardless of the
    // section-25 economy byte: only the sandbox path (sub_654C50) writes city+0xA04
    // ([fix]). The 0/1/2 -> 80/100/120 mapping applies
    // when a sandbox mode exists.
    economy_strength_ = 100;

    // (sec. 8): a stock scene's road traffic is section 14 and
    // nothing else (0x450F80 never runs 0x53B0A0): live retail Scene1 keeps 52
    // cars and 59 vans on its lanes, where the old top-up (written before
    // section 14 was parsed, 1 car per 25 lane cells) gave 587. Only a
    // generated city seeds them, BEFORE the sim systems bind. The count is
    // deterministic per grid so the save loader's entity-count check holds.
    if (synth_rail_fleet_) TrafficSystem::spawn_ambient(entities_, *grid_, *rng_);

    // Driver-based vehicle model (deterministic, RNG-free; must precede the
    // binds — it appends entities): the staged gang garages (gang+0x19C,
    // seeded from the sections 6-9 stock vehicle counts). The ambient cars
    // drive themselves (AMBIENT-DRIVERS, below).
    // Garage stock source (v24 generation identity): the explicit override
    // wins when set — for a GENERATED city, extras_.gang_detail is whatever
    // the previously loaded scenario left behind (a menu session boots
    // Scene1 first -> stock 8/9/10/2 = 29 cars; a CLI --new-game session
    // has none -> min-2 = 8), so the same seed grew a 21-entity-different
    // store per topology and a save only re-loaded under its writing
    // topology (the wave-13 v0.13.132 filed caveat). A v24 save records
    // the vector; the regeneration chain passes it back through
    // load_generated so the rebuilt store matches the file byte-for-byte.
    {
        std::vector<int> garage(gangs_.size(), 0);
        if (garage_seed_override_) {
            for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
                garage[g] = (*garage_seed_override_)[g];
        } else if (extras_.gang_detail.ok) {
            for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
                garage[g] = static_cast<int>(
                    extras_.gang_detail.gangs[g].vehicles.size());
        }
        // G2B (W5.4 (c), GOCS v88): a generated city's garage is 0x6CC190's starting cars,
        // Constants[6] model-0 cars a gang (victory_.starting_vehicles; a v88 save's
        // identity vector repeats it), with no staged minimum, and the planner's +0x19C
        // count is that list. A pre-v88 generated city and a scenario keep the staged rule.
        const bool starting_cars = synth_rail_fleet_ && victory_.starting_vehicles >= 0;
        if (starting_cars && !garage_seed_override_)
            for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
                garage[g] = gangs_[g].active ? victory_.starting_vehicles : 0;
        // Y4 (GEN-ROSTER-B (3), GOCS v93): parked by 0x6161E0's spiral from the HQ.
        DrivingSystem::seed_gang_garages(entities_, *grid_, gangs_, garage,
                                         starting_cars ? 0 : 2, starting_cars,
                                         starting_cars && victory_.starting_cars_at_hq);
        if (starting_cars)
            for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
                gangs_[g].garage_vehicles = garage[g];
        // AMBIENT-DRIVERS (GOCS v96): no driver per ambient car (retail's 0x53B0A0
        // makes none). The slot and the cars a pre-v96 writer seeded a driver for, kept for
        // the save loader's v96 arm, which lines up and drops that block.
        legacy_driver_slot_ = entities_.size();
        legacy_driver_cars_ = DrivingSystem::legacy_driver_cars(entities_, *grid_);
        // S27: the planner's garage count is the list the gang loader filled. Retail's
        // 0x4474A0 (thunk 0x402306) reads each gang's vehicle list (sections 6-9: a u32
        // count, then a tag byte per vehicle, 12 -> a 0x164 van, 13 -> a 0x168 car, read by
        // vt+0x20) and appends every one to the garage +0x19C (@0x448D9F), which the binding
        // 0x6D4690 (L815-L833) draws a car from for a team refused -2 / -3 before it sets the
        // need flag +0x58C. The recode spawned the cars and left the count at 0, so every
        // gang's first -2 set +0x58C and task 46 (0x4B79B0) ran from the first plan: g2's
        // weeks 4-6 46 > GainMoney {5000} > Extort batches, which no retail tree holds (C5,
        // C8; Scene1's g2 has 10 cars). Scene1: 8 / 9 / 10 / 0 (g3's two seeded cars are the
        // staged minimum). A generated city keeps the staged count (no loader's list).
        if (!synth_rail_fleet_ && !garage_seed_override_ && extras_.gang_detail.ok)
            for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
                gangs_[g].garage_vehicles = garage[g];
    }
    // Ride (ledger2 row 5): park the raid-squad police-car fleet
    // at the precincts. MUST run here — with the ambient/garage cohorts,
    // BEFORE the sim systems bind — because it appends entities (the movement
    // agent + traffic/driving per-entity vectors are sized at bind time; the
    // save loader recreates this POSITIONAL cohort identically). The precinct
    // anchors are the police officer stacks, present in the store before the
    // binds; seed_police_duty (below) keys the station registry to the same
    // stacks.
    seed_police_cars();

    // Rail cohort (W19-1): the stock scenes' 4 parsed tag-10 carriages (the
    // s14 walk gives them no position — they trail the master), and on the
    // generated path the whole equivalent fleet (train
    // leftover; scenario loads — incl. degraded ones without s14 — never
    // synthesize). Deterministic + RNG-free, appended at the STORE TAIL
    // after every other spawner so a pre-v26 save's positional records
    // still line up once the loader's rail-deficit arm erases exactly this
    // cohort (save_state.cpp — the police-fleet precedent).
    RailSystem::spawn_stock(entities_, *grid_, synth_rail_fleet_);

    // W20 — the s22 AUTHORED OFFICIALS cohort (W19-9's "s22 doors" premise
    // RE-ADJUDICATED): section 22 is not door data. Three corpus lineages
    // converge on the two ACTOR lists being the city's OFFICIALS pools —
    // (a) tag-21 objects are OfficialPersons: ElectionRace_Begin 0x4BCD00
    // enrolls candidates from the world list the weekly step-23 replenish
    // tops to Constants row 1 = 12 = "number of judges" ("the candidate
    // pool is the judges pool"), and
    // Official_WeeklyReset 0x487310 notifies the courts/police managers
    // from the +0x70 dword block (coverage_03); (b) tag-22 is the
    // "FBI-module twin" person class (coverage_04, Person22); (c) every
    // stock scene ships EXACTLY 12+12, parked at the courthouse cell
    // (Scene1: fine 106,32 = type-8 civic kind 1), with authored
    // APPEARANCE ROWS (w0 < 1632) — person outfits, not door art. The
    // recode already replenishes judges (tag 21) / attorneys (tag 22)
    // weekly to the same Constants targets with synthetic ids
    // (weekly_replenish): this cohort seeds the AUTHORED initial pool so
    // fresh sessions carry the file's officials (ids, appearances, park
    // cell) and the replenish finds the bench full. Appended at the tail
    // like the rail cohort; the save loader's count-deficit arm withdraws
    // it when a pre-W20 file's positional store lacks it (that session
    // keeps its own serialized synthetics). SETTLED the +0x70
    // fields: the tag-21 16-byte block = the judge's
    // PER-GANG CASELOAD dwords (+0x70+4g, bumped by the least-loaded court
    // assignment, cleared by the judge's own weekly 0x487310 when neither
    // the police docket +0xF8 nor the FBI docket +0x138 holds a case
    // naming him — the recode's live-court-crime count IS that load, no
    // separate field needed); the tag-22 byte (+0x70, authored 140..253)
    // = the PROSECUTOR'S SKILL read by the verdict roll 0x484670
    // (seeded into Entity::stealth below; minted attorneys roll
    // 128 + rng%128 = the retail randomize's rand-202 draw).
    if (extras_.doors.ok) {
        const auto seed_official = [&](const goc::data::DoorRecord& dr,
                                       std::uint8_t tag) {
            if (dr.base.fine_col >= grid_->fine_width() ||
                dr.base.fine_row >= grid_->fine_height())
                return;
            Entity e;
            e.id = dr.base.id;
            e.kind = EntityKind::Person;
            e.raw_tag = tag;
            e.source_section = 22;
            e.gang = -1;
            e.fine_col = dr.base.fine_col;
            e.fine_row = dr.base.fine_row;
            e.sub_x = dr.base.sub_x;
            e.sub_y = dr.base.sub_y;
            e.sprite_row = dr.base.sprite_row;
            e.facing = dr.base.facing;
            e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
            e.anim_id = actions_table_
                            ? actions_table_->anim_for(0, e.action)
                            : 16;   // the stand row (citygen precedent)
            // The tag-22 authored byte (+0x70, 140..253) IS the
            // prosecutor's SKILL — the verdict roll 0x484670 reads it
            // @0x48476E as the leading caseStrength term (correction).
            // Carried in the professional-skill slot the
            // justice verdict reads; judges carry no skill byte (their
            // authored trailing u8 at +0x80 has no recovered reader, and
            // the retail judge randomize never writes it).
            if (tag == 22) e.stealth = dr.extra;
            // The stream's per-gang attitude pair (+0x18 / +0x1C).
            for (std::size_t g = 0; g < 4; ++g) {
                e.attitude_hostility[g] = dr.base.hostility[g];
                e.attitude_fear[g] = dr.base.fear[g];
                e.attitude_crime[g] = dr.base.crime[g];
            }
            entities_.add(e);
        };
        for (const auto& dr : extras_.doors.doors21) seed_official(dr, 21);
        for (const auto& dr : extras_.doors.doors22) seed_official(dr, 22);
    }

    // The press walkers, the cohort before the spies (source 0xF9). A stock scene authors 8
    // per org in section 5's L4; citygen's org update spawns 8 at the office (0x6EFA50).
    reporters_.clear();
    {
        const auto add_walker = [&](std::size_t oi, Entity e) {
            e.kind = EntityKind::Person;
            e.raw_tag = 25;
            e.source_section = ReporterPatrol::kReporterSource;
            e.gang = -1;
            e.anim_set = ReporterPatrol::kAnimSet;   // 0x702710 L76
            ReporterPatrol::Walker w;
            w.entity_index = static_cast<std::uint32_t>(entities_.size());
            w.org = static_cast<std::uint8_t>(oi);
            entities_.add(e);
            reporters_.add_walker(w);
        };
        if (!reporter_org_records_.empty()) {
            // Live, Scene1: each org's +204, and its walkers, are on a newspaper's
            // master, not the file's Pos6. The area stays the file's, a quadrant, so an org
            // can cross the city. What moves them after the load was not traced.
            const auto offices = scan_newspaper_offices(*grid_);
            for (std::size_t oi = 0; oi < reporter_org_records_.size(); ++oi) {
                const goc::data::MobileRecord& orec = reporter_org_records_[oi];
                ReporterPatrol::Org o;
                const bool scanned = oi < offices.size() && offices[oi].first >= 0;
                o.office_col = scanned ? offices[oi].first : orec.office_col;
                o.office_row = scanned ? offices[oi].second : orec.office_row;
                o.home_col = orec.home_col;
                o.home_row = orec.home_row;
                o.w = orec.area_w;
                o.h = orec.area_h;
                o.area = orec.area_bits;
                reporters_.add_org(o);
                if (oi >= reporter_records_.size()) continue;
                for (const goc::data::MobileRecord& m : reporter_records_[oi]) {
                    if (m.fine_col >= grid_->fine_width() || m.fine_row >= grid_->fine_height())
                        continue;
                    Entity e;
                    e.id = m.id;
                    e.fine_col = static_cast<std::uint16_t>(o.office_col);
                    e.fine_row = static_cast<std::uint16_t>(o.office_row);
                    e.sub_x = 48;
                    e.sub_y = 48;
                    e.sprite_row = m.sprite_row;
                    e.facing = m.facing;
                    e.frame = m.frame;
                    e.detail = m.detail;
                    e.anim_id = m.anim_id;
                    goc::data::apply_person_bytes(e, m);
                    for (std::size_t g = 0; g < 4; ++g) {
                        e.attitude_hostility[g] = m.hostility[g];
                        e.attitude_fear[g] = m.fear[g];
                        e.attitude_crime[g] = m.crime[g];
                    }
                    add_walker(oi, e);
                }
            }
        } else {
            std::uint32_t next_id = 0x7E000000u;
            for (std::size_t oi = 0; oi < newspaper_orgs_.size(); ++oi) {
                const NewspaperOrg& n = newspaper_orgs_[oi];
                ReporterPatrol::Org o;
                o.office_col = n.office_col;
                o.office_row = n.office_row;
                o.home_col = n.office_col;   // 0x6EFA50 L25-28
                o.home_row = n.office_row;
                reporters_.add_org(o);
                if (n.office_col < 0) continue;
                for (int k = 0; k < 8; ++k) {
                    Entity e;
                    e.id = next_id++;
                    e.fine_col = static_cast<std::uint16_t>(n.office_col);
                    e.fine_row = static_cast<std::uint16_t>(n.office_row);
                    e.sub_x = 48;
                    e.sub_y = 48;
                    add_walker(oi, e);
                }
            }
        }
        if (!reporters_.walkers().empty())
            entities_.set_press_cohort(reporters_.walkers().front().entity_index,
                                       reporters_.walkers().size());
    }

    // The tag-36 HQ-patrol spies (section-5 L2; 3 per stock
    // scene) - the LAST load-time cohort (source 0xFA), appended after the
    // officials so a pre-v51 save's positional store lines up once the
    // loader's spy arm withdraws exactly this cohort. A generated city has
    // none: its bootstrap (0x654C50) runs the keeper on week 0, which
    // spawns 3 (0x663480; spawned spies are runtime 0xFE entities).
    spies_.clear();
    for (const goc::data::SpyRecord& r : spy_records_) {
        const goc::data::MobileRecord& m = r.base;
        if (m.fine_col >= grid_->fine_width() || m.fine_row >= grid_->fine_height())
            continue;
        Entity e;
        e.id = m.id;
        e.kind = EntityKind::Person;
        e.raw_tag = 36;
        e.source_section = SpyPatrol::kSpySource;
        e.gang = -1;
        e.fine_col = m.fine_col;
        e.fine_row = m.fine_row;
        e.sub_x = m.sub_x;
        e.sub_y = m.sub_y;
        e.sprite_row = m.sprite_row;
        e.facing = m.facing;
        e.frame = m.frame;
        e.detail = m.detail;
        e.anim_id = m.anim_id;
        goc::data::apply_person_bytes(e, m);
        for (std::size_t g = 0; g < 4; ++g) {
            e.attitude_hostility[g] = m.hostility[g];
            e.attitude_fear[g] = m.fear[g];
            e.attitude_crime[g] = m.crime[g];
        }
        SpyPatrol::Spy s;
        s.entity_index = static_cast<std::uint32_t>(entities_.size());
        s.wp_index = static_cast<std::uint16_t>(r.wp_index & 3);
        s.slot = r.slot;
        s.b98 = r.b98;
        s.b99 = r.b99;
        s.b9a = r.b9a;
        for (std::size_t k = 0; k < 4; ++k)
            s.wp[k] = SpyPatrol::Waypoint{r.wp[k].col, r.wp[k].row, r.wp[k].sub_x,
                                          r.wp[k].sub_y};
        entities_.add(e);
        spies_.add(s);
    }
    if (synth_rail_fleet_ && spy_records_.empty() && rng_)
        (void)spies_.keeper(entities_, gangs_, *grid_, *rng_, 0);

    // S24: section 5's free men, the last cohort (GOCS v65 withdraws it
    // from an older store). 0x450F80 builds each L6 man (0x4BED80 tag 26, 0x75C450 tag 27,
    // 0x6F1AC0 tag 29) at his file cell and appends him to the city's reserve city+0x124
    // (0x434960 @0x453BC8); L5's hoods go on city+0x64 (0x45C670 @0x453AAC). All stand with
    // bits 15 and no employer (+0x74 = 0): free persons here (gang -1), whom a Recruit
    // sweep can list. The supply 0x661160 does not run on a scenario load; Scene1's 73 L6
    // men are its saved placement. The recode built none, so week 0's Recruit orders found
    // nobody and the hires came a week late.
    reserve_list_.clear();   // S26: city+0x124 starts with the cohort's L6 men
    hood_mints_.clear();     // No minted hood in a fresh store
    destroyed_.clear();      // S26: no tombstones in a fresh store
    for (const goc::data::MobileRecord& m : free_men_records_) {
        if (m.fine_col >= grid_->fine_width() || m.fine_row >= grid_->fine_height()) continue;
        Entity e;
        e.id = m.id;
        e.kind = EntityKind::Person;
        e.raw_tag = m.tag;
        e.source_section = kFreeMenSource;
        e.gang = -1;
        e.fine_col = m.fine_col;
        e.fine_row = m.fine_row;
        e.sub_x = m.sub_x;
        e.sub_y = m.sub_y;
        e.sprite_row = m.sprite_row;
        e.facing = m.facing;
        e.frame = m.frame;
        e.detail = m.detail;
        e.anim_id = m.anim_id;
        e.stealth = m.stealth;
        e.intimidation = m.intimidation;
        e.firearms = m.firearms;
        e.business = m.business;
        e.organisation = m.organisation;
        goc::data::apply_person_bytes(e, m);
        for (std::size_t g = 0; g < 4; ++g) {
            e.attitude_hostility[g] = m.hostility[g];
            e.attitude_fear[g] = m.fear[g];
            e.attitude_crime[g] = m.crime[g];
        }
        entities_.add(e);
        // S26: the L6 men are appended to the reserve city+0x124 (0x434960 @0x453BC8);
        // L5's hoods go on city+0x64 (0x45C670 @0x453AAC), which the supply never walks.
        if (m.city_reserve)
            reserve_list_.push_back(static_cast<std::uint32_t>(entities_.size()));
    }
    rebuild_hood_list();   // S27: L5's hoods on city+0x64 (0x45C670 @0x453AAC)

    // Movement: bind outdoor persons to the ambient wander system.
    movement_.set_grid(&*grid_);
    movement_.set_actions(actions_table_);
    movement_.set_traffic(&traffic_);   // road-crossing kerb waits (USER-PED)
    traffic_.set_hold_probe(&driving_);   // stationary-sweep gate (SG5-01)
    driving_.set_traffic(&traffic_);      // M3b: ambient trip targets (claims)
    movement_.bind(entities_);

    // Civilians: the population director drives the tag-16 wander loop
    // (everyone departs once the sim runs).
    civilians_.bind(entities_, *grid_, movement_);

    // Vehicles: typed cars drive the directed road lanes.
    traffic_.bind(entities_, *grid_);

    // Driver journeys: pair the hidden drivers with their cars.
    driving_.bind(entities_, *grid_);
    driving_.heal_parked_gang_cars(entities_);   // fresh boot: berths legal

    // Rail movers (W19-1): trams + the viaduct train.
    rebind_rail();

    // Orders: police walk beats around their stations (the stock scenes'
    // pre-authored orders are exactly police patrols).
    orders_.bind(entities_);
    justice_.clear();
    witnesses_.clear();
    justice_.set_crime_table(crime_table_);
    justice_.set_constants(constants_);
    justice_.set_gang_commands(gang_boss_index1_);   // CLASS30-READERS
    // The FBI zeal byte fbi+0x04. A scene without a section 10 (the
    // generated cities) takes the 0x4F3CE0 distribution 128 + rand%80 on a
    // PRIVATE LCG seeded from the gangs' HQ cells — the snitch-roll
    // precedent below: a main-stream draw at scene build would shift every
    // downstream boot roll. (Retail's sandbox path is unsettled — the base
    // ctor 0x5F1960 leaves dept+4 untouched; documented reduction.) load()
    // overwrites this with the authored section-10 byte.
    {
        std::uint32_t zseed = 0x46424921u;
        for (std::size_t g = 0; g < gangs_.size(); ++g)
            zseed ^= static_cast<std::uint32_t>(
                         (gangs_[g].hq_col * 131 + gangs_[g].hq_row * 31 + 7)) *
                     static_cast<std::uint32_t>(g + 1);
        Msvc1998Rng zr(zseed ? zseed : 1u);
        justice_.fbi().zeal = static_cast<std::uint8_t>(128 + zr.below(80));
    }
    meetings_.clear();
    raid_squads_.clear();   // transient (staging note)
    telegram_feed_.reset_live();   // A fresh scene's empty inbox
    boss_convicted_ = false;
    boss_chair_ = false;
    lost_election_ = false;
    politics_ = PoliticsState{};
    // Every scene starts with the tag-32 mayor org (city[169]) —
    // the scenario's section-5 tail carries it with its authored +0x70
    // election counter (flag = 1 in every shipped file); a generated city
    // builds a fresh org whose ctor 0x4C2E20 seeds the counter to 4
    // (citygen step 22).
    politics_.mayor_org = true;
    politics_.mayor_counter = 4;
    if (!synth_rail_fleet_ && extras_.mayor_org)
        politics_.mayor_counter =
            static_cast<std::int32_t>(extras_.mayor_counter);
    // The attitude pair is rolled on the first running tick
    // (police_scene_build), with the constants and the opponents byte wired.
    mayor_ = CivicSentiment{};
    police_scene_built_ = false;
    seed_official_persons();
    seed_police_chief();         // / S16
    audit_week1_ = {};
    snitch_week1_ = {};
    // Roll each gang's snitch person (the retail HQ-patrol
    // informant, ctor 0x630B30): quality = rand%3+1, attitude channels
    // from the CIVILIAN Constants pairs (the person-base rolls). The
    // rolls run on a PRIVATE LCG seeded from the gang's HQ cell — NOT the
    // main stream: consuming main-stream draws at scene build would shift
    // every downstream boot roll (the population replenish's placement
    // retries change how many spawns land) and break positional
    // store-compat with saves written by earlier builds (found live in
    // the wave-13 smoke: a v22 fixture refused with a 21-entity store
    // drift). Deterministic per scene either way; serialized in v23
    // (pre-v23 loads keep these scene-build rolls).
    for (std::size_t g = 0; g < snitch_.size(); ++g) {
        auto& sn = snitch_[g];
        std::uint32_t seed = 0x534E4954u ^ static_cast<std::uint32_t>(g * 977);
        if (g < gangs_.size())
            seed ^= static_cast<std::uint32_t>(gangs_[g].hq_col * 131 +
                                               gangs_[g].hq_row * 31 + 7);
        Msvc1998Rng srng(seed ? seed : 1u);
        sn.quality = static_cast<std::uint8_t>(1 + srng.below(3));
        const int hr = data::constant_or(
            constants_, data::GameConstants::kCivilianHostilityRange, 130);
        const int hb = data::constant_or(
            constants_, data::GameConstants::kCivilianHostilityBase, 20);
        const int fr = data::constant_or(
            constants_, data::GameConstants::kCivilianFearRange, 100);
        const int fb = data::constant_or(
            constants_, data::GameConstants::kCivilianFearBase, -20);
        sn.hostility = static_cast<std::int16_t>(
            hb + static_cast<int>(srng.below(
                     static_cast<std::uint32_t>(hr > 0 ? hr : 1))));
        sn.fear = static_cast<std::int16_t>(
            fb + static_cast<int>(srng.below(
                     static_cast<std::uint32_t>(fr > 0 ? fr : 1))));
    }
    straight_weeks_ = 0;
    prev_human_crimes_ = 0;
    // Track every gang's designated boss (first tag-31): the human one is
    // the LoseKilled latch; the AI ones feed the weekly succession pass
    // ([gang-AI] 0x6D1410 — boss dead/convicted collapses the gang).
    // load() overrides these with the authored sections 6-9 bosses right
    // after this tail returns ([scenario/victory lane]).
    rebind_boss_latches();
    {
        OrderWorldContext ctx;
        ctx.grid = &*grid_;
        ctx.store = &entities_;
        ctx.gangs = &gangs_;
        ctx.econ = econ_state_ ? &*econ_state_ : nullptr;
        ctx.combat = combat_tables_;
        ctx.cart = cart_table_;
        ctx.armories = &armories_;
        ctx.recruit_lists = &recruit_lists_;   // S23: gang +0x27C
        ctx.reserve_list = &reserve_list_;     // S26: city+0x124
        ctx.civilians = &civilians_;           // S34: the Collect's door point
        // DOOR-ANCHOR-B: 0x4C6A10 at a position, for the business execs.
        ctx.police_watch_at = [this](std::size_t i, int c, int r, int sx, int sy) {
            return look_police_watch_at(i, c, r, sx, sy);
        };
        ctx.newspaper_orgs = &newspaper_orgs_;   // (1)
        ctx.week = &week_;   // Join stamps
        ctx.justice = &justice_;
        ctx.politics = &politics_;
        ctx.mayor = &mayor_;   // Donate relief channel
        ctx.chief = &chief_;   // / S16: the lawyer's kind-41 bribe
        ctx.biz_ops = this;
        ctx.economy = economy_ ? &*economy_ : nullptr;
        ctx.constants = constants_;
        ctx.fire = &fire_;   // ---- fire system ----
        ctx.driving = &driving_;   // 0x4BFE00 far-travel car hook
        ctx.telemetry = &telemetry_;
        ctx.gang_command = &gang_boss_index1_;
        orders_.set_world(ctx);
    }
    meetings_.set_telemetry(&telemetry_);
    meetings_.set_gang_commands(gang_boss_index1_);   // CLASS30-READERS
    telemetry_ = SimTelemetry{};   // fresh scene: fresh event counters
    fire_.reset();   // ---- fire system ---- (fresh scene: no live fuses)
    // Pin the derived appearance registry to the PRISTINE scene stacks NOW
    // (SG5-02 root cause #2): the registry was a lazy first-use derivation,
    // so the timeline that kept playing derived it from a YOUNG grid while
    // a loaded world re-derived it from the current (churned/developed/
    // ruined) one — different appearance tables fed the weekly develop and
    // works re-rolls (content AND RNG-draw counts), silently forking every
    // busy-world replay at the next rollover. Deriving here makes it a
    // pure function of the SCENARIO — identical across every process,
    // load topology and save moment (the exact locations.dat registry,
    // when wired via set_appearance_registry, still wins inside
    // FireSystem::registry).
    if (grid_) (void)fire_.registry(*grid_);
    // Police staffing: the scenario stacks the
    // department roster inside the station buildings; only the beat
    // allocation patrols, the rest stays in as the response reserve.
    seed_police_duty();

    // Illegal premises: stock scenes bake one HQ Office per gang (types 2/4
    // cells ARE the 0x78 IllegalPremises objects — probe_premises.py).
    seed_premises_owners();

    // Knownness seeds (initial state): after every occupier/
    // premises binding above is in place. Week-0 result: the human knows the
    // HQ block + public buildings only — the retail week-0 "Unknown" city.
    seed_knownness();

    // Stats / relations / armory state. the human's PERSONNEL market
    // is his +0x27C list, which only his Recruit orders fill (0x4CF0A0, the list's one
    // sim writer; the supply 0x661160 mints its accountants, lawyers and hoods onto the
    // city's reserve city+0x124, @0x6617AB / @0x661E79 / @0x6629F4 / @0x662BC4).
    // The rolled pool is retired.
    legacy_hire_pool_n_ = 0;
    history_.clear();
    // The display mirror starts from the stance books in its one encoding
    // A generated city's books are already the 0x6CBE10 setup here,
    // and a scenario load's authored-matrix block overwrites this afterwards.
    const std::size_t gn = gangs_.size();
    relations_.assign(gn * gn, 0);
    for (std::size_t a = 0; a < gn; ++a)
        for (std::size_t b = 0; b < gn; ++b)
            if (a != b && b < gangs_[a].stance.size() && gangs_[a].active &&
                gangs_[b].active)
                relations_[a * gn + b] = relation_display_code(gangs_[a].stance[b]);
    armories_.assign(gn * kArmorySlots, 0);
}

// ---- scenario/victory lane --------------------------------------------------
// First-tag-31 designated-boss scan (store order). Fallback rule only: load()
// replaces the result with the authored sections 6-9 bosses when the exact
// gang walk is available; the GOCS loader re-runs this after erasing the
// roster cohort out of a pre-v11 file's world (save_state.cpp).
void World::rebind_boss_latches() {
    human_boss_index1_ = 0;
    gang_boss_index1_.fill(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < gangs_.size(); ++g)
        if (gangs_[g].human) { human = g; break; }
    const auto& all = entities_.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person) continue;
        if (all[i].raw_tag != 31) continue;
        const int g = all[i].gang;
        if (g < 0 || g > 3) continue;
        if (gang_boss_index1_[static_cast<std::size_t>(g)] == 0)
            gang_boss_index1_[static_cast<std::size_t>(g)] =
                static_cast<std::uint32_t>(i) + 1;
    }
    if (human < 4) human_boss_index1_ = gang_boss_index1_[human];
}
// ---- end scenario/victory lane -----------------------------------------------

// ---- retail-save runtime overlay (filed appliers) ---------------
// The world-side entry the v0.13.64 import lane filed for: everything the
// save-dialect parse captured but could not apply through public surfaces.
// Byte pointers; expected T3 fixture values in the oracle
// and tests/test_retailsave.cpp.
void World::apply_retail_overlay() {
    if (grid_) {
        // Week counter (s2 header +42 -> city[2405]): only the label moves;
        // the next rollover lands a full week later — exactly an import's
        // contract (the debug_set_week semantics the import glue used).
        const std::uint32_t wk = grid_->start_week();
        if (wk != 0 && wk < 100000) week_ = wk;
        // RNG reseed from the s2 header +0 word (the retail
        // load path reseeds its MSVC LCG from it — sub_46A940). The recode
        // reseeds AFTER the session build (load()'s deterministic spawn
        // rolls ride the boot stream), so PLAY begins from the authored
        // seed; F5-forward GOCS saves keep carrying the live stream state
        // through the v13 tail as before.
        rng_->seed(grid_->rng_seed());
    }
    const auto& gd = extras_.gang_detail;
    if (gd.ok) {
        std::size_t human = 0;
        for (std::size_t g = 0; g < gangs_.size(); ++g)
            if (gangs_[g].human) { human = g; break; }
        for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
            const goc::data::GangDetail& d = gd.gangs[g];
            // Election latches (+1227/+1228): winner + live campaigns.
            if (d.is_mayor) politics_.mayor_gang = static_cast<int>(g);
            if (d.runs_for_office) politics_.campaigning[g] = true;
            // Conviction latch (+1229): the human boss conviction is the
            // LosePrison latch; an AI boss conviction marks the designated
            // boss so the weekly succession pass runs the retail
            // eliminated-gang replacement (boss dead/CONVICTED/broke).
            if (d.convicted) {
                if (g == human) {
                    boss_convicted_ = true;
                } else if (gang_boss_index1_[g] != 0 &&
                           gang_boss_index1_[g] <= entities_.all().size()) {
                    entities_.all_mutable()[gang_boss_index1_[g] - 1]
                        .convicted = true;
                }
            }
            // weeksGoneStraight (+1256): the human counter feeds the
            // go-straight win threshold; the counter only accrues while
            // the mode is on, so a non-zero import restores the mode too.
            if (g == human && d.straight_weeks > 0) {
                straight_weeks_ = static_cast<int>(d.straight_weeks);
                politics_.straight[g] = true;
            }
            // Weekly ledger rows (+1264..+1296 = the gang+0x4F0 block in
            // lane order): seed the current week's
            // accumulators so the accountant page and the next finance
            // pass continue the retail session's half-written week
            // (T3 g0 oracle: [634,2880,0,805,0,0,541,541,0]).
            GangLedger& l = gangs_[g].ledger;
            l.legal_income = d.ledger[0];
            l.illegal_income = d.ledger[1];
            l.sales_income = d.ledger[2];
            l.wages_paid = d.ledger[3];
            l.purchases_paid = d.ledger[4];
            l.protection_paid = d.ledger[5];
            l.setup_paid = d.ledger[6];
            l.levy_base = d.ledger[7];
            l.levy_taken = d.ledger[8];
            // The +1324 "heat" block (identity): save
            // +1324..+1339 is the memory image of gang+0x52C — the 4-week
            // x 4-rival hostility-EVENT window, row-major (week rows 0..3
            // x rivals 0..3, row 0 = current week) — exactly
            // GangDef::hostility_window. All-zero by construction in
            // authentic retail saves (the +16 writer 0x462530 has no live
            // call site), so this is a correctness no-op there; a modded
            // file's non-zero window imports and echoes through the weekly
            // folds like a GOCS v14 load (ledger2 row 17).
            for (std::size_t wk = 0; wk < 4; ++wk)
                for (std::size_t rv = 0; rv < 4; ++rv)
                    gangs_[g].hostility_window[wk][rv] =
                        d.heat[wk * 4 + rv];
        }
    }
    // Section-18 graphs history: the 8 x 96 B weekly stats ring (one row =
    // 4 gangs x 6 i32 {money, territory, manpower, avgLoyalty, influence,
    // respect} — the per-gang row block at +0x18*g;
    // valid row count = mgr[200], oldest first — the ring shifts left when
    // full). The recode's graphs page plots one money series per gang, so
    // the applier carries the retail MONEY column (the weekly
    // Gang_ComputeWeeklyBudget rating — the series retail's own graphs
    // page plots); city gross/costs have no retail-row source and stay 0.
    const auto& rep = extras_.report;
    if (rep.ok && rep.mgr200 > 0) {
        history_.clear();
        const std::uint32_t rows = rep.mgr200 > 8 ? 8 : rep.mgr200;
        for (std::uint32_t r = 0; r < rows; ++r) {
            WeekStat s;
            const std::uint32_t back = rows - 1 - r;
            s.week = week_ >= back ? week_ - back : 0;
            s.gang_cash.resize(gangs_.size() < 4 ? gangs_.size() : 4);
            for (std::size_t g = 0; g < s.gang_cash.size(); ++g)
                s.gang_cash[g] =
                    rep.stats_rows[static_cast<std::size_t>(r)][g * 6 + 0];
            history_.push_back(std::move(s));
        }
    }
}

// Re-anchor the systems' pointers into this World (it is movable: grid_ and
// the inline members change address on move). Run at the top of every tick.
void World::reanchor_systems() {
    movement_.set_grid(grid_ ? &*grid_ : nullptr);
    movement_.set_traffic(&traffic_);   // inline member: re-anchor like grid_
    // The path roll's index store too. Only bind and the
    // GOCS load set it, so a World moved after either (the tests'
    // std::optional<World> returns) rolled its walkers' path salts off the
    // moved-from World's dead EntityStore until the next rebind (a weekly spawn's;
    // B6's per-index registration, never: the Release ASan tree then
    // showed the replay digests diverging, savestate_v14_mid_combat_window_echo_
    // replays and two more).
    movement_.set_seed_store(&entities_);
    traffic_.set_hold_probe(&driving_);
    driving_.set_traffic(&traffic_);
    traffic_.set_grid(grid_ ? &*grid_ : nullptr);
    civilians_.set_grid(grid_ ? &*grid_ : nullptr);
    civilians_.set_appearance(&appearance_);
    movement_.set_door_finder(&civilians_);    // S39: 0x564060's door scan
    driving_.set_grid(grid_ ? &*grid_ : nullptr);
    {
        OrderWorldContext ctx;
        ctx.grid = grid_ ? &*grid_ : nullptr;
        ctx.store = &entities_;
        ctx.gangs = &gangs_;
        ctx.econ = econ_state_ ? &*econ_state_ : nullptr;
        ctx.combat = combat_tables_;
        ctx.cart = cart_table_;
        ctx.armories = &armories_;
        ctx.recruit_lists = &recruit_lists_;   // S23: gang +0x27C
        ctx.reserve_list = &reserve_list_;     // S26: city+0x124
        ctx.civilians = &civilians_;           // S34: the Collect's door point
        // DOOR-ANCHOR-B: 0x4C6A10 at a position, for the business execs.
        ctx.police_watch_at = [this](std::size_t i, int c, int r, int sx, int sy) {
            return look_police_watch_at(i, c, r, sx, sy);
        };
        ctx.newspaper_orgs = &newspaper_orgs_;   // (1)
        ctx.week = &week_;   // Join stamps
        ctx.justice = &justice_;
        ctx.politics = &politics_;
        ctx.mayor = &mayor_;   // Donate relief channel
        ctx.chief = &chief_;   // / S16: the lawyer's kind-41 bribe
        ctx.biz_ops = this;
        ctx.economy = economy_ ? &*economy_ : nullptr;
        ctx.constants = constants_;
        ctx.fire = &fire_;   // ---- fire system ----
        ctx.driving = &driving_;   // 0x4BFE00 far-travel car hook
        ctx.telemetry = &telemetry_;
        ctx.telegrams = &telegram_feed_;   // Producer sink
        ctx.gang_command = &gang_boss_index1_;
        orders_.set_world(ctx);
    }
    // CLASS30-READERS: the class-30 readers' view of the boss latches.
    justice_.set_gang_commands(gang_boss_index1_);
    meetings_.set_gang_commands(gang_boss_index1_);
}

// One sim tick at `scale` (the tickScale byte city+0x16D8). advance() and
// debug_run_ticks both run this, so a test driven by the hook runs the game's tick:
// the hook used to carry its own copy, which had fallen behind (no press walkers, no
// ended-order hand-off, no go-straight effects, no chief strike, no works dressing,
// no backup pump, no crime-alert drain, no dead man's gun, and an order context
// without the week, the newspaper orgs or the gang commands). The caller anchors
// the systems first (reanchor_systems) and marks the tick's deaths after it.
void World::run_sim_tick(int scale) {
    using clock = std::chrono::steady_clock;
    // Heavy-phase alternator (city+0x86F8; sub_663EF0 @0x664313/0x664CEB:
    // flag==1 -> run the entity walk then clear it, flag==0 -> just set
    // it). Big-family persons (vt+0x4C: stride movement + wander brains)
    // therefore step every OTHER 30 ms tick (~16.7 Hz -> a 2 px walk
    // stride covers 96 px in ~2.88 s); small-family route movers
    // (cars/trains, vt+0x38) and the order pumps run EVERY tick.
    // Fast-
    // forward multiplies px per heavy step (tickScale), not the cadence.
    const bool heavy = heavy_phase_;
    heavy_phase_ = !heavy_phase_;
    const auto t0 = clock::now();
    if (heavy) civilians_.tick(entities_, movement_, &orders_, *rng_, scale);
    // The class-36 update 0x630F30 (heavy phase, after the
    // civilians - the relative order is a recorded reduction).
    if (heavy) spies_.tick(entities_, movement_, civilians_, &orders_, *rng_, scale);
    // S27: the hood Update's tail (0x6F22D0 L4068-L4093): city+0x64's free hoods roll their
    // errands (0x5D25A0); every other hood only steps.
    if (heavy) run_hood_wander();
    // The crimes filed since the last pass (0x6EFB60), then the orgs' update
    // 0x6EFCE0. Neither touches the main stream.
    if (heavy) {
        for (const CrimeEvent& c : justice_.crimes())
            if (c.serial >= reporters_.next_serial) {
                reporters_.next_serial = c.serial + 1;
                reporters_.report_crime(c.order_type, c.col, c.row);
            }
        reporters_.tick(entities_, movement_, civilians_, scale, [&](std::size_t i) {
            orders_.push_camera_cue(entities_.all()[i], i);
        });
    }
    const auto t1 = clock::now();
    const std::array<bool, 4> straight_before = politics_.straight;
    orders_.set_person_update(heavy);   // S32: the execs step with the movement (vt+0x4C)
    orders_.tick(movement_, entities_, *rng_, scale);
    for (const EndedOrder& eo : orders_.take_ended_orders()) street_look_order_ended(eo);
    // The order-side GoStraight executor only raises the flag;
    // the rest of 0x761CC0 (counter start + AI stance writes) runs here
    // on the same tick, so both entry paths are one behaviour.
    for (std::size_t g = 0; g < 4; ++g)
        if (politics_.straight[g] && !straight_before[g])
            go_straight_effects(g);
    const auto t2 = clock::now();
    if (heavy) movement_.tick(entities_, *rng_, scale);
    const auto t3 = clock::now();
    traffic_.tick(entities_, *rng_, scale);
    // 9d: the vehicle update's part stepper (0x611300
    // L157-190), every tick with the small-family movers.
    step_vehicle_aux();
    // Driver journeys + hidden-rider sync (after traffic so riders track
    // this tick's car positions; small-family cadence = every tick).
    driving_.tick(entities_, movement_, scale, &aux_table_, rng_.get());
    // Rail movers (W19-1): the tram fleet + viaduct train step at the
    // same small-family every-tick cadence (RNG-free, deterministic).
    if (grid_) rail_.tick(entities_, *grid_, scale);
    const auto t4 = clock::now();
    // ---- fire system ---- (projectile fuses -> blasts -> alerts, then
    // the alert drain converges police on the bomber "in the act").
    std::vector<WorksDressingEvent> works_dressing;
    std::vector<std::uint32_t> fire_fallen;   // SQUAD-HEAD-FALL: this tick's vt+0x30 deaths
    {
        FireContext fc;
        fc.grid = grid_ ? &*grid_ : nullptr;
        fc.entities = &entities_;
        fc.econ = econ_state_ ? &*econ_state_ : nullptr;
        fc.economy = economy_ ? &*economy_ : nullptr;
        fc.justice = &justice_;
        fc.gangs = &gangs_;   // the 0x4DE430 cascade's gang-host arm
        fc.mayor = &mayor_;   // Damage writer channel
        fc.telemetry = &telemetry_;
        fc.telegrams = &telegram_feed_;   // Msg_Dead
        fc.dressing = &works_dressing;   // W19-7 works-event dressing
        fc.movement = &movement_;        // Burning-run door
        fc.civilians = &civilians_;
        fc.fallen = &fire_fallen;
        fire_.tick(fc, *rng_, scale);
    }
    // SQUAD-HEAD-FALL: each Die the fire tick ran (the street bomb's walk, a
    // set-on-fire with no door) is a gang head's team arm too (0x4C7700 / 0x496FF0 ->
    // 0x4C8450), in the order the deaths fell: his first live man takes his order and men.
    // BURN-DEATH-KILL: the no-door set-on-fire's Die (0x5DC080 @0x5DC203) books
    // the death there and then (OrderSystem::book_die: Msg_Dead, the 0x43AB60 record unless
    // the blast filed it); the street bomb's walk starts a fall (0x5DB940 -> goal 4), booked
    // at the fall's end (0x5D2740 case 4) in the order system's choreography.
    for (const std::uint32_t f1 : fire_fallen) {
        orders_.head_fell(f1 - 1, entities_);
        if (f1 <= entities_.size() && !entities_.all()[f1 - 1].falling)
            orders_.book_die(f1 - 1);
    }
    // A chief struck this tick (or by an order's direct strike).
    if (const unsigned hits = justice_.take_chief_hits()) {
        for (int which = 0; which < 2; ++which)
            if (hits & (1u << which)) replace_chief(which);
    }
    // W19-7 drain (17 §4.7 steps 2-4, at the tick boundary): gawker
    // pedestrians spawn like the civilian replenish; gang survivors on
    // the footprint are SENT AWAY (ReturnToBase, the 0x43AB60 recode
    // analog — police/civilian walkers stay with their own directors,
    // documented reduction); tough occupants answer with the retail
    // tag-26 KillPerson reaction on the instigator.
    if (!works_dressing.empty()) {
        auto& wd_all = entities_.all_mutable();
        for (const WorksDressingEvent& ev : works_dressing) {
            switch (ev.kind) {
                case WorksDressingEvent::Kind::Gawkers:
                    for (int k = 0; k < ev.count; ++k) {
                        Entity g;
                        g.id = 0xFFE00000u +
                               static_cast<std::uint32_t>(
                                   entities_.size());
                        g.kind = EntityKind::Person;
                        g.raw_tag = 16;
                        g.source_section = 0xFE;   // runtime spawn
                        g.gang = -1;
                        g.fine_col = ev.cell_c;
                        g.fine_row = ev.cell_r;
                        g.sub_x = 48;
                        g.sub_y = 48;
                        // Mobile_init2's +0x24 roll runs
                        // first (0x5D1FB0 -> 0x4A4380 -> 0x5A2CD0);
                        // Then 0x460640's gender roll + 0x666CC0.
                        roll_minted_face(g);
                        bool picked = false;
                        if (appearance_.ready()) {
                            g.gender = static_cast<std::uint8_t>((rng_->next_u32() % 10u) >= 1u ? 1 : 2);
                            picked = pick_appearance(g, appearance_, *rng_);
                        }
                        if (!picked)
                            g.sprite_row = static_cast<std::uint16_t>(
                                rng_->next_u32() % 400u * 4u);
                        // A corpse (0x43AB60 + vt+0x90).
                        g.alive = false;
                        g.action = 13;
                        entities_.add(g);
                        telemetry_.count_kill(
                            static_cast<std::uint32_t>(entities_.size()),
                            ev.cause);
                    }
                    break;
                case WorksDressingEvent::Kind::Evacuate: {
                    if (ev.person_index1 == 0 ||
                        ev.person_index1 > wd_all.size())
                        break;
                    const Entity& p = wd_all[ev.person_index1 - 1];
                    if (!p.alive || p.gang < 0) break;
                    orders_.clear(ev.person_index1 - 1);
                    Order o;
                    o.kind = OrderKind::ReturnToBase;
                    o.flags |= kOrderAutoIssued;
                    orders_.assign(ev.person_index1 - 1, o);
                    break;
                }
                case WorksDressingEvent::Kind::ToughReaction: {
                    if (ev.person_index1 == 0 ||
                        ev.person_index1 > wd_all.size() ||
                        ev.perp_index1 == 0 ||
                        ev.perp_index1 > wd_all.size())
                        break;
                    const Entity& p = wd_all[ev.person_index1 - 1];
                    const Entity& perp = wd_all[ev.perp_index1 - 1];
                    if (!p.alive || !perp.alive) break;
                    orders_.clear(ev.person_index1 - 1);
                    Order o;
                    o.kind = OrderKind::KillPerson;
                    o.target_index1 = ev.perp_index1;
                    o.target_id = perp.id;
                    o.flags |= kOrderAutoIssued;
                    orders_.assign(ev.person_index1 - 1, o);
                    break;
                }
            }
        }
    }
    // ---- end fire system ----
    // Week-order meetings: check-ins, roster transfer, order release,
    // completion banking (machine). MEETING-CADENCE:
    // the mode machine is Person_Tick 0x4C3DD0 (the class-28 vt+0x4C) and the
    // +0x2A8 meetings' vt+0x10 walk sits in the same city+0x86F8 branch of
    // 0x663EF0 (L526-L540), so both step on the person-update tick only.
    if (heavy)
        meetings_.tick(entities_, orders_, movement_, gangs_,
                       grid_ ? &*grid_ : nullptr, ticks_per_week_, scale);
    // Police raid squads: the staggered pump
    // (travel/assemble/return) + the world-side execute step.
    pump_police_raid_squads(scale);
    run_held_release();   // RAID-RECLASS stage 3: the held commands' vt+0x138 (0x462F30)
    pump_police_backup(scale);
    drain_crime_alerts();
    // The death handler 0x6F84B0 (06F/006F84B0.txt L244-274)
    // destroys the dead man's gun — the employer gang's stock for his
    // +0xC4 code drops by one and the byte is zeroed. The recode's
    // death sites are spread over the order / fire / justice systems,
    // so the decrement is swept here on the same tick (reduction).
    reap_dead_weapons();
    // The seen-rival producer runs at the heavy (person-
    // brain) cadence; the builder pass drains every producer's raw
    // events into composed telegrams each tick (usually a no-op).
    if (heavy) run_seen_rival_scan();
    // The gang-member street look rides the same person-brain
    // cadence (core/sim/street_look.cpp).
    if (heavy) run_street_looks();
    run_telegram_builders();
    const auto t5 = clock::now();
    const auto secs = [](clock::time_point a, clock::time_point b) {
        return std::chrono::duration<double>(b - a).count();
    };
    tick_profile_.civilians += secs(t0, t1);
    tick_profile_.orders += secs(t1, t2);
    tick_profile_.movement += secs(t2, t3);
    tick_profile_.traffic += secs(t3, t4);
    tick_profile_.alerts += secs(t4, t5);
    ++tick_profile_.ticks;
}

// Test/debug hook: run N raw sim ticks. The same ticks advance() runs
// (run_sim_tick), with the systems anchored the same way. Not advance()'s: the game
// clock is not credited, so no week rolls over and no hash row is cut, and the
// first pump's own work (the police scene build, the rivals' opening plan) is not
// done here.
void World::debug_run_ticks(int n) {
    reanchor_systems();
    mark_death_cells(/*seed_only=*/true);   // Size the marks
    for (int i = 0; i < n; ++i) {
        run_sim_tick(1);
        mark_death_cells(/*seed_only=*/false);
    }
}

int World::advance(double real_dt_seconds) {
    // Pre-week planning halt (city+0x16E8 week-complete latch): while the
    // planning window is open the sim runs NOTHING — no scheduler pump, no
    // ticks, no backlog accrual. begin_working_week() releases the latch.
    // Halt-purity instrument (GOC_STATE_HASH + sim log): the parked
    // window must leave every save-image section byte-frozen at any pump
    // count / frame pace / wall time — a `halt:drift` row (with the pump
    // ordinal) fires the moment any section hash moves while ticks are
    // frozen, naming the leaking subsystem directly. Silent when pure.
    if (phase_ == GamePhase::Planning) {
        if (state_hash_rows_enabled() && sim_log_enabled()) {
            ++halt_pump_count_;
            const std::uint64_t now_hash = state_hash_combined();
            if (halt_hash_ == 0) {
                // First parked pump of this halt — a loaded planning
                // fixture restores the phase WITHOUT enter_planning(), so
                // the baseline row lands here (replay legs of one fixture
                // must print identical halt:base rows).
                char tag[48];
                std::snprintf(tag, sizeof(tag), "halt:base@pump%llu",
                              static_cast<unsigned long long>(
                                  halt_pump_count_));
                log_state_hash_row(tag);
                halt_hash_ = now_hash;
            } else if (now_hash != halt_hash_) {
                char tag[48];
                std::snprintf(tag, sizeof(tag), "halt:drift@pump%llu",
                              static_cast<unsigned long long>(
                                  halt_pump_count_));
                log_state_hash_row(tag);
                halt_hash_ = now_hash;
            }
        }
        return 0;
    }
    // Fixed-step accumulator discipline: the sim is a pure function of
    // (state, tick_count). Frame time decides only HOW MANY ticks run this
    // frame (the budget below); game time is credited per EXECUTED tick
    // (consume_tick inside the loop) and the weekly commit fires at the
    // EXACT crossing tick — never at the frame-batch boundary. Before this,
    // the whole batch ran ahead of the week check, so ticks landing after
    // the boundary but inside the same (load-dependent) batch executed with
    // pre-rollover state, ahead of the rollover's RNG draws, and the
    // heavy-phase alternator reset — same seed, different frame pacing,
    // diverging sims.
    const int budget = scheduler_.begin_pump(real_dt_seconds);
    // Original speed model: fast-forward keeps the
    // tick RATE constant and passes tickScale (city+0x16D8) into the per-tick
    // movement/anim updates. tick_count() advances by the multiplier per tick
    // (scaled time units), so weeks arrive multiplier-times faster wall-clock.
    // Re-anchor the grid pointer: World is movable and grid_ lives inline in a
    // std::optional, so its address changes on move.
    reanchor_systems();
    if (!police_scene_built_) police_scene_build();
    // Retail plans at the end of every planning window (0x7669D0,
    // phases 4-8), the first one included: at the first rollover of Scene1 the
    // rivals have already bought (g2 +0x500 = 16941), collected (+0x4F4 9345 /
    // 8695 / 16300) and extorted (g3 134 cells). The recode's rollover covers
    // every later window, so only the opening one runs here. A GOCS taken after
    // it carries the trees and skips this.
    if (!opening_plan_checked_) {
        opening_plan_checked_ = true;
        bool any_tree = false;
        for (const GangStrategy& s : strategies_) any_tree = any_tree || s.root;
        if (week_ == 0 && !any_tree) {
            run_weekly_gang_ai();
            run_supply_flows();
        }
    }
    mark_death_cells(/*seed_only=*/true);   // Size the marks
    // One weekly rollover (Game_WeeklyEconomicCommit 0x65FA00). Returns true
    // when the commit halted into the planning window — the caller stops
    // executing this frame's remaining tick budget ("one week per pump while
    // planning"). Runs at the exact crossing tick via the in-loop drain
    // below, so its position in the tick/RNG stream is frame-pacing-free.
    const auto roll_one_week = [&]() -> bool {
        week_tick_base_ += ticks_per_week_;
        ++week_;
        heavy_phase_ = false;   // weekly step 1 resets the alternator
                                // (0x65FA00: city[8638] = 0)
        // GOC_STATE_HASH: per-STAGE hash rows through the rollover (the
        // SG5-02 instrument's fine mode — the first differing stage names
        // the weekly pass where a replay forks).
        const bool hash_stages = state_hash_rows_enabled() && sim_log_enabled();
        const auto stage = [&](const char* tag) {
            if (hash_stages) log_state_hash_row(tag);
        };
        stage("wk:in");
        // The commands as the rollover found them (the week's
        // cat-6 records' 0x80 command flag) and a fresh rollover-local
        // cat-20 / cat-19 book for the succession pass to fill.
        news_week_bosses_ = gang_boss_index1_;
        news_book_.clear();
        // 0x65FA00 L156-203 (steps 6-7, after the step-5 broadcast)
        // - every block's +0x74 = 255*(+0x76)/max over the city's blocks.
        if (grid_) grid_->normalise_block_heat();
        // Weekly commit order per Game_WeeklyEconomicCommit 0x65FA00
        // (05_economy §1): business money (+churn) -> per-gang finance
        // core (remits + wages + levy) -> works/integrity pass -> depot
        // distribution + liquidation -> the report/justice/AI passes.
        run_weekly_economy();
        stage("wk:eco");
        // [gang-AI] Dead-AI-gang pass (0x6D1410) = weekly step 19: after
        // the business churn (17), before the gang money core (27).
        run_weekly_succession();
        stage("wk:succ");
        // The election tick 0x4BD310 (step L461) precedes the gang
        // finance cores (L478-485), and the campaign upkeep is a finance-core
        // stanza ahead of the levy (0x6CFB30 L1249-1262).
        run_weekly_election();
        stage("wk:elect");
        run_weekly_campaign_upkeep();
        // Each finance core's head weeklies open with the
        // order-result report (0x48E140 vt+0x160) that moves Collect /
        // Extort tills into the head's +0x180 box; the remit banks the box;
        // the core then classifies its rivals (0x6CFB30 @0x6D04DF).
        // AI-BUY-SETTLE: the same report walk (0x49B700) settles the AI Buys, from the
        // members' reports (0x4C7DE0 case 6) and the +0x258 book (case 6), ahead of the
        // planning that plants the kind-9 follow-ups and of the order recall (the
        // recode's 0x4C3AA0 delete). HUMAN-BUY-SETTLE: the human's Buys too, ahead of
        // the members' resets and delete_human_week_orders below.
        orders_.settle_week_buys(entities_);
        const auto takings_pre = run_weekly_takings_reports();
        // The members' weekly resets (0x460300: demand ratchet, loyalty step,
        // leave test) ahead of the finance cores. Retail's gang weekly
        // 0x6CFB30 calls every member's vt+0x50 at L956-L1228 and its pay
        // ladder (0x6D3D20) at L1248.
        // What the cores read from the resets: who is still on the lists. A
        // man who walks out is unlinked (0x6D87A0) before the L1247 member
        // count and the L1248 bill, so he is neither billed nor hit. The
        // raised demand is not read by the ladder (the bill is +0x7E).
        // What the resets read from the cores: the loyalty and the own-gang
        // hostility the PREVIOUS rollover's ladder left. A no-pay week's -48
        // is tested at the next rollover.
        // A head banks his box inside his own weekly (0x48E140 L262-L290)
        // ahead of its base reset (L1312), so run_weekly_crew_morale stages
        // every box on the gate as it stood before the ratchet (fix39b); the
        // finance pass's remit walk, after the resets, banks the tills. What
        // does not line up with retail: a man who walks out no longer banks
        // that week's till, and the till's underpaid test (+0x7E < +0x9A)
        // reads the demand this reset raised.
        run_weekly_crew_morale();
        delete_human_week_orders();
        stage("wk:morale");
        weekly_finance_pass(gangs_, entities_, grid_ ? &*grid_ : nullptr,
                            &politics_, &last_week_.gang_net,
                            &last_week_.gang_ledgers,
                            victory_.opponents_ai);
        run_weekly_income_classifier(takings_pre);
        // No lifetime banking here any more. The W19-3
        // premise ("+1264/+1268 never reset") was the misread —
        // 0x6D6860 @0x6D6AA2 and 0x6D6070 @0x6D624A zero the whole
        // +0x4F0..+0x510 block every week — so the HoF crime composite is
        // the +1248 high-water raised below + the live week's two lanes
        // (World::hof_crime_composite).
        // (0x6CFB30 L1298-1320, the finance core's tail — for all
        // four gangs: 0x65FA00 calls it unconditionally): the HoF fields
        // +1236/+1240/+1244/+1248 are weekly HIGH-WATER marks, raised to
        // max(blocks claimed), max(the +1320 member count — 0x6D8B80, the
        // live roster), max(the 0x6DD2A0 rating, post-levy), max(this
        // week's legal + illegal income +1264 + +1268). The 0x667DA0 scorer
        // adds each to its live metric. (Was: the authored s6-9 values,
        // frozen at load.) int32 fields, as retail.
        for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
            auto& hw = hof_base_[g];
            const auto raise = [](std::int32_t& f, std::int64_t v) {
                const auto v32 = static_cast<std::int32_t>(v);
                if (f < v32) f = v32;
            };
            raise(hw[1], grid_ ? grid_->claimed_blocks(static_cast<int>(g)) : 0);
            int members = 0;
            for (const Entity& e : entities_.all())
                if (e.kind == EntityKind::Person && e.alive &&
                    e.gang == static_cast<int>(g))
                    ++members;
            raise(hw[2], members);
            raise(hw[3], gang_wealth_rating(g));
            if (g < last_week_.gang_ledgers.size())
                raise(hw[4], last_week_.gang_ledgers[g].legal_income +
                                 last_week_.gang_ledgers[g].illegal_income);
        }
        stage("wk:fin");
        // SG4-05 soak-horizon fuse (QA harness knob, TEST-ONLY): an idle
        // human's fixed weekly burn structurally ends every unattended
        // long soak (Scene1: $29,450 at -$550/wk latches DEFEAT-BANKRUPT
        // at wk 55; generated defaults: ~wk 19) — before long-horizon
        // subjects like the election crossing can occur. With
        // GOC_SOAK_HUMAN_FLOAT=<dollars> in the environment (never a
        // settings.ini key — no player-facing surface), the rollover
        // floats the human treasury back up to the floor after the
        // finance pass, standing in for a human who at least pays the
        // bills. Deterministic (env constant per run); logged so digest
        // analyzers can subtract the float.
        {
            static const long long soak_float = [] {
                const char* v = nullptr;
#if defined(_MSC_VER)
                char buf[32];
                std::size_t len = 0;
                if (getenv_s(&len, buf, sizeof(buf),
                             "GOC_SOAK_HUMAN_FLOAT") == 0 &&
                    len != 0)
                    v = buf;
                return v ? std::strtoll(v, nullptr, 10) : 0ll;
#else
                v = std::getenv("GOC_SOAK_HUMAN_FLOAT");
                return v ? std::strtoll(v, nullptr, 10) : 0ll;
#endif
            }();
            if (soak_float > 0) {
                for (std::size_t g = 0; g < gangs_.size(); ++g) {
                    if (!gangs_[g].human || !gangs_[g].active) continue;
                    if (gangs_[g].cash < soak_float) {
                        sim_log("soak-fuse: human treasury floated "
                                "$%lld -> $%lld (GOC_SOAK_HUMAN_FLOAT)",
                                static_cast<long long>(gangs_[g].cash),
                                soak_float);
                        gangs_[g].cash = soak_float;
                    }
                    break;
                }
            }
        }
        // Weekly writers (W4 interrogation + W5 newspaper reveals):
        // retail walks the interrogation records inside the gang tick
        // 0x6CFB30 (= the finance core, just above) and builds the paper
        // weekly (0x596640); runs BEFORE the works pass so venues
        // completing construction this week are still active.
        run_weekly_knowledge();
        stage("wk:know");
        // ---- fire system ---- (13 §2.4 weekly burn pass, split around
        // the works countdown: pre = first-week footprint spread + the
        // ruins conversion for un-run blazing structures; post = the
        // 0x726670 state-3 completion re-roll + burn-end cleanup).
        {
            FireContext fc;
            fc.grid = grid_ ? &*grid_ : nullptr;
            fc.entities = &entities_;
            fc.econ = econ_state_ ? &*econ_state_ : nullptr;
            fc.economy = economy_ ? &*economy_ : nullptr;
            fc.justice = &justice_;
            fc.gangs = &gangs_;
            fc.mayor = &mayor_;   // Damage writer channel
            fc.telemetry = &telemetry_;
            fire_.weekly_pre_works(fc, *rng_);
            stage("wk:firepre");
            // S41 (SHOP-VACATE): the head of the same cell weekly 0x6272B0 - a dead
            // occupier is torn down (vt+0xAC(0) -> 0x525710: vacant, racket cleared,
            // closed 4 weeks).
            if (grid_) weekly_dead_occupier_teardown(*grid_, entities_);
            if (grid_) weekly_works_pass(*grid_, gangs_, &last_week_.gang_net);
            // S36 (b.1): the cell weeklies' 0x527640 racket stanza - an
            // unserved racketed keeper's fear of the owner -5 - reading this week's
            // order flags (retail clears them after, 0x663A00 @L760; the recode at the
            // order system's first tick of the new week).
            if (grid_) keeper_fear_decay(*grid_);
            // W19-8: the same tick's racket-tier attitude drift, once a week.
            if (grid_) keeper_racket_tier_drift(*grid_);
            // Then 0x527640's state-3 arm on a civilian master (after its racket
            // stanza): the teardown (vt+0xF0 -> the null arm) and the raze bit 0x80.
            fire_.weekly_ruins_mark(fc);
            stage("wk:works");
            // Warehouse weekly slot (0x52D330 class dispatch — type-6
            // cells skip the legal works stanza and run their own pass:
            // kind-152 income lane + crate installments).
            // Before the depot pass so the counting flush reaches the
            // inbox pools ahead of distribution (fix-wave lane A staged
            // one-liner, v0.13.5).
            if (grid_)
                weekly_warehouse_pass(*grid_, gangs_, entities_,
                                      economy_ ? &*economy_ : nullptr,
                                      &last_week_.gang_net);
            // FLAG-100: every master's weekly (vt+0x18 from the 0x557A40 block
            // walk) steps its flag word: the gang branches of 0x6272B0 / 0x52D330 /
            // 0x55F270 and the base weekly 0x527640 alike (premises: weekly_premises_cell).
            if (grid_)
                for (Cell& c : grid_->cells_mutable())
                    if (c.master_col == 0xFFFF && c.master_row == 0xFFFF && !c.premises &&
                        c.type >= 1 && c.type <= 10)
                        cell_weekly_flags(c);
            // FLAG-100: the block pass's destroyed-cell test (0x557A40 ->
            // 0x557AF0) on a master whose flag byte is negative, after its weekly.
            // the burnt masters 0x527640 marked go to the fire's ruins conversion first.
            fire_.weekly_ruins_raze(fc);
            weekly_raze_pass();
            stage("wk:wh");
            fire_.weekly_post_works(fc, *rng_);
            stage("wk:firepost");
        }
        // ---- end fire system ----
        weekly_depot_pass(gangs_, grid_ ? &*grid_ : nullptr,
                          econ_state_ ? &*econ_state_ : nullptr,
                          &last_week_.gang_net);
        stage("wk:depot");
        // The levy arrears settlement (the election tick + campaign upkeep
        // run ahead of the finance core, above).
        run_weekly_politics();
        stage("wk:pol");
        // The one-week-lagged stance snapshot the diplomacy page's
        // rival arrow reads ("the opponent's setting updates one week
        // late"). Taken after the AI weekly wrote this week's
        // books... this snapshot is what the NEXT week's page shows.
        for (std::size_t g = 0; g < 4 && g < gangs_.size(); ++g)
            for (std::size_t r = 0; r < 4; ++r)
                stance_lagged_[g][r] = gangs_[g].stance[r];
        // Step 22 (0x660B70) runs before the justice weeklies
        // (steps 25-26).
        run_weekly_entity_sweep();
        run_weekly_justice();
        // The 0x65FA00 vehicle list walk's re-seat 0x615B90
        // closes every part of every road vehicle (the doors gang riders
        // left open).
        if (aux_table_.ready())
            for (Entity& v : entities_.all_mutable())
                if (aux_vehicle(v)) aux_reseat(v, aux_table_);
        stage("wk:jus");
        run_weekly_straight_check();   // (0x6CFB30 L860-864)
        run_weekly_person_upkeep();    // (0x460300 step 5)
        // The FBI gang-suspicion engine 0x4F5860 per gang (0x65FA00
        // L483-489, after the finance cores and the FBI weekly) — its op
        // record and pressure feed NEXT week's FBI plan, as in retail.
        justice_.fbi_gang_suspicion_weekly(gangs_, last_week_.gang_ledgers,
                                           entities_, victory_.opponents_ai);
        // The ownership census 0x669390 = 0x65FA00 step 29, right
        // after the finance cores (27) and the FBI weekly (28): next week's
        // money ticks price their Market Share off this count.
        run_ownership_census();
        // Step 30's list +0x27C vt+0x50 — the tag-15 keepers'
        // 0x5A40E0 witness clear (slots / codes / pending; no notices).
        witnesses_.weekly_reset();
        // The vt+0x34 walk over the cars (0x65FA00 @0x66043D).
        movement_.weekly_stop_reroll(entities_, *rng_);
        traffic_.weekly_stop_reroll(entities_, *rng_);
        run_weekly_gang_ai();
        run_supply_flows();   // 0x7669D0 phase 8
        stage("wk:ai");
        run_weekly_population();
        stage("wk:pop");
        compute_power_share();   // Step 38 (0x6608E0 @0x660609)
        rebuild_top_six();       // Step 39 (0x5C4C20 @0x408A7B)
        push_week_stat();
        // No weekly pool roll (retail has none; see World::load).
        stage("wk:pool");
        const Outcome before_eval = outcome_;
        if (outcome_ == Outcome::None) outcome_ = evaluate_weekly_outcome();
        // The week's paper lead from the +1260 milestone run (the
        // paper builds after the commit, off this week's stats row).
        run_weekly_news_milestones();
        // The Deaths section off the same closed-week death book
        // (the telemetry reset below empties it: retail's
        // 0x437D70 clears the whole event log at every week end).
        run_weekly_news_deaths();
        // (the timing half): the ledger snapshot + weekly reset are
        // 0x6D6860 @0x6D6AA2 / 0x6D6070 @0x6D624A, run by the post-rollover
        // phased driver 0x7669D0 — AFTER the whole commit (works, warehouse,
        // depot, the report), not inside the finance core. So this
        // rollover's later postings (works / warehouse installments, depot
        // sales, the AI weekly's buys) belong to THIS week's block, show on
        // its report, and are zeroed UNLEVIED (the next levy only sees next
        // week's postings). The finance core's report rows (taken at the
        // levy, read by the HoF raise / FBI engine / news above) are
        // refreshed here with the closed block; launder_pool / pay_level /
        // ai_budget persist as before.
        for (std::size_t g = 0; g < gangs_.size(); ++g) {
            if (g < last_week_.gang_ledgers.size())
                last_week_.gang_ledgers[g] = gangs_[g].ledger;
            gangs_[g].ledger.reset_week();
        }
        // Weekly digest: the "[sim]" channel's one-line summary of
        // the completed week + a per-gang standing row (cash / members /
        // blocks / stance book) — greppable soak telemetry.
        if (sim_log_enabled()) {
            // The population column (alive civilians = persons
            // outside every gang) joins the week header.
            int civilians = 0;
            std::vector<int> members(gangs_.size(), 0);
            for (const Entity& e : entities_.all()) {
                if (e.kind != EntityKind::Person || !e.alive || e.custody)
                    continue;
                if (e.gang >= 0 &&
                    static_cast<std::size_t>(e.gang) <
                        static_cast<std::size_t>(members.size()))
                    ++members[static_cast<std::size_t>(e.gang)];
                else
                    ++civilians;
            }
            sim_log("week %u: kills %d arrests %d convictions %d fires %d "
                    "rackets %d defections %d | drafts %d crew-drops %d "
                    "| pop %d | outcome %d",
                    week_, telemetry_.wk_kills, telemetry_.wk_arrests,
                    telemetry_.wk_convictions, telemetry_.wk_fires,
                    telemetry_.wk_rackets, telemetry_.wk_defections,
                    telemetry_.wk_drafts, telemetry_.wk_crew_drops,
                    civilians, static_cast<int>(outcome_));
            // SG4-02 remit-chain observability: the week's racket counter
            // activity — serves (till transfers) + $ moved, refusals
            // (till short of demand -> backlog) and extort shakedown $.
            sim_log("  remit: collect serves %d take $%lld refusals %d | "
                    "shakedowns $%lld",
                    telemetry_.wk_collect_serves,
                    telemetry_.wk_collect_take,
                    telemetry_.wk_collect_refusals,
                    telemetry_.wk_shakedown_take);
            for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
                const GangDef& gd = gangs_[g];
                if (!gd.active) {
                    // Eliminated gangs keep a tombstone row
                    // instead of silently vanishing from the standings.
                    if (gd.elim_week > 0)
                        sim_log("  g%zu '%s' ELIMINATED week %u", g,
                                gd.name.c_str(), gd.elim_week);
                    continue;
                }
                sim_log("  g%zu '%s'%s $%lld members %d blocks %d "
                        "stance %u%u%u%u hostility %u/%u/%u/%u%s",
                        g, gd.name.c_str(), gd.human ? " (human)" : "",
                        static_cast<long long>(gd.cash), members[g],
                        grid_ ? grid_->claimed_blocks(static_cast<int>(g))
                              : 0,
                        gd.stance[0], gd.stance[1], gd.stance[2],
                        gd.stance[3], gd.hostility[0], gd.hostility[1],
                        gd.hostility[2], gd.hostility[3],
                        (g < 4 && politics_.campaigning[g])
                            ? " campaigning"
                            : "");
                // observability: the closed week's money lanes
                // (ledger block) — where the cash went.
                if (g < last_week_.gang_ledgers.size()) {
                    const GangLedger& l = last_week_.gang_ledgers[g];
                    sim_log("    lanes legal %lld illegal %lld sales "
                            "%lld | wages %lld buys %lld prot %lld "
                            "setup %lld | levy %lld net %lld pay %u",
                            static_cast<long long>(l.legal_income),
                            static_cast<long long>(l.illegal_income),
                            static_cast<long long>(l.sales_income),
                            static_cast<long long>(l.wages_paid),
                            static_cast<long long>(l.purchases_paid),
                            static_cast<long long>(l.protection_paid),
                            static_cast<long long>(l.setup_paid),
                            static_cast<long long>(l.levy_taken),
                            static_cast<long long>(l.net()),
                            l.pay_level);
                }
            }
            // (QA round 4): the journey-abort cause breakdown rides
            // the weekly digest (cumulative, like the app's [driving]
            // line) so soaks can attribute the abort rate without a debug
            // build. GATED under GOC_DRIVE_DEBUG: the counters reset on
            // bind() and are not serialized, so an always-on row would
            // print lower counts on the loaded leg of an A/B replay
            // compare and re-open the zero-divergence contract the
            // v14 save just closed (save-lane cross note, v0.13.37).
            if (DrivingSystem::debug_enabled())
                sim_log(
                    "  journeys %d/%d/%d (done/aborted/started) causes "
                    "rider-lost %d car-lost %d walk-overdue %d "
                    "trip-overdue %d walk-unroutable %d stale %d "
                    "recalled %d",
                    driving_.journeys_completed, driving_.journeys_aborted,
                    driving_.journeys_started,
                    driving_.abort_causes[DrivingSystem::kAbortRiderLost],
                    driving_.abort_causes[DrivingSystem::kAbortCarLost],
                    driving_.abort_causes[DrivingSystem::kAbortWalkOverdue],
                    driving_.abort_causes[DrivingSystem::kAbortTripOverdue],
                    driving_.abort_causes
                        [DrivingSystem::kAbortWalkUnroutable],
                    driving_.abort_causes[DrivingSystem::kAbortStaleIds],
                    driving_.journeys_recalled);
            // GOC_STATE_HASH=1: per-subsystem save-image hashes on the
            // digest (the SG5-02 diff-driven instrument) — an A/B replay
            // leg pair diffs these rows and the first differing column
            // NAMES the leaking subsystem. Same opt-in contract as the
            // journeys row: fidelity pins never see it unless asked.
            if (state_hash_rows_enabled()) log_state_hash_row("wk");
        }
        // QA7-01 [tperf]: weekly traffic-pass attribution dump (GOC_TPERF=1).
        // Two rows per week on STDOUT beside [perf] — never the sim_log
        // digest channel, so digest A/B compares stay byte-identical even
        // when the instrument is on. Row 1 = where the week's traffic time
        // went (sub-phase ms/tick + volume counters); row 2 = the state
        // sizes that could accumulate (car/queue/ped/person/journey/sweep).
        // Gated on the ENV specifically (not TrafficSystem::perf_enabled,
        // which tests can force): the dump RESETS the counters, and the
        // GOC_SOAK tutorial workload pin owns its own snapshot/reset ladder.
        static const bool tperf_dump = [] {
#if defined(_MSC_VER)
            std::size_t len = 0;
            getenv_s(&len, nullptr, 0, "GOC_TPERF");
            return len != 0;
#else
            return std::getenv("GOC_TPERF") != nullptr;
#endif
        }();
        if (tperf_dump) {
            const TrafficSystem::PerfCounters& tc = traffic_.perf_counters();
            const DrivingSystem::PerfCounters& dc = driving_.perf_counters();
            const double n = tc.ticks ? static_cast<double>(tc.ticks) : 1.0;
            const double ns =
                tc.sweep_calls ? static_cast<double>(tc.sweep_calls) : 1.0;
            int persons_alive = 0, persons_on_map = 0, vehicles = 0;
            for (const Entity& e : entities_.all()) {
                if (e.kind == EntityKind::Person) {
                    if (e.alive) ++persons_alive;
                    if (e.on_map()) ++persons_on_map;
                } else if (e.kind == EntityKind::Vehicle) {
                    ++vehicles;
                }
            }
            std::printf(
                "[tperf] wk %u ticks %lld | ms/tick cars %.3f peds %.3f "
                "drv %.3f sweep %.3f | pip calls %lld scans %lld tests "
                "%lld | px %lld cross %lld pick %lld resp %lld | blk ped "
                "%lld hw %lld flow %lld\n",
                week_, tc.ticks, tc.t_cars * 1000.0 / n,
                tc.t_peds * 1000.0 / n, dc.t_tick * 1000.0 / n,
                tc.t_sweep * 1000.0 / ns, tc.pip_calls, tc.pip_scans,
                tc.pip_tests, tc.px_applied, tc.cells_crossed,
                tc.pick_calls, tc.edge_respawns, tc.blk_ped, tc.blk_headway,
                tc.blk_flow);
            std::printf(
                "[tperf] wk %u state | cars %zu drv %zu q %zu maxage %d | "
                "peds-on-road %zu avg %.0f | persons %d/%d (alive/on-map) "
                "ents %zu veh %d | journeys %zu | sweep calls %lld marks "
                "%lld boxes %lld | plans %lld pops %lld jpx %lld jblk "
                "%lld\n",
                week_, traffic_.vehicle_count(), traffic_.driving_count(),
                traffic_.blocked_count(), traffic_.max_blocked_age(),
                traffic_.road_ped_count(), tc.peds_indexed / n,
                persons_alive, persons_on_map, entities_.size(), vehicles,
                driving_.active_journeys(), tc.sweep_calls, tc.sweep_marks,
                tc.sweep_boxes, dc.plan_calls, dc.plan_pops, dc.drive_px,
                dc.ped_blocks);
            traffic_.reset_perf_counters();
            driving_.reset_perf_counters();
        }
        telemetry_.reset_week();
        // The order-result nodes go with the rest of the event
        // log at every week end (0x437D70).
        // The paper 0x596640 runs at the week end, after the
        // rollover: the week digest, then - only when every earlier
        // generator left the +0x3BE8 lead slot empty (@0x597E65) - the era
        // fallback 0x59D4A0 draws `rand() & 7` on the shared stream (its
        // week counter city[2405] is non-zero after the first rollover).
        // The selection is frozen here: the printed headline reads it.
        close_front_page();
        orders_.clear_result_log();
        orders_.clear_seen_rival_log();   // the same 0x437D70
        orders_.close_news_week();   // The same 0x437D70
        // The same 0x602E80 (from the 0x5FDDB0 management-screen
        // entry) runs vt+0x2C(0) on every cell - the event bytes
        // and every block's +0x76 counter clear (+0x74 keeps its value).
        if (grid_) grid_->clear_event_flags();
        if (outcome_ != before_eval)
            sim_log("OUTCOME latched: %d at week %u",
                    static_cast<int>(outcome_), week_);
        // Pre-week planning: the whole rollover (economy -> justice ->
        // the AI weekly planners above) ran inside this halted window —
        // the AI gangs have planned/mustered their week. Park the sim
        // until the player commits with begin_working_week(). A latched
        // outcome skips the halt (the game-over reel owns the screen).
        if (planning_enabled_ && outcome_ == Outcome::None) {
            enter_planning();
            return true;   // one week per pump while planning
        }
        return false;
    };
    // A boundary already pending before any new tick (possible only when
    // ticks_per_week_ shrank while the clock was idle, or when one batch
    // crossed two boundaries and the first halted into planning) drains
    // first — tick-count space, so its placement is pacing-independent.
    bool halted = false;
    while (!halted && ticks_per_week_ > 0 &&
           scheduler_.tick_count() - week_tick_base_ >= ticks_per_week_)
        halted = roll_one_week();
    int executed = 0;
    for (int t = 0; t < budget && !halted; ++t) {
        // Credit game time for THIS tick only (accumulator -= one tick,
        // tick_count += live multiplier): the boundary check below compares
        // against a per-tick-exact clock.
        scheduler_.consume_tick();
        ++executed;
        const int scale = scheduler_.tick_scale();
        // The tick itself, the one body debug_run_ticks runs too. What is
        // advance()'s alone stays here: the clock credit above, the hash rows and the
        // week's rollover below.
        run_sim_tick(scale);
        // GOC_STATE_HASH mid-week cadence: one subsystem-hash row per 2,500
        // scaled units (~10/week at stock length), anchored on the WEEK
        // PROGRESS lattice so replay legs emit rows at identical sim
        // points — the first differing column names the leaking subsystem
        // (SG5-02 diff-driven method).
        if (state_hash_rows_enabled() && ticks_per_week_ > 0 &&
            sim_log_enabled()) {
            const std::uint64_t prog =
                scheduler_.tick_count() - week_tick_base_;
            constexpr std::uint64_t kHashStep = 2500;
            if (prog % kHashStep < static_cast<std::uint64_t>(scale)) {
                char tag[32];
                std::snprintf(tag, sizeof(tag), "p%llu",
                              static_cast<unsigned long long>(
                                  prog / kHashStep * kHashStep));
                log_state_hash_row(tag);
            }
        }
        // The weekly commit fires HERE, at the exact tick whose
        // scaled count crossed the boundary — never after the frame's whole
        // batch. WHICH sim work happens at a given tick (and where the
        // rollover's RNG draws + alternator reset land in the stream) is
        // now independent of how wall-clock batched ticks into frames.
        mark_death_cells(/*seed_only=*/false);
        while (!halted && ticks_per_week_ > 0 &&
               scheduler_.tick_count() - week_tick_base_ >= ticks_per_week_)
            halted = roll_one_week();
    }
    // Planning halt mid-budget: the sim parks NOW. The unexecuted budget was
    // never credited to the game clock (no phantom time), and the banked
    // wall-clock fraction is discarded so the parked window cannot burst on
    // release — matching the original's parked-sim-thread teardown.
    if (halted) scheduler_.drop_backlog();
    return executed;
}

// ---- pre-week planning phase (week_plan.h contract) ---------------------
// enter_planning = the sim thread parking itself at the rollover (§3:
// +0x16E8 latch + the +0x2F10 idle-ack; the weekly pipeline runs while
// parked). Speed drops to 1X — Game_WeeklyRollover 0x65FA00 step 4 resets
// city+0x16D8 to 1 (+ shadow) at every rollover outside attract mode.
void World::enter_planning() {
    if (phase_ == GamePhase::Planning) return;
    phase_ = GamePhase::Planning;
    scheduler_.set_speed_level(0);   // speed byte -> 1 (0x65FA00 step 4)
    if (week_plans_.size() != gangs_.size()) week_plans_.resize(gangs_.size());
    // instrument: seed the halt-purity baseline + emit the halt-entry
    // row (the commit-input state the parked window must preserve).
    halt_hash_ = 0;
    halt_pump_count_ = 0;
    if (state_hash_rows_enabled() && sim_log_enabled()) {
        log_state_hash_row("halt:in");
        halt_hash_ = state_hash_combined();
    }
}

// The "Begin the Working Week" commit (the 0x5EE370 dialog's YES +
// View_ExitCityPlanMode 0x738C50 clearing city[1466], which releases the
// parked sim and re-enters the week via 0x72BA90): every human gang's held
// plan releases through the same crew-rendezvous muster the AI planner
// uses — the meetings gather the crews and hand out the booked orders on
// assembly (release, flag 0x40) — then the sim resumes.
void World::begin_working_week() {
    if (phase_ != GamePhase::Planning) return;
    // R11-NOTES (2) (.2): the muster runs the order system
    // before any pump, so re-point the systems at this World first, as advance()
    // and the debug hooks do. A World moved after its last pump (the tests'
    // std::optional returns) otherwise mustered through the moved-from World's
    // dead order context. A no-op for the app's World, which never moves.
    reanchor_systems();
    // instrument: the commit-input state (everything the muster
    // reads) — replay legs of one fixture must print identical rows here
    // at ANY parked pump count / frame pace / wall clock.
    const bool hash_commit = state_hash_rows_enabled() && sim_log_enabled();
    if (hash_commit) log_state_hash_row("commit:in");
    if (week_plans_.size() != gangs_.size()) week_plans_.resize(gangs_.size());
    const auto& all = entities_.all();
    for (std::size_t g = 0; g < gangs_.size(); ++g) {
        if (!gangs_[g].human || !gangs_[g].active) continue;
        std::vector<CapturedOrder>& entries = week_plans_[g].entries;
        // 0x494410 arms the human's crews every week,
        // booked orders or none.
        if (entries.empty()) { arm_human_gang(g, {}); continue; }
        // Drop entries whose member died/left during planning; clear the
        // survivors' current orders so they attend the muster (the original
        // clears the leader's book + current order at meeting creation,
        // 0x4DC340 step 2).
        std::vector<CapturedOrder> planned;
        planned.reserve(entries.size());
        for (CapturedOrder& c : entries) {
            if (c.unit_index1 == 0 || c.unit_index1 > all.size()) continue;
            const Entity& e = all[c.unit_index1 - 1];
            if (e.kind != EntityKind::Person || !e.alive ||
                e.gang != static_cast<int>(g))
                continue;
            planned.push_back(c);
        }
        for (const CapturedOrder& c : planned)
            orders_.clear(c.unit_index1 - 1);
        // (0x48FF60 L387-561 — the weekly team schedule
        // commit, called per team from the human weekly 0x6D6860 and the AI
        // planner 0x6D4690): the team's compiled list +0x258 is rebuilt
        // from its book list +0x200 (each order copied into a 0x74 schedule
        // record, vtable off_77EA04), and every order WITHOUT the
        // weekly-repeat bit (+0x0C & 0x200) is unlinked from the book list
        // (onto the MRU free list +0x214, trimmed 5 -> 2). REPEAT orders
        // stay booked: next week's planning book opens with them, and the
        // next commit releases them again (the dead-member drop above and
        // the muster crew prune destroy the ones the lieutenant can no
        // longer man — ReadMe §IV).
        std::vector<CapturedOrder> kept;
        for (const CapturedOrder& c : planned)
            if (c.order.flags & kOrderWeeklyRepeat) kept.push_back(c);
        entries = std::move(kept);
        arm_human_gang(g, planned);
        if (!planned.empty()) muster_gang_orders(g, std::move(planned));
    }
    // After the teams' commits (0x6D6860 L117-L131) the human weekly frees
    // the men left on his +0x27C list (L132-L149).
    release_human_recruit_lists();
    phase_ = GamePhase::Working;
    // The released state (the human muster's own writes are tick-pure
    // functions of the commit-input row above). Reset the halt baseline so
    // the NEXT halt (rollover or loaded fixture) re-seeds it.
    if (hash_commit) log_state_hash_row("commit:out");
    halt_hash_ = 0;
    halt_pump_count_ = 0;
}

// Weekly justice pass: the department docket + court-case state
// machine + prisoner pass + FBI plan run in JusticeSystem::weekly_tick; then
// arrest dispatch pairs idle constables with wanted/arrest-on-sight persons.
// A human tag-31 GUILTY verdict is the GameOver_BossArrested (0x67C390)
// path — immediate LosePrison; the old ">= 40 weeks = chair" heuristic had
// no original counterpart (04 §11.1) and is retired.
void World::run_weekly_justice() {
    run_justice_weekly_core();
    // Then the FBI weekly's step 5 runs 0x4F6750 (the payroll
    // crackdown) and then 0x4F6220 (the raid planner's tail).
    run_fbi_payroll_crackdown();
    run_fbi_laundering_raids();
    run_police_raids();
    dispatch_arrests();
    police_weekly_upkeep();
}

// The JusticeSystem weekly and the World's bookkeeping of its outcome.
void World::run_justice_weekly_core() {
    justice_.set_grid(grid_ ? &*grid_ : nullptr);   // Racket branch
    // ESCORT-CAPTIVE-FBI-LIST: the F.B.I. details' weeklies (0x580360's delivery of
    // a held captive), which 0x4F4340 runs before its custody walk. Placed ahead of the whole
    // pass (weekly_tick runs the custody walk and the F.B.I.'s docket loop after the police
    // weekly, SK01-ORDER), so retail's case append (0x723A10) still comes before that loop. Reduction
    // (named): retail's police weekly, docket included, runs before it; only the no-case arm
    // reads the police docket.
    orders_.fbi_detail_weekly(movement_, entities_);
    const JusticeWeekly jw = justice_.weekly_tick(entities_, &gangs_, *rng_);
    if (jw.human_boss_convicted) boss_convicted_ = true;
    if (jw.convictions > 0) telemetry_.count_convictions(jw.convictions);
    // The digest ALWAYS reports the pipeline counts (it used to
    // print only when convictions > 0 — invisible exactly when the chain
    // stalls). filed/witnessed = filings since the last weekly; P/I/S/C =
    // docket by state after the pass; bench = live judges/attorneys.
    sim_log("justice: filed %d witnessed %d | docket P%d I%d S%d C%d | "
            "to-court %d cases %d | convicted %d acquitted %d dropped %d | "
            "custody %d released %d removed %d | bench %dj/%da",
            jw.filed, jw.witnessed, jw.dk_pending, jw.dk_investigating,
            jw.dk_solved, jw.dk_in_court, jw.to_court, jw.cases_open,
            jw.convictions, jw.acquittals, jw.dropped, jw.in_custody,
            jw.releases, jw.removed, jw.judges, jw.attorneys);
    // CONSTABLE-CUFF-SOLVE: the squads' "Crime solved" (0x7425E0 @0x74317C).
    if (jw.squad_solved > 0)
        sim_log("justice: %d police crime(s) solved by their squads", jw.squad_solved);
    // RAID-RECLASS stage 3: the World's half of the F.B.I. custody walk 0x4F4340.
    // Each man it took has his current goal +0x54 deleted (the recode's order and walk;
    // reduction: the order book goes with it), and the ones it moved to their +720 (vt+4 =
    // 0x5D1E50, a setPos) stand on that point with no goal.
    auto& all = entities_.all_mutable();
    for (const std::uint32_t w1 : jw.fbi_walked) {
        if (w1 == 0 || w1 > all.size()) continue;
        orders_.clear(w1 - 1);
        movement_.cancel_goto(w1 - 1);
    }
    for (const std::uint32_t h1 : jw.fbi_sent_home) {
        if (h1 == 0 || h1 > all.size()) continue;
        Entity& e = all[h1 - 1];
        e.sub_x = 48;
        e.sub_y = 48;
        if (e.on_map()) movement_.halt_walk(e, h1 - 1, *rng_);
    }
}

// FBI_LaunderingFencingRaid 0x4F6220 (functions/04f/004F6220.txt —
// the old "FlagAccountantsForArrest" label was a misreading). Per
// gang standing (the GangCommand + its city+524+g enable byte = active),
// over the gang's LEGAL businesses (list +0x1DC = the masters it runs):
// a front whose occupier is a tag-28 manager with
//   mgr+0xB5 Organisation + mgr+0xB0 Stealth + mgr+0xAF Business + 63 < zeal
// rolls `10*held/(held+room) + rand%10 > 10` over its contraband stock
// (legal_front_stock: the 0x6285xx getters, Economics-flag gated); a pass
// files the front for LAUNDERING when it holds counterfeit crates (0x628A90)
// and for FENCING when it holds stolen crates (0x6287C0). Each list is
// ordered by the manager bar (0x4FA550 random-pivot quicksort with the
// 0x4F66E0 comparator: highest bar first; the recode keeps ties in grid
// order — reduction) and every entry files an FBI-docket crime (row 0x3B
// laundering / 0x3C fencing, Pending, value = the row's suspicion, suspect =
// the manager, at the front) and an immediate raid (0x4F6ED0 — the police
// raid squad stands in; no squad free -> the occupants are flagged wanted
// abstractly). The bar reads the manager's own Business / Organisation bytes
// (the stealth + intimidation proxy that stood in is retired).
void World::run_fbi_laundering_raids() {
    if (!grid_ || !econ_state_) return;
    auto& all = entities_.all_mutable();
    const int zeal = justice_.fbi().zeal;
    const auto bar_of = [&](const Entity& m) {
        // 0x4F6220 @0x4F636C: +0xAF Business + +0xB0 Stealth + +0xB5 Org + 63.
        return static_cast<int>(m.organisation) + m.business +
               static_cast<int>(m.stealth) + 63;
    };
    struct Hit {
        Cell* cell;
        std::size_t mgr;
        int bar;
    };
    std::vector<Hit> launder, fence;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        if (!gangs_[g].active) continue;
        for (Cell& c : grid_->cells_mutable()) {
            if (!c.is_business() || c.master_col != 0xFFFF ||
                c.master_row != 0xFFFF)
                continue;
            if (c.runner_gang != static_cast<int>(g)) continue;
            if (c.runner_entity == 0 || c.runner_entity > all.size()) continue;
            const std::size_t mi = c.runner_entity - 1;
            const Entity& m = all[mi];
            if (!m.alive || m.raw_tag != 28) continue;
            const int bar = bar_of(m);
            if (!(bar < zeal)) continue;
            const FrontStock st = legal_front_stock(c, *econ_state_);
            int tot = st.held + st.room;
            if (tot == 0) tot = 1;
            if (10 * st.held / tot + static_cast<int>(rng_->below(10)) <= 10)
                continue;
            if (st.cfeit_crates > 0) launder.push_back({&c, mi, bar});
            if (st.stolen_crates > 0) fence.push_back({&c, mi, bar});
        }
    }
    const auto by_bar = [](const Hit& a, const Hit& b) { return a.bar > b.bar; };
    std::stable_sort(launder.begin(), launder.end(), by_bar);
    std::stable_sort(fence.begin(), fence.end(), by_bar);
    const auto file = [&](const Hit& h, int kind) {
        CrimeEvent ev;
        ev.serial = justice_.next_serial();
        justice_.set_next_serial(ev.serial + 1);
        ev.order_type = static_cast<std::uint8_t>(kind);
        ev.state = CrimeState::Pending;
        ev.owner = 1;   // FBI docket (+0x20 = 1)
        const bool has_row =
            crime_table_ &&
            static_cast<std::size_t>(kind) < crime_table_->size();
        // The 0x722DF0 ctor seeds value = the row's suspicion (0 for both
        // rows in stock) and the grace byte from the investigation column.
        ev.suspicion =
            has_row ? (*crime_table_)[static_cast<std::size_t>(kind)].suspicion
                    : 0;
        const int inv =
            has_row
                ? (*crime_table_)[static_cast<std::size_t>(kind)].investigation
                : 0;
        ev.grace = inv > 0 ? inv : 4;
        const Entity& m = all[h.mgr];
        ev.gang = m.gang >= 0 ? m.gang : 15;   // addSuspect's gang byte
        ev.col = static_cast<std::uint16_t>(h.cell->fine_col);
        ev.row = static_cast<std::uint16_t>(h.cell->fine_row);
        ev.suspects.push_back(static_cast<std::uint32_t>(h.mgr) + 1);
        const std::uint32_t case_serial = ev.serial;   // 0x4F6ED0's argument (+0xBC)
        justice_.crimes_mutable().push_back(std::move(ev));
        sim_log("fbi: %s raid on the g%d front at (%u,%u) (manager bar %d < "
                "zeal %d)",
                kind == 0x3B ? "laundering" : "fencing", m.gang,
                h.cell->fine_col, h.cell->fine_row, h.bar, zeal);
        const auto g = static_cast<std::size_t>(h.cell->runner_gang);
        if (!dispatch_police_raid_squad(*h.cell, g, case_serial)) {
            // No squad could muster: the 0x4F6ED0 occupant flagging alone.
            for (Entity& e : all)
                if (e.kind == EntityKind::Person && e.on_map() &&
                    e.raw_tag >= 26 && e.raw_tag <= 31 &&
                    e.fine_col == h.cell->fine_col &&
                    e.fine_row == h.cell->fine_row)
                    e.wanted = true;
        }
    };
    for (const Hit& h : launder) file(h, 0x3B);
    for (const Hit& h : fence) file(h, 0x3C);
}

// Person_weeklyReset 0x460300 steps 2 and 5. Step
// 2 = the +0xA0 cop-killer 8-week decay (inline below). Step 5: `v = +0x7C;
// +0x7C = v + v/-10; if ((i16)(v + v/-10) < 0) +0x7C = 0`. C truncation,
// so a word under 10 never decays (5/-10 == 0) and a negative one clamps to
// 0. Retail runs the person weeklies from the gang finance cores' member
// walks (0x65FA00 L474-482) — AFTER the police (L462-464) and FBI (L465-472)
// weeklies — so the FBI street pass (0x4F5AE0) reads the pre-decay word;
// the recode's justice weekly runs after its finance core, hence this pass
// sits after run_weekly_justice. The gang leader's own word decays in his
// GangCommand weekly (0x6CFB30 L675-678) by the same arithmetic; the
// recode's designated boss is a person entity, so this one pass covers it.
// 0x660B70 walks the civilian banks
// (+0x04, +0x144): a dead person (state 2) is unlinked and deleted, a live
// one takes its class vt+0x50. The base 0x5A40E0 (reached through CIV16
// 0x5D1EC0, which Person 0x460300 / police 0x516230 chain into, and which
// the accountant 0x4BEF30 / tag-29 0x6F9950 weeklies reach via 0x460300)
// clears the witness state and moves each attitudeCache byte (+0x20) a
// quarter of the way to the vt+0x78 baseline (C division toward zero,
// clamped 0..255). The owner/lieutenant 0x4C3AA0, boss 0x48E140 and
// walker25 0x702E70 weeklies do NOT chain the base: tags 28/31/25 keep
// their +0x20. Reductions: the recode never deletes an entity (indices are
// references; a dead person stays alive=false off the map — corpse
// persistence/remove-body are not modeled), and 0x5D1EC0's teleport-home /
// order reset stay with the population and order passes.
std::uint8_t World::attitude_baseline(const Entity& e, int g) const {
    if (g < 0 || g > 3) return 0;
    const auto G = static_cast<std::size_t>(g);
    // 0x6096B0: the gang exists AND its +0x54C turf holds his block.
    bool turf = false;
    if (G < gangs_.size() && gangs_[G].active && grid_)
        if (const auto* cl = grid_->block_claims(e.fine_col / 5u, e.fine_row / 5u))
            turf = (*cl)[G] > 0;
    return static_cast<std::uint8_t>(static_cast<int>(e.attitude_hostility[G]) +
                                     (turf ? 0 : 0x14) - e.attitude_fear[G] - 76);
}

void World::roll_minted_face(Entity& e) {
    // core/entity/appearance.h roll_mobile_face (0x5A2CD0).
    if (rng_) roll_mobile_face(e, appearance_, *rng_);
}

void World::mark_death_cells(bool seed_only) {
    const auto& all = entities_.all();
    const auto lies_dead = [](const Entity& e) {
        return e.kind == EntityKind::Person && !e.alive && e.action == 13;
    };
    // Slots that join (a load, a hire, a minted person) take their state as
    // already marked: only deaths seen happening here write the cell.
    while (death_marked_.size() < all.size())
        death_marked_.push_back(lies_dead(all[death_marked_.size()]) ? 1 : 0);
    if (death_marked_.size() > all.size()) death_marked_.resize(all.size());
    if (seed_only) return;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (death_marked_[i] || !lies_dead(e)) continue;
        death_marked_[i] = 1;
        if (!grid_ || e.custody || e.aboard) continue;
        if (Cell* c = grid_->at_mutable(e.fine_col, e.fine_row))
            grid_->or_event_flags(*c, 2);
    }
}

void World::run_weekly_entity_sweep() {
    // The 0x660B70 walk's spy list (city+0x144, L43-73) runs the
    // class-36 weekly vt+0x50 0x631130 ahead of the civilian banks.
    if (grid_ && rng_) {
        civilians_.set_grid(&*grid_);
        spies_.weekly(entities_, movement_, civilians_, gangs_, *grid_, *rng_);
        reporters_.weekly(entities_, movement_, *grid_);
    }
    // The civ16 vt+0x50 (0x5D1EC0) mode-3 redistribute.
    if (grid_ && rng_) {
        civilians_.set_grid(&*grid_);
        civilians_.weekly_redistribute(entities_, movement_, *rng_);
    }
    for (Entity& e : entities_.all_mutable()) {
        if (e.kind != EntityKind::Person || !e.alive || e.custody) continue;
        switch (e.raw_tag) {
            case 16: case 17: case 19: case 21: case 22: case 26: case 29:
                break;   // the classes whose vt+0x50 chains 0x5A40E0
            default:
                continue;
        }
        for (int g = 0; g < 4; ++g) {
            const auto G = static_cast<std::size_t>(g);
            const int cache = e.attitude_crime[G];
            const int v = cache + (static_cast<int>(attitude_baseline(e, g)) - cache) / 4;
            e.attitude_crime[G] = static_cast<std::uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
    // S36 (b.1): the class-24 priests on the city +0x4 list take vt+0x50 =
    // 0x4692D0 (@0x660BD1), the opinion spread onto the shopkeepers around their +0x70 /
    // +0x72 cell, in list order (the section-5 L1 file order the store keeps).
    if (grid_)
        for (const Entity& e : entities_.all())
            if (e.kind == EntityKind::Building && e.raw_tag == 24 && e.alive)
                priest_opinion_spread(e, *grid_);
}

// The managers posted at a cell, by entity index: retail's +0x150 bit 0, which
// travels with the cell's occupier pointer (the recode's Cell::runner_entity;
// run_weekly_crew_morale has the retail lines).
static std::vector<char> posted_managers(const CityGrid* grid, std::size_t n) {
    std::vector<char> posted(n, 0);
    if (grid)
        for (const Cell& c : grid->cells())
            if (c.runner_entity > 0 && c.runner_entity <= n)
                posted[c.runner_entity - 1] = 1;
    return posted;
}

void World::run_weekly_person_upkeep() {
    for (Entity& e : entities_.all_mutable()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        // WATCH-SCATTER: 0x460300 step 1 (L49) clears +0x84 0x800000.
        e.watch_scatter = false;
        // 0x460300 step 2 — the +0xA0 low byte's bits 5-7 count the
        // weeks; on the eighth (all three set) they clear and the low-5
        // cop-killer count steps down by one (a zero count stays 0).
        {
            const unsigned v = e.cop_kills;
            if ((v & 0xE0u) == 0xE0u) {
                const unsigned c = v & 0x1Fu;
                e.cop_kills = static_cast<std::uint8_t>(c ? c - 1u : 0u);
            } else {
                e.cop_kills =
                    static_cast<std::uint8_t>((v & 0x1Fu) | ((v + 0x20u) & 0xE0u));
            }
        }
        const int v = e.suspicion;
        const int d = v + v / -10;
        e.suspicion = static_cast<std::int16_t>(d < 0 ? 0 : d);
        // The demand ratchet (0x460300 L131-L135) is not repeated
        // here. Retail runs 0x460300 once per person per week, inside the gang weekly
        // 0x6CFB30's list walk (run_weekly_crew_morale ports it, ahead of the finance
        // pass); this pass runs after the justice weeklies, so anything that raised the
        // quote in between (the pay ladder's hostility +8 / +32, 0x6D3E70) moved the
        // demand one rollover early. The cop-killer counter and the notoriety tenth
        // above are outside the block (L58-L70, L100-L103) and stay for every person.
    }
}

namespace {
// The terms 0x460A20 and 0x460870 share, on a class base.
int wage_quote_on_base(const Entity& e, int base);
}  // namespace

// 0x460A20 — see world.h.
int wage_quote(const Entity& e) {
    int base = 0;
    switch (e.raw_tag) {
        case 26: case 27: case 31: base = 100; break;
        // 0x460A20 L20-L31 (and 0x460300 L109-L119) switch on the class byte
        // +0x0A: 26 / 27 / 31 take 100, 28 / 29 take 50. The recode ranks a
        // class-31 lieutenant 28 (World::load's spawn_member, and the mobile
        // list's class-31 teams); his class byte is still on type_index.
        case 28: base = e.type_index == 31 ? 100 : 50; break;
        case 29: base = 50; break;
        default: return 0;
    }
    return wage_quote_on_base(e, base);
}

// 0x460870 — see world.h.
int wage_quote_for_class(const Entity& e, int cls) {
    int base = 0;
    switch (cls) {
        case 26: case 27: case 31: base = 100; break;
        case 28: case 29: base = 50; break;
        default: return 0;
    }
    const int q = wage_quote_on_base(e, base);
    const int demand = static_cast<std::int16_t>(e.wage_demand);
    return demand + 20 >= q ? demand : q;   // 0x460870 @L27-L28
}

namespace {
int wage_quote_on_base(const Entity& e, int base) {
    const int i4 = e.intelligence >> 2;
    int mean = i4, top = i4, stars = 0;
    if (e.raw_tag != 26 && e.raw_tag != 27) {
        int sum = i4;
        for (const std::uint8_t s : e.hood_skills()) {
            sum += s;
            if (s > top) top = s;
            if (s > 52) ++stars;          // 0x6FA0A0 `> 0x34`
        }
        mean = sum / 11;                  // 0x6F95C0
    }
    const int g = e.gang;
    const int fear =
        (g >= 0 && g < 4) ? e.attitude_fear[static_cast<std::size_t>(g)] : 0;
    const int host =
        (g >= 0 && g < 4) ? e.attitude_hostility[static_cast<std::size_t>(g)] : 0;
    return base + (top - fear + host + mean + e.intelligence) / 4 + 10 * stars;
}
}  // namespace

// (15): Gang_ElectionCampaignWeight 0x4BD890 — walk the
// gang's illegal premises; any Teamsters racket (illegal kind 13) weighs 1,
// a racket whose front tile resolves to the Trade Union building (legal
// kind 113, Economics row 163) weighs 3, none weighs 0. Its only
// consumer is Ward_DistributeSupport 0x4BC3F0, where it ALLOCATES the vacant
// industrial-block pool between the campaigning gangs (quota = avail * w /
// sum w) — it never multiplies a tally (the  "option 1"
// reading was wrong).
int World::election_campaign_weight(std::size_t g) const {
    if (!grid_ || g > 3) return 0;
    int weight = 0;
    for (const Cell& c : grid_->cells()) {
        if (!c.premises) continue;
        const CellPremises& p = *c.premises;
        if (p.ill_type != 13) continue;   // 13 = Teamsters (econ_state.h)
        if (p.owner_gang != static_cast<int>(g)) continue;
        if (weight < 1) weight = 1;
        const Cell* front = grid_->at(p.tile_col, p.tile_row);
        if (front &&
            (front->master_col != 0xFFFF || front->master_row != 0xFFFF))
            front = grid_->at(front->master_col, front->master_row);
        if (front && front->is_business() && front->biz_kind == 113)
            return 3;   // Trade-Union-fronted: the maximum weight
    }
    return weight;
}

// ---- player politics verbs (wave 12) ------------------------
// The lawyer/accountant order surfaces the manual documents (49);
// each mirrors the corresponding sim executor's semantics exactly so the
// AI order path and the player buttons stay one behaviour.

// The lawyer's go-straight gate 0x761B00 (thunk 0x40130C), in retail order:
// the lawyer not in custody (+0x84 bit 7 — the recode splits it across
// arrested/custody), assets — the 0x6DD2A0 rating >= $250k OR the
// gang already straight (+1256 waives it) — then -11 for any POLICE-docket
// crime in state 4..7 (Solved / InCourt / Deleting / Concluded: Pending and
// Investigating cases do NOT block) naming the gang (0x724D50: any
// suspect's +0x84 gang code), then -11 for any premises on the gang's
// +0x1FC list whose kind (+0x54) is not 10 (office). The recode has no
// lawyer-less gate call: a missing lawyer reports kNoLawyer.
World::StraightGate World::go_straight_gate(std::size_t g) const {
    if (g >= gangs_.size() || g > 3) return StraightGate::kNoLawyer;
    const auto& all = entities_.all();
    const std::uint32_t l1 = gangs_[g].attorney_index1;
    if (l1 == 0 || l1 > all.size() || !all[l1 - 1].alive)
        return StraightGate::kNoLawyer;
    if (all[l1 - 1].arrested || all[l1 - 1].custody)
        return StraightGate::kLawyerHeld;                         // -7
    const int counter = gangs_[g].human ? straight_weeks_ : 0;
    if (gang_wealth_rating(g) < 250000 && counter <= 0)
        return StraightGate::kAssets;                             // -7
    for (const CrimeEvent& c : justice_.crimes()) {
        if (c.owner != 0) continue;                               // police
        const auto st = static_cast<int>(c.state);
        if (st < static_cast<int>(CrimeState::Solved) ||
            st > static_cast<int>(CrimeState::Concluded))
            continue;
        for (const std::uint32_t s1 : c.suspects)
            if (s1 > 0 && s1 <= all.size() &&
                all[s1 - 1].gang == static_cast<int>(g))
                return StraightGate::kCases;                      // -11
    }
    if (grid_) {
        for (const Cell& c : grid_->cells()) {
            if (!c.premises) continue;
            if (c.premises->owner_gang != static_cast<int>(g)) continue;
            if (c.premises->ill_type <= 14 && c.premises->ill_type != 10)
                return StraightGate::kIllegal;                    // -11
        }
    }
    return StraightGate::kOk;                                     // 1
}

// Go Straight gates (82) — the 0x761B00 gate, worded.
const char* World::go_straight_blocker(std::size_t g) const {
    if (g >= gangs_.size() || g > 3) return "No such gang.";
    if (politics_.straight[g]) return nullptr;   // already straight: resume OK
    switch (go_straight_gate(g)) {
        case StraightGate::kOk: return nullptr;
        case StraightGate::kNoLawyer:
        case StraightGate::kLawyerHeld: return "Needs a lawyer.";
        case StraightGate::kAssets: return "Needs $250,000 assets.";
        case StraightGate::kCases: return "Open court cases.";
        case StraightGate::kIllegal: return "Illegal businesses open.";
    }
    return nullptr;
}

// The Go Straight order executor 0x761CC0: when the gang's +1256
// counter is 0 it STARTS AT 1 and every AI gang's +1211 stance byte toward
// the straight gang becomes 3 (Aggression) — 0x407AF4 is the per-gang AI
// flag city+1532+g, so the write skips the human gang only (eliminated AI
// gangs included, harmless). Retail writes the byte alone (no hostility):
// the weekly stance machine (0x6DD950, ai_stance_machine) then evolves it
// from the AI's own book. The recode tracks the +1256 counter for the
// human (straight_weeks_, the only gang that can go straight here); the
// relations_ display mirror follows the byte.
void World::go_straight_effects(std::size_t g) {
    if (g >= gangs_.size() || g > 3) return;
    if (gangs_[g].human) {
        if (straight_weeks_ != 0) return;   // already counting: no-op
        straight_weeks_ = 1;
    }
    const std::size_t n = gangs_.size();
    for (std::size_t j = 0; j < n && j < 4; ++j) {
        if (j == g || gangs_[j].human) continue;
        gangs_[j].stance[g] = kStanceAggression;
        if (relations_.size() == n * n) relations_[j * n + g] = -1;
    }
    sim_log("politics: gang %zu goes STRAIGHT (counter 1, AI stances -> "
            "Aggression)", g);
}

bool World::politics_go_straight(std::size_t g) {
    if (go_straight_blocker(g) != nullptr) return false;
    politics_.straight[g] = true;   // the GoStraight executor's write
    go_straight_effects(g);
    return true;
}

// (0x6CFB30 L860-864): while straight (+1256 > 0) a gang WITH a
// lawyer re-runs the 0x761B00 gate every week, and a failure RESTARTS the
// count at 1 (= 0, then the ++); a gang whose lawyer is gone keeps counting
// unchecked. (The old rule — reset when a new case was FILED — had no
// retail basis: Pending/Investigating cases never block, an illegal
// premises or a held lawyer does.) Retail runs it inside the finance core,
// which 0x65FA00 calls after the police/FBI weeklies (L462-474); the
// recode's justice weekly runs after its finance core, so the check sits
// after run_weekly_justice to read the same docket states (the asset arm is
// waived while +1256 > 0). Legacy bridge: a straight flag with counter 0 (a
// pre- save, or a direct poke) counts up from 0 as before.
void World::run_weekly_straight_check() {
    std::size_t human = SIZE_MAX;
    for (std::size_t g = 0; g < gangs_.size(); ++g)
        if (gangs_[g].human) { human = g; break; }
    if (human >= 4) return;
    if (!politics_.straight[human]) {
        straight_weeks_ = 0;
        return;
    }
    if (straight_weeks_ > 0) {
        const auto& all = entities_.all();
        const std::uint32_t l1 = gangs_[human].attorney_index1;
        const bool has_lawyer = l1 > 0 && l1 <= all.size() && all[l1 - 1].alive;
        if (has_lawyer && go_straight_gate(human) != StraightGate::kOk) {
            sim_log("politics: go-straight gate failed (week %u) - the count "
                    "restarts at 1", week_);
            straight_weeks_ = 0;
        }
    }
    ++straight_weeks_;
}

void World::politics_resume_crime(std::size_t g) {
    if (g > 3) return;
    politics_.straight[g] = false;
    straight_weeks_ = 0;
}

// Run for Office — the lawyer's order gate 0x760880 case
// 0x28 (election::office_gate). The old "Already holding City Hall" and
// "$1,000 entry" refusals had no retail basis (a sitting gang mayor may
// stand again; the cash test is the weekly campaign cost).
const char* World::run_for_office_blocker(std::size_t g) const {
    if (g >= gangs_.size() || g > 3) return "No such gang.";
    const int min_blocks = data::constant_or(
        constants_, data::GameConstants::kElectionMinBlocks, 100);
    const int divisor = data::constant_or(
        constants_, data::GameConstants::kElectionCostDivisor, 4);
    switch (election::office_gate(politics_, grid_ ? &*grid_ : nullptr,
                                  static_cast<int>(g), gangs_[g].cash,
                                  min_blocks, divisor)) {
        case -9: return "No election is being held.";
        case -1: return "Too late to enter this race.";
        case -8: return "Needs 100 blocks.";
        case -7: return "Can't afford the campaign.";
        default: return nullptr;
    }
}

// The 0x75E0E0 case-0x28 exec: a gang not yet standing sets its +1227
// flag and joins the race record (0x4BC040); a standing gang is a no-op.
// No money moves here (the 0x6CFB30 upkeep charges the weekly cost).
bool World::politics_run_for_office(std::size_t g) {
    if (run_for_office_blocker(g) != nullptr) return false;
    if (election::slot_of(politics_, static_cast<int>(g)) == 0) {
        politics_.campaigning[g] = true;
        election::add_participant(politics_, static_cast<int>(g));
        sim_log("politics: gang %zu enters the election race (player order)",
                g);
    }
    return true;
}

// The withdraw exec (0x75E0E0 case 0x2B): ONLY a standing gang withdraws —
// +1227 = 0 and 0x4BC0A0. Outside a race the order does nothing (retail:
// the gang's flag, and with it the 0x6CFB30 upkeep, persists until the
// next race or a broke week).
void World::politics_withdraw_campaign(std::size_t g) {
    if (g > 3) return;
    if (election::slot_of(politics_, static_cast<int>(g)) == 0) return;
    politics_.campaigning[g] = false;
    election::remove_participant(politics_, static_cast<int>(g));
}

// Accountant orders.
void World::politics_set_evade_tax(std::size_t g, bool on) {
    if (g > 3) return;
    politics_.tax_evading[g] = on;
}

bool World::audit_available(std::size_t g) const {
    return g < 4 && audit_week1_[g] != week_ + 1;
}

bool World::politics_audit(std::size_t g) {
    if (g > 3 || g >= gangs_.size() || !audit_available(g)) return false;
    // The Audit executor: settle the accrued levy now (one per week —
    // "the accountant can only carry out one audit each week").
    GangDef& gd = gangs_[g];
    // Never a negative payment. A treasury in the red pays nothing; the
    // unfloored min() "paid" the negative balance, which moved the debt out of the
    // treasury and into tax_due.
    std::int64_t pay =
        politics_.tax_due[g] < gd.cash ? politics_.tax_due[g] : gd.cash;
    if (pay < 0) pay = 0;
    gd.cash -= pay;
    politics_.tax_due[g] -= pay;
    politics_.tax_paid[g] += pay;
    audit_week1_[g] = week_ + 1;
    return true;
}

// Lawyer orders: Employ Police + the named-official bribes.
// Retail's Employ Police is the lawyer's ORDER on a named officer
// (0x75FFF0 phase 1 -> 0x75D3B0, OrderSystem's EmployPolice case): the
// officer joins the lawyer's payroll at a weekly fee of (resistance >> 1) +
// 50, nothing is paid up front and no member's wanted flag is touched (the
// old flat Constants-quote "the precinct looks away" wanted-clear had no
// retail basis). The lawyer page's targetless chip keeps a stand-in pick —
// the on-map police officer (tags 17/18) nearest the retained lawyer that
// is not yet on the gang's payroll — until the app stages the officer.
std::size_t World::employ_police_pick(std::size_t g) const {
    if (g > 3 || g >= gangs_.size()) return SIZE_MAX;
    const auto& all = entities_.all();
    const std::uint32_t l1 = gangs_[g].attorney_index1;
    if (l1 == 0 || l1 > all.size()) return SIZE_MAX;
    const Entity& law = all[l1 - 1];
    if (!law.alive || law.gang != static_cast<int>(g)) return SIZE_MAX;
    std::size_t best = SIZE_MAX;
    int best_d = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& o = all[i];
        if (o.kind != EntityKind::Person || !o.on_map()) continue;
        if (o.raw_tag != 17 && o.raw_tag != 18) continue;
        if (on_payroll_of(o, static_cast<int>(g))) continue;
        const int d = std::max(
            std::abs(static_cast<int>(o.fine_col) - law.fine_col),
            std::abs(static_cast<int>(o.fine_row) - law.fine_row));
        if (best == SIZE_MAX || d < best_d) {
            best = i;
            best_d = d;
        }
    }
    return best;
}

int World::employ_police_quote(std::size_t g) const {
    // The weekly fee 0x75D3B0 would book: (u8(0x5A4400) >> 1) + 50 (the
    // neutral officer's 114 when no officer is in reach).
    const std::size_t i = employ_police_pick(g);
    const int res = i == SIZE_MAX
                        ? 128
                        : person_resistance(entities_.all()[i], static_cast<int>(g));
    return (res >> 1) + 50;
}

bool World::employ_police(std::size_t g) {
    const std::size_t i = employ_police_pick(g);
    if (i == SIZE_MAX) return false;
    Entity& law = entities_.all_mutable()[gangs_[g].attorney_index1 - 1];
    if (!payroll_enlist(law, i, entities_)) return false;
    politics_.employed_police[g] = static_cast<std::int32_t>(law.payroll.size());
    return true;
}
int World::bribe_official_quote(std::size_t g, BribeTarget t) const {
    // Constants pairs at the favor midpoint; a live case
    // switches to the with-case pair through the 0x4FBF20 shape.
    const bool with_case =
        justice_.open_crimes_against(static_cast<int>(g)) > 0;
    const data::GameConstants* k = constants_;
    using GC = data::GameConstants;
    std::int32_t base = 0, mult = 0;
    switch (t) {
        case BribeTarget::Mayor:
            base = data::constant_or(k, GC::kMayorBribeBase, 10000);
            mult = data::constant_or(k, GC::kMayorBribeMult, 10000);
            break;
        case BribeTarget::Chief:
            base = data::constant_or(
                k, with_case ? GC::kPoliceCaseBribeBase : GC::kPoliceBribeBase,
                with_case ? 2000 : 500);
            mult = data::constant_or(
                k, with_case ? GC::kPoliceCaseBribeMult : GC::kPoliceBribeMult,
                with_case ? 3000 : 500);
            break;
        case BribeTarget::Judge:
            base = data::constant_or(
                k, with_case ? GC::kJudgeCaseBribeBase : GC::kJudgeBribeBase,
                with_case ? 10000 : 4000);
            mult = data::constant_or(
                k, with_case ? GC::kJudgeCaseBribeMult : GC::kJudgeBribeMult,
                with_case ? 20000 : 8000);
            break;
        case BribeTarget::FbiHead:
            // 0x5DD7C0, the generic person quote: the F.B.I. class keeps it (vt 0x77F298
            // +0x64). The head has no case of his own, so the PEOPLE row (300 / 300).
            return static_cast<int>(data::constant_or(k, GC::kPeopleBribeBase, 300) +
                                    static_cast<std::int64_t>(
                                        data::constant_or(k, GC::kPeopleBribeMult, 300)) *
                                        128 / 255);
        case BribeTarget::DA:
            base = data::constant_or(k,
                                     with_case ? GC::kAttorneyCaseBribeBase
                                               : GC::kAttorneyBribeBase,
                                     with_case ? 5000 : 2000);
            mult = data::constant_or(k,
                                     with_case ? GC::kAttorneyCaseBribeMult
                                               : GC::kAttorneyBribeMult,
                                     with_case ? 3000 : 2000);
            break;
    }
    return static_cast<int>(base + static_cast<std::int64_t>(mult) * 128 /
                                       (with_case ? 510 : 255));
}

bool World::bribe_official(std::size_t g, BribeTarget t, std::uint32_t official_index1) {
    if (g > 3 || g >= gangs_.size()) return false;
    GangDef& gd = gangs_[g];
    const int price = bribe_official_quote(g, t);
    if (gd.cash < price) return false;
    bool applied = false;
    switch (t) {
        case BribeTarget::Mayor:
            // The mayor's anger channel relieves (the gang-AI task-36
            // official-bribe target 0x20 — magnitude staged at x1/2).
            mayor_.hostility[g] =
                static_cast<std::uint8_t>(mayor_.hostility[g] / 2);
            // 0x75F940 L229: the bribe's vt+0x34, +0x24 bit (16 + g) on the person.
            official_persons_[0].bribed =
                static_cast<std::uint8_t>(official_persons_[0].bribed | (1u << g));
            applied = true;
            break;
        case BribeTarget::FbiHead:
            // 0x75F940's switch has no arm for class 0x22: the price is paid and he is
            // marked (L220-229), nothing else.
            official_persons_[1].bribed =
                static_cast<std::uint8_t>(official_persons_[1].bribed | (1u << g));
            applied = true;
            break;
        case BribeTarget::Chief:
            justice_.bribe_police_chief(static_cast<int>(g), -64);
            applied = true;
            break;
        case BribeTarget::Judge:
            applied = justice_.bribe_court(static_cast<int>(g), entities_,
                                           /*judge*/ true);
            if (!applied) {
                // No live case: relieve the least favorable judge's
                // standing book instead (the no-case named bribe).
                Entity* worst = nullptr;
                for (Entity& e : entities_.all_mutable())
                    if (e.kind == EntityKind::Person && e.alive &&
                        e.raw_tag == 21 &&
                        (!worst ||
                         e.official_favor[g] > worst->official_favor[g]))
                        worst = &e;
                if (worst) {
                    worst->official_favor[g] = static_cast<std::uint8_t>(
                        worst->official_favor[g] / 2);
                    applied = true;
                }
            }
            break;
        case BribeTarget::DA:
            // 0x75F940 case 0x16 (L133-201): a D.A. with a case marks its witnesses
            // and jurors, and that is all. The case is the one naming this D.A.
            // (+52, 0x5796C0 then 0x4F8870), whichever gang it is against.
            applied = mark_case_lists(g, official_index1);
            if (!applied) {
                // L204-212: no case, the ordinary favour bribe.
                auto& all = entities_.all_mutable();
                Entity* worst = nullptr;
                if (official_index1 > 0 && official_index1 <= all.size() &&
                    all[official_index1 - 1].alive && all[official_index1 - 1].raw_tag == 22)
                    worst = &all[official_index1 - 1];
                for (Entity& e : all) {
                    if (official_index1 != 0) break;
                    if (e.kind == EntityKind::Person && e.alive &&
                        e.raw_tag == 22 &&
                        (!worst ||
                         e.official_favor[g] > worst->official_favor[g]))
                        worst = &e;
                }
                if (worst) {
                    worst->official_favor[g] = static_cast<std::uint8_t>(
                        worst->official_favor[g] / 2);
                    applied = true;
                }
            }
            break;
    }
    if (!applied) return false;
    gd.cash -= price;
    gd.ledger.purchases_paid += price;
    return true;
}

// The part of the D.A. bribe that retail does have. 0x75F940 L133-201
// takes the case naming this D.A.; for each witness (+0x1C, count +0x18) and juror
// (+0x3C, count +0x38) not already marked for the briber (0x7250F0), it writes the
// first gang 0..3 with a perpetrator on the case (0x724D50 over +0x10): that gang's
// mark, not necessarily the briber's. official_index1 == 0: the caller named no D.A.,
// so the first such case of gang g stands in.
bool World::mark_case_lists(std::size_t g, std::uint32_t official_index1) {
    auto& all = entities_.all_mutable();
    for (const CrimeEvent& c : justice_.crimes()) {
        if (c.attorney_index1 == 0) continue;
        if (official_index1 != 0 ? c.attorney_index1 != official_index1
                                 : c.gang != static_cast<int>(g))
            continue;
        std::uint8_t mark = 0;
        for (int pg = 0; pg < 4 && !mark; ++pg)
            for (const std::uint32_t s1 : c.suspects)
                if (s1 > 0 && s1 <= all.size() && all[s1 - 1].gang == pg) {
                    mark = static_cast<std::uint8_t>(pg + 1);
                    break;
                }
        const auto briber = static_cast<std::uint8_t>(g + 1);
        if (mark != 0) {
            for (const std::uint32_t w1 : c.witnesses)
                if (w1 > 0 && w1 <= all.size() && all[w1 - 1].case_witness_mark != briber)
                    all[w1 - 1].case_witness_mark = mark;
            for (const std::uint32_t j1 : c.jurors)
                if (j1 > 0 && j1 <= all.size() && all[j1 - 1].case_juror_mark != briber)
                    all[j1 - 1].case_juror_mark = mark;
        }
        return true;
    }
    return false;
}

// ---- the personnel / panel / session rules (moved verbatim from
// game/SimCommands) -------------------------------------------------------
bool World::human_member_live(std::size_t unit) const {
    int hgi = -1;
    for (std::size_t g = 0; g < gangs_.size(); ++g)
        if (gangs_[g].human) { hgi = static_cast<int>(g); break; }
    if (hgi < 0) return false;
    const auto& all = entities_.all();
    return unit < all.size() && all[unit].alive && all[unit].gang == hgi &&
           all[unit].kind == EntityKind::Person;
}

int World::team_size(std::size_t leader) const {
    const std::uint32_t l1 = static_cast<std::uint32_t>(leader) + 1;
    int n = 0;
    for (const Entity& e : entities_.all())
        if (e.kind == EntityKind::Person && e.alive && e.crew_leader_index1 == l1)
            ++n;
    return n;
}

// UI-TEAMNAME (U8.4; T1): 0x499F80's team name (Gang_RebuildTeamName
// 0x495A00 is the same build), "<forename>'s team", or "<forename>' team" when the
// forename's last char is 's' (exe strings aSTeam / aTeam: a lower-case t). The forename is
// 0x406D5C -> 0x58DEC0(+0x3C, ethnic, 1, gender), the whole Names.dat cell (person_forename),
// so "Li Jian" keeps its space. The gang card's commit is 0x687030 (50 chars).
std::string World::default_team_name(const Entity& e) const {
    const std::string fore = person_forename(names_, e);
    if (fore.empty()) return {};
    return fore + (fore.back() == 's' ? "' team" : "'s team");
}

bool World::set_team_name(std::size_t unit, const std::string& name) {
    if (!human_member_live(unit)) return false;
    Entity& p = entities_.all_mutable()[unit];
    if (p.raw_tag != 28) return false;
    p.team_name = name.substr(0, std::min(name.size(), kTeamNameMax));
    return true;
}

// Promote commit: the 29 -> 28 retag (the recode ranks a class-31 lieutenant 28).
// The confirm can sit open across sim ticks — re-validate the subject before the
// write. the hire screen's cmd 6 apply 0x67DC90 (L37-L48) builds a
// 0x284 lieutenant copied from the hood by 0x499F80 (class byte := 31), then sets
// `wage +0x7E := 0x460870(31)` and `demand +0x9A := wage`. So the class byte goes on
// type_index (wage_quote reads base 100 from it) and wage and demand both take the
// class-31 quote, which keeps the stored demand when it is within $20 of the figure.
// `wage` is the confirm's figure and is not what retail stores (it re-quotes at the
// apply); it is kept in the signature for the command log only.
bool World::promote_member(std::size_t unit, int wage) {
    (void)wage;
    if (!human_member_live(unit)) return false;
    Entity& p = entities_.all_mutable()[unit];
    if (p.raw_tag != 29) return false;
    p.raw_tag = 28;
    p.type_index = 31;
    p.team_name = default_team_name(p);   // UI-TEAMNAME: 0x67DC90 -> 0x499F80
    p.crew_leader_index1 = 0;   // L37: his leader detaches him (vt+0x15C); +0xC0 := self
    const int q = wage_quote_for_class(p, 31);
    p.wage = static_cast<std::uint16_t>(q < 0 ? 0 : q);
    p.wage_demand = p.wage;
    return true;
}

int World::assign_to_team(std::size_t unit, std::size_t leader) {
    if (!human_member_live(unit)) return kTeamRefused;
    const auto& all = entities_.all();
    // The leader is a live man of the human's too (was: any index
    // with the tag, so a dead or a rival lieutenant took the hood).
    if (!human_member_live(leader) || leader == unit) return kTeamRefused;
    // (CLASS30-READERS group D): the leader is the gang page's selected tab
    // (0x67ED30), a man of the command's +0xFC list (0x5FF5E0 @0x5FF644-@0x5FF66F): never the
    // boss (class 30), who was taken on the raw_tag-31 arm.
    if (!is_command_tab(*this, all[leader].gang, leader))
        return kTeamRefused;   // band drops need a leader
    if (team_size(leader) >= 9) return kTeamFull;
    // ROSTER-LINKS: the team join 0x48DE90 writes +0xBC := 0 and +0xC0 := the
    // team (@0x48DEBF).
    entities_.all_mutable()[unit].crew_leader_index1 =
        static_cast<std::uint32_t>(leader) + 1;
    entities_.all_mutable()[unit].head_index1 = 0;
    return 0;
}

// The recode keeps the entity and flips the tag (the meetings-demotion
// pattern). The retail local 0x67D3D0 (L80-L84) builds a fresh 0xCC
// hood with 0x6F8C60, whose base copy 0x4614C0 (L30-L40) takes the wage +0x7E
// and the demand +0x9A from the lieutenant; 0x67D3D0 then clears +0xBC / +0xC0
// only, and the hood's vt+0x9C (0x6F96F0) writes no wage. So the wage and the
// demand are kept (the recode used to take a "$50 lieutenant premium" off).
int World::demote_lieutenant(std::size_t unit) {
    if (!human_member_live(unit)) return -1;
    auto& all = entities_.all_mutable();
    if (all[unit].raw_tag != 28) return -1;
    const std::uint32_t l1 = static_cast<std::uint32_t>(unit) + 1;
    // ROSTER-LINKS: his team's release clears both links of each man (0x48D8F0
    // @0x48D96A / @0x48D975), and 0x67D3D0 clears the new hood's +0xBC and +0xC0
    // (@0x67D505 / @0x67D512).
    for (Entity& m : all)
        if (m.crew_leader_index1 == l1) {
            m.crew_leader_index1 = 0;
            m.head_index1 = 0;
        }
    all[unit].raw_tag = 29;
    all[unit].type_index = 29;   // 0x67D3D0's new 0xCC hood (0x6F8C60), class 29
    all[unit].crew_leader_index1 = 0;
    all[unit].head_index1 = 0;
    all[unit].second_list = false;   // RAID-RECLASS: off +0x11C with the 0x284 record
    lieutenant_areas_.erase(l1);   // The +0x164 grid goes with the 0x284 record
    return all[unit].wage;
}

bool World::demote_team_member(std::size_t unit) {
    if (!human_member_live(unit)) return false;
    Entity& p = entities_.all_mutable()[unit];
    if (p.raw_tag != 29) return false;
    p.crew_leader_index1 = 0;
    p.head_index1 = 0;   // ROSTER-LINKS: to the pool, +0xBC = +0xC0 = 0 as the Pool hire
    return true;
}

bool World::card_kill(std::size_t unit) {
    auto& am = entities_.all_mutable();
    // The card is one of the human's own live people (was: any store
    // index, so a rival, a corpse or a car had its alive flag cleared).
    if (!human_member_live(unit)) return false;
    am[unit].alive = false;
    const std::uint32_t l1 = static_cast<std::uint32_t>(unit) + 1;
    for (Entity& m2 : am)
        if (m2.crew_leader_index1 == l1) {
            m2.crew_leader_index1 = 0;
            m2.head_index1 = 0;   // ROSTER-LINKS: the team release clears both (0x48D8F0)
        }
    lieutenant_areas_.erase(l1);
    return true;
}

// 0x686300 (thunk 0x407112), the single-player arm (0x409192 false): the cell at
// (x, y) through 0x402851, then vt+0x88 / vt+0x8C. a4 != 0: `BYTE1(flags) |= 1` (0x100, the
// same write as the open slot 0x627F70); a4 == 0: `flags & 0xFEFF`, stored, then `| 0x40`
// (the damage twins' pair, not the close slot 0x627F10: no occupier is handed back). The
// recode keeps the word on the master cell.
bool World::set_trading(std::uint32_t fc, std::uint32_t fr, bool on) {
    Cell* mut = grid_ ? grid_->at_mutable(fc, fr) : nullptr;
    if (mut && (mut->master_col != 0xFFFF || mut->master_row != 0xFFFF))
        mut = grid_->at_mutable(mut->master_col, mut->master_row);
    if (!mut) return false;
    mut->order_flags = on ? static_cast<std::uint16_t>(mut->order_flags | 0x100u)
                          : static_cast<std::uint16_t>((mut->order_flags & ~0x100u) | 0x40u);
    return true;
}

void World::set_human_gang_colour(int colour) {
    for (GangDef& gd : gangs_)
        if (gd.human) {
            gd.colour_index = colour;
            break;
        }
}

bool World::toggle_gen_mute(std::size_t slot) {
    auto& gm = telegram_feed_.gen_mute();
    if (slot >= gm.size()) return false;
    gm[slot] = !gm[slot];
    return true;
}

// Snitch info purchase — the LIVE retail chain settled
// from the corpus bytes (writer 4 + the wave-13 static session:
// 0x631150 is caller-less dead code; the shipped machine is the count
// writer 0x6317B0 -> price 0x631F40 -> reveal 0x631FC0, see world.h).

// The 0x631830 walk: target-gang members identity-unknown to gang g, in
// list order (the recode's store order stands in for the retail
// lieutenants/soldiers/hoods list sequence).
static void snitch_scan_unknown(const EntityStore& entities, int target,
                                std::uint8_t bit,
                                std::vector<std::size_t>& out) {
    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.gang != target) continue;
        if (e.identity_known_mask & bit) continue;
        out.push_back(i);
    }
}

// The 0x6317B0 count formula: quality on a full pool (>8 unknown), half
// quality at 4..7, 0 otherwise — 0 = the reveal walks UNCAPPED (reveal
// all), exactly the shipped bytes incl. the ==8 quirk (v4 <= 8 with the
// 4..7 inner band drops 8 into the 0 branch).
static int snitch_count_field(int unknown, int quality) {
    if (unknown > 8) return quality;
    if (unknown >= 4 && unknown <= 7) return quality >> 1;
    return 0;
}

int World::snitch_quote(std::size_t g, std::size_t target) const {
    if (g > 3 || target > 3 || g == target || g >= gangs_.size() ||
        target >= gangs_.size())
        return -1;
    const auto bit = static_cast<std::uint8_t>(1u << g);
    std::vector<std::size_t> unknown;
    snitch_scan_unknown(entities_, static_cast<int>(target), bit, unknown);
    const int count = snitch_count_field(static_cast<int>(unknown.size()),
                                         snitch_[g].quality);
    // 0x631F40: base = Σ base-skill (+0x80) of the first `count` unknown
    // members (0x632940 returns 0 for count 0 — the reveal-all is free),
    // >> 2; the recode's base-skill stand-in = the modeled HOODREC
    // triple's mean. Band by the snitch's attitude toward its owner.
    long long base = 0;
    for (int i = 0; i < count && i < static_cast<int>(unknown.size()); ++i) {
        const Entity& e = entities_.all()[unknown[static_cast<std::size_t>(i)]];
        base += (static_cast<int>(e.stealth) +
                 static_cast<int>(e.intimidation) +
                 static_cast<int>(e.firearms)) /
                3;
    }
    base >>= 2;
    const int band =
        (static_cast<int>(snitch_[g].hostility) -
         static_cast<int>(snitch_[g].fear) + 256) >>
        1;
    const long long price = band < 81    ? base
                            : band <= 111 ? base + (base >> 1)
                                          : 2 * base;
    return static_cast<int>(price);
}

bool World::snitch_available(std::size_t g) const {
    return g < 4 && snitch_week1_[g] != week_ + 1;
}

int World::snitch_buy(std::size_t g, std::size_t target) {
    const int price = snitch_quote(g, target);
    if (price < 0 || !snitch_available(g)) return -1;
    if (!gangs_[target].active) return -1;
    GangDef& gd = gangs_[g];
    if (gd.cash < price) return -1;
    gd.cash -= price;
    gd.ledger.purchases_paid += price;
    snitch_week1_[g] = week_ + 1;
    // The 0x631FC0 roster walk: identity-known bits on the target gang's
    // members (person-identity ONLY — never cell knownness), CAPPED at the
    // count field (uncapped when 0 — the reveal-all arm).
    const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
    std::vector<std::size_t> unknown;
    snitch_scan_unknown(entities_, static_cast<int>(target), bit, unknown);
    const int count = snitch_count_field(static_cast<int>(unknown.size()),
                                         snitch_[g].quality);
    int named = 0;
    auto& all_mut = entities_.all_mutable();
    for (const std::size_t i : unknown) {
        all_mut[i].identity_known_mask |= bit;
        ++named;
        if (count > 0 && named == count) break;
    }
    sim_log("knownness: g%zu paid the snitch $%d - %d of g%zu's hoods named "
            "(quality %u, %zu were unknown)",
            g, price, named, target, snitch_[g].quality, unknown.size());
    return named;
}

// The player's prisoner choice (validated: the abduction must be
// held by gang g).
bool World::set_prisoner_action(std::size_t abduction_index, int action,
                                std::size_t g) {
    auto& abs = orders_.abductions_mutable();
    if (abduction_index >= abs.size() || action < 0 || action > 4)
        return false;
    Abduction& ab = abs[abduction_index];
    const auto& all = entities_.all();
    if (ab.captor_index1 == 0 || ab.captor_index1 > all.size()) return false;
    if (all[ab.captor_index1 - 1].gang != static_cast<int>(g)) return false;
    if (ab.status != 0 || ab.captive_index1 == 0 || ab.captive_index1 > all.size()) return false;
    Entity& captive = entities_.all_mutable()[ab.captive_index1 - 1];
    const int vg = captive.gang;
    switch (action) {
        case kPrisonerInterrogate:
            // 0x4AFAD0: nothing until he has talked, then the card; 0x4AE3A0 greys
            // the button once it is read.
            if (ab.talked) ab.read = true;
            return true;
        case kPrisonerAssault: {
            // 0x682980 -> 0x4A7D00: the page's tabs' best Fists +0xAD and
            // Intelligence +0x80 (@0x682985: the records +0x158, stride 0x214, count
            // +0x138). (CLASS30-READERS group D): the tabs are the command's
            // +0xFC list (0x5FF5E0 @0x5FF644-@0x5FF66F), so neither the boss (class 30) nor a
            // rank-28 man off that list takes part (was: every tag 28 / 31 man).
            int fists = 0, wits = 0;
            for (const std::size_t t : command_tabs(*this, static_cast<int>(g))) {
                const Entity& m = all[t];
                fists = std::max<int>(fists, m.skills_aux[1]);
                wits = std::max<int>(wits, m.intelligence);
            }
            captive.loyalty = captive.loyalty >= fists
                                  ? static_cast<std::uint8_t>(captive.loyalty - fists)
                                  : std::uint8_t{0};
            ab.progress += (4 * fists - wits) / 32 + 8;
            if (ab.progress < 16) {
                prisoner_evaluate(ab, static_cast<int>(g), vg);
                return true;
            }
            [[fallthrough]];
        }
        case kPrisonerKill:
            // 0x4A7D90 (and 0x4A7D00's kill at progress >= 16, the same three calls): the
            // captive leaves his command's lists (0x40407A -> 0x6D80A0), then
            // 0x6D3E70(record +0x54 = the captor gang, 64) on his command (ecx = captive
            // +0x74, @0x4A7D98-@0x4A7DA9), then his vt+8 and state 2. KILL-CREDIT (the user's
            // ruling 2026-11-27): 0x6D3E70 never touches the command's own book;
            // it runs vt+0x6C (0x5A2B10, the person's saturating +0x18[g] add) over
            // the accountant +0x488, the lawyer +0x48C, both lieutenant lists +0xFC / +0x11C
            // (each man, his +0x1A0 / +0x1E0 lists and his +0x1C0 squads with their +0x114
            // crews) and the lists +0x13C / +0x15C / +0x1BC - the walk the wage bill 0x6D3B20
            // makes, so its stand-in is the bill's (gang_finance.cpp: a live member with a
            // wage over 0; the boss, wage 0, stands on no list). No +0x4D0 credit (J3.1): the
            // old gang-book +64 and the captor's W19-3 kill are gone.
            captive.alive = false;   // off the lists first (0x6D80A0)
            captive.action = 13;
            if (vg >= 0 && vg <= 3) {   // the captive's +0x74 command
                for (Entity& m : entities_.all_mutable()) {
                    if (m.kind != EntityKind::Person || m.gang != vg || !m.alive ||
                        m.wage == 0)
                        continue;
                    if (!((m.raw_tag >= 26 && m.raw_tag <= 31) || m.source_section == 0xFF))
                        continue;
                    person_add_hostility(m, static_cast<int>(g), 64);
                }
                sim_log("captive: g%zu killed g%d's man (%u) - +64 toward g%zu over g%d's "
                        "people (0x6D3E70)",
                        g, vg, ab.captive_index1, g, vg);
            }
            telemetry_.count_kill(ab.captive_index1);
            captive.escort_officer = 0;
            movement_.set_controlled(ab.captive_index1 - 1, false);
            ab.status = 2;
            return true;
        case kPrisonerRelease:
            // 0x4A7CD0: state 1, the custody bits clear, no aggression.
            captive.arrested = false;
            captive.escort_officer = 0;
            movement_.set_controlled(ab.captive_index1 - 1, false);
            ab.status = 1;
            return true;
        default:
            return true;
    }
}

bool World::step_prisoner_read_cursor(std::size_t abduction_index, int delta) {
    auto& abs = orders_.abductions_mutable();
    if (abduction_index >= abs.size()) return false;
    Abduction& ab = abs[abduction_index];
    const int n = static_cast<int>(ab.told_persons.size() + ab.told_cells.size());
    ab.read_cursor = std::clamp(ab.read_cursor + delta, 0, std::max(0, n - 1));
    return true;
}

// 0x4A7A10 (reduced, see the weekly pass): the captor's Intimidation against a
// quarter of the captive's loyalty. Success reveals the two lists the record drew at
// capture (+0xC, +0x2C; 0x4A6C60), which the Interrogate card then shows.
bool World::prisoner_evaluate(Abduction& ab, int bg, int vg) {
    auto& mut = entities_.all_mutable();
    const Entity& captive = mut[ab.captive_index1 - 1];
    int max_skill = 0;
    for (const Entity& m : mut)
        if (m.alive && m.gang == bg && m.kind == EntityKind::Person &&
            static_cast<int>(m.intimidation) > max_skill)
            max_skill = m.intimidation;
    if (max_skill <= static_cast<int>(captive.loyalty) / 4) return false;
    int revealed = 0, named = 0;
    const auto bbit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(bg));
    ab.talked = true;
    for (const auto& at : ab.told_cells) {
        Cell* c = grid_->at_mutable(at.first, at.second);
        if (!c) continue;
        if (!(c->known_mask & bbit)) ++revealed;
        c->known_mask |= bbit;
    }
    // Writer 2 (0x4A7A10 first loop, 0x4077C0): the +0xC persons.
    for (const std::uint32_t p1 : ab.told_persons) {
        if (p1 == 0 || p1 > mut.size()) continue;
        Entity& m = mut[p1 - 1];
        if (!(m.identity_known_mask & bbit)) ++named;
        m.identity_known_mask |= bbit;
    }
    if (revealed > 0 || named > 0)
        sim_log("knownness: g%d interrogated g%d captive - %d assets + %d identities revealed",
                bg, vg, revealed, named);
    return true;
}

// Gang_TerritoryLandValueSum 0x6DD210 (thunk 0x407D01) — shared with the
// Run for Office executor (core/sim/election.h).
using election::territory_lv_sum;

// Weekly politics (A6): the levy arrears settlement. The old invented "10%
// tax accrual" is gone (05_economy D7): the real drain is the 20% BOSS LEVY
// netted by weekly_finance_pass, which mirrors into politics tax_paid.
// retail keeps NO arrears (0x6CFB30 pays levy - skim every week; EvadeTax
// only gates the accountant's skim), so tax_due never accrues any more — the
// settlement below only clears a balance carried by a pre- save.
void World::run_weekly_politics() {
    // / (v0.13.187): the staged x15/16 weekly aging is
    // RETIRED on live IDA evidence. The mayor org's vtbl+0x50 weekly
    // (0x4C32F0, record vtable off_77EE00) does NOT age the mayor's own
    // +0x18 channels at all — it (a) counts the 22-week election cadence
    // (+0x70 > 21 -> ElectionRace_Begin 0x4BCD00 on city+0x2554), and
    // (b) drags the police-chief record and EVERY pooled official toward
    // the mayor by trunc((mayor-theirs)/10) per week (adjuster 0x5A2B10,
    // clamp 0..255); the police record's own +0x50 (0x56D5E0) then blends
    // each precinct record (3*item + chief)/4 toward the chief. The
    // mayor's channels move ONLY by events (damage writers, donations,
    // bribes) — so the recode's single-pair reduction persists until
    // relieved; the follower-record chase layer (officials/precincts)
    // has no recode surface and stays a documented reduction.

    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        if (!gangs_[g].active) continue;
        // Settle accrued (evaded) levy arrears once evasion stops.
        if (!politics_.tax_evading[g] && politics_.tax_due[g] > 0 &&
            gangs_[g].cash >= politics_.tax_due[g]) {
            gangs_[g].cash -= politics_.tax_due[g];
            politics_.tax_paid[g] += politics_.tax_due[g];
            if (g < last_week_.gang_net.size())
                last_week_.gang_net[g] -= static_cast<long>(politics_.tax_due[g]);
            politics_.tax_due[g] = 0;
        }
    }
    // (the go-straight counter, the campaign upkeep and the election
    // moved to their retail positions — run_weekly_straight_check,
    // run_weekly_campaign_upkeep, run_weekly_election.)
}

// The campaign upkeep is a stanza of the gang finance core
// (Gang_WeeklyFinanceCore 0x6CFB30 L1249-1262, 05_economy §8.4/§8.6):
// weekly cost = territory land-value sum (0x6DD210) / the Constants election
// divisor, booked to +1284 (+0x504) BEFORE the levy (v161 nets it out) — it
// used to run after weekly_finance_pass, into the next week's reset ledger,
// with its affordability tested on the post-levy treasury. Can't pay ->
// forced withdrawal (+1227 = 0, 0x4BC0A0). Reduction: retail runs it right
// after the wage ladder (L1248, 0x6D3D20); the recode's finance core
// (gang_finance.cpp) has no hook between its wage and levy steps, so the
// stanza runs just ahead of it and tests the pre-remit/pre-wage treasury.
// (The min-blocks Constants gate is the ENTRY check in RunForOffice.)
void World::run_weekly_campaign_upkeep() {
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        if (!gangs_[g].active) continue;
        if (politics_.campaigning[g]) {
            const long long cost =
                grid_ ? territory_lv_sum(*grid_, g) /
                            std::max<std::int32_t>(
                                1, data::constant_or(
                                       constants_,
                                       data::GameConstants::kElectionCostDivisor, 4))
                      : 250;
            if (gangs_[g].cash >= cost) {
                gangs_[g].cash -= cost;
                politics_.campaign_spend[g] += cost;
                // The weekly campaign cost books to +0x504 (§8.0 table:
                // "election weekly cost (6CFB30 line 1256)").
                gangs_[g].ledger.protection_paid += cost;
                if (g < last_week_.gang_net.size())
                    last_week_.gang_net[g] -= static_cast<long>(cost);
            } else {
                politics_.campaigning[g] = false;   // broke: forced withdrawal
                election::remove_participant(politics_,
                                             static_cast<int>(g));   // 0x4BC0A0
            }
        }
    }
}

// ---- the retail election race -----
// The race record 0x4BBD30 (city+0x2554): {+1 phase, +4 begin-week repeat,
// +8 count, +0xC/+0x10 principals, +0x14..+0x20 gang extras, +0x24 tallies}.
// Cadence: the mayor org's weekly 0x4C32F0 counts its record +0x70
// and calls ElectionRace_Begin 0x4BCD00 when it passes 21 (then 0); the race
// tick 0x4BD310 (0x65FA00 L458) runs just BEFORE that weekly (L461), so a
// race begun in week B repeats its phase 1 once (+4), steps 2..5, resolves
// on phase 6 in week B+6 and resets on phase 7 in week B+7.

namespace {

// The officials pool: the live tag-21 persons (weekly step 23 replenishes
// them to Constants #1 = 12;  "the candidate pool is the
// judges pool").
bool election_official_alive(const std::vector<Entity>& all, std::uint32_t idx1) {
    return idx1 > 0 && idx1 <= all.size() && all[idx1 - 1].alive &&
           all[idx1 - 1].kind == EntityKind::Person &&
           all[idx1 - 1].raw_tag == 21;
}

// Block bit sets for the tally (the retail 16-byte bitmap objects
// 0x411C90 over the W x H block grid; one byte per block here).
struct BlockBits {
    int w = 0, h = 0;
    std::vector<std::uint8_t> b;
    BlockBits(int w_, int h_) : w(w_), h(h_), b(static_cast<std::size_t>(w_ * h_), 0) {}
    bool in(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h; }
    bool get(int x, int y) const {   // 0x411D30
        return in(x, y) && b[static_cast<std::size_t>(y * w + x)] != 0;
    }
    void set(int x, int y) {         // 0x411E80
        if (in(x, y)) b[static_cast<std::size_t>(y * w + x)] = 1;
    }
    void clr(int x, int y) {         // 0x411EC0
        if (in(x, y)) b[static_cast<std::size_t>(y * w + x)] = 0;
    }
    int count() const {              // 0x4125C0
        int n = 0;
        for (const std::uint8_t v : b) n += v ? 1 : 0;
        return n;
    }
};

// The gang's territory grid (gang+0x54C — the 100% mirror of its block
// claim bytes).
BlockBits territory_bits(const CityGrid& grid, int g) {
    BlockBits t(static_cast<int>(grid.width()), static_cast<int>(grid.height()));
    for (int y = 0; y < t.h; ++y)
        for (int x = 0; x < t.w; ++x) {
            const auto* cl = grid.block_claims(static_cast<std::uint32_t>(x),
                                               static_cast<std::uint32_t>(y));
            if (cl && (*cl)[static_cast<std::size_t>(g)] > 0) t.set(x, y);
        }
    return t;
}

int block_zone_at(const CityGrid& grid, int x, int y) {
    return static_cast<int>(grid.block_zone(
        static_cast<std::size_t>(y) * grid.width() + static_cast<std::size_t>(x)));
}

// 0x4BD7E0 / 0x4BD9A0's vacancy test: a single-business industrial block
// (zone 11..14) whose cell (1,1) — block cell 6, the corpus `block + 24`
// pointer — holds an occupier (vt+0xA8 = 0x525700, the cell's own +0x2C)
// that is not a gang person (0x712D30: tag 26..31). The recode tracks the
// occupier on the master cell, so (1,1) answers only when it IS the master
// (a secondary carries no occupier of its own); a premises on it is retail's
// type-2 slot whose occupier is the gang's manager/command.
bool block_vacant(const CityGrid& grid, int x, int y) {
    const int z = block_zone_at(grid, x, y);
    if (z < 11 || z > 14) return false;
    const Cell* c = grid.at(static_cast<std::uint32_t>(x * 5 + 1),
                            static_cast<std::uint32_t>(y * 5 + 1));
    if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) return false;
    if (c->premises && c->premises->owner_gang >= 0) return false;
    if (c->runner_gang >= 0 || c->runner_entity > 0) return false;
    return c->occupied != 0;
}

// CityPlan_BuildRoadRiverOverlay 0x4BC9C0 — the civic pool's exclusions:
// zone-0 blocks, the four N-S and four E-W avenue lines (the 68-byte line
// records' col/row at city+0x320+68i / +0x430+68i), the river course
// (city[1254+2x] walked from column 0's row) and the zone classes
// 25..33 / 62..67. The recode does not carry the section-2 header line
// words, so the avenue lines are re-derived from the median cells (rail.cpp's
// median_lines rule: a fine row of shape-37 / column of shape-38 medians
// covering >= a quarter of the map is a line; its block = fine / 5).
void clear_civic_exclusions(const CityGrid& grid, BlockBits& bm) {
    for (int y = 0; y < bm.h; ++y)
        for (int x = 0; x < bm.w; ++x)
            if (block_zone_at(grid, x, y) == 0) bm.clr(x, y);
    {
        const int FW = static_cast<int>(grid.fine_width());
        const int FH = static_cast<int>(grid.fine_height());
        std::vector<int> rc(static_cast<std::size_t>(FH), 0);
        std::vector<int> cc(static_cast<std::size_t>(FW), 0);
        for (const Cell& c : grid.cells()) {
            if (c.type != 0) continue;
            if (c.shape == 37) ++rc[c.fine_row];
            else if (c.shape == 38) ++cc[c.fine_col];
        }
        for (int r = 0; r < FH; ++r)
            if (4 * rc[static_cast<std::size_t>(r)] >= FW)
                for (int x = 0; x < bm.w; ++x) bm.clr(x, r / 5);
        for (int c = 0; c < FW; ++c)
            if (4 * cc[static_cast<std::size_t>(c)] >= FH)
                for (int y = 0; y < bm.h; ++y) bm.clr(c / 5, y);
    }
    {
        const RiverCourse rc = RiverCourse::from_grid(grid);
        int row = rc.row.empty() ? bm.h : rc.row[0];
        if (row < bm.h) {
            for (int x = 0; x < bm.w; ++x) {
                const auto xi = static_cast<std::size_t>(x);
                if (xi < rc.bend.size() && rc.bend[xi]) {
                    const int d = rc.delta[xi];
                    for (int k = 0; k < d; ++k) bm.clr(x, row++);
                    for (int k = 0; k < -d; ++k) bm.clr(x, row--);
                }
                bm.clr(x, row);
            }
        }
    }
    for (int y = 0; y < bm.h; ++y)
        for (int x = 0; x < bm.w; ++x) {
            const int z = block_zone_at(grid, x, y);
            if ((z >= 25 && z <= 33) || (z >= 62 && z <= 67)) bm.clr(x, y);
        }
}

}  // namespace

// The officials-list walk of 0x4BCD00 / 0x4BD090 / 0x4BD310: the first
// official whose byte +0x80 "drafted" flag is clear, which the draw sets
// (no election path clears it). Retail mints a fresh OfficialPerson when the
// walk finds none at a race BEGIN (0x4BCD00 L128-159); the recode cannot
// mint off-cycle (the step-23 replenish owns the spawn RNG), so a begin
// (`begin` = true) falls back to the first live official not holding a slot
// (documented reduction) — the top-ups leave the slot empty as retail does.
std::uint32_t World::election_draw_official(bool begin) {
    const auto& all = entities_.all();
    auto& p = politics_;
    const auto drafted = [&](std::uint32_t idx1) {
        return std::find(p.drafted.begin(), p.drafted.end(), idx1) !=
               p.drafted.end();
    };
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto idx1 = static_cast<std::uint32_t>(i) + 1;
        if (!election_official_alive(all, idx1) || drafted(idx1)) continue;
        p.drafted.push_back(idx1);
        return idx1;
    }
    if (!begin) return 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto idx1 = static_cast<std::uint32_t>(i) + 1;
        if (!election_official_alive(all, idx1)) continue;
        if (idx1 == p.principal_a_index1 || idx1 == p.principal_b_index1)
            continue;
        return idx1;
    }
    return 0;
}

// ElectionRace_Begin 0x4BCD00: reset the record; principal A = the mayor
// org's record iff the org exists and lives (city[169]+72, state & 0x38000000
// == 0), else a drawn official; principal B = always a drawn official;
// phase 1 with the +4 repeat set; then the tally.
void World::election_begin_race(bool by_death) {
    auto& p = politics_;
    p.race_phase = 0;
    p.race_repeat = false;
    p.race_extras.fill(-1);
    p.tallies.fill(0);
    p.principal_a_index1 = 0;
    p.principal_b_index1 = 0;
    p.principal_a_is_mayor = false;
    const auto& all = entities_.all();
    if (p.mayor_org && (p.mayor_person_index1 == 0 ||
                        election_official_alive(all, p.mayor_person_index1))) {
        p.principal_a_is_mayor = true;
        p.principal_a_index1 = p.mayor_person_index1;
    } else {
        p.principal_a_index1 = election_draw_official(true);
    }
    p.principal_b_index1 = election_draw_official(true);
    p.race_phase = 1;
    p.race_repeat = true;
    p.race_active = true;
    p.race_by_death = by_death;
    for (auto& s : p.campaign_spend) s = 0;   // per-race display tally
    sim_log("politics: election race begins week %u (%s) — principals "
            "%s#%u/#%u",
            week_, by_death ? "mayor died" : "end of term",
            p.principal_a_is_mayor ? "mayor-org " : "",
            p.principal_a_index1, p.principal_b_index1);
    election_tally();
}

// RefreshCandidates 0x4BD090 (head): drop a dead principal or a dead gang
// extra (state & 0x38000000 — an eliminated gang here), compact the extras,
// then top the principals back up from the undrafted officials.
void World::election_refresh_candidates() {
    auto& p = politics_;
    const auto& all = entities_.all();
    if (p.principal_a_is_mayor) {
        if (!p.mayor_org) {   // the org record was removed (0x4C3280)
            p.principal_a_is_mayor = false;
            p.principal_a_index1 = 0;
        }
    } else if (p.principal_a_index1 != 0 &&
               !election_official_alive(all, p.principal_a_index1)) {
        p.principal_a_index1 = 0;
    }
    if (p.principal_b_index1 != 0 &&
        !election_official_alive(all, p.principal_b_index1))
        p.principal_b_index1 = 0;
    for (const std::int8_t e : std::array<std::int8_t, 4>(p.race_extras))
        if (e >= 0 && (static_cast<std::size_t>(e) >= gangs_.size() ||
                       !gangs_[static_cast<std::size_t>(e)].active))
            election::remove_participant(p, e);
    election_top_up_principals();
}

// The empty-principal top-up shared by 0x4BD090 and the 0x4BD310 tail
// (phases 1..5): first undrafted official, no minting.
void World::election_top_up_principals() {
    auto& p = politics_;
    if (p.principal_a_index1 == 0 && !p.principal_a_is_mayor)
        p.principal_a_index1 = election_draw_official(false);
    if (p.principal_b_index1 == 0)
        p.principal_b_index1 = election_draw_official(false);
}

int World::election_slot_gang(int slot) const {
    if (slot < 3 || slot > 6) return -1;
    return politics_.race_extras[static_cast<std::size_t>(slot - 3)];
}

// 0x4BDA70 (thunk 0x405B32): gang g's support over its election bitmap.
// Per block of the bitmap: content zones {4,7,9,11..14} (one-business
// blocks) stay counted — their (1,1) occupier read is discarded; every other
// block averages the 0x5A4400 resistance (hostility[g] - fear[g] + 256) >> 1
// of the occupiers on its inner 3x3 cells (types 2/3/6/7/8/9; 3/9 masters
// only, 6/7/8 the master cell only; the gang's OWN occupiers are read with
// hostility zeroed — the vt+0x68 save/zero/restore around the read; the
// civic type-8 arm has no own test). avg < 64 keeps the block (no occupier
// = avg 0 = kept); 64..163 moves it to the reluctant set; >= 164 drops it.
// Of the reluctant set, (164 - its mean avg)% survive — the first ones in
// COLUMN-major order (x outer, y inner); the survivors rejoin; the result is
// the count. Recode surfaces: the occupier attitude pair is the cell's
// tag-15 bytes (occ_hostility/occ_fear) for every occupier class — retail
// reads a gang-run cell's tag-28/30 occupier's own pair (documented
// reduction); a type-2 occupier is the premises' owner gang.
int World::election_support(int g, std::vector<std::uint8_t>& bm_bytes) const {
    if (!grid_ || g < 0 || g > 3) return 0;
    const CityGrid& grid = *grid_;
    const int W = static_cast<int>(grid.width());
    const int H = static_cast<int>(grid.height());
    BlockBits bm(W, H);
    bm.b = bm_bytes;
    BlockBits rel(W, H);
    const auto gi = static_cast<std::size_t>(g);
    long long rel_sum = 0;
    int rel_n = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (!bm.get(x, y)) continue;
            const int z = block_zone_at(grid, x, y);
            if (z == 4 || z == 7 || z == 9 || (z >= 11 && z <= 14)) continue;
            int sum = 0, n = 0;
            for (int sy = 1; sy <= 3; ++sy)
                for (int sx = 1; sx <= 3; ++sx) {
                    const Cell* c =
                        grid.at(static_cast<std::uint32_t>(x * 5 + sx),
                                static_cast<std::uint32_t>(y * 5 + sy));
                    if (!c) continue;
                    const bool master =
                        c->master_col == 0xFFFF && c->master_row == 0xFFFF;
                    bool occ = false, own_test = true;
                    int owner = -1;
                    if (c->premises) {            // type 2 (premises slot)
                        occ = c->premises->owner_gang >= 0;
                        owner = c->premises->owner_gang;
                    } else {
                        switch (c->type) {
                            case 3: case 9: case 6: case 7:
                                if (!master) break;
                                occ = c->occupied || c->runner_gang >= 0 ||
                                      c->runner_entity > 0;
                                owner = c->runner_gang;
                                break;
                            case 8:
                                if (!master) break;
                                occ = c->occupied || c->runner_gang >= 0;
                                own_test = false;
                                break;
                            default:
                                break;
                        }
                    }
                    if (!occ) continue;
                    const int h = (own_test && owner == g)
                                      ? 0
                                      : static_cast<int>(c->occ_hostility[gi]);
                    sum += (h - static_cast<int>(c->occ_fear[gi]) + 256) >> 1;
                    ++n;
                }
            const int avg = n ? sum / n : 0;
            if (avg >= 164) {
                bm.clr(x, y);
            } else if (avg >= 64) {
                bm.clr(x, y);
                rel.set(x, y);
                rel_sum += avg;
                ++rel_n;
            }
        }
    const int rel_avg = rel_sum ? static_cast<int>(rel_sum / rel_n) : 0;
    int keep = (164 - rel_avg) * rel.count() / 100;
    for (int x = 0; x < W; ++x)
        for (int y = 0; y < H; ++y) {
            if (keep) {
                if (rel.get(x, y)) --keep;
            } else {
                rel.clr(x, y);
            }
        }
    for (std::size_t i = 0; i < bm.b.size(); ++i)
        if (rel.b[i]) bm.b[i] = 1;   // 0x4122E0 OR
    bm_bytes = bm.b;
    return bm.count();
}

// The tally (0x4BD310 / 0x4BC130 dispatch on the record count).
void World::election_tally() {
    auto& p = politics_;
    p.tallies.fill(0);
    const int count = election::candidate_count(p);
    if (count < 2 || !grid_) return;
    const CityGrid& grid = *grid_;
    const int W = static_cast<int>(grid.width());
    const int H = static_cast<int>(grid.height());
    const auto& all = entities_.all();
    // 0x5A4400 on a principal: (hostility[k] - fear[k] + 256) >> 1. The mayor
    // org's pair is the CivicSentiment channel (+0x18 / +0x1C); a drawn
    // official carries its +0x18 favour byte only (Entity::official_favor —
    // the +0x1C channel is unmodeled on officials, read as 0). An empty slot
    // (retail would dereference null) reads neutral 128.
    const auto res = [&](int slot, std::size_t k) -> int {
        if (slot == 1 && p.principal_a_is_mayor)
            return (static_cast<int>(mayor_.hostility[k]) -
                    static_cast<int>(mayor_.counter[k]) + 256) >> 1;
        const std::uint32_t idx1 =
            slot == 1 ? p.principal_a_index1 : p.principal_b_index1;
        if (idx1 == 0 || idx1 > all.size()) return 128;
        return (static_cast<int>(all[idx1 - 1].official_favor[k]) + 256) >> 1;
    };
    const std::size_t ng = std::min<std::size_t>(gangs_.size(), 4);
    std::array<BlockBits, 4> bm{BlockBits(W, H), BlockBits(W, H),
                                BlockBits(W, H), BlockBits(W, H)};
    for (std::size_t g = 0; g < ng; ++g)
        bm[g] = territory_bits(grid, static_cast<int>(g));
    const auto civic_pool = [&]() {
        BlockBits civ(W, H);
        for (std::size_t i = 0; i < civ.b.size(); ++i) {
            bool held = false;
            for (std::size_t g = 0; g < ng; ++g)
                if (bm[g].b[i]) held = true;
            civ.b[i] = held ? 0 : 1;   // 0x412380 complement of the OR
        }
        clear_civic_exclusions(grid, civ);
        return civ.count();
    };
    if (count == 2) {
        // Ward_ComputeGangInfluence 0x4BC1D0: the four gangs' territory
        // sizes weighted by 256 - principal A's resistance toward each, plus
        // the civic half (rounded up) x 256, as A's share of 100.
        const int civ = civic_pool();
        int total = civ;
        long long x = static_cast<long long>((civ + (civ & 1)) >> 1) << 8;
        for (std::size_t g = 0; g < ng; ++g) {
            const int n = bm[g].count();
            total += n;
            x += static_cast<long long>(n) * (256 - res(1, g));
        }
        const int t0 =
            total ? static_cast<int>(100 * x / (static_cast<long long>(total) << 8))
                  : 0;
        p.tallies[0] = t0;
        p.tallies[1] = 100 - t0;
        return;
    }
    // Ward_DistributeSupport 0x4BC3F0 (>= 3 candidates).
    // (1) the vacant industrial pool 0x4BD7E0, allocated by the campaigning
    //     gangs' Teamsters weights (+1227 gangs only; 0x4BD890 0/1/3):
    //     quota = avail * w / sum(w), the first `quota` vacant blocks in
    //     row-major order (0x4BD9A0) join the gang's bitmap.
    BlockBits vac(W, H);
    int avail = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (block_vacant(grid, x, y)) {
                vac.set(x, y);
                ++avail;
            }
    std::array<int, 4> w{};
    int wsum = 0;
    for (std::size_t g = 0; g < ng; ++g) {
        w[g] = p.campaigning[g] ? election_campaign_weight(g) : 0;
        wsum += w[g];
    }
    if (wsum) {
        for (std::size_t g = 0; g < ng; ++g) {
            int q = avail * w[g] / wsum;
            if (!q) continue;
            for (int y = 0; y < H && q; ++y)
                for (int x = 0; x < W && q; ++x) {
                    if (!vac.get(x, y)) continue;
                    vac.clr(x, y);
                    bm[g].set(x, y);
                    --q;
                }
        }
    }
    // (2) the civic pool: blocks no gang holds, minus the 0x4BC9C0
    //     exclusions, floored at 500; split between the principals by
    //     their mean resistance over the four gangs: A takes
    //     (avgB + 1) * pool / (avgA + avgB + 2), B the rest.
    const int pool = std::max(500, civic_pool());
    int sa = 0, sb = 0;
    for (std::size_t k = 0; k < 4; ++k) {
        sa += res(1, k);
        sb += res(2, k);
    }
    const int avg_a = sa >> 2;
    const int avg_b1 = (sb >> 2) + 1;
    p.tallies[0] = avg_b1 * pool / (avg_a + avg_b1 + 1);
    p.tallies[1] = pool - p.tallies[0];
    long long total = pool;
    // (3) each standing gang: 0x4BDA70 over its (allocated) bitmap.
    for (int j = 0; j < count - 2 && j < 4; ++j) {
        const int g = p.race_extras[static_cast<std::size_t>(j)];
        if (g < 0 || static_cast<std::size_t>(g) >= ng) continue;
        std::vector<std::uint8_t> b = bm[static_cast<std::size_t>(g)].b;
        const int t = election_support(g, b);
        p.tallies[static_cast<std::size_t>(2 + j)] = t;
        total += t;
    }
    // (4) normalise to 100; the rounding remainder goes to slot 1.
    int sum = 0;
    for (auto& t : p.tallies) {
        t = static_cast<std::int32_t>(100LL * t / total);
        sum += t;
    }
    if (sum < 100) p.tallies[0] += 100 - sum;
}

// The race poll 0x4BCC50: re-tally, then the first slot with the strictly
// greatest tally (from 0).
int World::election_poll(std::int32_t* lead) {
    election_tally();
    int slot = 0;
    std::int32_t best = 0;
    const int n = election::candidate_count(politics_);
    for (int s = 1; s <= n && s <= 6; ++s)
        if (best < politics_.tallies[static_cast<std::size_t>(s - 1)]) {
            best = politics_.tallies[static_cast<std::size_t>(s - 1)];
            slot = s;
        }
    if (lead) *lead = best;
    return slot;
}

// 0x4BD310 phase 6: the strict argmax over slots 1..count. A GANG winner
// (class 30) gets its +1228 mayor latch — City Hall's org record stays (the
// gang flag is never cleared by the race machine). An official winner other
// than the seated org record replaces the org (new 0xBC org, ctor 0x4C2E20:
// the counter restarts at 4) and is installed at City Hall. Reductions: the
// recode keeps one mayor_gang (a later gang winner replaces it where retail
// would latch a second +1228), and the CivicSentiment pair carries over to
// the new org record.
void World::election_resolve() {
    auto& p = politics_;
    int win = 0;
    std::int32_t best = 0;
    const int n = election::candidate_count(p);
    for (int s = 1; s <= n && s <= 6; ++s)
        if (p.tallies[static_cast<std::size_t>(s - 1)] > best) {
            best = p.tallies[static_cast<std::size_t>(s - 1)];
            win = s;
        }
    std::size_t human = SIZE_MAX;
    for (std::size_t g = 0; g < gangs_.size(); ++g)
        if (gangs_[g].human) { human = g; break; }
    const int wg = election_slot_gang(win);
    if (wg >= 0) {
        const bool rival_win = static_cast<std::size_t>(wg) != human &&
                               p.mayor_gang != wg;
        p.mayor_gang = wg;
        if (human < 4 && p.campaigning[human] && rival_win)
            lost_election_ = true;
        sim_log("politics: election day week %u — gang %d '%s' takes City "
                "Hall (tally %d%%)",
                week_, wg, gangs_[static_cast<std::size_t>(wg)].name.c_str(),
                best);
        return;
    }
    if (win == 1 && p.principal_a_is_mayor) {
        sim_log("politics: election day week %u — the incumbent mayor holds "
                "City Hall (tally %d%%)",
                week_, best);
        return;
    }
    const std::uint32_t person =
        win == 1 ? p.principal_a_index1 : win == 2 ? p.principal_b_index1 : 0;
    if (win == 0 || person == 0) return;
    p.mayor_org = true;
    p.mayor_person_index1 = person;
    p.mayor_counter = 4;
    sim_log("politics: election day week %u — official #%u takes City Hall "
            "(tally %d%%)",
            week_, person, best);
}

// 0x4BD310 phase 7: the record resets (the gangs' +1227 flags are untouched).
void World::election_reset_race() {
    auto& p = politics_;
    p.race_phase = 0;
    p.race_repeat = false;
    p.race_extras.fill(-1);
    p.tallies.fill(0);
    p.principal_a_index1 = 0;
    p.principal_b_index1 = 0;
    p.principal_a_is_mayor = false;
    p.race_active = false;
    p.race_by_death = false;
}

// The weekly election step (0x65FA00 L458-461, BEFORE the four
// 0x6CFB30 finance cores at L478-485 — the tally reads the pre-finance
// treasuries, and the week's campaign upkeep is charged after it).
void World::run_weekly_election() {
    auto& p = politics_;
    // A seated mayor person's death removes the org (0x4C3280: city[169] = 0)
    // and calls an election — a race begin when none runs, else the refresh
    // + re-tally of the running race. (The recode detects the death at the
    // weekly step; the unnamed authored org has no person and cannot die.)
    if (p.mayor_org && p.mayor_person_index1 > 0 &&
        !election_official_alive(entities_.all(), p.mayor_person_index1)) {
        p.mayor_org = false;
        p.mayor_person_index1 = 0;
        if (p.race_phase == 0) {
            election_begin_race(true);
        } else {
            election_refresh_candidates();
            election_tally();
        }
    }
    // ---- 0x4BD310: the race tick (L458) -------------------------------------
    if (p.race_phase != 0) {
        election_refresh_candidates();
        election_tally();
        if (p.race_repeat)
            p.race_repeat = false;
        else
            ++p.race_phase;
        if (p.race_phase == 6) {
            election_tally();   // 0x4BC130
            election_resolve();
            p.race_active = false;   // the result week: the race has run
        } else if (p.race_phase > 6) {
            election_reset_race();
        } else {
            election_top_up_principals();
        }
    }
    // ---- 0x4C32F0: the mayor org's weekly (L461) — the 22-week cadence -----
    if (p.mayor_org && ++p.mayor_counter > 21) {
        p.mayor_counter = 0;
        election_begin_race(false);
    }
    // / S16: the same weekly pulls the police chief's A
    // toward the mayor's own: A[g] += (mayor A[g] - A[g]) / 10, integer division
    // toward 0, through vt+0x6C (@0x4C33B2, clamped). C7: g2 156 -> 164 at the first
    // rollover against the mayor's 239. The pass over the city+0xE4 list that follows
    // is not ported.
    if (p.mayor_org)
        for (std::size_t g = 0; g < 4; ++g) {
            const int a = chief_.a[g];
            chief_.a[g] = static_cast<std::uint8_t>(
                std::clamp(a + (static_cast<int>(mayor_.hostility[g]) - a) / 10, 0, 255));
        }
}

// ---- police department staffing --------------------------
//
// The original keeps the force as FIVE role rosters formed weekly from the
// constable pool by the six former functions (0x56D5E0 step 11, fixed order:
// guard +0x118 -> station posts +0x198 -> patrol +0x138 -> investigations
// +0x158 -> backup +0x178). Guard/patrol detail sizes come from the
// business-type record bytes +0x47..+0x4A (Economics "mn/mx Pl G"/"mn/mx Pl
// P", LV-band interpolated min->max — the interpolation itself is untraced,
// staged as the block's LV band /15), station-post sizes from byte +0x80
// ("Mn POut", civic buildings), and the mayor's patrol budget (Constants
// "mayor allocation of police for patrols" /1320) caps the street
// allocation. Everyone left waits inside the station as the backup/pool
// reserve. Replenish tops the pool toward the scenario's baked per-station
// baseline (never the blanket Constants-400 — the caa05eb swarm fix).

int World::nearest_police_station(int col, int row) const {
    int best = -1, best_d = 1 << 30;
    for (std::size_t s = 0; s < police_stations_.size(); ++s) {
        const int dc = col - police_stations_[s].col;
        const int dr = row - police_stations_[s].row;
        const int d = std::max(dc < 0 ? -dc : dc, dr < 0 ? -dr : dr);
        if (d < best_d) { best_d = d; best = static_cast<int>(s); }
    }
    return best;
}

void World::seed_police_duty() {
    police_details_.clear();
    police_stations_.clear();
    police_duty_.clear();
    police_pulled_.clear();

    // Station registry = the cells where the scenario stacks the force
    // (police+0xEA0 dept HQ + musters). 4+ officers in one cell = a roster.
    const auto& all = entities_.all();
    std::vector<std::pair<std::uint32_t, int>> stacks;   // packed cell -> count
    for (const Entity& e : all) {
        if (!is_police(e)) continue;
        const std::uint32_t key =
            (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
        bool found = false;
        for (auto& s : stacks)
            if (s.first == key) { ++s.second; found = true; break; }
        if (!found) stacks.push_back({key, 1});
    }
    for (const auto& s : stacks) {
        if (s.second < 4) continue;
        PoliceStation st;
        st.col = static_cast<std::uint16_t>(s.first & 0xFFFF);
        st.row = static_cast<std::uint16_t>(s.first >> 16);
        st.baseline = s.second;
        police_stations_.push_back(st);
    }

    // Beat quotas: Economics.xtx "Police Headquarters" min/max Police Patrol
    // = 2..6 constables walking beats per station.
    std::vector<int> quota(police_stations_.size(), 0);
    for (std::size_t s = 0; s < quota.size(); ++s)
        quota[s] = 2 + static_cast<int>(rng_->below(5));

    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_police(e)) continue;
        PoliceDuty duty;
        duty.station = static_cast<std::int16_t>(
            nearest_police_station(e.fine_col, e.fine_row));
        // Sergeants (authored beat bitmaps) and off-station officers are the
        // scenario's street presence: they always patrol from their own
        // anchor. Stacked constables fill the station's beat quota first,
        // then bank as the indoor reserve.
        bool at_station = false;
        if (duty.station >= 0) {
            const PoliceStation& st =
                police_stations_[static_cast<std::size_t>(duty.station)];
            at_station = st.col == e.fine_col && st.row == e.fine_row;
        }
        if (e.raw_tag != 17 || !at_station) {
            duty.role = kPolicePatrol;
            duty.authored = true;   // scenario street presence: keep forever
        } else if (duty.station >= 0 &&
                   quota[static_cast<std::size_t>(duty.station)] > 0) {
            duty.role = kPolicePatrol;   // day-one beats; re-rostered weekly
            --quota[static_cast<std::size_t>(duty.station)];
        } else {
            duty.role = kPoliceReserve;  // responds to alerts/arrests
        }
        police_duty_[static_cast<std::uint32_t>(i)] = duty;
        if (duty.role == kPolicePatrol) {
            Order patrol;
            patrol.kind = OrderKind::Patrol;
            patrol.flags = kOrderAutoIssued | kOrderWeeklyRepeat;
            patrol.patrol_radius = 6;
            orders_.assign(i, patrol);
        }
    }
}

void World::police_mark_pulled(std::size_t entity_index) {
    const auto idx = static_cast<std::uint32_t>(entity_index);
    for (std::uint32_t p : police_pulled_)
        if (p == idx) return;
    police_pulled_.push_back(idx);
}

// Park the officer back inside the station (the original re-enters the
// building after "Walking to police station"; the roster stack is indoors).
void World::police_snap_home(std::size_t entity_index, const PoliceStation& st) {
    Entity& e = entities_.all_mutable()[entity_index];
    e.fine_col = st.col;
    e.fine_row = st.row;
    e.sub_x = 48;
    e.sub_y = 48;
    e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
    e.frame = 0;
    movement_.cancel_goto(entity_index);
    movement_.set_controlled(entity_index, true);
}

// Restore duty for officers whose incident resolved (order queue empty):
// beat officers resume their patrol, reserves walk back to the station and
// re-enter. `force_snap` (weekly upkeep) re-parents stragglers immediately —
// the original's weekly redistribution pass.
void World::police_restore_duty(bool force_snap) {
    auto& all = entities_.all_mutable();
    std::size_t out = 0;
    for (std::size_t k = 0; k < police_pulled_.size(); ++k) {
        const std::uint32_t idx = police_pulled_[k];
        if (idx >= all.size()) continue;                    // stale handle
        Entity& e = all[idx];
        if (!e.alive) continue;                             // fell in the line of duty
        // A live raid-squad member is the squad's until it disbands
        // (retail +0x88, the rule the weekly pass and the dispatchers apply),
        // and a man in a car is on his ride. execute_police_raid marks the
        // whole squad pulled and then clears the orders of the ones who ride
        // home, so this read them as done: the driver got a walk-home GoTo
        // over his ride (which recalled it) and the hidden riders after him,
        // and the fleet car stayed at the raid site. He keeps his place on the
        // list and is shepherded once the squad has let him go.
        if (raid_squads_.is_member(idx) || e.aboard || driving_.riding(idx)) {
            police_pulled_[out++] = idx;
            continue;
        }
        const OrderQueue* q = orders_.queue(idx);
        if (q && q->has_current()) {                        // still working
            police_pulled_[out++] = idx;
            continue;
        }
        auto it = police_duty_.find(idx);
        if (it == police_duty_.end()) continue;
        if (it->second.role == kPolicePatrol && it->second.authored) {
            Order patrol;
            patrol.kind = OrderKind::Patrol;
            patrol.flags = kOrderAutoIssued | kOrderWeeklyRepeat;
            patrol.patrol_radius = 6;
            orders_.assign(idx, patrol);                    // resume the beat
            continue;
        }
        // Detail members (guard/post/patrol/investigation) whose incident
        // resolved fall back to the reserve; the weekly formers re-roster.
        if (it->second.role != kPoliceReserve) {
            it->second.role = kPoliceReserve;
            e.patrol_area.reset();   // drop any synthetic beat bitmap
        }
        if (it->second.station < 0) continue;
        const PoliceStation& st =
            police_stations_[static_cast<std::size_t>(it->second.station)];
        const int d = std::max(std::abs(static_cast<int>(e.fine_col) - st.col),
                               std::abs(static_cast<int>(e.fine_row) - st.row));
        if (d <= 2 || force_snap) {
            police_snap_home(idx, st);
            continue;
        }
        // Walk home first (GoTo routes to the station's pavement ring);
        // stays on the shepherd list until close enough to re-enter.
        Order home;
        home.kind = OrderKind::GoTo;
        home.flags = kOrderAutoIssued;
        home.dest_col = st.col;
        home.dest_row = st.row;
        orders_.assign(idx, home);
        police_pulled_[out++] = idx;
    }
    police_pulled_.resize(out);
}

// Weekly department upkeep (PoliceDept weekly upkeep 0x56D5E0 staged):
// re-parent every idle officer to their duty (patrols re-issued, reserves
// snapped back into the station) and top each station's roster back up to
// its scenario baseline — bounded: never spawns beyond the baked force.
void World::police_weekly_upkeep() {
    if (police_stations_.empty()) return;
    // Drain the shepherd list first: pulled officers whose incident resolved
    // go straight back to duty (stragglers snap home — the redistribution).
    police_restore_duty(/*force_snap=*/true);
    police_disband_backup();
    auto& all = entities_.all_mutable();

    // Duty heal for officers unknown to the map (save-import cohorts): bind
    // to the nearest station; officers standing ON a station cell join its
    // reserve, strays keep walking beats from their own anchor.
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_police(e) || !e.alive) continue;
        const auto idx = static_cast<std::uint32_t>(i);
        if (police_duty_.find(idx) != police_duty_.end()) continue;
        PoliceDuty duty;
        duty.station = static_cast<std::int16_t>(
            nearest_police_station(e.fine_col, e.fine_row));
        bool at_station = false;
        if (duty.station >= 0) {
            const PoliceStation& st =
                police_stations_[static_cast<std::size_t>(duty.station)];
            at_station = st.col == e.fine_col && st.row == e.fine_row;
        }
        duty.role = at_station ? kPoliceReserve : kPolicePatrol;
        // A stray is street presence, as seed_police_duty marks the
        // same case. Left unauthored, the detail reset below read him as a
        // week's detail, sent him to the reserve and snapped him into the
        // station he was never in.
        duty.authored = !at_station;
        police_duty_[idx] = duty;
    }

    // Re-parent idle officers; clear foreign auto-patrols off reserves (the
    // save-import path hands every officer a patrol). Detail roles (guard/
    // post/patrol/investigation) are reset here — the squad weekly reset
    // (0x56D5E0 steps 4-5: units parked, station refs cleared) — and the
    // formers below re-roster them from the pool.
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_police(e) || !e.alive) continue;
        const auto idx = static_cast<std::uint32_t>(i);
        auto it = police_duty_.find(idx);
        if (it == police_duty_.end()) continue;
        // Live squad members are off the pool here too (retail +0x88 —
        // the same rule the alert/arrest dispatchers apply). Members RIDING
        // the fleet car are order-less by design: without this
        // skip a rollover mid-ride re-parented them (snap-home / patrol
        // re-issue), racing the ride into its abort fallback. Orphaned
        // holds (no live squad) still fall through to the Stand sweep.
        if (raid_squads_.is_member(i)) continue;
        if (!it->second.authored && it->second.role != kPoliceReserve) {
            // Detail disbands — but never wipe an arrest in flight (the
            // escort finishes, then the officer rejoins the reserve).
            const OrderQueue* dq = orders_.queue(i);
            const bool arresting =
                dq && dq->has_current() &&
                dq->current()->kind == OrderKind::ArrestEscort;
            if (!arresting) {
                orders_.clear(i);
                it->second.role = kPoliceReserve;
                entities_.all_mutable()[i].patrol_area.reset();
            }
        }
        const OrderQueue* q = orders_.queue(i);
        const bool busy = q && q->has_current();
        if (it->second.role == kPoliceReserve && busy &&
            q->current()->kind == OrderKind::Patrol &&
            (q->current()->flags & kOrderAutoIssued)) {
            orders_.clear(i);   // reserves don't walk beats
        } else if (it->second.role == kPoliceReserve && busy &&
                   q->current()->kind == OrderKind::Stand &&
                   (q->current()->flags & kOrderAutoIssued) &&
                   !raid_squads_.is_member(i)) {
            // Orphaned raid-squad hold (staging note): squads
            // are transient, so a mid-raid save reloads officers parked on
            // their auto-issued Stand with no squad to release them —
            // sweep those back to the reserve. Station posts keep theirs
            // (role kPoliceStationPost), live members keep theirs.
            orders_.clear(i);
        }
        const OrderQueue* q2 = orders_.queue(i);
        if (q2 && q2->has_current()) continue;   // mid-arrest/mid-walk: leave
        if (it->second.role == kPolicePatrol && it->second.authored) {
            Order patrol;
            patrol.kind = OrderKind::Patrol;
            patrol.flags = kOrderAutoIssued | kOrderWeeklyRepeat;
            patrol.patrol_radius = 6;
            orders_.assign(i, patrol);
        } else if (it->second.station >= 0) {
            const PoliceStation& st =
                police_stations_[static_cast<std::size_t>(it->second.station)];
            if (e.fine_col != st.col || e.fine_row != st.row)
                police_snap_home(i, st);
        }
    }

    // Roster replenish: top up to the scenario baseline per station (the
    // 0x56DF04 top-up loop, bounded by the baked force instead of the
    // Constants-400 blanket). Fallen officers are replaced at the station.
    std::vector<int> live(police_stations_.size(), 0);
    for (const auto& [idx, duty] : police_duty_) {
        if (duty.station < 0 || idx >= all.size()) continue;
        if (!all[idx].alive || !is_police(all[idx])) continue;
        ++live[static_cast<std::size_t>(duty.station)];
    }
    // Clone the uniform appearance from a live constable (rows 1620+ are the
    // police appearances; fall back to the constable base row). Copy the
    // values out: entities_.add() below reallocates the store.
    std::uint16_t uniform_row = 1620;
    std::uint8_t uniform_anim = 16;
    for (const Entity& e : all)
        if (e.alive && e.raw_tag == 17) {
            uniform_row = e.sprite_row;
            uniform_anim = e.anim_id;
            break;
        }
    // Fresh constables roll a stat quartet in the scenario data's authored
    // ranges (probe_police_stats.py over the stock scenes: melee 23..252,
    // firearms 20..47, dodge 11..50); street replacements carry pistols.
    const auto roll_police_stats = [&]() {
        return std::array<std::uint8_t, 4>{
            static_cast<std::uint8_t>(64 + rng_->below(128)),
            static_cast<std::uint8_t>(20 + rng_->below(28)),
            static_cast<std::uint8_t>(12 + rng_->below(38)),
            9};
    };
    int spawned = 0;
    for (std::size_t s = 0; s < police_stations_.size(); ++s) {
        const PoliceStation& st = police_stations_[s];
        for (int need = st.baseline - live[s]; need > 0; --need) {
            Entity e;
            e.id = 0xFFC00000u + static_cast<std::uint32_t>(entities_.id_size());
            e.kind = EntityKind::Person;
            e.raw_tag = 17;
            e.source_section = 0xFE;      // runtime replenish (not scenario data)
            e.gang = -1;
            e.fine_col = st.col;
            e.fine_row = st.row;
            e.sub_x = 48;
            e.sub_y = 48;
            e.sprite_row = uniform_row;
            e.anim_id = uniform_anim;
            e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
            e.police_stats = roll_police_stats();
            roll_minted_face(e);   // Mobile_init2's +0x24 roll
            entities_.add(e);
            PoliceDuty duty;
            duty.role = 0;                // replacements join the reserve
            duty.station = static_cast<std::int16_t>(s);
            police_duty_[static_cast<std::uint32_t>(entities_.size() - 1)] = duty;
            ++spawned;
        }
    }
    // Dept-level top-up (0x56D5E0 step 7): need = POLICE_IN_CITY (Constants
    // #9, 400) - CountPolice; the fresh constables spawn at the dept HQ
    // (the largest station) INTO THE POOL — they wait indoors, so honoring
    // the constant no longer recreates the caa05eb patrol swarm.
    if (!police_stations_.empty()) {
        int count_police = 0;
        for (const Entity& e : all)
            if (is_police(e) && e.alive) ++count_police;
        std::size_t hq = 0;
        for (std::size_t s = 1; s < police_stations_.size(); ++s)
            if (police_stations_[s].baseline > police_stations_[hq].baseline)
                hq = s;
        const int target = data::constant_or(
            constants_, data::GameConstants::kPoliceInCity, 400);
        for (int need = target - count_police; need > 0; --need) {
            Entity e;
            e.id = 0xFFC00000u + static_cast<std::uint32_t>(entities_.id_size());
            e.kind = EntityKind::Person;
            e.raw_tag = 17;
            e.source_section = 0xFE;
            e.gang = -1;
            e.fine_col = police_stations_[hq].col;
            e.fine_row = police_stations_[hq].row;
            e.sub_x = 48;
            e.sub_y = 48;
            e.sprite_row = uniform_row;
            e.anim_id = uniform_anim;
            e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
            e.police_stats = roll_police_stats();
            roll_minted_face(e);   // Mobile_init2's +0x24 roll
            entities_.add(e);
            PoliceDuty duty;
            duty.role = kPoliceReserve;
            duty.station = static_cast<std::int16_t>(hq);
            police_duty_[static_cast<std::uint32_t>(entities_.size() - 1)] =
                duty;
            ++spawned;
        }
    }
    // The new constables only (register_new_people); the old rebind put
    // every walker back to Stand and every civilian back Inside.
    if (spawned > 0 && grid_)
        register_new_people(entities_.size() - static_cast<std::size_t>(spawned));

    // The six weekly formers (0x56D5E0 step 11): guard details, station
    // posts, patrol details, investigation details, backup — in that order.
    police_form_details();
}

// The five squad-role rosters (04 §4.1): pull constables from the reserve
// pool and give each detail its week's standing order. Guard/patrol counts
// interpolate the Economics min..max columns by the block's LV band (the
// exact interpolation is untraced — 04 §4.1 note); the patrol street
// allocation is capped by the mayor's budget (city LV sum / Constants
// #135). Without the Economics table only the station posts and the beat
// fallback form (documented fallback).
// The per-anchor step of the weekly police
// allocators 0x575330 (guard, record kind 1, economics +0x47/+0x48) and
// 0x575F40 (patrol, kind 14, +0x49/+0x4A), run at the scenario build and at each
// rollover (0x56E72A / 0x56E73A). A new record starts at the minimum with
// countdown 8. A burning block within 4 (0x666EA0) adds 2 up to the maximum and
// re-arms the countdown; otherwise the countdown falls and at <= 0 the target
// returns to the minimum. Reductions: the cell flag window bit 0x20 (the arm that
// bumps every record of the business kind) stays clear, its writer is unread;
// crews are rebuilt from the reserve each week instead of moved one at a time.
const data::EconomicsRow* World::police_econ_row(const Cell& c) const {
    if (!economics_) return nullptr;
    // city[629] = 156 is the municipal group base (read live, 1.2).
    const std::size_t k = c.type == 8
                              ? (c.civic_kind == 0xFF
                                     ? economics_->rows().size()
                                     : std::size_t{156} + c.civic_kind)
                              : static_cast<std::size_t>(c.biz_kind);
    return k < economics_->rows().size() ? &economics_->rows()[k] : nullptr;
}

// The formers' `0x408AEE(&x, &y); if (x,y) moved,
// skip` test, 0x5C4610. A type-3 part forwards to its master. A municipal
// building has no master word: 0x5C4A60 takes the least (x, then y) of the
// block's nine inner cells of the same sub-kind whose door test 0x60A510 passes,
// else the first cell of that sub-kind in the block. Read live over Scene1's 16
// municipal buildings (tests/test_police_standing.cpp).
bool World::police_anchor_cell(const Cell& c) const {
    if (c.type == 3) return c.master_col == 0xFFFF && c.master_row == 0xFFFF;
    if (c.type != 8 || !grid_) return false;
    const int bx = c.fine_col - c.fine_col % 5, by = c.fine_row - c.fine_row % 5;
    const auto same_kind = [&](int x, int y) {
        const Cell* s = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        return s && s->type == 8 && s->civic_kind == c.civic_kind;
    };
    // 0x60A510: at the block centre the scan steps one column west and fails
    // when that cell isn't a building (0x6071E0 has no such gate).
    const auto door_ok = [&](int x, int y) {
        if (x % 5 == 2 && y % 5 == 2) {
            const Cell* w = grid_->at(static_cast<std::uint32_t>(x - 1),
                                      static_cast<std::uint32_t>(y));
            if (!w || w->type < 1 || w->type > 10) return false;
        }
        return civilians_.has_door(x, y, movement_);
    };
    for (int dx = 1; dx <= 3; ++dx)
        for (int dy = 1; dy <= 3; ++dy)
            if (same_kind(bx + dx, by + dy) && door_ok(bx + dx, by + dy))
                return c.fine_col == bx + dx && c.fine_row == by + dy;
    for (int dx = 0; dx < 5; ++dx)
        for (int dy = 0; dy < 5; ++dy)
            if (same_kind(bx + dx, by + dy))
                return c.fine_col == bx + dx && c.fine_row == by + dy;
    return false;
}

// The formers' walk: x outer, y inner, the block anchors of GetType 3 and 8.
std::vector<const Cell*> World::police_anchor_cells() const {
    std::vector<const Cell*> out;
    if (!grid_) return out;
    for (std::uint32_t x = 0; x < grid_->fine_width(); ++x)
        for (std::uint32_t y = 0; y < grid_->fine_height(); ++y) {
            const Cell* c = grid_->at(x, y);
            if (c && police_anchor_cell(*c)) out.push_back(c);
        }
    return out;
}

void World::police_details_step() {
    if (!grid_) return;
    // The door test reads through these; a moved World re-anchors them only on
    // its next advance.
    movement_.set_grid(&*grid_);
    civilians_.set_grid(&*grid_);
    const std::vector<const Cell*> anchors = police_anchor_cells();
    for (const std::uint8_t kind : {std::uint8_t{1}, std::uint8_t{14}}) {
        for (const Cell* cp : anchors) {
            const Cell& c = *cp;
            const data::EconomicsRow* row = police_econ_row(c);
            if (!row) continue;
            const int mn = kind == 1 ? row->min_police_guard : row->min_police_patrol;
            const int mx = kind == 1 ? row->max_police_guard : row->max_police_patrol;
            PoliceDetailRecord* rec = nullptr;
            for (PoliceDetailRecord& r : police_details_)
                if (r.kind == kind && r.col == c.fine_col && r.row == c.fine_row) {
                    rec = &r;
                    break;
                }
            if (!rec) {
                police_details_.push_back({c.fine_col, c.fine_row, kind, mn, 8});
                rec = &police_details_.back();
            }
            if (FireSystem::any_burning_block_near(*grid_, c.fine_col, c.fine_row)) {
                rec->countdown = 8;
                rec->target = std::min(rec->target + 2, mx);
            } else if (--rec->countdown <= 0) {
                rec->target = mn;
            }
        }
    }
}

int World::police_detail_target(std::uint8_t kind, std::uint16_t col,
                                std::uint16_t row) const {
    for (const PoliceDetailRecord& r : police_details_)
        if (r.kind == kind && r.col == col && r.row == row) return r.target;
    return 0;
}

bool World::is_police_backup_car(const Entity& e) {
    return e.kind == EntityKind::Vehicle && (e.id >> 24) == 0xFBu;
}

// The former's cars stand on the kerb lanes around the department HQ (live at the
// former: (95,53) (95,52) (95,51) (96,50) ... round the (96,52) anchor).
void World::police_park_backup_cars() {
    if (!grid_) return;
    auto& all = entities_.all_mutable();
    int hc = -1, hr = -1, most = -1;
    for (const PoliceStation& st : police_stations_)
        if (st.baseline > most) {
            most = st.baseline;
            hc = st.col;
            hr = st.row;
        }
    if (hc < 0) {
        std::vector<std::pair<std::uint32_t, int>> stacks;
        for (const Entity& e : all) {
            if (!is_police(e)) continue;
            const std::uint32_t key = (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
            bool found = false;
            for (auto& st : stacks)
                if (st.first == key) { ++st.second; found = true; break; }
            if (!found) stacks.push_back({key, 1});
        }
        for (const auto& st : stacks)
            if (st.second >= 4 && st.second > most) {
                most = st.second;
                hc = static_cast<int>(st.first & 0xFFFF);
                hr = static_cast<int>(st.first >> 16);
            }
    }
    if (hc < 0) return;
    std::vector<std::pair<int, int>> taken;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Vehicle && !is_police_backup_car(e))
            taken.push_back({e.fine_col, e.fine_row});
    int rad = 1, dy = -1, dx = -2;
    const auto next_cell = [&](int& c, int& r, int& sh) {
        for (; rad <= 24; ++rad, dy = -rad, dx = -rad - 1) {
            for (; dy <= rad; ++dy, dx = -rad - 1) {
                while (++dx <= rad) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    c = hc + dx;
                    r = hr + dy;
                    if (c < 0 || r < 0 || c >= static_cast<int>(grid_->fine_width()) ||
                        r >= static_cast<int>(grid_->fine_height()))
                        continue;
                    const Cell* cell = grid_->at(static_cast<std::uint32_t>(c),
                                                 static_cast<std::uint32_t>(r));
                    if (!cell || cell->type != 0) continue;
                    sh = cell->shape & 0x7F;
                    if (!(sh <= 3 || (sh >= 8 && sh <= 11))) continue;
                    if (std::find(taken.begin(), taken.end(), std::make_pair(c, r)) != taken.end())
                        continue;
                    return true;
                }
            }
        }
        return false;
    };
    for (Entity& e : all) {
        if (!is_police_backup_car(e) || !e.alive) continue;
        int c = 0, r = 0, sh = 0;
        if (!next_cell(c, r, sh)) return;
        int ddx = 0, ddy = 0;
        if (sh == 0 || sh == 8) ddy = 1;
        else if (sh == 1 || sh == 9) ddy = -1;
        else if (sh == 2 || sh == 10) ddx = -1;
        else ddx = 1;
        const int band = (ddy > 0 || ddx < 0) ? 52 : 44;
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = static_cast<std::int8_t>(ddx != 0 ? 48 : band);
        e.sub_y = static_cast<std::int8_t>(ddx != 0 ? band : 48);
        e.facing = (ddx > 0) ? 4 : (ddx < 0) ? 12 : (ddy > 0) ? 8 : 0;
    }
}

// The rollover purges +0x178 and the former makes new squads at the HQ, whatever
// they were doing: rides end, riders are back on foot for the snap home.
void World::police_disband_backup() {
    auto& all = entities_.all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto it = police_duty_.find(static_cast<std::uint32_t>(i));
        if (it == police_duty_.end() || it->second.role != kPoliceBackup) continue;
        driving_.end_ride(entities_, i, movement_);
        all[i].aboard = false;
        all[i].vehicle_index1 = 0;
    }
    backup_squads_.clear();
    backup_dirty_ = false;
}

// One squad's week, leg by leg: ride towards a random point of the order's
// area (0x4D9280), alight at the kerb, walk the rest, walk back and drive again. A
// squad's rider list and leg phase are rebuilt from the orders after a load, which
// restarts the leg; the ride itself resumes from the journey in the save.
void World::pump_police_backup(int scale) {
    auto& all = entities_.all_mutable();
    if (backup_dirty_) {
        backup_dirty_ = false;
        backup_squads_.clear();
        // The heads first, then the men. In one pass over the store a
        // man whose index is below his head's came before the squad existed and
        // was dropped: he never boarded and walked after the car. The former
        // draws from a pool the investigation former has reordered (its
        // detective swap), so a head need not be the lowest index of his squad.
        const auto backup_order = [&](std::size_t i) -> const Order* {
            const auto it = police_duty_.find(static_cast<std::uint32_t>(i));
            if (it == police_duty_.end() || it->second.role != kPoliceBackup) return nullptr;
            const OrderQueue* q = orders_.queue(i);
            const Order* o = q && q->has_current() ? q->current() : nullptr;
            return o && o->kind == OrderKind::Patrol ? o : nullptr;
        };
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Order* o = backup_order(i);
            if (!o || o->target_index1 != 0) continue;
            PoliceBackupSquad sq;
            sq.head = static_cast<std::uint32_t>(i);
            sq.car1 = static_cast<std::uint32_t>(o->money);
            backup_squads_.push_back(sq);
        }
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Order* o = backup_order(i);
            if (!o || o->target_index1 == 0) continue;
            for (PoliceBackupSquad& sq : backup_squads_)
                if (sq.head + 1 == o->target_index1) sq.men.push_back(static_cast<std::uint32_t>(i));
        }
    }
    for (PoliceBackupSquad& sq : backup_squads_) {
        // A squad names store indices; one that is not in this store is
        // skipped whole, and a man who is not is no rider of it.
        if (sq.head >= all.size()) continue;
        if (sq.car1 == 0 || sq.car1 > all.size() || driving_.riding(sq.head)) continue;
        sq.men.erase(std::remove_if(sq.men.begin(), sq.men.end(),
                                    [&](std::uint32_t m) { return m >= all.size(); }),
                     sq.men.end());
        Entity& h = all[sq.head];
        for (const std::uint32_t m : sq.men)
            if (all[m].aboard && all[m].vehicle_index1 == sq.car1) {
                all[m].aboard = false;
                all[m].vehicle_index1 = 0;
                all[m].fine_col = h.fine_col;
                all[m].fine_row = h.fine_row;
                all[m].sub_x = h.sub_x;
                all[m].sub_y = h.sub_y;
                movement_.ensure_agent(m);
            }
        const OrderQueue* q = orders_.queue(sq.head);
        const Order* o = q && q->has_current() ? q->current() : nullptr;
        if (!o || o->kind != OrderKind::Patrol || !h.alive || h.custody || !h.on_map()) continue;
        if (sq.phase == 1) {
            // Live, a squad off its parked car stood at most 11 cells from it.
            const int far = std::max(std::abs(int(h.fine_col) - sq.dest_col),
                                     std::abs(int(h.fine_row) - sq.dest_row));
            sq.phase = far <= 11 && movement_.order_goto(sq.head, sq.dest_col, sq.dest_row) ? 2 : 0;
            continue;
        }
        if (sq.phase == 2) {
            if (!movement_.goto_done(sq.head)) continue;
            sq.phase = 0;
        }
        // The squad's Patrol tick 0x7476E0 (0x743CE0 case 0xE), run when its goal
        // stack is empty. Not gathered (vt+0xD0, 0x744FE0: a man still on a leg):
        // Stop(0, rand(0x2D5) % 64 + 48) and vt+0x80, so it waits 48..111 ticks
        // and looks again. Gathered: dest := a random point of the area, then the
        // squad's move 0x744A70: the car when it stands more than 1800 fine units
        // from the point on an axis, or across the river (0x606670); else a walk.
        // (The old 32-pump retry after every leg had no retail address.)
        if (sq.retry > 0) {   // the Stop goal's count-down, by the speed
            sq.retry = static_cast<std::uint8_t>(sq.retry > scale ? sq.retry - scale : 0);
            continue;
        }
        bool gathered = true;
        for (const std::uint32_t m : sq.men) {
            if (!all[m].alive || all[m].custody || !all[m].on_map()) continue;
            const MovementSystem::WalkProbe wp = movement_.walk_probe(m);
            if (wp.has_agent && wp.directed && !wp.done) gathered = false;   // on a leg
        }
        if (!gathered) {
            sq.retry = static_cast<std::uint8_t>(rng_->next_u32() % 64u + 48u);
            continue;
        }
        int tc = 0, tr = 0;
        if (!orders_.random_area_point(*o, movement_, *rng_, tc, tr)) continue;
        const bool drive = driving_.vehicle_wanted(h, all[sq.car1 - 1], tc, tr);
        if (!drive || !driving_.start_squad_ride(entities_, sq.head, sq.car1 - 1,
                                                 static_cast<std::uint16_t>(tc),
                                                 static_cast<std::uint16_t>(tr), movement_)) {
            // 0x744A70's walk arm (route 0x568870 case 0 to the point; the men take
            // the copy, the Patrol executor's head leg). CHOICE: a car trip the
            // recode's lane router refuses walks too; retail's car goal (type 10)
            // has no refusal.
            if (movement_.order_goto(sq.head, tc, tr)) {
                sq.phase = 2;
                sq.dest_col = static_cast<std::uint16_t>(tc);
                sq.dest_row = static_cast<std::uint16_t>(tr);
            }
            continue;
        }
        sq.phase = 1;
        sq.dest_col = static_cast<std::uint16_t>(tc);
        sq.dest_row = static_cast<std::uint16_t>(tr);
        for (const std::uint32_t m : sq.men) {
            const OrderQueue* mq = orders_.queue(m);
            if (!all[m].alive || all[m].custody || !mq || !mq->has_current() ||
                mq->current()->kind != OrderKind::Patrol)
                continue;
            all[m].aboard = true;
            all[m].vehicle_index1 = sq.car1;
        }
    }
}

int World::police_beat_budget(int committed) const {
    if (committed > 100) committed = 100;
    int sentiment_sum = 0;
    for (std::size_t g = 0; g < 4; ++g)
        sentiment_sum += static_cast<int>(mayor_.hostility[g]) -
                         static_cast<int>(mayor_.counter[g]);
    const int budget = static_cast<int>(
        static_cast<long long>(committed) * ((sentiment_sum >> 2) + 355) /
        std::max<std::int32_t>(
            1, data::constant_or(
                   constants_,
                   data::GameConstants::kMayorPolicePatrolDivisor, 1320)));
    return budget < 2 ? 2 : budget;
}

// The mayor factory 0x4C2FD0 rolls the org record's attitude pair: one
// hostility and one fear for the whole city, each gang within -32..+31 of them
// (0x27F, 0x280, & 0x3F, saturated), then the opponents byte city+0x25BD moves a
// human gang's hostility -64 (0) or +64 (2). Scene1 read live, Passive, week 1:
// 170/255/239/255 against 40/12/11/60, so 0x4C3190 gives 41 beats from 100; the
// calm zeros gave 26. Then the rollover pass 0x56D5E0 runs at the scene build
// (bt 0x56E72A < 0x65652B), which is what walks the street in week 0. The recode
// does both on the first running tick, as the planning halt must stay frozen.
void World::police_scene_build() {
    police_scene_built_ = true;
    // A world with no Economics table is a test fixture (the app always wires one):
    // it never reaches the police formers, and its streams stay as they were.
    if (!economics_) return;
    const auto roll = [&](int range, int base) {
        return static_cast<int>(rng_->below(static_cast<std::uint32_t>(std::max(range, 1)))) + base;
    };
    const auto wobble = [&](int v) {
        return std::clamp(v + static_cast<int>(rng_->next_u32() & 0x3F) - 32, 0, 255);
    };
    using GC = data::GameConstants;
    // S18: a stock scene's mayor holds the scenario's bytes. The roll
    // below is the mayor actor's vt+0xC 0x4C2FD0 (off_77EE00 slot 3), whose only caller
    // is the new-game builder 0x654C50 (L1080, org city[169]); a scenario deserializes
    // the org instead (0x44C4B0 -> the actor at +0x48, section 5's tail), whose M base
    // carries +0x18[g] / +0x1C[g] at stream +14 / +18, as the police chief's (0x44D4F0).
    // Scene1: 170 / 255 / 239 / 255 and 40 / 12 / 11 / 60, the bytes retail read live in
    // two runs (the S8 formers log at week 1, C7 at counter 3). No opponents-byte step.
    if (!synth_rail_fleet_ && extras_.mayor_person) {
        for (std::size_t g = 0; g < 4; ++g) {
            mayor_.hostility[g] = extras_.mayor_person->hostility[g];
            mayor_.counter[g] = extras_.mayor_person->fear[g];
        }
    } else {
        const int h = roll(data::constant_or(constants_, GC::kMayorHostilityRange, 128),
                           data::constant_or(constants_, GC::kMayorHostilityBase, 128));
        const int f = roll(data::constant_or(constants_, GC::kMayorFearRange, 128),
                           data::constant_or(constants_, GC::kMayorFearBase, 0));
        for (std::size_t g = 0; g < 4; ++g) {
            int hg = wobble(h);
            mayor_.counter[g] = static_cast<std::uint8_t>(wobble(f));
            if (g < gangs_.size() && gangs_[g].human) {
                if (victory_.opponents_ai == 0) hg = std::max(hg - 64, 0);
                if (victory_.opponents_ai == 2) hg = std::min(hg + 64, 255);
            }
            mayor_.hostility[g] = static_cast<std::uint8_t>(hg);
        }
    }
    if (police_stations_.empty()) return;
    police_building_ = true;
    police_weekly_upkeep();
    police_building_ = false;
}

void World::police_form_details() {
    police_details_step();
    if (!grid_) return;
    auto& all = entities_.all_mutable();

    // The assignable pool: live reserve constables with no current order
    // (busy officers — arrests in flight — stay untouched). Live raid-squad
    // members are off the pool (retail +0x88): a member RIDING the fleet
    // car is order-less AND hidden aboard, so without the
    // is_member gate a mid-ride weekly rollover drafted him into a guard/
    // post/patrol detail while he sat invisible in the car.
    std::vector<std::size_t> pool;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_police(e) || !e.alive || e.custody || e.raw_tag != 17)
            continue;
        auto it = police_duty_.find(static_cast<std::uint32_t>(i));
        if (it == police_duty_.end() || it->second.role != kPoliceReserve ||
            it->second.authored)
            continue;
        const OrderQueue* q = orders_.queue(i);
        if (q && q->has_current()) continue;
        if (raid_squads_.is_member(i)) continue;
        pool.push_back(i);
    }
    if (pool.empty()) return;
    std::size_t next = 0;
    const auto pop = [&]() -> std::size_t {
        return next < pool.size() ? pool[next++] : SIZE_MAX;
    };
    const auto econ_row = [&](std::uint8_t kind) -> const data::EconomicsRow* {
        if (!economics_ || kind >= economics_->rows().size()) return nullptr;
        return &economics_->rows()[kind];
    };

    const std::vector<const Cell*> anchors = police_anchor_cells();
    // At the joins (0x5750FA, the guard former's 0x575D0A)
    // every man stood at the station door with no current goal (+0x5C = 0), so
    // none is mid-walk: his agent is made fresh (Stand, no step in hand). The
    // cancel_goto that stood here kept the step a man held, and he finished it
    // after the set-down: two week-1 posts slid a cell off their door.
    const auto hold_here = [&](std::size_t i) {
        Entity& e = all[i];
        e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
        e.frame = 0;
        movement_.ensure_agent(i);
        movement_.reset_agent(i);
        movement_.set_controlled(i, true);
    };

    // 1. Former_GuardDetails 0x575330 (+0x118). one crew per
    // block anchor, sized by the record's target (police_details_step),
    // and PLACED on the anchor cell, inside the building (the squad's vt+4 at
    // the former's own cell, order kind 1 there). Live in Scene1: 14 people on
    // (96,52) (106,32) (113,27) (116,32), sub 48,48, never moving. The old pass
    // formed a crew per building CELL (110 people), and each walked out to the
    // pavement ring of a post it could not reach.
    for (const Cell* cp : anchors) {
        const Cell& c = *cp;
        const int n = police_detail_target(1, c.fine_col, c.fine_row);
        for (int k = 0; k < n && next < pool.size(); ++k) {
            const std::size_t i = pop();
            if (i == SIZE_MAX) break;
            police_duty_[static_cast<std::uint32_t>(i)].role = kPoliceGuard;
            Entity& e = all[i];
            e.fine_col = c.fine_col;
            e.fine_row = c.fine_row;
            e.sub_x = 48;
            e.sub_y = 48;
            hold_here(i);
            Order o;
            o.kind = OrderKind::GuardLocation;
            o.flags = kOrderAutoIssued;
            o.dest_col = c.fine_col;
            o.dest_row = c.fine_row;
            orders_.assign(i, o);
        }
    }

    // 2. Former_StationPosts 0x574DF0 (+0x198). every block
    // anchor whose record byte +0x80 ("Mn POut") is set posts that many men at
    // one door, a fresh 0x6071E0 roll each week, until the next rollover. Live
    // in Scene1: 7 buildings x 2 men. These are the officers who stand on the
    // footpath in the original. the set-down: the first
    // man heads the squad, the rest join him at the station door; after the
    // joins the head's setPos 0x74A5B0 (0x57521D) takes the door point. On a
    // building cell (0x6064C0) every man stands on it; otherwise rand(0x2D6) & 3
    // seeds the 0x60BE90 spot ring there and the head, then each member, takes
    // the next 0x60BAB0 spot. Each then faces away from the anchor, 0x5D7E30
    // (0x575237 / 0x575284). Reduction: the squad's own 0xCC head is a plain
    // constable here. After Begin the squad's kind-0x1E order walks the
    // men to their spots near the door point inside the cell (0x747290).
    if (economics_) {
        // No posts in week 0 (the capture's week 0 has guards, patrols and
        // backup squads, and no man in +0x198).
        std::vector<std::size_t> squad;
        for (const Cell* cp : anchors) {
            if (police_building_) break;
            const Cell& c = *cp;
            const data::EconomicsRow* row = police_econ_row(c);
            if (!row || row->min_profit_out <= 0) continue;
            CivilianDirector::DoorPoint door;
            const bool out = civilians_.door_exit(c.fine_col, c.fine_row, movement_, *rng_, door);
            const int pc = out ? door.col : c.fine_col, pr = out ? door.row : c.fine_row;
            const int psx = out ? door.sub_x : 48, psy = out ? door.sub_y : 48;
            squad.clear();
            for (int k = 0; k < row->min_profit_out && next < pool.size(); ++k) {
                const std::size_t i = pop();
                if (i == SIZE_MAX) break;
                police_duty_[static_cast<std::uint32_t>(i)].role = kPoliceStationPost;
                hold_here(i);
                // The squad's order is kind 0x1E at the door
                // point v40, sub bytes included (0x5751C5), with the template's
                // flag bit 0 (0x5751D9), the runtime order's done bit after
                // setOrder 0x745860. The head (the first man) runs it through
                // 0x747290 (OrderSystem::execute_police_post); the squad's first
                // tick (0x743CE0 L185, vt+0xC8) copies it to the men, who have no
                // goal and stand (C13 s3: kind 4 / Stop by tick 2), so each man
                // starts on that Stand. Both name the head in target_index1.
                Order o;
                o.flags = kOrderAutoIssued;
                o.target_index1 = static_cast<std::uint32_t>(squad.empty() ? i : squad.front()) + 1;
                if (squad.empty()) {
                    o.kind = OrderKind::GuardPosition;
                    o.flags = static_cast<std::uint16_t>(o.flags | kOrderDone);
                    o.dest_col = static_cast<std::uint16_t>(pc);
                    o.dest_row = static_cast<std::uint16_t>(pr);
                    o.dest_sub_x = static_cast<std::int8_t>(psx);
                    o.dest_sub_y = static_cast<std::int8_t>(psy);
                } else {
                    o.kind = OrderKind::Stand;
                }
                orders_.assign(i, o);
                squad.push_back(i);
            }
            if (squad.empty()) continue;
            const bool indoors = movement_.building_cell(pc, pr);
            MovementSystem::SpotRing ring;
            if (!indoors)
                MovementSystem::spot_ring_seed(ring, pc, pr, psx, psy,
                                               static_cast<int>(rng_->next_u32() & 3u), *rng_);
            for (const std::size_t i : squad) {
                int x = pc, y = pr, sx = psx, sy = psy;
                MovementSystem::RingPoint rp{pc, pr, psx, psy};
                if (!indoors) movement_.spot_ring_next(ring, *rng_, x, y, sx, sy, &rp);
                {
                    PoliceDuty& d = police_duty_[static_cast<std::uint32_t>(i)];
                    d.ring_col = static_cast<std::int16_t>(rp.col);
                    d.ring_row = static_cast<std::int16_t>(rp.row);
                    d.ring_sx = static_cast<std::int8_t>(rp.sub_x);
                    d.ring_sy = static_cast<std::int8_t>(rp.sub_y);
                }
                Entity& e = all[i];
                e.fine_col = static_cast<std::uint16_t>(x);
                e.fine_row = static_cast<std::uint16_t>(y);
                e.sub_x = static_cast<std::int8_t>(sx);
                e.sub_y = static_cast<std::int8_t>(sy);
                const auto sgn = [](int v) { return (v > 0) - (v < 0); };
                std::uint8_t flip = 0;
                MovementSystem::face_toward(sgn(x - c.fine_col), sgn(y - c.fine_row), 8, e.facing,
                                            flip);
            }
        }
    } else {
        // No quota table: the documented precinct fallback.
        for (const PoliceStation& st : police_stations_) {
            for (int k = 0; k < 2 && next < pool.size(); ++k) {
                const std::size_t i = pop();
                if (i == SIZE_MAX) break;
                police_duty_[static_cast<std::uint32_t>(i)].role = kPoliceStationPost;
                Entity& e = all[i];
                e.fine_col = st.col;
                e.fine_row = st.row;
                Order o;
                o.kind = OrderKind::Stand;   // wait pack 30
                o.flags = kOrderAutoIssued;
                orders_.assign(i, o);
            }
        }
    }

    // 3. Former_PatrolDetails (+0x138): beats over the demanding kinds
    // ("mn/mx Pl P" +0x49/+0x4A), street allocation capped by the mayor's
    // budget. Chain 2 (14, closes the
    // "/1320 budget" gap with the now-pinned retail formula): the beat
    // allocator 0x577450 clamps committed constables to 100 and rescales
    // through Mayor_ScalePoliceAllocation 0x4C3190 —
    //   beats = committed * (sum(hostility[g]-counter[g])/4 + 355) / 1320
    // (divisor = Constants #135, authored "mayor allocation of police for
    // patrols gets divided by this"). Neutral channels give ~27% coverage;
    // hostility saturation nearly triples street policing city-wide.
    int patrol_budget = police_beat_budget(static_cast<int>(pool.size() - next));
    last_patrol_budget_ = patrol_budget;
    if (!economics_) {
        // No quota table wired (live app until the UI sibling adds the
        // one-line set_economics_table call): fall back to the station
        // beat quota (Police HQ "mn/mx Pl P" stock = 2..6 per precinct).
        for (const PoliceStation& st : police_stations_) {
            const int n = 2 + static_cast<int>(rng_->below(5));
            for (int k = 0; k < n && next < pool.size() && patrol_budget > 0;
                 ++k) {
                const std::size_t i = pop();
                if (i == SIZE_MAX) break;
                police_duty_[static_cast<std::uint32_t>(i)].role =
                    kPolicePatrol;
                Order o;
                o.kind = OrderKind::Patrol;
                o.flags = kOrderAutoIssued;
                o.patrol_radius = 6;
                orders_.assign(i, o);
                --patrol_budget;
            }
            (void)st;
        }
    }
    // The beat is the ORDER's area, as retail fills it
    // (0x405D8F + 0x405420), so the Patrol exec draws its legs from
    // random_area_point 0x4D9280 and no leg falls back to the station.
    const auto issue_beat = [&](std::size_t i, int bc0, int br0, int blocks) {
        police_duty_[static_cast<std::uint32_t>(i)].role = kPolicePatrol;
        Order o;
        o.kind = OrderKind::Patrol;
        o.flags = kOrderAutoIssued;
        o.patrol_radius = 6;
        o.area.resize(static_cast<std::uint16_t>(grid_->width()),
                      static_cast<std::uint16_t>(grid_->height()));
        for (int dx = 0; dx < blocks; ++dx)
            for (int dy = 0; dy < blocks; ++dy) o.area.set(bc0 + dx, br0 + dy);
        orders_.assign(i, o);
    };
    // 0x575F40: the anchor's own block (L460-470, Numerator / 5, v106 / 5).
    // the mayor's scale is not read here (0x402586 is not among its callees); it
    // belongs to 0x577450 alone. Scene1's minimums sum to 8 (s6_police_anchors.csv).
    int patrol_squads = 0;
    for (const Cell* cp : anchors) {
        if (next >= pool.size()) break;
        const Cell& c = *cp;
        const int n = police_detail_target(14, c.fine_col, c.fine_row);
        for (int k = 0; k < n && next < pool.size(); ++k) {
            const std::size_t i = pop();
            if (i == SIZE_MAX) break;
            issue_beat(i, c.fine_col / 5, c.fine_row / 5, 1);
            ++patrol_squads;
        }
    }

    // 4. Former_InvestigationDetails (+0x158): one detail per pending
    // police-docket crime; the detail's interrogation skill feeds the
    // court-machine squeal check (crime +0x2C investigator link).
    for (const CrimeEvent& c : justice_.crimes()) {
        if (next >= pool.size()) break;
        if (c.owner != 0 || c.state != CrimeState::Pending) continue;
        if (c.suspects.empty() && c.witnesses.empty()) continue;
        // 0x576B30 L61-131 draws the pool officer
        // minimising the 0x578500 comparator |R - res_o(g)| + |R - o+0x70|
        // (R = the department's 0x5A4400 resistance toward the crime gang
        // +0x40, res_o = the officer's own; o+0x70 = police_stats[0]) and
        // copy-constructs the detective from him, so the squeal skill
        // (0x724AD0: detective+0x70 >> 3) is that officer's interrogation
        // byte (core/police/justice.h pick_detective). The 0x168 named
        // persona (+0xB8) is cosmetic and never feeds the roll.
        {
            const std::size_t best = pick_detective(pool, next, all, c.gang);
            if (best < pool.size()) std::swap(pool[next], pool[best]);
        }
        const std::size_t i = pop();
        if (i == SIZE_MAX) break;
        // (0x7425E0 Squad_update: "Dropped a crime event. investigator
        // on payroll"): an investigator on the payroll of the crime's
        // perpetrator gang (the first suspect's +0x84 gang) drops the event.
        // Reduction: decided at the draft, not on the squad's first update;
        // the officer goes back to the pool.
        {
            const std::uint32_t s1 = c.suspects.empty() ? 0 : c.suspects.front();
            const int pg = (s1 > 0 && s1 <= all.size()) ? all[s1 - 1].gang : -1;
            if (on_payroll_of(all[i], pg)) {
                for (CrimeEvent& m : justice_.crimes_mutable())
                    if (m.serial == c.serial) m.state = CrimeState::Dropped;
                --next;
                continue;
            }
        }
        if (!justice_.assign_investigator(c.serial, all[i].police_stats[0])) {
            --next;   // crime not assignable after all: put the man back
            continue;
        }
        police_duty_[static_cast<std::uint32_t>(i)].role =
            kPoliceInvestigation;
        Order go;
        go.kind = OrderKind::GoTo;
        go.flags = kOrderAutoIssued;
        go.dest_col = c.col;
        go.dest_row = c.row;
        orders_.assign(i, go);
        Order stand;
        stand.kind = OrderKind::Stand;
        stand.flags = kOrderAutoIssued;
        orders_.assign(i, stand);
    }

    // 5. Former_BackupDetails 0x576F50 (+0x178). exactly
    // 16 squads, each a head and 3 men, kind 14 over the whole city (0x405C54(0, 0,
    // w-1, h-1)), drawn before the beats and rebuilt each rollover. Live: 16 + 48 on
    // street cells from the first sample, the men in the head's cell (mean 0.06
    // cells apart). The former gives each squad a 0x168 car (class 13): live, the car
    // moves in 75% of samples at 3 sub units a tick with the squad on it, and the men
    // read action Stand aboard; between legs it parks while the squad walks up to 11
    // cells. Here the head's Order.money names his car and
    // pump_police_backup drives the legs; a man's target_index1 names his head, and
    // the Patrol exec walks him to the head's leg while they are on foot. With no car
    // the squad walks the same legs. Reduction: the head is a plain constable.
    if (economics_) {
        police_park_backup_cars();
        std::vector<std::size_t> cars;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (is_police_backup_car(all[i]) && all[i].alive) cars.push_back(i);
        std::size_t next_car = 0;
        backup_dirty_ = true;
        const auto whole_city = [&](Order& o) {
            o.area.resize(static_cast<std::uint16_t>(grid_->width()),
                          static_cast<std::uint16_t>(grid_->height()));
            for (std::uint32_t bx = 0; bx < grid_->width(); ++bx)
                for (std::uint32_t by = 0; by < grid_->height(); ++by)
                    o.area.set(static_cast<int>(bx), static_cast<int>(by));
        };
        for (int sq = 0; sq < kPoliceBackupSquads && next < pool.size(); ++sq) {
            std::uint32_t head1 = 0;
            for (int k = 0; k < 4 && next < pool.size(); ++k) {
                const std::size_t i = pop();
                if (i == SIZE_MAX) break;
                police_duty_[static_cast<std::uint32_t>(i)].role = kPoliceBackup;
                Order o;
                o.kind = OrderKind::Patrol;
                o.flags = kOrderAutoIssued;
                o.patrol_radius = 6;
                whole_city(o);
                o.target_index1 = head1;
                if (k == 0 && next_car < cars.size())
                    o.money = static_cast<std::int32_t>(cars[next_car++] + 1);
                orders_.assign(i, o);
                if (k == 0) head1 = static_cast<std::uint32_t>(i + 1);
            }
        }
    }

    // 0x577450: the mayor's budget walks 4x4-block regions (the 10x8 grid of
    // L141-L240). Committed is the patrol list's count +0x144 plus the pool's
    // +0x1C4 as they stand here (after the backup squads), clamped to 100, then
    // 0x4C3190; live ret=41 from arg=100. Reduction: every beat takes the routine's
    // random arm (L242-L255, rand 0x1F1 / 0x1F2), not the block-weight share; the
    // gang territory counts +0xED8 are not rebuilt.
    if (economics_ && grid_->width() >= 4 && grid_->height() >= 4) {
        patrol_budget = police_beat_budget(
            static_cast<int>(pool.size() - next) + patrol_squads);
        last_patrol_budget_ = patrol_budget;
        const int rw = static_cast<int>(grid_->width()) / 4;
        const int rh = static_cast<int>(grid_->height()) / 4;
        while (next < pool.size() && patrol_budget > 0) {
            const std::size_t i = pop();
            if (i == SIZE_MAX) break;
            const int rx = static_cast<int>(rng_->below(static_cast<std::uint32_t>(rw)));
            const int ry = static_cast<int>(rng_->below(static_cast<std::uint32_t>(rh)));
            issue_beat(i, rx * 4, ry * 4, 4);
            --patrol_budget;
        }
    }

    // 5. Former_BackupDetails (+0x178): the remainder holds at the station
    // as the reserve the alert broadcast converges (already parked).
}

World::PoliceDutyView World::police_duty_view(std::size_t entity_index) const {
    PoliceDutyView v;
    const auto it = police_duty_.find(static_cast<std::uint32_t>(entity_index));
    if (it == police_duty_.end()) return v;
    v.role = it->second.role;
    v.station = it->second.station;
    v.authored = it->second.authored;
    v.ring_col = it->second.ring_col;
    v.ring_row = it->second.ring_row;
    v.ring_sx = it->second.ring_sx;
    v.ring_sy = it->second.ring_sy;
    return v;
}

World::PoliceRosterCounts World::police_roster_counts() const {
    PoliceRosterCounts n;
    const auto& all = entities_.all();
    for (const auto& [idx, duty] : police_duty_) {
        if (idx >= all.size()) continue;
        const Entity& e = all[idx];
        if (!is_police(e) || !e.alive) continue;
        switch (duty.role) {
            case kPoliceGuard: ++n.guard; break;
            case kPolicePatrol: ++n.patrol; break;
            case kPoliceInvestigation: ++n.investigation; break;
            case kPoliceStationPost: ++n.posts; break;
            default: ++n.backup; break;
        }
    }
    return n;
}

// Per-tick alert response: a queued alert sends the nearest idle constable at
// the man. S22: nothing in the live game queues one any more
// (the filing's and the fire event's producers read 0x7224D0 / 0x40466F wrong;
// justice.h CrimeAlert).
// GOC_STATE_HASH gate (one env probe per process) + the row emitter — the
// SG5-02 diff-driven instrument's live surface (save_state.h has the tool).
bool World::state_hash_rows_enabled() {
    static const bool on = [] {
#if defined(_MSC_VER)
        char buf[8];
        std::size_t len = 0;
        return getenv_s(&len, buf, sizeof(buf), "GOC_STATE_HASH") == 0 &&
               len != 0;
#else
        return std::getenv("GOC_STATE_HASH") != nullptr;
#endif
    }();
    return on;
}

// Combined 64-bit digest over every save-image section EXCEPT hdr_meta —
// the informational lifetime-tick column (scheduler-owned, never
// sim-read) legitimately differs across sessions/pumps and would false-
// positive the halt-drift detector.
std::uint64_t World::state_hash_combined() const {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& [name, sh] : debug_save_section_hashes(*this)) {
        if (name == "hdr_meta") continue;
        h ^= sh;
        h *= 1099511628211ull;
    }
    return h;
}

void World::log_state_hash_row(const char* tag) {
    // GOC_STATE_HASH=2 additionally dumps the raw section-marked image per
    // row (goc_hash_<week>_<tag>.bin in the cwd) for offline byte diffs.
    static const bool dump_mode = [] {
#if defined(_MSC_VER)
        char buf[8];
        std::size_t len = 0;
        return getenv_s(&len, buf, sizeof(buf), "GOC_STATE_HASH") == 0 &&
               len != 0 && buf[0] == '2';
#else
        const char* v = std::getenv("GOC_STATE_HASH");
        return v && v[0] == '2';
#endif
    }();
    std::string dump;
    if (dump_mode) {
        char name[96];
        std::snprintf(name, sizeof(name), "goc_hash_w%u_%s_%llu.bin", week_,
                      tag,
                      static_cast<unsigned long long>(
                          scheduler_.tick_count()));
        for (char* p = name; *p; ++p)
            if (*p == ':') *p = '-';   // Windows: ':' diverts into an ADS
        dump = name;
    }
    const auto rows = debug_save_section_hashes(*this, dump);
    std::string line;
    line.reserve(rows.size() * 24);
    char tmp[64];
    for (const auto& [name, h] : rows) {
        std::snprintf(tmp, sizeof(tmp), "%s%s=%08llx",
                      line.empty() ? "" : " ", name.c_str(),
                      static_cast<unsigned long long>(h & 0xFFFFFFFFull));
        line += tmp;
    }
    sim_log("  hash[%s]: %s", tag, line.c_str());
}

void World::drain_crime_alerts() {
    // Officers whose incident resolved go back on duty (beat or station).
    if (!police_pulled_.empty()) police_restore_duty(false);
    auto& alerts = justice_.alerts();
    if (alerts.empty()) return;
    const auto& all = entities_.all();
    for (const CrimeAlert& al : alerts) {
        if (al.perp_index1 == 0 || al.perp_index1 > all.size()) continue;
        const Entity& perp = all[al.perp_index1 - 1];
        if (!perp.on_map() || perp.arrested) continue;
        // Nearest idle constable within the response radius (12 cells).
        std::size_t best = SIZE_MAX;
        int best_d = 13;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& c = all[i];
            if (c.kind != EntityKind::Person || !c.on_map()) continue;
            if (c.raw_tag != 17 && c.raw_tag != 18) continue;
            const OrderQueue* q = orders_.queue(i);
            if (q && q->has_current() &&
                q->current()->kind == OrderKind::ArrestEscort)
                continue;
            // Mustered raid-squad members never respond to street alerts.
            if (raid_squads_.is_member(i)) continue;
            // The 0x7496F0 gate (payroll officers look away).
            if (police_sighting_ignores(c, perp)) continue;
            const int d = std::max(std::abs(static_cast<int>(c.fine_col) - al.col),
                                   std::abs(static_cast<int>(c.fine_row) - al.row));
            if (d < best_d) { best_d = d; best = i; }
        }
        if (best == SIZE_MAX) continue;
        Order o;
        o.kind = OrderKind::ArrestEscort;
        o.flags = kOrderAutoIssued;
        o.target_id = perp.id;
        o.target_index1 = al.perp_index1;
        orders_.clear(best);
        orders_.assign(best, o);
        police_mark_pulled(best);   // shepherd them back on duty afterwards
    }
    alerts.clear();
}

// The FBI payroll crackdown 0x4F6750 (called it "raid-target
// ranking"). Week A (fbi+0x16C clear): walk the police force (game
// +0x29C — the recode's tag-17/18 persons) and count the officers carrying
// flag A for ANY gang (0x51B2C0(0..3)); more than 100 arms fbi+0x16C. Week B
// (armed): disarm, then per gang with a retained lawyer (gang+0x48C) dismiss
// k = count(+0xD8) * zeal / 512 officers, each `rand(0x241+g) % count` deep
// into the CURRENT list (the count shrinks as they go): 0x75D6E0 takes him
// off the list, 0x574530 out of the city and vt+8 deletes him — the recode
// world-removes him (alive = false, the convict-removal convention).
void World::run_fbi_payroll_crackdown() {
    FbiState& fbi = justice_.fbi();
    auto& all = entities_.all_mutable();
    if (!fbi.payroll_crackdown) {
        int n = 0;
        for (const Entity& e : all)
            if (e.kind == EntityKind::Person && e.alive &&
                (e.raw_tag == 17 || e.raw_tag == 18) &&
                (e.payroll_flags & 0xF) != 0)
                ++n;
        if (n > 100) fbi.payroll_crackdown = true;
        return;
    }
    fbi.payroll_crackdown = false;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        const std::uint32_t l1 = gangs_[g].attorney_index1;
        if (l1 == 0 || l1 > all.size()) continue;
        Entity& law = all[l1 - 1];
        int k = static_cast<int>(law.payroll.size()) * fbi.zeal / 512;
        while (k-- > 0 && !law.payroll.empty()) {
            const std::size_t pick = rng_->below(
                static_cast<std::uint32_t>(law.payroll.size()));
            const std::uint32_t o1 = law.payroll[pick].officer_index1;
            // 0x75D6E0: the first node naming this officer leaves the list.
            for (std::size_t j = 0; j < law.payroll.size(); ++j)
                if (law.payroll[j].officer_index1 == o1) {
                    law.payroll.erase(law.payroll.begin() +
                                      static_cast<std::ptrdiff_t>(j));
                    break;
                }
            if (o1 > 0 && o1 <= all.size()) {
                Entity& o = all[o1 - 1];
                sim_log("fbi: payroll crackdown dismissed officer %u (g%zu)",
                        static_cast<unsigned>(o1 - 1), g);
                orders_.clear(o1 - 1);
                o.alive = false;
                o.payroll_flags = 0;
            }
        }
        politics_.employed_police[g] = static_cast<std::int32_t>(law.payroll.size());
    }
}

// Premises base suspicion (IllegalPremises_SetBaseSuspicion 0x6EC950, 006EC950.txt) off
// the resolved front `host`. PREMISES-WEEKLY-RESTAMP: the arms are 0x6EC950's
// (core::premises_suspicion_multiplier, shared with the generator's premises_base_suspicion):
// a type-3 front (vt+0x20, the raw type byte) with no works (vt+0xC8 = 0x5268B0, +0x38 & 7)
// takes its Business Suspicion cover (game +0x25F8 + ill + 15 * kind: 0 x4, 1 x2, 2 x1, any
// other value no write); a type-9 front with no works x2 on ill 0 / 3 / 4 / 5 / 7 / 9, else
// x4; a type-3 / type-9 front under works, any other type (type 5, the Building, a Lot) and
// no cell x4. The recode had the cover on every is_business() host (types 3 / 5 / 9) whatever
// its works, and capped at 255 where retail stores the low byte.
int World::premises_suspicion(const Cell& host, int ill_type, std::uint8_t prior) const {
    if (ill_type < 0 || ill_type > 14) return 0;
    const int mult = premises_suspicion_multiplier(&host, ill_type, suspicion_table_);
    if (mult == 0) return prior;   // no arm writes +0x44
    int base = 10;   // stand-in when Crime.txt is absent (tests without data)
    if (crime_table_) {
        const auto row = static_cast<std::size_t>(premises_crime_row(ill_type));
        if (row < crime_table_->size())
            base = (*crime_table_)[row].suspicion;
    }
    return static_cast<std::uint8_t>(mult * base);   // LOBYTE, as 0x6EC950 stores it
}

// 0x5C4610 (thunk 0x408AEE, 005C4610.txt): the cell at the point; on a type-3 or type-9 cell
// vt+0x11C answers the master (a part cell; the masters' slot 0x626DB0 returns 0, so a master
// stays) and the point moves to its +4 / +5. Types 6 / 7 / 8 go through their compound
// resolvers (0x5C4950 / 0x5C4700 / 0x5C4A60) to a cell of the same compound; REDUCTION: the
// recode keeps their point (0x6EC950 takes x4 on any type-6 / 7 / 8 cell either way).
const Cell* World::premises_front_cell(std::uint16_t col, std::uint16_t row,
                                       std::uint16_t* out_col,
                                       std::uint16_t* out_row) const {
    if (out_col) *out_col = col;
    if (out_row) *out_row = row;
    if (!grid_) return nullptr;
    const Cell* c = grid_->at(col, row);
    if (!c) return nullptr;
    if ((c->type == 3 || c->type == 9) &&
        (c->master_col != 0xFFFF || c->master_row != 0xFFFF)) {
        if (const Cell* m = grid_->at(c->master_col, c->master_row)) {
            if (out_col) *out_col = c->master_col;
            if (out_row) *out_row = c->master_row;
            return m;
        }
    }
    return c;
}

// PREMISES-WEEKLY-RESTAMP: 0x6EC950 as the premises weekly 0x6ED000 calls it
// (@0x6ED2FE `lea eax, [esi+56h]`, @0x6ED304 the call): 0x5C4610 on the +0x56 / +0x58 pair,
// the resolved point written back (`*(this + 86) = v20; *(this + 88) = v21`), then +0x44 off
// the cell there (null: the no-cell arm, x4). REDUCTION: a premises with no front record
// (0xFFFF, a test-staged cell; every retail premises carries one - 0x6566A0, 0x4CD2E0 L62-L75
// and the deser 0x6EC3C0 all write it) is left alone. REDUCTION: so is every premises of a
// world without Crime.xtx or Business Suspicion.xtx (a test boot; the app hands both,
// game/session.cpp), as the generator keeps its stand-in without them.
void World::restamp_premises(Cell& cell) {
    if (!crime_table_ || !suspicion_table_) return;
    if (!cell.premises || cell.premises->ill_type > 14) return;
    CellPremises& pr = *cell.premises;
    if (pr.tile_col == 0xFFFF || pr.tile_row == 0xFFFF) return;
    std::uint16_t fc = pr.tile_col, fr = pr.tile_row;
    const Cell* front = premises_front_cell(pr.tile_col, pr.tile_row, &fc, &fr);
    pr.tile_col = fc;
    pr.tile_row = fr;
    static const Cell kNoCell{};   // type 0: the no-cell arm's x4
    pr.suspicion = static_cast<std::uint8_t>(
        premises_suspicion(front ? *front : kNoCell, pr.ill_type, pr.suspicion));
}

// ---- job-card option data off the authored Crime.xtx ----
// order_crew_range hands back the kind's Crime.xtx manpower (+4, lo) and max
// manpower (+8, hi) columns (game+0x16F8 + 32 * row; 1 / 4 stand in without the
// table). U7: the job card's people spinner is not held to [lo, hi] (withdrew
// that band and its wrap): it opens at crew 1 (+11706 = 0, 0x5B1D70
// tail) and its cap +11824 is the card lieutenant's team count + 1 lowered to hi
// (0x5B6900 / 0x5B6AE0, book::card_crew_cap). lo is the authored minimum that
// the queue reads against a group's men (0x522EA0 L86-L101 drops a queued order
// whose kind's manpower passes them; 0x494D50 L440-L444 cuts a kept order's crew
// to them; MeetingSystem::finish) and the AI
// planner's crew default (0x48F860). order_risk picks the risk value by the
// order's Public/Private bit (0x437DC0: bit2 clear -> risk(public) column, set ->
// risk(private); the value rides order+14 into the report records — that
// downstream is the register-F reduced machinery, the risk NUMBER itself
// surfaces on the job card).
void World::order_crew_range(OrderKind k, int* lo, int* hi) const {
    int a = 1, b = 4;   // the manual's 1..4 stands in without Crime.txt
    const auto row = static_cast<std::size_t>(k);
    if (crime_table_ && row < crime_table_->size()) {
        const data::CrimeRow& r = (*crime_table_)[row];
        if (r.manpower > 0) a = r.manpower;
        if (r.max_manpower > 0) b = r.max_manpower;
        if (b < a) b = a;
    }
    if (lo) *lo = a;
    if (hi) *hi = b;
}

int World::order_risk(OrderKind k, bool small_area) const {
    const auto row = static_cast<std::size_t>(k);
    if (crime_table_ && row < crime_table_->size())
        return small_area ? (*crime_table_)[row].risk_private
                          : (*crime_table_)[row].risk_public;
    return 0;
}

// ---- telegram builders (Msg_* 0x480360..0x481860) ---------------
// The fallback identity pool moved to core/sim/person_identity.h
// (identity_fallback_name) so citygen's gang display names share it — one
// seed chain per person on every surface, install or not.

// The twelve retail message builders, composed from the producers' raw
// events. Gate order per the retail bodies: reporter resolution → the
// human-inbox filter (SP: one inbox) → the generation mute byte
// (+146..151 — colour row for member reports, fixed slots for the raid
// pair; an unresolvable colour row bypasses, the 0x480385 `gang > 3` arm)
// → the same-week insert dedup (0x481E20 class) → the verbatim compose
// ("%s: %s\n%s: %s\n%s: %s" = From / Location / Message).
void World::run_telegram_builders() {
    auto& raw = telegram_feed_.raw();
    if (raw.empty()) return;
    std::size_t hg = SIZE_MAX;
    for (std::size_t g = 0; g < gangs_.size(); ++g)
        if (gangs_[g].human) { hg = g; break; }
    const auto& all = entities_.all();
    for (const TelegramRawEvent& ev : raw) {
        const Entity* rep = nullptr;
        if (ev.reporter_index1 > 0) {
            if (ev.reporter_index1 > all.size()) continue;   // stale handle
            rep = &all[ev.reporter_index1 - 1];
        }
        const int cc = ev.cell_c != 0xFFFF ? ev.cell_c
                       : rep               ? rep->fine_col
                                           : -1;
        const int cr = ev.cell_r != 0xFFFF ? ev.cell_r
                       : rep               ? rep->fine_row
                                           : -1;
        // SP human-inbox gate (note): member reports file into
        // the reporter's own gang inbox; only the human one is modeled.
        if (rep && (hg == SIZE_MAX || rep->gang != static_cast<int>(hg)))
            continue;
        // Generation mute (retail: the reporter gang's COLOUR row indexes
        // +146..149; police/FBI ride the fixed +150/+151 slots).
        int slot = -1;
        if (ev.kind == TelegramKind::PoliceRaid) slot = 4;
        else if (ev.kind == TelegramKind::FbiRaid) slot = 5;
        else if (ev.kind == TelegramKind::SeenRival) {
            // 0x481000 indexes the mute row by the SEEN person's
            // gang colour (`a3+0x84 & 0x1F` → game+0x214[g] + 146 @L62),
            // not the reporter's; a seen gang above 3 bypasses.
            if (ev.seen_gang >= 0 && ev.seen_gang <= 3 &&
                static_cast<std::size_t>(ev.seen_gang) < gangs_.size()) {
                const int colour =
                    gangs_[static_cast<std::size_t>(ev.seen_gang)].colour_index;
                if (colour >= 0 && colour <= 3) slot = colour;
            }
        } else if (hg != SIZE_MAX) {
            const int colour = gangs_[hg].colour_index;
            if (colour >= 0 && colour <= 3) slot = colour;
        }
        if (slot >= 0 &&
            telegram_feed_.gen_mute()[static_cast<std::size_t>(slot)])
            continue;   // generation-side mute: nothing is built or stored
        // Compose the record (the twelve verbatim strings).
        Telegram t;
        t.type = static_cast<std::uint8_t>(ev.kind);
        t.week = week_;
        t.cell_c = cc;
        t.cell_r = cr;
        // The record's +12 Pos6: the reporter's own fine cell +
        // sub-pixel offsets (every builder copies a2+2..+8); site reports
        // (no person in the raw event — raids / seen-rival, whose retail
        // record carries the occupier's or the seen person's Pos6) take
        // the anchor cell, sub (0,0) — within a cell of retail's point.
        t.pos_c = rep ? rep->fine_col : cc;
        t.pos_r = rep ? rep->fine_row : cr;
        t.sub_x = rep ? rep->sub_x : 0;
        t.sub_y = rep ? rep->sub_y : 0;
        t.from = telegram_from(ev.reporter_index1, cc, cr);
        t.location = telegram_location(cc, cr);
        char msg[128];
        switch (ev.kind) {
            case TelegramKind::UnderAttack:
                std::snprintf(msg, sizeof(msg), "I'm under attack!");
                break;
            case TelegramKind::Dead:
                std::snprintf(msg, sizeof(msg), "DEAD!");
                break;
            case TelegramKind::Fight:
                std::snprintf(msg, sizeof(msg), "There's a fight going on!");
                break;
            case TelegramKind::Kidnapped:
                std::snprintf(msg, sizeof(msg), "I've been kidnapped!");
                break;
            case TelegramKind::PoliceRaid:
                std::snprintf(msg, sizeof(msg),
                              "The police are raiding my site!");
                break;
            case TelegramKind::FbiRaid:
                std::snprintf(msg, sizeof(msg),
                              "The F.B.I. are raiding my site!");
                break;
            case TelegramKind::Arrested:
                std::snprintf(msg, sizeof(msg), "I've been arrested!");
                break;
            case TelegramKind::SeenRival: {
                // ((b), 0x481000 @0x48115A): the seen
                // PERSON's name on its own line in the gang's ink — the
                // bytes `0A 02 %c %s "%s" %s 0A 02 %c` (asc_79B970) with
                // glyph byte_7AF9FC[colour slot] = {188 red, 8 green, 227
                // blue, 209 orange} and the trailing literal 1 (pal 1).
                // The reader's word-wrap applies one ink per flushed line.
                const auto& all_s = entities_.all();
                if (ev.seen_index1 > 0 && ev.seen_index1 <= all_s.size() &&
                    ev.seen_gang >= 0 && ev.seen_gang <= 3 &&
                    static_cast<std::size_t>(ev.seen_gang) < gangs_.size()) {
                    static constexpr unsigned char kSeenInk[4] = {188, 8, 227,
                                                                  209};
                    const int slot_c =
                        gangs_[static_cast<std::size_t>(ev.seen_gang)]
                            .colour_index;
                    // Retail skips the post when that colour's reader
                    // filter ('h'..'k', inbox+146+slot) is set.
                    if (slot_c >= 0 && slot_c <= 3 &&
                        telegram_feed_.gen_mute()[static_cast<std::size_t>(
                            slot_c)])
                        continue;
                    // T1: the seen man's forename / surname from retail's getters.
                    PersonName pn;
                    if (!person_name_parts(names_, all_s[ev.seen_index1 - 1], pn) ||
                        pn.first.empty()) {
                        const std::string full = person_display_name(
                            names_, all_s[ev.seen_index1 - 1].id);
                        const std::size_t sp = full.find(' ');
                        pn.first = full.substr(0, sp);
                        pn.sur = sp == std::string::npos ? std::string() : full.substr(sp + 1);
                    }
                    const std::string& nick = pn.first;
                    const std::string& rest = pn.sur;
                    std::string nm = "\"" + nick + "\"";
                    if (!rest.empty()) nm += " " + rest;
                    const char ink = static_cast<char>(
                        kSeenInk[slot_c >= 0 && slot_c <= 3 ? slot_c : 0]);
                    t.message = std::string("I've just seen ") + "\n\x02" +
                                ink + nm + "\n\x02\x01" +
                                " moving round here!";
                    msg[0] = '\0';
                    break;
                }
                // No seen person (synthetic producers): the gang's name,
                // the pre- reduction.
                const char* who =
                    ev.seen_gang >= 0 &&
                            static_cast<std::size_t>(ev.seen_gang) <
                                gangs_.size()
                        ? gangs_[static_cast<std::size_t>(ev.seen_gang)]
                              .name.c_str()
                        : "someone";
                std::snprintf(msg, sizeof(msg),
                              "I've just seen %s moving round here!", who);
                break;
            }
            case TelegramKind::OrderFailed:
                std::snprintf(msg, sizeof(msg), "%s order failed.",
                              order_name(static_cast<OrderKind>(ev.order_kind)));
                break;
            case TelegramKind::OrderWaiting:
                std::snprintf(msg, sizeof(msg),
                              "I'm waiting to do the %s order.",
                              order_name(static_cast<OrderKind>(ev.order_kind)));
                break;
            case TelegramKind::OrderStarting:
                std::snprintf(msg, sizeof(msg),
                              "I'm about to start the %s order.",
                              order_name(static_cast<OrderKind>(ev.order_kind)));
                break;
            case TelegramKind::OrderCompleted:
                std::snprintf(msg, sizeof(msg),
                              "I've completed the %s order.",
                              order_name(static_cast<OrderKind>(ev.order_kind)));
                break;
        }
        if (t.message.empty()) t.message = msg;   // Composes its own
        // The inbox insert 0x481C20 -> 0x481E20 against the live category
        // lists (types 0/2/7 dedupe within 1000 px, far copies are
        // replaced, 10 per category). Dropped -> nothing reaches the reader.
        if (!telegram_feed_.insert(t)) continue;
        sim_log("telegram: type %u from '%s' at (%d,%d) - %s", t.type,
                t.from.c_str(), cc, cr, t.message.c_str());
        auto& out = telegram_feed_.composed();
        if (out.size() >= TelegramFeed::kComposedCap)
            out.erase(out.begin());   // undrained headless runs stay bounded
        out.push_back(std::move(t));
    }
    raw.clear();
}

// Msg_SeenRivalMoving producer — (core/police/
// witness.h): the gangsters' cell-change code-9 broadcasts fill the
// tag-15 keepers' one-slot mailboxes; every 64th keeper tick prunes the
// witness slots and delivers into 0x5A3C90 (stealth byte roll, the
// on-home-cell post, the new-witness record + vt+0x98 + the 1-in-7 naming
// rider 0x5A3E4D, the record post). Posts into the HUMAN owner's inbox
// become raw SeenRival events here; AI-owner posts are counted only.
// The gate is a byte — @0x5A3CDB the 0x1C4 in ecx is
// a call-site TAG the LCG ignores; the roll is a pure FNV chain (the
// v0.13.44 no-RNG-draw doctrine), see WitnessSystem::on_gangster_seen.
void World::run_seen_rival_scan() {
    if (!grid_) return;
    int hg = -1;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
        if (gangs_[g].human) { hg = static_cast<int>(g); break; }
    std::vector<WitnessPost> posts;
    witnesses_.tick(entities_, *grid_, gangs_, hg, posts);
    const auto& all = entities_.all();
    for (const WitnessPost& p : posts) {
        if (p.src_index1 == 0 || p.src_index1 > all.size()) continue;
        const Entity& e = all[p.src_index1 - 1];
        TelegramRawEvent ev;
        ev.kind = TelegramKind::SeenRival;
        ev.reporter_index1 = 0;   // the site reports
        ev.seen_gang = static_cast<std::int8_t>(e.gang);
        ev.seen_index1 = static_cast<std::uint32_t>(p.src_index1);
        ev.cell_c = e.fine_col;   // 0x481000's Location = the SEEN man
        ev.cell_r = e.fine_row;
        telegram_feed_.push_raw(ev);
    }
}

// / L1-15: the 0x60C590 street composer's street arm, literal.
// Names: C(i) = city[1371+i] = the column line left of block column i
// (section-13 vertical list, W+1 entries), R(i) = city[1338+i] = the row
// line above block row i (horizontal list, H+1). The arm switches on the
// BLOCK's +0x64 zone dword (block_zone): 0x13..0x18 river blocks, 0x19..
// 0x21 parks, 0x22/0x23 avenue blocks, 0x25 bridge, 0x27 railroad, 0x28
// railroad bridge, anything else the plain-street default. The inline
// names are the function's stack literals: river "BROOKLYN" (city+1417),
// railroad "PACIFIC" (city+1416), parks by map quadrant (city+1412..1415)
// LINCOLN / JEFFERSON / WASHINGTON / GRANT. 0x23's junction test walks the
// 4 horizontal corridor records (city+1072, street.hor, dword +0 = block
// row); the recode derives that row set from the E-W median shape 37, the
// same reduction TrafficSystem's hband_ uses. A null name prints MSVC's
// "(null)" as retail's sprintf does. Reductions: (1) the composer's
// building arm (sub_402851 object with GetType != 0 -> its vt+0xF8 name /
// "Alley" / "Unknown") stays on the callers (WorldQueries::place_label) —
// this function is the street arm only; (2) the default arm's no-write
// paths (retail leaves the caller's uninitialised 256-byte stack buffer)
// return ""; (3) off-map coordinates return "Unknown" (retail: sub_402851
// finds nothing and writes nothing).
std::string World::street_title_text(int fc, int fr) const {
    if (!grid_) return "";
    const int W = static_cast<int>(grid_->width());
    const int H = static_cast<int>(grid_->height());
    if (W <= 0 || H <= 0) return "";
    return telegram_location(std::clamp(fc, 0, 5 * W - 1),
                             std::clamp(fr, 0, 5 * H - 1), true);
}

std::string World::telegram_location(int fc, int fr, bool title_zones) const {
    if (!grid_ || fc < 0 || fr < 0) return "Unknown";
    const int W = static_cast<int>(grid_->width());
    const int H = static_cast<int>(grid_->height());
    if (W <= 0 || H <= 0 || fc >= 5 * W || fr >= 5 * H) return "Unknown";
    const auto& sv = grid_->street_names_vertical();
    const auto& sh = grid_->street_names_horizontal();
    const auto pick = [](const std::vector<std::string>& v,
                         int i) -> const char* {
        return i >= 0 && static_cast<std::size_t>(i) < v.size() &&
                       !v[static_cast<std::size_t>(i)].empty()
                   ? v[static_cast<std::size_t>(i)].c_str()
                   : nullptr;
    };
    const auto nz = [](const char* p) { return p ? p : "(null)"; };
    const auto C = [&](int i) { return nz(pick(sv, i)); };
    const auto R = [&](int i) { return nz(pick(sh, i)); };
    static const char* const kRiver = "BROOKLYN";
    static const char* const kRail = "PACIFIC";
    static const char* const kPark[4] = {"LINCOLN", "JEFFERSON", "WASHINGTON",
                                         "GRANT"};
    const int cq = fc / 5, cr = fc % 5;   // v38 = div(x, 5)
    const int rq = fr / 5, rr = fr % 5;   // v37 = div(y, 5)
    int v13 = cq, v16 = rq;
    const auto adjust = [&] {
        if (cr == 4) v13 = cq + 1;
        if (rr == 4) v16 = rq + 1;
    };
    char buf[256];
    buf[0] = 0;
    const auto out = [&](const char* fmt, auto... a) {
        std::snprintf(buf, sizeof(buf), fmt, a...);
        return std::string(buf);
    };
    const auto between_river = [&](const char* a, const char* b,
                                   const char* c) {
        return out("On %s between %s & %s by the %s river", a, b, c, kRiver);
    };
    const auto crossing = [&](const char* a) {
        return out("the %s river crossing %s", kRiver, a);
    };
    const auto four_river = [&] {
        return out("the %s river between %s, %s, %s & %s", kRiver, R(rq),
                   C(cq), R(rq + 1), C(cq + 1));
    };
    const auto and_river = [&] {
        adjust();
        return out("On %s & %s by the %s river", C(v13), R(v16), kRiver);
    };
    const auto corner_river = [&] {
        adjust();
        return out("the corner of %s & %s by the %s river", C(v13), R(v16),
                   kRiver);
    };
    std::uint32_t zone =
        grid_->block_zone(static_cast<std::size_t>(cq) +
                          static_cast<std::size_t>(rq) *
                              static_cast<std::size_t>(W));
    // 0x70A8A0's park arm also takes 0x3E..0x43; 0x60C590's doesn't.
    if (title_zones && zone >= 0x3E && zone <= 0x43) zone = 0x19;
    switch (zone) {
        case 0x13:
            if (rr) {
                if (rr != 4)
                    return out("the %s river between %s & %s", kRiver, R(rq),
                               R(rq + 1));
                v16 = rq + 1;
            }
            if (cr) {
                if (cr != 4) return between_river(R(v16), C(cq), C(cq + 1));
                v13 = cq + 1;
            }
            return out("On %s & %s by the %s river", R(v16), C(v13), kRiver);
        case 0x14:
            if (rr == 0 || rr == 4) {
                if (rr == 4) v16 = rq + 1;
                if (cr) {
                    if (cr != 4)
                        return between_river(R(v16), C(cq), C(cq + 1));
                    v13 = cq + 1;
                }
                return out("On %s & %s by the %s river", R(v16), C(v13),
                           kRiver);
            }
            if (cr) {
                if (cr != 4)
                    return out("the %s river between %s & %s", kRiver, C(cq),
                               C(cq + 1));
                v13 = cq + 1;
            }
            return crossing(C(v13));
        case 0x15:
            if (!((cr == 0 && rr == 4) || (cr == 4 && rr == 0))) {
                if (cr || rr) {
                    if (cr != 4) {
                        if (!rr) return between_river(R(rq), C(cq), C(cq + 1));
                        if (!cr) return crossing(C(cq));
                        if (rr == 4) return crossing(R(rq + 1));
                        return four_river();
                    }
                    if (rr != 4)
                        return between_river(C(cq + 1), R(rq), R(rq + 1));
                }
                return and_river();
            }
            return corner_river();
        case 0x16:
            if ((cr || rr) && (cr != 4 || rr != 4)) {
                if (cr || rr != 4) {
                    if (cr != 4) {
                        if (!rr) return between_river(R(rq), C(cq), C(cq + 1));
                        if (!cr) return crossing(C(cq));
                        if (rr == 4) return crossing(R(rq + 1));
                        return four_river();
                    }
                    if (rr) return between_river(C(cq + 1), R(rq), R(rq + 1));
                }
                return and_river();
            }
            return corner_river();
        case 0x17:
            if (!((cr == 0 && rr == 4) || (cr == 4 && rr == 0))) {
                if ((cr || rr) && (cr != 4 || rr != 4)) {
                    if (!cr) return between_river(C(cq), R(rq), R(rq + 1));
                    if (rr == 4)
                        return between_river(R(rq + 1), C(cq), C(cq + 1));
                    if (cr == 4) return crossing(C(cq + 1));
                    if (rr) return four_river();
                    return crossing(R(rq));
                }
                return and_river();
            }
            return corner_river();
        case 0x18:
            if ((cr || rr) && (cr != 4 || rr != 4)) {
                if (!((cr == 0 && rr == 4) || (cr == 4 && rr == 0))) {
                    if (!cr) return between_river(C(cq), R(rq), R(rq + 1));
                    if (!rr) return between_river(R(rq), C(cq), C(cq + 1));
                    if (cr == 4) return crossing(C(cq + 1));
                    if (rr == 4) return crossing(R(rq + 1));
                    return four_river();
                }
                return and_river();
            }
            return corner_river();
        case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D:
        case 0x1E: case 0x1F: case 0x20: case 0x21: {
            // Map quadrant (0x60C590 @v21; every vt+0x20 == 41 sub-branch
            // formats the same string).
            int q;
            if ((W >> 1) < cq) q = (H >> 1) < rq ? 3 : 1;
            else q = (H >> 1) >= rq ? 0 : 2;
            return out("In %s park between %s, %s, %s & %s", kPark[q], R(rq),
                       C(cq), R(rq + 1), C(cq + 1));
        }
        case 0x22:
            if (cr) {
                if (cr != 4)
                    return out("On %s between %s & %s", R(rq), C(cq),
                               C(cq + 1));
                v13 = cq + 1;
            }
            return out("On %s by %s", R(rq), C(v13));
        case 0x23: {
            bool corridor = false;
            for (const Cell& c : grid_->cells())
                if (c.type == 0 && c.shape == 37 &&
                    static_cast<int>(c.fine_row) / 5 == rq) {
                    corridor = true;
                    break;
                }
            if (corridor)
                return out("the junction of %s & %s", C(cq), R(rq));
            if (rr) {
                if (rr != 4)
                    return out("On %s between %s & %s", C(cq), R(rq),
                               R(rq + 1));
                v16 = rq + 1;
            }
            return out("On %s by %s", C(cq), R(v16));
        }
        case 0x25:
            if (rr) {
                if (rr != 4) return out("On %s bridge", C(cq));
                v16 = rq + 1;
            }
            return out("On %s bridge by %s", C(cq), R(v16));
        case 0x27:
            if (cr == 0 || cr == 4) {
                if (cr == 4) v13 = cq + 1;
                if (rr) {
                    if (rr != 4)
                        return out("On %s between %s & %s by the %s railroad",
                                   C(v13), R(rq), R(rq + 1), kRail);
                    v16 = rq + 1;
                }
                return out("the junction of %s & %s by the %s railroad",
                           C(v13), R(v16), kRail);
            }
            if (rr) {
                if (rr != 4)
                    return out("On %s railroad between %s & %s", kRail, R(rq),
                               R(rq + 1));
                v16 = rq + 1;
            }
            return out("On %s railroad through %s", kRail, R(v16));
        case 0x28:
            if (rr) {
                if (rr != 4) return out("On %s railroad bridge", kRail);
                v16 = rq + 1;
            }
            return out("On %s railroad bridge by %s", kRail, R(v16));
        default:
            break;
    }
    // The plain-street default arm (the nearest line on each axis).
    if (cr > 2) v13 = cq + 1;
    if (rr > 2) v16 = rq + 1;
    const char* c0 = pick(sv, v13);
    if (!c0) return "";
    const char* r0 = pick(sh, v16);
    if (!r0) return "";
    if (cr == 2) {
        const char* r1 = pick(sh, v16 + 1);
        if (!r1) return "";
        if (rr == 2)
            return out("the center of %s, %s, %s & %s", c0, r0, C(v13 + 1),
                       r1);
        return out("On %s between %s & %s", r0, c0, C(v13 + 1));
    }
    if (!pick(sv, v13 + 1)) return "";
    if (rr == 2)
        return out("On %s between %s & %s", c0, r0, R(v16 + 1));
    return out("On the corner of %s & %s", c0, r0);
}

// The retail From slot. Person reporters: `rank "nick" surname` — rank from
// the sim tag ladder (the v0.13.60 rank-display correction), identity from
// the Names.dat roll every book surface shows (the app's person_name seed),
// split nick/rest like the sack-confirm convention. Site reporters (raids /
// seen-rival): the cell's civilian keeper (the owner-display roll), the
// retail site-occupier identity.
std::string World::telegram_from(std::uint32_t reporter_index1, int fc,
                                 int fr) const {
    const auto compose = [](const char* rank, const std::string& full)
        -> std::string {
        std::string nick = full, rest;
        const std::size_t sp = full.find(' ');
        if (sp != std::string::npos) {
            nick = full.substr(0, sp);
            rest = full.substr(sp + 1);
        }
        std::string out = rank;
        if (!nick.empty()) out += " \"" + nick + "\"";
        if (!rest.empty()) out += " " + rest;
        return out;
    };
    const auto& all = entities_.all();
    if (reporter_index1 > 0 && reporter_index1 <= all.size()) {
        const Entity& e = all[reporter_index1 - 1];
        const char* rank = e.raw_tag == 31   ? "Boss"
                           : e.raw_tag == 28 ? "Lieutenant"
                           : e.raw_tag == 26 ? "Accountant"
                           : e.raw_tag == 27 ? "Lawyer"
                                             : "Gangster";
        // T1: retail's getters (person_identity.h), the same triple the book shows; the
        // quoted slot keeps the forename (the convention above), whole ("Li Jian").
        PersonName pn;
        if (person_name_parts(names_, e, pn) && !pn.first.empty()) {
            std::string o = rank;
            o += " \"" + pn.first + "\"";
            if (!pn.sur.empty()) o += " " + pn.sur;
            return o;
        }
        return compose(rank, person_display_name(names_, e.id));
    }
    // Site reporter: the keeper of the cell (owner-display seed formula —
    // the SAME identity owner_at shows for the cell).
    if (grid_ && fc >= 0 && fr >= 0) {
        const Cell* c = grid_->at(static_cast<std::uint32_t>(fc),
                                  static_cast<std::uint32_t>(fr));
        if (c && c->master_col != 0xFFFF) {
            const Cell* m = grid_->at(c->master_col, c->master_row);
            if (m) c = m;
        }
        if (c) {
            const std::uint32_t seed =
                (static_cast<std::uint32_t>(c->fine_row) << 16) | c->fine_col;
            const bool female = ((seed * 2654435761u) >> 7 & 7u) == 0;
            std::string full;
            if (names_) full = names_->pick_full_name(seed, female);
            if (full.empty()) full = identity_fallback_name(seed);
            return compose("Keeper", full);
        }
    }
    return "The crew";
}

// GOC_QA_FORCE_RAID value grammar (QA harness knob, TEST-ONLY — the
// SOAK_HUMAN_FLOAT convention: environment only, never a settings.ini key).
// Read PER CALL (weekly cadence — cheap) rather than process-cached so the
// suite can set/unset it around individual tests:
//   unset / "" / "0"       -> off
//   "1" (any comma-less truthy) -> legacy shape: stage the first active
//                             HUMAN gang (the round-8/9 documented value)
//   "0,2" (comma list of 0..3) -> stage EACH listed gang index, human or
//                             AI — the SG9-03 multi-squad extension (2+
//                             concurrent squads on demand). A single
//                             non-human index needs the list form to
//                             disambiguate from legacy "1": use "1,".
namespace {
struct QaForceRaidSpec {
    bool on = false;
    bool human_legacy = false;   // comma-less truthy: first human gang
    std::array<bool, 4> gangs{};
};
QaForceRaidSpec qa_force_raid_spec() {
    QaForceRaidSpec spec;
    const char* v = nullptr;
#if defined(_MSC_VER)
    char buf[32];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), "GOC_QA_FORCE_RAID") == 0 &&
        len != 0)
        v = buf;
#else
    v = std::getenv("GOC_QA_FORCE_RAID");
#endif
    if (!v || !v[0]) return spec;
    if (!std::strchr(v, ',')) {
        spec.on = v[0] != '0';
        spec.human_legacy = spec.on;
        return spec;
    }
    for (const char* p = v; *p; ++p)
        if (*p >= '0' && *p <= '3') {
            spec.gangs[static_cast<std::size_t>(*p - '0')] = true;
            spec.on = true;
        }
    return spec;
}
}  // namespace

// The one-shot plant for one gang (SG9-03 hardened): an operational type-12
// premises on the free civilian business master nearest a precinct when the
// gang has none, one idle hood STATIONED at the planted cell (SG9-04: the
// 0x585CB0 arrest-pairing arm finally sees an occupant AT the cell at
// execute time), and SUSPECT-BOUND, CELL-VARIED pending crimes up to the
// heat gate. The round-9 discovery (soak fr4b): suspect-less duplicate
// crimes die at the first justice pass they meet (2 deduped + 1 dropped
// "no perps"), so a LOADED mid-raid save lost its heat and the raid never
// re-armed. Bound to live gang members on real cells the seeds now behave
// like organic crimes — they survive dedupe (distinct suspect sets/cells),
// survive the no-perps prune (live suspects), serialize with the save, and
// the loaded session re-arms WITHOUT re-setting the knob. Deterministic
// (first-fit walks, no RNG draw); logged loudly so digest analyzers can
// subtract the plant.
void World::qa_force_raid_plant(std::size_t h) {
    Cell* planted = nullptr;
    // The crime scene / staffing anchor: the gang's MOST SUSPICIOUS
    // operational premises — the SAME pick rule the raid trigger runs, so
    // the stationed occupant always stands at the cell the squad will
    // actually raid (the SG9-04 guarantee holds even when the gang
    // already owns several operations).
    Cell* anchor = nullptr;
    int anchor_susp = -1;
    for (Cell& c : grid_->cells_mutable()) {
        if (!c.premises || c.premises->ill_type > 14) continue;
        if (c.premises->owner_gang != static_cast<int>(h)) continue;
        if (c.premises->status != 0 || !c.is_business()) continue;
        const int susp = c.premises->suspicion
                             ? c.premises->suspicion
                             : premises_suspicion(c, c.premises->ill_type);
        if (!anchor || susp > anchor_susp ||
            (susp == anchor_susp &&
             c.premises->income > anchor->premises->income)) {
            anchor = &c;
            anchor_susp = susp;
        }
    }
    if (!anchor) {
        // Prefer the free master nearest a precinct but with a real
        // travel leg (>= 8 cells): the demo squad then runs a
        // tight, WATCHABLE lifecycle (the far-corner first-fit walk
        // outran the watchdog; a 0-cell pick lands on the precinct
        // building itself). Candidates are tried nearest-first until an
        // install lands (the LV placement gate can refuse a single cell —
        // with a gang LIST staged, gang N+1's nearest pick must not be
        // the one cell that refuses).
        std::vector<std::pair<int, Cell*>> candidates;
        for (Cell& c : grid_->cells_mutable()) {
            if (!c.is_business() || c.premises) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (c.closed_weeks != 0) continue;
            const int st =
                nearest_police_station(static_cast<int>(c.fine_col),
                                       static_cast<int>(c.fine_row));
            int d = 0;
            if (st >= 0) {
                const PoliceStation& s =
                    police_stations_[static_cast<std::size_t>(st)];
                d = std::max(std::abs(static_cast<int>(c.fine_col) - s.col),
                             std::abs(static_cast<int>(c.fine_row) - s.row));
            }
            if (d >= 8) candidates.push_back({d, &c});
        }
        std::stable_sort(candidates.begin(), candidates.end(),
                         [](const std::pair<int, Cell*>& a,
                            const std::pair<int, Cell*>& b) {
                             return a.first < b.first;
                         });
        for (const auto& cand : candidates) {
            Cell* best = cand.second;
            if (install_premises(best->fine_col, best->fine_row, 12,
                                 static_cast<int>(h), 500)) {
                best->premises->status = 0;   // operational now
                planted = best;
                anchor = best;
                break;
            }
        }
    }
    // SG9-04 rider: STAFF the staged premises (planted or pre-existing) —
    // spawn one synthetic hood (tag 29, the test-suite occupant pattern:
    // stock scenes ship hoods as ROSTER data, so no placed member exists
    // to station) at the anchor cell. The raid's 0x4F6ED0 occupant
    // flagging and the 0x585CB0 arrest pairing then have a live subject at
    // execute time — the arm no round-9 soak ever saw fire. Session state
    // like the rest of the plant (one hood per staged gang per knob
    // session, loudly logged); serializes with the save.
    std::uint32_t staffed_index1 = 0;
    if (anchor) {
        Entity hood;
        hood.id = 0xEE9A0000u + static_cast<std::uint32_t>(entities_.id_size());
        hood.kind = EntityKind::Person;
        hood.raw_tag = 29;
        hood.source_section = 0xFF;
        hood.gang = static_cast<int>(h);
        hood.loyalty = 200;
        hood.fine_col = static_cast<std::uint16_t>(anchor->fine_col);
        hood.fine_row = static_cast<std::uint16_t>(anchor->fine_row);
        entities_.add(hood);
        staffed_index1 = static_cast<std::uint32_t>(entities_.size());
    }
    // SG9-03: bind every seeded crime to a live gang member (the staffed
    // hood first, then the placed roster round-robin) on a varied REAL
    // cell (operation / HQ / suspect's own cell) — distinct (kind, cell,
    // suspects) triples by construction in any staged scenario. The
    // DESIGNATED BOSS is never bound: a suspect can ride the court chain
    // to a conviction, and a knob-staged boss conviction would inject a
    // LosePrison outcome — the knob must never be able to end the game.
    std::vector<std::uint32_t> members;
    if (staffed_index1) members.push_back(staffed_index1);
    {
        const auto& all = entities_.all();
        const std::uint32_t boss1 = designated_boss_index1(h);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive) continue;
            if (e.gang != static_cast<int>(h)) continue;
            if (e.raw_tag < 26 || e.raw_tag > 31) continue;
            if (e.arrested || e.custody) continue;
            const std::uint32_t idx1 = static_cast<std::uint32_t>(i) + 1;
            if (idx1 != staffed_index1 && idx1 != boss1)
                members.push_back(idx1);
        }
    }
    // Distinct REAL cells (operation / HQ / the operation's east
    // neighbour): even a one-member gang then seeds distinct (kind, cell,
    // suspects) triples — nothing for the dedupe to merge.
    std::vector<std::pair<std::uint16_t, std::uint16_t>> cells;
    const auto push_cell = [&cells](std::uint16_t cc, std::uint16_t cr) {
        for (const auto& c : cells)
            if (c.first == cc && c.second == cr) return;
        cells.push_back({cc, cr});
    };
    if (anchor) {
        push_cell(static_cast<std::uint16_t>(anchor->fine_col),
                  static_cast<std::uint16_t>(anchor->fine_row));
        if (grid_->at(static_cast<std::uint32_t>(anchor->fine_col) + 1u,
                      static_cast<std::uint32_t>(anchor->fine_row)))
            push_cell(static_cast<std::uint16_t>(anchor->fine_col + 1),
                      static_cast<std::uint16_t>(anchor->fine_row));
    }
    if (gangs_[h].hq_col >= 0 && gangs_[h].hq_row >= 0)
        push_cell(static_cast<std::uint16_t>(gangs_[h].hq_col),
                  static_cast<std::uint16_t>(gangs_[h].hq_row));
    if (cells.empty()) push_cell(0, 0);
    int seeded = 0;
    int k = 0;
    while (justice_.open_crimes_against(static_cast<int>(h)) < 3) {
        CrimeEvent ce;
        ce.serial = justice_.next_serial();
        justice_.set_next_serial(ce.serial + 1);
        ce.order_type = 0x12;
        ce.state = CrimeState::Pending;
        ce.gang = static_cast<int>(h);
        ce.suspicion = 100;
        ce.grace = justice_.crime_window(0x12);   // The ctor's +0x28 (0x722DF0)
        const auto& cell = cells[static_cast<std::size_t>(k) % cells.size()];
        ce.col = cell.first;
        ce.row = cell.second;
        if (!members.empty())
            ce.suspects.push_back(
                members[static_cast<std::size_t>(k) % members.size()]);
        justice_.crimes_mutable().push_back(std::move(ce));
        ++seeded;
        ++k;
    }
    // The raid arm reads a SOLVED FBI racket event at the
    // premises (0x4F7750 row by type, 0x4F5AE0 state 4) - the knob stages
    // that case directly (the organic chain - filing, the manager contest,
    // the investigation - takes weeks), bound to the staffed hood.
    if (anchor && anchor->premises && anchor->premises->ill_type <= 14) {
        static const int kRacketRow[15] = {45, 46, 47, 48, 50, 51, 52, 53,
                                           49, 54, -1, 56, 57, 58, 55};
        const int row = kRacketRow[anchor->premises->ill_type];
        if (row > 0) {
            CrimeEvent ce;
            ce.serial = justice_.next_serial();
            justice_.set_next_serial(ce.serial + 1);
            ce.order_type = static_cast<std::uint8_t>(row);
            ce.state = CrimeState::Solved;
            ce.owner = 1;
            ce.gang = static_cast<int>(h);
            ce.suspicion = anchor->premises->suspicion;
            // The ctor's +0x28 (0x722DF0), the state-4 arrest window (0x723FC0 case 4).
            ce.grace = justice_.crime_window(row);
            ce.col = static_cast<std::uint16_t>(anchor->fine_col);
            ce.row = static_cast<std::uint16_t>(anchor->fine_row);
            if (staffed_index1) ce.suspects.push_back(staffed_index1);
            justice_.crimes_mutable().push_back(std::move(ce));
        }
    }
    sim_log("police-raid: QA force knob planted premises %s(%u,%u) "
            "+ %d crimes (%s%s) on gang %zu (GOC_QA_FORCE_RAID)",
            planted ? "" : "(already present) ",
            planted ? planted->fine_col : (anchor ? anchor->fine_col : 0),
            planted ? planted->fine_row : (anchor ? anchor->fine_row : 0),
            seeded,
            members.empty() ? "suspect-less: no live members"
                            : "suspect-bound",
            staffed_index1 ? ", staffed" : "", h);
}

// PoliceDept_FileCrimeReportAgainstPerson 0x4F7750 (thunk
// 0x40101E), called from the premises weekly 0x6ED000 (@0x6ED309-0x6ED355)
// when the premises' occupier (vt+0xA8) exists and is gang rank (0x712D30:
// tag 26..31), its status (vt+0xC8) is 0 and its flags (vt+0x88) carry
// 0x100 (set when the setup/guard term runs out - the recode folds that
// bit into status 0 with count 0). 0x4F7750 walks the FBI docket (+0x138)
// first: a crime not in state 3 whose cell is this same illegal premises
// (GetType 2, the same +4/+5 position, the same +0x54 type and occupier)
// suppresses the filing - one live event per racket. Otherwise it files
// the row of the illegal type (Office, type 10, files nothing):
//   0->45 1->46 2->47 3->48 4->50 5->51 6->52 7->53 8->49 9->54
//   11->56 12->57 13->58 14->55
// on the FBI docket (+0x20 = 1, state 1 from the 0x722DF0 ctor), at the
// premises, suspect = the occupier (0x723A10 also copies his gang byte to
// +0x40), value +0x24 = the premises' +0x44 suspicion byte. The occupier
// resolves like vt+0xA8: a living stationed runner, else (HQ-hosted or
// runner-less) the gang's command object (tag 30) - no person the recode
// can name, so that row files with no suspect and the owner's gang byte
// (reduction); its racket branch never opens (it wants a tag-28 manager),
// as in retail.
void World::report_premises_to_fbi(Cell& cell) {
    if (!cell.premises || cell.premises->ill_type > 14) return;
    const CellPremises& pr = *cell.premises;
    // vt+0xC8 == 0 and (FLAG-100) the operational bit 0x100 itself.
    if (pr.status != 0 || (cell.order_flags & 0x100) == 0) return;
    static const int kRacketRow[15] = {45, 46, 47, 48, 50, 51, 52, 53,
                                       49, 54, -1, 56, 57, 58, 55};
    const int row = kRacketRow[pr.ill_type];
    const auto& all = entities_.all();
    std::uint32_t occ1 = 0;
    if (cell.runner_entity > 0 && cell.runner_entity <= all.size() &&
        all[cell.runner_entity - 1].alive)
        occ1 = cell.runner_entity;
    int gang = 15;
    if (occ1) {
        const Entity& r = all[occ1 - 1];
        if (r.raw_tag < 26 || r.raw_tag > 31) return;   // 0x712D30
        gang = r.gang >= 0 ? r.gang : 15;
    } else {
        // The tag-30 gang command (passes 0x712D30).
        if (pr.owner_gang < 0 ||
            static_cast<std::size_t>(pr.owner_gang) >= gangs_.size() ||
            !gangs_[static_cast<std::size_t>(pr.owner_gang)].active)
            return;
        gang = pr.owner_gang;
    }
    for (const CrimeEvent& c : justice_.crimes())
        if (c.owner == 1 && c.state != CrimeState::Dropped &&
            c.col == cell.fine_col && c.row == cell.fine_row)
            return;   // this premises already carries a live FBI event
    if (row < 0) return;   // the Office: the switch's default arm
    CrimeEvent ev;
    ev.serial = justice_.next_serial();
    justice_.set_next_serial(ev.serial + 1);
    ev.order_type = static_cast<std::uint8_t>(row);
    ev.state = CrimeState::Pending;
    ev.owner = 1;
    const int inv = (crime_table_ &&
                     static_cast<std::size_t>(row) < crime_table_->size())
                        ? (*crime_table_)[static_cast<std::size_t>(row)]
                              .investigation
                        : 0;
    ev.grace = inv > 0 ? inv : 4;   // the ctor's investigation column
    ev.suspicion = pr.suspicion;    // +0x24 = premises +0x44
    ev.gang = gang;
    ev.col = static_cast<std::uint16_t>(cell.fine_col);
    ev.row = static_cast<std::uint16_t>(cell.fine_row);
    if (occ1) ev.suspects.push_back(occ1);
    justice_.crimes_mutable().push_back(std::move(ev));
}

// The FBI raid on a racket (0x4F5AE0 L206-208: a docket crime in
// state 4 -> FBI_DispatchRaidSquad 0x4F6ED0 on the crime cell). The rows
// this pass serves are 0x4F7750's racket events (45..58) once their
// investigation has solved them; the cell must still hold an operational
// illegal premises. The raid is the VISIBLE police squad (muster at the
// precinct, travel, execute at the site; a squad already
// bound for the site dedupes the weekly re-arm); when no force can muster
// the round-2 abstract resolution fires (Msg_FbiRaid 0x480C60, the
// premises torn down, the front closed 4 weeks). Retail's state-4 arm
// serves every FBI row; the other rows (the op-18 leader raid at the
// HQ, the street rows) keep the recode's fold onto their suspects' wanted
// flags (reduction, unchanged). The invented ">= 3 open crimes -> raid the
// most suspicious premises" trigger is retired.
void World::run_police_raids() {
    if (!grid_ || !econ_state_) return;
    // The QA force knob (grammar above): with the knob set the FIRST
    // weekly raid pass plants an operational premises + a solved FBI
    // racket case once per listed gang - a comma list stages SEVERAL
    // gangs at the same pass, so 2+ squads muster concurrently (the
    // round-9 concurrency ask, SG9-03).
    const QaForceRaidSpec force_raid = qa_force_raid_spec();
    if (force_raid.on && !qa_forced_raid_) {
        qa_forced_raid_ = true;
        for (std::size_t h = 0; h < gangs_.size(); ++h) {
            if (!gangs_[h].active) continue;
            const bool listed = force_raid.human_legacy
                                    ? gangs_[h].human
                                    : (h < 4 && force_raid.gangs[h]);
            if (!listed) continue;
            qa_force_raid_plant(h);
            if (force_raid.human_legacy) break;   // legacy: first human only
        }
    }
    // ESCORT-CAPTIVE-FBI-LIST: each site keeps the serial of its first crime in docket
    // order, the case 0x4F6ED0 stores at the detail's +0xBC (@0x4F719B).
    struct RaidSite {
        std::uint16_t col, row;
        std::uint32_t case_serial;
    };
    std::vector<RaidSite> sites;
    for (const CrimeEvent& c : justice_.crimes()) {
        if (c.owner != 1 || c.state != CrimeState::Solved) continue;
        if (c.order_type < 45 || c.order_type > 58) continue;
        bool seen = false;
        for (const RaidSite& st : sites)
            if (st.col == c.col && st.row == c.row) seen = true;
        if (!seen) sites.push_back({c.col, c.row, c.serial});
    }
    for (const RaidSite& site : sites) {
        Cell* target = grid_->at_mutable(site.col, site.row);
        if (!target || !target->premises || target->premises->ill_type > 14)
            continue;
        if (target->premises->status != 0) continue;
        const int og = target->premises->owner_gang;
        if (og < 0 || static_cast<std::size_t>(og) >= gangs_.size()) continue;
        const auto g = static_cast<std::size_t>(og);
        if (!dispatch_police_raid_squad(*target, g, site.case_serial)) {
            if (gangs_[g].human) {
                TelegramRawEvent ev;
                ev.kind = TelegramKind::FbiRaid;
                ev.reporter_index1 = 0;   // the site reports
                ev.cell_c = static_cast<std::uint16_t>(target->fine_col);
                ev.cell_r = static_cast<std::uint16_t>(target->fine_row);
                telegram_feed_.push_raw(ev);
            }
            // RAID-RAZE-LINK: the same tail as the squad's (0x584940): the
            // press record and the booked raze. (Retail has no squad-less
            // raid: 0x4F6ED0 returns when its agent pool +0xE4 is empty; this
            // abstract arm is the recode's.)
            raid_book_site(*target);
        }
    }
}

// Ride (ledger2 row 5): park one police-liveried car per precinct.
// A straight directed-lane cell near the station anchor (so the ride can
// drive off immediately), tag-13 with the police furniture record
// (sprite_row 17 — the retail model-17 "police car", corpus 0x4F6ED0
// `*(v37+12)=17`), source kPoliceSource so the ambient/driver systems skip
// it, gang -1. Deterministic first-fit spiral (RNG-free) keeps the entity
// count a pure function of the map.
void World::seed_police_cars() {
    if (!grid_) return;
    const int fw = static_cast<int>(grid_->fine_width());
    const int fh = static_cast<int>(grid_->fine_height());
    // Precinct anchors = the police officer stacks (4+ in one cell — the SAME
    // rule seed_police_duty uses). Computed here INDEPENDENTLY so this can
    // run BEFORE the sim systems bind (it appends entities; the per-entity
    // agent/traffic/driving vectors are sized at bind time). police_stations_
    // is populated later, keyed to the identical stacks.
    std::vector<std::pair<int, int>> anchors;
    {
        std::vector<std::pair<std::uint32_t, int>> stacks;
        for (const Entity& e : entities_.all()) {
            if (!is_police(e)) continue;
            const std::uint32_t key =
                (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
            bool found = false;
            for (auto& s : stacks)
                if (s.first == key) { ++s.second; found = true; break; }
            if (!found) stacks.push_back({key, 1});
        }
        for (const auto& s : stacks)
            if (s.second >= 4)
                anchors.push_back({static_cast<int>(s.first & 0xFFFF),
                                   static_cast<int>(s.first >> 16)});
    }
    // Cells already carrying a vehicle are not park candidates.
    std::vector<std::uint8_t> taken(static_cast<std::size_t>(fw) * fh, 0);
    for (const Entity& e : entities_.all())
        if (e.kind == EntityKind::Vehicle && e.fine_col < fw && e.fine_row < fh)
            taken[static_cast<std::size_t>(e.fine_row) * fw + e.fine_col] = 1;
    const auto straight_lane = [&](int c, int r) -> int {
        const Cell* cell = grid_->at(static_cast<std::uint32_t>(c),
                                     static_cast<std::uint32_t>(r));
        if (!cell || cell->type != 0) return -1;
        const std::uint8_t s = cell->shape & 0x7F;
        return (s <= 3 || (s >= 8 && s <= 11)) ? static_cast<int>(s) : -1;
    };
    for (const auto& anchor : anchors) {
        bool placed = false;
        for (int rad = 1; rad <= 14 && !placed; ++rad) {
            for (int dy = -rad; dy <= rad && !placed; ++dy) {
                for (int dx = -rad; dx <= rad && !placed; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    const int c = anchor.first + dx;
                    const int r = anchor.second + dy;
                    if (c < 0 || r < 0 || c >= fw || r >= fh) continue;
                    if (taken[static_cast<std::size_t>(r) * fw + c]) continue;
                    const int sh = straight_lane(c, r);
                    if (sh < 0) continue;
                    int ddx = 0, ddy = 0;
                    if (sh == 0 || sh == 8) ddy = 1;
                    else if (sh == 1 || sh == 9) ddy = -1;
                    else if (sh == 2 || sh == 10) ddx = -1;
                    else ddx = 1;
                    Entity e;
                    e.id = 0xFCC00000u +
                           static_cast<std::uint32_t>(entities_.size());
                    e.kind = EntityKind::Vehicle;
                    e.raw_tag = 13;
                    e.source_section = TrafficSystem::kPoliceSource;
                    e.gang = -1;
                    e.type_index = 0;   // car A (speed 3)
                    e.sprite_row = 17;  // police-car furniture record (model 17)
                    e.fine_col = static_cast<std::uint16_t>(c);
                    e.fine_row = static_cast<std::uint16_t>(r);
                    // Kerb-side park band (44/52 cross, 48 travel — the
                    // authored stock's pose), facing along the lane.
                    const int band = (ddy > 0 || ddx < 0) ? 52 : 44;
                    e.sub_x = static_cast<std::int8_t>(ddx != 0 ? 48 : band);
                    e.sub_y = static_cast<std::int8_t>(ddx != 0 ? band : 48);
                    e.facing = (ddx > 0)    ? 4
                               : (ddx < 0)  ? 12
                               : (ddy > 0)  ? 8
                                            : 0;
                    entities_.add(e);
                    taken[static_cast<std::size_t>(r) * fw + c] = 1;
                    placed = true;
                }
            }
        }
    }
    // The backup squads' cars (0x576F50 `new 0x168`, one per squad). Retail
    // news them at each former; the recode keeps one cohort and re-parks it.
    if (anchors.empty()) return;
    for (int k = 0; k < kPoliceBackupSquads; ++k) {
        Entity e;
        e.id = 0xFBC00000u + static_cast<std::uint32_t>(entities_.size());
        e.kind = EntityKind::Vehicle;
        e.raw_tag = 13;
        e.source_section = TrafficSystem::kPoliceSource;
        e.gang = -1;
        e.type_index = 0;
        e.sprite_row = 17;
        e.fine_col = static_cast<std::uint16_t>(anchors.front().first);
        e.fine_row = static_cast<std::uint16_t>(anchors.front().second);
        entities_.add(e);
    }
    police_park_backup_cars();
}

// dispatch: muster a raid squad at the precinct nearest the
// target. Draft order (deterministic, no RNG): an idle tag-18 sergeant in
// the reserve leads when one exists (the retail "kind 18 police raid unit"
// identity), then reserve constables of the anchor station, then any other
// station's reserves (the dept pools together weekly anyway). Idle = no
// current order, so beats/posts/details and mid-arrest officers are never
// hijacked. Returns false when no station or no officer can muster.
bool World::dispatch_police_raid_squad(Cell& target, std::size_t gang,
                                       std::uint32_t case_serial) {
    // A squad already en route to this site: the raid is handled — the
    // weekly re-trigger must not stack a second resolution on it.
    if (raid_squads_.targeting(static_cast<std::uint16_t>(target.fine_col),
                               static_cast<std::uint16_t>(target.fine_row)))
        return true;
    const int st = nearest_police_station(target.fine_col, target.fine_row);
    if (st < 0) return false;
    const PoliceStation& station =
        police_stations_[static_cast<std::size_t>(st)];
    const auto& all = entities_.all();
    std::vector<std::size_t> lead, home_pool, far_pool;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_police(e) || !e.alive || e.custody) continue;
        if (e.raw_tag != 17 && e.raw_tag != 18) continue;
        auto it = police_duty_.find(static_cast<std::uint32_t>(i));
        if (it == police_duty_.end() ||
            it->second.role != kPoliceReserve || it->second.authored)
            continue;
        const OrderQueue* q = orders_.queue(i);
        if (q && q->has_current()) continue;
        if (raid_squads_.is_member(i)) continue;
        if (e.raw_tag == 18)
            lead.push_back(i);
        else if (it->second.station == st)
            home_pool.push_back(i);
        else
            far_pool.push_back(i);
    }
    std::vector<std::size_t> pool;
    pool.reserve(lead.size() + home_pool.size() + far_pool.size());
    pool.insert(pool.end(), lead.begin(), lead.end());
    pool.insert(pool.end(), home_pool.begin(), home_pool.end());
    pool.insert(pool.end(), far_pool.begin(), far_pool.end());
    if (pool.empty()) return false;
    const std::uint32_t id = raid_squads_.dispatch(
        static_cast<std::uint16_t>(target.fine_col),
        static_cast<std::uint16_t>(target.fine_row), station.col, station.row,
        static_cast<int>(gang), pool, entities_, orders_);
    if (id == 0) return false;
    // Ride (ledger2 row 5): the squad boards the precinct police
    // car and RIDES to the site (leader drives, members hidden). Falls back
    // to the dispatch walk legs when no fleet car is free / no route.
    for (RaidSquad& sq : raid_squads_.squads_mutable())
        if (sq.id == id) {
            sq.case_serial = case_serial;   // ESCORT-CAPTIVE-FBI-LIST: the detail's +0xBC
            board_raid_squad(sq);
            break;
        }
    return true;
}

// ride: put a just-formed squad aboard the precinct police car
// and start the leader's ride to the site. The squad's members had their
// walk legs issued by dispatch(); this REPLACES them with the ride (leader
// drives, members ride hidden in the occupant bank). Returns false — the
// squad keeps walking (the documented fallback) — when no fleet car is free
// or the ride has no route.
bool World::board_raid_squad(RaidSquad& sq) {
    if (sq.members.empty()) return false;
    auto& all = entities_.all_mutable();
    const std::uint32_t lead1 = sq.members.front().index1;
    if (lead1 == 0 || lead1 > all.size()) return false;
    // The free precinct fleet car nearest the muster station.
    std::size_t car = SIZE_MAX;
    int best = 1 << 30;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Vehicle || e.raw_tag != 13) continue;
        if (e.source_section != TrafficSystem::kPoliceSource) continue;
        if (is_police_backup_car(e)) continue;            // A squad's own
        if (!e.alive || e.driver_index1 != 0) continue;   // in use / dead
        const int d =
            std::max(std::abs(static_cast<int>(e.fine_col) - sq.station_col),
                     std::abs(static_cast<int>(e.fine_row) - sq.station_row));
        if (d < best) { best = d; car = i; }
    }
    if (car == SIZE_MAX) return false;
    // The raid site is a built (premises) master — undrivable, and often
    // interior to its block, beyond the driving BFS's park tolerance from an
    // arbitrary approach. Aim the ride at the nearest STRAIGHT drivable lane
    // cell to the site — the "site kerb" the squad drives up to and dismounts
    // at (the spec's `travel_leg` to the site kerb). plan_route then parks
    // right there (best_d ~ 0) and the officers walk the last metres.
    std::uint16_t aim_c = sq.target_col, aim_r = sq.target_row;
    {
        int best_lane = 1 << 30;
        for (int rad = 1; rad <= 12; ++rad) {
            for (int dy = -rad; dy <= rad; ++dy)
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    const int c = static_cast<int>(sq.target_col) + dx;
                    const int r = static_cast<int>(sq.target_row) + dy;
                    if (c < 0 || r < 0) continue;
                    const Cell* cell = grid_->at(static_cast<std::uint32_t>(c),
                                                 static_cast<std::uint32_t>(r));
                    if (!cell || cell->type != 0) continue;
                    const std::uint8_t s = cell->shape & 0x7F;
                    if (!(s <= 3 || (s >= 8 && s <= 11))) continue;
                    const int d = std::abs(dx) + std::abs(dy);
                    if (d < best_lane) {
                        best_lane = d;
                        aim_c = static_cast<std::uint16_t>(c);
                        aim_r = static_cast<std::uint16_t>(r);
                    }
                }
            if (best_lane < (1 << 30)) break;   // nearest ring with a lane wins
        }
    }
    // The ride replaces every member's dispatch walk leg.
    for (const RaidSquadMember& m : sq.members)
        if (m.index1 != 0 && m.index1 <= all.size())
            orders_.clear(m.index1 - 1);
    if (!driving_.start_squad_ride(entities_, lead1 - 1, car, aim_c, aim_r,
                                   movement_)) {
        // No ride route: restore the walk legs (the fallback) and bail.
        for (const RaidSquadMember& m : sq.members) {
            if (m.index1 == 0 || m.index1 > all.size()) continue;
            Order o;
            o.kind = OrderKind::GoTo;
            o.flags = kOrderAutoIssued | kOrderNoDistract;
            o.dest_col = sq.target_col;
            o.dest_row = sq.target_row;
            orders_.assign(m.index1 - 1, o);
        }
        return false;
    }
    sq.car_index1 = static_cast<std::uint32_t>(car) + 1;
    sq.riding = true;
    // Members ride HIDDEN aboard (goal-10 ph 1 occupant bank, driving.h);
    // they materialize at the site on disembark. The leader is the visible
    // driver (his ride journey owns his position until he alights).
    for (std::size_t k = 1; k < sq.members.size(); ++k) {
        const std::uint32_t mi = sq.members[k].index1;
        if (mi == 0 || mi > all.size() || !all[mi - 1].alive) continue;
        all[mi - 1].aboard = true;
        all[mi - 1].vehicle_index1 = sq.car_index1;
    }
    sim_log("police-raid: squad %u boards police car at (%u,%u) -> rides to "
            "(%u,%u)",
            sq.id, all[car].fine_col, all[car].fine_row, sq.target_col,
            sq.target_row);
    return true;
}

// The ride journey completed (or aborted): materialize the squad at the
// leg's destination (site on Travel, precinct on Return) — the occupant-bank
// setPos-at-parked-car model. Escorting officers (walking a captive on the
// Return leg) are left on their feet.
void World::disembark_raid_squad(RaidSquad& sq) {
    auto& all = entities_.all_mutable();
    const std::uint16_t dc =
        sq.phase == RaidSquadPhase::Return ? sq.station_col : sq.target_col;
    const std::uint16_t dr =
        sq.phase == RaidSquadPhase::Return ? sq.station_row : sq.target_row;
    for (std::size_t k = 0; k < sq.members.size(); ++k) {
        const std::uint32_t mi = sq.members[k].index1;
        if (mi == 0 || mi > all.size()) continue;
        Entity& e = all[mi - 1];
        if (!e.alive) continue;
        const OrderQueue* q = orders_.queue(mi - 1);
        const bool escorting =
            q && q->has_current() &&
            q->current()->kind == OrderKind::ArrestEscort;
        if (escorting) continue;         // walking a captive: stays on foot
        if (k != 0 && !e.aboard) continue;   // never boarded this leg
        e.aboard = false;
        e.vehicle_index1 = 0;
        int pc = dc, pr = dr;
        bool put = movement_.walkable(pc, pr);
        for (int rad = 1; rad <= 4 && !put; ++rad)
            for (int dy = -rad; dy <= rad && !put; ++dy)
                for (int dx = -rad; dx <= rad && !put; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement_.walkable(dc + dx, dr + dy)) {
                        pc = dc + dx;
                        pr = dr + dy;
                        put = true;
                    }
                }
        e.fine_col = static_cast<std::uint16_t>(pc);
        e.fine_row = static_cast<std::uint16_t>(pr);
        e.sub_x = 48;
        e.sub_y = 48;
        movement_.ensure_agent(mi - 1);
    }
    sq.riding = false;
}

// The per-tick squad wrapper: phase machine first (travel bookkeeping /
// return disband), then the world-owned EXECUTE step for squads that
// assembled this tick.
void World::pump_police_raid_squads(int scale) {
    if (!raid_squads_.any_live()) return;
    // ride: disembark any squad whose leader's ride journey has
    // completed (or aborted), OR whose phase watchdog expired mid-ride —
    // BEFORE the phase machine, so the Travel assembly / Return disband sees
    // the materialized officers this pump. The watchdog matches the squad
    // machine's HALF-a-week phase budget (raid_squad.cpp): a ride that never
    // lands still self-heals into an on-foot assembly.
    const int ride_budget =
        static_cast<int>(std::max<std::uint32_t>(1u, ticks_per_week_ / 2));
    for (RaidSquad& sq : raid_squads_.squads_mutable()) {
        if (!sq.riding) continue;
        const std::uint32_t lead1 =
            sq.members.empty() ? 0 : sq.members.front().index1;
        const bool ride_done = lead1 == 0 || !driving_.riding(lead1 - 1);
        if (ride_done || sq.ticks > ride_budget) disembark_raid_squad(sq);
    }
    // RAID-TICK (.5, X5.2, X6.1): the squad is retail's FBI
    // detail (0x4F6ED0 builds it with a kind-21 Raid order; its pump 0x5815C0
    // case 0x15 runs 0x584940, the same phase machine as the tag-18 police
    // squad's 0x7477D0). The recode's Travel is its phases 0 / 1 (the walk
    // and the gathered gate vt+0xD0); Execute is its phase 3, entered once
    // the squad stands gathered at a dest 0x609CF0 accepts:
    //   entry (phase 1 -> 3): the code-23 stimulus in radius 5 (vt+0x88),
    //     the code-22 notify at the dest (vt+0x8C -> 0x5DD420, the "site
    //     raided" path: a tag-20 sender gives Msg_FbiRaid) and sound 12 at
    //     the squad (0x401F32 -> 0x6ABEA0, Raid2);
    //   then the order's +8 word, CrimeTime[0x15] (Crime.xtx row 21: 500;
    //     the detail's setOrder 0x582F90 case 0x15 stamps it, the 0x568810
    //     copy shifts it to +8), counts down by the speed byte while > 0; at
    //     <= 0 the done bit is set and the site work runs (execute_police_raid:
    //     0x584940's tail, then 0x585CB0).
    // A dest 0x609CF0 refuses sets the done bit with no site work (the squad
    // goes home). Reductions: 0x609CF0 is the building test (types 1..10,
    // window bit 0x80 clear) as area_candidate reduces it (the street-
    // neighbour test is not ported). Code 23 has no receiver in retail
    // either: every person's vt+0x60 hands it to its vt+0x5C, and none acts
    // on 23 (0x4C9A60 returns at case 23; 0x5D6B70, 0x6F1DD0, 0x4C0610,
    // 0x75F7D0, 0x745E70 -> 0x516450, 0x583400 -> 0x4255A0 have no arm).
    std::vector<std::uint32_t> travelling;
    for (const RaidSquad& sq : raid_squads_.squads())
        if (sq.phase == RaidSquadPhase::Travel) travelling.push_back(sq.id);
    raid_squads_.tick(entities_, orders_, ticks_per_week_, scale);
    const int dwell = crime_table_ && crime_table_->size() > 0x15
                          ? (*crime_table_)[0x15].order_time
                          : 500;
    for (RaidSquad& sq : raid_squads_.squads_mutable()) {
        if (sq.phase != RaidSquadPhase::Execute) continue;
        const bool entered =
            std::find(travelling.begin(), travelling.end(), sq.id) != travelling.end();
        if (entered) {
            if (!raid_site_ok(sq)) {
                execute_police_raid(sq);   // no building: nothing there to raid
                continue;
            }
            raid_arrive(sq);
            continue;
        }
        // The count-down: +8 -= speed while > 0, so the work runs on the
        // tick after the word reaches 0 (sq.ticks ages by `scale` a call).
        if (sq.ticks >= dwell + scale) execute_police_raid(sq);
    }
}

// 0x609CF0 as area_candidate reduces it: the raid's dest is a building cell
// (GetType 1..10) whose window (vt+0x88) has neither 0x80 nor 0x400 set.
// RAID-RAZE-LINK (X6.2): a raid or a Shut Down books window bit 0x80
// (Cell::pending_disposal() 1), so a second squad at a booked site goes home.
bool World::raid_site_ok(const RaidSquad& sq) const {
    const Cell* c = grid_ ? grid_->at(sq.target_col, sq.target_row) : nullptr;
    // The whole 0x480 test (0x400 arrives only in a cell pack, 0x5243B0).
    return c != nullptr && c->type >= 1 && c->type <= 10 && (c->order_flags & 0x480) == 0;
}

// RAID-RAZE-LINK (X6.2): 0x584940's phase-3 tail on its dest cell, ahead of
// the arrest walk 0x585CB0. On a type 1..10 cell: the type-8 press record
// 0x401B18 = 0x438B90(cell, detail+0xB8 != 0) - the captive slot read BEFORE
// the walk, so 0 for the recode's squad, which holds none yet - and, unless
// the cell is type 2 of kind 10 (the Office), window |= 0x80 (vt+0x88 / vt+0x8C
// = 0x5275A0 / 0x5275B0). The weekly per-block pass 0x557A40 razes a master
// with that bit through 0x557AF0 (weekly_raze_pass).
// Returns true when the raze was booked.
bool World::raid_book_site(Cell& c) {
    if (c.type < 1 || c.type > 10) return false;
    OrderSystem::NewsEvent nev;
    nev.type = 8;
    nev.col = c.fine_col;
    nev.row = c.fine_row;
    nev.flag = 0;
    orders_.book_news_event(nev);
    if (c.premises && c.premises->ill_type == 10) return false;   // the Office
    c.order_flags = static_cast<std::uint16_t>(c.order_flags | 0x80);   // FLAG-100
    return true;
}

// RAID-TICK-B (X6.1): the occupant's vt+0x104 with the FBI detail as a2
// (tag 20, a2+10 == 0x14): true = he submits and becomes the captive.
//  - tags 26 / 27: 0x4C0EC0 / 0x761E00 -> 0x4616D0: accept unless already
//    held (+0x84 bit 0x80);
//  - tags 28 / 31: 0x4D9FB0 / 0x49A530 case 0x14. v4 = the detail's agent
//    count (+0xA0, its +0x94 list) + 1, v5 = his crew count (+0x120, the
//    +0x114 list) + 1; score = (v4 - 2 > v5 ? 64 : v4 + 2 < v5 ? -64 : 0) +
//    Intelligence (+0x80) + (rand(0x168) & 0x1F) - 16; +100000 standing in an
//    Office (a type-2 cell of kind 10); 161 when vt+0x148 (0x4E0950: he, or
//    more than half of him and his crew, carries a gun, 0x6F9AA0) is false.
//    Under 20 he fights (vt+0x14C = 0x4C8520), up to 128 he runs to his gang's
//    HQ (goal 13 to gang +726 / +730), above 128 he submits; a refusal plays
//    NoArrest (64) for the local gang.
// The fight is vt+0x14C(detail) = 0x4C8520, World::look_engage: he engages the
// detail's first valid man (0x6F7360), his crew the others round-robin.
// Reductions: a fight under way (goal top of type 3 -> score 0) reads the
// recode's goal byte (look_goal); the detail is its leader, its +0x94 agents
// the raid squad (look_police_group); the submit's own hold of the captive (his
// +0x84 |= 0x80, goal flush and 12000 wait on the detail) is the existing
// ArrestEscort chain's; his crew's and his gun are raid_hold_crew's (RAID-CREW-HOLD).
namespace {

// RAID-RECLASS stage 2 (.2 / N1.1): 0x6F8F90, a class-29 hood's
// vt+0x104 when his +0xBC is not set. The re-class is permanent and runs before the new
// object answers:
//  - +0xC0 set (@0x6F8FCE): a new 0x160 (0x407383 = 0x4C3760) copied by 0x4061F4 =
//    0x4D9C20 (class byte 28, +0xBC := 0; the base copy keeps +0xC0, the wage and the
//    demand, no 0x460870 re-quote), appended to the team's +0x1C0 list (0x45C970, ecx =
//    team + 0x1C0, @0x6F9027), unlinked from its +0x1A0 pool (@0x6F903A-@0x6F9170) and
//    from the gang's +0x13C (0x40600A @0x6F91A9). The recode's team lists are
//    crew_leader_index1 itself, as for seat_host's 0x4D9C20 promotion: rank and class 28,
//    the team kept, head_index1 := 0;
//  - else +0x74 set (@0x6F91E4): a new 0x284 (0x407BDF = 0x48C950) copied by 0x4065A0 =
//    0x499F80 (class byte 31, the team name; +0xC0 := self, the recode's 0), appended to
//    the gang's second list +0x11C (0x68BE60 @0x6F9239) and removed from the pool +0x13C
//    (@0x6F9247): rank 28 / class 31 and Entity::second_list (off the +0xFC page tabs);
//  - else 0 (not reached: 0x585CB0 walks gang men only).
// The old record is freed and its references moved (0x40600A = 0x4A1740); the recode
// keeps the entity (the meetings re-class convention). Returns true when he was re-made.
bool raid_reclass_hood(World& w, std::vector<Entity>& all, std::size_t i) {
    Entity& e = all[i];
    const std::uint32_t t1 = e.crew_leader_index1;
    if (t1 != 0 && t1 <= all.size() && all[t1 - 1].kind == EntityKind::Person &&
        all[t1 - 1].alive) {
        e.raw_tag = 28;
        e.type_index = 28;
        e.head_index1 = 0;
        sim_log("police-raid: hood %zu re-made a class-28 head under team %u (0x6F8F90)", i, t1);
        return true;
    }
    if (e.gang >= 0) {
        e.raw_tag = 28;
        e.type_index = 31;
        e.crew_leader_index1 = 0;
        e.head_index1 = 0;
        e.team_name = w.default_team_name(e);   // UI-TEAMNAME: 0x499F80
        e.second_list = true;
        sim_log("police-raid: hood %zu re-made a class-31 lieutenant on g%d's +0x11C (0x6F8F90)",
                i, e.gang);
        return true;
    }
    return false;
}

}  // namespace

// RAID-CREW-HOLD (.1): 0x4D9FB0 / 0x49A530 LABEL_102, the class 28 / 31
// submit (score above 128, a2 = the detail; @0x4DA607 onward in 0x4D9FB0):
//  - 0x40448F = 0x6F8F90 on him (@0x4DA617, ecx = him): its non-29 arm (@0x6F929F) sets +0x84
//    |= 0x80 (the recode's at the cuff, the ArrestEscort chain), drops his gun 0x4039D6 =
//    0x6F8D70 (the +0xC4 code's stock: his +0xC0's dword when above 0, else his gang's; then
//    +0xC4 := 0) and, with his +0xB8 & 1, sets his +0xC0's byte +0x17A (not modelled: no
//    reader is known to the recode);
//  - the first crew loop (@0x4DA61C-@0x4DA647): every man of his +0x114 list gets +0x84 |=
//    0x80 and drops his gun (0x6F8D70, ecx = the man);
//  - the second crew loop (@0x4DA727-@0x4DA81E): OrderSystem::hold_detail_crew.
// The recode's detail is its escorting officer (`officer`). Reductions (named): a crew man
// aboard a car, in custody or already held (arrested) is left as he is; the head's +0x17A.
void World::raid_hold_crew(std::size_t captive, std::size_t officer) {
    auto& all = entities_.all_mutable();
    if (captive >= all.size()) return;
    Entity& head = all[captive];
    if (head.kind != EntityKind::Person || (head.raw_tag != 28 && head.raw_tag != 31)) return;
    drop_weapon_stock(head);
    head.weapon = 0;
    int held = 0;
    for (const std::uint32_t m1 : head.squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        Entity& m = all[m1 - 1];
        if (m.kind != EntityKind::Person || !m.on_map() || m.arrested) continue;
        m.arrested = true;
        drop_weapon_stock(m);
        m.weapon = 0;
        ++held;
    }
    const int taken =
        orders_.hold_detail_crew(officer, static_cast<std::uint32_t>(captive) + 1, movement_,
                                 entities_, *rng_);
    if (held > 0)
        sim_log("police-raid: head %zu submits with %d of his crew held (%d walking to the "
                "detail, 0x4D9FB0 LABEL_102)", captive, held, taken);
}

bool World::raid_surrenders(std::size_t who, const RaidSquad& sq, bool as_head) {
    auto& all = entities_.all_mutable();
    if (who >= all.size()) return false;
    Entity& m = all[who];
    if (!m.alive || m.arrested || m.custody) return false;
    if (m.raw_tag == 26 || m.raw_tag == 27) return true;
    if (!as_head && m.raw_tag != 28 && m.raw_tag != 31) return false;
    int agents = 0;
    for (const RaidSquadMember& sm : sq.members)
        if (sm.index1 != 0 && sm.index1 <= all.size() && all[sm.index1 - 1].alive) ++agents;
    const int v4 = agents + 1;
    const int v5 = static_cast<int>(m.squad.size()) + 1;
    const int adj = v4 - 2 > v5 ? 64 : (v4 + 2 < v5 ? -64 : 0);
    int score = 0;
    if (look_goal(who, nullptr) != 3)   // goal top of type 3 (fighting): 0
        score = adj + static_cast<int>(m.intelligence) +
                static_cast<int>(rng_->next_u32() & 0x1Fu) - 16;
    if (const Cell* here = grid_ ? grid_->at(m.fine_col, m.fine_row) : nullptr)
        if (here->type == 2 && here->premises && here->premises->ill_type == 10)
            score += 100000;
    const auto gun = [](const Entity& p) {
        return p.weapon == 1 || p.weapon == 2 || p.weapon == 3 || p.weapon == 9 ||
               p.weapon == 10;
    };
    bool armed = gun(m);
    if (!armed) {
        int n = 1, with = 0;
        for (const std::uint32_t s1 : m.squad) {
            if (s1 == 0 || s1 > all.size()) continue;
            ++n;
            if (gun(all[s1 - 1])) ++with;
        }
        armed = n / 2 < with;
    }
    if (!armed) score = 161;
    if (score > 128) return true;
    const bool local = m.gang >= 0 && static_cast<std::size_t>(m.gang) < gangs_.size() &&
                       gangs_[static_cast<std::size_t>(m.gang)].human;
    if (score < 20) {
        // vt+0x14C(detail) = 0x4C8520: he and his crew take on the detail.
        if (!sq.members.empty() && sq.members.front().index1 != 0)
            look_engage(who, sq.members.front().index1);
    } else {
        // Goal 13 to the gang's HQ (the recode's GoTo).
        const GangDef* gd = m.gang >= 0 && static_cast<std::size_t>(m.gang) < gangs_.size()
                                ? &gangs_[static_cast<std::size_t>(m.gang)]
                                : nullptr;
        if (gd && gd->hq_col >= 0 && gd->hq_row >= 0) {
            orders_.clear(who);
            Order home;
            home.kind = OrderKind::GoTo;
            home.flags = kOrderAutoIssued;
            home.dest_col = static_cast<std::uint16_t>(gd->hq_col);
            home.dest_row = static_cast<std::uint16_t>(gd->hq_row);
            orders_.assign(who, home);
        }
    }
    if (local && raid_barks_.size() < 64)
        raid_barks_.push_back({static_cast<std::uint32_t>(who), 64});
    return false;
}

// RAID-RECLASS stage 3 (.3 / N1.3 / O4): 0x585CB0's tag-30 arm on a gang
// command (class 30), read whether or not the detail holds a captive.
//  - His vt+0x104 is 0x4616D0 (command vtable 0x781428 + 0x104): with bit 0x80 clear (the walk
//    gate saw to it) +0xA4 := the detail and +0x84 |= 0x80; for a gang man (+0x84 & 0x1F !=
//    15) 0x409584 = 0x480E30, "I've been arrested!" (TelegramKind::Arrested, the human inbox
//    gate at build time); and for a class 30 nothing else: no goal flush, no group join, no
//    12000-tick follow of the holder, no walk. So he keeps his goals and is not the captive
//    (its answer is not read by case 0x1E).
//  - Case 0x1E: +0x84 |= 0x80 again and onto detail+0x8C + 248 (the F.B.I.'s +0xB0 custody
//    list, JusticeSystem::fbi_custody) unless he is on it; then the police docket's crime
//    naming his id (0x40466A = 0x578A30), else the F.B.I.'s (0x402DA6 = 0x4F7FC0); with one,
//    the type-9 press record on it (0x40486D = 0x438C80; book_press_arrest, no crime solved,
//    no 0x723A10) and vt+4(detail+0x8C + 344) = 0x5D1E50, a setPos to the force's station
//    point.
// The recode's detail is its raid squad, acting through its leader: he is the holder. The
// station move is the recode's custody (the mapping the escort's bank takes for 0x580360's
// identical delivery, +0xF8 append then vt+4(+344)), placed at the squad's precinct anchor.
// Reduction (named): retail's man at the station point keeps his goals (only the F.B.I.'s
// weekly deletes them); the recode's custody is off the map, so they do not run there.
void World::raid_hold_command(std::size_t i, const RaidSquad& sq) {
    auto& all = entities_.all_mutable();
    if (i >= all.size()) return;
    Entity& e = all[i];
    if (e.arrested) return;   // 0x4616D0: bit 0x80 already set -> 0
    const std::uint32_t me1 = static_cast<std::uint32_t>(i) + 1;
    e.held_by1 = sq.members.empty() ? 0 : sq.members.front().index1;
    e.arrested = true;
    e.held_standing = true;
    if (e.gang >= 0) {
        TelegramRawEvent ev;
        ev.kind = TelegramKind::Arrested;   // 0x480E30
        ev.reporter_index1 = me1;
        telegram_feed_.push_raw(ev);
    }
    std::vector<std::uint32_t>& list = justice_.fbi_custody();
    if (std::find(list.begin(), list.end(), me1) == list.end()) list.push_back(me1);
    const std::uint32_t serial = justice_.book_press_arrest(me1);
    if (serial != 0) {
        e.custody = true;
        e.held_standing = false;
        orders_.clear(i);
        movement_.cancel_goto(i);
        e.fine_col = sq.station_col;
        e.fine_row = sq.station_row;
    }
    sim_log("police-raid: squad %u holds command %u of g%d%s (0x585CB0 case 0x1E)", sq.id, me1,
            e.gang, serial != 0 ? ", moved to the station" : " standing");
}

// 0x462F30, the command's per-tick slot vt+0x138 (0x403A5D at 0x781428 + 0x138; 0x4DA9D0 is
// the class-28 / 31 slot): a held (+0x84 bit 0x80) live command whose holder +0xA4 is dead or
// held (+0x24 & 0x38000000) gets +0xA4 := 0, bit 0x80 cleared, his goal stack flushed
// (0x403BF2) and a goal-16 walk to his gang's +720 (the HQ; the recode's GoTo); else the slot
// only matches his walk / run byte (+17) to the holder's walk goal. He stays on the F.B.I.'s
// list (the slot does not unlink him; the weekly does).
// Reductions (named): the holder's gone test is the recode's dead / in custody (the recode's
// squad leader rides the fleet car home, `aboard`, which is not counted: retail's detail is a
// walker); the walk / run match is not ported (the recode's gait is the movement's own).
// A held_by1 left by a path that freed him otherwise (an acquittal, a release) is dropped.
void World::run_held_release() {
    auto& all = entities_.all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.held_by1 == 0) continue;
        if (e.kind != EntityKind::Person || !e.arrested || !e.alive) {
            e.held_by1 = 0;
            e.held_standing = false;
            continue;
        }
        const std::uint32_t h1 = e.held_by1;
        if (h1 <= all.size() && all[h1 - 1].alive && !all[h1 - 1].custody) continue;
        e.held_by1 = 0;
        e.arrested = false;
        e.held_standing = false;
        e.custody = false;
        orders_.clear(i);
        movement_.cancel_goto(i);
        const GangDef* gd = e.gang >= 0 && static_cast<std::size_t>(e.gang) < gangs_.size()
                                ? &gangs_[static_cast<std::size_t>(e.gang)]
                                : nullptr;
        if (gd && gd->hq_col >= 0 && gd->hq_row >= 0) {
            Order home;
            home.kind = OrderKind::GoTo;
            home.flags = kOrderAutoIssued;
            home.dest_col = static_cast<std::uint16_t>(gd->hq_col);
            home.dest_row = static_cast<std::uint16_t>(gd->hq_row);
            orders_.assign(i, home);
        }
        sim_log("held: command %zu released, holder %u gone; walks home (0x462F30)", i + 1, h1);
    }
}

// RAID-TICK: the phase-3 entry of 0x7477D0 (phase 1, gathered, the dest
// accepted): the notify 22 at the dest and sound 12 at the squad.
void World::raid_arrive(RaidSquad& sq) {
    const Cell* target = grid_ ? grid_->at(sq.target_col, sq.target_row) : nullptr;
    const bool premises_live = target && target->premises &&
                               target->premises->ill_type <= 14;
    const bool front_live = target && !premises_live && target->is_business() &&
                            target->master_col == 0xFFFF &&
                            target->master_row == 0xFFFF &&
                            target->runner_gang >= 0;
    if (premises_live || front_live) {
        const int site_gang = premises_live ? target->premises->owner_gang
                                            : target->runner_gang;
        // The notify-22 telegram at the site. X6: the raiding unit is the FBI
        // detail 0x4F6ED0 builds (tag 20, ctor 0x580100), not a tag-18 police
        // squad, so the occupant's 0x4C9A60 case 22 takes the non-18 arm
        // 0x406E9C = 0x480C60 Msg_FbiRaid (human inbox only - the SP gate).
        if (site_gang >= 0 && static_cast<std::size_t>(site_gang) < gangs_.size() &&
            gangs_[static_cast<std::size_t>(site_gang)].human) {
            TelegramRawEvent ev;
            ev.kind = TelegramKind::FbiRaid;
            ev.reporter_index1 = 0;   // the site reports
            ev.cell_c = sq.target_col;
            ev.cell_r = sq.target_row;
            telegram_feed_.push_raw(ev);
        }
    }
    // Sound 12 (Raid2) at the squad: 0x401F32 at the squad's own position
    // (the recode's squad stands at its leader). No gang gate.
    if (!sq.members.empty() && sq.members.front().index1 != 0 &&
        sq.members.front().index1 <= entities_.size() && raid_barks_.size() < 64)
        raid_barks_.push_back({sq.members.front().index1 - 1, 12});
    sim_log("police-raid: squad %u raids (%u,%u): dwell %d", sq.id, sq.target_col,
            sq.target_row,
            crime_table_ && crime_table_->size() > 0x15 ? (*crime_table_)[0x15].order_time
                                                        : 500);
}

// The raid's site work, run when the Raid order's +8 dwell has counted down
// (RAID-TICK, X6.1): 0x584940's tail (raid_book_site: the press record and
// window bit 0x80, which razes the cell at the weekly pass; RAID-RAZE-LINK)
// and the arrest walk (0x585CB0 on the FBI detail; 0x748C20 is the tag-18
// squad's twin): the 0x4F6ED0 occupant flagging (every tag 26..31 at the cell
// turns wanted), then the arrest pairing (ArrestEscort, the custody chain the
// suite pins). The notify-22 telegram is raid_arrive's, at the dwell's start.
// Officers then walk home through the pulled-officer shepherd; the squad
// object disbands in phase Return.
void World::execute_police_raid(RaidSquad& sq) {
    Cell* target = grid_ ? grid_->at_mutable(sq.target_col, sq.target_row)
                         : nullptr;
    const bool premises_live = target && target->premises &&
                               target->premises->ill_type <= 14;
    // The FBI laundering/fencing raid (0x4F6220 -> 0x4F6ED0) targets
    // a gang-run LEGAL front; its occupants are flagged and paired for arrest
    // exactly the same, and the front takes the same window bit 0x80 (X6.2).
    // (0x7615F0, which older comments called the raid's damage, is the crime
    // maker behind 0x40183E: the crime record and its witness sweep.)
    const bool front_live = target && !premises_live && target->is_business() &&
                            target->master_col == 0xFFFF &&
                            target->master_row == 0xFFFF &&
                            target->runner_gang >= 0;
    auto& all = entities_.all_mutable();
    int flagged = 0, arrests = 0;
    // RAID-RAZE-LINK: 0x584940's tail books the press record and the raze
    // first, on any building cell (the premises stay until the weekly pass).
    const bool razing = target && raid_book_site(*target);
    if (premises_live || front_live) {
        const int site_gang = premises_live ? target->premises->owner_gang
                                            : target->runner_gang;
        const bool human_site =
            site_gang >= 0 &&
            static_cast<std::size_t>(site_gang) < gangs_.size() &&
            gangs_[static_cast<std::size_t>(site_gang)].human;
        // 0x4F6ED0 (L270-L277, at the dispatch in retail): every occupant
        // of the target cell with type 26..31 becomes arrestable
        // (flags |= 0x40).
        std::vector<std::size_t> occupants;
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.on_map()) continue;
            if (e.raw_tag < 26 || e.raw_tag > 31) continue;
            if (e.fine_col != sq.target_col || e.fine_row != sq.target_row)
                continue;
            if (!e.wanted) { e.wanted = true; ++flagged; }
            // 0x585CB0's walk gate: +0x84 bit 0x80 clear (not held) and a
            // gang man (+0x84 & 0x1F != 15).
            if (e.gang >= 0 && !e.arrested && !e.custody) occupants.push_back(i);
        }
        // RAID-TICK-B (X6.1): 0x585CB0, the detail's arrest walk (the tag-18
        // squad's twin is 0x748C20). The detail holds one captive (+0xB8):
        // per occupant, while it has none, the occupant's vt+0x104(detail)
        // decides (raid_surrenders); the first that accepts becomes the
        // captive and the detail's goal 32 (ArrestEscort) - for a tag 29 the
        // captive is his +0xBC (his crew head, who answered for him). A tag
        // 29 with no +0xBC is re-made for good (RAID-RECLASS stage 2:
        // 0x6F8F90's +0xC0 arm makes a class-28 head under his team, its +0x74
        // arm a class-31 lieutenant on the gang's +0x11C; raid_reclass_hood)
        // and answers with that class's vt+0x104 (0x585CB0 looks him up again
        // by id, 0x4022FC, and switches on the new class). Once it holds one,
        // only tag 30 is still read.
        // Reductions (named): the walk is the recode's entity order, not the
        // cell's occupant list (+0x20, newest first); the 0x68 group record
        // (0x5212C0 on city+0x2A8) is not modelled. The tag-30 arm (+0x84 |=
        // 0x80, the station list +248 / +344) is raid_hold_command.
        // X6: a refusal (an occupant alive and free whose vt+0x104 says no)
        // builds goal 26 (0x1A, KillPerson) on HIM (+28 = the occupant, +20 /
        // +24 his position; for a tag 29 the man himself, not his head) and
        // hands it to the detail through 0x406EF1 = 0x587310, which makes it
        // the detail's current goal (the old one goes, a car goal is kept
        // under it). A later captive replaces it with goal 32 (0x404A5C). So
        // the detail ends on ArrestEscort of the captive, or else on
        // KillPerson of the last man who refused.
        std::size_t captive = SIZE_MAX;
        std::size_t refuser = SIZE_MAX;
        for (const std::size_t i : occupants) {
            const Entity& e = all[i];
            // RAID-RECLASS stage 3: a class-30 occupant (the gang command; the
            // recode's raw-31 boss, person_class.h) is read whether or not the detail holds a
            // captive (0x585CB0 LABEL_47 -> LABEL_48) and takes the tag-30 arm: held
            // standing, never the escorted captive (raid_hold_command).
            if (is_gang_command(e, static_cast<std::uint32_t>(i) + 1, &gang_boss_index1_)) {
                raid_hold_command(i, sq);
                continue;
            }
            if (captive != SIZE_MAX) continue;
            std::size_t who = i;
            if (e.raw_tag == 29) {
                // ROSTER-LINKS: +0xBC, the crew head (head_index1), not the
                // +0xC0 team.
                const std::uint32_t l1 = e.head_index1;
                if (l1 != 0 && l1 <= all.size() && all[l1 - 1].alive)
                    who = l1 - 1;
                else
                    raid_reclass_hood(*this, all, i);   // RAID-RECLASS stage 2
            }
            if (raid_surrenders(who, sq))
                captive = who;
            else if (all[i].alive && !all[i].arrested && !all[i].custody)
                refuser = i;
        }
        // (RAID-TICK: the notify-22 telegram went at the phase-3 entry,
        // raid_arrive, 0x584940 phase 1. RAID-RAZE-LINK: retail tears nothing
        // down here; the booked window bit razes the cell at the weekly pass,
        // 0x557A40 -> 0x557AF0, which also takes the premises off the books.)
        // The detail's goal 32 on its captive: the leader takes order 0x20
        // ArrestEscort (detail+0xB8 = target_index1); with none, its goal 26 on
        // the last refuser: the leader takes KillPerson (the Kill executor the
        // gangs run; its police-hunter arm). The others walk home. (Reduction:
        // the detail's agents follow it in retail; the recode's squad acts
        // through its leader, as for the escort.)
        if (captive == SIZE_MAX && refuser != SIZE_MAX && !sq.members.empty() &&
            sq.members.front().index1 != 0 && sq.members.front().index1 <= all.size() &&
            all[sq.members.front().index1 - 1].alive) {
            const std::size_t oi = sq.members.front().index1 - 1;
            orders_.clear(oi);
            Order k;
            k.kind = OrderKind::KillPerson;
            k.flags = kOrderAutoIssued;
            k.target_id = all[refuser].id;
            k.target_index1 = static_cast<std::uint32_t>(refuser) + 1;
            k.dest_col = all[refuser].fine_col;
            k.dest_row = all[refuser].fine_row;
            orders_.assign(oi, k);
            police_mark_pulled(oi);
            sim_log("police-raid: squad %u hunts entity %zu (refused)", sq.id, refuser);
        }
        bool escort_given = false;
        for (const RaidSquadMember& m : sq.members) {
            if (m.index1 == 0 || m.index1 > all.size()) continue;
            const std::size_t oi = m.index1 - 1;
            if (!all[oi].alive) continue;
            if (captive == SIZE_MAX && refuser != SIZE_MAX && &m == &sq.members.front())
                continue;   // the hunter keeps his KillPerson
            orders_.clear(oi);   // drop the travel/hold order
            if (captive != SIZE_MAX && !escort_given) {
                escort_given = true;
                const std::size_t t = captive;
                Order o;
                o.kind = OrderKind::ArrestEscort;
                // ESCORT-CAPTIVE-FBI-LIST: the F.B.I. detail's goal 32 (+0xB8 =
                // the captive) with its case +0xBC; its deliveries go on the F.B.I.'s list.
                o.flags = kOrderAutoIssued | kOrderFbiDetail;
                o.money = static_cast<std::int32_t>(sq.case_serial);
                o.target_id = all[t].id;
                o.target_index1 = static_cast<std::uint32_t>(t) + 1;
                orders_.assign(oi, o);
                ++arrests;
                raid_hold_crew(t, oi);   // RAID-CREW-HOLD: 0x4D9FB0 LABEL_102
            } else {
                // The return leg, as a unit: back to the precinct (the
                // escorting officers walk their captives to their own
                // station anchors instead).
                Order home;
                home.kind = OrderKind::GoTo;
                home.flags = kOrderAutoIssued;
                home.dest_col = sq.station_col;
                home.dest_row = sq.station_row;
                orders_.assign(oi, home);
            }
            police_mark_pulled(oi);   // re-roster after the incident
        }
        sim_log("police-raid: squad %u executes at (%u,%u): %s%s, %d flagged "
                "wanted, %d arrests dispatched%s",
                sq.id, sq.target_col, sq.target_row,
                premises_live ? "premises raided" : "legal front raided (LAW-3)",
                razing ? ", raze booked" : "", flagged, arrests,
                human_site ? ", human site" : "");
    } else {
        // The site emptied while the squad travelled (fire/rival raid/
        // teardown): the raid fizzles — nothing to resolve, no notify.
        for (const RaidSquadMember& m : sq.members) {
            if (m.index1 == 0 || m.index1 > all.size()) continue;
            const std::size_t oi = m.index1 - 1;
            if (!all[oi].alive) continue;
            orders_.clear(oi);
            Order home;
            home.kind = OrderKind::GoTo;
            home.flags = kOrderAutoIssued;
            home.dest_col = sq.station_col;
            home.dest_row = sq.station_row;
            orders_.assign(oi, home);
            police_mark_pulled(oi);
        }
        sim_log("police-raid: squad %u fizzles at (%u,%u): premises "
                "already gone",
                sq.id, sq.target_col, sq.target_row);
    }
    sq.phase = RaidSquadPhase::Return;
    sq.ticks = 0;
    // Return leg "likewise": the squad rides the fleet car back to
    // the precinct (leader drives, non-escorting members hidden) when the
    // leader is free — escorting officers walk their captives home instead
    // (Return disband already releases them). Skipped when the leader is
    // escorting or the car is gone (everyone then walks the GoTo-home legs
    // execute just issued — the fallback).
    if (sq.car_index1 != 0 && sq.car_index1 <= all.size() &&
        all[sq.car_index1 - 1].alive &&
        all[sq.car_index1 - 1].driver_index1 == 0 && !sq.members.empty()) {
        const std::uint32_t lead1 = sq.members.front().index1;
        const OrderQueue* lq = lead1 ? orders_.queue(lead1 - 1) : nullptr;
        const bool leader_escorting =
            lq && lq->has_current() &&
            (lq->current()->kind == OrderKind::ArrestEscort ||
             lq->current()->kind == OrderKind::KillPerson);   // X6: or hunting
        if (lead1 != 0 && lead1 <= all.size() && !leader_escorting) {
            orders_.clear(lead1 - 1);
            if (driving_.start_squad_ride(entities_, lead1 - 1,
                                          sq.car_index1 - 1, sq.station_col,
                                          sq.station_row, movement_)) {
                sq.riding = true;
                for (std::size_t k = 1; k < sq.members.size(); ++k) {
                    const std::uint32_t mi = sq.members[k].index1;
                    if (mi == 0 || mi > all.size() || !all[mi - 1].alive)
                        continue;
                    const OrderQueue* mq = orders_.queue(mi - 1);
                    if (mq && mq->has_current() &&
                        mq->current()->kind == OrderKind::ArrestEscort)
                        continue;   // captor walks his prisoner home
                    orders_.clear(mi - 1);
                    all[mi - 1].aboard = true;
                    all[mi - 1].vehicle_index1 = sq.car_index1;
                }
                sim_log("police-raid: squad %u rides home to precinct (%u,%u)",
                        sq.id, sq.station_col, sq.station_row);
            } else {
                // No route home: restore the leader's walk-home leg.
                Order home;
                home.kind = OrderKind::GoTo;
                home.flags = kOrderAutoIssued;
                home.dest_col = sq.station_col;
                home.dest_row = sq.station_row;
                orders_.assign(lead1 - 1, home);
            }
        }
    }
}

void World::dispatch_arrests() {
    const auto& all = entities_.all();
    // Collect idle constables/sergeants once.
    std::vector<std::size_t> cops;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map()) continue;
        if (e.raw_tag != 17 && e.raw_tag != 18) continue;
        const OrderQueue* q = orders_.queue(i);
        if (q && q->has_current() &&
            q->current()->kind == OrderKind::ArrestEscort)
            continue;   // already working an arrest
        // Raid-squad details are off the pool while mustered (retail
        // detail membership +0x88 keeps them out of the dispatchers).
        if (raid_squads_.is_member(i)) continue;
        cops.push_back(i);
    }
    if (cops.empty()) return;
    int dispatched = 0;
    for (std::size_t t = 0; t < all.size() && dispatched < 8; ++t) {
        const Entity& w = all[t];
        if (w.kind != EntityKind::Person || !w.on_map()) continue;
        // Arrest-on-sight (person flag 0x20, cop-killers) is arrested like
        // wanted men; constables take whoever they can reach.
        if ((!w.wanted && !w.arrest_on_sight) || w.arrested) continue;
        // Nearest idle constable within a precinct's reach (40 cells).
        std::size_t best = SIZE_MAX;
        int best_d = 41;
        for (std::size_t ci : cops) {
            const Entity& c = all[ci];
            // The 0x7496F0 gang-member gate — an officer on the
            // suspect gang's payroll needs suspicion + h >= f + 64.
            if (police_sighting_ignores(c, w)) continue;
            const int d = std::max(
                std::abs(static_cast<int>(c.fine_col) - w.fine_col),
                std::abs(static_cast<int>(c.fine_row) - w.fine_row));
            if (d < best_d) { best_d = d; best = ci; }
        }
        if (best == SIZE_MAX) continue;
        Order o;
        o.kind = OrderKind::ArrestEscort;
        o.flags = kOrderAutoIssued;
        o.target_id = w.id;
        o.target_index1 = static_cast<std::uint32_t>(t) + 1;
        orders_.clear(best);       // beat cop drops the patrol for the arrest
        orders_.assign(best, o);
        police_mark_pulled(best);  // shepherd them back on duty afterwards
        cops.erase(std::remove(cops.begin(), cops.end(), best), cops.end());
        ++dispatched;
        if (cops.empty()) break;
    }
}

// B6: the men a mid-week spawn appended, from index
// `first` on, get their movement agent (ensure_agent, as hire() and the
// crowd's walkers do) and their order slot (OrderSystem::extend). Retail
// constructs the one new object with its own empty goal stack and touches no
// other walker. The rebind these sites ran rebuilt every movement agent from
// scratch (MovementSystem::bind: all Stand, directed walks, the directors'
// `controlled` flags, holds and pins gone), reset every order executor's leg
// (OrderSystem::bind(preserve): each re-issued its walk) and put every
// civilian back Inside where he stood (CivilianDirector::bind). None of these
// spawns makes a tag-16 civilian (the weekly replenish registers its own).
void World::register_new_people(std::size_t first) {
    for (std::size_t i = first; i < entities_.size(); ++i)
        if (entities_.all()[i].kind == EntityKind::Person) movement_.ensure_agent(i);
    orders_.extend(entities_);
}

// Weekly population upkeep: civilian replenish to
// the Constants target (2000), judge/attorney top-ups to 12 each at civic
// cells, and resident staff guaranteed at the staffed business kinds
// (Accountants >=1 tag-26, Bank(Large) >=5 tag-26, Lawyers >=1 tag-27).
// The 25%/week idle-staff decay 0x660E60 is NOT N/A (it
// runs per recruiting site before the count) — it is unported because the
// recode has no entity-destroy path (a destroyed agent would read as a
// corpse); the tag-12 crowd recycler is.
// The keeper 0x6633F0 (0x65FA00 L672, after the finance cores);
// a spawn appends a person (registered alone).
int World::run_spy_keeper() {
    if (!grid_ || !rng_) return 0;
    const std::size_t first = entities_.size();
    const int n = spies_.keeper(entities_, gangs_, *grid_, *rng_, week_);
    if (n > 0) register_new_people(first);
    return n;
}

void World::run_weekly_population() {
    if (!grid_) return;
    (void)run_spy_keeper();
    movement_.set_grid(&*grid_);
    civilians_.set_grid(&*grid_);   // site_gate reads the grid
    // Constants targets (14 §1.1): civilians dword_902770, judges
    // dword_9028E4, attorneys dword_902764 — stock 2000/12/12.
    const int civ_target = data::constant_or(
        constants_, data::GameConstants::kCiviliansInCity, 2000);
    const int judge_target =
        data::constant_or(constants_, data::GameConstants::kJudges, 12);
    const int attorney_target =
        data::constant_or(constants_, data::GameConstants::kAttorneys, 12);
    (void)civilians_.weekly_replenish(entities_, movement_, *rng_, civ_target);
    // The replenish registered its civilians (agent + director slot);
    // the judges, attorneys and the supply's men from here on.
    const std::size_t first = entities_.size();

    // Judges (tag 21) / attorneys (tag 22) to target, at civic type-8 cells.
    int judges = 0, attorneys = 0;
    for (const Entity& e : entities_.all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag == 21) ++judges;
        if (e.raw_tag == 22) ++attorneys;
    }
    std::vector<std::uint32_t> civic;
    for (const Cell& c : grid_->cells())
        if (c.type == 8)
            civic.push_back((static_cast<std::uint32_t>(c.fine_row) << 16) |
                            c.fine_col);
    const auto spawn_at = [&](std::uint8_t tag, std::uint32_t packed) {
        Entity e;
        e.id = 0xFFD00000u + static_cast<std::uint32_t>(entities_.id_size());
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.source_section = 0xFE;
        e.gang = -1;
        e.fine_col = static_cast<std::uint16_t>(packed & 0xFFFF);
        e.fine_row = static_cast<std::uint16_t>(packed >> 16);
        e.sub_x = 48;
        e.sub_y = 48;
        e.sprite_row = tag == 29 ? 3 : 4;   // hood / suited appearance
        // A minted attorney rolls the prosecutor skill exactly like
        // the retail tag-22 randomize (0x4FBDC0 tail: rand-202 % 128 + 128
        // -> +0x70). Judges roll nothing (retail never writes their byte).
        if (tag == 22)
            e.stealth = static_cast<std::uint8_t>(128u + rng_->below(128));
        roll_minted_face(e);
        entities_.add(e);
    };
    if (!civic.empty()) {
        const auto civic_n = static_cast<std::uint32_t>(civic.size());
        while (judges < judge_target) {
            spawn_at(21, civic[rng_->below(civic_n)]);
            ++judges;
        }
        while (attorneys < attorney_target) {
            spawn_at(22, civic[rng_->below(civic_n)]);
            ++attorneys;
        }
    }

    (void)run_recruit_supply(/*rebind=*/false);
    if (entities_.size() > first) register_new_people(first);
}

// S26: the building a cell belongs to, as the site supply and the Recruit sweep key it: the
// cell's master, or, for a municipal building (no master word), its block's cells of the
// sub-kind (0x5C4A60's sibling rule). -1 off the grid.
long long World::supply_building_key(std::uint32_t col, std::uint32_t row) const {
    const Cell* cell = grid_ ? grid_->at(col, row) : nullptr;
    if (!cell) return -1;
    if (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF) {
        col = cell->master_col;
        row = cell->master_row;
    }
    if (cell->type == 8)
        return (1LL << 40) | (static_cast<long long>(grid_->cell_index_of(*cell) / 25) << 8) |
               static_cast<long long>(cell->civic_kind);
    return (static_cast<long long>(row) << 16) | static_cast<long long>(col);
}

// S26 (J9, 0x660E60's vt+0x08): a person destroyed outright. The recode has no destroy path
// (the store only grows and is positional), so the man becomes a tombstone: no longer a
// person (EntityKind::Unknown, which no query takes), not alive, off the map, faction-free,
// with no orders, on no list. He is not a corpse (no death mark, no Kill, no crime, no
// telegram) and kills no one's records. GOCS v66 carries the tombstones (World::destroyed_).
void World::destroy_person(std::size_t i) {
    auto& all = entities_.all_mutable();
    if (i >= all.size()) return;
    Entity& e = all[i];
    orders_.clear(i);
    movement_.reset_agent(i);   // His walk goes with him
    e.kind = EntityKind::Unknown;
    e.alive = false;
    e.gang = -1;
    e.fine_col = 0xFFFF;
    e.fine_row = 0xFFFF;
    const auto i1 = static_cast<std::uint32_t>(i + 1);
    reserve_list_.erase(std::remove(reserve_list_.begin(), reserve_list_.end(), i1),
                        reserve_list_.end());
    for (auto& l : recruit_lists_) l.erase(std::remove(l.begin(), l.end(), i1), l.end());
    destroyed_.push_back(i1);
}

// AMBIENT-DRIVERS (GOCS v96.3 / M2): retail's 0x53B0A0 makes each
// ambient car with no person; the recode's pre-v96 writers seeded one tag-12 driver per car
// (the old DrivingSystem::seed_ambient_drivers) in a block right after the garage cars. The
// save loader rebuilds that block for a pre-v96 file's positional records, then drops it.
std::size_t World::insert_legacy_driver_block(std::size_t at) {
    auto& ev = entities_.all_mutable();
    const std::size_t n = legacy_driver_cars_.size();
    if (n == 0 || at > ev.size()) return 0;
    std::vector<Entity> block;
    block.reserve(n);
    for (const std::uint32_t car : legacy_driver_cars_) {
        if (car >= at) return 0;   // the cars sit before the slot
        block.push_back(DrivingSystem::legacy_driver(car, ev[car]));
    }
    ev.insert(ev.begin() + static_cast<std::ptrdiff_t>(at), block.begin(), block.end());
    const auto un = static_cast<std::uint32_t>(n);
    for (ReporterPatrol::Walker& r : reporters_.walkers_mutable())
        if (r.entity_index >= at) r.entity_index += un;
    for (SpyPatrol::Spy& sp : spies_.spies_mutable())
        if (sp.entity_index >= at) sp.entity_index += un;
    for (std::uint32_t& i1 : reserve_list_)
        if (i1 > at) i1 += un;
    entities_.set_press_cohort(reporters_.walkers().empty() ? 0
                                                            : reporters_.walkers().front().entity_index,
                               reporters_.walkers().size());
    return n;
}

bool World::debug_seed_legacy_drivers() {
    if (!grid_) return false;
    const std::size_t at = legacy_driver_slot_;
    const std::size_t n = insert_legacy_driver_block(at);
    if (n == 0) return false;
    // finalize_load's binds over the grown store, then the old bind's pairing.
    rebuild_hood_list();
    movement_.bind(entities_);
    civilians_.bind(entities_, *grid_, movement_);
    traffic_.bind(entities_, *grid_);
    driving_.bind(entities_, *grid_);
    rebind_rail();
    orders_.bind(entities_);
    auto& all = entities_.all_mutable();
    for (std::size_t k = 0; k < n; ++k) {
        const std::uint32_t car = legacy_driver_cars_[k];
        Entity& d = all[at + k];
        d.aboard = true;
        d.vehicle_index1 = car + 1;
        all[car].driver_index1 = static_cast<std::uint32_t>(at + k + 1);
    }
    return true;
}

// S27: the city's hood list city+0x64. The L5 loader appends each section-5 L5 hood to it
// (0x45C670 @0x453AAC), in file order; the hood's death takes him off (0x6F22D0 L1864 / L3115,
// the dead arm that unlinks him from every list); the supply tops it up to 10 entries
// (0x661160 L225-L265: run_hood_top_up) with hoods it mints from the unused Hoods.xtx
// records, appended at the tail. A hire does not take a hood off the list (his +0x74 gates
// the wander instead). So the list is the live L5 hoods in record order, then the live minted
// ones in mint order: the scene's L5 records and hood_mints_ (GOCS v78) rebuild it.
void World::rebuild_hood_list() {
    hood_list_.clear();
    const auto& all = entities_.all();
    for (const goc::data::MobileRecord& m : free_men_records_) {
        if (m.city_reserve || m.tag != 29) continue;   // L6 is the reserve city+0x124
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.id != m.id || e.source_section != kFreeMenSource) continue;
            if (e.kind == EntityKind::Person && e.alive)
                hood_list_.push_back(static_cast<std::uint32_t>(i + 1));
            break;
        }
    }
    for (const std::uint32_t i1 : hood_mints_)
        if (i1 > 0 && i1 <= all.size() && all[i1 - 1].kind == EntityKind::Person &&
            all[i1 - 1].alive &&
            std::find(hood_list_.begin(), hood_list_.end(), i1) == hood_list_.end())
            hood_list_.push_back(i1);
}

// (.3): the head of the supply 0x661160, L225-L265 (disasm
// @0x66118B-@0x6611F0), as read:
// - v212 = 10 - city+0x70 (the list's count); for each missing entry one draw rand(0) % N
//   (N = city+0x25E0, the 40 Hoods.xtx records), then from that record on, modulo N, the first
//   whose 0x6A24C0 (thunk 0x4067F3; record i at city+0x25E4 + 22 * i) returns a hood, i.e. the
//   first with its used byte +0x00 clear. A full table mints nothing for that entry.
// - The hood is appended to city+0x64 unless he is on it already (L266-L300). No other list
//   takes him (C18c: never on a gang or hire list, never on the reserve city+0x124).
// - 0x6A24C0: a new 0xCC hood (0x6F1AC0), its vt+0xC (0x6F1BE0 -> 0x460640 -> 0x5D1FB0, which
//   picks his home with 0x606FF0(9), his position with 0x606DC0, and sets him down there,
//   vt+4: placed inside a building, as C18c saw at (143,27) and (72,71)); then from the record
//   the gender +0x28 bit 0 (rec+0x15), Intelligence +0x80 (rec+1), the ten skills +0xAC..+0xB5
//   (rec+2..+11, the engine's skill order: @0x6A253E stores after the increment), the ethnic
//   group (rec+0xC), forename / surname +0x3C / +0x3D (rec+0xD / +0xE), the nickname +0x70
//   (rec+0xF) and the face +0x24 (rec+0x10..+0x14); hostility and fear 128 toward gangs 0-3
//   (vt+0x68, 0x405E7F); the record's used byte := 1; +0x9C := 0x80; +0x84 |= 0x400000.
// - The death unlink (0x6F22D0's dead arm) runs in retail as the hood dies; the recode takes
//   the dead and destroyed off here, ahead of the count (nothing else reads the list's dead).
// CHOICE (the supply's precedent, run_recruit_supply): of 0x6F1BE0's draws only the two
// placement picks are made; its gender, name, nickname, appearance, Character Generation and
// attitude rolls, all overwritten from the record, and the +0x60 rank roll are not drawn.
// +0x84's 0x400000 bit has no recode field. With no Hoods table wired (fixtures) nothing is
// minted and nothing is drawn.
int World::run_hood_top_up() {
    if (!grid_ || !rng_ || !hoods_table_ || hoods_table_->size() == 0) return 0;
    auto& all = entities_.all_mutable();
    const auto live = [&](std::uint32_t i1) {
        return i1 > 0 && i1 <= all.size() && all[i1 - 1].kind == EntityKind::Person &&
               all[i1 - 1].alive;
    };
    hood_list_.erase(std::remove_if(hood_list_.begin(), hood_list_.end(),
                                    [&](std::uint32_t i1) { return !live(i1); }),
                     hood_list_.end());
    hood_mints_.erase(std::remove_if(hood_mints_.begin(), hood_mints_.end(),
                                     [&](std::uint32_t i1) { return !live(i1); }),
                      hood_mints_.end());
    const int missing = 10 - static_cast<int>(hood_list_.size());
    const std::size_t n = std::min(hoods_table_->size(), hoods_used_.size());
    if (missing <= 0 || n == 0) return 0;
    movement_.set_grid(&*grid_);
    civilians_.set_grid(&*grid_);
    int minted = 0;
    for (int m = 0; m < missing; ++m) {
        const std::size_t r = rng_->next_u32() % hoods_table_->size();
        std::size_t pick = n;
        for (std::size_t b = 0; b < hoods_table_->size(); ++b) {
            const std::size_t idx = (r + b) % hoods_table_->size();
            if (idx < n && hoods_used_[idx] == 0) {
                pick = idx;
                break;
            }
        }
        if (pick == n) continue;
        const data::HoodRecord& rec = hoods_table_->record(pick);
        Entity e;
        e.id = 0xFFD00000u + static_cast<std::uint32_t>(entities_.id_size());
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.type_index = 29;
        e.source_section = 0xFE;
        e.gang = -1;
        e.sprite_row = 3;
        e.sub_x = 48;
        e.sub_y = 48;
        int hc = 0, hr = 0;
        if (civilians_.pick_home(movement_, *rng_, 9, hc, hr)) {   // 0x606FF0(9)
            e.home_col = static_cast<std::uint8_t>(hc);
            e.home_row = static_cast<std::uint8_t>(hr);
            e.has_home = true;
            e.fine_col = static_cast<std::uint16_t>(hc);
            e.fine_row = static_cast<std::uint16_t>(hr);
        }
        int pc = 0, pr = 0;
        if (civilians_.pick_redistribute(movement_, *rng_, pc, pr)) {   // 0x606DC0, vt+4
            e.fine_col = static_cast<std::uint16_t>(pc);
            e.fine_row = static_cast<std::uint16_t>(pr);
        }
        e.gender = rec.gender ? 2 : 1;
        e.intelligence = rec.intelligence;
        e.organisation = rec.skills[data::HoodsTable::kOrganisation];
        e.business = rec.skills[data::HoodsTable::kBusiness];
        e.firearms = rec.skills[data::HoodsTable::kFirearms];
        e.intimidation = rec.skills[data::HoodsTable::kIntimidation];
        e.stealth = rec.skills[data::HoodsTable::kStealth];
        static constexpr std::size_t kAux[5] = {5, 3, 8, 6, 4};   // Arson Fists Driving Expl Knives
        for (std::size_t k = 0; k < 5; ++k) e.skills_aux[k] = rec.skills[kAux[k]];
        e.ethnic = rec.ethnic;
        e.first_name = rec.first_idx;
        e.second_name = rec.second_idx;
        e.nick_name = rec.nick_idx;
        e.face_bits = (rec.head & 0x3Fu) | ((rec.hair & 3u) << 6) | ((rec.eyes & 7u) << 8) |
                      ((rec.nose & 1u) << 11) | ((rec.mouth & 7u) << 12);
        e.attitude_hostility.fill(128);
        e.attitude_fear.fill(128);
        e.loyalty = 0x80;
        entities_.add(e);
        hoods_used_[pick] = 1;
        const auto i1 = static_cast<std::uint32_t>(entities_.size());
        if (std::find(hood_list_.begin(), hood_list_.end(), i1) == hood_list_.end()) {
            hood_list_.push_back(i1);
            hood_mints_.push_back(i1);
        }
        sim_log("hood top-up: record %zu minted as idx1 %u at (%u,%u)", pick, i1,
                static_cast<unsigned>(e.fine_col), static_cast<unsigned>(e.fine_row));
        ++minted;
    }
    return minted;
}

// S27: the end of the hood Update 0x6F22D0 (L4068-L4093), reached when the
// hood's order +0x54 holds no current goal (0x4033EB -> 0x563190 = +0x54 -> +8 is null):
// - a hood in a removed / held state (+0x24 & 0x38000000) runs 0x406262 (0x5DB7A0);
// - a hood with an employer +0x74, a lieutenant +0xBC or a +0xC0 stops (0x40124E(1, 0)) and
//   restarts his animation (vt+0x80);
// - otherwise, a hood on city+0x64 calls vt+0x84, the person's errand 0x5D25A0 (off_781878
//   +0x84 = thunk 0x4044F3), and every hood then runs the move step 0x405795 (0x460AE0).
// So only the L5 hoods walk while they are free; the L6 hoods (city+0x124) stand on their
// sites. A walk in flight is the goal (the switch on its kind runs the move step). The
// recode's man with no current walk is the hood with no goal; a hood with an order of his
// own yields to it. Reduction: the recode runs the errands after the civilians and the spies
// on the heavy phase, in list order, where retail runs each hood in the entity walk.
void World::run_hood_wander() {
    if (!grid_ || !rng_ || hood_list_.empty()) return;
    auto& all = entities_.all_mutable();
    for (const std::uint32_t i1 : hood_list_) {
        const std::size_t i = i1 - 1;
        if (i >= all.size()) continue;
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map()) continue;   // off the list
        if (e.arrested || e.custody || e.aboard) continue;   // +0x24 & 0x38000000: 0x406262
        if (e.gang >= 0) continue;                          // +0x74 / +0xBC / +0xC0
        if (const OrderQueue* q = orders_.queue(i); q && q->has_current()) continue;
        if (movement_.goto_active(i) || movement_.pinned(i)) continue;   // a goal in hand
        (void)civilians_.person_errand(e, i, movement_, *rng_);          // vt+0x84 0x5D25A0
    }
}

// S25: the site supply 0x661160 on its own (the weekly turn 0x65FA00 @0x660600 and the city
// build 0x654C50 L1351 both call it).
int World::run_recruit_supply(bool rebind) {
    if (!grid_ || !rng_) return 0;
    (void)run_hood_top_up();   // L225-L265 run first
    movement_.set_grid(&*grid_);
    civilians_.set_grid(&*grid_);   // site_gate reads the grid
    int spawned = 0;
    const std::size_t first = entities_.size();
    const auto spawn_at = [&](std::uint8_t tag, std::uint32_t packed) {
        Entity e;
        e.id = 0xFFD00000u + static_cast<std::uint32_t>(entities_.id_size());
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.source_section = 0xFE;
        e.gang = -1;
        e.fine_col = static_cast<std::uint16_t>(packed & 0xFFFF);
        e.fine_row = static_cast<std::uint16_t>(packed >> 16);
        e.sub_x = 48;
        e.sub_y = 48;
        e.sprite_row = tag == 29 ? 3 : 4;   // hood / suited appearance
        // A minted attorney rolls the prosecutor skill exactly like
        // the retail tag-22 randomize (0x4FBDC0 tail: rand-202 % 128 + 128
        // -> +0x70). Judges roll nothing (retail never writes their byte).
        if (tag == 22)
            e.stealth = static_cast<std::uint8_t>(128u + rng_->below(128));
        roll_minted_face(e);
        entities_.add(e);
        ++spawned;
    };

    // The recruitment-site supply (Map_weeklyVisitorSpawner 0x661160) —
    // Every anchor cell (0x5C4610 normalizes a
    // footprint to its master and a municipal building to its sub-kind
    // anchor) of a recruiting kind keeps its quota of FREE agents (gang
    // code 15, tags 26/27/29 counted together — 0x660E60) on the site:
    // business kind 0 -> 1 accountant (0x110 object), 67 -> 5 accountants,
    // 70 -> 1 lawyer (0x128), 57/91 -> 2 hoods (0xCC), 124 -> 5 hoods; the
    // municipal arm keys the type-8 sub-kind (0x6FD860 = +0x44): 1
    // Courthouse -> 5 lawyers, 2 Employment Exchange -> 5 hoods. A short
    // site first RELOCATES a free agent of that class standing off every
    // recruiting site, then mints one. The old pass staffed only the three
    // accountant/lawyer kinds and minted unconditionally.
    // (0x661160 L392-451, L1348-1363): the walk is fine-column
    // major (x outer, y inner), each cell normalized to its anchor; only
    // GetType 3 (`cmp al, 3` @0x66155D) and 8 (@0x6627AC) sites are staffed
    // — type 9 never was. Per site, in retail order:
    //  1. the attitude seed: an OCCUPIED site (vt+0xA8) copies its
    //     occupier's hostility[k] into BOTH seed rows (0x403468 is called
    //     twice with the same k @0x66157A/0x661588 — the fear row is the
    //     hostility, as read); an unoccupied one rolls per gang k
    //     hostility = rand(0x18F) % HOOD_HOSTILITY_RANGE + base, then fear =
    //     rand(0x190) % HOOD_FEAR_RANGE + base;
    //  2. the road-exit gate 0x609CF0 (CivilianDirector::site_gate, one
    //     draw) — a site with no door onto pavement is not staffed;
    //  3. each MINTED agent jitters the seed per gang k: hostility +=
    //     (rand & 0xF) - 8, then fear += (rand & 0xF) - 8 (byte stores),
    //     and takes the site as his home +0x3E/+0x3F (L485-497).
    // Reductions: the occupier pair is the cell's occ_hostility bytes (the
    // recode keeps the tag-15 occupier's attitude cell-hosted); the J9
    // idle decay 0x660E60 (25%/week destroy of reserve agents) and the
    // city +0x124 reserve reuse are not ported (no entity-destroy path);
    // the hood list +0x64's top-up (L225-L265) runs first (run_hood_top_up).
    struct StaffRule { bool civic; std::uint8_t key, tag, keep; };
    static const StaffRule kRules[] = {
        {false, 0, 26, 1},  {false, 67, 26, 5}, {false, 70, 27, 1},
        {false, 57, 29, 2}, {false, 91, 29, 2}, {false, 124, 29, 5},
        {true, 1, 27, 5},   {true, 2, 29, 5}};
    const auto site_rule = [&](const Cell& c) -> const StaffRule* {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return nullptr;
        if (c.type == 3) {
            for (const StaffRule& r : kRules)
                if (!r.civic && c.biz_kind == r.key) return &r;
        } else if (c.type == 8) {
            // S26: one anchor per municipal building, the cell 0x408AEE (0x5C4610)
            // maps to itself (0x661160 L392-L451: the walk staffs a cell only on
            // that identity). Case 8 is 0x5C4A60 (thunk 0x403DCD): the least x,
            // then y, of the block's inner cells of the sub-kind that pass the door
            // test 0x60A510, else the first such cell, x outer - police_anchor_cell,
            // as task 30's site test reads it (729cb5a4). The W20-4 sibling rule
            // (the block's first cell of the sub-kind) put Scene1's Exchange at
            // (111,106), one cell off C11's (111,107).
            if (!police_anchor_cell(c)) return nullptr;
            for (const StaffRule& r : kRules)
                if (r.civic && c.civic_kind == r.key) return &r;
        }
        return nullptr;
    };
    int relocated = 0;
    int destroyed = 0;   // S26: J9, 0x660E60
    const int host_range = std::max<std::int32_t>(
        1, data::constant_or(constants_, data::GameConstants::kHoodHostilityRange,
                             256));
    const int host_base = data::constant_or(
        constants_, data::GameConstants::kHoodHostilityBase, 0);
    const int fear_range = std::max<std::int32_t>(
        1, data::constant_or(constants_, data::GameConstants::kHoodFearRange, 128));
    const int fear_base =
        data::constant_or(constants_, data::GameConstants::kHoodFearBase, 0);
    const std::uint32_t fw = grid_->fine_width(), fh = grid_->fine_height();
    for (std::uint32_t fx = 0; fx < fw; ++fx)
    for (std::uint32_t fy = 0; fy < fh; ++fy) {
        const Cell* cp = grid_->at(fx, fy);
        if (!cp) continue;
        const Cell& c = *cp;
        const StaffRule* r = site_rule(c);
        if (!r) continue;
        // 1. the attitude seed.
        std::uint8_t seed_h[4], seed_f[4];
        for (std::size_t k = 0; k < 4; ++k) {
            if (c.occupied) {
                seed_h[k] = seed_f[k] = c.occ_hostility[k];
            } else {
                seed_h[k] = static_cast<std::uint8_t>(
                    static_cast<int>(rng_->next_u32() %
                                     static_cast<std::uint32_t>(host_range)) +
                    host_base);
                seed_f[k] = static_cast<std::uint8_t>(
                    static_cast<int>(rng_->next_u32() %
                                     static_cast<std::uint32_t>(fear_range)) +
                    fear_base);
            }
        }
        // 2. the 0x609CF0 road-exit gate.
        if (!civilians_.site_gate(c.fine_col, c.fine_row, movement_, rng_.get()))
            continue;
        // S26: 0x660E60 (thunk 0x406104) on the site's building, after the gate. It
        // walks the building's occupant chain (0x4053F8 / 0x407B5D) three times:
        //  1. each tag-26 / 27 / 29 man with faction bits 15 who is on the reserve
        //     city+0x124 draws rand & 3, and on 0 is marked (+0x24 0x8000000);
        //  2. each marked man leaves the reserve and is destroyed (vt+0x08);
        //  3. the tag-26 / 27 / 29 men with bits 15 left in the chain are the site's count.
        // The recode counted only the free men standing on the site's own cell and
        // destroyed none (no entity-destroy path). Faction 15 is the recode's free man on no
        // gang's +0x27C (a listed man carries the recruiter's bits, 0x4CF0A0 L862).
        // CHOICE: the chain's order is the store's; the building is the cell's master, or,
        // for a municipal building, its block's cells of the sub-kind (0x5C4A60's sibling
        // rule), as the Recruit sweep keys it.
        const long long site_b = supply_building_key(c.fine_col, c.fine_row);
        std::vector<std::size_t> chain;
        {
            const auto& all = entities_.all();
            for (std::size_t i = 0; i < all.size(); ++i) {
                const Entity& e = all[i];
                if (e.kind != EntityKind::Person || !e.alive || !e.on_map()) continue;
                if (supply_building_key(e.fine_col, e.fine_row) == site_b) chain.push_back(i);
            }
        }
        const auto faction15 = [&](std::size_t i) {
            const Entity& e = entities_.all()[i];
            if (e.gang >= 0 || !(e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29))
                return false;
            const auto i1 = static_cast<std::uint32_t>(i + 1);
            for (const auto& l : recruit_lists_)
                if (std::find(l.begin(), l.end(), i1) != l.end()) return false;
            return true;
        };
        std::vector<std::size_t> marked;
        for (const std::size_t i : chain) {
            if (!faction15(i)) continue;
            const auto i1 = static_cast<std::uint32_t>(i + 1);
            if (std::find(reserve_list_.begin(), reserve_list_.end(), i1) == reserve_list_.end())
                continue;
            if ((rng_->next_u32() & 3u) == 0) marked.push_back(i);
        }
        for (const std::size_t i : marked) {
            destroy_person(i);
            ++destroyed;
        }
        int have = 0;
        for (const std::size_t i : chain)
            if (entities_.all()[i].alive && faction15(i)) ++have;
        const std::uint32_t packed =
            (static_cast<std::uint32_t>(c.fine_row) << 16) | c.fine_col;
        while (have < r->keep) {
            // S26: each arm walks only the reserve city+0x124 (this[73]), in list order,
            // for one man it may move (0x661160 L500, L556-L584, L840, L892, L1103-L1132,
            // L1411, L1501):
            //  - the type-3 hood sites (kinds 57 / 91 / 124): a tag 29 whose HOME cell
            //    (+0x3E / +0x3F) is no hood site - a type 3 of a kind outside 57 / 91 /
            //    124, or anything but a type 8 of sub-kind 2 (0x6FD860). His own cell is
            //    not read;
            //  - every other arm (accountants kind 0 / 67, lawyers kind 70 and the
            //    Courthouse, the Exchange's hoods): a man of the arm's tag whose faction
            //    bits are not 15 (the recode's gang >= 0).
            // All of them need +0x84 bit 0x80 clear (not modelled: read as clear, CHOICE).
            // A moved man takes faction 15, the site's cell and the site as his home, and
            // stays on the list. With none, the arm mints a man and appends him (0x40829C
            // -> 0x434960). The recode moved any free man of the tag standing off every
            // site, L5's hoods (city+0x64, never on the reserve) among them.
            const bool home_rule = !r->civic && r->tag == 29;
            const auto hood_site = [&](const Cell* h) {
                if (!h) return true;   // no cell: v52 stays 0, not moved
                if (h->type == 3)
                    return h->biz_kind == 57 || h->biz_kind == 91 || h->biz_kind == 124;
                return h->type == 8 && h->civic_kind == 2;
            };
            Entity* mover = nullptr;
            std::size_t mover_i = 0;
            {
                auto& all = entities_.all_mutable();
                for (const std::uint32_t i1 : reserve_list_) {
                    if (i1 == 0 || i1 > all.size()) continue;
                    Entity& e = all[i1 - 1];
                    if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != r->tag) continue;
                    if (home_rule) {
                        if (hood_site(grid_->at(e.home_col, e.home_row))) continue;
                    } else if (e.gang < 0) {
                        continue;
                    }
                    mover = &e;
                    mover_i = i1 - 1;
                    break;
                }
            }
            if (mover) {
                // faction := 15. 0x661160 writes the faction bits itself and
                // does not call 0x6D87A0 (not among the 0x40819D callers): no toll.
                if (mover->gang >= 0) release_gang_member(mover_i, false);
                mover->gang = -1;
                mover->fine_col = c.fine_col;
                mover->fine_row = c.fine_row;
                mover->home_col = static_cast<std::uint8_t>(c.fine_col);
                mover->home_row = static_cast<std::uint8_t>(c.fine_row);
                mover->has_home = true;
                movement_.reset_agent(mover_i);   // Set down on the site
                ++relocated;
            } else {
                spawn_at(r->tag, packed);
                reserve_list_.push_back(static_cast<std::uint32_t>(entities_.size()));   // 0x40829C
                Entity& e = entities_.all_mutable().back();
                // The hood's own init runs before the jitter (0x661160 L635-L642,
                // L1184-L1191, L1476-L1483): new(0xCC), the ctor 0x6F1AC0 (+0xB8 |= 2),
                // then vt+0x0C, which for the hood class (vtable 0x781878) is 0x6F1BE0
                // -> 0x4F2730(this, -1). That fill draws the Character Generation row
                // (rand 0x185 % total weight), +0x80 = intMin + rand(0x186) % intRange,
                // then the ten skills +0xAC + i = min[i] + rand(0x187) % range[i], i =
                // 0..9 in file order. He kept the Entity's 128 on all ten, twice the
                // file's ceiling of 63: taken on by a Recruit order's poach pass he
                // entered an HQ with E = 125 - (128 - 32) = 29 and +0xB3 at 128, cut
                // down seven men a visit and struck the leader. The
                // accountant (0x110 object, vt+0x0C = 0x4BEF00) and the lawyer (0x128,
                // 0x75C850) take no such roll. Named columns as ai_recruit has them.
                // Not modelled here and so not drawn: 0x6F1BE0's gender roll 0x460640
                // and appearance 0x666CC0 before the fill; after it rand(0x184) % 3 for
                // +0x60 and four hostility / fear pairs (rand 0x18F / 0x190), which the
                // jitter below overwrites.
                // CHOICE: with no table wired (fixtures; retail always has the file)
                // the skills stay as they were and nothing is drawn, so no table-less
                // fixture's random stream moves.
                if (r->tag == 29) {
                    e.order_ended = true;
                    if (chargen_table_ && chargen_table_->size() > 0) {
                        const data::CharGenRecord& rec = chargen_table_->record(
                            chargen_table_->pick_archetype(rng_->next_u32()));
                        const auto draw = [&](int mn, int rg) {
                            const int v = mn + static_cast<int>(rng_->below(
                                                   static_cast<std::uint32_t>(std::max(1, rg))));
                            return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
                        };
                        e.intelligence = draw(rec.int_min, rec.int_range);
                        std::array<std::uint8_t, 10> col{};
                        for (std::size_t i = 0; i < col.size(); ++i)
                            col[i] = draw(rec.skill_min[i], rec.skill_range[i]);
                        e.organisation = col[data::CharGenTable::kOrganisation];
                        e.business = col[data::CharGenTable::kBusiness];
                        e.firearms = col[data::CharGenTable::kFirearms];
                        e.intimidation = col[data::CharGenTable::kIntimidation];
                        e.stealth = col[data::CharGenTable::kStealth];
                        static constexpr std::size_t kAux[5] = {5, 3, 8, 6, 4};
                        for (std::size_t k = 0; k < 5; ++k) e.skills_aux[k] = col[kAux[k]];
                    }
                }
                // 3. the minted agent's attitude jitter + home.
                for (std::size_t k = 0; k < 4; ++k) {
                    e.attitude_hostility[k] = static_cast<std::uint8_t>(
                        seed_h[k] + static_cast<int>(rng_->next_u32() & 0xFu) - 8);
                    e.attitude_fear[k] = static_cast<std::uint8_t>(
                        seed_f[k] + static_cast<int>(rng_->next_u32() & 0xFu) - 8);
                }
                e.home_col = static_cast<std::uint8_t>(c.fine_col);
                e.home_row = static_cast<std::uint8_t>(c.fine_row);
                e.has_home = true;
            }
            ++have;
        }
    }
    // A moved man's walk was reset where he was moved, a destroyed one's
    // in destroy_person; the minted men are registered alone (the weekly caller,
    // rebind false, registers them with its own spawns).
    if (rebind && spawned > 0) register_new_people(first);
    return spawned + relocated + destroyed;
}

// (The weekly till remit lives in weekly_finance_pass — gang_finance.cpp.)

// Stock premises live at the gang HQ cells (kind-30 hosts): claim each baked
// premises for the gang whose HQ sits nearest (the 4 stock Offices are exactly
// the 4 HQs; ownedPerGang {1,1,1,1} in section 1 confirms one each). The
// premises' tile record (+0x56) points at the LEGAL front/HQ business master —
// seed that cell's RUN binding too (vtbl+0xA8 = the
// GangCommand runner; §5.2: gang-run cells post their profit to the gang).
void World::seed_premises_owners() {
    if (!grid_) return;
    for (Cell& c : grid_->cells_mutable()) {
        if (!c.premises || c.premises->ill_type == 15) continue;
        if (c.premises->owner_gang < 0) {
            int best = -1, best_d = 1 << 30;
            for (std::size_t g = 0; g < gangs_.size(); ++g) {
                if (gangs_[g].hq_col < 0) continue;
                const int dc = c.fine_col - gangs_[g].hq_col;
                const int dr = c.fine_row - gangs_[g].hq_row;
                const int d = std::max(dc < 0 ? -dc : dc, dr < 0 ? -dr : dr);
                if (d < best_d) { best_d = d; best = static_cast<int>(g); }
            }
            // HQ Offices sit on/adjacent to the HQ tile; further keeps -1.
            if (best >= 0 && best_d <= 3)
                c.premises->owner_gang = static_cast<std::int8_t>(best);
        }
        if (c.premises->owner_gang < 0) continue;
        // Bind the legal HQ business (the tile-record target's master cell).
        const std::uint16_t tc = c.premises->tile_col, tr = c.premises->tile_row;
        if (tc == 0xFFFF || tr == 0xFFFF) continue;
        Cell* front = grid_->at_mutable(tc, tr);
        if (front && (front->master_col != 0xFFFF || front->master_row != 0xFFFF))
            front = grid_->at_mutable(front->master_col, front->master_row);
        if (front && front->is_business() && front->runner_gang < 0)
            front->runner_gang = c.premises->owner_gang;
    }
    // Prominence/suspicion (+0x44) is AUTHORED on scenario premises (the
    // deser field the section-2 walk now parses) and computed
    // at runtime installs (install_premises = 0x6EC950). Retail never
    // re-bases the authored byte at load, so the old ==0 backfill here
    // would have clobbered the covert-0 HQs (Scene1 O'Malley) with a
    // cover-x-crime value; the raid-target picker keeps its own ==0
    // compute fallback for pre-v7 GOCS saves. (PREMISES-WEEKLY-RESTAMP, lane
    // O5: the first rollover's premises weekly 0x6ED000 re-bases it through
    // 0x6EC950 - restamp_premises - so the authored byte lasts one week.)
}

// ---- knownness: load-time seeds (Round-3 §5 initial state) ----
// W7 know-all ctors: the public-building classes (vt off_781A10 + the
// 0x6FD7F0 family) construct with all four bits set — recode: the civic
// types 6/7/8 (warehouse compounds / charities / municipal, incl. the
// police stations that live as type-8 sub-kinds). W6 install replay:
// scenario/save population runs through the same occupier installs, so
// each gang's own rackets (type-30 markers, + the block-centre cell),
// runners (28/31 arm) and premises hosts are known to their gang from
// week 0 with no separate seeding writer. Everything else starts 0.
// SEED-KNOWN-CENTRE: a scenario's cells bring their known bits with them. Every
// type 1..10 cell deserializer opens with 0x5241B0 (vt thunk 0x407E64; the warehouse 0x52C450,
// charity 0x55E810 and municipal 0x6FD790 ones too), which writes the pack's byte 0 low nibble
// over +0x28 & 0xF, so a ctor's know-all bits do not survive the load; the occupier +0x2C and
// the racket +0x30 come in by id (0x524500), with no install 0x525710 (whose class-30 arm
// @0x5260EA reveals the block centre) and no racket setter 0x526570. So the week-0 state is
// the authored nibble (CityGrid::from_section2), and the seeds below are for a city with no
// pack: the generated one (no section 12, extras_ reset by load_generated). Census (Scene1):
// the nibble carries every racket's own bit (434 / 434) and its block centre's on 4 of 430;
// the type-8 civic masters 0xF, the warehouses (type 6) and the soup kitchens / churches 0.
void World::seed_knownness() {
    if (!grid_) return;
    const bool authored = extras_.cell_links.ok;
    for (Cell& c : grid_->cells_mutable()) {
        if (authored) break;   // the pack's nibble stands
        if (c.type == 6 || c.type == 7 || c.type == 8) {
            c.known_mask = 0xF;
            continue;
        }
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 && c.racket_gang <= 3) {
            c.known_mask |= static_cast<std::uint8_t>(
                1u << static_cast<unsigned>(c.racket_gang));
            // Marker install arm @005260EA: the block-centre cell too.
            reveal_cell_to_gang(*grid_, (c.fine_col / 5u) * 5u + 2u,
                                (c.fine_row / 5u) * 5u + 2u, c.racket_gang);
        }
        if (c.runner_gang >= 0 && c.runner_gang <= 3)
            c.known_mask |= static_cast<std::uint8_t>(
                1u << static_cast<unsigned>(c.runner_gang));
        if (c.premises && c.premises->owner_gang >= 0 &&
            c.premises->owner_gang <= 3)
            c.known_mask |= static_cast<std::uint8_t>(
                1u << static_cast<unsigned>(c.premises->owner_gang));
    }
    // Writer 1 (the W1/W2/W3/W6 identity rider, replayed over
    // the seeded cells): a revealed building's installed occupier is
    // identity-known to every gang that knows the building — retail marks
    // occupier types 28/30 inside the reveal (the recode's occupier
    // binding is the tag-28 runner person). Own-gang knowledge is implied
    // by identity_known_to and never STORED (keeps the v20 sparse list
    // cross-gang only).
    // SEED-KNOWN-RIDER: a scenario installs no occupier at load (0x524500 binds
    // by id), so no reveal's rider runs either: its people bring their +0x84 bits 8..11
    // (apply_person_bytes). The replay below is the generated city's.
    if (!authored) {
        auto& all = entities_.all_mutable();
        for (const Cell& c : grid_->cells()) {
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (c.known_mask == 0 || c.runner_entity == 0) continue;
            const std::size_t ri =
                static_cast<std::size_t>(c.runner_entity - 1);
            if (ri >= all.size()) continue;
            Entity& r = all[ri];
            if (r.kind != EntityKind::Person) continue;
            std::uint8_t bits = static_cast<std::uint8_t>(c.known_mask & 0xF);
            if (r.gang >= 0 && r.gang <= 3)
                bits &= static_cast<std::uint8_t>(
                    ~(1u << static_cast<unsigned>(r.gang)));
            r.identity_known_mask |= bits;
        }
    }
}

// ---- knownness: the weekly writers (W4 + W5) --------------------------
void World::run_weekly_knowledge() {
    if (!grid_) return;
    // W4 — interrogation of captured rivals (Interrogation_RevealVictimGangAssets
    // 0x4A7A10, record list walked WEEKLY by the gang tick 0x6CFB30). The
    // recode's capture surface is the kidnap escort-controller: a rival
    // gang member still HELD at the rollover doubles as the interrogation
    // session. Success gate ports the 0x4A7A80 shape onto the modelled
    // stats — max captor-gang interrogator skill vs the victim's loyalty
    // quarter (the retail gang-rep terms 0x408D64 have no recode analogue;
    // the skill byte is Intimidation +0xB2, the loyalty byte +0x9C). One
    // success dumps the victim gang's WHOLE tracked asset list (types
    // 1..10 cells: rackets, run businesses, premises hosts) to the captor.
    {
        // Every record ticks and is evaluated each week, the human
        // gang's too (0x6CFB30 L698-699 walks the list with no split, 0x4A79C0 then
        // 0x4A7A10). The player's four actions apply at once (set_prisoner_action);
        // a closed record stays on the Prisoners card until this pass drops it
        // (retail's remover was not traced; the recode needs its custody gone).
        auto& abs = orders_.abductions_mutable();
        auto& mut = entities_.all_mutable();
        for (std::size_t ai = 0; ai < abs.size();) {
            Abduction& ab = abs[ai];
            if (ab.status != 0) {
                abs.erase(abs.begin() + static_cast<std::ptrdiff_t>(ai));
                continue;
            }
            if (ab.captor_index1 == 0 || ab.captive_index1 == 0 ||
                ab.captor_index1 > mut.size() ||
                ab.captive_index1 > mut.size()) {
                ++ai;
                continue;
            }
            const Entity& captor = mut[ab.captor_index1 - 1];
            Entity& captive = mut[ab.captive_index1 - 1];
            if (!captor.alive || !captive.alive) { ++ai; continue; }
            const int bg = captor.gang, vg = captive.gang;
            // The captor has left his gang (sacked, deserted). He is
            // alive and on the map, so the order system's tick sweep keeps the
            // record, and neither this pass nor the player's actions
            // (set_prisoner_action tests the captor's gang) could ever end it.
            // CHOICE: retail's record is the gang's (+0x17C) and would stay; the
            // recode's custody rides the captor, and ends as it does
            // when he dies: the captive goes free, the record closes (state 1).
            if (bg < 0 || bg > 3) {
                captive.arrested = false;
                captive.escort_officer = 0;
                movement_.set_controlled(ab.captive_index1 - 1, false);
                ab.status = 1;
                ++ai;
                continue;
            }
            if (vg < 0 || vg > 3 || bg == vg) {
                ++ai;
                continue;
            }
            // The prisoner record's weekly tick (0x4A79C0, walked by
            // the gang finance core 0x6CFB30 over the gang+0x17C list):
            // while the record's week count (+0x50) is still < 4 the
            // captive's gang books +16 toward the captor's gang (+0x54)
            // through 0x40524A, then the count steps. Only REGISTERED
            // custody carries a record, and the kidnap exec registers one
            // for tags 26/27 and 28/31 alone (0x4D45B0 @0x4D578C/@0x4D5A1D —
            // hoods and civilians get none). CLASS30-READERS: nor the boss, class 30,
            // a default case of the table @0x4D5785 (the recode's raw_tag 31).
            if (ab.held && ab.weeks_held < 4 &&
                (captive.raw_tag == 26 || captive.raw_tag == 27 ||
                 captive.raw_tag == 28 || captive.raw_tag == 31) &&
                !is_gang_command(captive, ab.captive_index1, &gang_boss_index1_))
                gang_hostility_direct(gangs_, vg, bg, 16, "member held prisoner");
            ++ab.weeks_held;
            if (ab.progress > 0) --ab.progress;   // 0x4A79C0
            prisoner_evaluate(ab, bg, vg);
            ++ai;
        }
    }
    // W5 — the weekly newspaper (0x596640): for each gang, reveal this
    // week's newsworthy venues — the event-book categories 13/14 are the
    // construction/completion story feed, whose recode equivalent is the
    // active works machine (develops open with state 4, repairs/burn
    // damage 1..3; the pass runs before the weekly works countdown so
    // completing sites are still in). Suppression: an 11x11 block
    // neighbourhood around every RIVAL presence (units 28/29/31 of another
    // gang, or a rival racket/runner/premises marker) blanks the story for
    // that gang — the paper "won't name businesses deep in mob territory".
    {
        const std::uint32_t bw = grid_->width(), bh = grid_->height();
        const std::size_t plane = static_cast<std::size_t>(bw) * bh;
        std::vector<std::uint8_t> suppress(plane);
        const auto mark_rival_at = [&](std::vector<std::uint8_t>& sup,
                                       std::uint32_t fc, std::uint32_t fr) {
            const int bc = static_cast<int>(fc / 5u);
            const int br = static_cast<int>(fr / 5u);
            for (int y = br - 5; y <= br + 5; ++y) {
                if (y < 0 || y >= static_cast<int>(bh)) continue;
                for (int x = bc - 5; x <= bc + 5; ++x) {
                    if (x < 0 || x >= static_cast<int>(bw)) continue;
                    sup[static_cast<std::size_t>(y) * bw + x] = 1;
                }
            }
        };
        for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
            if (!gangs_[g].active) continue;
            std::fill(suppress.begin(), suppress.end(), std::uint8_t{0});
            const int gi = static_cast<int>(g);
            for (const Entity& e : entities_.all()) {
                if (e.kind != EntityKind::Person || !e.on_map()) continue;
                if (e.gang < 0 || e.gang == gi) continue;
                if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31)
                    continue;
                mark_rival_at(suppress, e.fine_col, e.fine_row);
            }
            for (const Cell& c : grid_->cells())
                if ((c.racket_gang >= 0 && c.racket_gang != gi) ||
                    (c.runner_gang >= 0 && c.runner_gang != gi) ||
                    (c.premises && c.premises->owner_gang >= 0 &&
                     c.premises->owner_gang != gi))
                    mark_rival_at(suppress, c.fine_col, c.fine_row);
            int named = 0, suppressed = 0, first_c = -1, first_r = -1;
            for (Cell& c : grid_->cells_mutable()) {
                if (c.works_state == 0) continue;   // no story
                if (c.type < 1 || c.type > 10) continue;
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                const std::size_t bi =
                    static_cast<std::size_t>(c.fine_row / 5u) * bw +
                    (c.fine_col / 5u);
                if (bi < plane && suppress[bi]) {   // deep in mob turf
                    ++suppressed;
                    continue;
                }
                const auto bit = static_cast<std::uint8_t>(1u << g);
                if (!(c.known_mask & bit)) {
                    ++named;
                    if (first_c < 0) {
                        first_c = static_cast<int>(c.fine_col);
                        first_r = static_cast<int>(c.fine_row);
                    }
                }
                c.known_mask |= bit;
            }
            if (named > 0 || suppressed > 0)
                sim_log("knownness: paper g%zu named %d venue(s), %d "
                        "suppressed (first %d,%d)",
                        g, named, suppressed, first_c, first_r);
        }
    }
}

// Install a premises instance (SetUpBusiness arrival — spec §8.1/§8.2). The
// host must be a master business cell (kind-28 front) or the owner's HQ cell.
bool World::install_premises(std::uint32_t fc, std::uint32_t fr, int ill_type,
                             int gang, std::int32_t setup_money) {
    if (!grid_ || !econ_state_ || ill_type < 0 || ill_type > 14) return false;
    if (econ_state_->illegal_records.size() <= static_cast<std::size_t>(ill_type))
        return false;
    Cell* c = grid_->at_mutable(fc, fr);
    if (!c) return false;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
        c = grid_->at_mutable(c->master_col, c->master_row);
    if (!c || c->premises.has_value()) return false;
    auto& rec = econ_state_->illegal_records[static_cast<std::size_t>(ill_type)];
    // Placement gate (§8.2): LVmin <= cell LV <= LVmax.
    if (c->land_value < rec.lv_min || c->land_value > rec.lv_max) return false;
    CellPremises pr;
    pr.ill_type = static_cast<std::uint8_t>(ill_type);
    pr.size = static_cast<std::uint8_t>(80 + rng_->below(41));  // ctor rand%41+80
    pr.status = 4;                                              // being set up
    pr.count = static_cast<std::uint8_t>(rec.setup_weeks > 0 ? rec.setup_weeks : 1);
    pr.pool = static_cast<std::uint32_t>(setup_money > 0 ? setup_money : 0);
    pr.owner_gang = static_cast<std::int8_t>(gang);
    pr.tile_col = static_cast<std::uint16_t>(fc);
    pr.tile_row = static_cast<std::uint16_t>(fr);
    pr.suspicion = static_cast<std::uint8_t>(premises_suspicion(*c, ill_type));
    // Setup-start stock flush (0x6ED000 count>0 latch, 05 §4.3 / 6.9): the
    // host cell's goods leave for the gang depot inbox before the builders
    // move in.
    if (gang >= 0 && static_cast<std::size_t>(gang) < gangs_.size()) {
        GangDepot& d = gangs_[static_cast<std::size_t>(gang)].depot;
        d.inbox[0] += c->biz_stock_liquor;
        d.inbox[1] += c->biz_stock_stolen;
        d.inbox[2] += c->biz_stock_cfeit;
        c->biz_stock_liquor = 0;
        c->biz_stock_stolen = 0;
        c->biz_stock_cfeit = 0;
    }
    c->premises = pr;
    rec.number_present += 64;   // SetType sub_6EC500: city NP[t] += 64
    // FLAG-100: 0x6EC500 also sets the operational bit.
    c->order_flags = static_cast<std::uint16_t>(c->order_flags | 0x100);
    if (gang >= 0 && gang < 4) {
        ++rec.owned_per_gang[static_cast<std::size_t>(gang)];
        // Installing our operation reveals the host to our gang.
        c->known_mask |=
            static_cast<std::uint8_t>(1u << static_cast<unsigned>(gang));
    }
    return true;
}

// UI-SETUP-B (2) (.1): the illegal settle, 0x4CD2E0 case 2
// -> 0x556110 case 2 (thunk 0x4047DC; a3 = the record's mode +68, a4 = its kind
// +69). 0x556110 takes only a type-1 Lot at the destination (@0x556238, else 0 and
// 0x4CD2E0 fails) and replaces it with a new type-2 premises cell:
//  - @0x5561ED: weeks = the illegal record's Time byte (city+0xA72 + 132 * kind);
//  - @0x556202: the Lot's occupier goes (vt+0xAC(0), 0x525710's removal arm drops
//    its knownness bit, as to_lot does);
//  - @0x556229: the 0x78 premises ctor 0x6EC160 (size byte = rand(0x266) % 41 + 80);
//  - @0x55624E: vt+0xF4(kind) = 0x6EC500: kind, city NP[kind] += 64, then a fresh
//    look 0x726C40(13, 0, 2, 2) on the new cell;
//  - @0x556266: 0x527A40 copies the Lot into it: 0x61FF10 takes the coords and
//    the Lot's appearance stack (0x7264F0, over the roll above), the knownness
//    nibble, the +0x34 timer and the works bytes;
//  - @0x55628C: vt+0x24(2), the type byte cell+0x07 (vt+0x20 0x61F7C0 / vt+0x24
//    0x61F7D0) := 2; vt+0xC4(weeks); pool +0x70 := 0; when the works latch
//    (+0x40 bit 0, 0x529470) is clear: the under-works mask, the latch, funded
//    and state 4 (@0x5562BD-0x5562F3).
// 0x4CD2E0 L62-L75 then installs the builder as the cell's occupier (vt+0xAC),
// copies the front (+70..+75 -> +86..+91: CellPremises::tile_col / tile_row)
// and the record's money (+28 -> pool +0x70).
// The recode's premises machine keeps the count / status / pool on CellPremises
// (status 4, count = weeks, as install_premises). Reductions: the cell's
// under-works mask is not set (the recode never clears it for a premises cell:
// the completion reveal is not modelled) and the order flag bit 0x100 0x6EC500 sets
// has no recode bit (it reads as the premises' status 0.2).
// 0x4CD2E0's first-tick calls run at the end. The recode's LVmin..LVmax gate of
// install_premises (section 8.2) is kept. The base suspicion is computed off the
// front (0x6EC950 reads the +86 cell; the premises tick 0x6ED000 calls it).
bool World::install_illegal(std::uint32_t fc, std::uint32_t fr, int type, int gang,
                            std::int32_t money, std::uint16_t front_col,
                            std::uint16_t front_row, std::size_t builder) {
    if (!grid_ || !econ_state_ || type < 0 || type > 14) return false;
    if (econ_state_->illegal_records.size() <= static_cast<std::size_t>(type)) return false;
    Cell* c = grid_->at_mutable(fc, fr);
    if (!c || c->type != 1 || c->premises.has_value()) return false;   // @0x556238
    auto& rec = econ_state_->illegal_records[static_cast<std::size_t>(type)];
    if (c->land_value < rec.lv_min || c->land_value > rec.lv_max) return false;
    // vt+0xAC(0) on the Lot: its holder leaves (the 0x525710 removal arm).
    if (c->runner_gang >= 0 && c->runner_gang != gang)
        conceal_cell_from_gang(*c, c->runner_gang);
    CellPremises pr;
    pr.ill_type = static_cast<std::uint8_t>(type);
    pr.size = static_cast<std::uint8_t>(80 + rng_->below(41));   // 0x6EC160
    // 0x6EC500's look roll, then 0x527A40 puts the Lot's stack back over it.
    if (const AppearanceRegistry& reg = fire_.registry(*grid_); reg.valid()) {
        const auto levels = c->levels;
        const auto lifts = c->level_lifts;
        const std::uint16_t w0c = c->word_0c, lo = c->def_tile_lo, hi = c->def_tile_hi;
        const std::uint8_t skip = c->tile_skip_mask;
        generate_level_stack(*c, 13, 0, 2, 2, nullptr, reg, *rng_);
        c->levels = levels;
        c->level_lifts = lifts;
        c->word_0c = w0c;
        c->def_tile_lo = lo;
        c->def_tile_hi = hi;
        c->tile_skip_mask = skip;
    }
    c->type = 2;
    c->kind_code = 2;
    c->cls = CellClass::Building;
    pr.status = 4;
    pr.count = static_cast<std::uint8_t>(rec.setup_weeks > 0 ? rec.setup_weeks : 1);
    pr.pool = static_cast<std::uint32_t>(money > 0 ? money : 0);
    pr.owner_gang = static_cast<std::int8_t>(gang);
    pr.tile_col = front_col;
    pr.tile_row = front_row;
    // PREMISES-WEEKLY-RESTAMP: the ctor's +0x44 is 0 (0x6EC160); the first tick's
    // 0x6ED000 below re-bases it through 0x6EC950 off the front (restamp_premises). The stamp
    // here is the same 0x6EC950 off the 0x5C4610-resolved front, for the no-economy path.
    static const Cell kNoCell{};   // type 0: 0x6EC950's no-cell arm (x4)
    const Cell* front = premises_front_cell(front_col, front_row);
    pr.suspicion = static_cast<std::uint8_t>(premises_suspicion(front ? *front : kNoCell, type));
    c->premises = pr;
    rec.number_present += 64;
    c->order_flags = static_cast<std::uint16_t>(c->order_flags | 0x100);   // FLAG-100: 0x6EC500
    // The builder is the occupier (vt+0xAC(this), 0x4CD2E0 L65): the gang runs the
    // cell through him, and the install reveals it.
    set_gang_host(*grid_, *c, gang);   // merge 35: S36's 0x525710 install claim step
    c->runner_entity = builder < entities_.size() ? static_cast<std::uint32_t>(builder) + 1 : 0;
    c->occupied = 1;
    if (gang >= 0 && gang < 4) {
        ++rec.owned_per_gang[static_cast<std::size_t>(gang)];
        c->known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(gang));
    }
    grid_->log_churn(grid_->cell_index_of(*c));
    // SETTLE-FIRST-TICK: 0x4CD2E0 case 2 then runs the new cell's weekly
    // once (@0x4CD3F6 vt+0x18 = 0x6ED000, the set-up installment and countdown, the
    // FBI filing at an operational premises; @0x4CD403 0x6EC580(block +0x68), the
    // money tick paying the occupier). The recode's premises tick carries both.
    if (economy_) weekly_premises_cell(*c, /*report=*/false);
    return true;
}

// Legal build (SetUpBusiness mode 3, case 3): the
// churn master-init on a Lot, run by the buying gang. The works phase comes from
// build_business_on_lot (0x556110 stanza: weeks in +0x35, state 4 — the business
// TRADES while scaffolded, 17_lot_dev divergence #2 fix). S30: the order's money is
// not charged here: 0x4CD2E0 case 3 pools it on the building (0x407FFE = 0x628D60,
// `+0x60 := order +28`), and the funded works stanza (0x6272B0 L115-L132, cell +0x40
// bit 1 = 0x529440) pays pool / weeks left out of the treasury +0x514 into +0x508
// (state 4) each tick of it: weekly_works_pass.
// UI-SETUP-B (3): 0x4CD2E0 case 3 -> 0x556110 case 3, the size class's
// footprint (lot_churn build_legal_order); the builder is installed on the master
// of the anchor cell 0x556110 hands back (when it is type 3: vt+0xAC, the pool
// 0x628D60, the recode's binding on the master).
bool World::build_legal(std::uint32_t fc, std::uint32_t fr, int kind, int gang,
                        std::int32_t money) {
    if (!grid_ || !econ_state_) return false;
    const Cell* c = grid_->at(fc, fr);
    if (!c) return false;
    const std::size_t ci = grid_->cell_index_of(*c);
    std::size_t mi = SIZE_MAX;
    if (!build_legal_order(*grid_, *econ_state_, ci, kind, *rng_,
                           &fire_.registry(*grid_), &mi))   // ---- fire system ----
        return false;
    if (mi == SIZE_MAX) return true;   // 0x4CD2E0's default arm: nothing installed
    Cell* m = &grid_->cells_mutable()[mi];
    set_gang_host(*grid_, *m, gang);   // S36: the 0x525710 install arm's claim step
    // The builder-owner knows his own new business.
    if (gang >= 0 && gang <= 3)
        m->known_mask |=
            static_cast<std::uint8_t>(1u << static_cast<unsigned>(gang));
    m->works_pool = static_cast<std::uint32_t>(money > 0 ? money : 0);   // 0x628D60
    // SETTLE-FIRST-TICK: 0x4CD2E0 case 3 then runs the master's weekly
    // once (@0x4CD649 vt+0x18 = 0x6272B0: its works stanza pays the first pool / count
    // installment and counts a week down) and its money tick (@0x4CD65A vt+0x10C =
    // 0x626DC0 at the block LV: under works it trades at the running cost).
    works_tick_cell(*m, gangs_, nullptr);
    cell_weekly_flags(*m);   // FLAG-100: 0x6272B0's flag step
    if (economy_) weekly_master_money(*m, /*report=*/false);
    return true;
}

// S40 (.3): 0x4CD2E0 cases 6 / 7. 0x556110 case 6 builds the warehouse
// block and hands back its (1, 1) cell, case 7 the charity cell; the settle installs the
// builder there (vt+0xAC, the recode's binding), links it to the gang's warehouse /
// charity list (0x435260 / 0x435560; the recode derives those from the binding), pools
// the order's money on it (0x52D710 / 0x55F650, the recode's works pool) and runs its
// weekly once (vt+0x18).
bool World::build_civic(int mode, std::uint32_t fc, std::uint32_t fr, int kind, int gang,
                        std::int32_t money) {
    if (!grid_ || !econ_state_) return false;
    const Cell* c = grid_->at(fc, fr);
    if (!c) return false;
    const std::size_t ci = grid_->cell_index_of(*c);
    std::size_t mi = SIZE_MAX;
    if (mode == 6) {
        if (!build_warehouse_order(*grid_, *econ_state_, ci, *rng_, &fire_.registry(*grid_), &mi))
            return false;
    } else if (mode == 7) {
        if (!build_charity_order(*grid_, *econ_state_, ci, kind, *rng_, &fire_.registry(*grid_)))
            return false;
        mi = ci;
    } else {
        return false;
    }
    Cell& m = grid_->cells_mutable()[mi];
    set_gang_host(*grid_, m, gang);   // merge 35: S36's 0x525710 install claim step
    if (gang >= 0 && gang <= 3)
        m.known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(gang));
    m.works_pool = static_cast<std::uint32_t>(money > 0 ? money : 0);
    // SETTLE-FIRST-TICK: then the handed-back cell's weekly once (vt+0x18).
    if (mode == 6) {
        // @0x4CD6AC 0x52D330: the anchor's income and the first crate installment.
        warehouse_tick_cell(m, gangs_, entities_, economy_ ? &*economy_ : nullptr, nullptr);
    } else {
        // @0x4CD6F8 0x55F270: under a works count the installment, else the cost.
        if (m.works_weeks != 0)
            works_tick_cell(m, gangs_, nullptr);
        else
            charity_cost_cell(m, /*report=*/false);
    }
    cell_weekly_flags(m);   // FLAG-100: the 0x52D330 / 0x55F270 flag step
    return true;
}

// 0x4CC8F0's vacant arm (L310-L318). 0x557AF0 (thunk 0x4095E8) razes the master
// with the occupier it finds as the Lots' owner: a vacant cell has none (the null arm left
// it empty, or the money tick's negative till left a keeper, class 15), so the Lots are
// ownerless. The settle then fetches the cell at the master's position again (0x402851),
// stores vt+0xD8(1) on it and installs the buyer's command (vt+0xAC(+0x74)): on a Lot the
// class-30 arm (claim +1, the known bit through vt+0x94, the racket follow-up) and the flag
// stays; a cell 0x557AF0 leaves standing (it has no arm for types 1, 4, 5, 8, 10) takes the
// install's tail vt+0xD8(0). The recode razes what demolish_for_shutdown /
// raze_premises_cell can; a scenario's baked type-2 cell is not razed (reduction).
bool World::buy_vacant(std::uint32_t fc, std::uint32_t fr, int gang) {
    if (!grid_ || !econ_state_) return false;
    Cell* c = grid_->at_mutable(fc, fr);
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = grid_->at_mutable(c->master_col, c->master_row);
    if (!c) return false;
    const std::size_t mi = grid_->cell_index_of(*c);
    const std::uint16_t col = c->fine_col, row = c->fine_row;
    if (c->premises && c->premises->ill_type <= 14) remove_premises(col, row);
    bool razed = false;
    if (grid_->cells()[mi].type == 2)
        razed = raze_premises_cell(*grid_, mi, -1);
    else
        razed = demolish_for_shutdown(*grid_, *econ_state_, mi, -1);
    Cell& m = grid_->cells_mutable()[mi];
    set_vacant(m, true);
    set_gang_host(*grid_, m, gang);
    if (gang >= 0 && gang <= 3)
        m.known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(gang));
    m.runner_entity = 0;
    sim_log("buy: g%d vacant (%u,%u)%s", gang, col, row, razed ? " razed to lots" : "");
    return true;
}

// Teardown (§8.3): NP -64 with floor 32 (keeps 0.5 residual presence).
bool World::remove_premises(std::uint32_t fc, std::uint32_t fr) {
    if (!grid_ || !econ_state_) return false;
    Cell* c = grid_->at_mutable(fc, fr);
    if (!c || !c->premises) return false;
    const int t = c->premises->ill_type;
    if (t >= 0 && t <= 14 &&
        static_cast<std::size_t>(t) < econ_state_->illegal_records.size()) {
        auto& rec = econ_state_->illegal_records[static_cast<std::size_t>(t)];
        rec.number_present = (rec.number_present < 96) ? 32 : rec.number_present - 64;
        const int g = c->premises->owner_gang;
        if (g >= 0 && g < 4 && rec.owned_per_gang[static_cast<std::size_t>(g)] > 0)
            --rec.owned_per_gang[static_cast<std::size_t>(g)];
    }
    // teardown: the operation's removal drops its gang's bit —
    // unless the gang still RUNS the host cell (the runner binding is its
    // own occupier; only the departing marker's knowledge clears).
    if (c->premises->owner_gang >= 0 &&
        c->premises->owner_gang != c->runner_gang)
        conceal_cell_from_gang(*c, c->premises->owner_gang);
    c->premises.reset();
    return true;
}

// ---- wave-16: building-panel Shut Down / Sell / Sack sim backing ----------
// (Retail citations on the world.h declarations; the settle lives with the
// weekly pass below.)

namespace {
// Master resolve shared by the disposal family (secondaries redirect).
Cell* disposal_master(CityGrid* grid, std::uint32_t fc, std::uint32_t fr) {
    if (!grid) return nullptr;
    Cell* c = grid->at_mutable(fc, fr);
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = grid->at_mutable(c->master_col, c->master_row);
    return c;
}
}  // namespace

World::DisposalRefusal World::disposal_gate(std::uint32_t fc, std::uint32_t fr,
                                            int gang, bool sell) const {
    const Cell* c = disposal_master(
        const_cast<CityGrid*>(grid_ ? &*grid_ : nullptr), fc, fr);
    if (!c || gang < 0) return DisposalRefusal::NotYours;
    // The strip's ownership gate narrowed to the RUN family: shut/sell act
    // on the OWNED building. (Retail's populate enables them under the
    // wider vt+0x5C occupied-by-player predicate — racket-only included —
    // but the racket-only SELL is a retail dead letter: the weekly settle
    // requires an owner of tag 28/30, so the bit rots unsettled. The recode
    // keeps the existing "business you run" gate on both, refusing where
    // retail would silently never settle — the doctrine.)
    const bool run_family = (c->is_business() && c->type != 5) ||
                            c->type == 6 || c->type == 7;
    const bool ours =
        c->runner_gang == gang ||
        (c->runner_entity > 0 &&
         c->runner_entity <= entities_.size() &&
         entities_.all()[c->runner_entity - 1].gang == gang &&
         entities_.all()[c->runner_entity - 1].alive);
    // The human HQ office arm (@006B178B: the type-2 ill-type-0x0A cell at
    // the gang command's HQ coords disables the family) — the recode's HQ
    // family is the type-5 master / the Office premises.
    if (c->type == 5 || (c->premises && c->premises->ill_type == 10))
        return ours ? DisposalRefusal::OwnHeadquarters
                    : DisposalRefusal::NotYours;
    if (!run_family || !ours) return DisposalRefusal::NotYours;
    if (c->pending_disposal() == 1) return DisposalRefusal::AlreadyShutting;
    if (c->pending_disposal() == 2) return DisposalRefusal::AlreadySelling;
    // Sell on a premises master refuses (populate rule d @006B1716: type-2
    // masters never sell — nobody buys the racket; shut razes it instead,
    // 0x557AF0's type-2 arm with the illegal-table -64).
    if (sell && c->premises && c->premises->ill_type <= 14)
        return DisposalRefusal::HostsPremises;
    return DisposalRefusal::Ok;
}

World::DisposalRefusal World::book_shutdown(std::uint32_t fc, std::uint32_t fr,
                                            int gang) {
    const DisposalRefusal r = disposal_gate(fc, fr, gang, /*sell=*/false);
    if (r != DisposalRefusal::Ok) return r;
    Cell* c = disposal_master(&*grid_, fc, fr);
    // FLAG-100: the Shut Down's own write, 0x686610 `flags & 0xFEFF | 0xC0`.
    c->order_flags = static_cast<std::uint16_t>((c->order_flags & ~0x100u) | 0xC0u);
    sim_log("disposal: g%d booked SHUTDOWN of (%u,%u)", gang, c->fine_col,
            c->fine_row);
    return DisposalRefusal::Ok;
}

World::DisposalRefusal World::book_sale(std::uint32_t fc, std::uint32_t fr,
                                        int gang) {
    const DisposalRefusal r = disposal_gate(fc, fr, gang, /*sell=*/true);
    if (r != DisposalRefusal::Ok) return r;
    Cell* c = disposal_master(&*grid_, fc, fr);
    // FLAG-100: the Sell's own write, 0x686740 `flags & 0xFCBF | 0x240`.
    c->order_flags = static_cast<std::uint16_t>((c->order_flags & 0xFCBFu) | 0x240u);
    sim_log("disposal: g%d booked SALE of (%u,%u) at $%d", gang, c->fine_col,
            c->fine_row, sale_value_at(fc, fr));
    return DisposalRefusal::Ok;
}

int World::sale_value_at(std::uint32_t fc, std::uint32_t fr) const {
    const Cell* c = disposal_master(
        const_cast<CityGrid*>(grid_ ? &*grid_ : nullptr), fc, fr);
    if (!c || !economy_) return 0;
    if (c->type == 6)
        return std::max(0, economy_->quote_order_money(6, 0, c->land_value));
    if (c->type == 7)
        return std::max(
            0, economy_->quote_order_money(
                   7, std::max(0, grid_->charity_subkind(c->fine_col,
                                                         c->fine_row)),
                   c->land_value));
    if (!c->is_business() || !economy_->valid_kind(c->biz_kind)) return 0;
    // The 0x627DE0 asset value over the live cell inputs — the same context
    // the weekly money tick builds (weekly_master_money).
    BusinessContext ctx;
    ctx.kind = c->biz_kind;
    ctx.land_value = c->land_value;
    ctx.scale = c->biz_size;
    ctx.economy_strength = economy_strength_;
    ctx.works_active = c->works_state != 0;   // The probe's IC drop
    ctx.owner_slot = cell_host_gang(*c);       // The MS factor
    if (c->runner_entity > 0 && c->runner_entity <= entities_.size()) {
        const Entity& r = entities_.all()[c->runner_entity - 1];
        if (r.alive)
            ctx.manager_pct =   // Organisation + Business
                80 + 20 * (static_cast<int>(r.organisation) + r.business) / 126;
    }
    return std::max(0, economy_->value(ctx, c->biz_profit));
}

bool World::sack_manager(std::uint32_t fc, std::uint32_t fr, int gang) {
    Cell* c = disposal_master(grid_ ? &*grid_ : nullptr, fc, fr);
    if (!c || gang < 0 || c->runner_entity == 0) return false;
    const std::size_t mi = static_cast<std::size_t>(c->runner_entity - 1);
    if (mi >= entities_.size()) return false;
    Entity& m = entities_.all_mutable()[mi];
    if (m.kind != EntityKind::Person || !m.alive || m.gang != gang)
        return false;
    if (m.raw_tag == 31) return false;   // the boss stays (card-sack guard)
    // 0x686870's pair: cancel his pending week orders (0x50F510), then the
    // gang-release walk (Gang_RemoveMember 0x6D87A0 — the same dismiss()
    // the roster-page sack runs: gang -1, wage 0).
    orders_.clear(mi);
    dismiss(mi);
    // The post is vacated; the business stays with the gang (HQ-hosted
    // profile: gross 0 / -cost until a new manager is stationed — the
    // weekly_master_money gang_run-without-runner arm).
    // The release now takes the front off the gang with the man
    // (World::release_gang_member), so the panel sack puts the gang back on
    // the cell to keep this wave-16 result. That a panel sack keeps the
    // business and a desertion or a roster sack loses it is the recode's own
    // difference: 0x686870 is only 0x50F510 and the same 0x6D87A0, and what
    // retail's cell+0x2C holds after that release is NOT ESTABLISHED (the
    // 0x5DC040 `this[26]->vt+4(this)` candidate; the 0x669390 / 0x627A20
    // occupier read). See release_gang_member.
    c->runner_entity = 0;
    set_gang_host(*grid_, *c, gang);   // S36: the release's teardown, re-hosted
    sim_log("disposal: g%d sacked the manager of (%u,%u) (entity %zu)", gang,
            c->fine_col, c->fine_row, mi);
    return true;
}

// FLAG-100: the weekly pass 0x6654C0 (rollover L376, after the money walk
// 0x5511A0, before the block pass 0x557A40): every type 1..10 master steps its flag word
// (`0x100 ? &= ~0x40 : |= 0x40`; World::cell_weekly_flags runs the same step later) and,
// when 0x200 is set, the occupier's command (ecx: class 30 itself, else its +0x74)
// sells it through Gang_SellCell 0x6D8E60 (thunk 0x407482). 0x6D8E60 needs the cell
// owned by that command (vt+0x58) and, on a type 2 / 3 / 9 / 6 / 7 cell, a class-28
// occupier whose +0x74 is the seller (L69-L85, L284-L300): a gang-hosted cell (class 30)
// is not sold. The recode's stationed runner (runner_entity) stands for the class-28
// occupier. The bit is not cleared: the rollover's mask 0x663A00 (`& 0x1C0`, L775) drops
// it, so an unsold booking leaves the cell shut (0x40 without 0x100).
void World::weekly_sale_pass() {
    if (!grid_ || !econ_state_) return;
    auto& cells = grid_->cells_mutable();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        Cell& c = cells[i];
        if ((c.order_flags & 0x200) == 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type < 1 || c.type > 10) continue;
        if (c.runner_entity == 0 || c.runner_entity > entities_.size()) continue;
        const Entity& r = entities_.all()[c.runner_entity - 1];
        const int g = r.gang;
        if (!r.alive || g < 0 || static_cast<std::size_t>(g) >= gangs_.size() ||
            c.runner_gang != g)
            continue;
        // SELL (Gang_SellCell 0x6D8E60): bank the value into cash + the +0x4F8 sales
        // lane; the cell leaves the gang's books and a fresh civilian keeper takes over
        // (type-3 vt+0xE8 0x626FA0 installs a new tag-15 marker as owner).
        const int v = sale_value_at(c.fine_col, c.fine_row);
        gangs_[static_cast<std::size_t>(g)].cash += v;
        gangs_[static_cast<std::size_t>(g)].ledger.sales_income += v;
        if (static_cast<std::size_t>(g) < last_week_.gang_net.size())
            last_week_.gang_net[static_cast<std::size_t>(g)] += v;
        // Teardown quirk: the outgoing occupier's gang bit drops
        // (Cell_SetOccupier - the extort-flip precedent).
        conceal_cell_from_gang(c, g);
        set_gang_host(*grid_, c, -1);   // S36: the 0x525710 teardown arm's claim step
        // S41 (CLAIM-ARMS): the fresh keeper's install (vt+0xE8 = 0x626FA0 ->
        // vt+0xAC, 0x525710's class-15 arm) clears the racket, vt+0xB4(0, 0).
        keeper_install_clears_racket(*grid_, c);
        c.runner_entity = 0;
        c.occupied = 1;               // the fresh keeper
        for (int k = 0; k < 4; ++k) {  // neutral channels (new marker)
            c.occ_hostility[k] = 128;
            c.occ_fear[k] = 128;
        }
        c.occ_tip_marks = 0;   // S40: the new record's ctor 0x5A1580 clears them
        c.biz_weeks_owned = 0;
        telemetry_.count_sale(v);
        sim_log("disposal: g%d SOLD (%u,%u) for $%d - back in civilian "
                "hands",
                g, c.fine_col, c.fine_row, v);
    }
}

// FLAG-100: the destroyed-cell test of the block pass 0x557A40: after each
// master's weekly (vt+0x18), a type 1..10 master whose flag byte is negative (0x80: the
// Shut Down 0x686610, the raid 0x584940) is razed by 0x557AF0 (thunk 0x4095E8). The
// new Lots' owner is the master's occupier (class 28 -> its +0x74 command, class 30 ->
// itself, else none: L1009-L1022), whoever booked it.
void World::weekly_raze_pass() {
    if (!grid_ || !econ_state_) return;
    auto& cells = grid_->cells_mutable();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        Cell& c = cells[i];
        if ((c.order_flags & 0x80) == 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type < 1 || c.type > 10) continue;
        // (VACANT-B 4): 0x557AF0 has no type-1 / type-10 arm, so a Lot or a type-10
        // master keeps its 0x80 (0x527640's state-3 arm sets it every week of a blaze; the
        // rollover mask 0x663A00 `& 0x1C0` keeps it too).
        if (c.type == 1 || c.type == 10) continue;
        int g = -1;
        if (c.runner_entity > 0 && c.runner_entity <= entities_.size()) {
            const Entity& r = entities_.all()[c.runner_entity - 1];
            if (r.alive) g = r.gang;
        }
        if (g < 0) g = c.runner_gang;
        // RAID-RAZE-LINK: a raided premises' gang (its occupier's command).
        if (g < 0 && c.premises && c.premises->ill_type <= 14) g = c.premises->owner_gang;
        if (g >= static_cast<int>(gangs_.size())) g = -1;
        // SHUT (0x557AF0): premises' illegal-table -64 first (the type-2 arm), then the
        // footprint razes to Lots on the 4-week cooldown.
        if (c.premises && c.premises->ill_type <= 14)
            remove_premises(c.fine_col, c.fine_row);
        const std::uint16_t col = c.fine_col, row = c.fine_row;
        // RAID-RAZE-LINK (X6.2): a type-2 premises cell (the Set Up settle's) takes
        // 0x557AF0's type-2 arm: a Lot the gang keeps.
        if (c.type == 2 && raze_premises_cell(*grid_, i, g)) {
            telemetry_.count_shutdown();
            sim_log("disposal: g%d premises cell (%u,%u) razed to an owned lot", g, col,
                    row);
        } else if (demolish_for_shutdown(*grid_, *econ_state_, i, g)) {
            telemetry_.count_shutdown();
            sim_log("disposal: g%d SHUT DOWN (%u,%u) - razed to lots", g, col, row);
        } else {
            // Reduction (kept from wave 16): a class the recode cannot raze (types 4, 5, 8
            // and the scenario's baked type-2 cells; types 1 / 10 keep it, above) drops the
            // bit.
            c.order_flags = static_cast<std::uint16_t>(c.order_flags & ~0x80u);
        }
    }
    // The rollover's mask 0x663A00 (L775, `& 0x1C0` on every type 1..10 cell) drops the sale
    // bit 0x200 later in the same rollover: an unsold booking ends here. (The order bits
    // 1..0x20 keep the recode's later clear, OrderSystem::tick on the week change.)
    for (Cell& c : cells)
        if (c.type >= 1 && c.type <= 10)
            c.order_flags = static_cast<std::uint16_t>(c.order_flags & ~0x200u);
}

// (The weekly payroll — one bill with the full/half/no-pay ladder and the
// crew-loyalty penalties — lives in weekly_finance_pass, gang_finance.cpp.)

long World::weekly_wages(std::size_t gang) const {
    long sum = 0;
    for (const Entity& e : entities_.all())
        if (e.alive && e.wage > 0 && e.gang == static_cast<int>(gang))
            sum += e.wage;
    return sum;
}

void World::push_week_stat() {
    WeekStat s;
    s.week = week_;
    s.gross = last_week_.gross_income;
    s.costs = last_week_.running_costs;
    s.gang_cash.reserve(gangs_.size());
    for (const GangDef& g : gangs_) s.gang_cash.push_back(g.cash);
    // The seven retail graph series sampled per gang
    // (Power/Assets/Territory/Manpower/Loyalty/Crimes/Suspicion; the
    // 8-week
    // window is the UI's slice of this ring).
    const std::size_t n = gangs_.size();
    s.gang_power = gang_power_ratings();
    s.gang_assets.assign(n, 0);
    s.gang_territory.assign(n, 0);
    s.gang_manpower.assign(n, 0);
    s.gang_loyalty.assign(n, 0);
    s.gang_crimes.assign(n, 0);
    s.gang_suspicion.assign(n, 0);
    std::vector<long long> loyalty_sum(n, 0);
    for (const Entity& e : entities_.all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= n) continue;
        const auto g = static_cast<std::size_t>(e.gang);
        ++s.gang_manpower[g];
        loyalty_sum[g] += e.loyalty;
        s.gang_suspicion[g] += e.suspicion;
    }
    for (std::size_t g = 0; g < n; ++g) {
        s.gang_assets[g] = gangs_[g].cash > 0 ? gangs_[g].cash : 0;
        if (grid_)
            s.gang_territory[g] =
                grid_->claimed_blocks(static_cast<int>(g));
        if (s.gang_manpower[g] > 0)
            s.gang_loyalty[g] = static_cast<int>(
                loyalty_sum[g] / s.gang_manpower[g]);
        s.gang_crimes[g] =
            justice_.open_crimes_against(static_cast<int>(g));
    }
    if (grid_ && econ_state_) {
        // Assets = treasury + owned illegal premises setup values (the
        // property half of the power rating, without the armory term).
        for (const Cell& c : grid_->cells()) {
            if (!c.premises) continue;
            const int og = c.premises->owner_gang;
            if (og < 0 || static_cast<std::size_t>(og) >= n) continue;
            const int t = c.premises->ill_type;
            if (t >= 0 && static_cast<std::size_t>(t) <
                              econ_state_->illegal_records.size())
                s.gang_assets[static_cast<std::size_t>(og)] +=
                    econ_state_
                        ->illegal_records[static_cast<std::size_t>(t)]
                        .setup_cost;
        }
    }
    history_.push_back(std::move(s));
    if (history_.size() > 512)   // graphs page never needs more
        history_.erase(history_.begin(), history_.begin() + 256);
}

// ---- hire pool ------------------------------------------------------------

namespace {
const char* const kHireFirst[] = {
    "Tony",  "Frank", "Vito",  "Salvatore", "Jimmy",  "Mickey", "Eddie",
    "Louie", "Rocco", "Angelo", "Carmine",  "Paulie", "Sean",   "Otto",
    "Bruno", "Nathan", "Felix", "Maurice",  "Gus",    "Sidney"};
const char* const kHireLast[] = {
    "Moretti",  "Capella",  "Falcone", "Riley",    "Delgado", "Kowalski",
    "Marino",   "Bernstein", "Costa",  "Gallagher", "Romano", "Weiss",
    "Lombardi", "Novak",     "Greco",  "Donnelly",  "Vitale", "Kaminski"};
}  // namespace

// Universal ownership resolution: every business/building cell answers to an
// owner — the running gang (vtbl+0xA8 tag-30/28 hosts), the city (municipal
// group), or the civilian occupier person whose 4 per-gang attitude stats sit
// on the cell. Civilian names come from the real Names.dat pools with a
// deterministic per-cell pick (stable across frames/reloads).
World::OwnerInfo World::owner_at(int fine_col, int fine_row,
                                 int toward_gang) const {
    OwnerInfo out;
    if (!grid_ || fine_col < 0 || fine_row < 0) return out;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fine_col),
                              static_cast<std::uint32_t>(fine_row));
    if (!c) return out;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        const Cell* m = grid_->at(c->master_col, c->master_row);
        if (m) c = m;
    }

    // Municipal buildings belong to the city administration.
    if (c->type == 8) {
        out.kind = OwnerInfo::Kind::City;
        out.name = "the City";
        return out;
    }
    // Gang-run cell (HQ buildings, bought/built businesses) or a premises
    // host: the gang owns it outright.
    int g = -1;
    if (c->runner_gang >= 0) g = c->runner_gang;
    else if (c->premises && c->premises->ill_type <= 14 &&
             c->premises->owner_gang >= 0)
        g = c->premises->owner_gang;
    if (g >= 0 && static_cast<std::size_t>(g) < gangs_.size()) {
        out.kind = OwnerInfo::Kind::Gang;
        out.gang = g;
        out.name = gangs_[static_cast<std::size_t>(g)].name;
        return out;
    }

    // Everything else with an economic identity is civilian-owned: the
    // occupier marker's person (or the implicit shopkeeper on non-business
    // building classes 2/4/6/7).
    const bool ownable = c->is_business() || c->type == 2 || c->type == 4 ||
                         c->type == 6 || c->type == 7;
    if (!ownable) return out;
    out.kind = OwnerInfo::Kind::Civilian;
    const std::uint32_t seed =
        (static_cast<std::uint32_t>(c->fine_row) << 16) | c->fine_col;
    const bool female = ((seed * 2654435761u) >> 7 & 7u) == 0;   // ~1 in 8
    if (names_) out.name = names_->pick_full_name(seed, female);
    if (out.name.empty()) {
        // No Names.dat (tests without an install): the hire-pool fallback.
        out.name = std::string(kHireFirst[(seed * 2246822519u) %
                                          std::size(kHireFirst)]) +
                   " " +
                   kHireLast[(seed * 3266489917u) % std::size(kHireLast)];
    }
    if (toward_gang >= 0 && toward_gang < 4) {
        const auto tg = static_cast<std::size_t>(toward_gang);
        out.resistance =
            (static_cast<int>(c->occ_hostility[tg]) - c->occ_fear[tg] + 256) >>
            1;
    }
    return out;
}

// (.4 / S35.3): the rolled hire pool (World::hire, its roll and
// refresh) is retired. Nothing in the game reached it the human's PERSONNEL
// market is his +0x27C list (hire_listed through the register 0x6D8D10). Its GOCS fields
// stay, written with World::legacy_hire_pool_n_ placeholder records (0 in play).

// ---- the human's hire screen ------------------
// The human's accepted recruits wait on his +0x27C list (0x4CF0A0 L209-L260 /
// L730-L866) until a hire command below takes one, or the next Begin frees the
// rest (release_human_recruit_lists).

std::vector<std::size_t> World::human_listed() const {
    std::vector<std::size_t> out;
    int human = -1;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
        if (gangs_[g].human) { human = static_cast<int>(g); break; }
    if (human < 0) return out;
    const auto& all = entities_.all();
    for (const std::uint32_t i1 : recruit_lists_[static_cast<std::size_t>(human)]) {
        if (i1 == 0 || i1 > all.size()) continue;
        const Entity& e = all[i1 - 1];
        if (e.kind != EntityKind::Person || !e.alive || e.custody || e.arrested ||
            e.convicted || e.gang == human)
            continue;
        out.push_back(i1 - 1);
    }
    return out;
}

// The hire register 0x6D8D10 (06D/006D8D10.txt) on a man who already exists:
// +0x74 := the gang and the gang code into +0x84 (L26-L27), his position set to
// the HQ +0x2D0 (vt+0x04 with this + 720, L28) and his home +0x3E / +0x3F with it
// (L29-L31), the 0x460A20 quote into the demand (L32) with +0x9D := 100 (L33) and
// +0x7E := +0x9A (L34), a tag 28 / 29 / 31's own gun into the gang's stock and
// +0xC4 := 0 (L36-L60), and his order deleted (+0x54, L61-L65). For a
// class 26, L20-L21 call 0x4BEEE0 first (`memset(+176, 0, 0x40); +240 = 0`): the
// accountant's evasion ring +0xB0 i32[16] and its slot byte +0xF0. Not modelled:
// 0x712810 (the cell-list unlink, positional in the recode), 0x4615A0 (a known
// bit) and vt+0x9C.
// CHOICE (NOT ESTABLISHED): a poached man still employed by his old
// gang is released from it first (release_gang_member, the weekly hire's own arm
// 0x6D7080 L280-L282). Retail's register unlinks him from no list of the old
// gang, which the recode's one gang field cannot hold.
void World::hire_register(std::size_t entity_index, std::size_t g) {
    auto& all = entities_.all_mutable();
    if (entity_index >= all.size() || g >= gangs_.size()) return;
    if (all[entity_index].gang >= 0 && all[entity_index].gang != static_cast<int>(g))
        release_gang_member(entity_index);
    Entity& e = all[entity_index];
    if (e.raw_tag == 26) {   // 0x4BEEE0
        e.evasion_ring.fill(0);
        e.evasion_slot = 0;
    }
    GangDef& gd = gangs_[g];
    e.gang = static_cast<int>(g);
    e.joined_week = week_ + 1;
    if (gd.hq_col >= 0 && gd.hq_row >= 0) {
        e.fine_col = static_cast<std::uint16_t>(gd.hq_col);
        e.fine_row = static_cast<std::uint16_t>(gd.hq_row);
        e.sub_x = 48;
        e.sub_y = 48;
        e.home_col = static_cast<std::uint8_t>(gd.hq_col);
        e.home_row = static_cast<std::uint8_t>(gd.hq_row);
        e.has_home = true;
    }
    e.age_base = 100;
    e.wage_demand = static_cast<std::uint16_t>(wage_quote(e));
    e.wage = e.wage_demand;
    if ((e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) && e.weapon != 0) {
        const int slot = gun_armory_slot(e.weapon);
        if (slot >= 0 && armories_.size() >= (g + 1) * kArmorySlots)
            ++armories_[g * kArmorySlots + static_cast<std::size_t>(slot)];
        e.weapon = 0;
    }
    orders_.clear(entity_index);
    // The setPos moves him: his walk in hand ends (the recode's agent is per index;
    // No rebind of the other walkers).
    movement_.set_grid(grid_ ? &*grid_ : nullptr);
    movement_.cancel_goto(entity_index);
    movement_.ensure_agent(entity_index);
    // CANCEL-GOTO-REVIEW: the deleted order (L61-L65) took the step he was on
    // (the walk goal's, 0x5D2740 L605-L610), so he stands where L28 set him.
    movement_.halt_walk(e, entity_index, *rng_);
}

bool World::hire_listed(std::size_t entity_index, ListedHire how, std::size_t gangster) {
    int human = -1;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
        if (gangs_[g].human) { human = static_cast<int>(g); break; }
    if (human < 0) return false;
    const std::vector<std::size_t> listed = human_listed();
    if (std::find(listed.begin(), listed.end(), entity_index) == listed.end()) return false;
    const auto hg = static_cast<std::size_t>(human);
    auto& all = entities_.all_mutable();
    const std::uint8_t tag = all[entity_index].raw_tag;
    const bool specialist = tag == 26 || tag == 27;
    if (!specialist && how == ListedHire::Team) {
        // 0x680980 reads the gang page's selected tab (@0x680996: page +0x158 + 0x214 *
        // +0x13C), whose 0x284 takes the man through its team method 0x48DE90 (@0x680B79).
        // (CLASS30-READERS group D): a tab of the human's page (0x5FF5E0
        // @0x5FF644-@0x5FF66F), never the boss (class 30; was: any live tag 28 / 31 man).
        if (!human_member_live(gangster) || !is_command_tab(*this, human, gangster))
            return false;
    }
    // The unlink (0x680980 L39-L134 and its twins): off the human's +0x27C list.
    std::vector<std::uint32_t>& list = recruit_lists_[hg];
    const auto i1 = static_cast<std::uint32_t>(entity_index + 1);
    list.erase(std::remove(list.begin(), list.end(), i1), list.end());
    if (specialist) {
        std::uint32_t& slot =
            tag == 26 ? gangs_[hg].accountant_index1 : gangs_[hg].attorney_index1;
        if (specialist_live(hg, slot)) release_gang_member(slot - 1);   // 0x50F510 + 0x6D87A0
        hire_register(entity_index, hg);
        slot = i1;
        sim_log("hire: listed tag-%u #%zu takes the %s slot", static_cast<unsigned>(tag),
                entity_index, tag == 26 ? "accountant" : "lawyer");
        return true;
    }
    if (how == ListedHire::Lieutenant) {
        // 0x680E40 L166-L182: a new 0x284 record (class 31) copied from him, the
        // old object deleted, the new one registered.
        Entity& e = all[entity_index];
        e.raw_tag = 28;
        e.type_index = 31;
        e.team_name = default_team_name(e);   // UI-TEAMNAME: 0x680E40 -> 0x499F80
        e.crew_leader_index1 = 0;
    }
    hire_register(entity_index, hg);
    Entity& e = entities_.all_mutable()[entity_index];
    if (how == ListedHire::Team) {
        e.crew_leader_index1 = static_cast<std::uint32_t>(gangster + 1);   // 0x48DE90
        e.head_index1 = 0;   // ROSTER-LINKS: the join's +0xBC := 0
    } else if (how == ListedHire::Pool) {
        e.crew_leader_index1 = 0;   // +0xBC = +0xC0 = 0, then +0x13C
        e.head_index1 = 0;
    }
    sim_log("hire: listed tag-%u #%zu by cmd %d wage %u", static_cast<unsigned>(e.raw_tag),
            entity_index, static_cast<int>(how), static_cast<unsigned>(e.wage));
    return true;
}

std::size_t World::debug_mint_free_person(std::uint8_t tag) {
    int human = -1;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
        if (gangs_[g].human) { human = static_cast<int>(g); break; }
    if (human < 0 || !grid_) return SIZE_MAX;
    const GangDef& gd = gangs_[static_cast<std::size_t>(human)];
    Entity e;
    e.id = 0xFFFF0000u + static_cast<std::uint32_t>(entities_.id_size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFF;   // a man hired at runtime (not scenario data)
    e.gang = -1;
    e.fine_col = static_cast<std::uint16_t>(gd.hq_col >= 0 ? gd.hq_col : 0);
    e.fine_row = static_cast<std::uint16_t>(gd.hq_row >= 0 ? gd.hq_row : 0);
    e.sub_x = 48;
    e.sub_y = 48;
    e.sprite_row = tag == 29 ? 3 : 4;
    e.stealth = e.intimidation = e.firearms = 40;
    e.business = e.organisation = 40;
    e.order_ended = tag == 29;   // new(0xCC): the hood ctor 0x6F1AC0, +0xB8 |= 2
    entities_.add(e);
    register_new_people(entities_.size() - 1);
    return entities_.size() - 1;
}

int World::hire_listed_all_to_pool() {
    int moved = 0;
    for (const std::size_t i : human_listed()) {
        const std::uint8_t tag = entities_.all()[i].raw_tag;
        if (tag == 26 || tag == 27) continue;   // 0x681980 L146: the 26 / 27s stay
        if (hire_listed(i, ListedHire::Pool)) ++moved;
    }
    return moved;
}

// 0x6D6860 @0x6D6A28-@0x6D6AA0 (L132-L149), the human weekly run at the end of
// the planning window (0x7669D0): every man left on the human's +0x27C leaves it;
// one with no employer (+0x74 null) takes faction 15 and goes back on the city's
// reserve city+0x124 (0x40829C -> 0x434960), as the AI turn's 0x6D6070 L89-L107.
void World::release_human_recruit_lists() {
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        if (!gangs_[g].human) continue;
        for (const std::uint32_t i1 : recruit_lists_[g])
            if (i1 > 0 && i1 <= entities_.all().size() && entities_.all()[i1 - 1].gang < 0 &&
                entities_.all()[i1 - 1].alive)
                reserve_list_.push_back(i1);
        recruit_lists_[g].clear();
    }
}

void World::dismiss(std::size_t entity_index) {
    auto& all = entities_.all_mutable();
    if (entity_index >= all.size()) return;
    Entity& e = all[entity_index];
    if (e.kind != EntityKind::Person || e.gang < 0) return;
    // Released, back to the streets as a civilian, and out of
    // everything he held in the gang (it was the gang and the wage alone).
    release_gang_member(entity_index);
}

// ---- relations / armory -----------------------------------------------------

int World::relation(std::size_t a, std::size_t b) const {
    const std::size_t n = gangs_.size();
    if (a >= n || b >= n || relations_.size() != n * n) return 0;
    return relations_[a * n + b];
}

// Player diplomacy commit — the cmd-45 stance setter 0x74EF40 (the only
// body behind 0x686A90 in single-player). the setter
// writes ONE byte — the LOCAL gang's PENDING stance toward the rival
// (`localGang[0x4BF + rival] = stance` @0x74EF63), which the human's weekly
// turn 0x6D6860 commits to the live row (0x6DDE60: +0x4C3 <- +0x4BB,
// +0x4BB <- +0x4BF, aggr from the stance) in phases 0-3 of 0x7669D0 — ahead
// of every AI think (phases 4-7). Nothing touches the AI's stance or book:
// the rival answers only through its own 0x6DD950 pressure matrix (Peace
// row vs War = +64 per quiet week). The recode writes the live byte at
// once (equivalent at every AI read). Retired as retail-absent: the rival
// War write, the +96 / >= 222 "anti-fizzle" hostility poke and the instant
// truce (both books Peace, rival book 110 — no proposal machine exists).
// The display matrix stays a mirror.
void World::set_relation(std::size_t a, std::size_t b, int v) {
    const std::size_t n = gangs_.size();
    if (a >= n || b >= n || a == b || relations_.size() != n * n) return;
    const std::int8_t c = static_cast<std::int8_t>(v < -2 ? -2 : v > 2 ? 2 : v);
    relations_[a * n + b] = c;
    relations_[b * n + a] = c;
    if (c <= -2 && a < 4 && b < 4) {
        // The declarer's own War byte + its +0x4C7 aggression mirror (the
        // tactical crew-size input, 0x6DDE60's stance -> aggr table).
        static const std::uint8_t kAggr[5] = {2, 7, 12, 17, 22};
        gangs_[a].stance[b] = kStanceWar;
        gangs_[a].stance_aggr[b] = kAggr[kStanceWar];
        gangs_[a].pending_stance[b] = kStanceWar;   // 0x74EF63
    }
}

static_assert(World::kArmorySlots ==
                  static_cast<int>(kOrderArmorySlots),
              "the order executors' armory stride must match the World's");
static_assert(World::kArmoryBomb == static_cast<int>(kOrderBombSlot),
              "the bomb exec's stock slot must be the World's +0x340 slot");

// The retail five-level diplomacy SETTING through the
// 0x74EF40 cmd-45 write. The player's OWN stance byte (+ its aggr
// mirror) is the whole effect at every level, War included — no rival
// byte, no hostility poke, and no nudge of the player's own book either
// (the retired "kAnchor" write; the weekly stance machine never runs for
// the human, so there was nothing to protect). The rival answers through
// its weekly pressure matrix. Display matrix mirrors the level.
void World::set_player_stance(std::size_t g, std::size_t rival, int stance) {
    if (g > 3 || rival > 3 || g == rival || g >= gangs_.size() ||
        rival >= gangs_.size())
        return;
    if (stance < kStanceAlliance || stance > kStanceWar) return;
    if (stance == kStanceWar) {
        set_relation(g, rival, -2);   // own War byte + the display mirror
        return;
    }
    static const std::uint8_t kAggr[5] = {2, 7, 12, 17, 22};
    gangs_[g].stance[rival] = static_cast<std::uint8_t>(stance);
    gangs_[g].stance_aggr[rival] = kAggr[stance];
    gangs_[g].pending_stance[rival] = static_cast<std::uint8_t>(stance);   // 0x74EF63
    // The display matrix ('s one encoding; War handled above).
    const std::size_t n = gangs_.size();
    if (relations_.size() == n * n) {
        const std::int8_t disp =
            relation_display_code(static_cast<std::uint8_t>(stance));
        relations_[g * n + rival] = disp;
        relations_[rival * n + g] = disp;
    }
}

// 0x578B40 / 0x4F80D0, a chief's vt+0x30. A fresh department takes
// over the lists and the post and the old one retires (fate 0x10000000). The new chief's
// attitude pair is rolled, so what was bought from the old one is gone (0x56CE80); the F.B.I.'s
// zeal is re-rolled, 128 + rand % 80 (0x4F3CE0), and each gang's +0x7C word cleared (0x4F85xx).
// The press book takes type 10 / 11 (0x438DA0 / 0x438E80), read by story j.
void World::replace_chief(int which) {
    OrderSystem::NewsEvent ev;
    ev.type = static_cast<std::uint8_t>(which == 0 ? 10 : 11);
    ev.amount = static_cast<std::int32_t>(rng_->next_u32() & 0x7FFFFFFF);   // the new name
    if (which == 0) {
        justice_.dept_favor_mutable().fill(0);
    } else {
        justice_.fbi().zeal = static_cast<std::uint8_t>(128 + rng_->below(80));
        for (GangDef& g : gangs_) g.fbi_suspicion = 0;
        // The fresh department's person, the name story j prints.
        OfficialPerson fresh;
        if (names_ && !names_->groups().empty()) {
            const auto r = static_cast<std::uint32_t>(ev.amount);
            const std::size_t gi = r % names_->groups().size();
            const auto& ng = names_->groups()[gi];
            fresh.ethnic = static_cast<std::uint16_t>(gi);
            if (!ng.male.empty()) fresh.first = static_cast<std::uint16_t>((r >> 8) % ng.male.size());
            if (!ng.surname.empty())
                fresh.second = static_cast<std::uint16_t>((r >> 16) % ng.surname.size());
        }
        official_persons_[1] = fresh;
    }
    orders_.book_news_event(ev);
    sim_log("chief: %s replaced", which == 0 ? "police chief" : "F.B.I. head");
}

// Who the mayor org's and the F.B.I. department's embedded persons are. A
// stock scene authors both (section 5's tail, 0x44C4B0; section 10's head walk, 0x4467F0).
// A generated city rolls them (vt+0xC, 0x654C50 L1081 / L1098, the 0x58DD20 pool roll):
// on a private LCG from the gangs' HQ cells, the precedent, because a main-stream
// draw at scene build would shift every later boot roll. Groups 8 up are the generic pools;
// retail's roll takes the person's own ethnic byte, which was not traced here (reduction).
void World::seed_official_persons() {
    official_persons_ = {};
    const auto from = [](const data::MobileRecord& m) {
        OfficialPerson p;
        p.ethnic = m.ethnic;
        p.first = m.first_name;
        p.second = m.second_name;
        p.female = m.gender_bit;
        return p;
    };
    const bool stock = !synth_rail_fleet_;
    if (stock && extras_.mayor_person) official_persons_[0] = from(*extras_.mayor_person);
    if (stock && extras_.force.ok && extras_.force.fbi_present)
        official_persons_[1] = from(extras_.force.fbi_head);
    if (!stock) {
        std::uint32_t seed = 0x4F464349u;
        for (std::size_t g = 0; g < gangs_.size(); ++g)
            seed ^= static_cast<std::uint32_t>(gangs_[g].hq_col * 131 + gangs_[g].hq_row * 31 + 7) *
                    static_cast<std::uint32_t>(g + 1);
        Msvc1998Rng r(seed ? seed : 1u);
        for (OfficialPerson& p : official_persons_) {
            p.ethnic = static_cast<std::uint16_t>(8 + r.below(6));
            p.first = static_cast<std::uint16_t>(r.below(256));
            p.second = static_cast<std::uint16_t>(r.below(256));
        }
    }
}

// / S16: the police chief's per-gang bytes. A stock
// scene loads them with the police record (0x450F80 -> the police's vt+0xC 0x44D4F0):
// the chief is the department's embedded actor, and his M base carries A / B / C at
// stream +14 / +18 / +22, the bytes section 10's head walk reads (rd_police33 ->
// rd_actor -> rd_m48). Scene1: A 96 / 144 / 196 / 203, B 94 / 105 / 53 / 126, C 252 /
// 33 / 137 / 71, as C7 read them live after 0x44D4F0. A generated city takes the
// chief's vt+0xC 0x56D040 (the new-game builder 0x654C50 @0x655C7B): an AI gang, or
// any gang at opponents byte 3 up, A = 128 + r % 128, B = r % 128; the human by the
// opponents byte, 0: A = r % 128, B = 64 + r % 128; 1: A = 128 + r % 64, B = 64 + r %
// 64; 2: A = (r % 64 - 60) & 0xFF, B = r % 64. CHOICE: drawn on a private LCG from the
// gangs' HQ cells (seed_official_persons' precedent), A before B, gang by
// gang; retail's draw order and stream are not read. C = u8(Constants[73] + A - B)
// (vt+0x78 0x5789D0). No gang has bribed him.
void World::seed_police_chief() {
    chief_ = PoliceChief{};
    if (!synth_rail_fleet_ && extras_.force.ok && extras_.force.police_present) {
        const data::MobileRecord& m = extras_.force.police_head;
        for (std::size_t g = 0; g < 4; ++g) {
            chief_.a[g] = m.hostility[g];
            chief_.b[g] = m.fear[g];
            chief_.c[g] = m.crime[g];
        }
        return;
    }
    std::uint32_t seed = 0x43484946u;
    for (std::size_t g = 0; g < gangs_.size(); ++g)
        seed ^= static_cast<std::uint32_t>(gangs_[g].hq_col * 131 + gangs_[g].hq_row * 31 + 7) *
                static_cast<std::uint32_t>(g + 3);
    Msvc1998Rng r(seed ? seed : 1u);
    const auto below = [&](int n) { return static_cast<int>(r.below(static_cast<std::uint32_t>(n))); };
    const int opp = victory_.opponents_ai;
    const int squeal = data::constant_or(constants_, 73, 250);
    for (std::size_t g = 0; g < 4; ++g) {
        const bool human = g < gangs_.size() && gangs_[g].human;
        int a = 0, b = 0;
        if (!human || opp >= 3) {
            a = 128 + below(128);
            b = below(128);
        } else if (opp == 0) {
            a = below(128);
            b = 64 + below(128);
        } else if (opp == 1) {
            a = 128 + below(64);
            b = 64 + below(64);
        } else {
            a = (below(64) - 60) & 0xFF;
            b = below(64);
        }
        chief_.a[g] = static_cast<std::uint8_t>(std::clamp(a, 0, 255));
        chief_.b[g] = static_cast<std::uint8_t>(std::clamp(b, 0, 255));
        chief_.c[g] = static_cast<std::uint8_t>((squeal + a - b) & 0xFF);
    }
}

bool World::official_name(int which, std::string& first, std::string& surname) const {
    if (!names_ || names_->groups().empty()) return false;
    const OfficialPerson& p = official_person(which);
    const auto& g = names_->groups()[p.ethnic % names_->groups().size()];
    const auto& pool = p.female && !g.female.empty() ? g.female : g.male;
    if (pool.empty() || g.surname.empty()) return false;
    first = pool[p.first % pool.size()];
    surname = g.surname[p.second % g.surname.size()];
    return true;
}

// Story j's name: retail reads the new chief's rolled first and surname (vt+0x70, +0x74).
// The recode has no chief person, so the event's roll picks them from Names.dat.
std::string World::news_chief_name(std::int32_t roll) const {
    if (!names_ || names_->groups().empty()) return "Mr Smith";
    const auto r = static_cast<std::uint32_t>(roll);
    const auto& g = names_->groups()[r % names_->groups().size()];
    if (g.male.empty() || g.surname.empty()) return "Mr Smith";
    return g.male[(r >> 8) % g.male.size()] + " " + g.surname[(r >> 16) % g.surname.size()];
}

// 0x6F84B0's gun destruction (see the advance() call site).
void World::reap_dead_weapons() {
    for (Entity& e : entities_.all_mutable()) {
        if (e.alive || e.weapon == 0) continue;
        const int slot = gun_armory_slot(e.weapon);
        if (slot >= 0 && e.gang >= 0) {
            const std::size_t g = static_cast<std::size_t>(e.gang);
            if (armories_.size() >= (g + 1) * kArmorySlots) {
                std::int32_t& stock =
                    armories_[g * kArmorySlots + static_cast<std::size_t>(slot)];
                if (stock > 0) --stock;
            }
        }
        e.weapon = 0;
    }
}

// The 0x6DBFE0 dispatch arming (06D/006DBFE0.txt L895-975; disasm
// 0x6DCF24-0x6DCFBA). The gang's five gun stocks are snapshotted into
// locals once per dispatch; each dispatched member takes one gun in the
// priority twin pistols 10 -> tommy 3 -> rifle 1 -> shotgun 2 -> pistol 9,
// decrementing only the LOCAL count; when every count is spent he is still
// armed with a pistol (0x6DCFB2 `push 9`). The gang dwords are inventory
// levels and never move here (only a death destroys a gun).
void World::arm_dispatched_members(std::size_t g,
                                   const std::vector<CapturedOrder>& planned) {
    if (armories_.size() < (g + 1) * kArmorySlots) return;
    const std::int32_t* arm = &armories_[g * kArmorySlots];
    struct Gun { std::uint8_t code; std::int32_t left; };
    std::array<Gun, 5> guns{{{10, arm[gun_armory_slot(10)]},
                             {3, arm[gun_armory_slot(3)]},
                             {1, arm[gun_armory_slot(1)]},
                             {2, arm[gun_armory_slot(2)]},
                             {9, arm[gun_armory_slot(9)]}}};
    auto& all = entities_.all_mutable();
    std::vector<std::uint32_t> done;
    for (const CapturedOrder& c : planned) {
        if (c.unit_index1 == 0 || c.unit_index1 > all.size()) continue;
        if (std::find(done.begin(), done.end(), c.unit_index1) != done.end())
            continue;
        done.push_back(c.unit_index1);
        Entity& e = all[c.unit_index1 - 1];
        std::uint8_t code = 9;           // every count spent: still a pistol
        for (Gun& gun : guns)
            if (gun.left > 0) { --gun.left; code = gun.code; break; }
        e.weapon = code;                 // Hood_SetWeapon 0x6F9970
    }
    // 0x6DBFE0 does not arm the dispatched only. Its node
    // list is every crew head on the gang's +0xFC list, each head's +0x114 men, his
    // +0x1C0 sub-heads and their men, then the +0x11C list's planning-book persons
    // (06D/006DBFE0.txt L30-240), and every node leaves with a gun (L895-947, the
    // pistol at 0x6DCFB2 when the counts are spent). So no AI man starts a week
    // unarmed, and a Kill of his (0x4D6E40 ph0) never retypes to Assault. The men the
    // plan did not name used to keep weapon 0 here. They take what is left after the
    // named ones, in entity order (the ranking by workload + Firearms and its
    // rng(0x272) pivot sort stay the reduction recorded above).
    // CLASS30-READERS: the walk starts from the command's own lists (a1 = the 0x844
    // command: +0xF8 its gang byte, +0xFC / +0x11C its lists, L160-L175), so the
    // command himself, the recode's raw_tag-31 boss, is no node and is not armed.
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31 && e.source_section != 0xFF)
            continue;
        if (is_gang_command(e, static_cast<std::uint32_t>(i) + 1, &gang_boss_index1_)) continue;
        if (std::find(done.begin(), done.end(), static_cast<std::uint32_t>(i) + 1) != done.end())
            continue;
        std::uint8_t code = 9;
        for (Gun& gun : guns)
            if (gun.left > 0) { --gun.left; code = gun.code; break; }
        e.weapon = code;
    }
}

// The cmd27/cmd28 type -> (gang stock slot, head
// armory slot) table (068/00683270.txt L23-56: type 0 +0x32C/+0x184 twins,
// 1 +0x33C/+0x194 tommy, 2 +0x338/+0x190 rifle, 3 +0x334/+0x18C shotgun,
// 4 +0x330/+0x188 pistol, 5 +0x340/+0x198 — the loader's sixth budget
// dword, recode slot 5).
namespace {
bool weapon_type_slots(int type, int& gang_slot, int& head_slot) {
    static constexpr std::uint8_t kCode[5] = {10, 3, 1, 2, 9};
    if (type >= 0 && type < 5) {
        gang_slot = gun_armory_slot(kCode[type]);
        head_slot = lt_armory_slot(kCode[type]);
        return true;
    }
    if (type == 5) { gang_slot = World::kArmoryBomb; head_slot = 5; return true; }
    return false;
}
}  // namespace

std::uint32_t World::top_crew_head(std::uint32_t index1) const {
    return crew_head_of(entities_.all(), index1);
}

bool World::give_weapon(std::uint32_t head_index1, int type) {
    auto& all = entities_.all_mutable();
    if (head_index1 == 0 || head_index1 > all.size()) return false;
    Entity& lt = all[head_index1 - 1];
    if (lt.kind != EntityKind::Person || (lt.raw_tag != 28 && lt.raw_tag != 31) ||
        lt.gang < 0)
        return false;
    int gs = 0, hs = 0;
    if (!weapon_type_slots(type, gs, hs)) return false;
    const std::size_t g = static_cast<std::size_t>(lt.gang);
    if (armories_.size() < (g + 1) * kArmorySlots) return false;
    std::int32_t& stock = armories_[g * kArmorySlots + static_cast<std::size_t>(gs)];
    if (stock <= 0) return false;
    --stock;                                         // gang dword -1
    ++lt.lt_armory[static_cast<std::size_t>(hs)];    // head dword +1
    return true;
}

bool World::take_weapon(std::uint32_t head_index1, int type) {
    auto& all = entities_.all_mutable();
    if (head_index1 == 0 || head_index1 > all.size()) return false;
    Entity& lt = all[head_index1 - 1];
    if (lt.kind != EntityKind::Person || (lt.raw_tag != 28 && lt.raw_tag != 31) ||
        lt.gang < 0)
        return false;
    int gs = 0, hs = 0;
    if (!weapon_type_slots(type, gs, hs)) return false;
    const std::size_t g = static_cast<std::size_t>(lt.gang);
    if (armories_.size() < (g + 1) * kArmorySlots) return false;
    std::int32_t& held = lt.lt_armory[static_cast<std::size_t>(hs)];
    if (held <= 0) return false;
    --held;                                                       // 0x683530
    ++armories_[g * kArmorySlots + static_cast<std::size_t>(gs)];
    return true;
}

// Person_DropWeapon 0x6F8D70 (06F/006F8D70.txt L25-60): per +0xC4 code, the
// crew head's (+0xC0) dword when > 0, else the employer gang's stock.
void World::drop_weapon_stock(const Entity& e) {
    const int hs = lt_armory_slot(e.weapon);
    const int gs = gun_armory_slot(e.weapon);
    if (hs < 0) return;
    const auto& all = entities_.all();
    const std::size_t self1 =
        static_cast<std::size_t>(&e - all.data()) + 1;
    const std::uint32_t head1 =
        (self1 >= 1 && self1 <= all.size())
            ? top_crew_head(static_cast<std::uint32_t>(self1))
            : 0;
    if (head1 != 0) {
        std::int32_t& held =
            entities_.all_mutable()[head1 - 1].lt_armory[static_cast<std::size_t>(hs)];
        if (held > 0) { --held; return; }
    }
    if (e.gang < 0 || gs < 0) return;
    const std::size_t g = static_cast<std::size_t>(e.gang);
    if (armories_.size() < (g + 1) * kArmorySlots) return;
    std::int32_t& stock = armories_[g * kArmorySlots + static_cast<std::size_t>(gs)];
    if (stock > 0) --stock;
}

// 0x494410 Gang_RankMembersByWorkload (049/00494410.txt;
// the only caller is the weekly rebuild 0x48FF60 of every crew head on the
// gang's +0xFC list, from GangAI_WeeklyMaintenance 0x6D6860).
//  * Gate (disasm 0x49447F-0x494495): only a gang whose 0x46C4B0 AI byte is
//    0 — the human's men are armed here, the AI's by 0x6DBFE0.
//  * Workload of a person's booked orders (+0x88 list; the 0x494410 switch):
//    kind 1 +5, 0x0E +20, 0x15 +10, 0x17 +30, 0x1A +20 (+10 when flags & 4),
//    any other +1; then per order the 0x567660 territory class of its
//    target block: 3 (nobody's) +2, 1 (own gang's) +1, 2 (a rival's) +5.
//  * Ranking (0x4A3180 appends 8-byte {weight, person} nodes): the head at
//    W(head) + 20 + Firearms (+0xB3); each man of his +0x114 list at
//    W(head) + his Firearms (the head's workload, not his own — L105-110);
//    each +0x1C0 sub-head at W(sub) + Firearms, then his men at W(sub) +
//    theirs (L148-205); each +0x240 planning-book slot person other than the
//    head at W(his slot orders) + Firearms (disasm 0x494864-0x49493C).
//  * Sort: the list quicksort 0x4A3EC0 (pivot rand(0x272) % n, comparator
//    0x4959D0 = descending weight; heavier nodes tail-appended, equal ones
//    PREPENDED, lighter tail-appended; greater ++ equal ++ lesser).
//  * Arm (disasm 0x494942-0x494BBF): local copies of +0x184/+0x194/+0x190/
//    +0x18C/+0x188; each node in turn takes the first code still counted in
//    the order 10, 3, 1, 2, 9 (decrementing only the local); once all are
//    spent, SetWeapon(0) (0x494BB8 `push esi`, esi = 0). The head's dwords
//    are inventory levels and never move here.
// Recode reductions: the +0x88 order list and the planning-book slots are
// both read from the commit's booked CapturedOrders (one book per person);
// the 0x567660 area kinds (7/0x0C/0x0E/0x0F/0x12, the 0x408C60 bitmap test)
// classify by the order's destination block; it runs at the begin-week plan
// commit (the booked orders' week).
void World::arm_human_gang(std::size_t g, const std::vector<CapturedOrder>& planned) {
    auto& all = entities_.all_mutable();
    const int gi = static_cast<int>(g);
    // 0x567660: the target block's territory class for gang g.
    auto terr_class = [&](const Order& o) -> int {
        const auto k = static_cast<std::uint8_t>(o.kind);
        bool positional = false;
        switch (k) {
            case 0x00: case 0x01: case 0x02: case 0x06: case 0x08: case 0x09:
            case 0x0D: case 0x10: case 0x11: case 0x15: case 0x19: case 0x1B:
            case 0x1C: case 0x1F:
            case 0x07: case 0x0C: case 0x0E: case 0x0F: case 0x12:
                positional = true;
                break;
            default: break;
        }
        int col = -1, row = -1;
        if (positional && o.dest_col != 0xFFFF) {
            col = o.dest_col;
            row = o.dest_row;
        } else if (k == 0x13) {
            if (o.target_index1 != 0 && o.target_index1 <= all.size()) {
                col = all[o.target_index1 - 1].fine_col;
                row = all[o.target_index1 - 1].fine_row;
            } else if (o.dest_col != 0xFFFF) {
                col = o.dest_col;
                row = o.dest_row;
            }
        }
        if (col < 0 || !grid_) return 3;
        const auto* cl = grid_->block_claims(static_cast<std::uint32_t>(col) / 5u,
                                             static_cast<std::uint32_t>(row) / 5u);
        if (!cl) return 3;
        int v6 = 3;
        for (int v3 = 0; v3 < 4; ++v3) {
            if ((*cl)[static_cast<std::size_t>(v3)] <= 0) continue;
            if (v3 != gi) return 2;
            v6 = 1;
        }
        return v6;
    };
    auto order_weight = [&](const Order& o) -> int {
        int w = 0;
        switch (static_cast<std::uint8_t>(o.kind)) {
            case 0x01: w = 5; break;
            case 0x0E: w = 20; break;
            case 0x15: w = 10; break;
            case 0x17: w = 30; break;
            case 0x1A: w = (o.flags & 4u) ? 10 : 20; break;
            default: w = 1; break;
        }
        const int c = terr_class(o);
        return w + (c == 3 ? 2 : c == 1 ? 1 : 5);
    };
    auto workload = [&](std::uint32_t idx1) {
        int w = 0;
        for (const CapturedOrder& c : planned)
            if (c.unit_index1 == idx1) w += order_weight(c.order);
        return w;
    };
    auto is_head = [](const Entity& p) { return p.raw_tag == 28 || p.raw_tag == 31; };
    auto live_member = [&](const Entity& p) {
        return p.kind == EntityKind::Person && p.alive && p.gang == gi;
    };
    struct Node { int weight; std::uint32_t idx1; };
    for (std::size_t h = 0; h < all.size(); ++h) {
        Entity& head = all[h];
        if (!live_member(head) || !is_head(head)) continue;
        const std::uint32_t h1 = static_cast<std::uint32_t>(h + 1);
        if (top_crew_head(h1) != h1) continue;   // a sub-head: ranked by his head
        std::vector<Node> nodes;
        const int wh = workload(h1);
        nodes.push_back({wh + head.firearms + 20, h1});
        std::vector<std::uint32_t> subs;
        for (std::size_t m = 0; m < all.size(); ++m) {
            const Entity& p = all[m];
            if (m == h || !live_member(p) || p.crew_leader_index1 != h1) continue;
            if (is_head(p)) { subs.push_back(static_cast<std::uint32_t>(m + 1)); continue; }
            nodes.push_back({wh + p.firearms, static_cast<std::uint32_t>(m + 1)});
        }
        for (const std::uint32_t s1 : subs) {
            const int ws = workload(s1);
            nodes.push_back({ws + all[s1 - 1].firearms, s1});
            for (std::size_t m = 0; m < all.size(); ++m) {
                const Entity& p = all[m];
                if (!live_member(p) || p.crew_leader_index1 != s1 || m + 1 == s1) continue;
                nodes.push_back({ws + p.firearms, static_cast<std::uint32_t>(m + 1)});
            }
        }
        // The +0x240 planning-book slots: every booked person of this crew
        // tree other than the head, at his own orders' workload.
        std::vector<std::uint32_t> booked;
        for (const CapturedOrder& c : planned) {
            if (c.unit_index1 == 0 || c.unit_index1 == h1 || c.unit_index1 > all.size())
                continue;
            if (top_crew_head(c.unit_index1) != h1) continue;
            if (std::find(booked.begin(), booked.end(), c.unit_index1) != booked.end())
                continue;
            booked.push_back(c.unit_index1);
            nodes.push_back({workload(c.unit_index1) + all[c.unit_index1 - 1].firearms,
                             c.unit_index1});
        }
        // 0x4A3EC0: the descending list quicksort with a random pivot.
        std::function<void(std::vector<Node>&)> qsort = [&](std::vector<Node>& v) {
            if (v.size() < 2) return;
            const Node pivot = v[rng_ ? rng_->below(static_cast<std::uint32_t>(v.size())) : 0];
            std::vector<Node> gt, eq, lt;
            for (const Node& n : v) {
                if (n.weight > pivot.weight) gt.push_back(n);
                else if (n.weight < pivot.weight) lt.push_back(n);
                else eq.insert(eq.begin(), n);
            }
            qsort(gt);
            qsort(lt);
            v.clear();
            v.insert(v.end(), gt.begin(), gt.end());
            v.insert(v.end(), eq.begin(), eq.end());
            v.insert(v.end(), lt.begin(), lt.end());
        };
        qsort(nodes);
        struct Gun { std::uint8_t code; std::int32_t left; };
        const auto& a = head.lt_armory;
        std::array<Gun, 5> guns{{{10, a[0]}, {3, a[4]}, {1, a[3]}, {2, a[2]}, {9, a[1]}}};
        for (const Node& n : nodes) {
            std::uint8_t code = 0;   // stock spent: SetWeapon(0)
            for (Gun& gun : guns)
                if (gun.left > 0) { --gun.left; code = gun.code; break; }
            all[n.idx1 - 1].weapon = code;   // Hood_SetWeapon 0x6F9970
        }
    }
}

const char* World::armory_name(int slot) {
    static const char* kNames[kArmorySlots] = {
        "Pistol", "Shotgun", "Tommy Gun", "Sedan",    "Body Armour",
        "Bomb", "Rifle", "Twin Pistols", "Truck", "Speedster"};   // S28: 4 / 5 (world.h)
    return (slot >= 0 && slot < kArmorySlots) ? kNames[slot] : "?";
}

int World::armory_price(int slot) {
    // Retail 9-word price table at city word idx 4769..4777 (+0x2542, ctor
    // 0x650EE0) = {3000, 2000, 750, 750, 100, 500, 3000, 3000,
    // 5000}, mapped onto the slots by their consumers:
    // pistol = word[4773] $100 (the unarmed buy), shotgun = word[4770]
    // $2000, tommy = word[4771] $750, bomb = word[4772] $750, armour =
    // word[4769] $3000 (the 3x-rule rebalance branches), sedan = word[4775]
    // $3000 (the cheap vehicle). Rows: rifle = word[4772] $750 (the
    // manual + binary agree), twin pistols = word[4769] $3000,
    // truck = word[4776] $3000, speedster = word[4777] $5000 (the dear
    // vehicle word ai_buy_vehicles' coin flip already reads).
    static const int kPrices[kArmorySlots] = {100,  2000, 750,  3000, 750,
                                              3000, 750,  3000, 3000, 5000};
    return (slot >= 0 && slot < kArmorySlots) ? kPrices[slot] : 0;
}

const std::int32_t* World::armory(std::size_t g) const {
    static const std::int32_t kEmpty[kArmorySlots] = {};
    if (g >= gangs_.size() || armories_.size() < (g + 1) * kArmorySlots)
        return kEmpty;
    return &armories_[g * kArmorySlots];
}

bool World::buy_armory(std::size_t g, int slot) {
    if (g >= gangs_.size() || slot < 0 || slot >= kArmorySlots) return false;
    if (armories_.size() < (g + 1) * kArmorySlots) return false;
    const int price = armory_price(slot);
    if (gangs_[g].cash < price) return false;
    gangs_[g].cash -= price;
    gangs_[g].ledger.purchases_paid += price;   // +0x500 (Person_BuyEquipment)
    ++armories_[g * kArmorySlots + slot];
    // Vehicle purchases join the garage — journeys draw on the
    // fleet count (the AI task-46 lane already books its buys this way).
    if (slot == kArmorySedan || slot == kArmoryTruck ||
        slot == kArmorySpeedster)
        ++gangs_[g].garage_vehicles;
    return true;
}

// ---- Resources --------------------------------
namespace {
// Kind k -> the gang stock slot / the person dword index: the own map
// (weapon_type_slots, the 0x683270 type order 0 twins .. 5 the +0x340
// non-gun; 0x683800's dwords 97/101/100/99/98/102).
int res_gang_weapon_slot(int kind) {
    int gs = 0, hs = 0;
    return weapon_type_slots(kind, gs, hs) ? gs : -1;
}
int res_person_weapon_slot(int kind) {
    int gs = 0, hs = 0;
    return weapon_type_slots(kind, gs, hs) ? hs : -1;
}
constexpr int kResVehicleSlot[World::kResVehicleRows] = {
    World::kArmorySedan, World::kArmoryTruck, World::kArmorySpeedster};
}  // namespace

// B2 / B11: a person leaves his gang. Retail's one door is
// Gang_RemoveMember 0x6D87A0 (thunk 0x40819D; the panel sack 0x686870, the
// defection of 0x460300 step 8 and the specialist hires all go through it): it
// empties the +0x488 / +0x48C slot when he is the accountant or the lawyer
// (L39-51), else unlinks him from his roster list, and runs his vt+0x108. A
// lieutenant's is 0x48D500: the release vt+0x158 0x48D8F0, then a plain 0xCC hood
// record whose own vt+0x108 0x6F9300 clears the gang bits and +0xBC / +0xC0. The
// release hands his arms +0x184..+0x198 back to the gang's stock +0x32C..+0x340
// (0x48D830), sends his men to the pool with +0xBC / +0xC0 cleared, and hands his
// cars +0x220 back to the garage +0x19C (0x4A2700 / 0x42C4B0, its last loop).
// The recode's shape of each: the order book ends with the record; the crew links
// clear; lt_armory / lt_vehicles go back to the gang's stock. His lieutenant's area
// goes with his record.
//
// The business he ran leaves the gang with him: runner_entity 0 and runner_gang -1,
// so the cell is its civilian keeper's again (the cell till), or nobody's, and the
// gang's legal lane reads 0 for it. It used to keep him as a runner with no gang,
// whose till took the front's profit and was never banked. Retail's release writes
// no cell: 0x6D87A0, 0x48D500, 0x48D8F0, 0x6F9300 and the lieutenant's destructor
// chain (0x49C150 -> 0x4E05D0 -> 0x6F98F0 -> 0x4633C0 -> 0x5DC040) name none. Retail
// counts a business for gang g through the cell's occupier pointer +0x2C (vt+0xA8
// 0x525700): the census 0x669390 and the money tick 0x627A20 take a tag-30
// GangCommand of g (the gang's lanes) or a tag-28 of g (his cash box), read any
// other occupier as a civilian (the cell's till), and with no occupier earn nothing
// (0x627A20's early-out). In neither case does the gang's treasury carry the
// front's running cost, which this lane's first cut charged it (the HQ-hosted
// profile, taken from sack_manager).
// NOT ESTABLISHED: what cell+0x2C holds once the owner's 0x284 record is destroyed
// (cleared, or left on the gang-less hood). The one candidate found is 0x5DC040's
// `this[26]->vt+4(this)` (the object at person +0x68), not tied to a class. A live
// retail read settles it: sack a front's owner and read the next week's legal lane.
// The panel sack (sack_manager) differs: it keeps the business with the gang. That
// difference is the recode's own (wave 16), not something read from 0x686870, which
// is only 0x50F510 and this same release.
// A premises on the cell stays its owner gang's (premises->owner_gang is not
// touched). With no runner it is hostless: weekly_premises_cell forces its income
// to 0 and charges its running cost to the owner gang's treasury on the illegal
// lane, as it already did for a premises whose runner died.
// 0x6D87A0 L38-L39 `if (man+0x84 & 0x200000) 0x6D40A0(-2)` comes
// first, while he is still on his list: a man who has had a reset with this gang costs
// every list person (himself included) 2 loyalty. One hired or poached this week and let
// go before his first reset costs nothing; the reset's own release always costs it (L106
// sets the bit just ahead of the leave test). The bit stays on him after the release
// (no writer in 0x6D87A0).
void World::release_gang_member(std::size_t entity_index, bool retail_release) {
    auto& all = entities_.all_mutable();
    if (entity_index >= all.size()) return;
    Entity& e = all[entity_index];
    if (e.kind != EntityKind::Person || e.gang < 0) return;
    const auto g = static_cast<std::size_t>(e.gang);
    const std::uint32_t i1 = static_cast<std::uint32_t>(entity_index) + 1;
    if (retail_release && e.settled) gang_lists_loyalty_add(all, e.gang, -2);
    orders_.clear(entity_index);
    e.parked = false;   // -B: off every list of the gang, +0x15C included
    if (g < gangs_.size() && armories_.size() >= (g + 1) * kArmorySlots) {
        for (int kind = 0; kind < kResKinds; ++kind) {
            int gs = 0, hs = 0;
            if (!weapon_type_slots(kind, gs, hs)) continue;
            std::int32_t& held = e.lt_armory[static_cast<std::size_t>(hs)];
            armories_[g * kArmorySlots + static_cast<std::size_t>(gs)] += held;
            held = 0;
        }
        for (int row = 0; row < kResVehicleRows; ++row) {
            std::int32_t& held = e.lt_vehicles[static_cast<std::size_t>(row)];
            armories_[g * kArmorySlots + static_cast<std::size_t>(kResVehicleSlot[row])] += held;
            gangs_[g].garage_vehicles += held;
            held = 0;
        }
    }
    // ROSTER-LINKS: his team's men lose both links (the lists' release 0x48D8F0
    // writes +0xC0 and +0xBC of each man). CHOICE: a man whose +0xBC alone names him (a
    // meeting or squad of his, not his team) drops it too; the +0x114 walk of the class
    // release (vt+0x108) was not read, and a head out of the gang answers for nobody.
    for (Entity& m : all) {
        if (m.crew_leader_index1 == i1) {
            m.crew_leader_index1 = 0;
            m.head_index1 = 0;
        }
        if (m.head_index1 == i1) m.head_index1 = 0;
    }
    // (S41's leftover): the class-28 release 0x4D93F0 (vt+0x108 of vtable 0x77EF60,
    // which every 0x6D87A0 arm calls after the list unlink): with his +0x150 bit 0 (posted)
    // and the cell at his +0x3E / +0x3F a type 1..10 cell whose occupier is he, vt+0xAC(his
    // +0x74) installs his command: the gang keeps the cell, hosted (0x525710's class-30 arm).
    // Only class 28 has that release: a lieutenant / boss (class 31, 0x48D500) and the other
    // classes write no cell, and the front leaves the gang with him (R4 B2's reading:
    // retail counts a business for a gang through its occupier).
    const bool class28 = e.raw_tag == 28 && e.type_index != 31;   // person_class 28
    if (grid_)
        for (Cell& c : grid_->cells_mutable())
            if (c.runner_entity == i1) {
                c.runner_entity = 0;
                if (class28 && c.type >= 1 && c.type <= 10 &&
                    c.runner_gang == static_cast<int>(g))
                    set_gang_host(*grid_, c, static_cast<int>(g));   // the follow-up only
                else
                    set_gang_host(*grid_, c, -1);   // S36: the teardown arm's claim step
            }
    if (g < gangs_.size()) {
        if (gangs_[g].accountant_index1 == i1) gangs_[g].accountant_index1 = 0;
        if (gangs_[g].attorney_index1 == i1) gangs_[g].attorney_index1 = 0;
    }
    lieutenant_areas_.erase(i1);
    e.gang = -1;
    e.wage = 0;
    e.crew_leader_index1 = 0;
    e.head_index1 = 0;
    // The release callback's tail. A man held (+0x84 bit 7: the
    // recode's `arrested`, set by the arrest and the kidnap escorts) runs 0x668AD0 once
    // his +0x74 is cleared: the hood's 0x6F9300 @0x6F9573-@0x6F9584 (after +0x84's low
    // five bits := 15), the accountant's 0x4C0A20 and the lawyer's 0x760170 L161-L163
    // (faction bits kept). A class-28 man (0x4D93F0) and a lieutenant or boss (0x48D500)
    // reach 0x6F9300 through a hood copy that keeps +0x40 and +0x84 (0x4613E0 /
    // 0x5A18C0) and not the fate bits. A dead hood is deleted at 0x6F9300 L141-L144
    // before the read of +0x84 (freed memory): not ported, the hook skips him.
    if (e.arrested && (e.alive || e.raw_tag != 29)) {
        const int faction = (e.raw_tag == 26 || e.raw_tag == 27) ? static_cast<int>(g) : 15;
        const std::vector<std::uint32_t> co = justice_.held_man_released(i1, faction, entities_);
        // L404-L470: each employed suspect of the event it ended on loses bit 7 first (so
        // his own callback does not run 0x668AD0 again), leaves his gang through 0x40819D
        // and the reserve. His faction bits come back in retail; the recode keeps one gang
        // field, as at the verdict's release (0x485030 L247-L250, JusticeSystem).
        for (const std::uint32_t s1 : co) {
            Entity& s = all[s1 - 1];
            if (s.gang < 0) continue;
            s.arrested = false;
            release_gang_member(s1 - 1, true);
            reserve_list_.erase(std::remove(reserve_list_.begin(), reserve_list_.end(), s1),
                                reserve_list_.end());
        }
    }
}

int World::res_weapon_price(int kind) {
    // City words 4769..4774 = 3000, 2000, 750, 750, 100, 500.
    static constexpr int kPrice[kResKinds] = {3000, 2000, 750, 750, 100, 500};
    return (kind >= 0 && kind < kResKinds) ? kPrice[kind] : 0;
}

int World::res_vehicle_price(int row) {
    // City words 4775..4777 = 3000, 3000, 5000.
    static constexpr int kPrice[kResVehicleRows] = {3000, 3000, 5000};
    return (row >= 0 && row < kResVehicleRows) ? kPrice[row] : 0;
}

int World::res_weapon_pool(std::size_t g, int kind) const {
    const int s = res_gang_weapon_slot(kind);
    return s < 0 ? 0 : armory(g)[s];
}

int World::res_vehicle_pool(std::size_t g, int row) const {
    if (row < 0 || row >= kResVehicleRows) return 0;
    return armory(g)[kResVehicleSlot[row]];
}

int World::res_person_weapons(std::uint32_t index1, int kind) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size() || kind < 0 || kind >= kResKinds)
        return 0;
    return all[index1 - 1].lt_armory[static_cast<std::size_t>(
        res_person_weapon_slot(kind))];
}

int World::res_person_vehicles(std::uint32_t index1, int row) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size() || row < 0 ||
        row >= kResVehicleRows)
        return 0;
    return all[index1 - 1].lt_vehicles[static_cast<std::size_t>(row)];
}

bool World::res_apply(int cmd, std::uint32_t index1, int item,
                      std::int64_t price) {
    auto& all = entities_.all_mutable();
    if (index1 == 0 || index1 > all.size()) return false;
    Entity& p = all[index1 - 1];
    if (p.kind != EntityKind::Person || p.gang < 0 ||
        static_cast<std::size_t>(p.gang) >= gangs_.size())
        return false;
    const std::size_t g = static_cast<std::size_t>(p.gang);
    if (armories_.size() < (g + 1) * kArmorySlots) return false;
    GangDef& gang = gangs_[g];
    const bool weapon = cmd >= 27 && cmd <= 30;
    if (weapon ? (item < 0 || item >= kResKinds)
               : (item < 0 || item >= kResVehicleRows))
        return false;
    std::int32_t& held =
        weapon ? p.lt_armory[static_cast<std::size_t>(res_person_weapon_slot(item))]
               : p.lt_vehicles[static_cast<std::size_t>(item)];
    std::int32_t& pool =
        armories_[g * kArmorySlots +
                  static_cast<std::size_t>(weapon ? res_gang_weapon_slot(item)
                                                  : kResVehicleSlot[item])];
    switch (cmd) {
        case 27:   // 0x683270 / 0x683530: the crew-head armory moves
            return give_weapon(index1, item);
        case 28:
            return take_weapon(index1, item);
        case 31:   // 0x683F10: the gang list's first of the class -> target
            if (pool <= 0) return false;
            --pool;
            ++held;
            if (gang.garage_vehicles > 0) --gang.garage_vehicles;
            return true;
        case 32:   // 0x6842B0: target list -> the gang list
            if (held <= 0) return false;
            --held;
            ++pool;
            ++gang.garage_vehicles;
            return true;
        case 29:   // 0x683800: cash -= price, person +1
        case 33:   // 0x684660: cash -= price, a new car/truck on the target
            if (price < 0 || gang.cash < price) return false;
            gang.cash -= price;
            ++held;
            return true;
        case 30:   // 0x683B40: person -1, cash += price
        case 34:   // 0x685CC0: one of the class off the target, cash += price
            if (held <= 0 || price < 0) return false;
            --held;
            gang.cash += price;
            return true;
        default:
            return false;
    }
}

// Weekly win/lose evaluation — Victory_EvaluateWeekly sub_666F40, ported as
// retail's ONE if/else chain: every win check precedes every loss
// check, so a same-week win beats a boss death / bankruptcy / conviction /
// rival mayor. Order (0x666F40): liveOpp == 0 -> 2; type 0: the human's
// +1228 mayor latch -> 3, +1256 > 2 -> 4; type 1 territory -> 6; type 3
// deadline power -> 7; type 2 money -> 5; then the boss's dead bits -> 8,
// treasury <= 0 -> 9, the +1229 conviction latch -> the 10/11 coin flip;
// then the typed rival losses 14/15/13 (types 1/3/2) or, type 0, a rival's
// mayor latch -> 12. Non-const: the conviction arm draws the retail rand().
Outcome World::evaluate_weekly_outcome() {
    if (gangs_.empty()) return Outcome::None;
    std::size_t human = 0;
    for (std::size_t g = 0; g < gangs_.size(); ++g)
        if (gangs_[g].human) { human = g; break; }

    // Per-gang weekly stats row: money, territory (blocks), manpower. The row
    // money is NOT the treasury: 0x43B370 writes the 0x6DD2A0 total-wealth
    // rating (the objectives text is "possess %s in assets"); the
    // bankrupt test below still reads the raw treasury +1300.
    const std::size_t n = gangs_.size();
    std::vector<std::int64_t> money(n, 0);
    std::vector<std::int64_t> territory(n, 0);
    std::vector<std::int64_t> manpower(n, 0);
    for (std::size_t g = 0; g < n; ++g) money[g] = gang_wealth_rating(g);
    // Manpower: the row's gang+1320 member count (0x6D8B80 — the
    // live roster: boss, specialists, hoods, lieutenant crews, owner teams)
    // minus the accountant and lawyer slots (0x43B370: +1160/+1164 each
    // -1). The old count took every Person ever tagged to the gang,
    // corpses included.
    const auto& people = entities_.all();
    for (const Entity& e : people) {
        if (e.gang >= 0 && static_cast<std::size_t>(e.gang) < n &&
            e.kind == EntityKind::Person && e.alive)
            ++manpower[static_cast<std::size_t>(e.gang)];
    }
    const auto retained = [&](std::uint32_t i1, std::size_t g) {
        return i1 > 0 && i1 <= people.size() && people[i1 - 1].alive &&
               people[i1 - 1].gang == static_cast<int>(g);
    };
    for (std::size_t g = 0; g < n; ++g) {
        if (retained(gangs_[g].accountant_index1, g)) --manpower[g];
        if (retained(gangs_[g].attorney_index1, g)) --manpower[g];
    }
    // Territory: per-block per-gang claim strengths (block+0x6A..D, mirrored by
    // gang grid B). Scene1 stock: 6/26/22/25 blocks.
    if (grid_) {
        for (std::size_t g = 0; g < n; ++g)
            territory[g] = grid_->claimed_blocks(static_cast<int>(g));
    }

    // liveOpp (0x666F40 L57-109): an enabled rival (city+524+g)
    // counts only while at least ONE side's stance byte (gang+1211+idx,
    // GangDef::stance) is non-zero — i.e. not a mutual Alliance. Mutual
    // allies are no opposition: Scene1's opening (gangs 0-2 allied, all at
    // War with gang 3) wins Eliminate Competition once gang 3 falls with
    // both alliances standing. Gangs past the 4-slot stance book (the
    // recode's lifted gang limit) carry no stance bytes and always count.
    const auto mutual_allies = [&](std::size_t a, std::size_t b) {
        return a < 4 && b < 4 &&
               gangs_[a].stance[b] == kStanceAlliance &&
               gangs_[b].stance[a] == kStanceAlliance;
    };
    int live_opp = 0;
    for (std::size_t g = 0; g < n; ++g)
        if (g != human && gangs_[g].active && !mutual_allies(g, human))
            ++live_opp;
    // ---- the win checks ----------------------------------------------------
    if (live_opp == 0) return Outcome::WinEliminate;

    const int type = victory_.type;
    // Type 0 (the standard game): the human holding City Hall (+1228) and
    // the go-straight counter (+1256 > 2). Short-game types
    // 1/2/3 chase only their targets.
    if (type == 0) {
        if (politics_.mayor_gang >= 0 &&
            static_cast<std::size_t>(politics_.mayor_gang) == human)
            return Outcome::WinMayor;
        if (straight_weeks_ > 2) return Outcome::WinStraight;
    }
    if (type == 1 && victory_.target_blocks > 0 &&
        territory[human] >= victory_.target_blocks)
        return Outcome::WinTerritory;
    // Type 3 power: money below $20M, else 20M * territory * manpower — a
    // 32-bit product (0x666F40 @0x66711F `imul eax,[edi+28h]; imul eax,
    // 1312D00h; cdq`: it wraps, then sign-extends), compared as 64-bit.
    // The win needs STRICTLY the greatest power; the loss needs a
    // rival strictly above — so a tie at the top is NO outcome (the
    // deadline is `week == target`, the game simply runs on).
    const bool deadline = type == 3 && victory_.target_weeks > 0 &&
                          static_cast<int>(week_) == victory_.target_weeks;
    bool greatest = true;   // human strictly above every rival
    bool outranked = false; // some rival strictly above the human
    if (deadline) {
        std::vector<std::int64_t> power(n, 0);
        for (std::size_t g = 0; g < n; ++g) {
            const auto m = static_cast<std::int32_t>(money[g]);
            power[g] = m < 20000000
                           ? m
                           : static_cast<std::int32_t>(
                                 20000000u *
                                 static_cast<std::uint32_t>(territory[g]) *
                                 static_cast<std::uint32_t>(manpower[g]));
        }
        for (std::size_t g = 0; g < n; ++g) {
            if (g == human) continue;
            if (power[g] >= power[human]) greatest = false;
            if (power[g] > power[human]) outranked = true;
        }
        if (greatest) return Outcome::WinPower;
    }
    if (type == 2 && victory_.target_assets > 0 &&
        money[human] >= victory_.target_assets)
        return Outcome::WinMoney;

    // ---- the boss fates (any type) -----------------------------------------
    // Killed: the human command's dead bits (+0x24 & 0x38000000).
    if (human_boss_index1_ > 0 &&
        human_boss_index1_ <= entities_.all().size() &&
        !entities_.all()[human_boss_index1_ - 1].alive)
        return Outcome::LoseKilled;
    // Bankrupt: the raw treasury (+1300 <= 0), not the rating.
    if (gangs_[human].cash <= 0 && week_ > 0) return Outcome::LoseBankrupt;
    // The +1229 conviction latch ends the game with retail's coin
    // flip `((rand() & 1) == 0) + 10` — an even draw is the chair (11), an
    // odd one prison (10). One main-stream draw, only when this arm is
    // reached (the chain above returned first otherwise). boss_chair_ is the
    // legacy pre-flip latch (old saves) and rides the same arm.
    if (boss_convicted_ || boss_chair_)
        return (rng_->next_u32() & 1u) == 0 ? Outcome::LoseChair
                                            : Outcome::LosePrison;

    // ---- the rival losses ----------------------------------------------------
    if (type != 0) {
        if (type == 1 && victory_.target_blocks > 0) {
            for (std::size_t g = 0; g < n; ++g)
                if (g != human && territory[g] >= victory_.target_blocks)
                    return Outcome::LoseTerritory;
        }
        if (deadline && outranked) return Outcome::LosePower;
        if (type == 2 && victory_.target_assets > 0) {
            for (std::size_t g = 0; g < n; ++g)
                if (g != human && money[g] >= victory_.target_assets)
                    return Outcome::LoseMoney;
        }
        return Outcome::None;
    }
    // Type 0: a rival's +1228 mayor latch -> LoseElection (12; the human
    // need not have campaigned). Retail scans three FIXED
    // slots per human index: h0 {1,2,3}, h1 {0,2,3}, h2 {0,1,2}, h3 {1,2,3}
    // (h2 and h3 read their own slot and never gang 3 / gang 0 — ported as
    // is; the own slot can't hold the latch here, WinMayor returned). Gangs
    // past the 4-slot book (the recode's lifted limit) all count.
    static constexpr std::size_t kMayorScan[4][3] = {
        {1, 2, 3}, {0, 2, 3}, {0, 1, 2}, {1, 2, 3}};
    const int mg = politics_.mayor_gang;
    if (mg >= 0 && static_cast<std::size_t>(mg) != human) {
        bool scanned = static_cast<std::size_t>(mg) >= 4 || human >= 4;
        for (std::size_t k = 0; k < 3 && !scanned && human < 4; ++k)
            if (kMayorScan[human][k] == static_cast<std::size_t>(mg))
                scanned = true;
        if (scanned) return Outcome::LoseElection;
    }
    return Outcome::None;
}

// Weekly economy commit (a first cut of Game_WeeklyEconomicCommit sub_65FA00):
// evaluate every legal business (master cells only, so multi-tile businesses count
// once) at its block's land value, sum city income/costs into the Last Week report.
// CC/NumberPresent come from the economics record (table values; the original's
// weekly capacity drift + churn adjust them at runtime — later increment). Demolition
// / land-value churn / illegal income / gang crediting also land in later increments;
// this establishes the weekly money flow + report.
void World::run_weekly_economy() {
    last_week_ = WeeklyReport{};
    last_week_.week = week_;
    if (!economy_ || !grid_ || !econ_state_) return;

    // NOTE: the finance core snapshots the report rows at the levy;
    // the ledger block itself closes at the END of the rollover (0x6D6860 /
    // 0x6D6070 from the post-rollover driver 0x7669D0 — roll_one_week's
    // tail), so postings made after the finance core (works drains, depot
    // sales) stay on this week's report and go unlevied.

    // 1. Market-demand drift (Game_WeeklyEconomicCommit step 6 runs the drift first).
    weekly_capacity_drift(*econ_state_, *rng_);

    // 2. The block walk (Block_WeeklyBusinessChurn 0x5511A0, x fastest): per
    // block — Lot timers, then per cell in engine order the develop switch,
    // the legal money tick (0x626DC0 via weekly_master_money), the premises
    // tick (0x6EC580 via weekly_premises_cell) and the demolition check,
    // then the LV rescale. Money runs INSIDE the walk so block N's
    // demolitions/NP changes are visible to block N+1's ticks (05 D5).
    last_week_.gang_net.assign(gangs_.size(), 0);
    ChurnMoneyHooks hooks;
    hooks.master_money = [this](Cell& c) { return weekly_master_money(c); };
    hooks.premises_money = [this](Cell& c) { weekly_premises_cell(c); };
    weekly_lot_churn(*grid_, *econ_state_, *rng_, &fire_.registry(*grid_),
                     &hooks);
    // The booked Sell settles AFTER the money walk. That final tick earns
    // NOTHING: the booking's window bit 0x40 trips 0x627A20's `& 0xE0` early-out
    // (BusinessContext::window_gated), so the business pays its bill and the sale
    // re-prices on that -cost week. FLAG-100: the sale is the pass 0x6654C0
    // (rollover L376); the Shut Down's raze is the block pass's tail (weekly_raze_pass,
    // after the cell weeklies).
    weekly_sale_pass();
    // (16b): owned soup kitchens go "through the
    // model" as a pure running-cost sink (charity weekly 0x55F270; the
    // authored Economics comment: "Soup kitchens only go through the model
    // if owned by a gang leader" — all income columns 0). Books like the
    // gang-run legal cells: cost out of the treasury, +0x4F0 lane.
    for (Cell& c : grid_->cells_mutable()) charity_weekly_cell(c);
    last_week_.net = last_week_.gross_income - last_week_.running_costs;
}

// The charity weekly 0x55F270's money arms: under a works count (vt+0xC0 != 0,
// @0x55F35D) it runs the works stanza only (the recode's weekly_works_pass); the running
// cost `+0x514 += vt+0x108` is its count-0 arm (vt+0x108 @0x55F49D). The recode charged it
// every week.
void World::charity_weekly_cell(Cell& c) {
    if (c.works_weeks != 0) return;
    charity_cost_cell(c, /*report=*/true);
}

// One owned soup kitchen's weekly cost (the charity weekly 0x55F270's else arm,
// `+0x514 += vt+0x108`). `report` false: the settle's first tick.
void World::charity_cost_cell(Cell& c, bool report) {
    if (!economy_ || !grid_ || c.type != 7 || c.runner_gang < 0) return;
    if (static_cast<std::size_t>(c.runner_gang) >= gangs_.size()) return;
    const int cost = economy_->charity_weekly_cost(
        grid_->charity_subkind(c.fine_col, c.fine_row), c.land_value);
    if (cost <= 0) return;
    const auto g = static_cast<std::size_t>(c.runner_gang);
    gangs_[g].cash -= cost;
    gangs_[g].ledger.legal_income -= cost;
    if (!report) return;
    last_week_.running_costs += cost;
    if (g < last_week_.gang_net.size())
        last_week_.gang_net[g] -= cost;
}

// FLAG-100: the flag step every cell weekly runs (the gang branches of 0x6272B0
// @0x62753D, 0x6ED000 @0x6ED28D, 0x52D330 @0x52D65C, 0x55F270 @0x55F4B0, and the base
// weekly 0x527640 @0x527825 their other branches fall to): with the
// operational bit 0x100 the window bit 0x40 clears, without it 0x40 is set (0x627A20's
// 0xE0 early-out: the cell earns nothing); 0x400 always clears. 0x200 (the sale hook
// 0x6D8E60) is taken by weekly_sale_pass (0x6654C0), 0x80 by weekly_raze_pass.
void World::cell_weekly_flags(Cell& c) {
    std::uint16_t f = c.order_flags;
    f = (f & 0x100) != 0 ? static_cast<std::uint16_t>(f & ~0x40u)
                         : static_cast<std::uint16_t>(f | 0x40u);
    c.order_flags = static_cast<std::uint16_t>(f & ~0x400u);
}

bool World::debug_run_master_money(Cell& c) {
    if (!economy_ || !econ_state_) return false;
    if (last_week_.gang_net.size() < gangs_.size())
        last_week_.gang_net.resize(gangs_.size(), 0);
    return weekly_master_money(c);
}

// The city-wide ownership census Stats_OwnershipCensus 0x669390
// (0x65FA00 weekly step 29, after the gang finance cores and the FBI weekly;
// also run by the city setup 0x654C50). It ZEROES every record's per-gang
// owned word (+0x70+2g) and recounts it over the map: per master cell the
// record the cell type maps to (types 3/5 the business kind, 6 the grp4
// warehouse record city[626], 7 the charity record city[628] + sub-kind),
// counted for gang g when the occupier (vt+0xA8) IS gang g's GangCommand
// (tag 30) or a tag-28 person whose gang (+0x74) is g. The 0x627C50 cost
// reads the count as its Market Share index (owned-1, clamped), so the
// factor follows the gang's live holdings — it was never applied (no
// BusinessContext set owner_slot). Reductions: the recode's gang-hosted
// cells carry runner_gang (a stationed runner is a member of that gang),
// so the host gang is the runner's gang when one stands there, else
// runner_gang; the census's illegal-record words and its +0x78 racket
// counts are not recounted here (the illegal owned words keep their
// SetType 0x6EC500 +/-1 maintenance; nothing in the recode reads the
// racket count); types 1/8/9 (Lot, municipal, tenement records) have no
// recode cost reader and are skipped.
int World::cell_host_gang(const Cell& c) const {
    if (c.runner_entity > 0 && c.runner_entity <= entities_.size()) {
        const Entity& r = entities_.all()[c.runner_entity - 1];
        if (r.alive && r.gang >= 0 && r.gang < 4) return r.gang;
    }
    return (c.runner_gang >= 0 && c.runner_gang < 4) ? c.runner_gang : -1;
}

void World::run_ownership_census() {
    if (!grid_ || !econ_state_) return;
    auto& recs = econ_state_->records;
    for (auto& r : recs) r.owned_per_gang = {};
    const int wh = static_cast<int>(econ_state_->group_starts[4]);
    const int ch = static_cast<int>(econ_state_->group_starts[5]);
    for (const Cell& c : grid_->cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const int g = cell_host_gang(c);
        if (g < 0) continue;
        int k = -1;
        if (c.is_business()) {
            k = c.biz_kind;
        } else if (c.type == 6) {
            k = wh;
        } else if (c.type == 7) {
            const int sub = grid_->charity_subkind(c.fine_col, c.fine_row);
            if (sub >= 0) k = ch + sub;
        }
        if (k < 0 || static_cast<std::size_t>(k) >= recs.size()) continue;
        ++recs[static_cast<std::size_t>(k)]
              .owned_per_gang[static_cast<std::size_t>(g)];
    }
}

// Weekly legal-business money tick for one unlinked type-3/9 master —
// Business_WeeklyCollect 0x626DC0: profit posts to
// WHOEVER RUNS THE CELL — tag-28 runner persons bank into their till with
// the skill efficiency; gang-run cells without a stationed runner (HQ
// buildings, closed-shell buys) compute gross 0 and post -runningCost
// straight to the gang; civilian-run cells accrue the cell TILL (negative
// till clamps to 0 and closes the shop 8 weeks). Returns false while the
// closure/works timer counts down (the tick "did not run" — the churn's
// demolition test is gated on it).
bool World::weekly_master_money(Cell& cell, bool report) {
    // NOTE: kind 128 (0x80) is a REAL Economics row ("Engineers") — the
    // NP==64*masters invariant counts it; vacancy is not a baked kind.
    if (!cell.is_business() || !economy_->valid_kind(cell.biz_kind))
        return true;   // 0x626DC0 kind-150 path: "ran", moved nothing
    if (cell.closed_weeks > 0) {
        --cell.closed_weeks;   // shut premises earn and cost nothing
        return false;
    }
    // Occupier gate (0x627A20 early-out / 0x627C50 ownerless-free): a
    // cell with NO occupier, NO runner and NO racket moves no money at
    // all. Stock scenes mark 100% of masters via the tag-15 occupiers;
    // this fires for cells that lose their shopkeeper at runtime.
    if (!cell.occupied && cell.runner_gang < 0 && cell.runner_entity == 0 &&
        cell.racket_gang < 0) {
        cell.biz_profit = 0;
        return true;
    }
    auto& ents = entities_.all_mutable();
    BusinessContext ctx;
    ctx.kind = cell.biz_kind;
    ctx.land_value = cell.land_value;
    ctx.scale = cell.biz_size;
    ctx.economy_strength = economy_strength_;
    ctx.stolen_stock = cell.biz_stock_stolen;
    ctx.cfeit_stock = cell.biz_stock_cfeit;
    // The works-state gate (0x627A20 vt+0xC8 / 0x627C50 IC drop) —
    // an order build (state 4) or a repair trades at -RC until the works
    // pass clears the state.
    ctx.works_active = cell.works_state != 0;
    // ...and its flag-window arm: a booked Shut Down / Sell sets the +0x38
    // window bit 6 (0x686610 / 0x686740), so the final money tick before the
    // settle earns nothing and pays the full bill.
    // A raid sets the same window (0x626620 `vt+0x88 |= 0x20`), so the
    // week's money tick earns nothing and the rollover clears the bit.
    ctx.window_gated = (cell.order_flags & 0xE0) != 0;   // FLAG-100: the bookings' bits
    // 0x627C50's Market Share factor for a tag-28 / tag-30 host —
    // indexed by the host gang's census count of this kind.
    ctx.owner_slot = cell_host_gang(cell);

    // Racket demand re-accrual (cell+0x60 weekly owed amount).
    if (cell.racket_gang >= 0 && cell.racket_level > 0) {
        const int prot =
            static_cast<std::size_t>(cell.biz_kind) < econ_state_->records.size()
                ? econ_state_->records[cell.biz_kind].protection
                : 20;
        const auto d = static_cast<std::uint32_t>(prot * cell.racket_level / 2);
        if (d > cell.biz_prot_demand) cell.biz_prot_demand = d;
    }
    // W19-8 (7.5): the racket-tier attitude drift is not here. It belongs to
    // the business master's weekly cell tick 0x6272B0 (vt+0x18, the rollover's 0x557A40
    // walk), once a week, not this money tick: keeper_racket_tier_drift.

    Entity* runner = nullptr;
    if (cell.runner_entity > 0 && cell.runner_entity <= ents.size()) {
        runner = &ents[cell.runner_entity - 1];
        // S41 (SHOP-VACATE): a dead manager stays the type-3/9 cell's occupier until the
        // rollover's cell weekly 0x6272B0 tears him down (weekly_dead_occupier_teardown,
        // after this money tick: 0x5511A0 runs before 0x557A40).
        if (!runner->alive) {
            runner = nullptr;
            if (cell.type != 3 && cell.type != 9) cell.runner_entity = 0;
        }
    }
    const bool gang_run = cell.runner_gang >= 0 &&
                          static_cast<std::size_t>(cell.runner_gang) < gangs_.size();
    if (runner) {
        // Runner efficiency (0x627A20: v9 = 20*(occ[181]+occ[175])/126+80 —
        // The Organisation +0xB5 and Business +0xAF bytes).
        ctx.manager_pct = 80 + 20 * (static_cast<int>(runner->organisation) +
                                     runner->business) / 126;
    }

    BusinessResult res = economy_->evaluate(ctx);
    // A cell that lost its occupier but still carries a racket
    // takes the 0x627A20 early-out (`!vt+0xA8(this)` -> income 0, before
    // any fencing) while 0x627C50 still charges RC + IC because the racket
    // word (vt+0xB0) is set — the till drains toward the 8-week closure.
    // (The racket-less occupier-less case returned above with no money.)
    if (!cell.occupied && cell.runner_gang < 0 && cell.runner_entity == 0) {
        res.income = 0;
        res.profit = -res.cost;
        res.stolen_left = cell.biz_stock_stolen;
        res.cfeit_left = cell.biz_stock_cfeit;
    }
    if (gang_run && !runner) {
        // Runner is the GangCommand (HQ building): gross forced 0
        // (0x627A20 line 36) — the gang eats the running cost.
        res.income = 0;
        res.profit = -res.cost;
    }
    cell.biz_stock_stolen = static_cast<std::uint16_t>(res.stolen_left);
    cell.biz_stock_cfeit = static_cast<std::uint16_t>(res.cfeit_left);
    if (report) {
        ++last_week_.businesses;
        last_week_.gross_income += res.income;
        last_week_.running_costs += res.cost;
    }
    cell.biz_profit = static_cast<std::int16_t>(res.profit);
    if (runner) {
        runner->till += res.profit;              // banks at the HQ later
        ++cell.biz_weeks_owned;
    } else if (gang_run) {
        const auto g = static_cast<std::size_t>(cell.runner_gang);
        gangs_[g].cash += res.profit;
        gangs_[g].ledger.legal_income += res.profit;   // +0x4F0 lane
        if (report && g < last_week_.gang_net.size()) last_week_.gang_net[g] += res.profit;
        ++cell.biz_weeks_owned;
    } else {
        cell.biz_till += res.profit;
        if (cell.biz_till < 0) {       // city-run: clamp + close 8 weeks
            cell.biz_till = 0;
            cell.closed_weeks = 8;
            set_vacant(cell, true);    // W6: vt+0xD8(1) (0x626DC0 @0x626EBD); the keeper stays
            if (cell.biz_trend > 0) --cell.biz_trend;
        } else {
            if (res.profit > 0 && cell.biz_trend < 15) {
                ++cell.biz_trend;
            } else if (res.profit < 0 && cell.biz_trend > 0) {
                --cell.biz_trend;
            }
            // (0x626DC0 civilian branch: a till that stays >= 0
            // reaches LABEL_9 `++this[45]`): every non-closing civilian week
            // counts on the +0x5A weeks word too, not only the runner/gang
            // paths.
            ++cell.biz_weeks_owned;
        }
    }
    return true;
}

// Weekly illegal-premises tick for ONE premises-bearing cell — the type-2
// branch of the block economy pass: setup/guard
// installments (§6.2), production stocks (§7, one step a week) with the
// cart-load dispatch, then the exact §4/§5 income/cost formulas with the
// §6.1 profit routing — front (tag 28) -> the stationed runner's cash box
// +0x134 (banked by the finance remit); HQ/hostless (tag 30) -> gang
// treasury + the +0x4F4 lane.
void World::weekly_premises_cell(Cell& cell, bool report) {
    if (!cell.premises || cell.premises->ill_type > 14) return;
    CellPremises& pr = *cell.premises;
    if (econ_state_->illegal_records.size() <=
        static_cast<std::size_t>(pr.ill_type))
        return;
    const auto& rec =
        econ_state_->illegal_records[static_cast<std::size_t>(pr.ill_type)];
    GangDef* owner = (pr.owner_gang >= 0 &&
                      static_cast<std::size_t>(pr.owner_gang) < gangs_.size())
                         ? &gangs_[static_cast<std::size_t>(pr.owner_gang)]
                         : nullptr;

    // Setup (status 4) / guard (1..3) countdown: pool/count installments
    // debit the owning gang's treasury each week (§6.2). Ledger routing
    // per the works machine (17 §1.3): new construction (status 4) hits
    // the setup lane +0x508, repairs/guards the protection lane +0x504.
    if (pr.count > 0) {
        const std::uint32_t inst = pr.pool / pr.count;
        if (owner) {
            owner->cash -= static_cast<std::int64_t>(inst);
            if (pr.status == 4)
                owner->ledger.setup_paid += static_cast<std::int64_t>(inst);
            else
                owner->ledger.protection_paid +=
                    static_cast<std::int64_t>(inst);
            if (report && inst > 0 && pr.owner_gang >= 0 &&
                static_cast<std::size_t>(pr.owner_gang) <
                    last_week_.gang_net.size())
                last_week_.gang_net[static_cast<std::size_t>(pr.owner_gang)] -=
                    static_cast<long>(inst);
        }
        pr.pool -= inst;
        --pr.count;
        if (pr.count == 0) {
            pr.status = 0;   // OPERATIONAL
            // FLAG-100: 0x6ED000's gang branch sets 0x100 at count 0 (the recode pays the
            // installments only with an owner; the count runs on that branch only).
            if (owner)
                cell.order_flags = static_cast<std::uint16_t>(cell.order_flags | 0x100);
        }
    }
    // FLAG-100: then the flag step (0x6ED000 @0x6ED28D on its gang branch, the
    // base weekly 0x527640 on the other): 0x100 ? clear 0x40 : set 0x40, clear 0x400.
    cell_weekly_flags(cell);

    // PREMISES-WEEKLY-RESTAMP: 0x6ED000 then tests the flag word it just stored
    // on its gang branch (the occupier vt+0xA8 a class 30 / 28, @0x6ED037-@0x6ED079):
    // with 0x200 (the booked Sell) it calls 0x6D8E60 (thunk 0x407482) and RETURNS
    // (@0x6ED2B7-@0x6ED2E9), skipping the whole tail below - the restamp, the FBI filing and
    // the production steps. The recode's sale itself is weekly_sale_pass (0x6654C0); the
    // money tick (0x6EC580, the churn's own call) is not part of 0x6ED000 and still runs.
    // The occupier resolves as in report_premises_to_fbi: a living stationed runner, else
    // the owner's command (class 30).
    bool gang_branch = false;
    if (cell.runner_entity > 0 && cell.runner_entity <= entities_.size() &&
        entities_.all()[cell.runner_entity - 1].alive) {
        const int tag = entities_.all()[cell.runner_entity - 1].raw_tag;
        gang_branch = tag == 30 || tag == 28;
    } else {
        gang_branch = owner != nullptr && owner->active;
    }
    const bool tail = !(gang_branch && (cell.order_flags & 0x200) != 0);

    // PREMISES-WEEKLY-RESTAMP: otherwise both branches meet at @0x6ED2FE and
    // 0x6EC950 re-bases +0x44 off the +0x56 / +0x58 cell (@0x6ED304) every week, the
    // stock HQs' authored 255 / 254 / 47 / 0 included - ahead of the FBI filing, which
    // reads the new byte (0x4F7750 @0x4F795C `mov cl, [esi+44h]` -> the case's +0x24), and
    // of the rollover's launder add (0x6CFB30's tail, rollover step 27, after this step-21
    // block walk; weekly_finance_pass runs after run_weekly_economy as well).
    if (tail) restamp_premises(cell);

    // The 0x6ED000 tail (@0x6ED309-0x6ED355) reports the premises
    // to the FBI (0x4F7750) every weekly tick it is operational and run by
    // a gang-rank occupier - before the press/still production below.
    if (tail) report_premises_to_fbi(cell);

    // Production stocks (types 2 Press / 8 Still), only while operational.
    // Staff skill s = front Organisation+Business bytes when hosted by a
    // kind-28 front (p3 §7 / 05 D9; the real +0xB5 / +0xAF
    // bytes), default 2 without a front.
    // FLAG-100: 0x6EC740 / 0x6EC640 also want the operational bit.
    if (tail && pr.status == 0 && (cell.order_flags & 0x100) != 0 &&
        (pr.ill_type == 2 || pr.ill_type == 8)) {
        int s = 2;
        if (cell.runner_entity > 0 &&
            cell.runner_entity <= entities_.size()) {
            const Entity& fr = entities_.all()[cell.runner_entity - 1];
            if (fr.alive)
                s = static_cast<int>(fr.organisation) + fr.business;
        }
        // One step per weekly call. 0x6EC740 / 0x6EC640 have one caller each
        // (thunks 0x408A49 / 0x407059, called only from 0x6ED000's tail), and 0x6ED000 is
        // the premises vt+0x18 run by the rollover's 0x557A40 block walk (0x65FA00 step 21)
        // and the settle 0x4CD2E0 - the call that also counts the set-up weeks down. The
        // recode's old 7 "daily" iterations had no retail caller.
        {
            if (pr.ill_type == 8) {
                const int cap = 1000 * rec.capacity;
                int v = pr.liquor + (10000 * s / 252 + 8000);
                pr.liquor = static_cast<std::uint16_t>(v > cap ? cap : v);
            } else {
                const int cap = 5 * (20 * rec.capacity);
                int v = pr.cfeit + ((1000 * s / 252 + 800) >> 1);
                pr.cfeit = static_cast<std::uint16_t>(v > cap ? cap : v);
            }
        }
        // The stock leaves through run_supply_flows (0x41A1D0, phase 8 of the
        // planning-end sequencer), not here; the production cap holds what
        // finds no outlet.
    }

    // Weekly money (§4 income / §5 costs / §6.1 routing). The host resolves
    // like vt+0xA8: a living stationed runner = the tag-28 front; anything
    // else (HQ buildings, gang-run cells without a runner, lost runners) is
    // tag-30/hostless — income forced 0 (§4 guards), the gang eats -costs.
    Entity* runner = nullptr;
    if (cell.runner_entity > 0 && cell.runner_entity <= entities_.size()) {
        runner = &entities_.all_mutable()[cell.runner_entity - 1];
        if (!runner->alive) runner = nullptr;
    }
    IllegalContext ic;
    ic.type = pr.ill_type;
    ic.land_value = cell.land_value;
    ic.size = pr.size;
    // (0x6ED5C0: `if (occ->kind == 28) { v7 = *(u16*)(occ+126);
    // v8 = 50*(occ[181]+occ[175])/126 + 80; } else { v8 = 100; v7 = 0; }`):
    // a front-hosted premises prices its staff skill off the front's
    // Organisation (+0xB5) + Business (+0xAF) bytes and adds the front's
    // own wage word (+0x7E, read as i16) as its takings (types other than
    // Press / Still / Office — the evaluator's gate). The recode's living
    // stationed runner is the tag-28 front (the hq_hosted test below).
    ic.skill = runner ? 50 * (static_cast<int>(runner->organisation) +
                              runner->business) / 126 + 80
                      : 100;
    ic.takings = runner ? static_cast<std::int16_t>(runner->wage) : 0;
    ic.front_owner = pr.owner_gang;
    ic.hq_hosted = runner == nullptr;
    ic.being_setup = pr.status != 0;
    if (pr.ill_type == 12) ic.liquor_stock = pr.liquor;
    const IllegalResult res = economy_->evaluate_illegal(ic);
    pr.income = static_cast<std::int16_t>(res.income);
    pr.costs = static_cast<std::int16_t>(res.cost);
    pr.profit = static_cast<std::int16_t>(res.profit);
    if (pr.ill_type == 12) pr.liquor = static_cast<std::uint16_t>(res.liquor_stock);
    if (res.profit < 0 && pr.trend > 0) --pr.trend;
    else if (res.profit > 0 && pr.trend < 16) ++pr.trend;
    pr.last_profit = pr.profit;

    if (report) {
        ++last_week_.premises;
        last_week_.illegal_income += res.income;
        last_week_.illegal_costs += res.cost;
    }
    if (runner) {
        // Front path (0x6EC580 tag 28): profit lands in the runner's cash
        // box +0x134 — signed, no clamp — and reaches the gang when the
        // finance remit banks the till (the old build orphaned this in the
        // cell till).
        runner->till += res.profit;
    } else if (owner) {
        owner->cash += res.profit;
        owner->ledger.illegal_income += res.profit;   // +0x4F4 lane
        if (report && static_cast<std::size_t>(pr.owner_gang) < last_week_.gang_net.size())
            last_week_.gang_net[static_cast<std::size_t>(pr.owner_gang)] +=
                res.profit;
    }
}

// The crowd dispatcher 0x41DB30 (thunk 0x404E1C) with its flush
// 0x41FA80 -> 0x618A20. N cases leave in crowds = (N + 31) >> 5 nodes of
// N / crowds cases (the remainder spread +1): each node is one depot supply
// contract plus one tag-12 walker that carries it from the provider to the
// consumer. The walker comes off the recycle list city+0x23C or is new (ctor
// 0x605EB0: sprite family {8, 16, 17, 18} by rand(0x21F) % 4). 0x618A20 puts
// him at the from-cell, sets errand kind 4 and sends him to the to-cell; on
// arrival he stands (0x6121F0 @0x612639) until the next dispatch takes him.
// The contract resolves at the next rollover's depot pass (0x41E260),
// wherever the walker has got to.
// Reductions: the recycle list is every live walker in store order (a week's
// dispatch runs once, after the depot pass, so all are free then); the
// generated city's ambient walkers (0x53B0A0) are not modelled, so the list
// starts empty; the from / to points are the nearest walkable cell of the
// ring, not the 0x408D2D route seat; the 0x40 / 0x20 claim bits are not kept.
void World::crowd_dispatch(int g, const Cell& from, const Cell& to,
                           std::uint8_t commodity, int cases, bool off_map,
                           std::size_t& recycle_cursor) {
    if (cases <= 0 || g < 0 || static_cast<std::size_t>(g) >= gangs_.size())
        return;
    const int crowds = (cases + 31) >> 5;
    const int share = cases / crowds;
    int rem = cases % crowds;
    const auto ring_point = [&](const Cell& c, int& oc, int& or_) {
        oc = c.fine_col;
        or_ = c.fine_row;
        if (movement_.walkable(oc, or_)) return true;
        for (int rad = 1; rad <= 2; ++rad)
            for (int dy = -rad; dy <= rad; ++dy)
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement_.walkable(c.fine_col + dx, c.fine_row + dy)) {
                        oc = c.fine_col + dx;
                        or_ = c.fine_row + dy;
                        return true;
                    }
                }
        return false;
    };
    for (int n = 0; n < crowds; ++n) {
        int size = share;
        if (rem > 0) {
            ++size;
            --rem;
        }
        SupplyContract sc;
        sc.commodity = commodity;
        sc.to_sale = off_map;
        sc.cases = static_cast<std::uint8_t>(size > 255 ? 255 : size);
        sc.col = to.fine_col;
        sc.row = to.fine_row;
        gangs_[static_cast<std::size_t>(g)].depot.contracts.push_back(sc);

        // The walker: the next live one on the recycle walk, else a new one.
        auto& all = entities_.all_mutable();
        std::size_t w = SIZE_MAX;
        for (; recycle_cursor < all.size(); ++recycle_cursor) {
            const Entity& e = all[recycle_cursor];
            if (e.kind == EntityKind::Person && e.raw_tag == 12 &&
                e.source_section == 0xFE && e.alive) {
                w = recycle_cursor++;
                break;
            }
        }
        int fc = 0, fr = 0, tc = 0, tr = 0;
        if (!ring_point(from, fc, fr) || !ring_point(to, tc, tr)) continue;
        if (w == SIZE_MAX) {
            static const std::uint16_t kFamily[4] = {8, 16, 17, 18};
            Entity e;
            e.id = 0xFFC00000u + static_cast<std::uint32_t>(entities_.id_size());
            e.kind = EntityKind::Person;
            e.raw_tag = 12;
            e.source_section = 0xFE;
            e.gang = -1;
            e.sprite_row = kFamily[rng_->next_u32() % 4];
            e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
            entities_.add(e);
            w = entities_.size() - 1;
            recycle_cursor = entities_.size();   // the walk stays past it
        }
        Entity& wk = entities_.all_mutable()[w];
        movement_.ensure_agent(w);
        movement_.cancel_goto(w);
        wk.fine_col = static_cast<std::uint16_t>(fc);
        wk.fine_row = static_cast<std::uint16_t>(fr);
        wk.sub_x = 48;
        wk.sub_y = 48;
        (void)movement_.order_goto(w, tc, tr);
    }
}

// 0x41A1D0 (thunk 0x401E29) for every gang, phase 8 of the
// planning-end sequencer 0x7669D0 (the AI's phases 4-7 are run_weekly_gang_ai,
// just before). The flows, in retail order:
//   0x41AC70  stills, then warehouses -> speakeasies (liquor, by crowd);
//   0x41BEA0  presses, then warehouses -> launder fronts (counterfeit, direct
//             units, no crowd);
//   0x41B8A0  warehouses -> fence fronts (stolen, direct units, no crowd);
//   0x41A980  stills -> warehouses (liquor, by crowd);
//   0x41D4F0  presses -> warehouses (counterfeit, by crowd).
// When demand beats supply each sink's grant is cap * supply / demand, the
// div remainder spread +1 from the first sink on. The sums use the ceiling
// getters (0x6ED9D0, 0x52CB30) and the walks the floor ones (0x6EDA10,
// 0x52CB50), as retail does. The export arm 0x41D830 / 0x41D930 / 0x41DA30
// has one caller, the order commit 0x48FF60, and is not reached from here.
void World::run_supply_flows() {
    if (!grid_ || !econ_state_) return;
    const data::EconState& econ = *econ_state_;
    std::size_t recycle = 0;
    for (std::size_t gi = 0; gi < gangs_.size() && gi < 4; ++gi) {
        if (!gangs_[gi].active) continue;
        const int g = static_cast<int>(gi);
        // 0x41FB70: operational, no works count, a host that is not tag 30.
        std::vector<Cell*> stills, presses, speakeasies, launder_prem;
        std::vector<Cell*> warehouses, legal;
        for (Cell& c : grid_->cells_mutable()) {
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) {
                if (c.type != 6 || c.runner_gang != g) continue;
            }
            // FLAG-100: 0x41FB70 tests the operational bit 0x100, state 0 and
            // a host that is not tag 30 (was: the works / closure timers for the bit).
            const bool op = (c.order_flags & 0x100) != 0;
            if (c.premises && c.premises->ill_type <= 14 &&
                c.premises->owner_gang == g && c.premises->status == 0 && op &&
                c.runner_entity > 0) {
                const int t = c.premises->ill_type;
                if (t == 8) stills.push_back(&c);
                if (t == 2) presses.push_back(&c);
                if (t == 12) speakeasies.push_back(&c);
                launder_prem.push_back(&c);
            } else if (c.type == 6 && c.runner_gang == g &&
                       c.runner_entity > 0 && op && c.works_state == 0) {
                warehouses.push_back(&c);
            } else if (c.is_business() && c.runner_gang == g &&
                       c.runner_entity > 0 && op && c.works_state == 0) {
                legal.push_back(&c);
            }
        }

        // ---- 0x41AC70: liquor to the speakeasies --------------------------
        {
            long supply = 0, demand = 0;
            for (Cell* c : stills) supply += (c->premises->liquor + 99) / 100;
            for (Cell* c : warehouses) supply += (c->biz_stock_liquor + 99) / 100;
            std::vector<std::pair<Cell*, int>> sinks;
            for (Cell* c : speakeasies) {
                const int cap = speakeasy_liquor_capacity(*c->premises, econ);
                if (cap <= 0) continue;
                sinks.push_back({c, cap});
                demand += cap;
            }
            if (demand > 0 && supply > 0) {
                long rem = demand > supply ? demand % supply : 0;
                for (auto& [c, cap] : sinks) {
                    if (demand > supply) {
                        cap = static_cast<int>(cap * supply / demand);
                        if (rem > 0) {
                            ++cap;
                            --rem;
                        }
                    }
                }
                std::size_t si = 0, wi = 0;
                for (auto& [sink, need] : sinks) {
                    for (; need > 0 && si < stills.size();) {
                        CellPremises& pr = *stills[si]->premises;
                        const int have = pr.liquor / 100;
                        if (have == 0) { ++si; continue; }
                        const int take = std::min(have, need);
                        crowd_dispatch(g, *stills[si], *sink, 0, take, false, recycle);
                        pr.liquor = static_cast<std::uint16_t>(pr.liquor - 100 * take);
                        need -= take;
                    }
                    for (; need > 0 && wi < warehouses.size();) {
                        Cell& w = *warehouses[wi];
                        const int have = w.biz_stock_liquor / 100;
                        if (have == 0) { ++wi; continue; }
                        const int take = std::min(have, need);
                        crowd_dispatch(g, w, *sink, 0, take, false, recycle);
                        w.biz_stock_liquor =
                            static_cast<std::uint16_t>(w.biz_stock_liquor - 100 * take);
                        need -= take;
                    }
                }
            }
        }

        // ---- 0x41BEA0: counterfeit to the launder fronts, direct units -----
        {
            long supply = 0, demand = 0;
            for (Cell* c : presses) supply += c->premises->cfeit;
            for (Cell* c : warehouses) supply += c->biz_stock_cfeit;
            std::vector<std::pair<std::uint16_t*, int>> sinks;
            for (Cell* c : launder_prem) {
                const auto& rec = econ.illegal_records[static_cast<std::size_t>(
                    c->premises->ill_type)];
                if (!rec.counterfeit || !rec.consumer) continue;   // 0x6EE0F0
                const int cap = 100 * rec.capacity - c->premises->cfeit;
                if (cap <= 0) continue;
                sinks.push_back({&c->premises->cfeit, cap});
                demand += cap;
            }
            for (Cell* c : legal) {
                if (static_cast<std::size_t>(c->biz_kind) >= econ.records.size())
                    continue;
                const auto& rec = econ.records[static_cast<std::size_t>(c->biz_kind)];
                if (!rec.cfeit) continue;   // 0x628BD0
                const int cap = 100 * rec.capacity - c->biz_stock_cfeit;
                if (cap <= 0) continue;
                sinks.push_back({&c->biz_stock_cfeit, cap});
                demand += cap;
            }
            if (demand > 0 && supply > 0) {
                long rem = demand > supply ? demand % supply : 0;
                for (auto& [stock, need] : sinks) {
                    if (demand > supply) {
                        need = static_cast<int>(supply * need / demand);
                        if (rem > 0) {
                            ++need;
                            --rem;
                        }
                    }
                    for (Cell* c : presses) {
                        if (need <= 0) break;
                        const int take = std::min<int>(need, c->premises->cfeit);
                        c->premises->cfeit =
                            static_cast<std::uint16_t>(c->premises->cfeit - take);
                        *stock = static_cast<std::uint16_t>(*stock + take);
                        need -= take;
                    }
                    for (Cell* c : warehouses) {
                        if (need <= 0) break;
                        const int take = std::min<int>(need, c->biz_stock_cfeit);
                        c->biz_stock_cfeit =
                            static_cast<std::uint16_t>(c->biz_stock_cfeit - take);
                        *stock = static_cast<std::uint16_t>(*stock + take);
                        need -= take;
                    }
                }
            }
        }

        // ---- 0x41B8A0: stolen goods to the fence fronts, direct units ------
        for (Cell* c : legal) {
            if (static_cast<std::size_t>(c->biz_kind) >= econ.records.size()) continue;
            const auto& rec = econ.records[static_cast<std::size_t>(c->biz_kind)];
            if (!rec.stolen) continue;   // 0x628910
            int need = 1000 * rec.capacity -
                       (rec.liquor ? 100 * ((c->biz_stock_liquor + 99) / 100) +
                                         c->biz_stock_stolen
                                   : c->biz_stock_stolen);
            for (Cell* w : warehouses) {
                if (need <= 0) break;
                const int take = std::min<int>(need, w->biz_stock_stolen);
                w->biz_stock_stolen =
                    static_cast<std::uint16_t>(w->biz_stock_stolen - take);
                c->biz_stock_stolen =
                    static_cast<std::uint16_t>(c->biz_stock_stolen + take);
                need -= take;
            }
        }

        // ---- 0x41A980 / 0x41D4F0: what is left goes to the warehouses -------
        const auto to_warehouses = [&](std::vector<Cell*>& sources, bool liquor) {
            std::size_t wi = 0;
            int room = -1;
            for (Cell* src : sources) {
                std::uint16_t& stock =
                    liquor ? src->premises->liquor : src->premises->cfeit;
                int have = stock / 100;
                while (have > 0 && wi < warehouses.size()) {
                    Cell& w = *warehouses[wi];
                    if (room < 0)
                        room = warehouse_capacity(w, liquor ? 0 : 2, econ);
                    if (room <= 0) {
                        ++wi;
                        room = -1;
                        continue;
                    }
                    const int take = std::min(have, room);
                    crowd_dispatch(g, *src, w, liquor ? 0 : 2, take, false, recycle);
                    stock = static_cast<std::uint16_t>(stock - 100 * take);
                    have -= take;
                    room -= take;
                }
            }
        };
        to_warehouses(stills, true);
        to_warehouses(presses, false);
    }
}

// ---- strategic AI (the full-tree staged reduction) --

// The total-wealth rating Gang_ComputeTotalPower 0x6DD2A0 (thunk 0x404DE5;
// 05 §9.2; 11.5): v1 = the treasury +1300 RAW (never clamped —
// retired the old >= 0 clamp), plus vt+0xE0(gangIdx) / 0x406E88 over
// the four building lists the weekly rebuild 0x6E0890 refills from the
// cells at the top of every rollover (0x65FA00 L423-430, before the
// L798 stats row reads this rating). Its arms keep a master whose occupier
// is the gang's tag-28 manager (+0x74 == the command) or the command
// itself (tag 30), whose works state (vt+0xC8) is not 3, whose vt+0x88
// bit 7 (the booked shutdown) is clear and whose +0x34 timer (vt+0xB8) is
// 0; type 5 (the HQ) and type 4 have no arm, racket-only cells go to +0x21C.
//  (a) +0x1DC, types 3/9: vt+0xE0 = 0x626CA0 in all three business vtables
//      (off_780AC0 / off_77E140 / off_77FF68) — works 3 -> the block's
//      empty-land quote 0x527530 (unreachable for a listed cell); else the
//      cell +0x28 bit-4 flag (vt+0xDC = 0x527520) ? the 0x627DE0 asset value
//      : 6/5 of it. Every occupier install clears that flag (0x525710 tail
//      @L690; the 0x4CC8F0 buy sets it, then installs the buyer's command
//      through vt+0xAC = 0x626F90 -> 0x525710) and every stock-scene master
//      ships it clear (pack byte 0 bit 4; only Lots carry it), so a listed
//      master adds 6/5 x its asset value (the flag is read, Cell::vacant). A recode front (a premises riding
//      a business master — the lot_churn overlay) is retail's type-2 cell:
//      the premises replaced the business in its slot (0x556110 case 2), so
//      it counts under (b) only.
//  (b) +0x1FC, type 2: 0x406E88 -> 0x6ED5A0 = `push 0Fh; call 0x408E1D`
//      with ecx = the premises (0x6DD2A0 @0x6DD48A): 0x527530 on the
//      premises cell, its block's empty-land quote 6*ELC/5 (the staged form
//      added the setup cost).
//  (c) +0x23C, type 6 (warehouses, off_77F8B0): vt+0xE0 = 0x52C8D0, the
//      premises quote on the same (clear) flag.
//  (d) +0x25C, type 7 (charities, off_77FAC8): vt+0xE0 = 0x55EBF0, the small
//      premises quote on the same (clear) flag.
//  (e) the weapon power sum(count x price)/2 per slot (the gang armory
//      +812..+832 over the city price words +0x2542..); the members' own
//      weapons (+0x184..+0x198) and the vehicle terms (tag 12 -> word
//      4776, tag 13 -> 4775/4777 by +0x164, each /2) ride the same
//      gang-level armory stock in the recode.
// Computed from the live cells (= the rebuilt lists at the rollover; a
// mid-week reader can differ from retail's week-old lists). ONE number with
// every retail consumer: the weekly stats row money (0x43B370 -> the
// 0x666F40 money/power targets), the go-straight $250k gate (0x761B00), the
// HoF wealth term (0x667DA0) + its +1244 high-water, the paper's wealth
// ladder (0x59C1B0) and the AI's stop-them-winning / task-25 power reads.
// (0x6DEB20, called by the ledger fill 0x51FA90). The factor and floor are
// the suspicion pass's; 0x6DEB20 keeps the accountant term at 2*skill/3 for every
// gang and multiplies back by the base, where the suspicion pass doubles.
std::int64_t World::gang_risky_money(std::size_t g) const {
    if (g >= gangs_.size() || g >= 4) return 0;
    if (justice_.fbi().pressure[g] <= 0) return 0;
    const GangDef& gd = gangs_[g];
    const GangLedger led = g < last_week_.gang_ledgers.size()
                               ? last_week_.gang_ledgers[g]
                               : GangLedger{};
    if (led.illegal_income < 0) return 0;
    int factor = 10;
    const int opp = opponents_ai();
    if (!gd.human) {
        if (opp == 2) factor = 14;
    } else if (opp == 0) {
        factor = 16;
    } else if (opp == 2) {
        factor = 8;
    }
    std::int64_t base = factor * led.legal_income / 10;
    if (base < 100) base = 100;
    int v2 = 0;
    const auto& all = entities().all();
    // A live accountant of this gang (as justice.cpp's own read of
    // the term), not whoever stands at a stale slot's index.
    const std::uint32_t a1 = gd.accountant_index1;
    if (specialist_live(g, a1)) v2 = 2 * all[a1 - 1].stealth / 3;
    if (v2 == 0) v2 = 1;
    const double r = (static_cast<double>(led.illegal_income / base) -
                      (static_cast<double>(v2) * 0.12 + 9.88)) *
                     static_cast<double>(base);
    const std::int64_t v = static_cast<std::int64_t>(r);
    return v < 0 ? 0 : v;
}

// 0x51FA90 tail: the pressure bands (0 / <=20 / <=40 / <=60 / more) then the
// suspicion word's: below 50 the row is None whatever the pressure said, and each
// higher band raises it to at least its level.
int World::gang_risk_level(std::size_t g) const {
    if (g >= gangs_.size() || g >= 4) return 0;
    const int f = justice_.fbi().pressure[g];
    int lvl = f == 0 ? 0 : f <= 20 ? 1 : f <= 40 ? 2 : f <= 60 ? 3 : 4;
    const int w = gangs_[g].fbi_suspicion;
    if (w <= 49) return 0;
    if (w > 199) return 4;
    const int floor_lvl = w > 149 ? 3 : w > 99 ? 2 : 1;
    return lvl < floor_lvl ? floor_lvl : lvl;
}

std::int64_t World::gang_wealth_rating(std::size_t g) const {
    if (g >= gangs_.size()) return 0;
    std::int64_t p = gangs_[g].cash;
    if (armories_.size() >= (g + 1) * kArmorySlots) {
        const std::int32_t* arm = &armories_[g * kArmorySlots];
        for (int s = 0; s < kArmorySlots; ++s)
            p += static_cast<std::int64_t>(arm[s]) * armory_price(s) / 2;
    }
    if (grid_ && economy_) {
        const int gi = static_cast<int>(g);
        for (const Cell& c : grid_->cells()) {
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            // 0x6E0890's shared arm gate.
            if (c.works_state == 3 || c.pending_disposal() == 1 ||
                c.closed_weeks != 0)
                continue;
            if (c.premises) {
                // (b) the premises list (type 2, or a recode front).
                if ((c.type == 2 || c.type == 3 || c.type == 9) &&
                    c.premises->owner_gang == gi)
                    p += economy_->quote_empty_land(c.land_value);
                continue;
            }
            if (c.runner_gang != gi) continue;
            if (c.type == 3 || c.type == 9) {
                // (a) the legal-business list.
                if (economy_->valid_kind(c.biz_kind)) {
                    // 0x626CA0: q on a vacant cell, else 6q / 5.
                    const std::int64_t q = sale_value_at(c.fine_col, c.fine_row);
                    p += c.vacant ? q : 6 * q / 5;
                }
            } else if (c.type == 6) {
                p += Economy::quote_premises(c.land_value, c.vacant);   // (c)
            } else if (c.type == 7) {
                p += Economy::quote_small_premises(c.land_value, c.vacant);  // (d)
            }
        }
    }
    return p;
}

// Gang_ComputePowerPercentages 0x6608E0 (066/006608E0.txt
// §8): per live gang own = min(cash/1000, 20000) + members (0x6D8B80: the
// command + specialists + the member lists = the gang's live persons) +
// territory/3 (0x4125C0 popcount of the +0x54C bitmap); share = 100*own /
// max(1, sum) into city+0x2598.. (dead gangs 0). Weekly step 38 of 0x65FA00
// (@0x660609, after the gang weeklies) and at scenario start (0x654C50
// @0x6565AE).
void World::compute_power_share() {
    std::array<std::int64_t, 4> own{};
    std::int64_t total = 0;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        if (!gangs_[g].active) continue;
        const std::int64_t cash = gangs_[g].cash;
        const std::int64_t clampcash = cash >= 20000000 ? 20000 : cash / 1000;
        const std::int64_t members = gang_list_strength(g);
        const int territory =
            grid_ ? grid_->claimed_blocks(static_cast<int>(g)) : 0;
        own[g] = clampcash + members + territory / 3;
        total += own[g];
    }
    if (total <= 0) total = 1;
    for (std::size_t g = 0; g < 4; ++g)
        power_share_[g] = static_cast<std::int32_t>(100 * own[g] / total);
}

// 0x6D8B80 walks the gang's own lists: the section-15 tag-28 owners stand on none
// of them (7.2: retail's live +0x528 reads 26 / 20 / 24 / 27 on Scene1,
// the s6-9 roster; the recode's gang code is on 10 / 8 / 11 / 15 more), so they are
// not counted. A member held at a station is still on his list until
// the verdict; a convicted one is not.
int World::gang_list_strength(std::size_t g) const {
    return gang_list_strength_of(entities_.all(), static_cast<int>(g));
}

// Per-gang vector form (the 0x6DD2A0 wealth rating) for the strategic AI.
std::vector<std::int64_t> World::gang_power_ratings() {
    const std::size_t n = gangs_.size();
    std::vector<std::int64_t> power(n, 0);
    for (std::size_t i = 0; i < n; ++i) power[i] = gang_wealth_rating(i);
    return power;
}

// ---- the newspaper's +1260 milestone generators ---------------------
namespace {
// The money string 0x5208C0 -> 0x6A3C50: "$%i" with ',' every three digits
// (a negative value reads "-$1,000").
std::string news_money(std::int64_t v) {
    const bool neg = v < 0;
    std::string digits = std::to_string(neg ? -v : v);
    std::string out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out.push_back(',');
        out.push_back(digits[i]);
    }
    return (neg ? "-$" : "$") + out;
}
}  // namespace

// The gang command's printed name: the generators' type-26..31 arm
// "%s `%s' %s" over vt+112 / vt+300 / vt+116 (first / nick / last), then
// their upper-casing loop (a-z and Latin-1 0xE0-0xF6 / 0xF8-0xFE lose 32).
// The authored s6-9 triple while the authored boss leads; a successor (or a
// generated city's boss) prints his id-keyed identity — the recode's
// convention, whose forename doubles as the nickname.
std::string World::news_command_name(std::size_t g) const {
    return news_command_name_of(
        g, g < gang_boss_index1_.size() ? gang_boss_index1_[g] : 0);
}

std::string World::news_command_name_of(std::size_t g,
                                        std::uint32_t b1) const {
    std::string first, nick, last;
    if (g < 4 && b1 != 0 && b1 == news_authored_boss1_[g] &&
        !(news_boss_names_[g][0].empty() && news_boss_names_[g][2].empty())) {
        first = news_boss_names_[g][0];
        nick = news_boss_names_[g][1];
        last = news_boss_names_[g][2];
    } else if (b1 > 0 && b1 <= entities_.all().size()) {
        PersonName pn;   // T1: retail's getters (0x59A510 reads case 3, the nickname)
        if (person_name_parts(names_, entities_.all()[b1 - 1], pn)) {
            first = pn.first;
            last = pn.sur;
            nick = pn.nick.empty() ? pn.first : pn.nick;
        } else {
            const std::string full =
                person_display_name(names_, entities_.all()[b1 - 1].id);
            const std::size_t sp = full.find(' ');
            first = sp == std::string::npos ? full : full.substr(0, sp);
            last = identity_surname(full);
            nick = first;
        }
    } else if (g < gangs_.size()) {
        first = gangs_[g].name;
    }
    std::string s = first + " `" + nick + "' " + last;
    for (char& ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if ((u >= 0x61 && u <= 0x7A) || (u >= 0xE0 && u <= 0xF6) ||
            (u >= 0xF8 && u != 0xFF))
            ch = static_cast<char>(u - 32);
    }
    return s;
}

// 0x596640's milestone run, in retail order (L285-289): MOBSTER
// TAKES CONTROL 0x59BE10, the wealth ladder 0x59C1B0, the weekly-take
// ladder 0x59C6B0, the army ladder 0x59CB10. Each runs only while the lead
// slot is still empty; for every gang whose command is not dead it ORs the
// newly crossed tier bits into gang+1260 (once per gang, ever) and prints
// the gang with the numerically greatest newly-crossed set — its highest
// new tier names the story. Inputs = this week's stats row (the 0x43B370
// territory / 0x6DD2A0 rating / +1320-minus-specialists manpower) and the
// week's +1264 + +1268 income.
//
// Ahead of the ladders 0x596640 walks the event book
// (L235-283): cat 20 -> BROKE! 0x59D0B0 ("%s DECLARED BANKRUPT!"), cat 19
// -> LOCAL WARLORD DEAD! 0x59CE50 ("%s SEIZES CONTROL OF EX-MOBSTERS
// EMPIRE!", the photo = the OLD command), cat 6 records with byte0 bit 7
// (0x43AB60: the dead person was a type-30 gang command) -> LOCAL WARLORD
// DEAD! 0x59A510 ("%s KILLED ON %s" off a building, else "%s DIES IN
// EXPLOSION / FIRE / GUNFIGHT ON %s" by the record's cause char, %s 2 =
// the death cell's row street city[1338 + row/5], 0x596490-cased then
// upper-cased). Each writes only into an empty slot, so the first record
// of the first non-empty category wins. Then LUCKY'S IN TOWN! 0x59BAF0
// (@0x5967F3, ahead of the ladders): for gang 0..3 the first
// member of the +0x27C recruit pool with +0x3C == 0, +0x3D == 0 and
// (+0x28 & 0x1E) == 0x1C (ethnic 14 = Hoods.xtx #1 Ian "Lucky"
// Livingstone) leads "LUCKY'S IN TOWN!" / "%s ENTICES TOP HITMAN TO JOIN
// GANG" (the gang command's name, upper-cased), photo = the matched
// person; empty slot only, no latch. The human gang's arm reads his list
// the AI gangs' lists are emptied by the recode's AI turn ahead of
// the paper, so their documented reduction reads "a roster member who joined
// during the week the paper closes" (Entity::joined_week). After the ladders and the app-side campaign / slam
// block: VICTIMS OF HATE! / the era fallback -> news_late_lead().
// Weekly step 39, the 0x5C4C20 top-6 rebuild over the four
// gang commands city[127..130] (core/sim/top_six.cpp has the walk).
void World::rebuild_top_six() {
    std::array<GangSpecials, 4> sp{};
    const std::size_t n = gangs_.size() < 4 ? gangs_.size() : 4;
    for (std::size_t g = 0; g < n; ++g) {
        sp[g].present = true;
        sp[g].accountant1 = gangs_[g].accountant_index1;
        sp[g].lawyer1 = gangs_[g].attorney_index1;
        sp[g].command1 = gang_boss_index1_[g];
    }
    top_six_ = top_six_rebuild(entities_.all(), sp);
}

void World::run_weekly_news_milestones() {
    news_lead_ = NewsLead{};
    news_lead_.week = week_;
    news_late_lead_ = NewsLead{};
    news_late_lead_.week = week_;
    const std::size_t n = gangs_.size() < 4 ? gangs_.size() : 4;
    const auto& people = entities_.all();
    std::array<std::int64_t, 4> territory{}, money{}, take{}, manpower{};
    for (std::size_t g = 0; g < n; ++g) {
        territory[g] = grid_ ? grid_->claimed_blocks(static_cast<int>(g)) : 0;
        money[g] = gang_wealth_rating(g);
        if (g < last_week_.gang_ledgers.size())
            take[g] = last_week_.gang_ledgers[g].legal_income +
                      last_week_.gang_ledgers[g].illegal_income;
    }
    for (const Entity& e : people)
        if (e.kind == EntityKind::Person && e.alive && e.gang >= 0 &&
            static_cast<std::size_t>(e.gang) < n)
            ++manpower[static_cast<std::size_t>(e.gang)];
    for (std::size_t g = 0; g < n; ++g) {
        const auto held = [&](std::uint32_t i1) {
            return i1 > 0 && i1 <= people.size() && people[i1 - 1].alive &&
                   people[i1 - 1].gang == static_cast<int>(g);
        };
        if (held(gangs_[g].accountant_index1)) --manpower[g];
        if (held(gangs_[g].attorney_index1)) --manpower[g];
    }
    // The command's dead bits: a dead designated boss skips the gang.
    const auto command_alive = [&](std::size_t g) {
        const std::uint32_t b1 = gang_boss_index1_[g];
        return b1 == 0 || (b1 <= people.size() && people[b1 - 1].alive);
    };
    // One generator: latch every live gang's newly crossed bits, pick the
    // greatest set (unsigned compare); -1 = nothing new anywhere.
    const auto pick = [&](auto bits_of, std::uint32_t& best) {
        int chosen = -1;
        best = 0;
        for (std::size_t g = 0; g < n; ++g) {
            if (!command_alive(g)) continue;
            const std::uint32_t newly = bits_of(g) & ~news_latch_[g];
            news_latch_[g] |= newly;
            if (best < newly) {
                best = newly;
                chosen = static_cast<int>(g);
            }
        }
        return chosen;
    };
    const auto lead = [&](int g, std::string head, std::string sub) {
        news_lead_.headline = std::move(head);
        news_lead_.subline = std::move(sub);
        news_lead_.subject_index1 = gang_boss_index1_[static_cast<std::size_t>(g)];
    };
    char buf[256];
    const auto upper = [](std::string s) {
        for (char& ch : s) {
            const auto u = static_cast<unsigned char>(ch);
            if ((u >= 0x61 && u <= 0x7A) || (u >= 0xE0 && u <= 0xF6) ||
                (u >= 0xF8 && u != 0xFF))
                ch = static_cast<char>(u - 32);
        }
        return s;
    };
    // Event book, cat 20 then cat 19 (rollover-local records the
    // succession pass booked), then the cat-6 command deaths.
    for (const std::uint8_t cat : {std::uint8_t{20}, std::uint8_t{19}})
        for (const NewsBookEntry& r : news_book_) {
            if (r.cat != cat || !news_lead_.empty()) continue;
            news_lead_.subject_index1 = r.subject1;
            if (cat == 20) {
                news_lead_.headline = "BROKE!";
                news_lead_.subline = upper(r.name) + " DECLARED BANKRUPT!";
            } else {
                news_lead_.headline = "LOCAL WARLORD DEAD!";
                news_lead_.subline =
                    upper(r.name) + " SEIZES CONTROL OF EX-MOBSTERS EMPIRE!";
            }
        }
    for (const DeathNote& d : telemetry_.wk_death_book) {
        if (!news_lead_.empty()) break;
        if (d.index1 == 0 || d.index1 > people.size()) continue;
        std::size_t cg = 4;
        for (std::size_t g = 0; g < 4; ++g)
            if (news_week_bosses_[g] == d.index1) cg = g;
        if (cg == 4) continue;   // byte0 >= 0: not a gang command
        const Entity& e = people[d.index1 - 1];
        const std::string who = upper(news_command_name_of(cg, d.index1));
        std::string street;
        if (grid_) {
            const auto& sh = grid_->street_names_horizontal();
            const std::size_t j = e.fine_row / 5u;
            if (j < sh.size()) street = upper(sh[j]);
        }
        const Cell* c = grid_ ? grid_->at(e.fine_col, e.fine_row) : nullptr;
        const int t = c ? static_cast<std::int8_t>(c->type) : 0;
        news_lead_.headline = "LOCAL WARLORD DEAD!";
        news_lead_.subject_index1 = d.index1;
        const char* fmt = "%s KILLED ON %s";
        if (t >= 1 && t < 11)
            fmt = d.cause == 0   ? "%s DIES IN EXPLOSION ON %s"
                  : d.cause == 1 ? "%s DIES IN FIRE ON %s"
                  : d.cause == 2 ? "%s DIES IN GUNFIGHT ON %s"
                                 : nullptr;   // LABEL_76: no sub-line
        if (fmt) {
            std::snprintf(buf, sizeof(buf), fmt, who.c_str(), street.c_str());
            news_lead_.subline = buf;
        }
    }
    // LUCKY'S IN TOWN! (0x59BAF0) — see the header. the
    // human gang's arm walks his +0x27C list in list order (the PERSONNEL list
    // 0x602230 walks the same playerGang+636) for the ethnic-14 /
    // 0 / 0 man and re-fires every paper while he is listed (no latch); the
    // photo is the matched person. (walked the recode's rolled pool.)
    // The AI gangs keep the joined-this-week reduction: their list is emptied
    // by the recode's AI turn, which runs in the rollover ahead of the paper.
    for (std::size_t g = 0; g < n && news_lead_.empty(); ++g) {
        if (gangs_[g].human) {
            for (const std::uint32_t i1 : recruit_lists_[g]) {
                if (i1 == 0 || i1 > people.size()) continue;
                const Entity& e = people[i1 - 1];
                if (e.kind != EntityKind::Person || e.ethnic != 14 || e.first_name != 0 ||
                    e.second_name != 0)
                    continue;
                news_lead_.headline = "LUCKY'S IN TOWN!";
                std::snprintf(buf, sizeof(buf),
                              "%s ENTICES TOP HITMAN TO JOIN GANG",
                              upper(news_command_name_of(
                                        g, gang_boss_index1_[g]))
                                  .c_str());
                news_lead_.subline = buf;
                news_lead_.subject_index1 = i1;
                break;
            }
            continue;
        }
        for (std::size_t i = 0; i < people.size(); ++i) {
            const Entity& e = people[i];
            if (e.kind != EntityKind::Person || !e.alive ||
                e.gang != static_cast<int>(g) || e.joined_week == 0 ||
                e.joined_week != week_)
                continue;
            if (e.first_name != 0 || e.second_name != 0 || e.ethnic != 14)
                continue;
            news_lead_.headline = "LUCKY'S IN TOWN!";
            std::snprintf(buf, sizeof(buf), "%s ENTICES TOP HITMAN TO JOIN GANG",
                          upper(news_command_name_of(
                                    g, gang_boss_index1_[g]))
                              .c_str());
            news_lead_.subline = buf;
            news_lead_.subject_index1 = static_cast<std::uint32_t>(i) + 1;
            break;
        }
    }
    // 1. MOBSTER TAKES CONTROL! (influence = 100 x territory / mgr[201], the
    //    city-block count — blocks zoned 1..18, computed once, else 1).
    if (news_lead_.empty()) {
        if (news_city_blocks_ == 0 && grid_) {
            const std::size_t blocks =
                static_cast<std::size_t>(grid_->width()) * grid_->height();
            for (std::size_t b = 0; b < blocks; ++b) {
                const std::uint32_t z = grid_->block_zone(b);
                if (z >= 1 && z <= 18) ++news_city_blocks_;
            }
        }
        const std::int64_t denom = news_city_blocks_ ? news_city_blocks_ : 1;
        std::array<std::int64_t, 4> pct{};
        for (std::size_t g = 0; g < n; ++g) pct[g] = 100 * territory[g] / denom;
        std::uint32_t best = 0;
        const int g = pick(
            [&](std::size_t k) {
                const std::int64_t v = pct[k];
                return (v >= 10 ? 1u : 0u) | (v >= 25 ? 2u : 0u) |
                       (v >= 50 ? 4u : 0u) | (v >= 75 ? 8u : 0u);
            },
            best);
        if (g >= 0) {
            const int v = (best & 8) ? 75 : (best & 4) ? 50 : (best & 2) ? 25 : 10;
            std::snprintf(buf, sizeof(buf),
                          "CITY HALL CLAIMS \"%s INFLUENCES %i%% OF CITY\"",
                          news_command_name(static_cast<std::size_t>(g)).c_str(),
                          v);
            lead(g, "MOBSTER TAKES CONTROL!", buf);
        }
    }
    // 2. The wealth ladder (the row money = the 0x6DD2A0 rating).
    if (news_lead_.empty()) {
        static constexpr std::int64_t kTier[7] = {
            100000, 250000, 500000, 1000000, 2500000, 5000000, 10000000};
        std::uint32_t best = 0;
        const int g = pick(
            [&](std::size_t k) {
                std::uint32_t b = 0;
                for (int t = 0; t < 7; ++t)
                    if (money[k] >= kTier[t]) b |= 0x10u << t;
                return b;
            },
            best);
        if (g >= 0) {
            std::int64_t v = 0;
            for (int t = 0; t < 7; ++t)
                if (best & (0x10u << t)) v = kTier[t];
            const std::string who =
                news_command_name(static_cast<std::size_t>(g));
            const std::string cash = news_money(v);
            if (v > 500000 && v >= 2500000) {
                std::snprintf(buf, sizeof(buf),
                              "FBI BELIEVE THAT \"%s HAS MADE MORE THAN %s\"",
                              who.c_str(), cash.c_str());
                lead(g, "ANOTHER MILLION!", buf);
            } else if (v > 500000) {
                std::snprintf(buf, sizeof(buf),
                              "FBI CERTAIN THAT \"%s HAS MADE %s FROM CRIME\"!",
                              who.c_str(), cash.c_str());
                lead(g, "MAKING A MILLION!", buf);
            } else {
                std::snprintf(buf, sizeof(buf),
                              "FBI CLAIM THAT \"%s HAS %s STASHED AWAY\"!",
                              who.c_str(), cash.c_str());
                lead(g, "THE GOOD LIFE!", buf);
            }
        }
    }
    // 3. The weekly-take ladder (+1264 + +1268, this week's income).
    if (news_lead_.empty()) {
        static constexpr std::int64_t kTier[7] = {
            10000, 25000, 50000, 100000, 250000, 500000, 1000000};
        std::uint32_t best = 0;
        const int g = pick(
            [&](std::size_t k) {
                std::uint32_t b = 0;
                for (int t = 0; t < 7; ++t)
                    if (take[k] >= kTier[t]) b |= 0x800u << t;
                return b;
            },
            best);
        if (g >= 0) {
            std::int64_t v = 0;
            for (int t = 0; t < 7; ++t)
                if (best & (0x800u << t)) v = kTier[t];
            std::snprintf(buf, sizeof(buf),
                          "FBI CLAIM THAT %s \"TAKES MORE THAN %s EACH WEEK\"",
                          news_command_name(static_cast<std::size_t>(g)).c_str(),
                          news_money(v).c_str());
            lead(g, "CRIME DOES NOT PAY?", buf);
        }
    }
    // 4. The army ladder (the row manpower).
    if (news_lead_.empty()) {
        std::uint32_t best = 0;
        const int g = pick(
            [&](std::size_t k) {
                return (manpower[k] >= 50 ? 0x40000u : 0u) |
                       (manpower[k] >= 75 ? 0x80000u : 0u) |
                       (manpower[k] >= 100 ? 0x100000u : 0u);
            },
            best);
        if (g >= 0) {
            const int v = (best & 0x100000u) ? 100 : (best & 0x80000u) ? 75 : 50;
            std::snprintf(buf, sizeof(buf),
                          "%s EMPLOYS %i HOODS TO MAINTAIN CONTROL!",
                          news_command_name(static_cast<std::size_t>(g)).c_str(),
                          v);
            lead(g, "MOBSTER'S PRIVATE ARMY!", buf);
        }
    }
    // The late pair (built only behind an empty lead): VICTIMS OF
    // HATE! 0x59D310 at >= 8 cat-6 records (@0x596FB0) with the first eight
    // records' portraits, else the era fallback 0x59D4A0.
    if (news_lead_.empty()) {
        const auto& book = telemetry_.wk_death_book;
        if (book.size() >= 8) {
            news_late_lead_.headline = "VICTIMS OF HATE!";
            news_late_lead_.subline = "THE LATEST DEATH TOLL IN THE GANG WARS";
            for (std::size_t i = 0; i < 8; ++i)
                news_late_lead_.photos.push_back(book[i].index1);
        }
        // Else: the era fallback closes the ladder at the week end, after
        // the generators between this run and it (close_front_page).
    }
    news_book_.clear();
}

bool World::news_press_masked(int fine_col, int fine_row) const {
    if (!grid_) return false;
    int human = -1;
    for (std::size_t g = 0; g < gangs_.size(); ++g)
        if (gangs_[g].human) { human = static_cast<int>(g); break; }
    const int bc = fine_col / 5, br = fine_row / 5;
    for (int y = br - 5; y <= br + 5; ++y)
        for (int x = bc - 5; x <= bc + 5; ++x) {
            if (x < 0 || y < 0) continue;
            const Cell* c = grid_->at(static_cast<std::uint32_t>(5 * x + 2),
                                      static_cast<std::uint32_t>(5 * y + 2));
            if (c && c->type == 7 && c->runner_gang >= 0 &&
                c->runner_gang != human)
                return true;
        }
    return false;
}

// 0x596640's lead-slot ladder, each generator only into an empty
// slot, in program order: the election result 0x599780 (@0x596698), the
// event-book + milestone lead (news_lead(), @0x5966E0..0x596815), the
// campaign pair 0x59AD30 / 0x59B270 (L319-374), the race begin 0x59B7B0
// (@0x596A5A), ROTTEN TO THE CORE! 0x59B9C0 (L376), MAYOR SLAMS THE MOB
// 0x599520 (@0x596BC7). Returns false when the slot is still empty.
bool World::front_page_ladder(const NewsDigest& d, NewsLead& out) const {
    const auto index1_ok = [&](std::uint32_t i1) {
        return i1 != 0 && i1 <= entities_.all().size();
    };
    if (d.election_result != 0) {
        // 0x599780's result pairs: the named person's photo.
        const int mg = politics_.mayor_gang;
        std::string who;
        if (d.election_result == 3 && d.result_person > 0) {
            who = news_person_nick_sur(d.result_person - 1);
            out.subject_index1 = d.result_person;
        } else if (mg >= 0) {
            const auto g = static_cast<std::size_t>(mg);
            const std::uint32_t b1 = designated_boss_index1(g);
            if (b1 > 0) who = news_person_nick_sur(b1 - 1);
            if (who.empty()) who = gangs_[g].name;
            out.subject_index1 = b1;
        }
        if (!index1_ok(out.subject_index1))
            out.subject_index1 = politics_.mayor_person_index1;
        if (d.election_result == 2) {
            out.headline = "MAYOR RE-ELECTED!";
            out.subline = who.empty() ? std::string("THE INCUMBENT ENTERS OFFICE "
                                                    "FOR FURTHER TERM!")
                                      : who + " ENTERS OFFICE FOR FURTHER TERM!";
        } else {
            out.headline = "NEW MAYOR IN OFFICE!";
            out.subline = who.empty()
                              ? std::string("ELECTED IN SENSATIONAL VICTORY!")
                              : who + " ELECTED IN SENSATIONAL VICTORY!";
        }
        return true;
    }
    if (!news_lead_.empty()) {
        out = news_lead_;
        out.photos.clear();
        return true;
    }
    if (!news_justice_lead_.empty()) {   // L290-318
        out = news_justice_lead_;
        return true;
    }
    if (const int cg = news_camp_lead_gang(d); cg >= 0) {
        // The gang command's upper-cased name, his photo (+15308).
        const auto g = static_cast<std::size_t>(cg);
        const bool in = (d.camp_in & (1u << g)) != 0;
        std::string who = news_command_display_name(g);
        for (char& ch : who) {
            const auto u = static_cast<unsigned char>(ch);
            if ((u >= 0x61 && u <= 0x7A) || (u >= 0xE0 && u <= 0xF6) ||
                (u >= 0xF8 && u != 0xFF))
                ch = static_cast<char>(u - 32);
        }
        out.headline = in ? "MOB BOSS RUNS FOR OFFICE" : "ONE LESS IN THE RACE!";
        out.subline = who + (in ? " EXPRESSES WISH \"TO SERVE THE NATION\""
                                : " STATES THAT \"NOW IS NOT THE TIME\"");
        out.subject_index1 = designated_boss_index1(g);
        return true;
    }
    if (d.race_begun != 0) {
        out.headline = d.race_begun == 2 ? "ELECTION CALLED AS MAYOR DIES!"
                                         : "IT'S ELECTION TIME!";
        out.subline = d.race_begun == 2 ? "TURMOIL FOLLOWS THE DEATH OF MAYOR!"
                                        : "THE RACE FOR OFFICE BEGINS!";
        return true;
    }
    if (news_fbi_dismissal()) {
        out.headline = "ROTTEN TO THE CORE!";
        out.subline = "FBI FIND \"CORRUPTION THROUGHOUT THE POLICE FORCE\"!";
        return true;
    }
    if (news_crackdown_target() != -2) {
        out.headline = "MAYOR SLAMS THE MOB";
        out.subline = "CITY HALL VOWS TO REMOVE \"CERTAIN UNDESIRABLES\"";
        return true;
    }
    return false;
}

bool World::news_front_slot_free() const {
    NewsLead unused;
    return !front_page_ladder(news_digest_.digest(), unused);
}

World::NewsLead World::compose_front_page(const NewsDigest& d) const {
    NewsLead out;
    out.week = week_;
    if (front_page_ladder(d, out)) return out;
    // The late pair: VICTIMS OF HATE! 0x59D310 (@0x596FB0) with its eight
    // photos, else the era fallback 0x59D4A0 (@0x597E65). The rollover has
    // drawn the era story into the late lead; a paper with no rollover
    // behind it (the opening paper, week 0) takes the text directly.
    return news_late_lead_.empty() ? news_era_lead(week_) : news_late_lead_;
}

// The paper 0x596640 runs at the week end, after the rollover. The
// week digest, then - only when every earlier generator left the +0x3BE8
// lead slot empty (@0x597E65) - the era fallback 0x59D4A0 draws `rand() & 7`
// on the shared stream (its week counter city[2405] is non-zero after the
// first rollover). The result is frozen: nothing recomputes it at print.
const std::vector<std::uint8_t>* World::lieutenant_area(
    std::uint32_t index1) const {
    const auto it = lieutenant_areas_.find(index1);
    return it == lieutenant_areas_.end() ? nullptr : &it->second;
}

int World::toggle_lieutenant_area(std::uint32_t index1, int bc0, int br0,
                                  int bc1, int br1) {
    const auto& all = entities_.all();
    if (!grid_ || index1 == 0 || index1 > all.size()) return 0;
    const Entity& e = all[index1 - 1];
    if (!e.alive || e.raw_tag != 28 || e.gang < 0 || e.gang > 3) return 0;
    const int bw = static_cast<int>(grid_->width());
    const int bh = static_cast<int>(grid_->height());
    std::vector<std::uint8_t>& mine = lieutenant_areas_[index1];
    mine.resize(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0);
    int moved = 0;
    for (int r = std::max(0, br0); r <= std::min(bh - 1, br1); ++r)
        for (int c = std::max(0, bc0); c <= std::min(bw - 1, bc1); ++c) {
            const std::size_t i = static_cast<std::size_t>(r) * bw +
                                  static_cast<std::size_t>(c);
            // @0x7561BD walks the gang's lieutenants, so only a live
            // lieutenant's grid holds a block. One who was shot, sacked or
            // demoted since no longer does (his 0x284 record is gone).
            bool taken = false;
            for (const auto& [other, grid] : lieutenant_areas_) {
                if (other == index1 || i >= grid.size() || !grid[i]) continue;
                if (other > 0 && other <= all.size() &&
                    all[other - 1].alive && all[other - 1].raw_tag == 28 &&
                    all[other - 1].gang == e.gang)
                    taken = true;
            }
            if (taken) continue;
            bool known = false;
            for (int fy = 0; fy < 5 && !known; ++fy)
                for (int fx = 0; fx < 5 && !known; ++fx) {
                    const Cell* cell = grid_->at(
                        static_cast<std::uint32_t>(5 * c + fx),
                        static_cast<std::uint32_t>(5 * r + fy));
                    known = cell && cell->known_to(e.gang);
                }
            if (!known) continue;
            mine[i] = mine[i] ? 0 : 1;
            ++moved;
        }
    return moved;
}

void World::close_front_page() {
    news_digest_.rollover(*this);
    run_weekly_news_justice();
    if (news_late_lead_.empty() && news_front_slot_free())
        news_late_lead_ = news_era_story(week_, rng_->next_u32() & 7u);
    news_front_page_ = compose_front_page(news_digest_.digest());
}

// Walk the police docket counting live bomb (kind 25) / murder (kind 26)
// records; the declaration fires iff bombings > 8 OR murders > 8, naming
// the gang with the STRICTLY maximal mayor hostility channel (ties ->
// nobody named; nor is a gang that is gone). The gate is the +0x14 bits 5-6 decay
// (L399-449 `& 0x60`): the records the closing week filed.
int World::news_crackdown_target() const {
    int bombs = 0, murders = 0;
    for (const CrimeEvent& c : justice_.crimes()) {
        if (c.owner != 0 || c.decay == 0) continue;   // police docket only
        if (c.order_type == 25) ++bombs;
        else if (c.order_type == 26) ++murders;
    }
    if (bombs <= 8 && murders <= 8) return -2;   // no declaration
    // B10 (0x599520 L43-74): the four slots' hostility bytes (0x403468), and
    // a gang only when its byte is strictly above the other three. The old scan
    // reset its best to "none" at a tie and then took the next gang as a new best,
    // so 50 / 50 / 20 named the gang with 20.
    const auto& ms = mayor_sentiment();
    int best = -1, top = -1;
    bool tied = false;
    for (std::size_t g = 0; g < 4; ++g) {
        const int v = ms.hostility[g];
        if (v > top) {
            top = v;
            best = static_cast<int>(g);
            tied = false;
        } else if (v == top) {
            tied = true;
        }
    }
    if (tied || best < 0) return -1;   // story without a named gang
    // L76: the name is city[127 + g]'s; a command that is gone prints none.
    const auto b = static_cast<std::size_t>(best);
    if (b >= gangs_.size() || !gangs_[b].active) return -1;
    return best;
}

// 0x59B9C0: the four gangs' lawyers' employed-police books (gang+1164
// lawyer +216) summed; > 100 posts the dismissal story and, into an empty
// lead slot, ROTTEN TO THE CORE!.
bool World::news_fbi_dismissal() const {
    int employed = 0;
    for (std::size_t g = 0; g < 4 && g < gangs_.size(); ++g)
        if (specialist_live(g, gangs_[g].attorney_index1))
            employed += politics_.employed_police[g];
    return employed > 100;
}

int World::news_camp_lead_gang(const NewsDigest& d) {
    for (int g = 0; g < 4; ++g)
        if (((d.camp_in | d.camp_out) >> g) & 1u) return g;
    return -1;
}

std::string World::news_person_nick_sur(std::size_t ent_idx) const {
    const auto& all = entities_.all();
    if (ent_idx >= all.size()) return {};
    const Entity& e = all[ent_idx];
    if (e.raw_tag == 31 && e.gang >= 0 &&
        static_cast<std::size_t>(e.gang) < gangs_.size() &&
        designated_boss_index1(static_cast<std::size_t>(e.gang)) ==
            static_cast<std::uint32_t>(ent_idx) + 1) {
        std::string n = gangs_[static_cast<std::size_t>(e.gang)].name;
        for (const std::string suf : {"'s Team", "' Team"}) {
            if (n.size() > suf.size() &&
                n.compare(n.size() - suf.size(), suf.size(), suf) == 0) {
                n.resize(n.size() - suf.size());
                break;
            }
        }
        if (!n.empty()) return n;
    }
    PersonName pn;   // T1: retail's getters
    if (!names_ || !person_name_parts(names_, e, pn) || pn.first.empty()) return {};
    const std::string& nk = pn.nick.empty() ? pn.first : pn.nick;   // 0x461AF0 nicks[+0x70]
    if (pn.sur.empty()) return "\"" + nk + "\"";
    return "\"" + nk + "\" " + pn.sur;
}

namespace {
// 0x59D4A0's eight era pairs, in its `rand() & 7` switch order.
constexpr const char* kEra[8][2] = {
        {"GANG WARFARE \"SET TO RISE\"!",
         "WARNING OF FUTURE CONFLICTS FROM OFFICIALS"},
        {"THE WAVE ACROSS AMERICA!",
         "ORGANIZED CRIME SWEEPS FROM COAST TO COAST!"},
        {"THE WOMEN OF AMERICA MARCH!",
         "THE WOMEN OF THE NATION ENFORCE DRY LEGISLATION!"},
        {"DRY STATES \"MOST AT RISK\"!",
         "WASHINGTON WARNS OF THE TIDE OF CRIME"},
        {"VIOLENCE ACROSS THE NATION!",
         "NO CITY IS LEFT UNSCATHED FROM THE EFFECTS OF THE BOOTLEGGERS"},
        {"DRY WORKERS WORK BETTER",
         "INDUSTRIALISTS URGE FOR FURTHER CRACKDOWNS"},
        {"DEATH FOR SALE!",
         "EXCISE OFFICERS WARN OF PERILS OF BUYING ILLEGAL ALCOHOL"},
        {"CRIME IN AMERICA \"HAS DOUBLED\"!",
         "ILLEGAL LIQUOR HAS \"DOUBLED THE MOBSTERS IN EVERY CITY\"!"},
};
}  // namespace

World::NewsLead World::news_era_lead(std::uint32_t week) {
    if (week == 0) {
        NewsLead l;
        l.week = week;
        l.headline = "GANG WARFARE COMES TO TOWN!";
        l.subline = "CITY IN CORRUPTION SCANDAL AS PROHIBITION TAKES HOLD";
        return l;
    }
    return news_era_story(week, ((week * 2654435761u) >> 16) & 7u);
}

World::NewsLead World::news_era_story(std::uint32_t week, std::uint32_t pick) {
    NewsLead l;
    l.week = week;
    l.headline = kEra[pick & 7u][0];
    l.subline = kEra[pick & 7u][1];
    return l;
}

// §4.2 rival power & stop-them-winning (0x6D5D70), ported literally. ONE pass over every
// gang slot, self included, skipping
// a slot with no live gang object (the recode's `active`):
//   - perceived power (+0x594+4i): the city power SHARE city+0x2598 (0x6608E0
//   compute_power_share) -> calm rounding -> 10*p/blocks -> INTEGER stance scale
//     by MY stance toward that slot {0, 4p/10, 7p/10, p, 14p/10};
//   - running maxima of WEALTH (0x6DD2A0 = cash + property + equipment/2;
//     the same gang_power_ratings stand-in) and BLOCKS (0x4125C0 on the
//     slot's +0x54C territory) over every slot visited so far;
//   - the candidate v17 moves ONLY in three arms, each requiring the slot to
//     equal the running maximum: type 1 (my blocks < its blocks AND 60*
//     target/100 < its blocks), type 2 (same on wealth, @0x6D5F34..0x6D5F67)
//     and the $200k rule (my wealth < its AND its > 200000, @0x6D5FA2) —
//     so the LAST qualifying slot in order wins. The type-3 deadline and the
//     mayoral run only set marks in a local array nothing reads (v21) — the
//     old port treated both as triggers and picked the max PERCEIVED power;
//   - a candidate other than me books +200 on MY book through the raw add
//     0x5A2B10 (@0x6D600E), then the 106 floor.
void World::ai_stop_winner(std::size_t g) {
    GangDef& me = gangs_[g];
    const std::size_t n = gangs_.size();
    const std::vector<std::int64_t> power = gang_power_ratings();
    const std::int64_t my_wealth = power[g];   // 0x6DD2A0 wealth
    const int my_blocks =
        grid_ ? grid_->claimed_blocks(static_cast<int>(g)) : 0;
    std::int64_t max_wealth = -1;
    int max_blocks = -1;
    std::size_t cand = SIZE_MAX;
    for (std::size_t i = 0; i < n && i < 4; ++i) {
        if (!gangs_[i].active) { me.perceived_power[i] = 0; continue; }
        const int kb =
            grid_ ? grid_->claimed_blocks(static_cast<int>(i)) : 0;
        // The perceived power reads the city power SHARE city+0x2598
        // (0x6608E0, compute_power_share), not the wealth rating.
        std::int64_t p = power_share_[i];
        if (me.profile[0] > 0) p -= p % me.profile[0];   // calm rounding
        if (kb > 0) p = 10 * p / kb;   // big rivals dilute per-block power
        switch (me.stance[i]) {
            case kStancePeace: p = 4 * p / 10; break;
            case kStanceCeaseFire: p = 7 * p / 10; break;
            case kStanceAggression: break;
            case kStanceWar: p = 14 * p / 10; break;
            default: p = 0; break;   // Alliance and out-of-range bytes
        }
        me.perceived_power[i] = p;
        const std::int64_t wv = power[i];
        if (wv > max_wealth) max_wealth = wv;
        if (kb > max_blocks) max_blocks = kb;
        if (victory_.type == 1) {
            if (my_blocks < kb && 60 * victory_.target_blocks / 100 < kb &&
                kb == max_blocks)
                cand = i;
        } else if (victory_.type == 2) {
            if (my_wealth < wv && 60 * victory_.target_assets / 100 < wv &&
                wv == max_wealth)
                cand = i;
        }
        if (my_wealth < wv && wv > 200000 && wv == max_wealth) cand = i;
    }
    if (cand != SIZE_MAX && cand != g) {
        int h = me.hostility[cand] + 200;
        if (h > 255) h = 255;
        if (h < 106) h = 106;
        me.hostility[cand] = static_cast<std::uint8_t>(h);
    }
}

// §4.1 stance machine (0x6DD950) — the exact anchor/pressure/drift/noise
// formulas with the DIRECTION-ASYMMETRIC band smoothing: Passive-band (0)
// gangs escalate slow (delta/2) and relax fast (3*delta/2); Random-band (2)
// the reverse. there is NO "v17[0] indexing slip" —
// that was a Hex-Rays artefact. `ebp` starts at &v17[0] (@0x6DD987 `lea
// ebp,[esp+14h]`) and steps `add ebp,4` per rival (@0x6DDD3F, loop bound
// `cmp ebp,[esp+24h]`), so `[ebp+10h+var_10]` IS the current rival's gang
// pointer: the quiet-week ANCHOR reads the RIVAL's SELF slot
// rival.stance[rival] (@0x6DDADD/0x6DDAE4) and the counter-stance
// rival.stance[me] (@0x6DDB86/0x6DDB8F). The self slot is written only by
// the setup 0x6CBE10 (AI 122 -> Peace, human 188 -> Cease-fire) or the
// scenario's authored war[0] byte — so a quiet week can never hold War:
// (cur + 139)/2 against an AI rival, (cur + 172)/2 against the player.
void World::ai_stance_machine(std::size_t g) {
    GangDef& me = gangs_[g];
    static const int kAnchor[5] = {106, 139, 172, 205, 238};
    static const int kPeacePressure[5][5] = {
        {0, 16, 32, 64, 96},  {-8, 0, 16, 32, 64},   {-16, -8, 0, 16, 32},
        {-32, -16, -8, 0, 8}, {-64, -32, -16, -8, 0}};
    // SG5-06-TOMB (main's ruling): the rival loop skips only the
    // gang's own slot (`this[248] == v7` -> LABEL_71); there is no
    // enable-byte test (@0x6DD99D-0x6DD9A5: +0xF8 against the slot, jz
    // loc_6DDD3C), so the rows toward an eliminated (or never enabled) slot
    // keep moving and its noise draw is spent.
    for (std::size_t i = 0; i < gangs_.size() && i < 4; ++i) {
        if (i == g) continue;
        const int prev = me.hostility_snapshot[i];
        // The RAW entry hostility picks only the smoothing DIRECTION; the
        // smoothed value is stored through vmethod+0x68 (floor 106,
        // @0x6DDA4F) and RE-READ for the branch test, the ladder and the
        // decay value (@0x6DDA52..0x6DDAD6).  retires
        // the "exactness fix" that laddered on the raw value:
        // band-0 gangs DO halve a spike before laddering (prev 140 -> 170
        // stores 155 = Peace), and a +1 rise that smooths to 0 is a quiet
        // week (decay + pressure).
        const int cur0 = me.hostility[i];
        int delta = cur0 - prev;
        if (delta > 0) {   // escalating: band0 slow, band2 fast
            if (me.profile[6] == 0) delta /= 2;
            else if (me.profile[6] == 2) delta = delta * 3 / 2;
        } else {           // de-escalating: band0 fast, band2 slow
            if (me.profile[6] == 0) delta = delta * 3 / 2;
            else if (me.profile[6] == 2) delta /= 2;
        }
        int cur = prev + delta;
        if (cur < 106) cur = 106;                              // rival floor
        if (cur > 255) cur = 255;
        me.hostility[i] = static_cast<std::uint8_t>(cur);

        int bump = 0;
        if (cur <= prev) {   // not rising after smoothing: decay toward the
                             // RIVAL's self-slot anchor
            const std::uint8_t rs = gangs_[i].stance[i];
            const int v = (cur + kAnchor[rs > 4 ? 4 : rs]) / 2;
            me.stance[i] = v < 156   ? kStancePeace
                           : v < 189 ? kStanceCeaseFire
                           : v < 222 ? kStanceAggression
                                     : kStanceWar;
            const int their = gangs_[i].stance[g] > 4 ? 4 : gangs_[i].stance[g];
            bump = kPeacePressure[me.stance[i]][their];
        } else {             // rising: direct ladder on the STORED book
                             // (never Alliance)
            me.stance[i] = cur < 156   ? kStancePeace
                           : cur < 189 ? kStanceCeaseFire
                           : cur < 222 ? kStanceAggression
                                       : kStanceWar;
        }
        bump += (static_cast<int>(me.profile[4]) - 128) / 8;   // drift
        if (bump > 0) bump -= 2 * me.profile[0];               // calm damper
        if (me.profile[5])
            bump += static_cast<int>(rng_->next_u32() %
                                     static_cast<std::uint32_t>(
                                         (me.profile[5] >> 3) ? (me.profile[5] >> 3)
                                                              : 1)) -
                    (me.profile[5] >> 4);
        int h = me.hostility[i] + bump;
        if (h < 106) h = 106;
        if (h > 255) h = 255;
        me.hostility[i] = static_cast<std::uint8_t>(h);
        me.hostility_snapshot[i] = me.hostility[i];
        // Aggression value +0x4C7 (the tactical crew-size input).
        static const std::uint8_t kAggr[5] = {2, 7, 12, 17, 22};
        me.stance_aggr[i] = kAggr[me.stance[i] > 4 ? 4 : me.stance[i]];
        // Mirror into the diplomacy-page relations for display.
        const std::size_t n = gangs_.size();
        if (relations_.size() == n * n)
            relations_[g * n + i] = relation_display_code(me.stance[i]);
    }
}

// §7 weekly recruiting (0x6D7080): difficulty caps + pool cull, the hire
// loop's THREE OR-clauses (roster below target / retainers below income /
// wealth-vs-wages tolerance), the failure-mask skill-target branch, and the
// lieutenant quota (clamp(30% of the pool, 1..3) — promotions retag 29->28,
// the 0x6D5870 promotion path; the meeting system covers the in-field
// promote/demote cases). S23: the candidates are the gang's +0x27C list (the
// Recruit orders' accepted men); hires cost no treasury up-front — they debit
// the +0x518 AI budget exactly like retail's `funds -= wage` (the wage itself
// bills weekly through the payroll).
// S24: 0x6F9F60 (thunk 0x4042B4), ecx = the listed man, a2 = the gang's failed-kind mask
// +0x828. 0 under Intelligence +0x80 32. For each set bit: a kind outside its table sets the
// result to 1 (0 among them, 12 Explore, 15 Recruit); a tabled kind returns 1 at once when
// every skill +0xAC + i its word names reads 20 or more (1: 0x100; 2 / 6 / 9: 0x208; 14 / 23:
// 0x91; 18 / 19: 0x40; 20 / 26: 0xD0; 24: 0x152; 25: 0x20; 28: 0x1).
bool World::ai_hire_covers_failed_kind(const Entity& e, std::uint32_t mask) {
    if (e.intelligence < 32) return false;
    const auto sk = e.hood_skills();
    bool result = false;
    for (int i = 0; i < 32; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        std::uint16_t need = 0;
        switch (i) {
            case 1: need = 0x100; break;
            case 2: case 6: case 9: need = 0x208; break;
            case 14: case 23: need = 0x91; break;
            case 18: case 19: need = 0x40; break;
            case 20: case 26: need = 0xD0; break;
            case 24: need = 0x152; break;
            case 25: need = 0x20; break;
            case 28: need = 0x1; break;
            default: result = true; break;
        }
        if (need == 0) continue;
        bool all = true;
        for (std::size_t k = 0; k < 10; ++k)
            if (((need >> k) & 1u) != 0 && sk[k] < 20) all = false;
        if (all) return true;
    }
    return result;
}

void World::ai_recruit(std::size_t g) {
    GangDef& me = gangs_[g];
    const int opponents = victory_.opponents_ai;
    // Difficulty caps (0x6D7080 @L114-128): byte 0 -> 60, 1..3 -> 80; a
    // byte above 3 jumps PAST both the cap and the pool cull (LABEL_13 with
    // the hire flag still set) — hiring stays on, uncapped (the old
    // port returned, turning AI hiring off).
    const bool uncapped = opponents > 3;
    const int cap = uncapped ? (1 << 30) : (opponents == 0 ? 60 : 80);
    const int a = me.profile[1];
    const int target_members = 30 + a / 2;
    const int wage_divisor = 22 - a > 0 ? 22 - a : 1;
    long wages = 0;
    for (const Entity& e : entities_.all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag < 26 || e.raw_tag > 31) {
            if (e.source_section != 0xFF) continue;
        }
        if (e.custody) continue;   // the payroll bills on_map members
        wages += e.wage;
    }
    // S23: the gates read the gang's lists, not every man with its code
    // (the section-15 tag-28 owners stand on none). The roster clause (L268) reads +0x528,
    // 0x6D8B80's count cached at the rollover; the cap (L114-L128) and the skill arm's
    // `< 4` (L414) read +0x148, the pool on +0x13C, which 0x6D6DA0 has just refilled with
    // the teams' men: the strength less the command and the accountant / lawyer (0x6D8B80
    // L15-L18). A man held at a station stays listed until the verdict (kept).
    int strength = gang_list_strength(g);
    int pool_n = strength - 1 - (specialist_live(g, me.accountant_index1) ? 1 : 0) -
                 (specialist_live(g, me.attorney_index1) ? 1 : 0);
    // S23: the pool is the gang's +0x27C list, the men its Recruit orders
    // talked round since the last turn (0x4CF0A0 is the list's only writer). The staged
    // HQ spawn that stood in for it is gone: retail mints no hood here.
    // Entries that died, were taken in, or joined since are dropped first (the rollover's
    // 0x6D9F00 and Gang_PurgeDeadMembers 0x6DF710 drop the dead and the held).
    std::vector<std::uint32_t>& list = recruit_lists_[g & 3];
    {
        auto& all = entities_.all();
        std::vector<std::uint32_t> keep;
        for (const std::uint32_t i1 : list) {
            if (i1 == 0 || i1 > all.size()) continue;
            const Entity& e = all[i1 - 1];
            if (e.kind != EntityKind::Person || !e.alive || e.custody || e.arrested ||
                e.convicted || e.gang == static_cast<int>(g))
                continue;
            keep.push_back(i1);
        }
        list = std::move(keep);
    }
    // L111-L262: the difficulty cull keeps count / 2 (opponents 0) or 3 * count / 4
    // (1..3), taking from the tail while more than one is listed; a byte above 3 culls
    // nobody. The culled go back to the free agents (gang bits -> 15, L169-L173).
    if (!uncapped) {
        const std::size_t keep = opponents == 0 ? list.size() / 2 : 3 * list.size() / 4;
        while (list.size() > keep && list.size() > 1) {
            // S26: a culled man with no employer (+0x74 null) takes faction 15 and goes
            // back on the city's reserve city+0x124 (0x6D7080 L160-L173, 0x40829C).
            const std::uint32_t i1 = list.back();
            if (i1 > 0 && i1 <= entities_.all().size() && entities_.all()[i1 - 1].gang < 0)
                reserve_list_.push_back(i1);
            list.pop_back();
        }
    }
    // Last week's income (ledger snapshot) vs the standing wage bill —
    // clause 2 of the hire loop.
    const long long income =
        g < last_week_.gang_ledgers.size()
            ? last_week_.gang_ledgers[g].income_total()
            : 0;
    // The hire loop spends the +0x518 AI budget ("funds -=
    // person.wage" per hire; funds IS the budget slot the finance pass
    // refills weekly at (treasury - wages - purchases) x4/5 or /2).
    // S18: no budget gate. 0x6D7080's loop (L262-L300) hires while one
    // of its three clauses holds and only debits +0x518 (L292, L405, L492).
    std::int64_t& funds = me.ledger.ai_budget;
    // L114-L128: the cap is read once, before the loop (Block).
    if (pool_n >= cap) {
        me.failed_kinds = 0;   // mask consumed (0x6D7080 line 438)
        return;
    }
    // The movement layer's grid, as the spawn's ring scan set it (a hire is walked to
    // the week's muster).
    movement_.set_grid(grid_ ? &*grid_ : nullptr);
    auto& all = entities_.all_mutable();
    std::vector<std::uint32_t> rest;
    int hired = 0;
    for (const std::uint32_t i1 : list) {
        Entity& e = all[i1 - 1];
        const bool roster_low = strength < target_members;
        const bool retainers_ok = wages < income;
        const bool wealth_ok = me.cash / wage_divisor > wages;
        // S24 (0x6D7080 L268-L300): the three money clauses gate every hire; a listed man
        // with no employer is then hired only as a tag 29 with 0x6F9F60(him, +0x828) or the
        // pool +0x148 under 4 (L285-L286). The recode ORed that arm with the clauses, and
        // its `pay_level >= 2` gate on it has no counterpart in 0x6D7080 (dropped).
        // A man still on another gang's lists (+0x74 set) takes the release arm (L276-L284)
        // on the clauses alone.
        const bool money_ok = roster_low || retainers_ok || wealth_ok;
        const bool employed = e.gang >= 0 && e.gang != static_cast<int>(g);
        const bool skill_target =
            employed || ai_hire_covers_failed_kind(e, me.failed_kinds) || pool_n < 4;
        // L285 / L414: only a type-29 hood is hired here (tasks 39 / 53 take the 26 / 27s
        // from the list).
        if (e.raw_tag != 29 || !money_ok || !skill_target) {
            rest.push_back(i1);
            continue;
        }
        // L280-L282: a man still on another gang's lists is released first (0x40819D ->
        // 0x6D87A0).
        if (e.gang >= 0 && e.gang != static_cast<int>(g))
            release_gang_member(static_cast<std::size_t>(i1 - 1));
        // The hire register 0x6D8D10: gang into +0x84 (L26), home := the HQ (L29-L31),
        // the 0x460A20 quote (L32) and +0x7E := +0x9A (L34), his own gun into the gang's
        // stock and +0xC4 := 0 (L36-L60).
        e.gang = static_cast<int>(g);
        e.joined_week = week_ + 1;
        e.age_base = 100;            // S25: 0x6D8D10 L33 (@0x6D8D8B) +0x9D := 100
        e.wage_demand = static_cast<std::uint16_t>(wage_quote(e));
        e.wage = e.wage_demand;
        if (me.hq_col >= 0 && me.hq_row >= 0) {
            // S24: L28 sets his position to the HQ +0x2D0 (vt+0x04 with this + 720) before
            // the home bytes; the recode left the man where his list entry found him.
            e.fine_col = static_cast<std::uint16_t>(me.hq_col);
            e.fine_row = static_cast<std::uint16_t>(me.hq_row);
            e.sub_x = 48;
            e.sub_y = 48;
            e.home_col = static_cast<std::uint8_t>(me.hq_col);
            e.home_row = static_cast<std::uint8_t>(me.hq_row);
            e.has_home = true;
        }
        // Set down at the HQ, he is off whatever walk he was on (his agent
        // made fresh); nobody else's walk moves.
        movement_.reset_agent(static_cast<std::size_t>(i1 - 1));
        if (e.weapon != 0) {
            const int slot = gun_armory_slot(e.weapon);
            if (slot >= 0 && armories_.size() >= (g + 1) * kArmorySlots)
                ++armories_[g * kArmorySlots + static_cast<std::size_t>(slot)];
            e.weapon = 0;
        }
        // The retail hire debit (budget only, not treasury). It reads +0x7E after
        // the register at 0x6D7080 L302-L305 and before it at L418-L421; CHOICE:
        // the recode keeps no pool word, so it debits the wage the register set.
        funds -= e.wage;
        ++strength;   // +0x528 (L301); +0x148, which L286 reads, is not stepped here
        ++hired;
        wages += e.wage;
        sim_log("recruit: g%zu hired tag-%u at (%u,%u) wage %u", g,
                static_cast<unsigned>(e.raw_tag), e.fine_col, e.fine_row, e.wage);
    }
    list = std::move(rest);   // tasks 39 / 53 read what is left; the turn empties it
    me.failed_kinds = 0;   // mask consumed (0x6D7080 line 438)
    // Each hired man's walk was reset at his register (above); the rebind
    // that ran here reset every walker in the city (register_new_people).
    // The lieutenant quota (L436-L466) runs as ai_quota_lieutenants, after the
    // weekly recall, on the pool the planner drafts from.
}

// (39 x11 and 53 x10 in the 8-week
// runtime census) — tasks 39 Recruit Lawyer 0x676D60 (tag 27, slot +0x48C,
// latch strategy+0x49) and 53 Recruit Accountant 0x6768D0 (tag 26, slot
// +0x488, latch +0x4A; both cleared at each turn's start, 0x677DE0 @0x677DF1 /
// @0x677DF5):
//  1. the slot already filled -> done (L83);
//  2. walk the gang's +0x27C list for the profession tag (the walk @0x676DE8-@0x676ECA /
//     @0x67695C-@0x6769EC). Recruit Lawyer hires its first tag 27 iff `legal + illegal
//     income > wages + retainers` OR `treasury / 20 > wages` (L107 — the 0x6D7080 hire-loop
//     operands, read the same way ai_recruit reads them); Recruit Accountant hires its first
//     tag 26 with no money test (the hit arm @0x676BAC goes straight to the release). The
//     hire: release from the old employer (+0x74, 0x40819D -> 0x6D87A0), the register
//     0x6D8D10 (0x4059C0: gang, the HQ position, the 0x460A20 quote into +0x7E), funds
//     +0x518 -= +0x7E, slot := him (L200-L225);
//  3. a tag 27 too dear -> child 1 GainMoney {+8 = retainers} — the
//     recode's money branch runs every week anyway, nothing to plant;
//  4. none listed -> once per turn (the latch): mark every block holding
//     a specialist site — type 3 kind 70 Lawyers / type-8 Courthouse for
//     39, type 3 kind 0 or 67 for 53 (L227-236) — and batch ORDER 15
//     Recruiting over the marked blocks (0x402A8B, <= 10, crew 1).
// ON-SITE-HIRE (.1): the only source is +0x27C, which the Recruit sweep's
// accept fills (0x4CF0A0 L632-L720, off the reserve city+0x124). The recode's two stand-ins
// are gone: a gang member of the tag not in the slot (the member loop) and a free man of the
// tag on a site cell the gang knows ('s staged source; P3 unlinked him from the
// reserve as the accept would). The specialist's hire now runs the whole register
// (hire_register), which sets him down at the HQ (0x6D8D10 L28); the stand-in wrote the
// gang, quote and home only.
// Reductions (documented): the lawyer's L107 clause 1 adds the candidate's own 0x4607B0
// value to the wage bill 0x6D3B20, and clause 2 compares +0x4FC; the recode keeps
// ai_recruit's operands, so a tag 27 too dear makes every other one too dear, as the
// first-candidate test here reads it. The unlink from city+0x24 for a man whose +0x24 bits
// read 3 (L114-L217) is not modelled. The 0x609F40 road-exit gate on the marked sites is not
// ported; one order per marked block goes to its first site cell.
void World::ai_recruit_specialist(std::size_t g, std::uint8_t tag,
                                  std::vector<std::uint32_t>& recruit_sites) {
    if (!grid_ || g >= gangs_.size() || g >= 4) return;
    GangDef& me = gangs_[g];
    std::uint32_t& slot =
        tag == 27 ? me.attorney_index1 : me.accountant_index1;
    if (ai_specialist_live(slot)) return;
    const std::uint8_t latch_bit = tag == 27 ? 1u : 2u;
    auto& all = entities_.all_mutable();
    const int gi = static_cast<int>(g);
    std::size_t cand = SIZE_MAX;
    std::vector<std::uint32_t>& list = recruit_lists_[g & 3];
    for (auto it = list.begin(); it != list.end() && cand == SIZE_MAX; ++it) {
        if (*it == 0 || *it > all.size()) continue;
        const Entity& e = all[*it - 1];
        if (e.kind == EntityKind::Person && e.alive && !e.custody && !e.arrested &&
            e.raw_tag == tag && e.gang != gi)
            cand = *it - 1;
    }
    if (cand != SIZE_MAX) {
        if (tag == 27) {
            // The 0x6D7080 operands (ai_recruit): wages + retainers vs last week's
            // legal + illegal income; treasury / 20 vs the wage bill.
            long wages = 0;
            for (const Entity& e : all)
                if (e.kind == EntityKind::Person && e.alive && !e.custody && e.gang == gi)
                    wages += e.wage;
            const long long income =
                g < last_week_.gang_ledgers.size()
                    ? last_week_.gang_ledgers[g].income_total()
                    : 0;
            if (!(wages < income || me.cash / 20 > wages))
                return;   // child 1 GainMoney: the money branch
        }
        list.erase(std::remove(list.begin(), list.end(),
                               static_cast<std::uint32_t>(cand) + 1),
                   list.end());
        hire_register(cand, g);   // 0x40819D release + 0x4059C0 = 0x6D8D10
        Entity& e = entities_.all_mutable()[cand];
        me.ledger.ai_budget -= e.wage;   // funds +0x518 -= +0x7E (L221-L224)
        slot = static_cast<std::uint32_t>(cand) + 1;
        sim_log("specialist: g%zu hires listed tag-%u #%zu wage %u", g,
                static_cast<unsigned>(tag), cand, e.wage);
        return;
    }
    const auto site_of = [&](const Cell& c) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return false;
        if (c.type == 3)
            return tag == 27 ? c.biz_kind == 70
                             : (c.biz_kind == 0 || c.biz_kind == 67);
        return tag == 27 && c.type == 8 && c.civic_kind == 1;
    };
    if (me.ai_recruit_latch & latch_bit) return;   // once per turn (0x677DE0 clears it)
    me.ai_recruit_latch = static_cast<std::uint8_t>(me.ai_recruit_latch |
                                                    latch_bit);
    const std::size_t blocks = grid_->cell_count() / 25;
    std::size_t emitted = 0;
    for (std::size_t b = 0; b < blocks && emitted < 10; ++b)
        for (int sub = 0; sub < 25; ++sub) {
            const Cell& c = grid_->cells()[b * 25 + static_cast<std::size_t>(sub)];
            if (!site_of(c)) continue;
            recruit_sites.push_back(
                (static_cast<std::uint32_t>(c.fine_row) << 16) | c.fine_col);
            ++emitted;
            break;   // one order per marked block
        }
    sim_log("specialist: g%zu knows no tag-%u, batches %zu recruit order(s)",
            g, static_cast<unsigned>(tag), emitted);
}

// Task 45 Buy Weapons (0x4B76B0): pay for the unarmed first
// (unarmed x pistol price, affordability-split), then the 3x-rule
// rebalance once basics dominate: ratios vs (armed - basics) pick the
// deficient category at 25% (rifle) / 40% (tommy) / 15% (twin pistols).
// S22 (main's ruling on S21's read): the unarmed arm L125-L158 takes the
// money and writes no stock word. The writers that raise words 203..207 are the gang ctor
// 0x6CC190 L257, the lieutenant release 0x48D830 L28-41, the human's equip moves 0x683530 /
// 0x683680, this task's rebalance arm and the succession split 0x6D1410 L1126-1131, so the
// men stay unarmed and the gang pays again every week (C10: g1 / g3 lose a flat 5,500 /
// 8,900 a week). WITHDRAWN: the recode's PORTING DECISION (1), which added the bought
// pistols to arm[0], and the +0x340 block that spent the scheduling error -6's bumps as
// pistols (task 45 reads no word 208). Combat draws on the one stock as before.
// The rebalance writes stock[206] += 2 in ALL four branches (the write pointer Block = v2 + 206
// is never re-aimed, L83 / L96 / L119 — 03 §9.45 note) while the money follows the chosen
// branch's price.
// S28: the word map is the gun-code map (the hire 0x6D8D10 L39-L56, the
// dispatch arming 0x6DBFE0 L905-L960, cmd27 0x683270): 203 twin pistols (slot 7), 204 pistol
// (0), 205 shotgun (1), 206 rifle (6), 207 tommy (2); 208 (+0x340) is not read. The recode
// used the guess (203 armour arm[5], 204 pistol arm[0], 205 bomb arm[4], 206 tommy
// arm[2], 207 shotgun arm[1]), so the armed sum missed every rifle and twin pistol the hires
// brought in (0x6D8D10) and counted the bomb and +0x340 slots; the gang paid the pistol word
// for men who held guns. Prices: words 4769 + kind (res_weapon_price).
long long World::ai_buy_weapons(std::size_t g) {
    if (armories_.size() < (g + 1) * kArmorySlots) return 0;
    GangDef& me = gangs_[g];
    std::int32_t* arm = &armories_[g * kArmorySlots];
    // L53-L54: unarmed = 0x6D8B80 (thunk 0x40715D, the people on the gang's own lists) less
    // the five stocks 203..207.
    const long members = gang_list_strength(g);
    std::int32_t& w203 = arm[kArmoryTwinPistols];
    std::int32_t& w204 = arm[kArmoryPistol];
    std::int32_t& w205 = arm[kArmoryShotgun];
    std::int32_t& w206 = arm[kArmoryRifle];
    std::int32_t& w207 = arm[kArmoryTommy];
    const long armed = static_cast<long>(w205) + w204 + w203 + w207 + w206;
    const long unarmed = members - armed;
    // Retail debits funds AND wealth per buy (§9.45 "funds & wealth -=
    // price") — funds is the +0x518 AI budget, the solvency brake:
    // purchases stop when the weekly spend cap runs dry, not when the
    // treasury hits zero.
    std::int64_t& funds = me.ledger.ai_budget;
    // S21: the treasury and the budget, and no lane. 0x4B76B0 writes
    // v2[325] (+0x514) and v2[326] (+0x518) only (L82-L84, L95-L97, L117-L120,
    // L132-L134, L155-L156); +0x500's writers are the bribes 0x4DD6A0 / 0x75F940. So the
    // buy lowers neither the levy base nor the next budget (0x6CFB30 L1266-L1297).
    const auto spend = [&](long long cost) {
        me.cash -= cost;
        funds -= cost;
    };
    // (CHOICE, kept): every affordability read leaves the survival cushion in the
    // treasury (kAiPurchaseFloor). Retail's task reads only the budget +0x518.
    const std::int64_t spendable = me.cash - kAiPurchaseFloor;
    const auto floor_cap = [&](long long buy, long long price) {
        if (buy <= 0) return buy;   // nothing taken (L131's refund below the cushion is free)
        const long long cash_afford = spendable > 0 ? spendable / price : 0;
        return buy < cash_afford ? buy : cash_afford;
    };
    if (unarmed > 0) {
        const long long price = res_weapon_price(4);   // word 4773
        // L126-L129: cdq / idiv @0x4B774E, so the quotient truncates toward zero and a
        // negative budget gives a negative count (the "spend" returns the multiple).
        const long long can = funds / price;
        if (unarmed >= can) {
            // L131-L134: what the budget covers, then the GainMoney child for the whole
            // unarmed sum (L136-L148; the case-45 driver plants it).
            spend(price * floor_cap(can, price));
            return static_cast<long long>(unarmed) * price;
        }
        spend(price * floor_cap(unarmed, price));   // L154-L157
        return 0;
    }
    if (3 * w204 > armed) {   // L57: basic-heavy, rebalance
        // L59-L75: each ratio is 100 * stock / (armed - [204]), or 0 when that is not
        // positive, so an all-pistol armory reads 0 everywhere and takes the first branch.
        const long denom = armed - w204;
        const auto ratio = [&](long v) { return denom <= 0 ? 0 : 100 * v / denom; };
        int kind;
        if (ratio(w206) < 25) kind = 2;         // v31 = [206], word 4771 (L76)
        else if (ratio(w207) < 40) kind = 1;    // v30 = [207], word 4770 (L89)
        else if (ratio(w203) >= 15) kind = 3;   // v29 = [203], word 4772 (L102)
        else kind = 0;                          // word 4769 (L113)
        const long long cost = 2ll * res_weapon_price(kind);
        // L80 / L93 / L107 / L115: the buy needs cost < +0x518, strictly.
        if (cost >= funds || spendable < cost) return 0;
        w206 += 2;   // Block = v2 + 206 in every branch (L85 / L98 / L121)
        spend(cost);
    }
    return 0;
}

// Task 46 Buy Vehicles (0x4B79B0): gated on the
// need-vehicles flag (+0x58C, latched by scheduling error -3 with an empty
// garage). cheap/dear = the city price-table words [4775]/[4777] (3000 /
// 5000); at full funds a coin flip picks the model. The recode's garage is
// a count (+0x19C list size).
void World::ai_buy_vehicles(std::size_t g) {
    GangDef& me = gangs_[g];
    if (!me.need_vehicles) return;
    // cheap = word[4775] = armory slot 3 (sedan); dear = word[4777] = $5000.
    const long long kCheap = armory_price(3), kDear = 5000;
    // child 1 Gain Money analog: wait — funds is the +0x518 AI budget
    // (retail debits funds and wealth per §9.46; the budget brake is).
    // The buy leaves the treasury cushion in place.
    const std::int64_t spendable = me.cash - kAiPurchaseFloor;
    if (spendable < kCheap || me.ledger.ai_budget < kCheap) return;
    long long price = kCheap;
    if (spendable >= kDear && me.ledger.ai_budget >= kDear &&
        (rng_->next_u32() & 1))
        price = kDear;
    // S21: as task 45, the treasury and the budget only (0x4B79B0 L88-L89, L229-L230,
    // L249-L250); no lane.
    me.cash -= price;
    me.ledger.ai_budget -= price;
    ++me.garage_vehicles;
    me.need_vehicles = false;
}

// (06D/006DEED0.txt): rebuild my intel block
// on `rival`. Clear the bitmap and the lists, then for every block (row
// outer, column inner) walk its interior 3x3 cells (block cell array +24,
// stride 5: sub cells 6-8 / 11-13 / 16-18). A cell with GetType 1..10
// (vt+0x20 > 0 && < 11) KNOWN to me (vt+0x90) qualifies:
//   - the rival OWNS it (vt+0x58): mark the block; type 2 -> the illegal
//     list +0x14 (@0x6DF139, no master test); type 3/9 with vt+0x11C() == 0
//     (the footprint master) -> the legal list +0x34 (@0x6DF15E);
//   - else it pays the rival protection (vt+0x60): mark the block; a 3/9
//     master -> the protection list +0x74 (@0x6DF1AB).
// Then the bitmap is copied (0x40452A) and every set block of the copy
// (0x401CC1) bleeds into its 3x3 neighbourhood (0x405420 x9). Last, when
// the rival exists (0x4017E9), its people (0x4062DF over the gang roster)
// minus those whose +0x85 bit `me` is clear (L247-345).
// Recode mappings: known = Cell::known_to on the footprint
// master (the recode keeps the bit there); owned = the master's
// runner_gang or its premises' owner_gang; "type 2" = a master carrying an
// owned premises (pushed once per footprint - the recode keeps no per-cell
// type-2 secondaries); protected = racket_gang; the
// people = the rival's live persons passing identity_known_to(me) (the
// 0x461600 +0x85 tester). income_task is not touched here (the
// classifier 0x6DF4C0 writes it at the finance core).
void World::ai_rebuild_intel(std::size_t g, std::size_t rival) {
    if (g >= 4 || rival >= 4) return;
    RivalIntel& in = intel_[g][rival];
    in.illegal.clear();
    in.legal.clear();
    in.people.clear();
    in.protection.clear();
    if (!grid_) {
        in.blocks.clear();
        in.block_w = 0;
        return;
    }
    const std::uint32_t bw = grid_->width(), bh = grid_->height();
    in.block_w = bw;
    in.blocks.assign(static_cast<std::size_t>(bw) * bh, 0);
    const int me = static_cast<int>(g), r = static_cast<int>(rival);
    const auto pack = [](const Cell& c) {
        return (static_cast<std::uint32_t>(c.fine_row) << 16) | c.fine_col;
    };
    for (std::uint32_t by = 0; by < bh; ++by)
        for (std::uint32_t bx = 0; bx < bw; ++bx)
            for (std::uint32_t y = 1; y <= 3; ++y)
                for (std::uint32_t x = 1; x <= 3; ++x) {
                    const Cell* c = grid_->at(bx * 5 + x, by * 5 + y);
                    if (!c || c->type < 1 || c->type > 10) continue;
                    const bool master =
                        c->master_col == 0xFFFF && c->master_row == 0xFFFF;
                    const Cell* m =
                        master ? c : grid_->at(c->master_col, c->master_row);
                    if (!m) m = c;
                    if (!m->known_to(me)) continue;
                    // The retail GetType-2 class is the recode's premises
                    // instance (CellPremises, carried on the master).
                    const bool ill = m->premises && m->premises->owner_gang == r;
                    const bool owned = ill || m->runner_gang == r;
                    const bool b39 = c->type == 3 || c->type == 9;
                    const std::size_t k = static_cast<std::size_t>(by) * bw + bx;
                    if (owned) {
                        in.blocks[k] = 1;
                        if (ill) {
                            if (master) in.illegal.push_back(pack(*c));
                        } else if (b39 && master) {
                            in.legal.push_back(pack(*c));
                        }
                    } else if (m->racket_gang == r) {
                        in.blocks[k] = 1;
                        if (b39 && master) in.protection.push_back(pack(*c));
                    }
                }
    const std::vector<std::uint8_t> copy = in.blocks;   // 0x40452A
    for (std::uint32_t bx = 0; bx < bw; ++bx)            // 0x401CC1 / 0x405420
        for (std::uint32_t by = 0; by < bh; ++by) {
            if (!copy[static_cast<std::size_t>(by) * bw + bx]) continue;
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy) {
                    const int nx = static_cast<int>(bx) + dx;
                    const int ny = static_cast<int>(by) + dy;
                    if (nx < 0 || ny < 0 || nx >= static_cast<int>(bw) ||
                        ny >= static_cast<int>(bh))
                        continue;
                    in.blocks[static_cast<std::size_t>(ny) * bw +
                              static_cast<std::size_t>(nx)] = 1;
                }
        }
    if (rival >= gangs_.size() || !gangs_[rival].active) return;   // 0x4017E9
    const auto& all = entities_.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != r) continue;
        if (!e.identity_known_to(me)) continue;
        in.people.push_back(static_cast<std::uint32_t>(i));
    }
}

// Task 23 Make-them-Weak -> 26 Attack Enemy: 26 is
// planted for EVERY rival at stance >= Cease-fire (strongest first), each
// spawning the 60 / income / 58 / 59 package: Attack GL (kill the leader,
// stance 3+), the income attack 55 / 56 / 57, Raise Suspicion and Stop Them
// Winning. Crew budget staged to members/2 + 1 order issues across all targets.
namespace {
// The style roll of 55 / 56 / 57 (0x73C4A9 / 0x73D59A / 0x73DFD9).
// Retail's switch on the stance has no breaks: every exit of one table is the
// next table's draw (0x73C4FD -> 0x73C519, 0x73C541 -> 0x73C55D), so a War
// planner draws three times, an Aggression planner twice, a Cease-fire planner
// once, and the last table decides for all three. Below Cease-fire nothing is
// drawn and the default stands. Had read one table per stance.
//   55 / 57 (rng 0x129 / 0x131): 0 -> 1, 1-2 -> 2, 3-5 -> 3, 6-9 -> 4; default 4
//   56      (rng 0x12D):         0-1 -> 1, 2-4 -> 2, 5-9 -> 3;        default 3
int ai_income_style(int child, int stance, IRng& rng) {
    const bool prot = child == 56;
    if (stance < kStanceCeaseFire || stance > kStanceWar) return prot ? 3 : 4;
    if (stance == kStanceWar) (void)rng.next_u32();          // 0x127 / 0x12B / 0x12F
    if (stance >= kStanceAggression) (void)rng.next_u32();   // 0x128 / 0x12C / 0x130
    const int r = static_cast<int>(rng.next_u32() % 10);
    if (prot) return r <= 1 ? 1 : r <= 4 ? 2 : 3;
    return r == 0 ? 1 : r <= 2 ? 2 : r <= 5 ? 3 : 4;
}
}  // namespace

// Round-robin fill like the money branch (4 stops per unit before the next
// slot): the retail planner packs a TEAM's whole 24-slot week, so one attack
// order must not burn a whole unit - on small rosters (generated maps) that
// starved the money branch behind it.
void World::ai_note(std::size_t g, std::size_t target_gang, int task, const Order& o) {
    AiAttackNote n;
    n.gang = static_cast<std::uint8_t>(g);
    n.target = static_cast<std::uint8_t>(target_gang);
    n.task = static_cast<std::uint8_t>(task);
    n.kind = o.kind;
    n.flags = o.flags;
    n.col = o.dest_col;
    n.row = o.dest_row;
    n.target_index1 = o.target_index1;
    ai_attack_notes_.push_back(n);
}

void World::ai_attack_order(AiPlanCtx& c, const Order& o) {
    CapturedOrder cap;
    cap.unit_index1 = static_cast<std::uint32_t>(c.units[c.u]) + 1;
    cap.order = o;
    c.planned.push_back(std::move(cap));
    if (c.u < c.per_unit.size() && ++c.per_unit[c.u] >= 4) ++c.u;
}

// 60 Attack GL 0x740100: kill the rival's leader - gate stance 3/4. The
// retail order 26 carries the target GANG OBJECT re-resolved to the leader
// downstream (03 §9.60), i.e. the DESIGNATED boss - not whichever tag-31 the
// entity walk meets first (section-15 team leaders share the tag; SG5-05
// evidence had AttackGL crews spending weeks 3-4 killing g2's s15 team
// leaders while the real boss stood elsewhere).
// 0x740100 plants only when the rival HQ cell
// (gang+0x2D0/0x2D2) is GetType 2 AND known to me (cell vt+0x90 =
// Cell_IsKnownToGang; the recode keeps the bit on the footprint master) - no
// scouted HQ, no leader hit.
bool World::ai_attack_gl(std::size_t g, std::size_t target_gang, AiPlanCtx& c) {
    if (c.u >= c.units.size()) return false;
    const GangDef& me = gangs_[g];
    const auto& all = entities_.all();
    bool hq_known = false;
    {
        const GangDef& tg = gangs_[target_gang];
        const Cell* hq = (tg.hq_col >= 0 && tg.hq_row >= 0)
                             ? grid_->at(static_cast<std::uint32_t>(tg.hq_col),
                                         static_cast<std::uint32_t>(tg.hq_row))
                             : nullptr;
        if (hq && hq->type == 2) {
            const Cell* m = hq;
            if (hq->master_col != 0xFFFF || hq->master_row != 0xFFFF) {
                m = grid_->at(hq->master_col, hq->master_row);
                if (!m) m = hq;
            }
            hq_known = m->known_to(static_cast<int>(g));
        }
    }
    if (me.stance[target_gang] < kStanceAggression || !hq_known) return false;
    std::size_t victim = SIZE_MAX;
    if (target_gang < gang_boss_index1_.size() &&
        gang_boss_index1_[target_gang] > 0 &&
        gang_boss_index1_[target_gang] <= all.size()) {
        const std::size_t b = gang_boss_index1_[target_gang] - 1;
        const Entity& e = all[b];
        if (e.kind == EntityKind::Person && e.on_map() &&
            e.gang == static_cast<int>(target_gang))
            victim = b;
    }
    for (int pass = 0; pass < 2 && victim == SIZE_MAX; ++pass) {
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.on_map()) continue;
            if (e.gang != static_cast<int>(target_gang)) continue;
            if (pass == 0 && e.raw_tag != 31) continue;
            if (pass == 1 && (e.raw_tag < 26 || e.raw_tag > 31)) continue;
            victim = i;
            break;
        }
    }
    if (victim == SIZE_MAX) return false;
    Order o;
    o.kind = OrderKind::KillPerson;
    o.flags = kOrderAutoIssued;
    o.crew = 4;   // fixed crew 4 (03 §9.60)
    o.target_id = all[victim].id;
    o.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    ai_note(g, target_gang, 60, o);
    ai_attack_order(c, o);
    return true;
}

// PLANNER-SITE-PROBE: task 6's site rank 0x692140 (069/00692140.txt) on the site
// (bx, by) for the illegal kind `kind`: the class (0 none, 1..4) and its host cell. It walks
// the eight cells round the centre in block-slot order. The block array is column-major
// (slot = 5 * col + row), so slot v + i is column v / 5, row i: column 1 top
// to bottom, column 2 (the centre skipped), column 3. Parts are visited as well: their
// GetType (vt+0x20), vt+0x58, vt+0xDC and vt+0x12C forward to the master (0x6B79A0,
// 0x6B7AB0, 0x6B7990, 0x6B7600), and the site keeps the cell visited (+8 = v7), so a
// part can be the host: its own point goes into the order (0x6937D0 pseudocode
// L188, L265, L340 and the front L422 write v8[4] / v8[5]). On a type-1 or type-3
// cell the full 0x609F40 runs on the cell's point (@0x692247 type 1, @0x692299
// type 3, thunk 0x4046A6; ecx = its +4 / +5) before any other test, with its door
// scan and that scan's rand(0x13) % 4: CivilianDirector::buy_site_gate. Other types
// are not probed.
//   type 1: 0x609F40 && vt+0x58(g) -> class 3 (if below 3);
//   type 3: 0x609F40, then cover(vt+0x12C, kind) != 0: vt+0x58(g) -> 4 (if below 4),
//     else no vt+0x58(0..3) -> 1 (if still 0); cover 0: vt+0xDC -> 2 (if below 2).
// This replaces the reduced site_door ("0x609F40's head, the door itself is free",
// masters only, row-major, no draw).
int World::ai_illegal_site_rank(std::size_t g, std::uint32_t bx, std::uint32_t by, int kind,
                                IRng& rng, const Cell*& host) {
    host = nullptr;
    if (!grid_) return 0;
    civilians_.set_grid(&*grid_);
    const int gi = static_cast<int>(g);
    // Business Suspicion (city+0x25F8). A world without the table (headless fixtures)
    // reads every shop as able to host.
    const auto cover = [&](int legal) {
        if (!suspicion_table_) return 1;
        if (static_cast<std::size_t>(legal) >= suspicion_table_->rows()) return 0;
        return suspicion_table_->at(legal, kind);
    };
    const auto held_by = [](const Cell& m, int gang) {   // 0x61FBE0 on the master
        return m.kind_code >= 1 && m.kind_code <= 10 && m.runner_gang == gang;
    };
    int cls = 0;
    for (std::uint32_t col = 1; col <= 3; ++col)
        for (std::uint32_t row = 1; row <= 3; ++row) {
            if (row == 2 && col == 2) continue;
            const Cell* c = grid_->at(bx * 5 + col, by * 5 + row);
            if (!c) continue;
            const Cell* m = c;
            if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
                m = grid_->at(c->master_col, c->master_row);
                if (!m) continue;
            }
            if (m->type != 1 && m->type != 3) continue;
            if (!civilians_.buy_site_gate(c->fine_col, c->fine_row, gi, movement_, rng))
                continue;
            if (m->type == 1) {
                if (held_by(*m, gi) && cls < 3) {
                    cls = 3;
                    host = c;
                }
            } else if (cover(m->biz_kind) != 0) {
                bool run_any = false;
                for (int k = 0; k < 4; ++k) run_any = run_any || held_by(*m, k);
                if (held_by(*m, gi)) {
                    if (cls < 4) {
                        cls = 4;
                        host = c;
                    }
                } else if (!run_any && cls == 0) {
                    cls = 1;
                    host = c;
                }
            } else if (m->vacant && cls < 2) {
                // 0x692140's last arm, a shop that may not host the kind (cover 0)
                // and is vacant (vt+0xDC).
                cls = 2;
                host = c;
            }
        }
    return cls;
}

// PLANNER-SITE-PROBE: task 15's spiral test 0x690F50 (069/00690F50.txt) on the cell
// (x, y), less its marked-bitmap test (the caller's): a cell of type 3 or 9 (vt+0x20) that is
// its own master (0x408AEE leaves it) takes the full 0x609F40 on its point (@0x691074, thunk
// 0x4046A6) with the door scan's rand(0x13) % 4, then no gang runs it (vt+0x58(0..3): a
// runner, or a gang's premises front) and it does not pay g already (vt+0x60(g)). A type-5
// master is no candidate.
bool World::ai_extort_site(std::size_t g, int x, int y, IRng& rng) {
    if (!grid_ || x < 0 || y < 0) return false;
    civilians_.set_grid(&*grid_);
    const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (!c || (c->type != 3 && c->type != 9)) return false;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) return false;
    if (!civilians_.buy_site_gate(x, y, static_cast<int>(g), movement_, rng)) return false;
    if (c->runner_gang >= 0 || (c->premises && c->premises->owner_gang >= 0)) return false;
    return c->racket_gang != static_cast<int>(g);
}

// TASK3-CANDIDATES: the reads of task 3 Buy Legal 0x6958E0 (069/006958E0.txt).
// GetType (vt+0x20) and vt+0x58 of a cell: a part forwards both to its master (+0x6C:
// 0x6B79A0 / 0x6B7AB0). A recode front (a premises riding a business master) is
// retail's type-2 cell: the premises took the business's slot (0x556110 case 2; the Assets
// rating's reading, World::gang_wealth_rating), so it is no type 3.
namespace {
const Cell* t2_master(const CityGrid& grid, const Cell& c) {
    if (c.master_col == 0xFFFF && c.master_row == 0xFFFF) return &c;
    return grid.at(c.master_col, c.master_row);
}
int t2_get_type(const Cell& m) {
    if (m.premises && (m.type == 3 || m.type == 9)) return 2;
    return m.type;
}
// vt+0x58(gang) on the master = 0x61FBE0: +0x07 in 1..10 and the occupier a person of the gang.
bool t2_runs(const Cell& m, int gang) {
    return m.kind_code >= 1 && m.kind_code <= 10 && m.runner_gang == gang;
}
}  // namespace

// 0x68FDD0 (thunk 0x402A72), task 3's first gate: over every block set in the gang's turf
// bitmap +0x54C (block_claims), the inner 3x3 (block slots 6..8, 11..13, 16..18) of type 3
// counted, those vt+0x58(g) runs counted again; true (task 3 returns 0) when `total >> 1 <
// run`.
bool World::ai_buy_legal_gate(std::size_t g) const {
    if (!grid_ || g >= 4) return false;
    const int gi = static_cast<int>(g);
    int total = 0, run = 0;
    for (std::uint32_t bx = 0; bx < grid_->width(); ++bx)
        for (std::uint32_t by = 0; by < grid_->height(); ++by) {
            const auto* cl = grid_->block_claims(bx, by);
            if (!cl || (*cl)[g] == 0) continue;
            for (std::uint32_t col = 1; col <= 3; ++col)
                for (std::uint32_t row = 1; row <= 3; ++row) {
                    const Cell* c = grid_->at(bx * 5 + col, by * 5 + row);
                    if (!c) continue;
                    const Cell* m = t2_master(*grid_, *c);
                    if (!m || t2_get_type(*m) != 3) continue;
                    if (t2_runs(*m, gi)) ++run;
                    ++total;
                }
        }
    return (total >> 1) < run;
}

// 0x68FAD0 (thunk 0x403E8B, out == nullptr: true at the first cell found) and 0x68FF20
// (thunk 0x408D05: every cell found appended once, in scan order). Both walk the same way:
//  - for each block (x outer, y inner) set in the gang's turf bitmap +0x54C (block_claims),
//    each block (x + dx, y + dy), dx outer and dy inner over -2..2, with 0 < x + dx < width
//    and 0 < y + dy < height (block column / row 0 never), that a local bitmap has not seen
//    yet (0x401CC1 / 0x405420 on the scan's own 40x32 grid; the turf block itself included);
//  - its cells column 1..3 outer, row 0..3 inner (block slot 5 * col + row; row 4 never),
//    parts included;
//  - GetType 3 and no gang 0..3 runs it (vt+0x58), then the full 0x609F40 on the cell's own
//    point (@0x68FCB3 / @0x69012F, thunk 0x4046A6), with its door scan's rand(0x13) % 4.
bool World::ai_buy_legal_scan(std::size_t g, IRng& rng, std::vector<const Cell*>* out) {
    if (!grid_ || g >= 4) return false;
    civilians_.set_grid(&*grid_);
    const int w = static_cast<int>(grid_->width());
    const int h = static_cast<int>(grid_->height());
    std::vector<std::uint8_t> seen(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    const int gi = static_cast<int>(g);
    for (int x = 0; x < w; ++x)
        for (int y = 0; y < h; ++y) {
            const auto* cl = grid_->block_claims(static_cast<std::uint32_t>(x),
                                                 static_cast<std::uint32_t>(y));
            if (!cl || (*cl)[g] == 0) continue;
            for (int dx = -2; dx <= 2; ++dx)
                for (int dy = -2; dy <= 2; ++dy) {
                    const int bx = x + dx, by = y + dy;
                    if (bx <= 0 || bx >= w || by <= 0 || by >= h) continue;
                    std::uint8_t& mark = seen[static_cast<std::size_t>(by) * static_cast<std::size_t>(w) +
                                              static_cast<std::size_t>(bx)];
                    if (mark) continue;
                    mark = 1;
                    for (int col = 1; col <= 3; ++col)
                        for (int row = 0; row <= 3; ++row) {
                            const Cell* c = grid_->at(static_cast<std::uint32_t>(bx * 5 + col),
                                                      static_cast<std::uint32_t>(by * 5 + row));
                            if (!c) continue;
                            const Cell* m = t2_master(*grid_, *c);
                            if (!m || t2_get_type(*m) != 3) continue;
                            bool run_any = false;
                            for (int k = 0; k < 4; ++k) run_any = run_any || t2_runs(*m, k);
                            if (run_any) continue;
                            if (!civilians_.buy_site_gate(c->fine_col, c->fine_row, gi, movement_,
                                                          rng))
                                continue;
                            if (!out) return true;
                            if (std::find(out->begin(), out->end(), c) == out->end())
                                out->push_back(c);
                        }
                }
        }
    return false;
}

// 0x6906E0 (thunk 0x403977), task 3's sort key through 0x6906B0 (thunk 0x401AF0: each list
// cell's vt+0x12C, its master's kind): cmp(p, e) for two legal kinds, > 0 puts e
// before p in the 0x4FA550 list sort. Kind 0x8B goes first. Then a kind whose supply is short
// of its capacity (record +0x58 / +0x64 >= 1.0; x87 `fcomp`, so a supply of 0 reads short: the
// quotient is +inf, or NaN, which the `test ah, 41h` takes as well); then a kind that may host
// some illegal kind (the max of its 15 Business Suspicion bytes city+0x25F8 + 15 * kind is not
// 0); then the higher profit group (record +0x34, less the gang's profile byte +0x4B5 when the
// record's +0x70 word for the gang is not 0), e first on a tie. It never returns 0.
int World::ai_legal_kind_cmp(std::size_t g, int a, int b) const {
    if (!econ_state_ || g >= gangs_.size()) return 0;
    const auto& recs = econ_state_->records;
    if (a < 0 || b < 0 || static_cast<std::size_t>(a) >= recs.size() ||
        static_cast<std::size_t>(b) >= recs.size())
        return 0;
    if (a == 0x8B && b != 0x8B) return -1;
    if (a != 0x8B && b == 0x8B) return 1;
    const auto short_of = [](const data::EconRecord& r) {
        if (r.number_present == 0) return r.city_capacity >= 0;
        return static_cast<double>(r.city_capacity) / static_cast<double>(r.number_present) >= 1.0;
    };
    const auto hosts = [&](int k) {
        // A world without the table (headless fixtures) reads every shop as able to host.
        if (!suspicion_table_) return true;
        for (std::size_t i = 0; i < 15; ++i)
            if ((suspicion_table_->at(static_cast<std::size_t>(k), i) & 0xFF) != 0) return true;
        return false;
    };
    const auto group = [&](const data::EconRecord& r) {
        int pg = r.profit_group & 0xFF;
        if (r.owned_per_gang[g & 3] != 0) pg -= gangs_[g].profile[1];
        return pg;
    };
    const data::EconRecord& ra = recs[static_cast<std::size_t>(a)];
    const data::EconRecord& rb = recs[static_cast<std::size_t>(b)];
    const bool sa = short_of(ra), sb = short_of(rb);
    if (sa != sb) return sa ? -1 : 1;
    const bool ha = hosts(a), hb = hosts(b);
    if (ha != hb) return ha ? -1 : 1;
    return group(rb) >= group(ra) ? 1 : -1;
}

// 0x6958E0 L91: 0x4FA550 (thunk 0x405E89) on the 0x68FF20 list with the comparator 0x6906B0
// (thunk 0x401AF0): the pivot's and the cell's vt+0x12C (the master's kind) into 0x6906E0.
// 0x4FA550 is the list quicksort of 0x4A1FB0's shape (a rand(0x272) % n pivot that stays in its
// equal class; its recursive arm 0x4BA140 is 0x4A3BF0's, rand(0x271) % n): retail_list_sort.
void World::ai_buy_legal_sort(std::size_t g, std::vector<const Cell*>& list, IRng& rng) const {
    if (!grid_) return;
    const auto kind_of = [&](const Cell* c) {
        const Cell* m = t2_master(*grid_, *c);
        return m ? static_cast<int>(m->biz_kind & 0xFF) : -1;
    };
    retail_list_sort(list, [&](const Cell* p, const Cell* e) {
        return ai_legal_kind_cmp(g, kind_of(p), kind_of(e));
    }, &rng);
}

std::vector<std::uint32_t> World::debug_buy_legal_candidates(std::size_t g, IRng& rng,
                                                             bool sorted) {
    std::vector<const Cell*> list;
    ai_buy_legal_scan(g, rng, &list);
    if (sorted) ai_buy_legal_sort(g, list, rng);
    std::vector<std::uint32_t> out;
    for (const Cell* c : list)
        out.push_back((static_cast<std::uint32_t>(c->fine_row) << 16) | c->fine_col);
    return out;
}

std::int64_t World::debug_legal_price(std::uint32_t col, std::uint32_t row) const {
    const Cell* c = grid_ ? grid_->at(col, row) : nullptr;
    return c ? ai_legal_price(*c) : 0;
}

// vt+0xE0(gang) on a type-3 / 9 cell, the price task 3 pays (0x6958E0 @0x695A70): a part
// forwards it to its master (0x6B77C0); there 0x626CA0: works state (vt+0xC8) 3 -> the block's
// empty-land quote 0x527530; vacant (vt+0xDC, Cell::vacant) -> the 0x627DE0 asset value;
// else 6 / 5 of it.
std::int64_t World::ai_legal_price(const Cell& c) const {
    if (!grid_ || !economy_) return 0;
    const Cell* m = t2_master(*grid_, c);
    if (!m) return 0;
    if (m->works_state == 3) return economy_->quote_empty_land(m->land_value);
    const std::int64_t q = sale_value_at(m->fine_col, m->fine_row);
    return m->vacant ? q : 6 * q / 5;
}

// NEW-HQ: the reads of task 41's 0x4B5DA0 and task 43's site lists.
// The gang's type-2 list +0x1FC (+508): the premises it owns. The recode keeps no
// list order, so the list is the cells in store order (as the succession's and the Assets
// rating's reading of it); a premises riding a business master (a pre-S37 front) is on it.
std::vector<Cell*> World::ai_premises_list(std::size_t g) {
    std::vector<Cell*> out;
    if (!grid_ || g >= 4) return out;
    for (Cell& c : grid_->cells_mutable())
        if (c.premises && c.premises->owner_gang == static_cast<int>(g) &&
            c.premises->ill_type <= 14 && c.master_col == 0xFFFF && c.master_row == 0xFFFF)
            out.push_back(&c);
    return out;
}

// 0x4B5DA0's rival test: for i = 0..3, i not the gang's own code (+0xF8), the cell's vt+0x90(i)
// (0x5256A0 on every cell class, the premises' too: Cell::known_to). The loop stops at the
// first hit; vt+0x90 has no side effect, so any hit is the answer.
bool World::ai_rival_knows(std::size_t g, const Cell& c) const {
    for (int i = 0; i < 4; ++i)
        if (i != static_cast<int>(g) && c.known_to(i)) return true;
    return false;
}

// vt+0x88 & 0x20 (0x5275A0, the flag word: Cell::order_flags; the business Raid's window bit,
// 0x626620) and vt+0xC8 (0x5268B0, +0x38 & 7). The premises object's slots are the same
// functions (vtable 0x781600: +0x88 -> 0x4057F9 = 0x5275A0, +0xC8 -> 0x402D33 = 0x5268B0); the
// recode keeps a premises' +0x38 state on CellPremises::status (the fire's 0x6EE290 and the
// set-up write it there). A part forwards both to its master.
bool World::ai_cell_flag20(const Cell& c) const {
    const Cell* m = grid_ ? t2_master(*grid_, c) : &c;
    return m && (m->order_flags & 0x20) != 0;
}
int World::ai_cell_works(const Cell& c) const {
    const Cell* m = grid_ ? t2_master(*grid_, c) : &c;
    if (!m) return 0;
    return m->premises ? (m->premises->status & 7) : (m->works_state & 7);
}

// 0x6DBC70 (thunk 0x407A90), the HQ move onto the premises `office`:
//  - +0x2D0 / +0x2D2 := its +4 / +5 (the cell's fine coords);
//  - the command's own vt+4 (vtable 0x781428 +4 = 0x406A05 = 0x5D1E50, setPos) to +0x2D0;
//  - the accountant +0x488 and attorney +0x48C, then the lists +0x13C, +0x15C, +0xFC (each
//    lieutenant and his +0x1A0, +0x1E0 and +0x1C0 lists, each +0x1C0 head's crew +0x114) and
//    +0x11C (the same nesting): each man's vt+4 (0x5D1E50) to +0x2D0 and his home bytes
//    +0x3E / +0x3F := the low bytes of +0x2D0 / +0x2D2.
// 0x5D1E50 does nothing to a man in life state 3 (+0x24 & 0x38000000 == 0x18000000, removed
// from the world / in custody); his home bytes are written all the same. It leaves his goal.
// Reductions (named): the lists are every man the recode's roster gives the gang (the
// specialists and tags 28 / 29 / 31, the section-15 tag-28 owners excluded as on
// gang_list_strength_of), the +0x1BC heads included (the recode does not tell them from the
// +0xFC / +0x11C heads); the command is the designated boss (no home write, as retail's);
// a man riding a car is left aboard (CHOICE: the recode's journeys own the seat); the setPos
// takes the Pos6 sub offsets 48 / 48 (the recode keeps no +0x2D4 bytes; stock records hold
// 48); his walk in hand ends (cancel_goto, halt_walk: the recode's agent plans from where it
// stands) while his order stays, as retail keeps the goal.
void World::ai_move_hq(std::size_t g, const Cell& office) {
    if (g >= gangs_.size()) return;
    GangDef& gd = gangs_[g];
    gd.hq_col = office.fine_col;
    gd.hq_row = office.fine_row;
    auto& all = entities_.all_mutable();
    const auto set_pos = [&](std::size_t i) {   // 0x5D1E50
        Entity& e = all[i];
        if (!e.on_map()) return;   // life state 3 (custody) / dead; aboard: CHOICE above
        movement_.cancel_goto(i);
        e.fine_col = static_cast<std::uint16_t>(gd.hq_col);
        e.fine_row = static_cast<std::uint16_t>(gd.hq_row);
        e.sub_x = 48;
        e.sub_y = 48;
        movement_.halt_walk(e, i, *rng_);
    };
    const std::uint32_t boss1 = g < 4 ? gang_boss_index1_[g] : 0;
    if (boss1 > 0 && boss1 <= all.size() && all[boss1 - 1].kind == EntityKind::Person)
        set_pos(boss1 - 1);
    const int gi = static_cast<int>(g);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != gi) continue;
        if (i + 1 == boss1) continue;
        if (e.raw_tag < 26 || e.raw_tag > 31 || e.raw_tag == 30) continue;
        if (e.source_section == 15 && e.raw_tag == 28) continue;
        set_pos(i);
        all[i].home_col = static_cast<std::uint8_t>(gd.hq_col & 0xFF);
        all[i].home_row = static_cast<std::uint8_t>(gd.hq_row & 0xFF);
    }
    sim_log("newhq: g%zu wk %u moves its HQ to (%d,%d)", g, week_, gd.hq_col, gd.hq_row);
}

// 0x6DBC40 (thunk 0x4021DF): +0x2D6 / +0x2D8 := the premises' +4 / +5. Nothing else moves.
void World::ai_move_hideaway(std::size_t g, const Cell& office) {
    if (g >= gangs_.size()) return;
    gangs_[g].hideaway_col = office.fine_col;
    gangs_[g].hideaway_row = office.fine_row;
    sim_log("newhq: g%zu wk %u moves its hideaway to (%d,%d)", g, week_,
            gangs_[g].hideaway_col, gangs_[g].hideaway_row);
}

// Task 43's site lists (0x4B6320 L29 / L229):
//  - both build a point list first: the HQ +0x2D0, then each premises on +0x1FC whose kind
//    +0x54 is 10 (the Office), its +4 / +5;
//  - a block "near" the list is one where the first point with |p.x / 5 - bx| < 8 OR
//    |p.y / 5 - by| < 8 (@0x69293B / @0x692957, @0x693189 / @0x6931A5: either axis, not
//    both) is found; that point ends the walk, the block tested or not (ecx := 1);
//  - 0x692710 (sweep 0): every block, by outer and bx inner (0x664E10 = the width,
//    GetTabTruncateRatio = the height; the block array is row-major), whose centre (block
//    +0x30, slot 12) is GetType 2 (vt+0x20, @0x692976) and vt+0x58(the gang's code) holds
//    (0x61FBE0, @0x69298F);
//  - 0x692ED0 (sweep 1): for each block bx outer, by inner set in the gang's turf bitmap
//    +0x54C (0x411D30), each block bx + dx, by + dy (dx outer, dy inner over -2..2) with
//    0 < bx + dx < width and 0 < by + dy < height that the local seen bitmap (0x411C90 /
//    0x411E80) has not marked, marked before the point walk; its centre GetType 1 (@0x6931C2)
//    and vacant (vt+0xDC, @0x6931CE).
// Each site record is {+0 the centre, +4 class 0, +8 host 0}; 0x692140 fills the class and
// host. A part's GetType and vt+0x58 / vt+0xDC forward to its master.
std::vector<std::uint32_t> World::ai_new_hq_sites(std::size_t g, int sweep) const {
    std::vector<std::uint32_t> out;
    if (!grid_ || g >= gangs_.size() || g >= 4) return out;
    const int gi = static_cast<int>(g);
    std::vector<std::pair<int, int>> pts;
    pts.emplace_back(gangs_[g].hq_col, gangs_[g].hq_row);
    for (const Cell& c : grid_->cells())
        if (c.premises && c.premises->owner_gang == gi && c.premises->ill_type == 10 &&
            c.master_col == 0xFFFF && c.master_row == 0xFFFF)
            pts.emplace_back(c.fine_col, c.fine_row);
    const auto near = [&](int bx, int by) {
        for (const auto& [px, py] : pts) {
            // `idiv di` on the signed word: C++ division truncates the same way.
            const int dx = px / 5 - bx, dy = py / 5 - by;
            if ((dx < 0 ? -dx : dx) < 8 || (dy < 0 ? -dy : dy) < 8) return true;
        }
        return false;
    };
    const auto centre_of = [&](int bx, int by) -> const Cell* {
        const Cell* c = grid_->at(static_cast<std::uint32_t>(bx * 5 + 2),
                                  static_cast<std::uint32_t>(by * 5 + 2));
        return c ? t2_master(*grid_, *c) : nullptr;
    };
    const int bw = static_cast<int>(grid_->width()), bh = static_cast<int>(grid_->height());
    const auto pack = [](int bx, int by) {
        return (static_cast<std::uint32_t>(by) << 16) | static_cast<std::uint32_t>(bx);
    };
    if (sweep == 0) {
        for (int by = 0; by < bh; ++by)
            for (int bx = 0; bx < bw; ++bx) {
                if (!near(bx, by)) continue;
                const Cell* m = centre_of(bx, by);
                // vt+0x58 = 0x61FBE0: +0x07 in 1..10 and the occupier a person of the gang. A
                // stock HQ's occupier is the command (0x6EC830 at the load, as the generator's
                // G1 install), which the recode keeps as CellPremises::owner_gang (its
                // runner_gang stays -1); an installed premises has both (install_illegal).
                const bool runs =
                    t2_runs(*m, gi) || (m && m->kind_code >= 1 && m->kind_code <= 10 &&
                                        m->premises && m->premises->owner_gang == gi);
                if (m && t2_get_type(*m) == 2 && runs) out.push_back(pack(bx, by));
            }
        return out;
    }
    std::vector<std::uint8_t> seen(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0);
    for (int bx = 0; bx < bw; ++bx)
        for (int by = 0; by < bh; ++by) {
            const auto* cl = grid_->block_claims(static_cast<std::uint32_t>(bx),
                                                 static_cast<std::uint32_t>(by));
            if (!cl || (*cl)[g] == 0) continue;
            for (int dx = -2; dx <= 2; ++dx)
                for (int dy = -2; dy <= 2; ++dy) {
                    const int nx = bx + dx, ny = by + dy;
                    if (nx <= 0 || nx >= bw || ny <= 0 || ny >= bh) continue;
                    std::uint8_t& mark = seen[static_cast<std::size_t>(ny) * bw + nx];
                    if (mark) continue;
                    mark = 1;
                    if (!near(nx, ny)) continue;
                    const Cell* m = centre_of(nx, ny);
                    if (m && m->type == 1 && m->vacant) out.push_back(pack(nx, ny));
                }
        }
    return out;
}

// Task 12's candidates, 0x6911E0. Per block: not mine (+0x54C),
// not a rival's I stand below Aggression with (a band-2 planner skips that
// test), and through the resistance gate; in it a type-3 master that nobody
// runs, or that a gang I stand at Aggression or War with runs. But the master
// test compares the redirected cell (0x5C4610: city coordinates) with the cell's
// index inside the block (@0x69145D, @0x691468), which holds in block (0, 0)
// alone: no other block ever gives a candidate. Retail's idle runs agree: g2
// builds task 12 5 to 96 times a week and makes no kind-21 order before its
// Cease-fire package. The old reduction raided every known rival site at any
// stance.
// PLANNER-SITE-PROBE: a cell past those tests then takes the full 0x609F40 on
// its point (@0x6914DA, thunk 0x4046A6), the door scan's rand(0x13) % 4 included; refused,
// it is no candidate.
// Reductions, inside block (0, 0): the two-highest-resistance test (0x5A4400 of
// city+0x29C) and vt+0xE4 < 4 are not read.
std::vector<const Cell*> World::ai_rob_candidates(std::size_t g) {
    std::vector<const Cell*> pool;
    if (!grid_ || g >= gangs_.size()) return pool;
    civilians_.set_grid(&*grid_);
    const GangDef& me = gangs_[g];
    const auto* claims = grid_->block_claims(0, 0);
    if (claims && (*claims)[g & 3] > 0) return pool;
    if (claims && me.profile[6] != 2)
        for (std::size_t i = 0; i < 4 && i < gangs_.size(); ++i)
            if (i != g && (*claims)[i] > 0 && me.stance[i] != kStanceAggression &&
                me.stance[i] != kStanceWar)
                return pool;
    for (std::uint32_t col = 1; col <= 3; ++col)
        for (std::uint32_t row = 1; row <= 3; ++row) {
            const Cell* x = grid_->at(col, row);
            if (!x || x->type != 3) continue;
            if (x->master_col != 0xFFFF || x->master_row != 0xFFFF) continue;
            const int og = x->runner_gang;
            if (og >= 0) {
                if (og > 3 || og == static_cast<int>(g)) continue;
                const int st = me.stance[static_cast<std::size_t>(og)];
                if (st != kStanceAggression && st != kStanceWar) continue;
            }
            if (!civilians_.buy_site_gate(static_cast<int>(col), static_cast<int>(row),
                                          static_cast<int>(g), movement_, *rng_))
                continue;
            pool.push_back(x);
        }
    return pool;
}

std::vector<World::AiAttackNote> World::debug_plan_attack(std::size_t g, std::size_t target,
                                                         int task) {
    ai_attack_notes_.clear();
    if (!grid_ || g >= gangs_.size() || target >= gangs_.size() || g > 3 || target > 3)
        return {};
    ai_rebuild_intel(g, target);
    std::vector<std::size_t> units;
    const auto& all = entities_.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31 && e.source_section != 0xFF)
            continue;
        units.push_back(i);
    }
    // S29: the planner's context (its unit slots and its attack context).
    const std::size_t men = units.size();
    std::vector<std::size_t> slots;
    if (men > 0)
        for (std::size_t k = 0; k < kAiPlanSlots; ++k) slots.push_back(units[k % men]);
    std::size_t u = 0;
    std::vector<CapturedOrder> planned;
    std::vector<int> per_unit(slots.size(), 0);
    AiPlanCtx c{slots, u, planned, per_unit};
    if (task == 56) (void)ai_attack_protection(g, target, c);
    else if (task == 59) (void)ai_stop_winning(g, target, c);
    else ai_attack_income(g, target, task, c);
    return ai_attack_notes_;
}

int World::debug_ai_income_style(int child, int stance, IRng& rng) {
    return ai_income_style(child, stance, rng);
}

// A week-long order on a unit of its own, as the 0x6753B0 / 0x675A30 batches
// make them.
bool World::ai_attack_tour(AiPlanCtx& c, const Order& o) {
    if (c.u < c.units.size() && c.per_unit[c.u] > 0) ++c.u;
    if (c.u >= c.units.size()) return false;
    CapturedOrder cap;
    cap.unit_index1 = static_cast<std::uint32_t>(c.units[c.u]) + 1;
    cap.order = o;
    c.planned.push_back(std::move(cap));
    ++c.per_unit[c.u];
    ++c.u;
    return true;
}

// 0x6753B0 with kind 12 over a block bitmap: one Explore per marked block, ten
// at most (as task 29's batch). `cells`: a cell inside each block.
void World::ai_explore_blocks(std::size_t g, std::size_t target_gang, int task,
                              const std::vector<std::uint32_t>& cells, AiPlanCtx& c) {
    int n = 0;
    for (const std::uint32_t packed : cells) {
        if (n >= 10 || c.u >= c.units.size()) break;
        Order o;
        o.kind = OrderKind::Explore;
        o.flags = kOrderAutoIssued;
        o.dest_col = static_cast<std::uint16_t>(packed & 0xFFFF);
        o.dest_row = static_cast<std::uint16_t>(packed >> 16);
        o.area.resize(static_cast<std::uint16_t>(grid_->width()),
                      static_cast<std::uint16_t>(grid_->height()));
        o.area.set(o.dest_col / 5, o.dest_row / 5);
        ai_note(g, target_gang, task, o);
        ai_attack_order(c, o);
        ++n;
    }
}

// (0x60AD60's ring walk: ring_walk, core/map/ring_walk.h.)

// One Extort order of the 0x6753B0 batch (kind 18), filled by 0x6756F0: from the HQ
// cell, the 0x60AD60 spiral finds the nearest
// cell of the pool; it joins the order's fine-cell area and 0x5679E0 (case 18:
// the block walk from the HQ at 240 a block step, then per block cells *
// (CrimeTime[0x12] + 260) + 200) prices the order. Over city+0x86E8 (12,000) the
// cell goes back to the pool and the fill stops; else it leaves the pool and the
// next spiral starts FROM THAT CELL, so an area is a compact blob chained
// nearest-next (retail: 2-24 cells, final times 9,610-11,988). 0x567860's trim
// then finds nothing over the budget. An empty area is the batch's stop. The
// planner's own batches (task 15) and the attack packages' share it. (It replaces
// a fill over candidates sorted by block ring from the HQ with its own leg costs.)
// S24: task 30's batch fills its Recruiting orders (kind 15) the same way; 0x5679E0's
// case 15 prices a cell at CrimeTime[15] + 240 where case 18 has + 260.
Order World::ai_extort_tour(OrderArea& pool, int hq_c, int hq_r, OrderKind kind) const {
    Order o;
    o.kind = kind;
    o.flags = kOrderAutoIssued;
    const int W = static_cast<int>(grid_->width()) * 5;
    const int H = static_cast<int>(grid_->height()) * 5;
    o.area.resize(static_cast<std::uint16_t>(W), static_cast<std::uint16_t>(H));
    OrderTimeEnv env;
    env.grid = &*grid_;
    env.entities = &entities_;
    env.crimes = crime_table_;
    int px = hq_c, py = hq_r;
    bool first = true;
    for (;;) {
        int fx = -1, fy = -1;
        if (!ring_walk(px, py, W, H, [&](int x, int y) {
                if (!pool.test(x, y)) return false;
                fx = x;
                fy = y;
                return true;
            }))
            break;
        o.area.set(fx, fy);
        // CHOICE (S15, main's ruling): a world with no Crime table (headless
        // fixtures) prices CrimeTime[0x12] at the 166 the executor's dwell falls
        // back to (crime_time), not at 0; retail always has the table.
        const int no_table = crime_table_ ? 0 : 166 * o.area.count();
        if (order_time_cost(o, hq_c, hq_r, false, env) + no_table > kGroupTimeBudget) {
            o.area.clear_bit(fx, fy);   // back to the pool; the fill stops
            break;
        }
        pool.clear_bit(fx, fy);
        if (first) {
            o.dest_col = static_cast<std::uint16_t>(fx);
            o.dest_row = static_cast<std::uint16_t>(fy);
            first = false;
        }
        px = fx;
        py = fy;
    }
    return o;
}

// The rival's known territory (intel +0x04) spread to cells (0x412BE0) and
// handed to the 0x6753B0 batch with kind 18: Extort tours as task 15 makes them,
// ten at most, each trimmed to one week (0x567860) and on a unit of its own. The
// cells are the task-15 candidates (0x690F50) inside the bitmap.
void World::ai_extort_territory(std::size_t g, std::size_t target_gang, int task,
                                AiPlanCtx& c) {
    const RivalIntel& in = intel_[g & 3][target_gang & 3];
    OrderArea pool;
    pool.resize(static_cast<std::uint16_t>(grid_->width() * 5),
                static_cast<std::uint16_t>(grid_->height() * 5));
    for (const Cell& x : grid_->cells()) {
        if (!x.is_business()) continue;
        if (x.master_col != 0xFFFF || x.master_row != 0xFFFF) continue;
        if (!in.block_set(x.fine_col / 5u, x.fine_row / 5u)) continue;
        if (x.racket_gang == static_cast<int>(g)) continue;
        if (x.runner_gang >= 0 || (x.premises && x.premises->owner_gang >= 0)) continue;
        pool.set(x.fine_col, x.fine_row);
    }
    const int hq_c = gangs_[g].hq_col, hq_r = gangs_[g].hq_row;
    int planted = 0;
    for (int n = 0; n < 10; ++n) {
        const Order o = ai_extort_tour(pool, hq_c, hq_r);
        if (o.area.count() == 0) break;   // the batch's stop
        if (!ai_attack_tour(c, o)) break;
        ai_note(g, target_gang, task, o);
        ++planted;
    }
    sim_log("extort territory: g%zu wk %u task %d at g%zu orders %d", g, week_, task,
            target_gang, planted);
}

// 0x675A30 over the rival's known territory: Patrol (14) orders, crew 2 (order
// +0x15), each taking eight blocks off the bitmap (0x402CAC(.., 8)) until none is
// left. Which eight is not read: the bitmap's scan order, column by column.
void World::ai_patrol_territory(std::size_t g, std::size_t target_gang, int task,
                                AiPlanCtx& c) {
    const RivalIntel& in = intel_[g & 3][target_gang & 3];
    const std::uint32_t bw = grid_->width(), bh = grid_->height();
    Order o;
    int held = 0;
    const auto flush = [&] {
        if (held == 0) return true;
        held = 0;
        if (!ai_attack_tour(c, o)) return false;
        ai_note(g, target_gang, task, o);
        return true;
    };
    for (std::uint32_t bx = 0; bx < bw; ++bx)
        for (std::uint32_t by = 0; by < bh; ++by) {
            if (!in.block_set(bx, by)) continue;
            if (held == 0) {
                o = Order{};
                o.kind = OrderKind::Patrol;
                o.flags = kOrderAutoIssued;
                o.crew = 2;
                o.dest_col = static_cast<std::uint16_t>(bx * 5 + 2);
                o.dest_row = static_cast<std::uint16_t>(by * 5 + 2);
                o.area.resize(static_cast<std::uint16_t>(bw), static_cast<std::uint16_t>(bh));
            }
            o.area.set(static_cast<int>(bx), static_cast<int>(by));
            if (++held == 8 && !flush()) return;
        }
    (void)flush();
}

// 55 Attack IBusiness 0x73C3B0 / 57 Attack Legal 0x73DEE0. The
// list is the rival's known illegal / legal sites. Rounds = 1 + at-war; the
// second round takes the style below the first's (@0x73C586: style - 1, or + 1
// from 0). One count runs over both rounds (v126 / v106). Styles:
//   0  Torch (28) each site in list order, 27 at most. Round two only.
//   1  Kill (26) each site's occupier (cell vt+0xA8), 18 at most.
//   2  Explore (12) over the sites' blocks (the 0x6753B0 batch).
//   3  Raid (21) each site, 27 at most.
//   4  every type-3 / 9 master of the sites' blocks that no gang runs (vt+0x11C
//      == 0, vt+0x68 == 15); 27 picks without replacement (rng 0x12A / 0x132),
//      each a Bomb (55) or Torch (57) with flag 4 (order +0x10 |= 4).
// 55 also strikes the premises' front tile (+0x56 / +0x58) when that cell is
// type 3: a second Torch / Raid there, and a Kill on its occupier.
// Every order is planted, as retail's; the binding mans or drops
// it. Reductions: a civilian keeper is no entity here, so style 1 names
// only a stationed runner or the leader of the gang that holds the cell (retail's
// occupier is then the gang's command object); the Kill carries no
// destination (retail: the occupier's home +0x3E / +0x3F), as the recode's other
// person orders.
void World::ai_attack_income(std::size_t g, std::size_t target_gang, int child,
                             AiPlanCtx& c) {
    const GangDef& me = gangs_[g];
    const int stance = me.stance[target_gang];
    const RivalIntel& intel = intel_[g & 3][target_gang & 3];
    const bool illegal = child == 55;
    const std::vector<std::uint32_t>& sites = illegal ? intel.illegal : intel.legal;
    const auto& all = entities_.all();
    const auto emit = [&](OrderKind kind, bool flag4, std::uint16_t col, std::uint16_t row,
                          std::uint32_t target1) {
        if (c.u >= c.units.size()) return;
        Order o;
        o.kind = kind;
        o.flags = kOrderAutoIssued;
        if (flag4) o.flags |= kOrderAreaSmall;
        o.dest_col = col;
        o.dest_row = row;
        if (target1 != 0) {
            o.target_index1 = target1;
            o.target_id = all[target1 - 1].id;
        }
        ai_note(g, target_gang, child, o);
        ai_attack_order(c, o);
    };
    const auto cell_at = [&](std::uint32_t packed) -> const Cell* {
        return grid_->at(packed & 0xFFFF, packed >> 16);
    };
    // 0x5C4610: a type-3 / 9 part answers with its master.
    const auto master_of = [&](const Cell& x) -> const Cell& {
        if ((x.type == 3 || x.type == 9) &&
            (x.master_col != 0xFFFF || x.master_row != 0xFFFF))
            if (const Cell* m = grid_->at(x.master_col, x.master_row)) return *m;
        return x;
    };
    const auto host_of = [&](const Cell& site) -> const Cell* {
        if (!illegal || !site.premises) return nullptr;
        const Cell* h = grid_->at(site.premises->tile_col, site.premises->tile_row);
        return h && h->type == 3 ? h : nullptr;
    };
    const auto occupier = [&](const Cell& x) -> std::uint32_t {
        const Cell& m = master_of(x);
        if (m.runner_entity > 0 && m.runner_entity <= all.size() &&
            all[m.runner_entity - 1].alive)
            return m.runner_entity;
        int og = m.runner_gang;
        if (og < 0 && m.premises && m.premises->ill_type <= 14) og = m.premises->owner_gang;
        if (og < 0 || og > 3) return 0;
        const std::uint32_t boss = gang_boss_index1_[static_cast<std::size_t>(og)];
        return boss > 0 && boss <= all.size() && all[boss - 1].alive ? boss : 0;
    };
    const std::uint32_t bw = grid_->width(), bh = grid_->height();
    const int rounds = 1 + (stance == kStanceWar ? 1 : 0);
    int last = -1, made = 0;
    for (int round = 0; round < rounds; ++round) {
        const int style = last < 0 ? ai_income_style(child, stance, *rng_)
                                   : (last > 0 ? last - 1 : last + 1);
        last = style;
        switch (style) {
            case 0:
                for (const std::uint32_t s : sites) {
                    const Cell* site = cell_at(s);
                    if (!site) continue;
                    emit(OrderKind::TorchBusiness, false, site->fine_col, site->fine_row, 0);
                    ++made;
                    if (const Cell* h = host_of(*site)) {
                        emit(OrderKind::TorchBusiness, false, h->fine_col, h->fine_row, 0);
                        ++made;
                    }
                    if (made >= 27) break;
                }
                break;
            case 1:
                for (const std::uint32_t s : sites) {
                    const Cell* site = cell_at(s);
                    if (!site) continue;
                    if (const std::uint32_t who = occupier(*site)) {
                        emit(OrderKind::KillPerson, false, 0xFFFF, 0xFFFF, who);
                        ++made;
                    }
                    if (const Cell* h = host_of(*site))
                        if (const std::uint32_t who = occupier(*h)) {
                            emit(OrderKind::KillPerson, false, 0xFFFF, 0xFFFF, who);
                            ++made;
                        }
                    if (made >= 18) break;
                }
                break;
            case 2: {
                std::vector<std::uint32_t> blocks, firsts;
                for (const std::uint32_t s : sites) {
                    const std::uint32_t key = ((s >> 16) / 5u) * bw + (s & 0xFFFF) / 5u;
                    if (std::find(blocks.begin(), blocks.end(), key) != blocks.end()) continue;
                    blocks.push_back(key);
                    firsts.push_back(s);
                }
                ai_explore_blocks(g, target_gang, child, firsts, c);
                break;
            }
            case 3:
                for (const std::uint32_t s : sites) {
                    const Cell* site = cell_at(s);
                    if (!site) continue;
                    const Cell& m = master_of(*site);
                    emit(OrderKind::Raid, false, m.fine_col, m.fine_row, 0);
                    ++made;
                    if (const Cell* h = host_of(*site)) {
                        const Cell& hm = master_of(*h);
                        emit(OrderKind::Raid, false, hm.fine_col, hm.fine_row, 0);
                        ++made;
                    }
                    if (made >= 27) break;
                }
                break;
            default: {   // 4
                std::vector<std::uint8_t> mark(static_cast<std::size_t>(bw) * bh, 0);
                for (const std::uint32_t s : sites) {
                    const std::size_t k =
                        static_cast<std::size_t>((s >> 16) / 5u) * bw + (s & 0xFFFF) / 5u;
                    if (k < mark.size()) mark[k] = 1;
                    if (made >= 27) break;   // @0x73E72F: only after a round that made 27
                }
                std::vector<const Cell*> cand;
                for (std::uint32_t bx = 0; bx < bw; ++bx)
                    for (std::uint32_t by = 0; by < bh; ++by) {
                        if (!mark[static_cast<std::size_t>(by) * bw + bx]) continue;
                        for (std::uint32_t col = 1; col <= 3; ++col)
                            for (std::uint32_t row = 1; row <= 3; ++row) {
                                const Cell* x = grid_->at(bx * 5 + col, by * 5 + row);
                                if (!x || (x->type != 3 && x->type != 9)) continue;
                                if (x->master_col != 0xFFFF || x->master_row != 0xFFFF) continue;
                                if (x->runner_gang >= 0) continue;
                                cand.push_back(x);
                            }
                    }
                for (int picks = 27; picks > 0 && !cand.empty(); --picks) {
                    const std::size_t k = rng_->next_u32() % cand.size();
                    const Cell* x = cand[k];
                    cand.erase(cand.begin() + static_cast<std::ptrdiff_t>(k));
                    emit(illegal ? OrderKind::BombBusiness : OrderKind::TorchBusiness, true,
                         x->fine_col, x->fine_row, 0);
                }
                break;
            }
        }
    }
}

// 56 Attack Protection 0x73D500. No list gate; rounds and the
// second round's style as 55. Styles:
//   0  round two only: random blocks of the rival's known territory (0x414140,
//      rng 0x137), each clearing the bitmap five blocks round it (0x413090); a
//      Smash / Torch / Bomb there by the planner's profile band (+0x4BA 0 / 1 / 2).
//   1  27 picks without replacement off the protection list (rng 0x12E): Raid.
//   2  Patrol over the known territory (0x675A30).
//   3  Extort over the known territory (0x412BE0, then 0x6753B0 with kind 18).
// Returns the task's planned latch (+0x44): styles 1-3 set it, style 0 does not.
// W3 (SIM-EXTORT-RESIST): style 0's point is the block's corner moved by 0x60DCC0
// (ai_point_off_gang) onto a building near it that no gang runs. It was the block's
// first cell with no runner in scan order, i.e. the corner's street cell, so the
// strike never reached a shop of the rival's territory.
//
// 0x60B040 (thunk 0x4033A5) on the point (col, row) with radius r: each try draws x then
// y as pos + rand(0x11) % (2r) - r, clamped to 0..199 / 0..159, and takes the first cell
// of type 1..11 that passes 0x609CF0 (thunk 0x408C33), moved to its master (0x408AEE =
// 0x5C4610). 0x609CF0's front gate is type 1..10, the flag window (vt+0x88) clear of
// 0x480 and the works state (vt+0xC8) 0, a part forwarding both to its master; the
// window's 0x80 is the booked Shut Down / raid raze (pending_disposal 1, S41's mapping)
// and 0x400 has no writer. Then its own rand(0x13) % 4 door scan
// (CivilianDirector::site_gate). Fifty misses widen r by 5. GUARD (retail retries for
// ever): r past the map gives up and leaves the point.
bool World::ai_scatter_point(int& col, int& row, int r) {
    if (!grid_) return false;
    civilians_.set_grid(&*grid_);
    for (; r <= 400; r += 5) {
        for (int k = 0; k < 50; ++k) {
            const auto span = static_cast<std::uint32_t>(2 * r);
            int x = col + static_cast<int>(rng_->next_u32() % span) - r;
            int y = static_cast<int>(rng_->next_u32() % span) + row - r;
            x = std::clamp(x, 0, 199);
            y = std::clamp(y, 0, 159);
            const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c || c->type < 1 || c->type > 11) continue;
            const Cell* m = c;
            if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
                if (const Cell* mm = grid_->at(c->master_col, c->master_row)) m = mm;
            if (c->type > 10 || m->works_state != 0 || (m->order_flags & 0x480u) != 0) continue;   // merge 37: 0x609CF0 tests the window word & 0x480 (W2)
            if (!civilians_.site_gate(x, y, movement_, rng_.get())) continue;
            if ((c->type == 3 || c->type == 9) && m != c) {
                x = m->fine_col;
                y = m->fine_row;
            }
            col = x;
            row = y;
            return true;
        }
    }
    return false;
}

// 0x60DCC0 (thunk 0x402ABD) on an order's point: up to 1000 times, a copy of the point
// moved by 0x60B040 with radius n / 5 + 1 (n = 1, 2, ...), kept when the cell there
// answers vt+0x68 == 15: no gang man occupies it (0x61FC30: a class 28..31 occupier of a
// type 1..10 cell names his gang; here the runner's gang, or the gang owning a live
// premises). The point stays put when nothing qualifies.
void World::ai_point_off_gang(int& col, int& row) {
    if (!grid_) return;
    for (int n = 1; n <= 1000; ++n) {
        int x = col, y = row;
        if (!ai_scatter_point(x, y, n / 5 + 1)) return;
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        if (!c) continue;
        const Cell* m = c;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
            if (const Cell* mm = grid_->at(c->master_col, c->master_row)) m = mm;
        const bool gang_run = m->type >= 1 && m->type <= 10 &&
                              (m->runner_gang >= 0 ||
                               (m->premises && m->premises->ill_type <= 14 &&
                                m->premises->owner_gang >= 0));
        if (gang_run) continue;
        col = x;
        row = y;
        return;
    }
}

bool World::ai_attack_protection(std::size_t g, std::size_t target_gang, AiPlanCtx& c) {
    const GangDef& me = gangs_[g];
    const int stance = me.stance[target_gang];
    const RivalIntel& intel = intel_[g & 3][target_gang & 3];
    const std::uint32_t bw = grid_->width(), bh = grid_->height();
    const auto emit = [&](OrderKind kind, std::uint16_t col, std::uint16_t row) {
        if (c.u >= c.units.size()) return;
        Order o;
        o.kind = kind;
        o.flags = kOrderAutoIssued;
        o.dest_col = col;
        o.dest_row = row;
        ai_note(g, target_gang, 56, o);
        ai_attack_order(c, o);
    };
    const int rounds = 1 + (stance == kStanceWar ? 1 : 0);
    bool planned = false;
    int last = -1;
    for (int round = 0; round < rounds; ++round) {
        const int style = last < 0 ? ai_income_style(56, stance, *rng_)
                                   : (last > 0 ? last - 1 : last + 1);
        last = style;
        if (style == 0) {
            const int band = me.profile[6];
            if (band > 2 || intel.block_w == 0) continue;
            const OrderKind kind = band == 0   ? OrderKind::SmashUpBusiness
                                   : band == 1 ? OrderKind::TorchBusiness
                                               : OrderKind::BombBusiness;
            std::vector<std::uint8_t> left = intel.blocks;
            for (;;) {
                std::uint32_t count = 0;
                for (const std::uint8_t b : left) count += b != 0;
                if (count == 0) break;
                std::uint32_t skip = rng_->next_u32() % count;
                int px = -1, py = -1;
                for (std::uint32_t bx = 0; bx < bw && px < 0; ++bx)
                    for (std::uint32_t by = 0; by < bh; ++by) {
                        const std::size_t k = static_cast<std::size_t>(by) * intel.block_w + bx;
                        if (k >= left.size() || !left[k]) continue;
                        if (skip-- != 0) continue;
                        px = static_cast<int>(bx);
                        py = static_cast<int>(by);
                        break;
                    }
                if (px < 0) break;
                for (int x = px - 5; x <= px + 5; ++x)
                    for (int y = py - 5; y <= py + 5; ++y) {
                        if (x < 0 || y < 0 || x >= static_cast<int>(bw) ||
                            y >= static_cast<int>(bh))
                            continue;
                        const std::size_t k = static_cast<std::size_t>(y) * intel.block_w +
                                              static_cast<std::size_t>(x);
                        if (k < left.size()) left[k] = 0;
                    }
                int col = px * 5;   // the block's corner (order +0x18 / +0x1A *= 5)
                int row = py * 5;
                ai_point_off_gang(col, row);   // 0x60DCC0 (thunk 0x402ABD)
                emit(kind, static_cast<std::uint16_t>(col), static_cast<std::uint16_t>(row));
            }
            continue;
        }
        planned = true;
        if (style == 1) {
            std::vector<std::uint32_t> list = intel.protection;
            for (int picks = 27; picks > 0 && !list.empty(); --picks) {
                const std::size_t k = rng_->next_u32() % list.size();
                const std::uint32_t s = list[k];
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(k));
                emit(OrderKind::Raid, static_cast<std::uint16_t>(s & 0xFFFF),
                     static_cast<std::uint16_t>(s >> 16));
            }
        } else if (style == 2) {
            ai_patrol_territory(g, target_gang, 56, c);
        } else {
            ai_extort_territory(g, target_gang, 56, c);
        }
    }
    return planned;
}

// 59 Stop Them Winning 0x73F0F0: four gated waves, none of them
// on a stance alone.
//   territory game (city+0x25A8 == 1) and the rival's blocks > 80% of the target
//     (city+0x25AC): Cease-fire -> Extort its territory; Aggression / War ->
//     rng 0x133 even: the same, odd: Torch every known legal and illegal site.
//   wealth game (== 2) and its total (0x6DD2A0) > 80% of the target (+0x25B0):
//     rng 0x134 odd -> Bomb every known site, even -> Patrol its territory.
//   it runs for mayor (+0x4CB): rng 0x135 % 3: 0 Extort its territory, 1 Kill its
//     lawyer (+0x48C; with none, as 2), 2 Bomb every known site.
//   it has gone straight (+0x4E8 > 0): rng 0x136 % 3: 0 Patrol, 1 Bomb every
//     known site, 2 Explore its territory.
// A site wave is one order per legal site and then per illegal site, 27 between
// them. Returns the planned latch. every order the rules give is
// planted; the binding (ai_bind_week) mans or drops it.
bool World::ai_stop_winning(std::size_t g, std::size_t target_gang, AiPlanCtx& c) {
    const GangDef& me = gangs_[g];
    const int st = me.stance[target_gang];
    const RivalIntel& in = intel_[g & 3][target_gang & 3];
    const auto& all = entities_.all();
    const auto wave = [&](OrderKind kind) {
        int n = 0;
        for (const auto* list : {&in.legal, &in.illegal})
            for (const std::uint32_t s : *list) {
                ++n;
                if (c.u < c.units.size()) {
                    Order o;
                    o.kind = kind;
                    o.flags = kOrderAutoIssued;
                    o.dest_col = static_cast<std::uint16_t>(s & 0xFFFF);
                    o.dest_row = static_cast<std::uint16_t>(s >> 16);
                    ai_note(g, target_gang, 59, o);
                    ai_attack_order(c, o);
                }
                if (n >= 27) break;
            }
    };
    const auto explore_territory = [&] {
        std::vector<std::uint32_t> firsts;
        for (std::uint32_t bx = 0; bx < grid_->width(); ++bx)
            for (std::uint32_t by = 0; by < grid_->height(); ++by)
                if (in.block_set(bx, by)) firsts.push_back(((by * 5 + 2) << 16) | (bx * 5 + 2));
        ai_explore_blocks(g, target_gang, 59, firsts, c);
    };
    bool planned = false;
    const int tg = static_cast<int>(target_gang);
    if (victory_.type == 1) {
        if (grid_->claimed_blocks(tg) > 80 * victory_.target_blocks / 100) {
            if (st == kStanceCeaseFire ||
                ((st == kStanceAggression || st == kStanceWar) && (rng_->next_u32() & 1) == 0)) {
                ai_extort_territory(g, target_gang, 59, c);
                planned = true;
            } else if (st == kStanceAggression || st == kStanceWar) {
                wave(OrderKind::TorchBusiness);
                planned = true;
            }
        }
    } else if (victory_.type == 2 &&
               gang_wealth_rating(target_gang) > 80 * victory_.target_assets / 100) {
        if ((rng_->next_u32() & 1) != 0) wave(OrderKind::BombBusiness);
        else ai_patrol_territory(g, target_gang, 59, c);
        planned = true;
    }
    if (target_gang < 4 && politics_.campaigning[target_gang]) {
        const std::uint32_t r = rng_->next_u32() % 3;
        const std::uint32_t lawyer = gangs_[target_gang].attorney_index1;
        if (r == 0) {
            ai_extort_territory(g, target_gang, 59, c);
        } else if (r == 1 && lawyer > 0 && lawyer <= all.size()) {
            if (c.u < c.units.size()) {
                Order o;
                o.kind = OrderKind::KillPerson;
                o.flags = kOrderAutoIssued;
                o.target_index1 = lawyer;
                o.target_id = all[lawyer - 1].id;
                ai_note(g, target_gang, 59, o);
                ai_attack_order(c, o);
            }
        } else {
            wave(OrderKind::BombBusiness);
        }
        planned = true;
    }
    if (gangs_[target_gang].human && straight_weeks_ > 0) {
        const std::uint32_t r = rng_->next_u32() % 3;
        if (r == 0) ai_patrol_territory(g, target_gang, 59, c);
        else if (r == 1) wave(OrderKind::BombBusiness);
        else explore_territory();
        planned = true;
    }
    return planned;
}

// The task-29 scout batch (0x6761B0 L25-80). scouts = 9 * max(1, (city+0x86E8
// (12,000) - 1000) / (8 * CrimeTime[12] + 1900)). Seed: the 0x411FF0 centroid of
// the rival's intel bitmap, or else his HQ (self for nibble 15) jittered
// rand(0x125) % 100 - 50 / rand(0x126) % 100 - 50 and clamped to the 200 x 160
// city. The block spiral starts at seed / 5, and 0x6761B0 divides the centroid
// too although it is already in blocks (@0x6765FD), so a known rival's scan
// starts near the map origin. Callback 0x675D60: skip column 0, and hit a
// block once one of its cells in rows 1-3, columns 0-3 is a footprint master
// of type 1..10 not known to me; each hit spends one scout. Batch 0x6753B0:
// at most 10 kind-12 orders of crew 1, each filled with marked blocks to one
// week's tour from the HQ (0x6756F0 / 0x567860, below).
// Reductions: the 0x60AD60 spiral is walked as square rings; the radius cap
// (256 - leader +0x80) / 6 + 50 blocks reaches past the map edge from any
// seed, so it is not applied.
int World::ai_plan_scouts(std::size_t g, int nibble,
                          std::vector<std::size_t>& units, std::size_t& u,
                          std::vector<CapturedOrder>& planned,
                          std::vector<int>& planned_per_unit) {
    const int bw = static_cast<int>(grid_->width());
    const int bh = static_cast<int>(grid_->height());
    int t12 = 166;
    if (crime_table_ && 12 < crime_table_->size())
        t12 = (*crime_table_)[12].order_time;
    // city+0x86E8 (0x6761B0 L25: dword 8634) is the 12,000 order-time cap
    // Not the week length the recode had read.
    int ratio = (kGroupTimeBudget - 1000) / (8 * t12 + 1900);
    if (ratio < 1) ratio = 1;
    int budget = 9 * ratio;
    int seed_x = 0, seed_y = 0;
    bool centroid = false;
    if (nibble < 4) {
        const RivalIntel& in = intel_[g & 3][static_cast<std::size_t>(nibble)];
        long sx = 0, sy = 0, n = 0;
        if (in.block_w != 0)
            for (std::size_t k = 0; k < in.blocks.size(); ++k)
                if (in.blocks[k] != 0) {
                    sx += static_cast<long>(k % in.block_w);
                    sy += static_cast<long>(k / in.block_w);
                    ++n;
                }
        if (n != 0) {
            seed_x = static_cast<int>(sx / n);
            seed_y = static_cast<int>(sy / n);
            centroid = true;
        }
    }
    if (!centroid) {
        const GangDef& who = gangs_[nibble < 4 ? static_cast<std::size_t>(nibble) : g];
        seed_x = who.hq_col >= 0 ? who.hq_col : 0;
        seed_y = who.hq_row >= 0 ? who.hq_row : 0;
        seed_x += static_cast<int>(rng_->next_u32() % 100) - 50;
        seed_x = std::clamp(seed_x, 0, 199);
        seed_y += static_cast<int>(rng_->next_u32() % 100) - 50;
        seed_y = std::clamp(seed_y, 0, 159);
    }
    const int cx = seed_x / 5, cy = seed_y / 5;
    // The marked set (0x6761B0's callback 0x675D60 over the spiral): a block is
    // marked once one of its cells in rows 1-3, columns 0-3 is a footprint master
    // of type 1..10 not known to me, each mark spending one scout.
    OrderArea marked;
    marked.resize(static_cast<std::uint16_t>(bw), static_cast<std::uint16_t>(bh));
    const auto probe = [&](int bx, int by) {
        if (bx <= 0 || bx >= bw || by < 0 || by >= bh) return;
        if (budget <= 0) return;
        for (int row = 1; row <= 3; ++row)
            for (int col = 0; col <= 3; ++col) {
                const Cell* c = grid_->at(static_cast<std::uint32_t>(bx * 5 + col),
                                          static_cast<std::uint32_t>(by * 5 + row));
                if (!c || c->type < 1 || c->type > 10) continue;
                if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
                if (c->known_to(static_cast<int>(g))) continue;
                --budget;
                marked.set(static_cast<std::uint16_t>(bx), static_cast<std::uint16_t>(by));
                return;
            }
    };
    const int maxr = std::max(bw, bh);
    for (int r = 0; r <= maxr && budget > 0; ++r) {
        if (r == 0) {
            probe(cx, cy);
            continue;
        }
        for (int d = -r; d <= r; ++d) {
            probe(cx + d, cy - r);
            probe(cx + d, cy + r);
        }
        for (int d = -r + 1; d <= r - 1; ++d) {
            probe(cx - r, cy + d);
            probe(cx + r, cy + d);
        }
    }
    // The batch 0x6753B0 cuts the marked set into at most 10
    // kind-12 orders of crew 1. Each takes blocks nearest-first from the gang's HQ
    // (+0x2D0) while its tour stays inside the week (0x6756F0: the 0x5679E0 time
    // against city+0x86E8), and 0x567860 trims any excess; an order that takes no
    // block ends the batch. Retail's run: 16-18 Explore orders a gang, areas of
    // 3-12 blocks, most of them too long for the few men their groups get. The
    // recode sent one single-block order per marked block ('s reading).
    OrderTimeEnv env;
    group_time_env(env, false);
    const int hq_c = gangs_[g].hq_col >= 0 ? gangs_[g].hq_col : cx * 5 + 2;
    const int hq_r = gangs_[g].hq_row >= 0 ? gangs_[g].hq_row : cy * 5 + 2;
    int emitted = 0;
    while (marked.count() > 0 && emitted < 10 && u < units.size()) {
        Order o;
        o.kind = OrderKind::Explore;
        o.flags = kOrderAutoIssued;
        o.area.resize(static_cast<std::uint16_t>(bw), static_cast<std::uint16_t>(bh));
        collect_tour_fill(o, marked, hq_c, hq_r, env);
        if (o.area.count() <= 0) break;   // the batch's v25 stop
        CapturedOrder cap;
        cap.unit_index1 = static_cast<std::uint32_t>(units[u]) + 1;
        cap.order = o;
        planned.push_back(std::move(cap));
        if (++planned_per_unit[u] >= 4) ++u;
        ++emitted;
    }
    return emitted;
}

// S45: 0x6D1410 calls 0x6D6DA0 (thunk 0x405ECA, L354 @0x6D1694) once the strength /
// territory / cash gates pass, and only then reads the pool's count +0x148 into v194 (L384
// @0x6D17AE; the five calls between them, L373-L383, are 0x677B10 on +0x344 and four list
// sorts whose comparators 0x6D3860 / 0x6D3900 / 0x6D39A0 / 0x6D3A40 order cells).
// 0x6D6DA0 walks +0xFC, then +0x11C (the lieutenants). Each one's vt+0x158 (0x48D8F0):
// 0x409313 -> 0x48D830 hands his arms +0x184..+0x198 to the command's words; the men of his
// +0x1A0 go to the pool +0x13C with +0xBC / +0xC0 := 0 (@0x48D97B-@0x48D984); each head of
// his +0x1C0 takes his own vt+0x158 and is re-made as a 0xCC hood on the pool
// (@0x48DB3C-@0x48DB45); the men of his +0x1E0 go to +0x15C (@0x48DA35). Then he is re-made
// as a 0xCC hood (0x404FB6 = 0x6F1AC0, 0x401839 = 0x6F8C60, +0xBC / +0xC0 := 0) on +0x13C
// (@0x6D6E5A-@0x6D6E66) and his record is deleted (vt+8). Last, every pool man's order +0x54
// is deleted (L31-L43). A head joins his team's +0x1C0 at the muster's release (0x495C00
// @0x495F22) and leaves it for the command's +0x1BC only in the lieutenant's weekly 0x48E140
// (@0x48F0CD-@0x48F0FF: a posted one), which the rollover runs after step 19. So v194 counts
// every man of the gang but the +0x1BC heads, the +0x15C men and the specialists: C26b read
// v194 44 / 41 / 38 with the dead command's +0x148 at 0 / 0 / 2 on entry.
// The recode: the lieutenants are the rank-28 class-31 men (a section-15 owner and a parked
// man stand on neither list), the +0x1A0 men the men whose crew head is one, and his +0x1C0
// heads the rank-28 men under him. Each lieutenant and head is re-made as the weekly's
// 0x6D6DA0 port re-makes him (World::run_weekly_gang_ai): rank and class 29, crew link
// cleared, his arms back in the gang's stock; the box and the team name live on the 0x284
// record and go with it. SURVIVE-B: a lieutenant's held men are parked (+0x15C),
// a posted head is left to the +0x1BC walk, and the +0x27C walk (L355-L372) follows. Each
// record stays (no new id) and stands where it is: retail's re-make copy (0x6F8C60 ->
// 0x4614C0 -> 0x5DC840 -> 0x4A4610 -> 0x5A18C0 -> 0x7128B0) keeps the old record's id +0x40
// and position. The pool's count is the gang's rank-29 men off +0x15C (succession_survive's
// pool), the lieutenants and their heads among them.
int World::succession_release_teams(std::size_t g) {
    auto& all = entities_.all_mutable();
    const int gi = static_cast<int>(g);
    std::vector<char> released(all.size(), 0);
    const auto in_gang = [&](const Entity& e) {
        return e.kind == EntityKind::Person && e.alive && e.gang == gi;
    };
    // 1: a lieutenant (+0xFC / +0x11C), 2: one of his +0x1C0 heads.
    const auto remake = [&](std::size_t i, char list) {
        Entity& e = all[i];
        for (int kind = 0; kind < kResKinds; ++kind) {   // 0x48D830
            int gs = 0, hs = 0;
            if (!weapon_type_slots(kind, gs, hs)) continue;
            std::int32_t& held = e.lt_armory[static_cast<std::size_t>(hs)];
            if (held == 0 || armories_.size() < (g + 1) * kArmorySlots) continue;
            armories_[g * kArmorySlots + static_cast<std::size_t>(gs)] += held;
            held = 0;
        }
        e.raw_tag = 29;
        e.type_index = 29;
        e.crew_leader_index1 = 0;
        e.head_index1 = 0;   // ROSTER-LINKS: 0x6D1410 / 0x48D8F0 write both links
        e.team_box = 0;
        e.team_name.clear();
        released[i] = list;
    };
    const auto under_released = [&](const Entity& e) {
        return e.crew_leader_index1 != 0 && e.crew_leader_index1 <= all.size() &&
               released[e.crew_leader_index1 - 1];
    };
    // +0xFC / +0x11C.
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (in_gang(e) && e.raw_tag == 28 && e.type_index == 31 && e.source_section != 15 &&
            !e.parked)
            remake(i, 1);
    }
    // Each one's +0x1C0 heads (rank 28 under him). SURVIVE-B (4): a posted head (+0x150
    // bit 0; the recode's posted manager, the runner a cell names, as the weekly walks read
    // +0x1BC) is the command's +0x1BC man (0x48E140 @0x48F0CD-@0x48F0FF moves him there),
    // whom 0x6D6DA0 does not reach: the +0x1BC walk past L384 takes him.
    const std::vector<char> posted = posted_managers(grid_ ? &*grid_ : nullptr, all.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (in_gang(e) && !released[i] && e.raw_tag == 28 && e.source_section != 15 &&
            !posted[i] && under_released(e))
            remake(i, 2);
    }
    // The +0x1A0 men (and a head's own men) are the pool's. SURVIVE-B (2): a lieutenant's
    // +0x1E0 men go to the command's +0x15C (0x48D8F0 @0x48DA35), not the pool: the men his
    // weekly found held (+0x84 bit 7, 0x48E140 @0x48EEF6 / @0x48F056). REDUCTION: the recode
    // keeps no +0x1E0 list, so a lieutenant's man held now (arrested or in custody) is one;
    // retail's list is the last weekly's (the survive call @0x65FEFF runs before the
    // rollover's 0x6CFB30 walks, @0x660073-@0x6600B5).
    int v194 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.gang == gi && under_released(e)) {
            if (e.alive && released[e.crew_leader_index1 - 1] == 1 &&
                (e.arrested || e.custody))
                e.parked = true;
            e.crew_leader_index1 = 0;
            e.head_index1 = 0;
        }
        // +0x148 counts the pool +0x13C, never +0x15C.
        if (in_gang(e) && e.raw_tag == 29 && !e.parked) {
            ++v194;
            orders_.clear(i);   // L31-L43
        }
    }
    // SURVIVE-B (1): the +0x27C walk (L355-L372, @0x6D1699-@0x6D1712): every man on the
    // command's +0x27C leaves it (0x4A8430); one with no employer (+0x74 null) takes faction
    // 15 and is appended to the city's reserve city+0x124 (0x40829C = 0x434960, add-unique).
    // The new command starts with an empty list (0x6CAB20).
    if (g < recruit_lists_.size()) {
        for (const std::uint32_t i1 : recruit_lists_[g])
            if (i1 > 0 && i1 <= all.size() && all[i1 - 1].gang < 0 && all[i1 - 1].alive &&
                std::find(reserve_list_.begin(), reserve_list_.end(), i1) ==
                    reserve_list_.end())
                reserve_list_.push_back(i1);
        recruit_lists_[g].clear();
    }
    return v194;
}

// (.1): the survive path of 0x6D1410, past its gates.
// L counts from the export's PSEUDOCODE line; the builds are read in the disassembly.
// - The free-slot bytes var_68 (L293-L319): a slot whose enable byte city+0x20C+s is 0
//   is free and counted in var_6C; the gang's own slot is marked free and counted too
//   (L349-L353).
// - v194 = the pool's count +0x148 (L384), read after 0x6D6DA0 has released every
//   lieutenant to it (S45, succession_release_teams) and before the walks below.
// - The +0x1BC walk (L398-L534): each class-28 head's home building cell takes the
//   command as its occupier (vt+0xAC, 0x525710); he is remade as a class-29 hood (a new
//   0xCC object, 0x6F1AC0 / 0x6F8B60, +0xBC / +0xC0 = 0), appended to the pool +0x13C
//   and the old object is deleted.
// - The pool walk (L535-L687, @0x6D1C87-@0x6D1CFA): each man's +0xBC / +0xC0 clear and
//   his order is deleted. Loyalty +0x9C over dword_9026FC (Constants[126], 192): his
//   vt+0x108 (the callback directly, not 0x6D87A0: no settled toll). Else he goes to
//   var_90 when +0x18[code] - +0x1C[code] > dword_90284C (Constants[127], 64) and
//   var_6C > 1, otherwise to var_5C.
// - The heirs: the first maximum of +0x80 + 4 * +0xB5 (0x6D3810: a later man replaces
//   the best only when strictly greater), over var_5C (L688-L706) and var_90
//   (@0x6D26E7-@0x6D271C).
// - The HQs (L707-L741, @0x6D271F-@0x6D27DE): the first +0x1FC premises with works
//   state 0 (vt+0xC8 = 0x5268B0, +0x38 & 7) and +0x54 == 10, else the first with works
//   state 0, given +0x54 = 10.
// - The first successor (heir and HQ found; @0x6D1F47-@0x6D263E): a new 0x844 command
//   (0x6CAB20: the profile roll, rand(0x15D)) takes the heir's fields (0x461300, which
//   copies the attitude bytes +0x18..+0x23 and the +0x7C word, so its book is the
//   heir's) and the heir object is deleted; city slot +0x1FC + 4 * code = it, enable
//   byte 1, +0x84 / +0xF8 = the code, book[code] := 106 (vt+0x68 = 0x6DF6C0, floor 106),
//   strategy root 49 (0x40645B on +0x344), +0x340 = dword_902848 (Constants[4]); it
//   copies the stances +0x4BB..+0x4BE and the snapshot +0x81E..+0x821 from the old
//   command. The HQ leaves the old +0x1FC for its own and takes it as occupier, its HQ
//   coords +0x2D0..+0x2D8 are the HQ's, and the HQ's front (the type-3 cell at its
//   +0x56 / +0x58) moves with it. Every var_5C man goes to its +0x13C with +0x74 = it.
//   With no heir or no HQ every var_5C man takes his vt+0x108 (L846-L869).
// - The second successor, the same build from var_90 (@0x6D2801-@0x6D2C74), needs an
//   heir, an HQ and a free byte. Its slot is the first free byte's index PLUS ONE:
//   @0x6D27B4-@0x6D27CE step Block past the byte they find (bytes 8b 55 e0 8a 4c 15 98
//   84 c9 74 05 b8 01 00 00 00 8b 4d e0 41 89 4d e0 83 f9 04 7c e0) and @0x6D2981 /
//   @0x6D29DF use Block unchanged. CHOICE (main's ruling): retail's off-by-one at
//   0x6D27A3 orphans a command the recode cannot represent; orphaning cases take the
//   no-build branch. It is built at k + 1 when that slot is below 4, is not the gang's
//   own and is not a live gang's; otherwise every var_90 man takes his vt+0x108, as
//   retail's no-build branch (@0x6D2CAA-@0x6D2D3C).
// - The share (L1012-L1184): Block = 100 * first +0x148 / v194. Block% of each list's
//   count is taken from its head (+0x1DC and +0x1FC by vt+0xAC, +0x21C by vt+0xB4,
//   +0x23C, +0x25C), Block% of the garage +0x19C by random picks (rand % count, walked
//   from the nearer end), and Block% of the stock dwords 203..208 and the cash 325
//   (the old keeps the rest). When the second's share 100 * +0x148 / v194 is not 0 it
//   takes every list's rest, the garage's rest and a copy of the old's dwords and cash
//   (L1185-L1404).
// - The tail (L1406-L1416): with the old cash >= 0 the cat-19 takeover {old, first}
//   (when a first exists), else cat 20 on the old; 0x6E01B0 tears the old down (its
//   specialists +0x488 / +0x48C, the lieutenants +0xFC / +0x11C and +0x1BC take their
//   vt+0x108; the garage is deleted; every list's rest loses its occupier; and on every
//   building cell 1..10 a racket whose command has this code is dropped (vt+0x60 /
//   vt+0xB4(0, 0) = 0x526570) and the code's known bit is cleared (vt+0x98 = 0x5256C0).
//   The code is the first successor's too, so its rackets go as well. Then the old
//   command is deleted (vt+8).
// Reductions: the lists are the recode's cells and persons in store order (no
// list order is kept); the pool +0x13C is every rank-29 man of the gang, the lieutenants
// and their heads among them once 0x6D6DA0 has re-made them; the +0x1BC heads are
// the rank-28 men that release left (under no lieutenant); the garage is the vehicle
// stock in slot order (sedans, trucks, speedsters); the armour slot 4 has no retail word
// and stays with the slot; the old command is its designated boss, whom the delete takes
// off the map (destroy_person).
// NOT ESTABLISHED: what the deleted class-28 object's arms +0x184..+0x198 become (the
// recode keeps them on the man).
bool World::succession_survive(std::size_t g, std::uint32_t old_b1, const std::string& old_name,
                               int v194) {
    auto& all = entities_.all_mutable();
    const int gi = static_cast<int>(g);
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    const int split_loyalty =
        data::constant_or(constants_, data::GameConstants::kSplitLoyalty, 192);
    const int split_hostility =
        data::constant_or(constants_, data::GameConstants::kSplitHostility, 64);
    const std::int32_t start_bombs =
        data::constant_or(constants_, data::GameConstants::kStartingExplosives, 3);

    // var_68 / var_6C.
    std::array<bool, 4> free_slot{};
    int free_n = 0;
    for (std::size_t s = 0; s < 4; ++s)
        if (s >= gangs_.size() || !gangs_[s].active) {
            free_slot[s] = true;
            ++free_n;
        }
    if (!free_slot[g]) {
        free_slot[g] = true;
        ++free_n;
    }
    // SURVIVE-B (2): the pool +0x13C, never the +0x15C men (Entity::parked).
    const auto is_hood = [&](const Entity& e) {
        return e.kind == EntityKind::Person && e.alive && e.gang == gi && e.raw_tag == 29 &&
               !e.parked;
    };

    // The +0x1BC walk.
    // The pool +0x13C and +0x1BC are walked in store order; retail walks its lists.
    std::vector<std::size_t> pool;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (is_hood(all[i])) pool.push_back(i);
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != gi || e.raw_tag != 28 ||
            e.type_index == 31 || e.source_section == 15)
            continue;
        const auto i1 = static_cast<std::uint32_t>(i) + 1;
        for (Cell& c : grid_->cells_mutable())
            if (c.runner_entity == i1 && c.type >= 1 && c.type <= 10) c.runner_entity = 0;
        for (Entity& m : all)
            if (m.crew_leader_index1 == i1) {
                m.crew_leader_index1 = 0;
                m.head_index1 = 0;   // ROSTER-LINKS: both links, as the release writes them
            }
        lieutenant_areas_.erase(i1);
        e.raw_tag = 29;
        e.type_index = 29;
        e.crew_leader_index1 = 0;
        e.head_index1 = 0;
        // C19 (4a.6): the new class-29 record stands on the pool at the HQ
        // (16331 / 16192 / 19033 / 19274 at g1's (107,47)) and carries nothing of the old
        // object past the base copy: +0x184..+0x198 are no arm words on either side, so the
        // recode's lieutenant stock, box and team name go. CHOICE: a man aboard a car or in
        // custody stays where he is (the reset's own guard; the journeys and the escort own
        // those states).
        e.lt_armory = {};
        e.team_box = 0;
        e.team_name.clear();
        if (!e.aboard && !e.custody && !e.arrested && gangs_[g].hq_col >= 0 &&
            gangs_[g].hq_row >= 0) {
            orders_.clear(i);
            movement_.cancel_goto(i);
            e.fine_col = static_cast<std::uint16_t>(gangs_[g].hq_col);
            e.fine_row = static_cast<std::uint16_t>(gangs_[g].hq_row);
            e.sub_x = 48;
            e.sub_y = 48;
            // CANCEL-GOTO-REVIEW: the new record has no goal, so no step either
            // (the step is the walk goal's, 0x5D2740 L605-L610): he stands on the HQ point.
            movement_.halt_walk(e, i, *rng_);
        }
        pool.push_back(i);
    }
    // The pool walk.
    std::vector<std::size_t> v5c, v90;
    for (const std::size_t i : pool) {
        Entity& e = all[i];
        e.crew_leader_index1 = 0;
        e.head_index1 = 0;   // ROSTER-LINKS: 0x6D1410 @0x6D1A24 / @0x6D1A37
        orders_.clear(i);
        if (static_cast<int>(e.loyalty) > split_loyalty) {
            release_gang_member(i, false);
            continue;
        }
        const int hf = static_cast<int>(e.attitude_hostility[g]) -
                       static_cast<int>(e.attitude_fear[g]);
        (hf > split_hostility && free_n > 1 ? v90 : v5c).push_back(i);
    }
    const auto best_of = [&](const std::vector<std::size_t>& v) {
        std::size_t b = kNone;
        int bs = 0;
        for (const std::size_t i : v) {
            const int s = static_cast<int>(all[i].intelligence) + 4 * all[i].organisation;
            if (b == kNone || s > bs) {
                b = i;
                bs = s;
            }
        }
        return b;
    };
    // The lists (0x6E0890's arms, as gang_wealth_rating reads them).
    // The cell lists +0x1DC / +0x21C / +0x1FC / +0x23C / +0x25C in store order; retail's
    // share takes each list's head, so the list model decides which cells stay.
    const auto arm_ok = [](const Cell& c) {
        return c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.works_state != 3 &&
               c.pending_disposal() != 1 && c.closed_weeks == 0;
    };
    std::vector<Cell*> premises_l, legal_l, racket_l, t6_l, t7_l;
    for (Cell& c : grid_->cells_mutable()) {
        if (!arm_ok(c)) continue;
        if (c.premises) {
            if ((c.type == 2 || c.type == 3 || c.type == 9) && c.premises->owner_gang == gi)
                premises_l.push_back(&c);
            continue;
        }
        if (c.runner_gang == gi) {
            if (c.type == 3 || c.type == 9) legal_l.push_back(&c);
            else if (c.type == 6) t6_l.push_back(&c);
            else if (c.type == 7) t7_l.push_back(&c);
        } else if ((c.type == 3 || c.type == 9) && c.racket_gang == gi && c.works_state == 0) {
            racket_l.push_back(&c);
        }
    }
    const auto give_cell = [&](Cell& c, int to) {   // vt+0xAC: the occupier moves
        conceal_cell_from_gang(c, gi);
        set_gang_host(*grid_, c, to);   // merge 35: S36's 0x525710 claim steps (vt+0xAC)
        c.runner_entity = 0;
        reveal_cell_to_gang(*grid_, c.fine_col, c.fine_row, to);
    };
    const auto pick_hq = [&]() -> Cell* {
        Cell* hq = nullptr;
        for (Cell* c : premises_l)
            if (c->premises->status == 0 && c->premises->ill_type == 10) {
                hq = c;
                break;
            }
        if (!hq)
            for (Cell* c : premises_l)
                if (c->premises->status == 0) {
                    c->premises->ill_type = 10;
                    hq = c;
                    break;
                }
        if (hq) premises_l.erase(std::find(premises_l.begin(), premises_l.end(), hq));
        return hq;
    };
    // The HQ's front leaves the legal list with it (@0x6D23E1-@0x6D25A0).
    const auto hq_front = [&](Cell& hq) -> Cell* {
        Cell* front = grid_->at_mutable(hq.premises->tile_col, hq.premises->tile_row);
        if (!front || front->type != 3) return nullptr;
        const auto it = std::find(legal_l.begin(), legal_l.end(), front);
        if (it == legal_l.end()) return nullptr;
        legal_l.erase(it);
        return front;
    };
    const auto rebuild_command = [&](std::size_t s, std::size_t heir, Cell& hq) {
        GangDef& d = gangs_[s];
        const GangDef& old = gangs_[g];
        Entity& h = all[heir];
        orders_.clear(heir);
        h.gang = static_cast<int>(s);
        h.raw_tag = 31;
        h.crew_leader_index1 = 0;
        h.head_index1 = 0;   // ROSTER-LINKS: the new 0x844 command carries no link
        h.wage = 0;
        gang_boss_index1_[s] = static_cast<std::uint32_t>(heir) + 1;
        justice_.set_gang_commands(gang_boss_index1_);   // CLASS30-READERS
        meetings_.set_gang_commands(gang_boss_index1_);
        if (s != g) {
            d.stance = old.stance;
            d.pending_stance = old.pending_stance;   // C19 4b: +0x4BF copied ([2,2,2,1])
            d.hostility_snapshot = old.hostility_snapshot;
            d.stance_aggr = old.stance_aggr;
            d.cash = 0;
            d.ledger = GangLedger{};
            d.depot = GangDepot{};
            d.garage_vehicles = 0;
            d.need_vehicles = false;
            d.week_protection_take = 0;
            d.week_raid_take = 0;
            d.accountant_index1 = 0;
            d.attorney_index1 = 0;
            if (armories_.size() >= (s + 1) * kArmorySlots)
                for (int k = 0; k < kArmorySlots; ++k)
                    armories_[s * kArmorySlots + static_cast<std::size_t>(k)] = 0;
            recruit_lists_[s].clear();
        }
        // The new 0x844 command's ctor 0x6CAB20 zeroes +0x4CB..+0x4CD (L406-L408): not
        // campaigning, in slot g as well (C19 4b read +0x4CB 0 on the new command).
        politics_.campaigning[s] = false;
        d.active = true;
        d.human = false;
        d.elim_week = 0;
        for (std::size_t k = 0; k < 4; ++k) d.hostility[k] = h.attitude_hostility[k];
        d.hostility[s] = 106;
        for (auto& wk : d.hostility_window) wk.fill(0);
        const int opp = victory_.opponents_ai;
        const std::uint32_t roll = rng_->next_u32();   // 0x6CAB20 L288-L300
        std::size_t row;
        if (opp == 0) row = roll % 8;
        else if (opp == 1) row = 8 + roll % 8;
        else if (opp == 2) row = 16 + roll % 8;
        else row = roll % 24;
        for (int k = 0; k < 7; ++k)
            d.profile[static_cast<std::size_t>(k)] = kGangCtorProfiles[row][k];
        d.failed_kinds = 0;
        d.ai_recruit_latch = 0;
        d.fbi_suspicion = h.suspicion;
        strategies_[s & 3].set_root(49);
        hq.premises->owner_gang = static_cast<std::int8_t>(s);
        d.hq_col = hq.fine_col;
        d.hq_row = hq.fine_row;
        d.hideaway_col = hq.fine_col;   // NEW-HQ: +0x2D6 / +0x2D8 too (@0x6D23C5)
        d.hideaway_row = hq.fine_row;
    };

    // The old command is deleted at the end (vt+8): the recode's designated boss.
    if (old_b1 > 0 && old_b1 <= all.size() && all[old_b1 - 1].kind == EntityKind::Person)
        destroy_person(old_b1 - 1);
    gang_boss_index1_[g] = 0;
    justice_.set_gang_commands(gang_boss_index1_);   // CLASS30-READERS
    meetings_.set_gang_commands(gang_boss_index1_);

    // The first successor.
    const std::size_t heir1 = best_of(v5c);
    Cell* hq1 = pick_hq();
    if (hq1) hq_front(*hq1);
    const bool first = heir1 != kNone && hq1 != nullptr;
    if (first) {
        v5c.erase(std::find(v5c.begin(), v5c.end(), heir1));
        rebuild_command(g, heir1, *hq1);
        free_slot[g] = false;
    } else {
        for (const std::size_t i : v5c) release_gang_member(i, false);
        v5c.clear();
    }
    // The second successor.
    const std::size_t heir2 = best_of(v90);
    Cell* hq2 = pick_hq();
    Cell* front2 = hq2 ? hq_front(*hq2) : nullptr;
    std::size_t k_free = kNone;
    for (std::size_t s = 0; s < 4 && k_free == kNone; ++s)
        if (free_slot[s]) k_free = s;
    std::size_t s2 = kNone;
    if (heir2 != kNone && hq2 != nullptr && k_free != kNone) {
        const std::size_t slot = k_free + 1;   // retail's Block
        if (slot < 4 && slot < gangs_.size() && slot != g && !gangs_[slot].active) s2 = slot;
        sim_log("succession: g%zu second successor, free byte %zu -> slot %zu%s", g, k_free,
                slot, s2 == kNone ? " (would orphan a command: CHOICE, not built)" : "");
    }
    if (s2 != kNone) {
        v90.erase(std::find(v90.begin(), v90.end(), heir2));
        rebuild_command(s2, heir2, *hq2);
        if (front2) give_cell(*front2, static_cast<int>(s2));
        for (const std::size_t i : v90) {
            all[i].gang = static_cast<int>(s2);
            all[i].crew_leader_index1 = 0;
            all[i].head_index1 = 0;
        }
    } else {
        for (const std::size_t i : v90) release_gang_member(i, false);
        v90.clear();
    }

    // The share.
    const int share1 = first && v194 > 0 ? 100 * static_cast<int>(v5c.size()) / v194 : 0;
    const int share2 = s2 != kNone && v194 > 0 ? 100 * static_cast<int>(v90.size()) / v194 : 0;
    const auto split = [&](std::vector<Cell*>& l) {   // the head's Block% stays with g
        const std::size_t keep =
            std::min(l.size(), l.size() * static_cast<std::size_t>(share1) / 100);
        std::vector<Cell*> rest(l.begin() + static_cast<std::ptrdiff_t>(keep), l.end());
        l.resize(keep);
        return rest;
    };
    std::vector<Cell*> legal_r = split(legal_l), racket_r = split(racket_l),
                       premises_r = split(premises_l), t6_r = split(t6_l), t7_r = split(t7_l);
    // The garage; Block% of it by random picks.
    // The garage +0x19C in slot order (sedans, trucks, speedsters).
    static constexpr int kCarSlots[3] = {kArmorySedan, kArmoryTruck, kArmorySpeedster};
    std::vector<int> garage;
    std::array<std::int32_t, 3> kept_cars{};
    const bool has_arm = armories_.size() >= (g + 1) * kArmorySlots;
    if (has_arm)
        for (int k = 0; k < 3; ++k)
            for (std::int32_t n = 0; n < armories_[g * kArmorySlots + kCarSlots[k]]; ++n)
                garage.push_back(k);
    if (share1 > 0) {
        const int take = share1 * static_cast<int>(garage.size()) / 100;
        for (int t = 0; t < take && !garage.empty(); ++t) {
            const std::size_t at = rng_->next_u32() % garage.size();   // 0x408D96(0)
            ++kept_cars[static_cast<std::size_t>(garage[at])];
            garage.erase(garage.begin() + static_cast<std::ptrdiff_t>(at));
        }
    }
    // The stock dwords 203..208 (the six weapon words) and the cash 325.
    static constexpr int kWordSlots[6] = {kArmoryTwinPistols, kArmoryPistol, kArmoryShotgun,
                                          kArmoryRifle,       kArmoryTommy,  kArmoryBomb};
    std::array<std::int32_t, 6> word{}, word1{};
    if (has_arm)
        for (std::size_t k = 0; k < 6; ++k) word[k] = armories_[g * kArmorySlots + kWordSlots[k]];
    std::int64_t cash_old = gangs_[g].cash, cash1 = 0;
    if (share1 > 0) {
        for (std::size_t k = 0; k < 6; ++k) {
            word1[k] = word[k] * share1 / 100;
            word[k] -= word1[k];
        }
        cash1 = cash_old * share1 / 100;
        cash_old -= cash1;
    } else if (first) {
        word1[5] = start_bombs;   // +0x340 = dword_902848; nothing was shared
    }
    if (share2 > 0) {
        const int to = static_cast<int>(s2);
        for (Cell* c : legal_r) give_cell(*c, to);
        for (Cell* c : t6_r) give_cell(*c, to);
        for (Cell* c : t7_r) give_cell(*c, to);
        for (Cell* c : racket_r) {   // vt+0xB4(new, 0)
            grid_->step_block_claim(c->fine_col, c->fine_row, gi, -1);
            conceal_cell_from_gang(*c, gi);
            c->racket_gang = static_cast<std::int8_t>(to);
            grid_->step_block_claim(c->fine_col, c->fine_row, to, +1);
            reveal_cell_to_gang(*grid_, c->fine_col, c->fine_row, to);
        }
        for (Cell* c : premises_r) c->premises->owner_gang = static_cast<std::int8_t>(to);
        legal_r.clear();
        t6_r.clear();
        t7_r.clear();
        racket_r.clear();
        premises_r.clear();
        if (armories_.size() >= (s2 + 1) * kArmorySlots) {
            std::int32_t* a2 = &armories_[s2 * kArmorySlots];
            for (const int k : garage) {
                ++a2[kCarSlots[k]];
                ++gangs_[s2].garage_vehicles;
            }
            for (std::size_t k = 0; k < 6; ++k) a2[kWordSlots[k]] = word[k];
        }
        garage.clear();
        gangs_[s2].cash = cash_old;
    } else if (s2 != kNone && armories_.size() >= (s2 + 1) * kArmorySlots) {
        armories_[s2 * kArmorySlots + kArmoryBomb] = start_bombs;
    }

    // The tail.
    if (cash_old >= 0) {
        if (first) news_book_.push_back({19, old_b1, news_command_name(g)});
    } else {
        news_book_.push_back({20, old_b1, old_name});
    }
    sim_log("succession: g%zu survive path: pool %d, kept %zu, split-off %zu, first %d "
            "(share %d), second slot %d (share %d)",
            g, v194, v5c.size() + (first ? 1u : 0u), v90.size() + (s2 != kNone ? 1u : 0u),
            first ? 1 : 0, share1, s2 == kNone ? -1 : static_cast<int>(s2), share2);
    if (!first) return false;   // the elimination arm tears the slot down

    // 0x6E01B0 on the old command; slot g is now the first successor's.
    GangDef& me = gangs_[g];
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.gang != gi) continue;
        const auto i1 = static_cast<std::uint32_t>(i) + 1;
        const bool specialist = i1 == me.accountant_index1 || i1 == me.attorney_index1;
        const bool lieutenant = (e.raw_tag == 28 && e.type_index == 31) ||
                                (e.raw_tag == 31 && i1 != gang_boss_index1_[g]);
        // SURVIVE-B (2): the old command's +0x15C men take their vt+0x108 too
        // (0x6E01B0 @0x6E068D-@0x6E06E8, after the pool's at @0x6E0626).
        if (specialist || lieutenant || e.parked) release_gang_member(i, false);
    }
    const auto vacate = [&](std::vector<Cell*>& l) {
        for (Cell* c : l) {
            conceal_cell_from_gang(*c, gi);
            c->runner_gang = -1;
            c->runner_entity = 0;
        }
    };
    vacate(legal_r);
    vacate(t6_r);
    vacate(t7_r);
    for (Cell* c : premises_r) remove_premises(c->fine_col, c->fine_row);
    for (Cell& c : grid_->cells_mutable()) {
        if (c.type < 1 || c.type > 10) continue;
        if (c.racket_gang == gi) {
            grid_->step_block_claim(c.fine_col, c.fine_row, gi, -1);
            c.racket_gang = -1;
            c.racket_level = 0;
            c.biz_prot_demand = 0;
        }
        conceal_cell_from_gang(c, gi);
    }
    me.cash = cash1;
    if (has_arm) {
        std::int32_t* a = &armories_[g * kArmorySlots];
        for (std::size_t k = 0; k < 3; ++k) a[kCarSlots[k]] = kept_cars[k];
        for (std::size_t k = 0; k < 6; ++k) a[kWordSlots[k]] = word1[k];
        me.garage_vehicles = kept_cars[0] + kept_cars[1] + kept_cars[2];
    }
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].gang == gi && all[i].kind == EntityKind::Person) orders_.clear(i);
    return true;
}

// ---- [gang-AI] AI-gang succession/elimination -----------------------------
// GangAI_Succession 0x6D1410 (thunk 0x404C5A), run from the weekly rollover's
// dead-gang pass (0x65FA00 step 19): for each ACTIVE AI gang in a
// collapsed state — boss dead (+0x24 fate bits) / boss convicted (+0x4CD) /
// treasury negative (+0x514 < 0) — either a successor takes over behind the
// competitive gates, or the gang is eliminated (active byte cleared), which
// is what makes WinEliminate reachable.
//
// Survive-as-successor gates (decomp lines 328-341/384-387, thresholds
// verified in): strength >= min(rivals) AND >= max/5; territory
// (0x4125C0 block count) same; cash >= 2000 AND >= min AND >= max/5;
// >= 3 gangsters; city unclaimed blocks (0x404BBF) >= 100. min/max are over
// the OTHER live gangs including the human.
//
// (.1): the survive path is ported from 0x6D1410
// (succession_survive above): the class-28 heads made hoods, the pool walk with its
// release and its split by the attitude bytes, the first successor (heir 0x6D3810,
// HQ from the premises list) in the gang's own slot, the second successor (the
// split-off men) in a free slot, the 100 * new / old share of the lists, the garage
// and the stock, then 0x6E01B0 on what is left. The successor's profile re-rolls
// from the ctor's 24x7 band table at city+0x1628 (0x6CAB20 L288-L311; scenario
// authored profiles apply at LOAD only).
void World::run_weekly_succession() {
    if (!grid_) return;
    const std::size_t n = gangs_.size();
    auto& all = entities_.all_mutable();

    // Alive-member counts per gang (0x6D8B80 strength analog).
    std::array<int, 4> strength{};
    for (const Entity& e : all) {
        if (e.kind != EntityKind::Person || !e.alive || e.custody) continue;
        if (e.gang >= 0 && e.gang <= 3) ++strength[static_cast<std::size_t>(e.gang)];
    }
    // City unclaimed-block count (Map_CountUnclaimedBlocks 0x666BC0).
    int unclaimed = 0;
    for (std::uint32_t br = 0; br < grid_->height(); ++br)
        for (std::uint32_t bc = 0; bc < grid_->width(); ++bc) {
            const auto* cl = grid_->block_claims(bc, br);
            if (!cl) continue;
            bool any = false;
            for (int k = 0; k < 4; ++k)
                if ((*cl)[static_cast<std::size_t>(k)] > 0) any = true;
            if (!any) ++unclaimed;
        }

    for (std::size_t g = 0; g < n && g < 4; ++g) {
        GangDef& me = gangs_[g];
        if (me.human || !me.active) continue;   // step 19 runs AI gangs only

        // Trigger (0x65FA00: fate bits | convicted byte | cash < 0). The
        // recode's boss = the designated tag-31 (conviction strips e.gang,
        // so the index latched at load is the identity anchor). A gang with
        // no living members at all is collapsed regardless of boss modeling
        // (scenes without tag-31 records still get an elimination path).
        bool boss_gone = false;
        int fallen_bosses = 0;
        const std::uint32_t b1 = gang_boss_index1_[g];
        if (b1 > 0 && b1 <= all.size()) {
            const Entity& b = all[b1 - 1];
            boss_gone = !b.alive || b.convicted;
            if (boss_gone) fallen_bosses = 1;
        }
        const bool broke = me.cash < 0;
        const bool empty = strength[g] == 0;
        if (!boss_gone && !broke && !empty) continue;
        // 0x6D1410's head books a cat-20 record (0x439920 via
        // 0x4033F5 @L288) for a command whose treasury +1300 is negative —
        // the paper's BROKE! story. The record names the command as it
        // stands now (the flat model reuses the slot for the heir).
        const std::uint32_t news_old_b1 = gang_boss_index1_[g];
        const std::string news_old_name = news_command_name(g);
        if (broke) news_book_.push_back({20, news_old_b1, news_old_name});

        // Competitive gates vs the OTHER live gangs (min/max incl. human).
        // S19: the strength operand is 0x6D8B80 (thunk 0x40715D, L309 for each
        // other gang, L336 for this one), the people on the gang's lists
        // (gang_list_strength): a member held at a station still counts, a
        // section-15 owner never does. Its count starts at 1 for the command
        // itself, so the fallen leader of this gang still counts once.
        std::array<int, 4> listed{};
        for (std::size_t i = 0; i < n && i < 4; ++i) listed[i] = gang_list_strength(i);
        listed[g] += fallen_bosses;
        int min_s = 10000, max_s = 0, min_t = 10000, max_t = 0;
        std::int64_t min_c = 100000000, max_c = 0;
        for (std::size_t i = 0; i < n && i < 4; ++i) {
            if (i == g || !gangs_[i].active) continue;
            const int s = listed[i];
            const int t = grid_->claimed_blocks(static_cast<int>(i));
            const std::int64_t c = gangs_[i].cash;
            if (s < min_s) min_s = s;
            if (s > max_s) max_s = s;
            if (t < min_t) min_t = t;
            if (t > max_t) max_t = t;
            if (c < min_c) min_c = c;
            if (c > max_c) max_c = c;
        }
        const int my_t = grid_->claimed_blocks(static_cast<int>(g));
        // S45: the `members >= 3` operand is v194, the pool's count +0x148 that
        // L384 reads after 0x6D6DA0 (L354) has released every lieutenant to it; 0x6D6DA0
        // runs only past the strength / territory / cash gates (L328-L341 jump to LABEL_47
        // first). The recode read the list strength here.
        const bool gates =
            listed[g] >= min_s && listed[g] >= max_s / 5 &&
            my_t >= min_t && my_t >= max_t / 5 &&
            me.cash >= 2000 && me.cash >= min_c && me.cash >= max_c / 5;
        const int v194 = gates ? succession_release_teams(g) : 0;
        const bool survive = gates && v194 >= 3 && unclaimed >= 100;
        // SG5-05 gate instrument (QA round 5 FIX half): one line per boss-
        // death evaluation naming every operand of the 0x6D1410 survival
        // gates, so soaks adjudicate heirless rounds without forensics.
        // The min/max competitors INCLUDE the human seat — retail-verified
        // (0x6D1410 disasm 0x6D155A..0x6D166C scans city slots 0-3 gated
        // only on the active byte +0x20C[g], skipping self; the cash gates
        // at 0x6D164D/0x6D1659/0x6D1664 are >= 2000, >= min, >= max/5).
        sim_log("succession-gate: g%zu trigger(boss %d broke %d empty %d) "
                "str %d [min %d max/5 %d] terr %d [min %d max/5 %d] "
                "cash $%lld [floor 2000 min $%lld max/5 $%lld] "
                "members %d pool %d unclaimed %d -> %s",
                g, boss_gone ? 1 : 0, broke ? 1 : 0, empty ? 1 : 0,
                listed[g], min_s, max_s / 5, my_t, min_t, max_t / 5,
                static_cast<long long>(me.cash), static_cast<long long>(min_c),
                static_cast<long long>(max_c / 5), strength[g], v194, unclaimed,
                survive ? "SURVIVE" : "ELIMINATE");

        // The survive path of 0x6D1410 (succession_survive). It
        // returns true when the first successor took slot g; otherwise the old command
        // is torn down as at elimination and slot g closes (0x65FA00 L398-L404 reads the
        // slot again and clears its enable byte).
        bool first_built = false;
        if (survive) first_built = succession_survive(g, news_old_b1, news_old_name, v194);
        if (!first_built) {
            // ---- elimination (enable byte 0) --------------------------------
            sim_log("elimination: gang %zu '%s' collapses (boss_gone %d, "
                    "broke %d, empty %d; cash $%lld, strength %d)",
                    g, me.name.c_str(), boss_gone ? 1 : 0, broke ? 1 : 0,
                    empty ? 1 : 0, static_cast<long long>(me.cash),
                    strength[g]);
            me.active = false;
            me.elim_week = static_cast<std::uint16_t>(
                week_ > 0xFFFF ? 0xFFFF : week_);   // tombstone
            gang_boss_index1_[g] = 0;
            justice_.set_gang_commands(gang_boss_index1_);   // CLASS30-READERS
            meetings_.set_gang_commands(gang_boss_index1_);
            // The release below takes a front off the gang with its
            // owner, and the assets teardown further down finds the gang's run
            // businesses by runner_gang. Their knownness teardown is
            // done here first, so it reaches the same cells it always did.
            for (Cell& c : grid_->cells_mutable())
                if (c.runner_gang == static_cast<int>(g))
                    conceal_cell_from_gang(c, static_cast<int>(g));
            // Members orphaned to "gang 15" (no gang — the release
            // semantics); their queues abort (Gang_AbortAllOrders 0x6E01B0).
            for (std::size_t i = 0; i < all.size(); ++i) {
                Entity& e = all[i];
                if (e.gang != static_cast<int>(g)) continue;
                // Each person through the one release (the specialist
                // slots empty with them); the gang's cars just lose the gang.
                // 0x6E01B0 does not call 0x6D87A0, so no settled toll.
                if (e.kind == EntityKind::Person) release_gang_member(i, false);
                e.gang = -1;
                e.wage = 0;
                e.crew_leader_index1 = 0;
                e.head_index1 = 0;
            }
            // Assets freed: rackets end, runner businesses revert to their
            // civilian occupiers, premises close, block claims clear.
            std::vector<std::pair<std::uint32_t, std::uint32_t>> closing;
            for (Cell& c : grid_->cells_mutable()) {
                if (c.racket_gang == static_cast<int>(g)) {
                    // teardown: the collapsing gang's markers leave
                    // — its knownness bits drop with them.
                    conceal_cell_from_gang(c, static_cast<int>(g));
                    c.racket_gang = -1;
                    c.racket_level = 0;
                }
                if (c.runner_gang == static_cast<int>(g)) {
                    conceal_cell_from_gang(c, static_cast<int>(g));
                    c.runner_gang = -1;
                    c.runner_entity = 0;
                }
                if (c.premises && c.premises->owner_gang == static_cast<int>(g))
                    closing.emplace_back(c.fine_col, c.fine_row);
            }
            for (const auto& [fc, fr] : closing) remove_premises(fc, fr);
            for (std::uint32_t br = 0; br < grid_->height(); ++br)
                for (std::uint32_t bc = 0; bc < grid_->width(); ++bc)
                    if (auto* cl = const_cast<std::array<std::uint8_t, 4>*>(
                            grid_->block_claims(bc, br)))
                        (*cl)[g] = 0;
            if (armories_.size() >= (g + 1) * kArmorySlots)
                for (int s = 0; s < kArmorySlots; ++s)
                    armories_[g * kArmorySlots + s] = 0;
            me.armory_budget = 0;
            me.garage_vehicles = 0;
            me.need_vehicles = false;
            me.ledger = GangLedger{};
            me.depot.fresh.fill(0);
            me.depot.carry.fill(0);
            me.depot.inbox.fill(0);
            me.depot.aged.fill(0);
            me.depot.for_sale.fill(0);
            if (g < 4) politics_.campaigning[g] = false;
            // SG5-06-TOMB: no book row is written here. Retail's
            // elimination is 0x65FA00 L396-L420: 0x6D1410 (thunk 0x404C5A),
            // whose failing gates jump to LABEL_47 -> 0x6E01B0 (thunk
            // 0x4017BC: the gang's lists, orders and cell ties), then the
            // enable byte city+0x20C+g := 0. Neither touches a +0x18 book,
            // the +0x4BB / +0x4BF stances, the +0x4C7 aggression, the +0x52C
            // window or the +0x81E snapshot, of this gang or any other. The
            // rows toward the dead slot stay as they stood (the stance
            // machine 0x6DD950 keeps writing them) and every consumer gates
            // on `active`. The old SG5-06 write (106 / Peace both ways) was
            // a recode choice.
        }
    }
}
// ---- [/gang-AI] ------------------------------------------------------------

// The order 0x6CFB30 walks a gang's people in for their weekly
// reset vt+0x50 (0x460300 for a hood; a lieutenant's 0x48E140 resets his own men at L302-L327,
// the +0x1A0 list, ahead of his own reset at its tail L1312). Its lists, in order:
//  1. +0x13C, the pool (L936-L977);
//  2. +0x27C, the candidates: re-listed on the city (0x40829C) and freed (L981-L1004); they
//     have no employer, so no reset step reaches them (the recode walks gang members only);
//  3. +0x15C (L1068-L1115): each man's +0x54 order is deleted and, unless held (+0x84 bit 7),
//     he moves to the pool (0x40600A / 0x40385F) before his reset; a held one stays with no
//     reset. -B: the men Entity::parked marks (a lieutenant held at his weekly);
//  4. +0xFC (L1117-L1145), each lieutenant's weekly 0x48E140: his men first, then him;
//  5. +0x11C (L1146-L1172): the recode does not tell its records from +0xFC's, so they walk
//     in step 4;
//  6. +0x1BC (L1174-L1215): a man not posted (+0x150 bit 0), dead or held is re-made as a
//     0xCC hood on the pool before his reset; a posted one resets (his 0x4C3AA0 weekly).
//     The recode's posted manager is the runner a cell names (posted_managers), so every
//     man of this list is posted and none is re-made;
//  7. the specialists +0x488 / +0x48C (L1219-L1224).
// The recode derives each list from its state: the pool = the men with no crew head, the
// +0xFC heads = the rank-28 / 31 men with no crew head of their own (a sub-head walks inside
// his head's walk, his own men before him), the +0x1BC men = the posted managers. CHOICE:
// within each list the store's order (retail's is each list's insertion order, which the
// recode does not keep), and a gang member on none of these (a section-15 owner, a man
// whose head is gone) walks after the specialists in store order, as the walk read him
// before. The boss (kind 30, no person reset) is left to the walk's own skip.
std::vector<std::size_t> World::weekly_reset_order(std::size_t g) const {
    std::vector<std::size_t> order;
    const auto& all = entities_.all();
    const auto member = [&](std::size_t i) {
        const Entity& e = all[i];
        return e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(g) &&
               ((e.raw_tag >= 26 && e.raw_tag <= 31) || e.source_section == 0xFF);
    };
    std::vector<char> placed(all.size(), 0);
    const auto put = [&](std::size_t i) {
        if (i < all.size() && !placed[i] && member(i)) {
            placed[i] = 1;
            order.push_back(i);
        }
    };
    const std::vector<char> posted = posted_managers(grid_ ? &*grid_ : nullptr, all.size());
    const GangDef* gd = g < gangs_.size() ? &gangs_[g] : nullptr;
    const auto specialist = [&](std::size_t i) {
        return gd && (i + 1 == gd->accountant_index1 || i + 1 == gd->attorney_index1);
    };
    const auto is_head = [&](const Entity& e) { return e.raw_tag == 28 || e.raw_tag == 31; };
    // 1. the pool +0x13C (a parked man is on +0x15C, not here).
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!member(i) || is_head(e) || posted[i] || specialist(i) || e.parked) continue;
        if (e.crew_leader_index1 == 0) put(i);
    }
    // 3. +0x15C (B), held or not: the walk resets only the freed ones.
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].parked) put(i);
    // 4. / 5. the heads: each one's men (and sub-heads, theirs first), then him.
    const auto walk_head = [&](const auto& self, std::size_t h, int depth) -> void {
        if (depth < 8)
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (i == h || placed[i] || !member(i) || posted[i] || specialist(i)) continue;
                if (all[i].crew_leader_index1 != h + 1) continue;
                if (is_head(all[i])) self(self, i, depth + 1);
                else put(i);
            }
        put(h);
    };
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!member(i) || !is_head(e) || posted[i] || specialist(i) || placed[i]) continue;
        if (e.source_section == 15 && e.raw_tag == 28) continue;   // on no gang list
        if (e.crew_leader_index1 == 0 || e.crew_leader_index1 == i + 1)
            walk_head(walk_head, i, 0);
    }
    // 6. +0x1BC, the posted managers.
    for (std::size_t i = 0; i < all.size(); ++i)
        if (posted[i] && !specialist(i)) put(i);
    // 7. the specialists.
    if (gd) {
        if (gd->accountant_index1 != 0) put(gd->accountant_index1 - 1);
        if (gd->attorney_index1 != 0) put(gd->attorney_index1 - 1);
    }
    for (std::size_t i = 0; i < all.size(); ++i) put(i);
    return order;
}

// Weekly crew morale (Person_weeklyReset 0x460300 steps 6-8).
// SG5-03 recomposition (QA round 6): the satisfaction channel now runs the
// RETAIL per-person ladder against the ratcheted wage expectation instead of
// double-mapping the gang pay level.
//   §6 demand: base 100 for tags 26/27/31, 50 for 28/29, + stat channels
//   that are ALL zero-contribution for the recode's members (experience
//   skill +0x80 is ctor-zero, stars start 0, own-gang fear/hostility both
//   init 128 and cancel) — so demand = the rank base; documented staging.
//   §6 ratchet: expected = max(expected, wage); if expected + 20 < demand
//   -> expected = demand. With static recode wages this is a pure function
//   of (wage, tag) — recomputed weekly, nothing new serialized.
//   §7 satisfaction vs the ACTUAL wage: diff = expected - wage; diff <= 0
//   -> +4; 0 < diff <= 20 -> neutral; else ratio = 100*wage/expected:
//   >76 -> -4, >51 -> -8, >26 -> -16, >1 -> -32, <= 1 -> -64.
// Retail's +0x7E (actual wage) does NOT change on half/no-pay weeks — the
// pay-level pain arrives via the ladder's crew-wide hits (-16/-48), which
// gang_finance.cpp already applies at pay time (0x6D3D20/0x6D40A0); the old
// morale-side -8/-64 re-map double-counted them and, with no demand ratchet,
// ratcheted every full-pay roster to the 251 cap — the SG5-03 "machinery
// visibly not reacting" signature (c3 seed 91120555: full pay + recruiting
// into the hole + zero defections to the broke line). The bottom-band $24
// hires now slow-churn out in ~8 weeks exactly like retail's underpaid
// hoods (ratio 48% -> -16/wk), and a no-pay week nets -48+4 = -44/wk =
// defection within ~3 no-pay weeks from the 128 band (the contract).
// Then the §8 defection test: a member whose loyalty fell below 0x10 LEAVES
// the gang (0x40819D leave-gang + defection event) — the original's organic
// downsizing. The tag-31 boss never defects (the boss IS the gang — retail's
// kind-30 gang object; his fate runs the succession pass); captives
// (custody) are skipped like retail's captive gate. Retail also raises crew
// hostility toward the own gang (+8/+32, 0x6D3E70) and per-penalty +4 — the
// recode models member morale through `loyalty` only, so that channel folds
// into the loyalty hits (documented staging). Authored rosters carry wage 0
// by the recode's model (their pay is baked into scenario running costs) —
// they are exempt from the demand ratchet and only heal.
// (2026-11): the paragraphs above are the pass's history. It now reads
// the stored demand and the full role figure, runs ahead of the pay ladder,
// and takes no step for a person without an employer; the comments in the
// body carry the retail lines.
// HUMAN-BUY-SETTLE: every man's weekly deletes his order and clears his queue
// at its head, before any test: 0x4C3AA0 (class 28) L22-L27 (`+0x54` deleted, 0x403BF2 ->
// 0x569230) ahead of its posted test (L43-L45); 0x48E140 (class 31) reaches 0x4C3AA0 through
// 0x4049B2 on every branch (L1295 / L1312 / L1329); 0x460300 (class 29, and the 0x4BEF30 /
// 0x6F9950 chains) L72-L78 ahead of its employer test (L79-L80). The report walk (0x49B700,
// settle_week_buys) runs first, inside the lieutenant's weekly. The AI's orders go with
// run_weekly_gang_ai's recall and run_weekly_crew_morale deletes a wage earner's; this pass
// deletes what the human gang's men still hold after them: the command's person (tag 31, no
// person reset), a posted manager (tag 28, skipped by the reset at L45), a man with no wage,
// a gang with no HQ. So a posted human buyer whose settle failed stands no longer.
// CHOICE (as run_weekly_crew_morale): a held man keeps his order (the escort state rides on
// it) and a man aboard keeps his (the journey owns the seat).
void World::delete_human_week_orders() {
    const auto& all = entities_.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang < 0 || e.gang > 3) continue;
        if (static_cast<std::size_t>(e.gang) >= gangs_.size() ||
            !gangs_[static_cast<std::size_t>(e.gang)].human)
            continue;
        // RAID-RECLASS stage 3: the CHOICE keeps an escorted man's order (the escort
        // rides on it); a held-standing command has no escort and loses his like a free man.
        if ((e.arrested && !e.held_standing) || e.custody || e.aboard) continue;
        const OrderQueue* q = orders_.queue(i);
        if (!q || (!q->has_current() && q->pending_count() == 0)) continue;
        (void)orders_.end_bout_at_reset(i, movement_);
        orders_.clear(i);
        movement_.cancel_goto(i);
    }
}

void World::run_weekly_crew_morale() {
    auto& all = entities_.all_mutable();
    // A manager posted at a cell is passed over. Retail's class-28 / 31
    // weekly 0x4C3AA0 tests +0x150 bit 0 (L43-L45): set, it walks him to his
    // home cell, banks the cell's take and returns (L47-L98); only the other
    // branch calls the base reset (L102 -> 0x6F9950 -> 0x460300). While he
    // holds the post he takes no ratchet, no loyalty step and no leave test.
    // The bit travels with the cell's occupier pointer: the Run / Buy order
    // family sets it as it calls the cell's vt+0xAC (0x4CC360 L41-L57,
    // 0x4CC8F0 L276-L309, 0x4CC070, 0x4CC470, 0x4CCEF0, 0x4CD2E0), the cell
    // clears it as it lets him go (0x627F10 L23, 0x6ED950 L23, 0x525710
    // L162), and the weekly clears it when another person occupies his cell
    // (L62-L68). The recode keeps that pointer as Cell::runner_entity (set
    // by the section-12 occupier at load, the Buy and Run orders and the
    // manager assignment; cleared by the sack, the sale, a flip, a fire,
    // the churn and the runner's death), so "a cell names him its runner"
    // is the bit. The Kill gate (execute_kill) reads the same binding for
    // the cell its target stands in; the reset sends the man to his post
    // itself, so where he stands is not asked here.
    const std::vector<char> posted =
        posted_managers(grid_ ? &*grid_ : nullptr, all.size());
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        GangDef& me = gangs_[g];
        if (!me.active) continue;
        int defected = 0;
        // The gang's lists in 0x6CFB30's order (weekly_reset_order), taken before
        // the walk; a leaver's release below changes no man's place in it.
        const std::vector<std::size_t> walk = weekly_reset_order(g);
        for (const std::size_t i : walk) {
            Entity& e = all[i];
            // A man in custody is walked too. 0x460300's block
            // (L104-L198) is under `if (+0x74)` alone; the held bit 7 gates the HQ
            // setPos (L90) and the leave (L201), not the ratchet or the step. The
            // pass skipped `custody` before.
            if (e.kind != EntityKind::Person || !e.alive)
                continue;
            if (e.gang != static_cast<int>(g)) continue;
            if (!(e.raw_tag >= 26 && e.raw_tag <= 31) &&
                e.source_section != 0xFF)
                continue;
            // +0x84 bit 7: under arrest, or delivered to the station (custody).
            const bool held = e.arrested || e.custody;
            // -B: the +0x15C walk (0x6CFB30 L1063-L1110). A held man (v190[33] & 0x80)
            // stays on the list with no vt+0x50; a freed one leaves it (0x40600A), joins the
            // pool +0x13C (0x40385F) and resets (vt+0x50). CHOICE: a held man keeps his order
            // (retail deletes +0x54 first, L1069-L1074), as the reset below keeps a held
            // man's; the recode's escort state rides on it.
            if (e.parked) {
                if (held) continue;
                e.parked = false;
                e.crew_leader_index1 = 0;
                e.head_index1 = 0;   // ROSTER-LINKS: to the pool, both links (0x6CFB30)
            }
            // 0x460300 L104: the ratchet, the loyalty step and the leave test
            // are one block under `if (+0x74)`, the employer. A person without
            // one takes none of it, the +4 included. The stand-in for +0x74 is
            // a wage over 0, the test the wage bill already uses for "on the
            // gang's lists" (gang_finance.cpp; retail's bill 0x6D3B20 walks
            // those lists and nothing else). Scene1 at load: the 93 list people
            // carry a wage and, in the section-12 stream, their command as the
            // employer OptId (0x42FC50 L87-L95 -> +0x74). The 44 units of the
            // city's mobile list have no employer there and keep their
            // authored word on baked_wage (wage 0). The command's own person
            // authors a wage of 0 and has no person reset at all (kind 30:
            // 0x460300 is reached from 0x4BEF30, 0x6F9950 and 0x75C870 only;
            // an heir sheds his wage at promotion).
            const bool wage_earner = e.wage > 0 && e.raw_tag != 31;
            if (e.raw_tag == 31) continue;                // no person reset
            if (e.raw_tag == 28 && posted[i]) continue;   // 0x4C3AA0 L45
            // +0x9D: 0x460300 L97-L99 adds a week of service, cap
            // 255, ahead of the employer test, so a man in custody ages too; a posted man and
            // the command person, whose weeklies never reach the reset, stand still (the
            // recode derived every person's byte from the week). CHOICE: a person of no gang
            // is not aged (nothing reads his byte; a hire sets 100).
            if (e.age_base != 0xFF) ++e.age_base;
            if (!wage_earner) {
                // The reset runs without the block; L209 still clears the
                // walk-out bit at its end.
                e.leaving = false;
                continue;
            }
            // L104-L107, `if (+0x74) +0x84 |= 0x200000` ahead of the ratchet:
            // he has had a reset with this employer (read by the release 0x6D87A0).
            e.settled = true;
            // 0x460300 L72-L91, ahead of the wage block.
            // The person's order is deleted and his queue cleared (L72-L78,
            // `+0x54`, 0x403BF2 -> 0x569230); then, with an employer (+0x74,
            // L79-L80) and not held (+0x84 bit 7 clear, L90), vt+0x04 setPos to
            // the employer's +0x2D0 (L91): the canonical setPos 0x7125C0 copies
            // the Pos6 to +0x04 and re-registers him in that cell's occupant
            // chain. So every employed member starts the week standing in his
            // gang's HQ cell: the run 2 / run 3 captures' ROSTER rows (+0x04 /
            // +0x06, the current cell) put 85-95% of every gang's members on its
            // HQ cell at each dumped rollover (weeks 1-12). The recode left them
            // wherever the week ended, so a rival's HQ held its leader alone and
            // a Kill on him met no defender (0x665A90 collects by cell).
            // CHOICE: a man riding a car (`aboard`) is left aboard (the recode's
            // journeys own the seat; retail's L83 clears the state bits), and a
            // held man keeps his order too (retail deletes it; the recode's
            // escort state rides on it); the
            // Pos6 sub-cell offsets are 48 / 48 (the Pos6 ctor's), as gang +0x2D0's
            // own are not read here.
            // S20: the order L63-L67 deletes carries his goal stack
            // (order +0x54), so a fight he is in ends here too. Before, the record
            // outlived the reset and two rival hoods set in their HQs kept walking at
            // each other in phase 7 until the recode's update cap.
            (void)orders_.end_bout_at_reset(i, movement_);
            if (!held && !e.aboard && me.hq_col >= 0 && me.hq_row >= 0) {
                orders_.clear(i);
                movement_.cancel_goto(i);
                e.fine_col = static_cast<std::uint16_t>(me.hq_col);
                e.fine_row = static_cast<std::uint16_t>(me.hq_row);
                e.sub_x = 48;
                e.sub_y = 48;
                // CANCEL-GOTO-REVIEW: the step he was on went with the order's
                // goals (L63-L67; the step is the walk goal's, 0x5D2740 L605-L610), so he
                // stands on the HQ point. cancel_goto alone left him in Walk mode and the
                // wander arm carried him up to a cell off it.
                movement_.halt_walk(e, i, *rng_);
            }
            // An unposted lieutenant's weekly 0x48E140 stages his
            // money (L270-L300: the +0x180 box into the illegal lane, less the underpaid
            // cut) before it reaches his reset (the tail L1312 -> 0x4C3AA0 L102 ->
            // 0x6F9950 -> 0x460300). The finance pass banks the box of every man who stays;
            // a man who walks out below banks it first, on the gate as it stood before
            // this reset (his demand not yet raised, his hostility not yet stepped).
            const bool box_underpaid = e.underpaid();
            const int box_block = static_cast<int>(e.attitude_hostility[g]) -
                                  static_cast<int>(e.attitude_fear[g]);
            // fix39b (g3's week-0 take): every head's box is staged here, not only a
            // leaver's. 0x48E140 banks the +0x180 box (L262-L290: illegal lane +0x4F4 += box -
            // cut, the cut only when Block > 64 and wage +0x7E < demand +0x9A) at its head,
            // and reaches this reset only at its tail (L1312), so the gate reads the demand
            // and hostility as they stood before the ratchet below. The finance pass banked
            // the box after it: a head paid his demand at the rollover read as underpaid once
            // the ratchet had raised that demand to his role figure, and lost up to 7/8 of the
            // week's take (Scene1 g3 week 0: 15,630 in its heads' boxes, its cash 29,800 ->
            // 26,722). CHOICE (as): the recode's other box holders bank the same way.
            if (e.team_box != 0 && !held) {
                std::int32_t cut = 0;
                if (box_underpaid && box_block > 64) {
                    const auto f = static_cast<std::uint8_t>((box_block + 256) >> 1);
                    cut = static_cast<std::int32_t>((static_cast<std::int64_t>(e.team_box) * f) >> 8);
                }
                e.skim_kept = cut;   // the prolog zero (@0x48E276), then the cut
                const std::int32_t banked = e.team_box - cut;
                me.cash += banked;
                me.ledger.illegal_income += banked;   // +0x4F4
                if (g < last_week_.gang_net.size())
                    last_week_.gang_net[g] += static_cast<long>(banked);
                e.team_box = 0;
            }
            int step = 4;   // diff <= 0 -> satisfied
            {
                // 0x460300 L131-L137. The demand is the stored +0x9A, raised
                // first: never under the wage +0x7E (L132-L133), and to the
                // role figure when more than $20 behind it (L134-L135; the
                // figure is L106-L130, 0x460A20's formula = wage_quote). The
                // step then reads that demand in the same call. The member
                // weeklies run from the gang's weekly 0x6CFB30 (L956-L1228),
                // ahead of its pay ladder (L1248). This is the only copy of the
                // two raises (run_weekly_person_upkeep no longer repeats
                // them).
                const int wage = e.wage;
                int demand = static_cast<std::int16_t>(e.wage_demand);
                if (demand < wage) demand = wage;
                const int figure = wage_quote(e);
                if (demand + 20 < figure) demand = figure;
                e.wage_demand = static_cast<std::uint16_t>(demand);
                const int diff = demand - wage;
                if (diff <= 0) {
                    step = 4;
                } else if (diff <= 20) {
                    step = 0;
                } else {
                    const int ratio = 100 * wage / demand;
                    step = ratio > 76   ? -4
                           : ratio > 51 ? -8
                           : ratio > 26 ? -16
                           : ratio > 1  ? -32
                                        : -64;
                }
            }
            if (step > 0) {
                // 0x460300 L139-L153 (0x460594-0x4605BF): v = +0x9C + 4, and
                // over 255 stores 255. (An earlier `< 251` gate left 251..255
                // where they stood and topped the byte out at 254.)
                const int l = static_cast<int>(e.loyalty) + step;
                e.loyalty = static_cast<std::uint8_t>(l > 255 ? 255 : l);
            } else if (step < 0) {
                const int l = static_cast<int>(e.loyalty) + step;
                e.loyalty = static_cast<std::uint8_t>(l < 0 ? 0 : l);
                // 0x460300 L196-L198, after the loyalty write: vt+0x6C(own
                // gang, 4), the saturating hostility add 0x5A2B10. It feeds
                // the role figure of the next reset (hostility / 4).
                person_add_hostility(e, static_cast<int>(g), 4);
            }
            if (e.raw_tag == 31) continue;   // the boss never walks out
            // 0x460300 L200-L201, inside the L104 `if (+0x74)` block:
            // `(+0x84 & 0x80) == 0 && (+0x9C < 0x10 || +0x84 & 0x100000)`.
            // - `wage_earner` is the block's +0x74, the employer. The gang's
            //   own lists carry their authored wage (Scene1: 93 of 93 over 0)
            //   and a hire takes his quote; the wage-0 gang people are the
            //   units of the city's mobile list, whose employer OptId is unset
            //   in the section-12 stream (0x42FC50 L87-L95; Scene1 44 of 44),
            //   and the command's own person, who has no person reset.
            // - Bit 0x80 is the held bit (the same test gates the L90 walk
            //   to the HQ): a member under arrest or in custody stays.
            // - Bit 0x100000 (Entity::leaving) has one writer, the
            //   Recruit order's accepted offer (0x4CF0A0 L348): the man leaves
            //   at his next reset, released from this gang (@0x4605E2 `mov ecx,
            //   [esi+74h]`). L209 clears it at the end of every reset.
            const bool leave = wage_earner && !held && (e.loyalty < 16 || e.leaving);
            e.leaving = false;
            if (leave) {
                // His box reaches the illegal lane before he goes (0x48E140
                // L273-L289 as the finance pass ports it: cut = box * (u8)((block +
                // 256) >> 1) >> 8 when underpaid and block > 64). Retail's box is a
                // class-31 lieutenant's +0x180; CHOICE: the recode's other heads who
                // hold one (rank 28 of another class byte) bank it the same way.
                if (e.team_box != 0) {
                    std::int32_t cut = 0;
                    if (box_underpaid && box_block > 64) {
                        const auto f = static_cast<std::uint8_t>((box_block + 256) >> 1);
                        cut = static_cast<std::int32_t>(
                            (static_cast<std::int64_t>(e.team_box) * f) >> 8);
                    }
                    e.skim_kept = cut;   // the prolog zero (@0x48E276), then the cut
                    const std::int32_t banked = e.team_box - cut;
                    me.cash += banked;
                    me.ledger.illegal_income += banked;   // +0x4F4
                    if (g < last_week_.gang_net.size())
                        last_week_.gang_net[g] += static_cast<long>(banked);
                    e.team_box = 0;
                }
                // DEFECT (§8): leave the gang (gang bits -> none, forfeit
                // wage) — the organic downsizing that sheds an unpayable
                // roster before the treasury can go broke. Through
                // the one release (0x40819D), so the front he ran, his crew
                // and his slot go with him.
                release_gang_member(i);
                // (.5): 0x460300 L194-L197, the walk-out's
                // follow-up 0x4011EF(man) = 0x438580 on the event log dword_7C0038 when he
                // is alive: a type-1 node {his id, his cell, or -1 / -1 for a building the
                // local gang does not know}, which the reports book's dead-and-deserted list
                // reads (category 1: 0x4ACDB0 / 0x4AD030). The recode's node is this field
                // reductions: no cell, no weekly lifetime (0x437D70).
                e.deserted_gang = static_cast<std::int8_t>(g);
                e.loyalty = 128;   // civilian reset
                telemetry_.count_defection();
                ++defected;
            }
        }
        // -B: the tail of a class-31 lieutenant's weekly 0x48E140 (L1258-L1325), after
        // his men's resets and his own: one held (+0x84 & 0x80, @0x48F3AA) goes through
        // vt+0x158 (0x48D8F0: his arms +0x184..+0x198 onto the gang's words, 0x48D830, and
        // his men to the pool), is re-made as a new 0xCC hood (0x6F1AC0, class 29; 0x6F8C60's
        // base copy keeps wage +0x7E and demand +0x9A) appended to gang +0x15C (@0x48F3FD),
        // leaves +0xFC (0x406EC4) and his record is deleted (vt+8). The new hood carries no
        // +0x17C / +0x180 (past 0xCC), so the unbanked box (L262 banks only a man not held) is
        // gone. 0x6CFB30 runs for every gang slot at the rollover (0x65FA00 @0x660073 /
        // @0x660087 / @0x66009F / @0x6600B5, the human's g0 included; its own gate L661 is
        // the gang's +0x24 and +0x4CD), so a human lieutenant held at the rollover is
        // demoted too. The recode's class-31 records on +0xFC: type 31, rank 28, not posted
        // (a posted one walks in +0x1BC), not a section-15 owner (on no gang list).
        // Reductions: the record stays (no new id), as the AI release's; his vehicles stay
        // on him (0x48D830 hands back the arms only).
        for (const std::size_t i : walk) {
            Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g))
                continue;
            if (e.raw_tag != 28 || e.type_index != 31 || e.source_section == 15 || posted[i])
                continue;
            if (!(e.arrested || e.custody)) continue;
            if (armories_.size() >= (g + 1) * kArmorySlots)
                for (int kind = 0; kind < kResKinds; ++kind) {
                    int gs = 0, hs = 0;
                    if (!weapon_type_slots(kind, gs, hs)) continue;
                    std::int32_t& arms = e.lt_armory[static_cast<std::size_t>(hs)];
                    armories_[g * kArmorySlots + static_cast<std::size_t>(gs)] += arms;
                    arms = 0;
                }
            const auto i1 = static_cast<std::uint32_t>(i + 1);
            for (Entity& m : all)
                if (m.crew_leader_index1 == i1) {
                    m.crew_leader_index1 = 0;
                    m.head_index1 = 0;   // ROSTER-LINKS: the held arm, both links
                }
            e.raw_tag = 29;
            e.type_index = 29;
            e.crew_leader_index1 = 0;
            e.head_index1 = 0;
            e.team_box = 0;
            e.team_name.clear();   // a 0x284 record's name; a 0xCC hood has none
            e.parked = true;
            sim_log("reset: g%zu lieutenant #%zu held at the rollover, parked on +0x15C", g, i);
        }
        if (defected > 0)
            sim_log("defection: g%zu sheds %d unpaid member(s) (pay level "
                    "%d)",
                    g, defected, static_cast<int>(me.ledger.pay_level));
    }
}

// The WeeklyAIThink step-4 hostility-window fold: ALL FOUR window weeks are
// re-added into the live
// hostility every week (16 adds), each add floored at 106 (vmethod+0x68),
// then the window ages — head row copied down into the aged rows, head
// zeroed (the retail overlapped `memcpy(+0x530,+0x52C,12)`
// copies BACKWARD in this CRT = a proper shift, confirmed). The body lives
// in gang.h (gang_fold_hostility_window) so the fold's position-
// independence contract is directly unit-testable for the v14 mid-week
// window serialization (QA round 4 / coordination).
// Task 8, Increase Protection (0x694A70; the weekly
// census plans it for every rival). Per block: the mean 0x5A4400 tolerance of the
// inner 3x3 cells of type 1..10 that pay this gang and have an occupier picks the
// tier: < 120 -> 3, 120..170 -> 2, > 170 -> 1. That goes in block +0x79+g, and each
// tag-15 shop of the gang on columns 1..3, rows 0..3 gets the demand 0x626D20: a
// plain set of 50 * tier * Protection / 100, so a calm block's price can fall.
// Recode: the racket lives on the footprint master, so only masters are read.
void World::increase_protection(std::size_t g) {
    if (!grid_ || g > 3) return;
    const int gi = static_cast<int>(g);
    const auto at = [&](std::uint32_t bc, std::uint32_t br, int col, int row) {
        return grid_->at_mutable(bc * 5 + static_cast<std::uint32_t>(col),
                                 br * 5 + static_cast<std::uint32_t>(row));
    };
    const auto is_master = [](const Cell& c) {
        return c.master_col == 0xFFFF && c.master_row == 0xFFFF;
    };
    for (std::uint32_t br = 0; br < grid_->height(); ++br)
        for (std::uint32_t bc = 0; bc < grid_->width(); ++bc) {
            int paying = 0, tolerance = 0;
            for (int col = 1; col < 4; ++col)
                for (int row = 1; row < 4; ++row) {
                    const Cell* c = at(bc, br, col, row);
                    if (!c || c->type < 1 || c->type > 10 || !is_master(*c)) continue;
                    if (c->racket_gang != gi) continue;
                    if (!c->occupied && c->runner_entity == 0 && c->runner_gang < 0)
                        continue;
                    ++paying;
                    tolerance += (static_cast<int>(c->occ_hostility[g]) -
                                  static_cast<int>(c->occ_fear[g]) + 256) >> 1;
                }
            if (paying == 0) continue;
            const int mean = tolerance / paying;
            const int tier = mean < 120 ? 3 : mean <= 170 ? 2 : 1;
            if (auto* tiers = grid_->block_prot_levels_mutable(bc, br))
                (*tiers)[g] = static_cast<std::uint8_t>(tier);
            for (int col = 1; col < 4; ++col)
                for (int row = 0; row < 4; ++row) {
                    Cell* c = at(bc, br, col, row);
                    if (!c || (c->type != 3 && c->type != 9) || !is_master(*c)) continue;
                    if (c->racket_gang != gi || !c->occupied || c->runner_gang >= 0)
                        continue;
                    if (c->premises && c->premises->owner_gang >= 0) continue;
                    int protection = 20;
                    if (static_cast<std::size_t>(c->biz_kind) <
                        econ_state_->records.size())
                        protection = econ_state_->records[c->biz_kind].protection;
                    c->racket_level = static_cast<std::uint8_t>(tier);
                    c->biz_prot_demand =
                        static_cast<std::uint32_t>(50 * tier * protection / 100);
                }
        }
}

void World::ai_fold_hostility_window(std::size_t g) {
    gang_fold_hostility_window(gangs_[g], g);
}

// Weekly gang AI — the staged full-tree reduction:
// stop-them-winning + stance machine + sole-leader escalation feed the money
// branch (extort/collect), the growth branch (recruit/weapons/expand) and
// the attack branch (kill leader / raid rackets) per AI gang.
// The order-result report money moves of the finance cores
// (0x65FA00 L354-361 runs 0x6CFB30 for gangs 0..3; each head's weekly
// 0x48E140 opens with vt+0x160). The lieutenant report 0x49B700 runs every
// team member's 0x4C7DE0 (L5-35) and then his own (L36 sub_401325): a live
// reporter's CURRENT order kind 7 -> vt+0x164, kind 0x12 -> vt+0x168
// (0x4C7DE0 cases 7 / 0x12). For a hood these are 0x4CDDA0 / 0x4D0F90:
// head(+0xC0)+0x180 += till, gang(+0x74)+0x838 += till, till := 0; for the
// head himself 0x49B0F0 / 0x49AE90 move his own till into his own +0x180.
// 0x49B700 then walks his +0x258 book (L37+): kind 7 (alive) / 0x12 take
// the same self move again; kind 0x15 calls vt+0x16C, the lieutenant's
// nullsub 0x49B390 (so no report move feeds +0x83C). Recode reductions: the
// +0x258 book is the head's own pending queue; the team is every live gang
// person whose top crew head is that head (no separate +0x1C0 roster).
// Returns the takings each gang held BEFORE its own core ran (the
// classifier of gang g reads rival r's value after r's core iff r < g).
std::array<std::array<std::int32_t, 2>, 4> World::run_weekly_takings_reports() {
    std::array<std::array<std::int32_t, 2>, 4> pre{};
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
        pre[g] = {gangs_[g].week_protection_take, gangs_[g].week_raid_take};
    auto& all = entities_.all_mutable();
    const auto money_kind = [](OrderKind k) {
        return k == OrderKind::CollectProtection || k == OrderKind::ExtortBusiness;
    };
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& p = all[i];
        if (p.kind != EntityKind::Person || !p.alive || p.gang < 0 ||
            static_cast<std::size_t>(p.gang) >= gangs_.size())
            continue;
        const OrderQueue* q = orders_.queue(i);
        if (!q) continue;
        const std::uint32_t self1 = static_cast<std::uint32_t>(i) + 1;
        const std::uint32_t h1 = crew_head_of(all, self1);
        if (h1 == 0) continue;
        bool report = q->has_current() && money_kind(q->current()->kind);
        if (!report && h1 == self1)   // the head's +0x258 book walk
            for (const Order& o : q->pending())
                if (money_kind(o.kind)) { report = true; break; }
        if (!report) continue;
        Entity& head = all[h1 - 1];
        head.team_box += p.till;
        gangs_[static_cast<std::size_t>(p.gang)].week_protection_take += p.till;
        p.till = 0;
    }
    return pre;
}

// The income classifier 0x6DF4C0 (06D/006DF4C0.txt), run
// by gang g's finance core for every other slot (@0x6D04DF-0x6D0503) when
// g is alive (+0x24) and +0x4CD == 0 (recode: active). ecx = g's intel
// block on rival r; *this := 56; r = 0x4017E9(slot) (none -> stays 56):
//   biz  = sum of r's illegal list +0x1FC word +0x46 (CellPremises::profit)
//        + sum of r's legal list +0x1DC vt+0x154 (0x626D90: word +0x56,
//          Cell::biz_profit);
//   prot = r+0x838; rob = max(r+0x83C, 0);
//   rob == 0: prot >= 0 ? (prot <= biz ? 55 : 56) : (biz >= 0 ? 55 : 57);
//   rob  > 0: prot >= rob ? (prot <= biz ? 55 : 56) : (rob <= biz ? 55 : 54).
// The lists are the recode's ownership: premises.owner_gang == r on the
// master (+0x1FC), type-3/9 masters run by r (+0x1DC).
void World::run_weekly_income_classifier(
    const std::array<std::array<std::int32_t, 2>, 4>& pre_fill) {
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        if (!gangs_[g].active) continue;
        for (std::size_t r = 0; r < 4; ++r) {
            if (r == g) continue;
            RivalIntel& in = intel_[g][r];
            in.income_task = 56;
            if (r >= gangs_.size() || !gangs_[r].active) continue;
            const int ri = static_cast<int>(r);
            std::int64_t biz = 0;
            if (grid_)
                for (const Cell& c : grid_->cells()) {
                    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                    if (c.premises && c.premises->owner_gang == ri)
                        biz += c.premises->profit;
                    else if ((c.type == 3 || c.type == 9) && c.runner_gang == ri)
                        biz += c.biz_profit;
                }
            const std::int64_t prot =
                r < g ? gangs_[r].week_protection_take : pre_fill[r][0];
            std::int64_t rob = r < g ? gangs_[r].week_raid_take : pre_fill[r][1];
            if (rob < 0) rob = 0;
            if (rob <= 0)
                in.income_task = prot >= 0 ? (prot <= biz ? 55 : 56)
                                           : (biz >= 0 ? 55 : 57);
            else
                in.income_task = prot >= rob ? (prot <= biz ? 55 : 56)
                                             : (rob <= biz ? 55 : 54);
        }
    }
}

void World::run_weekly_gang_ai() {
    ai_attack_notes_.clear();
    // 0x6D6070 / 0x6D6860 L4-6 zero +0x834 / +0x838 /
    // +0x83C at the top of every gang's weekly process (AI and human), after
    // the finance cores read them.
    for (GangDef& gd : gangs_) {
        gd.week_protection_take = 0;
        gd.week_raid_take = 0;
    }
    if (!grid_) return;
    // The human's weekly turn 0x6D6860 commits the pending row
    // (0x6DDE60: +0x4BB <- +0x4BF, aggression from the stance) in phases 0-3 of
    // 0x7669D0, ahead of every AI think. Retail Scene1 at the first rollover:
    // g0 reads 2 / 2 / 2 / 1, the authored live row was 2 / 0 / 0 / 4. Without it
    // a rival's pressure term reads that authored War (+64 a quiet week).
    for (GangDef& gd : gangs_) {
        if (!gd.human || !gd.active) continue;
        static const std::uint8_t kAggr[5] = {2, 7, 12, 17, 22};
        for (std::size_t i = 0; i < 4; ++i) {
            const std::uint8_t st = gd.pending_stance[i] > 4 ? 4 : gd.pending_stance[i];
            gd.stance[i] = st;
            gd.stance_aggr[i] = kAggr[st];
        }
    }
    // The diplomacy page's mirror reads the committed row.
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        if (!gangs_[g].human || !gangs_[g].active) continue;
        const std::size_t n = gangs_.size();
        if (relations_.size() != n * n) continue;
        for (std::size_t i = 0; i < n && i < 4; ++i)
            if (i != g) {
                const std::int8_t disp = relation_display_code(gangs_[g].stance[i]);
                relations_[g * n + i] = disp;
                relations_[i * n + g] = disp;
            }
    }
    for (std::size_t g = 0; g < gangs_.size(); ++g) {
        if (gangs_[g].human || !gangs_[g].active) continue;
        ai_stop_winner(g);
        ai_stance_machine(g);
        // 0x6D6070 L80-88 — the intel block on every other
        // gang slot, after 0x6D5D70 (stop-winner) and 0x6DD950 (stance).
        for (std::size_t i = 0; i < 4; ++i)
            if (i != g) ai_rebuild_intel(g, i);
    }
    // Task 25 Become Sole Gang Leader (0x6AF840) — the
    // POWER-EXTREME escalation that lets unauthored maps develop wars
    // without a near-win trigger: per rival, k = profile[0]/5 + 1; a MUCH
    // STRONGER rival (power/(3k) > mine) draws +20/40/60 hostility by band
    // (profile[6]), a merely-stronger one (power/(2k) > mine) +10/20/30
    // (the old comment said 10/30/50); a MUCH WEAKER rival (3k x
    // power < mine / 2k x power < mine) draws the same bumps — the retail
    // preys-on-the-weak CORRECTION. Middle band: no change. The
    // strong side uses retail's integer DIVISION boundaries
    // (task25_power_bump, gang.h). Booked through 0x40524A (add-then-floor).
    {
        // Task 25 compares the city power SHARES (city+0x2598,
        // 0x6608E0 — last week's step-38 percentages).
        for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
            GangDef& me = gangs_[g];
            if (me.human || !me.active) continue;
            const int band = me.profile[6] > 2 ? 2 : me.profile[6];
            const std::int64_t mine = power_share_[g];
            for (std::size_t i = 0; i < gangs_.size() && i < 4; ++i) {
                // Every enabled rival — including the human gang (retail
                // preys on a weak player exactly like a weak AI).
                if (i == g || !gangs_[i].active) continue;
                const std::int64_t theirs = power_share_[i];
                const int bump =
                    task25_power_bump(theirs, mine, me.profile[0], band);
                if (bump == 0) continue;
                int h = static_cast<int>(me.hostility[i]) + bump;
                if (h > 255) h = 255;
                if (h < 106) h = 106;
                if (h != me.hostility[i])
                    sim_log("hostility: g%zu +%d toward g%zu (power "
                            "extreme %lld vs %lld) -> %d",
                            g, bump, i, static_cast<long long>(mine),
                            static_cast<long long>(theirs), h);
                me.hostility[i] = static_cast<std::uint8_t>(h);
            }
        }
    }
    for (std::size_t g = 0; g < gangs_.size(); ++g) {
        if (gangs_[g].human || !gangs_[g].active) continue;
        // P6 SPECIALIST-LATCH: the turn's root walk 0x677DE0 (thunk 0x4072CF, called by
        // 0x6D4690 @0x6D47B8 on the strategy command+0x344) clears both specialist latches
        // before it runs the tree: `mov byte ptr [ecx+49h], 0` @0x677DF1 (task 39, 0x676D60
        // L279-L283) and `mov byte ptr [ecx+4Ah], 0` @0x677DF5 (task 53, 0x6768D0). The
        // latch only stops a second batch inside one turn; a batch the bind dropped is
        // made again the next week. (Was: cleared only by SetRoot at succession, so one
        // dropped batch left the slot empty for good.)
        gangs_[g].ai_recruit_latch = 0;
        sim_log("plan entry: g%zu wk %u cash %lld budget %lld blocks %d", g, week_,
                static_cast<long long>(gangs_[g].cash),
                static_cast<long long>(gangs_[g].ledger.ai_budget),
                grid_->claimed_blocks(static_cast<int>(g)));
        // The specialist sites tasks 39/53 batch kind-15
        // Recruiting orders to.
        std::vector<std::uint32_t> specialist_sites;

        // 19 Dump Assets: the handler keeps the broke trigger below (a staged
        // reduction of 0x691DD0's rows; retail plants the task from GainMoney's
        // last resort, which is how it is reached here too).
        const auto dump_assets = [&]() -> bool {
        const std::int64_t dump_cash0 = gangs_[g].cash;
        // 19 Dump Assets (03 §9.19/§9.13): the personality rows reduce to
        // SellEmptyLand (not modeled) then SellBusiness. Retail's 13 sells
        // EVERY business whose profit ratio runs under 110%
        // (`100*profit/cost < 110`, static economy columns) except the HQ
        // block, and DumpAssets is planted by GainMoney's GOAL SHORTFALL —
        // proactive, not a hard broke trigger. Staging: the sweep
        // runs at cash < 500 (the old broke reaction) OR while the gang is
        // netting NEGATIVE with the treasury under the succession survival
        // floor ($2000, 0x6D1410 cash gate) — the round-2 walkovers died
        // of small mid-pipeline negatives (-$48..-$908) one weekly-economy
        // pass after the old trigger could have reacted. Criterion staged
        // onto the premises' live P&L (the recode lacks the static
        // profit/cost column pairing): every loss-maker goes; a truly
        // broke gang with no qualifying loser still sells its single
        // worst performer so the trigger always raises cash.
        const std::int64_t last_net =
            g < last_week_.gang_ledgers.size()
                ? last_week_.gang_ledgers[g].net()
                : 0;
        const bool broke_now = gangs_[g].cash < 500;
        // Trigger: broke now, OR the PROJECTED treasury (cash + last week's
        // net) lands under the 0x6D1410 survival floor — war-damage repair
        // pools can eat five figures in one pass (a -$12k week took the
        // round-3 Scene1 soak's g1 from $12,263 straight to -$392, past the
        // old static gate).
        if (broke_now || gangs_[g].cash + last_net < 2000) {
            const int hq_bc = gangs_[g].hq_col >= 0 ? gangs_[g].hq_col / 5 : -1;
            const int hq_br = gangs_[g].hq_row >= 0 ? gangs_[g].hq_row / 5 : -1;
            if (sim_log_enabled()) {   // sweep census (soak observability)
                int prem = 0, run = 0, run_loss = 0, run_hq = 0;
                for (const Cell& c : grid_->cells()) {
                    if (c.premises &&
                        c.premises->owner_gang == static_cast<int>(g))
                        ++prem;
                    if (c.runner_gang == static_cast<int>(g) &&
                        c.master_col == 0xFFFF) {
                        ++run;
                        if (c.is_business() && c.biz_profit < 0) ++run_loss;
                        if (hq_bc >= 0 &&
                            static_cast<int>(c.fine_col / 5) == hq_bc &&
                            static_cast<int>(c.fine_row / 5) == hq_br)
                            ++run_hq;
                    }
                }
                sim_log("dump-scan: g%zu cash %lld net %lld premises %d "
                        "run-cells %d (loss %d, hq-block %d)",
                        g, static_cast<long long>(gangs_[g].cash),
                        static_cast<long long>(last_net), prem, run,
                        run_loss, run_hq);
            }
            // Premises sweep (illegal side): every loss-maker sells for
            // half its setup cost; a truly broke gang with no qualifying
            // loser still sheds its single worst performer.
            std::vector<const Cell*> sales;
            const Cell* worst = nullptr;
            for (const Cell& c : grid_->cells()) {
                if (!c.premises || c.premises->owner_gang != static_cast<int>(g))
                    continue;
                if (!c.is_business()) continue;   // never the HQ office
                // 110% criterion on live lanes: income < 110% of costs.
                const int income = c.premises->income;
                const int costs = c.premises->costs;
                if (100 * income < 110 * costs || c.premises->last_profit < 0)
                    sales.push_back(&c);
                if (!worst ||
                    c.premises->last_profit < worst->premises->last_profit)
                    worst = &c;
            }
            if (sales.empty() && broke_now && worst) sales.push_back(worst);
            for (const Cell* s : sales) {
                const int t = s->premises->ill_type;
                int refund = 200;
                if (econ_state_ && t >= 0 &&
                    static_cast<std::size_t>(t) <
                        econ_state_->illegal_records.size())
                    refund =
                        econ_state_->illegal_records[static_cast<std::size_t>(t)]
                            .setup_cost /
                        2;
                sim_log("dump-assets: g%zu sells premises at (%u,%u) for $%d "
                        "(cash $%lld, net $%lld)",
                        g, s->fine_col, s->fine_row, refund,
                        static_cast<long long>(gangs_[g].cash),
                        static_cast<long long>(last_net));
                remove_premises(s->fine_col, s->fine_row);
                gangs_[g].cash += refund;
            }
            // Legal-list sweep — the actual retail 13 walk (+0x1DC): sell
            // every gang-RUN business earning under the 110% bar unless it
            // sits on the HQ block. An HQ-hosted (runner-less) business is
            // ALWAYS sub-110 (0x627A20 forces gross 0 while the gang eats
            // the running cost), so unstaffable fronts shed here instead
            // of bleeding the treasury forever — the round-2 drain.
            for (Cell& c : grid_->cells_mutable()) {
                if (c.runner_gang != static_cast<int>(g) || !c.is_business())
                    continue;
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                if (hq_bc >= 0 && static_cast<int>(c.fine_col / 5) == hq_bc &&
                    static_cast<int>(c.fine_row / 5) == hq_br)
                    continue;   // never the HQ block
                if (c.biz_profit >= 0) continue;   // earns: keep
                // Sale price mirrors the AI buy lane (500 + till).
                const std::int64_t price = 500 + (c.biz_till > 0 ? c.biz_till : 0);
                sim_log("dump-assets: g%zu sells business at (%u,%u) for "
                        "$%lld (profit %d, cash $%lld)",
                        g, c.fine_col, c.fine_row,
                        static_cast<long long>(price), c.biz_profit,
                        static_cast<long long>(gangs_[g].cash));
                // teardown: selling out removes our occupier.
                conceal_cell_from_gang(c, static_cast<int>(g));
                set_gang_host(*grid_, c, -1);   // S36: the 0x525710 teardown claim step
                // S41 (CLAIM-ARMS): task 13 Sell Business 0x6918C0 sells through 0x6D8E60,
                // whose vt+0xE8 = 0x626FA0 installs a fresh keeper (0x525710's class-15 arm:
                // the racket cleared, vt+0xB4(0, 0)).
                keeper_install_clears_racket(*grid_, c);
                c.runner_entity = 0;
                c.biz_weeks_owned = 0;
                gangs_[g].cash += price;
                gangs_[g].ledger.sales_income += price;
            }
        }
        return gangs_[g].cash > dump_cash0;
        };

        // Staged: the broke trigger keeps its old place ahead of the turn. In
        // retail 19 is reached only as GainMoney's last resort; the recode's
        // cruder money model would walk a gang into the broke elimination
        // first (gangai_solvency_downsizes_instead_of_bankrupt).
        dump_assets();
        // S28: WeeklyAIThink 0x6D6070 runs 0x6D6DA0 (thunk 0x405ECA, @0x6D61B6)
        // right before the weekly hire 0x6D7080 (@0x6D61BD). 0x6D6DA0 releases every lieutenant
        // on +0xFC and +0x11C through vt+0x158 = 0x48D8F0, whose first call (0x409313 ->
        // 0x48D830) adds his arms +0x184..+0x198 to the gang's words +0x32C..+0x340 and zeroes
        // his. Nothing moves them back for an AI gang (cmd27 0x683270 is the human's), so from
        // the first plan the stock holds them. The recode's release has no record to remake; it
        // keeps the hand-back. Scene1's g3 then holds 10 guns (2 + its lieutenants' 8): C5's
        // counter 0 plants GainMoney {1,700} under 45 (17 unarmed of 27), and C8's counter 1
        // spends 5,400 on 45 and 46 (24 unarmed of 34 at 100, and the 3,000 car).
        for (Entity& lt : entities_.all_mutable()) {
            if (lt.kind != EntityKind::Person || !lt.alive || lt.gang != static_cast<int>(g))
                continue;
            for (int kind = 0; kind < kResKinds; ++kind) {
                int gs = 0, hs = 0;
                if (!weapon_type_slots(kind, gs, hs)) continue;
                std::int32_t& held = lt.lt_armory[static_cast<std::size_t>(hs)];
                if (held == 0 || armories_.size() < (g + 1) * kArmorySlots) continue;
                armories_[g * kArmorySlots + static_cast<std::size_t>(gs)] += held;
                held = 0;
            }
        }
        // / (.1 / S32.3): the rest of 0x6D6DA0's release. After vt+0x158
        // each lieutenant is remade as a new 0xCC hood (L50-L57 / L93-L101: 0x404FB6 = 0x6F1AC0,
        // class byte 29 @L33, then 0x401839 = 0x6F8C60, whose base copy 0x40591B = 0x4614C0
        // keeps wage +0x7E and demand +0x9A and which writes class 29 again; +0xBC / +0xC0 := 0)
        // and his old record leaves the world (vt+0x8).
        // S34b / C17.3 (step 4): C17 logged the release at each AI turn: every
        // class-31 record on +0xFC and +0x11C re-made as a class-29 hood (C17REMAKE, 11-32 a
        // counter), the lists empty afterwards and roster +0x13C all class 29; last week's
        // class-28 heads (step 3) are on neither list, yet none is left on the roster: they
        // come back as hoods too (their path was not traced). So each week starts from all
        // hoods. Every rank-28 man of this AI gang's rosters (the teams, type 31, and the heads,
        // type 28) is a hood again (rank and class 29, +0xBC / +0xC0 := 0, wage and demand
        // kept), and his men are back in the pool (vt+0x158 -> 0x48D8F0): their crew links to
        // him are cleared. This week's heads are made again (ai_quota_lieutenants,
        // muster_ai_teams, the muster's release). The section-15 owners stand on no gang list
        // (ai_field_units) and keep their rank; their class byte is S30's (type 31 -> 29).
        // Reduction: the record stays (no new id). The S30 port kept rank 28 and wrote only the
        // class byte, so last week's teams and heads stayed lieutenants.
        {
            auto& rel = entities_.all_mutable();
            std::vector<char> released(rel.size(), 0);
            for (std::size_t i = 0; i < rel.size(); ++i) {
                Entity& lt = rel[i];
                if (lt.kind != EntityKind::Person || lt.gang != static_cast<int>(g) ||
                    lt.raw_tag != 28)
                    continue;
                if (lt.source_section == 15) {
                    if (lt.type_index == 31) lt.type_index = 29;
                    continue;
                }
                lt.raw_tag = 29;
                lt.type_index = 29;
                lt.crew_leader_index1 = 0;
                lt.head_index1 = 0;   // ROSTER-LINKS: 0x6D6DA0 writes both (@0x6D6E50 / @0x6D6E60)
                lt.second_list = false;   // RAID-RECLASS: the lists empty afterwards
                released[i] = 1;
            }
            for (Entity& e : rel)
                if (e.kind == EntityKind::Person && e.gang == static_cast<int>(g) &&
                    e.crew_leader_index1 != 0 && e.crew_leader_index1 <= rel.size() &&
                    released[e.crew_leader_index1 - 1]) {
                    e.crew_leader_index1 = 0;
                    e.head_index1 = 0;
                }
        }
        if (gangs_[g].cash >= 500) ai_recruit(g);

        const auto run_elections = [&] {
            // Task 50 Elections (0x6AFA90, 03 §9.50), in retail
            // order (v4 = the weekly contribution, LV sum 0x6DD210 /
            // Constants divisor):
            //  - no race (city+0x2555 phase 0): +1227 = 0, done;
            //  - campaigning (+1227): funds +0x518 -= v4, then the
            //    race-leader reaction;
            //  - else blocks < Constants min, phase > 3 or treasury <= v4:
            //    the post-loop reaction only;
            //  - else no lawyer (gang+0x48C): task 39 Recruit Lawyer
            //    (ai_recruit_specialist), done;
            //  - else ENTER: 0x4BC040, poll 0x4BCC50; trailing the leader at
            //    <= 4/5 of its tally -> 0x4BC0A0 withdraw, +1227 stays 0;
            //    else +1227 = 1, funds -= v4, and the while(1) re-enters the
            //    campaigning arm (funds -= v4 again, the reaction).
            // The old gates (a sitting mayor never stood; any week of the
            // week%26 window; no lawyer test; no 4/5 entry test; no funds
            // debit; a stale flag outside a race) had no retail basis.
            // When the race LEADER is another gang
            // (poll leader of class 30), retail writes War into the row and
            // at once calls 0x6DDE60 (+0x4C3 <- +0x4BB, +0x4BB <- +0x4BF) —
            // the War survives only in the dead "previous" row and the live
            // row RESETS to the pending (setup) row; hostility is untouched;
            // then task 26 (attack, itself stance >= 2 gated 0x73A3D0) — the
            // recode's stance-gated attack planner below covers it. A
            // standing gang never withdraws. An NPC leader's task 36 is
            // unported. The leader is the race POLL 0x4BCC50 (sub_402A77:
            // re-tally, strict argmax slot) — the spend-standings
            // stand-in is retired now that ports the tally; the
            // reaction fires when the leading slot is a GANG extra (class
            // 30) that is not our own slot.
            const auto election_leader = [&]() {
                const int slot = election_poll();
                const int lg = election_slot_gang(slot);
                if (lg < 0 ||
                    slot == election::slot_of(politics_, static_cast<int>(g)))
                    return SIZE_MAX;
                return static_cast<std::size_t>(lg);
            };
            const auto commit_pending_row = [&]() {   // 0x6DDE60
                static const std::uint8_t kAggr[5] = {2, 7, 12, 17, 22};
                GangDef& me = gangs_[g];
                for (std::size_t i = 0; i < 4; ++i) {
                    const std::uint8_t st =
                        me.pending_stance[i] > 4 ? 4 : me.pending_stance[i];
                    me.stance[i] = st;
                    me.stance_aggr[i] = kAggr[st];
                }
            };
            const auto react_to_leader = [&]() {
                const std::size_t leader = election_leader();
                if (leader != SIZE_MAX && leader != g) commit_pending_row();
            };
            if (g < 4) {
                const int gi = static_cast<int>(g);
                const int min_blocks = data::constant_or(
                    constants_, data::GameConstants::kElectionMinBlocks, 100);
                const long long contribution =
                    territory_lv_sum(*grid_, g) /
                    std::max<std::int32_t>(
                        1, data::constant_or(
                               constants_,
                               data::GameConstants::kElectionCostDivisor, 4));
                const auto& all_e = entities_.all();
                const std::uint32_t law1 = gangs_[g].attorney_index1;
                const bool has_lawyer = law1 > 0 && law1 <= all_e.size() &&
                                        all_e[law1 - 1].alive;
                if (politics_.race_phase == 0) {
                    politics_.campaigning[g] = false;
                } else if (politics_.campaigning[g]) {
                    gangs_[g].ledger.ai_budget -= contribution;
                    react_to_leader();
                    // A CIVILIAN race leader (an official slot 1..2,
                    // not class 30) plants task 36 Bribe {+8 = leader}
                    // (0x6AFA90 running arm). 0x4B3970 with no lawyer
                    // (+0x48C) plants 39 unless the strategy byte +0x33 is
                    // set (no writer of it exists in the corpus: it stays
                    // 0). The lawyer arm — the vt+0x64 price and the kind-41
                    // proposal mailbox — is unported.
                    const int ls = election_poll();
                    if (ls > 0 && election_slot_gang(ls) < 0 && !has_lawyer)
                        ai_recruit_specialist(g, 27, specialist_sites);
                } else if (grid_->claimed_blocks(gi) < min_blocks ||
                           politics_.race_phase > 3 ||
                           gangs_[g].cash <= contribution) {
                    react_to_leader();   // the post-loop arm (@0x6AFFFE)
                } else if (has_lawyer) {
                    election::add_participant(politics_, gi);
                    std::int32_t lead = 0;
                    const int leader_slot = election_poll(&lead);
                    const int own = election::slot_of(politics_, gi);
                    if (own == 0 ||
                        (leader_slot != own &&
                         politics_.tallies[static_cast<std::size_t>(own - 1)] <=
                             4 * lead / 5)) {
                        election::remove_participant(politics_, gi);
                        sim_log("politics: gang %zu '%s' declines the race "
                                "(poll %d vs leader %d)",
                                g, gangs_[g].name.c_str(),
                                own ? politics_.tallies[static_cast<std::size_t>(
                                          own - 1)]
                                    : 0,
                                lead);
                    } else {
                        politics_.campaigning[g] = true;
                        gangs_[g].ledger.ai_budget -= contribution;
                        sim_log("politics: gang %zu '%s' enters the mayoral "
                                "race (blocks %d, cash $%lld, weekly $%lld)",
                                g, gangs_[g].name.c_str(),
                                grid_->claimed_blocks(gi),
                                static_cast<long long>(gangs_[g].cash),
                                static_cast<long long>(contribution));
                        gangs_[g].ledger.ai_budget -= contribution;
                        react_to_leader();
                    }
                } else {
                    // Eligible with no lawyer -> task 39
                    // Recruit Lawyer (0x6AFA90 @0x6AFB2E -> 0x6AFEE1; the
                    // strategy +0x33 skip is never set).
                    ai_recruit_specialist(g, 27, specialist_sites);
                }
            }
        };
        const auto run_bribes = [&] {
            // Tasks 31/34/40 Officials/Court Cases (03 §9.34/§9.40): cases
            // actually IN COURT get the judge/juror case bribes at the
            // Constants quotes (favor swing feeds the verdict roll); the
            // docket fallback drops a street case at the police-case quote.
            // Every bribe is a PURCHASE: it debits the +0x518 AI budget
            // like retail's `funds -= price` (the round-2 NGb soak
            // showed a $1.7k gang bribing itself into the broke
            // elimination — the budget brake must cover this lane too).
            const auto spend_bribe = [&](std::int64_t quote) {
                gangs_[g].cash -= quote;
                gangs_[g].ledger.ai_budget -= quote;
                gangs_[g].ledger.purchases_paid += quote;
            };
            // Bribes are purchases too — quotes are met from the
            // cash ABOVE the survival cushion, never out of it.
            const std::int64_t bribe_cash = gangs_[g].cash - kAiPurchaseFloor;
            if (g < 4 && gangs_[g].cash > 2000 &&
                gangs_[g].ledger.ai_budget > 0) {
                const auto quote = [&](std::size_t base_i, std::size_t mult_i,
                                       int base_stock, int mult_stock) {
                    return static_cast<std::int64_t>(
                        data::constant_or(constants_, base_i, base_stock) +
                        static_cast<std::int64_t>(data::constant_or(
                            constants_, mult_i, mult_stock)) *
                            128 / 510);
                };
                const std::int64_t judge_quote =
                    quote(data::GameConstants::kJudgeCaseBribeBase,
                          data::GameConstants::kJudgeCaseBribeMult, 10000,
                          20000);
                const std::int64_t juror_quote =
                    quote(data::GameConstants::kPeopleCaseBribeBase,
                          data::GameConstants::kPeopleCaseBribeMult, 1000,
                          1000);
                if (bribe_cash > judge_quote &&
                    gangs_[g].ledger.ai_budget >= judge_quote &&
                    justice_.bribe_court(static_cast<int>(g), entities_,
                                         /*bribe_judge=*/true)) {
                    // JUDGE_CASE_BRIBE: the judge's hostility swings down.
                    spend_bribe(judge_quote);
                } else if (bribe_cash > juror_quote &&
                           gangs_[g].ledger.ai_budget >= juror_quote &&
                           justice_.bribe_court(static_cast<int>(g), entities_,
                                                /*bribe_judge=*/false)) {
                    // PEOPLE_CASE_BRIBE: the most hostile juror is bought.
                    spend_bribe(juror_quote);
                    // / S15: the chief bribe left this staged block; it is
                    // task 31's 38 > 36 tree now (handler_body, case 36).
                } else if (justice_.open_crimes_against(static_cast<int>(g)) >=
                           2) {
                    const std::int64_t police_quote =
                        quote(data::GameConstants::kPoliceCaseBribeBase,
                              data::GameConstants::kPoliceCaseBribeMult, 2000,
                              3000);
                    if (bribe_cash > police_quote &&
                        gangs_[g].ledger.ai_budget >= police_quote) {
                        for (auto& c : justice_.crimes_mutable()) {
                            if (c.gang != static_cast<int>(g)) continue;
                            if (c.state != CrimeState::Pending &&
                                c.state != CrimeState::Investigating)
                                continue;
                            c.state = CrimeState::Dropped;
                            c.grace = 1;
                            spend_bribe(police_quote);
                            break;
                        }
                    }
                }
            }
        };

        // Field units: this gang's hoods/owners/lieutenants (tags 28/29/31).
        // NOTE: fetched fresh — ai_recruit above grows the entity store.
        const auto& all = entities_.all();
        // [gang-AI] weekly book recall — the retail weekly rebuild clears
        // the WHOLE order book (0x6D6DA0) before the planner runs: every
        // auto-issued order (guard posts that "hold forever", half-finished
        // collection walks, stale attack legs) is recalled so the full
        // roster musters for the fresh plan. Recalling only
        // guard/patrol left most of the roster "busy" at the muster —
        // war crews assembled 1-2 heads and the crew-4 kill orders were
        // destroyed for shortfall EVERY week while 20+ members walked
        // stale money runs. RIDER-POOL: a man riding a car is
        // recalled like the rest. 0x6D6DA0's last loop (L115-L130) deletes the
        // +0x54 order of every man on the pool +0x13C, and its releases (vt+0x158
        // 0x48D8F0, 0x4D9720) put every team member there with no test of a
        // ride. His ride goes on (the driving leg still carries him); only his
        // order goes with the book. The recode skipped riders here (a July
        // choice), so a hood riding at the rollover sat out the week's pool.
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person ||
                e.gang != static_cast<int>(g))
                continue;
            const OrderQueue* q = orders_.queue(i);
            const Order* cur = q && q->has_current() ? q->current() : nullptr;
            // The street look's Kill and Tail (0x4CA5E0 / 0x4CACE0 / 0x4CABD0) are
            // set through Person_SetOrder with the aggressive bit alone, so they
            // carry no auto-issued flag. Clearing them here is the RECODE'S CHOICE,
            // not a retail read: retail has no recall step. Its weekly turn
            // re-makes every lieutenant's record (0x6D6DA0: vt+0x158 release and a
            // new 0xCC record) and its dispatch 0x6DBFE0 sets a drafted man's order
            // through Person_SetOrder, which abandons the one he held. The
            // recode's planner drafts only men with no current order, so a look
            // order still live at the rollover would keep its man out of the
            // week's plan; it goes with the book instead. (The Kill that never
            // ended was a separate fault, fixed in execute_kill)
            const bool look_order =
                cur && (cur->kind == OrderKind::KillPerson || cur->kind == OrderKind::TailPerson);
            if (cur && ((cur->flags & kOrderAutoIssued) || look_order)) orders_.clear(i);
        }
        std::vector<std::size_t> field_units = ai_field_units(g);
        const std::vector<std::size_t> quota_men = ai_quota_lieutenants(g, field_units);
        if (g < 4) {
            ai_week_free_[g] = field_units;
            ai_week_quota_[g] = quota_men;
            ai_week_plants_[g].clear();
            ai_week_hot_[g].clear();
        }
        // Retail's planners plant without men. 0x6D4690 binds the free men
        // to the week's groups afterwards and deletes what no man was bound to
        // (L714-L768, ai_bind_week). The handlers below still step a unit cursor
        // per order (their per-unit staging); its slot list now repeats the free
        // men up to kAiPlanSlots, so the cursor no longer caps what is planted
        // (each planner keeps its own retail caps: 10 a batch, the scout budget).
        // CHOICE: the bound, past any week's planting (kAiPlanSlots).
        std::vector<std::size_t> units;
        if (!field_units.empty())
            for (std::size_t k = 0; k < kAiPlanSlots; ++k)
                units.push_back(field_units[k % field_units.size()]);
        std::size_t u = 0;

        // A straight gang plans no criminal work (GoStraight 0x27 mode): its
        // tree still runs for the purchases, elections and bribes.
        const bool plan_orders =
            !field_units.empty() && !(g < 4 && politics_.straight[g]);

        // Week-order planning: orders are PLANNED into a captured list and
        // released by the crew rendezvous (meeting machine);
        // per-unit binding survives so the round-robin spread holds.
        std::vector<CapturedOrder> planned;
        std::vector<AiPlanTag> plan_tags;   // Each planned order's key
        std::vector<int> planned_per_unit(units.size(), 0);
        const auto plan_for = [&](std::size_t unit_slot, const Order& o) {
            CapturedOrder c;
            c.unit_index1 =
                static_cast<std::uint32_t>(units[unit_slot]) + 1;
            c.order = o;
            planned.push_back(std::move(c));
            ++planned_per_unit[unit_slot];
        };
        // A week-long order must not queue behind what the unit already holds:
        // Consolidate's guards fill the week, so an order behind them never
        // starts. Retail's AI orders each get a team (0x6753B0).
        const auto next_free_unit = [&] {
            if (u < units.size() && planned_per_unit[u] > 0) ++u;
        };

        // Tasks 39/53's kind-15 Recruiting batch (0x402A8B, crew 1).
        const auto emit_specialist_sites = [&] {
            for (const std::uint32_t site : specialist_sites) {
                if (!plan_orders || u >= units.size()) break;
                Order o;
                o.kind = OrderKind::Recruit;
                o.flags = kOrderAutoIssued;
                o.dest_col = static_cast<std::uint16_t>(site & 0xFFFF);
                o.dest_row = static_cast<std::uint16_t>(site >> 16);
                plan_for(u, o);
                if (planned_per_unit[u] >= 4) ++u;
            }
            specialist_sites.clear();
        };

        const auto consolidate = [&] {
            // [gang-AI] Task 24 Consolidate Territory 0x4B0C40,
            // read in full:
            //  - 0x607530 (thunk 0x402CFC) on a copy of the HQ Pos6 (+0x2D0): with a door
            //    point, a GoTo (kind 0) there, crew n + 1, then n + 3 Guards (kind 1) at the
            //    HQ, crew 4. No door point: neither;
            //  - a Patrol (kind 14), a 40 x 32 block area (0x4124E0) holding the HQ block
            //    (0x411E80 at x / 5, y / 5), crew 2;
            //  - the legal list +0x1DC, quicksorted when it holds two or more (pivot
            //    rand(0x272) % n, the 0x4BA140 arm rand(0x271) % n) by 0x6917D0: the
            //    Economics profit group (+0x34 of the vt+0x12C row) highest first; then per
            //    master a Guard at its cell, crew n + 1, and a GoTo to its door point when
            //    0x607530 finds one, crew n + 1.
            //  n = 0x528FB0(cell, gang): the gang's two bits of cell +0x3C (the HQ cell, then
            //  each master), stepped by 0x529000 on a bomb / fire hit (0x524820). Not
            //  modelled: n = 0, as task 12's crew.
            // Reductions: the list is the type-3/9 masters the gang runs, in grid order each
            // week (retail writes the sorted order back to +0x1DC); the HQ Pos6's subs are
            // not loaded (the Guards stand at 48 / 48).
            if (!plan_orders || !grid_) return;
            const int n = 0;
            const auto plant = [&](const Order& o) {
                if (u >= units.size()) return;
                plan_for(u, o);
                if (planned_per_unit[u] >= 4) ++u;
            };
            const auto order = [](OrderKind k, int col, int row, int crew) {
                Order o;
                o.kind = k;
                o.flags = kOrderAutoIssued;
                o.dest_col = static_cast<std::uint16_t>(col);
                o.dest_row = static_cast<std::uint16_t>(row);
                o.crew = static_cast<std::uint8_t>(crew);
                return o;
            };
            const auto go_to = [&](const CivilianDirector::DoorPoint& d) {
                Order o = order(OrderKind::GoTo, d.col, d.row, n + 1);
                o.dest_sub_x = static_cast<std::int8_t>(d.sub_x);
                o.dest_sub_y = static_cast<std::int8_t>(d.sub_y);
                plant(o);
            };
            civilians_.set_grid(&*grid_);
            const int gi = static_cast<int>(g);
            const int hc = gangs_[g].hq_col, hr = gangs_[g].hq_row;
            if (hc >= 0 && hr >= 0) {
                CivilianDirector::DoorPoint door;
                if (civilians_.gang_door(hc, hr, gi, movement_, *rng_, door)) {
                    go_to(door);
                    for (int k = 0; k < n + 3; ++k) plant(order(OrderKind::GuardLocation, hc, hr, 4));
                }
                Order p = order(OrderKind::Patrol, hc, hr, 2);
                p.area.resize(40, 32);
                p.area.set(hc / 5, hr / 5);
                plant(p);
            }
            std::vector<const Cell*> legal;
            for (const Cell& c : grid_->cells())
                if (c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
                    (c.type == 3 || c.type == 9) && c.runner_gang == gi)
                    legal.push_back(&c);
            const auto group = [&](const Cell* c) {
                return econ_state_ && c->biz_kind < econ_state_->records.size()
                           ? econ_state_->records[c->biz_kind].profit_group
                           : 0;
            };
            retail_list_sort(legal,
                             [&](const Cell* p, const Cell* e) {
                                 const int a = group(p), b = group(e);
                                 return b > a ? 1 : (b < a ? -1 : 0);
                             },
                             rng_.get());
            for (const Cell* c : legal) {
                plant(order(OrderKind::GuardLocation, c->fine_col, c->fine_row, n + 1));
                CivilianDirector::DoorPoint door;
                if (civilians_.gang_door(c->fine_col, c->fine_row, gi, movement_, *rng_, door))
                    go_to(door);
            }
        };

        // Task 6 Set Up Illegal 0x6937D0 (retail's orders, table):
        //   kinds: the first ten illegal rows less Casino, sorted by 0x693370.
        //   sites: 0x6923E0, block centres on a type-1 lot this gang owns; then, with no
        //     order placed, 0x692AE0, free centre lots within two blocks of its turf.
        //   class (0x692140, the eight cells round the centre, per kind):
        //     4 a shop the gang runs that may host the kind (Business Suspicion != 0)
        //     3 a lot the gang owns beside the centre
        //     1 a shop nobody runs that may host the kind
        //   first sweep: 1 buy the shop, 3 build a host on the lot (mode 3), 4 set up the
        //   premises, hosted by the shop (mode 2). Second sweep: 1 and 3 the same, 4 buy
        //   the centre lot. Each checks funds and deducts; an unaffordable price is kept.
        //   None at all plants Expand (@0x6949C4); only prices too dear asks GainMoney.
        // In Scene1: a shop for about $4,000, then its centre lot for $200-450, then the
        // premises for $7,000-17,000, about one step a week per gang.
        // The premises goes on the centre Lot behind its host shop (UI-SETUP-B (2),
        // The centre becomes a type-2 cell, World::install_illegal).
        //     2 a vacant shop that may not host the kind: bought (the settle's
        //       vacant arm razes it to an owned Lot) at the empty-land row's SetupCost *
        //       (band + 15) / 15 (0x6937D0 L255-L262)
        // Reductions: sort ties keep kind order.
        const auto block_cell = [&](std::uint32_t bx, std::uint32_t by, std::uint32_t sub)
            -> const Cell* {
            return grid_->at(bx * 5 + sub % 5, by * 5 + sub / 5);
        };
        // Business Suspicion (city+0x25F8). A world without the table (headless fixtures)
        // reads every shop as able to host.
        const auto cover = [&](int legal, int illegal) {
            if (!suspicion_table_) return 1;
            if (static_cast<std::size_t>(legal) >= suspicion_table_->rows()) return 0;
            return suspicion_table_->at(legal, illegal);
        };
        // PLANNER-SITE-PROBE: each site's class and host are 0x692140's
        // (World::ai_illegal_site_rank), with 0x609F40 and its draw on every type-1 / type-3
        // ring cell, parts included.
        struct IllegalSite {
            std::uint32_t bx = 0, by = 0;
            int cls = 0;
            const Cell* host = nullptr;
        };
        const auto site_classes = [&](std::vector<IllegalSite>& sites, int kind) {
            for (IllegalSite& site : sites)
                site.cls = ai_illegal_site_rank(g, site.bx, site.by, kind, *rng_, site.host);
            // 0x6904A0 (through 0x690490), sorted by 0x698210 (thunk 0x4077BB, 0x6937D0 L171):
            // the class, high first; classes 4 and 1 then by the table's cover; anything else
            // equal. 0x698210 is the list quicksort of 0x4A1FB0's shape: a rand(0x272) % n
            // pivot that stays in its equal class, the arm's rand(0x271) % n pivots, and every
            // class built by prepending (retail_list_sort). fix39b: the recode's stable sort
            // kept the build order among equals and drew nothing.
            retail_list_sort(sites, [&](const IllegalSite& p, const IllegalSite& e) -> int {
                if (p.cls > e.cls) return -1;
                if (p.cls != e.cls) return 1;
                if ((p.cls != 4 && p.cls != 1) || !p.host || !e.host) return 0;
                const int cp = cover(p.host->biz_kind, kind);
                const int ce = cover(e.host->biz_kind, kind);
                return cp <= ce ? (cp != ce ? 1 : 0) : -1;
            }, rng_.get());
        };
        // 0x6934A0: a size-1 legal kind that may host the illegal one. 0x6906E0: supply
        // short of capacity first, then the higher profit group, less the gang's profile
        // when it already runs one.
        const auto host_kind_for = [&](int kind, const Cell& lot) -> int {
            int best = -1;
            const auto rank = [&](int k) {
                const data::EconRecord& r = econ_state_->records[static_cast<std::size_t>(k)];
                const bool short_of = r.number_present > 0 && r.city_capacity >= r.number_present;
                int pg = r.profit_group;
                if (r.owned_per_gang[g & 3] != 0) pg -= gangs_[g].profile[1];
                return std::pair<int, int>(short_of ? 1 : 0, pg);
            };
            for (int k = 0; k < 150 && static_cast<std::size_t>(k) < econ_state_->records.size(); ++k) {
                const data::EconRecord& r = econ_state_->records[static_cast<std::size_t>(k)];
                if (r.size != 1) continue;
                if (cover(k, kind) == 0) continue;
                if (lot.land_value < r.lv_min || lot.land_value > r.lv_max) continue;
                if (best < 0 || rank(best) < rank(k)) best = k;
            }
            return best;
        };
        const auto plan_illegal = [&]() -> int {
            if (u >= units.size() || !econ_state_ || !economy_ ||
                (g < 4 && politics_.straight[g]))
                return 0;
            std::vector<int> kinds;
            for (int k = 0; k < 10; ++k)
                if (k != 1 && static_cast<std::size_t>(k) < econ_state_->illegal_records.size())
                    kinds.push_back(k);
            // 0x693370: the 0x4FB880 ratio against 1 (a stock ratio only reads under 1 past
            // the table's end), then the profit group, less the gang's profile if it owns one.
            const auto kind_rank = [&](int k) {
                const data::IllegalRecord& r = econ_state_->illegal_records[static_cast<std::size_t>(k)];
                int pg = r.profit_group;
                if (r.owned_per_gang[g & 3] != 0) pg -= gangs_[g].profile[1];
                return std::pair<int, int>(econ_state_->illegal_pr(k) >= 1 ? 1 : 0, pg);
            };
            // fix39b: sorted by 0x6993C0 (thunk 0x4086ED, 0x6937D0 L158), the same list
            // quicksort (rand(0x272) / rand(0x271) pivots, retail_list_sort), on 0x693370
            // (thunk 0x408D0F via 0x693360), which never returns 0: with the pivot p and an
            // entry e, a ratio class of e's above p's puts e first, one below last, and in
            // one class e goes first when its profit is at least p's (@0x693425-@0x693483).
            // The recode's stable sort kept kind order among equals and drew nothing.
            retail_list_sort(kinds, [&](int p, int e) -> int {
                const auto rp = kind_rank(p), re = kind_rank(e);
                if (rp.first != re.first) return re.first > rp.first ? 1 : -1;
                return re.second >= rp.second ? 1 : -1;
            }, rng_.get());
            std::vector<IllegalSite> owned_sites, free_sites;
            const std::uint32_t bw = grid_->width(), bh = grid_->height();
            std::vector<std::uint8_t> seen(static_cast<std::size_t>(bw) * bh, 0);
            for (std::uint32_t by = 0; by < bh; ++by)
                for (std::uint32_t bx = 0; bx < bw; ++bx) {
                    const Cell* centre = grid_->at(bx * 5 + 2, by * 5 + 2);
                    if (!centre || centre->type != 1 || centre->runner_gang != static_cast<int>(g))
                        continue;
                    // Retail's premises turns the centre into type 2, which ends the site
                    // (the type test above). A premises a pre-S37 save left on a host
                    // shop still ends it: the block is what says it.
                    bool built = false;
                    for (std::uint32_t sub = 0; sub < 25 && !built; ++sub) {
                        const Cell* c = block_cell(bx, by, sub);
                        built = c && c->premises && c->premises->owner_gang >= 0;
                    }
                    if (!built) owned_sites.push_back({bx, by});
                }
            for (std::uint32_t bx = 0; bx < bw; ++bx)
                for (std::uint32_t by = 0; by < bh; ++by) {
                    const auto* cl = grid_->block_claims(bx, by);
                    if (!cl || (*cl)[g & 3] == 0) continue;
                    for (int dx = -2; dx <= 2; ++dx)
                        for (int dy = -2; dy <= 2; ++dy) {
                            const int nx = static_cast<int>(bx) + dx;
                            const int ny = static_cast<int>(by) + dy;
                            if (nx <= 0 || ny <= 0 || nx >= static_cast<int>(bw) ||
                                ny >= static_cast<int>(bh))
                                continue;
                            const auto ux = static_cast<std::uint32_t>(nx);
                            const auto uy = static_cast<std::uint32_t>(ny);
                            // S36: 0x692AE0 tests only its zeroed seen-bitmap here
                            // (0x411C90 ctor; @0x692BE6 0x411D30 on var_5C, @0x692BFB
                            // 0x411E80 marks it). The +0x54C turf test (@0x692B76) is the
                            // centre block's alone, so a block the gang claims is a site too
                            // (the recode skipped it; with a bought shop's claim, 0x525710,
                            // that dropped the lot beside the shop).
                            std::uint8_t& mark = seen[static_cast<std::size_t>(uy) * bw + ux];
                            if (mark) continue;
                            mark = 1;
                            const Cell* centre = grid_->at(ux * 5 + 2, uy * 5 + 2);
                            // 0x692AE0 @L69-L70 wants a vacant Lot (vt+0xDC).
                            if (centre && centre->type == 1 && centre->vacant &&
                                centre->runner_gang < 0)
                                free_sites.push_back({ux, uy});
                        }
                }
            std::int64_t dearest = 0;
            bool had = false;
            // S21: the orders carry no money. 0x6937D0 builds each through
            // the factory 0x6751F0 and writes only the cell (+0x18 / +0x1A; L197-L201,
            // L274-L278, L618-L622, L662-L666, L780-L784) and a Set Up's mode / kind / host
            // (+0x4C..+0x50; L349-L355, L426-L435). The money word (task order +0x24, the
            // order's +0x1C) keeps the base ctor's 0 (0x566900 L28), so the settle 0x4CC8F0
            // charges nothing and a Set Up's works pool is 0 (0x4CD2E0). The quote is spent
            // from the +0x518 budget here only. C10's runs book +0x508 = 0 for every AI gang
            // in every week.
            const auto buy = [&](const Cell& c) {
                Order o;
                o.kind = OrderKind::BuyPremises;
                o.flags = kOrderAutoIssued;
                o.dest_col = c.fine_col;
                o.dest_row = c.fine_row;
                o.money = 0;
                next_free_unit();
                if (u >= units.size()) return;
                plan_for(u++, o);
            };
            // UI-SETUP-B (2): 0x6937D0 L426-L435, class 4: the record's cell
            // (+0x18 / +0x1A) is the site's own +0 cell, the block centre Lot, and
            // the host shop goes in as the front (+0x4E / +0x50, the order's +70 /
            // +72). Class 3's legal build names the host Lot (L349-L355).
            const auto setup = [&](const Cell& c, int mode, int kind,
                                   const Cell* front = nullptr) {
                Order o;
                o.kind = OrderKind::SetUpBusiness;
                o.flags = kOrderAutoIssued;
                o.dest_col = c.fine_col;
                o.dest_row = c.fine_row;
                if (front) {
                    o.front_col = front->fine_col;
                    o.front_row = front->fine_row;
                }
                o.setup_mode = static_cast<std::uint8_t>(mode);
                o.bkind = static_cast<std::uint8_t>(kind);
                o.money = 0;
                next_free_unit();
                if (u >= units.size()) return;
                plan_for(u++, o);
            };
            std::int64_t& funds = gangs_[g].ledger.ai_budget;
            for (int sweep = 0; sweep < 2; ++sweep) {
                std::vector<IllegalSite>& sites = sweep == 0 ? owned_sites : free_sites;
                for (const int kind : kinds) {
                    const data::IllegalRecord& rec =
                        econ_state_->illegal_records[static_cast<std::size_t>(kind)];
                    site_classes(sites, kind);
                    for (const IllegalSite& site : sites) {
                        const Cell* centre = grid_->at(site.bx * 5 + 2, site.by * 5 + 2);
                        if (!centre || !site.host || site.cls == 0) continue;
                        if (centre->land_value < rec.lv_min || centre->land_value > rec.lv_max)
                            continue;
                        int price = 0;
                        int legal = -1;
                        if (site.cls == 1) {
                            // vt+0xE0 = 0x626CA0: q when vacant, else 6q / 5. A
                            // part host forwards vt+0xE0 to its master (0x6B77C0).
                            const int q = sale_value_at(site.host->fine_col, site.host->fine_row);
                            const Cell* hm = site.host;
                            if (hm->master_col != 0xFFFF || hm->master_row != 0xFFFF)
                                hm = grid_->at(hm->master_col, hm->master_row);
                            price = hm && hm->vacant ? q : 6 * q / 5;
                        } else if (site.cls == 2) {
                            // city+632 +19908 = the record row 150's +108 (SetupCost)
                            // * (the host block's band + 15) / 15.
                            const auto& recs = econ_state_->records;
                            const int sc = recs.size() > 150 ? recs[150].setup_cost : 0;
                            price = sc * (Economy::band_of(site.host->land_value) + 15) / 15;
                        } else if (site.cls == 3) {
                            legal = host_kind_for(kind, *site.host);
                            if (legal < 0) continue;
                            price = economy_->quote_order_money(3, legal, site.host->land_value,
                                                                economy_->quote_empty_land(site.host->land_value));
                        } else if (sweep == 0) {
                            price = economy_->quote_order_money(2, kind, centre->land_value,
                                                                economy_->quote_empty_land(centre->land_value));
                        }
                        // Second sweep, class 4: the centre lot. Its plan-time price is the
                        // empty-land row's SetupCost * (band + 15) / 15, stock 0 (run 3's
                        // week 5 lots leave the funds untouched). The order carries no
                        // money, so the exec charges nothing either (S21, above).
                        had = true;
                        if (funds < price) {
                            if (price > dearest) dearest = price;
                            continue;
                        }
                        sim_log("task6: g%zu wk %u kind %d class %d site (%u,%u) price %d "
                                "budget %lld", g, week_, kind, site.cls, site.bx, site.by,
                                price, static_cast<long long>(funds));
                        funds -= price;
                        // +0x44: only the premises itself finishes the task (2). Any
                        // other step leaves it active and re-planning next week (1), so
                        // a GainMoney elsewhere in the tree skips 6 and reaches Extort.
                        if (site.cls == 1 || site.cls == 2) {
                            buy(*site.host);
                        } else if (site.cls == 3) {
                            setup(*site.host, 3, legal);
                        } else if (sweep == 0) {
                            setup(*centre, 2, kind, site.host);
                            return 2;
                        } else {
                            buy(*centre);
                        }
                        return 1;
                    }
                }
            }
            if (!had) return 0;
            return dearest > 0 ? -static_cast<int>(dearest) : 0;
        };
        // NEW-HQ (.2): task 43 New HQ 0x4B6320 (thunk 0x404A0C), planted
        // only by task 41's 0x4B5DA0. Two sweeps over the site lists ai_new_hq_sites (0x692710,
        // then 0x692ED0 when the first plants nothing), each ranked by 0x692140(list, 10) (the
        // Office's row; +8 := 10 @0x4B63C8 / @0x4B67A9) and, with two sites or more, sorted by
        // the list quicksort (rand(0x272) % n pivot inline, the arm 0x4BA3F0 = 0x4A3BF0's body)
        // on 0x690590 (thunk 0x40321F -> 0x407E28): the class high first, classes 4 and 1 then
        // by the Business Suspicion cover of the host, as 0x6904A0 orders task 6's (site_classes
        // with kind 10). Each site by its class (the budget +0x518 must be >= the price):
        //   1 vt+0xE0(+0xF8) of the host (0x626CA0: ai_legal_price) -> ORDER 6 at the host;
        //   2 SetupCost[150] * (host block band + 15) / 15 -> ORDER 6 at the host;
        //   3 vt+0xD4(3, 0x6934A0(10, host)) -> ORDER 9 mode 3 with that kind at the host;
        //   4, first sweep: the centre's vt+0xD4(2, 10) -> ORDER 9 mode 2 kind 10 at the centre,
        //     the host its front (+0x4E); +0x44 := 1 and 2 (@0x4B6B82 / @0x4B6B97);
        //   4, second sweep: SetupCost[150] * (centre band + 15) / 15 -> ORDER 6 at the centre.
        // Every other plant: +0x44 := 0 and 1 (@0x4B68F5 / @0x4B690A, @0x4B71B5), so the task
        // re-plans next week. Too dear: the price kept if above the last (i), and v84 set.
        // Reductions (named): the orders go on the recode's unit cursor (as task 6's); a class-3
        // host with no kind 0x6934A0 accepts is skipped (task 6's host_kind_for); plan_orders
        // gates the handler (case 43). The orders carry no money (S21, as task 6's).
        struct NewHqStep {
            int ret = 0;               // 1 / 2 planted; 0 nothing
            bool dear = false;         // v84
            std::int64_t dearest = 0;  // i
        };
        const auto plan_new_hq = [&](GangTask& t) -> NewHqStep {
            NewHqStep st;
            // plan_illegal's two plants (0x6751F0(6) / (9) with the cell, a Set Up's mode, kind
            // and front; S21: no money).
            const auto buy = [&](const Cell& c) {
                Order o;
                o.kind = OrderKind::BuyPremises;
                o.flags = kOrderAutoIssued;
                o.dest_col = c.fine_col;
                o.dest_row = c.fine_row;
                o.money = 0;
                next_free_unit();
                if (u >= units.size()) return;
                plan_for(u++, o);
            };
            const auto setup = [&](const Cell& c, int mode, int kind,
                                   const Cell* front = nullptr) {
                Order o;
                o.kind = OrderKind::SetUpBusiness;
                o.flags = kOrderAutoIssued;
                o.dest_col = c.fine_col;
                o.dest_row = c.fine_row;
                if (front) {
                    o.front_col = front->fine_col;
                    o.front_row = front->fine_row;
                }
                o.setup_mode = static_cast<std::uint8_t>(mode);
                o.bkind = static_cast<std::uint8_t>(kind);
                o.money = 0;
                next_free_unit();
                if (u >= units.size()) return;
                plan_for(u++, o);
            };
            std::int64_t& funds = gangs_[g].ledger.ai_budget;
            const auto& recs = econ_state_->records;
            const std::int64_t sc150 = recs.size() > 150 ? recs[150].setup_cost : 0;
            for (int sweep = 0; sweep < 2; ++sweep) {
                std::vector<IllegalSite> sites;
                for (const std::uint32_t p : ai_new_hq_sites(g, sweep))
                    sites.push_back({p & 0xFFFFu, p >> 16});
                if (sites.empty()) continue;   // v90 <= 0 (@LABEL_71 / LABEL_178)
                t.p8 = 10;
                site_classes(sites, 10);
                for (const IllegalSite& site : sites) {
                    const Cell* centre = grid_->at(site.bx * 5 + 2, site.by * 5 + 2);
                    if (site.cls < 1 || site.cls > 4 || !site.host || !centre) continue;
                    std::int64_t price = 0;
                    int legal = -1;
                    if (site.cls == 1) {
                        price = ai_legal_price(*site.host);
                    } else if (site.cls == 2) {
                        price = sc150 * (Economy::band_of(site.host->land_value) + 15) / 15;
                    } else if (site.cls == 3) {
                        legal = host_kind_for(10, *site.host);
                        if (legal < 0) continue;
                        price = economy_->quote_order_money(
                            3, legal, site.host->land_value,
                            economy_->quote_empty_land(site.host->land_value));
                    } else if (sweep == 0) {
                        price = economy_->quote_order_money(
                            2, 10, centre->land_value,
                            economy_->quote_empty_land(centre->land_value));
                    } else {
                        price = sc150 * (Economy::band_of(centre->land_value) + 15) / 15;
                    }
                    if (funds < price) {
                        st.dear = true;
                        if (price > st.dearest) st.dearest = price;
                        continue;
                    }
                    sim_log("task43: g%zu wk %u sweep %d class %d site (%u,%u) price %lld "
                            "budget %lld", g, week_, sweep, site.cls, site.bx, site.by,
                            static_cast<long long>(price), static_cast<long long>(funds));
                    funds -= price;
                    if (site.cls == 1 || site.cls == 2) {
                        buy(*site.host);
                    } else if (site.cls == 3) {
                        setup(*site.host, 3, legal);
                    } else if (sweep == 0) {
                        setup(*centre, 2, 10, site.host);
                        t.planned = true;
                        st.ret = 2;
                        return st;
                    } else {
                        buy(*centre);
                    }
                    t.planned = false;
                    st.ret = 1;
                    return st;
                }
            }
            return st;
        };
        // Money branch targets: collect from held rackets wherever
        // they stand (task 7 batches over the gang's OWN block bitmap), and
        // extort unprotected businesses per the task-15 model — the retail
        // Extort handler spiral-scans the whole map for extortable sites
        // (budget-capped, HQ-out) with NO claimed-turf prerequisite; success
        // then claims the block (spiral-claim 0x690E80), which is exactly
        // how a gang with no authored premises stands its income up on
        // generated/tutorial maps (the old ours-or-enemy-grew gate left
        // those AIs with ZERO money orders -> the week-9 mass bankruptcy).
        //
        // Task 48 Take Over
        // Protection is NEVER PLANTED in retail — the ctor 0x674590 has no
        // caller that pushes 0x30 (66 call sites in 40 functions; the
        // 8-week runtime census logged 999 constructions and no 48). The
        // old max-heat rival takeover set is retired. What it compensated
        // for is the task-15 candidate test itself: the spiral callback
        // 0x690F50 accepts a type-3/9 MASTER that no gang owns (vt+0x58(g)
        // false for g = 0..3) and that does not already pay ME (vt+0x60)
        // — a RIVAL's protection racket is extortable like an unracketed
        // shop. The whole test, the 0x609F40 site test with its draw included, is
        // World::ai_extort_site, run on each cell plan_extort's spiral reaches.
        const int hq_c = gangs_[g].hq_col, hq_r = gangs_[g].hq_row;

        // Task 7 (0x694CF0): the mark 0x690E80 takes every block of the gang's
        // claim bitmap +0x54C, and the batch 0x6753B0 cuts it into at most 10
        // crew-1 orders. 0x6756F0 grows each one block by block, nearest next,
        // until the 0x5679E0 case 7 tour from the office beats city+0x86E8; the
        // block that overflows stays for the next order. Run 2 reads
        // tours of 10066-11986. Each order fills its team's week, so it takes a
        // unit of its own: stacked four to a unit, half of them never started
        // and the gang collected from under half of its rackets.
        const auto plan_collect = [&] {
            const auto bw = static_cast<std::uint16_t>(grid_->width());
            const auto bh = static_cast<std::uint16_t>(grid_->height());
            OrderArea work;
            work.resize(bw, bh);
            for (std::uint16_t br = 0; br < bh; ++br)
                for (std::uint16_t bc = 0; bc < bw; ++bc) {
                    const auto* claims = grid_->block_claims(bc, br);
                    if (claims && (*claims)[g] > 0) work.set(bc, br);
                }
            OrderTimeEnv env;
            env.grid = &*grid_;
            env.entities = &entities_;
            env.crimes = crime_table_;
            next_free_unit();
            int n = 0;
            while (work.count() > 0 && n < 10 && u < units.size()) {
                Order o;
                o.kind = OrderKind::CollectProtection;
                o.flags = kOrderAutoIssued;
                o.area.resize(bw, bh);
                collect_tour_fill(o, work, hq_c, hq_r, env);
                if (o.area.count() <= 0) break;   // the batch's v25 stop
                plan_for(u++, o);
                ++n;
            }
        };
        // Task 15 (0x695790): the 0x6753B0 batch of at most 10 orders, each a
        // cell bitmap trimmed to one week's tour (0x567860 drops cells while the
        // 0x5679E0 case 18 time beats city+0x86E8). That time, from the HQ:
        // 0x567930's 240 per block walked on each axis, then 200 per block and
        // CrimeTime[0x12] + 260 per cell. Retail's tours read 8664-11922
        // and take 13 cells an order. Each order fills its team's week, so it
        // takes a unit of its own. S15: the pool is the
        // 0x60AD60 spiral from the HQ cell over the fine cells, the candidates in
        // spiral order up to the cap 6 * (int16)(9 * 0x568160(18)) (1,296 in every
        // scan of C6's run; the recode takes C6's figure, 0x568160 is not ported),
        // each marked in gang+0x55C, which the scan skips: a second batch the same
        // week gets only cells past the first pool (C6's g2: 85 and 24 cells). Who
        // clears +0x55C is not traced; the recode's starts empty each weekly plan
        // (CHOICE). Each order is filled by ai_extort_tour (0x6756F0).
        OrderArea extort_planned;   // gang+0x55C
        extort_planned.resize(static_cast<std::uint16_t>(grid_->width() * 5),
                              static_cast<std::uint16_t>(grid_->height() * 5));
        const auto plan_extort = [&]() -> int {
            OrderArea pool;
            pool.resize(extort_planned.w, extort_planned.h);
            {
                int hits = 0;
                // PLANNER-SITE-PROBE: the spiral's test 0x690F50 on each cell not
                // yet marked (World::ai_extort_site: 0x609F40 and its draw on every type-3 / 9
                // master reached, before the gang tests).
                ring_walk(hq_c, hq_r, extort_planned.w, extort_planned.h, [&](int x, int y) {
                    if (extort_planned.test(x, y)) return false;
                    if (!ai_extort_site(g, x, y, *rng_)) return false;
                    pool.set(x, y);
                    extort_planned.set(x, y);
                    return ++hits >= 1296;
                });
            }
            next_free_unit();
            int n = 0;
            while (n < 10 && u < units.size()) {
                const Order o = ai_extort_tour(pool, hq_c, hq_r);
                if (o.area.count() == 0) break;   // an empty area ends the batch
                plan_for(u++, o);
                ++n;
            }
            return n;
        };

        // The attack packages (23 / 26 and children). no crew budget.
        AiPlanCtx attack{units, u, planned, planned_per_unit};

        // ---- the task tree ------------------------------
        // Handlers: `0x6773F0` dispatch, Bodies that are
        // reductions say so; the shape of each handler (what it plants, under
        // which gate, what it returns) is retail's.
        GangStrategy& strat = strategies_[g & 3];
        if (!strat.root) strat.set_root(49);
        const int gi_me = static_cast<int>(g);
        const std::array<int, 4> members_of = [&] {
            std::array<int, 4> m{};
            for (const Entity& e : entities_.all())
                if (e.kind == EntityKind::Person && e.alive && !e.custody &&
                    e.gang >= 0 && e.gang <= 3 &&
                    !(e.source_section == 15 && e.raw_tag == 28))
                    ++m[static_cast<std::size_t>(e.gang)];
            return m;
        }();
        std::function<int(GangTask&)> handler, handler_body;
        // Create, run once: 1 = adopt, 2 = credited and destroyed, 0 = destroyed.
        const auto run_child = [&](GangTask& parent, std::uint8_t type, int p8,
                                   int prio, bool adopt_any) -> int {
            auto c = strat.make(type);
            if (p8 != -1) c->p8 = p8;
            c->prio40 = prio;
            const int r = strat.execute(*c, handler);
            if (type == 15)
                sim_log("extort child: g%zu wk %u parent %u/%u p8 %d -> %d", g, week_,
                        static_cast<unsigned>(parent.type), static_cast<unsigned>(parent.serial),
                        parent.p8, r);
            if (r == 1 || (r == 2 && adopt_any))
                strat.adopt(parent, std::move(c));
            else
                strat.destroy(std::move(c));
            return r;
        };
        // Each order a handler plants carries the running task's serial
        // (0x6751F0: item +4 = task +0x1C) and its +0x40; a child's own orders
        // are keyed first, by its own call.
        handler = [&](GangTask& t) -> int {
            const std::size_t n0 = planned.size();
            const int r = handler_body(t);
            if (plan_tags.size() < planned.size()) plan_tags.resize(planned.size());
            for (std::size_t i = n0; i < planned.size(); ++i)
                if (plan_tags[i].key == 0) {
                    plan_tags[i] = AiPlanTag{t.serial, t.prio40};
                    if (g < 4) ai_week_plants_[g].push_back(AiPlantNote{planned[i].order, t.type});
                }
            return r;
        };
        handler_body = [&](GangTask& t) -> int {
            switch (t.type) {
                case 49: {   // Win Game 0x6AF720: {50, 25}
                    t.force = true;
                    t.planned = false;
                    for (const std::uint8_t k : {std::uint8_t{50}, std::uint8_t{25}}) {
                        if (t.has_descendant(k)) continue;
                        if (run_child(t, k, -1, 0, false) == 2) t.planned = true;
                    }
                    return !t.children.empty() || t.planned ? 1 : 0;
                }
                case 50: {   // Elections 0x6AFA90 (task 26 / 36 / 37 reduced)
                    if (gangs_[g].cash >= 500) run_elections();
                    emit_specialist_sites();
                    return t.children.empty() ? 2 : 1;
                }
                case 25: {   // Sole Leader 0x6AF840 (the bumps ran above)
                    bool alone = true;
                    for (std::size_t i = 0; i < gangs_.size() && i < 4; ++i)
                        if (i != g && gangs_[i].active) alone = false;
                    if (alone) {
                        t.planned = true;
                        return 2;
                    }
                    for (const std::uint8_t k : {std::uint8_t{22}, std::uint8_t{23}}) {
                        if (t.has_descendant(k)) continue;
                        run_child(t, k, -1, 0, false);
                    }
                    return t.children.empty() ? 0 : 1;
                }
                case 22: {   // Make me Strong 0x4B0990
                    int deficit = 0;
                    bool enemy_grew = false;
                    const int mine = members_of[g & 3];
                    const int my_blocks = grid_->claimed_blocks(gi_me);
                    for (int i = 0; i < 4 && i < static_cast<int>(gangs_.size()); ++i) {
                        if (!gangs_[static_cast<std::size_t>(i)].active) continue;
                        const int m = members_of[static_cast<std::size_t>(i)];
                        if (mine < m) deficit += m - mine;
                        if (120 * my_blocks / 100 < grid_->claimed_blocks(i))
                            enemy_grew = true;
                    }
                    t.force = true;
                    t.planned = false;
                    for (const std::uint8_t k :
                         {std::uint8_t{14}, std::uint8_t{24}, std::uint8_t{30},
                          std::uint8_t{31}, std::uint8_t{41}, std::uint8_t{45},
                          std::uint8_t{46}}) {
                        if (t.has_descendant(k)) continue;
                        if (k == 30 && deficit <= 4) continue;
                        if (k == 14 && !enemy_grew) continue;
                        const int r = run_child(t, k, k == 14 ? 10 : -1, 0, false);
                        if (r != 0) t.planned = true;
                    }
                    return t.planned || !t.children.empty() ? 1 : 0;
                }
                case 14: {   // Expand Territory 0x676690
                    const int cur = grid_->claimed_blocks(gi_me);
                    if (t.pC == 0) t.p8 += cur;
                    t.pC = cur;
                    sim_log("expand: g%zu wk %u serial %d target %d blocks %d", g, week_,
                            static_cast<int>(t.serial), t.p8, cur);
                    if (t.p8 <= t.pC) {
                        t.planned = true;
                        return 2;
                    }
                    const int r = run_child(t, 15, t.p8 - t.pC, 0, false);
                    if (r == 1) {
                        t.planned = true;
                        return 1;
                    }
                    if (r == 2) {
                        t.planned = false;
                        return 1;
                    }
                    return 0;
                }
                case 15: {   // Extort 0x695790
                    if (!plan_orders) return 0;
                    const int n15 = plan_extort();
                    sim_log("extort batch: g%zu wk %u under %d orders %d", g, week_,
                            static_cast<int>(t.serial), n15);
                    if (n15 == 0) return 0;
                    t.planned = true;
                    return 2;
                }
                case 24: {   // Consolidate 0x4B0C40: +0x44 = 0, +0x46 = 1, so one
                    // object re-plans every week (24 x 4 in 8 weeks).
                    t.force = true;
                    t.planned = false;
                    if (plan_orders) consolidate();
                    return 1;
                }
                case 30: {   // Recruit 0x6760B0 (S24: ai_recruit_batch). Each order
                    // fills its man's week, so it takes a unit of its own (as task 7's).
                    if (!plan_orders) return 0;
                    int marked = 0;
                    movement_.set_grid(&*grid_);   // S25: the Exchange door test reads these
                    civilians_.set_grid(&*grid_);
                    const std::vector<Order> batch = ai_recruit_batch(g, &marked);
                    next_free_unit();
                    for (const Order& o : batch) {
                        if (u >= units.size()) break;
                        plan_for(u++, o);
                    }
                    if (marked <= 0) return 0;   // @0x67614D
                    t.planned = true;            // this[68] = 1
                    return 2;
                }
                case 31: {   // Officials 0x4B10F0: +0x44 = 0, +0x46 = 1
                    t.force = true;
                    t.planned = false;
                    // 34 Court Cases and 40 stay inside the staged bribe block. C5's
                    // trees hold no 34 node (it returns 2 and is deleted).
                    if (gangs_[g].cash >= 500) run_bribes();
                    // / S15: each child is adopted unless it returned 2, a 0
                    // included (`Execute == 2 ? delete : AdoptChild`). So the 32 that
                    // returns 0 is kept, and next week its 0 makes the executor
                    // destroy all of 31's children, the 38 chain too; this handler
                    // then rebuilds it with fresh serials (C5: g2's
                    // 38/13 at counter 1, 38/24 at counter 2).
                    const auto keep_unless_2 = [&](std::uint8_t type) {
                        auto c = strat.make(type);
                        if (strat.execute(*c, handler) == 2)
                            strat.destroy(std::move(c));
                        else
                            strat.adopt(t, std::move(c));
                    };
                    // city+0x29C, the police force; it always stands, so his arms
                    // run. S16: v16[i] = the chief's A[i] less
                    // B[i] (his +0x48 object's +0x18+i - +0x1C+i, 0x5A2AB0 - 0x5A42B0);
                    // v17 counts the gangs below mine; v9 = (profile +0x4BA - 1) * 64 +
                    // mine. Scene1's +0x4BA is 0 for all four gangs, so only g2 (v17 = 3)
                    // passes, every week of C7's run (v9 79 / 42 / 49 / 55 / 61 / 66).
                    {
                        std::array<int, 4> v16{};
                        for (std::size_t i = 0; i < 4; ++i)
                            v16[i] = static_cast<int>(chief_.a[i]) - static_cast<int>(chief_.b[i]);
                        const int v8 = v16[g & 3];
                        int v17 = 0;
                        for (const int v : v16)
                            if (v < v8) ++v17;
                        const int v9 = (static_cast<int>(gangs_[g].profile[6]) - 1) * 64 + v8;
                        if ((v9 > 128 || (v17 > 2 && v9 > 0)) && !t.has_descendant(38))
                            keep_unless_2(38);
                    }
                    if (!t.has_descendant(32)) keep_unless_2(32);
                    return 1;
                }
                case 38: {   // PoliceChief 0x4B1FB0: 36 {+8 = the chief}, then 37 Donate
                    for (const std::uint8_t k : {std::uint8_t{36}, std::uint8_t{37}}) {
                        auto c = strat.make(k);
                        c->p8 = 1;   // the chief's +0x48 (the recode has the one chief)
                        const int r = strat.execute(*c, handler);
                        if (r == 1) {
                            strat.adopt(t, std::move(c));
                            t.planned = true;
                            return 1;
                        }
                        strat.destroy(std::move(c));
                        if (r == 2) {
                            t.planned = true;
                            return 2;
                        }
                    }
                    return 0;   // 37 Donate (0x4B35F0) is not ported: it returns 0
                }
                case 36: {   // Bribe 0x4B3970, 38's arm (the chief, class 0x11)
                    if (t.p8 == 0) return 0;
                    // Run a child of 36's: 1 adopts it (+0x44 = 1, 1); 2 deletes it
                    // (+0x44 = 0, 1); 0 deletes it (+0x44 = 1, 2).
                    const auto child = [&](std::uint8_t type, int p8) {
                        auto c = strat.make(type);
                        if (p8 != -1) c->p8 = p8;
                        const int r = strat.execute(*c, handler);
                        if (r == 1) {
                            strat.adopt(t, std::move(c));
                            t.planned = true;
                            return 1;
                        }
                        strat.destroy(std::move(c));
                        t.planned = r != 2;
                        return r == 2 ? 1 : 2;
                    };
                    // No lawyer (+0x48C): 39, unless one is active (strategy +0x33).
                    if (!ai_specialist_live(gangs_[g].attorney_index1)) {
                        if (strat.active[39]) {
                            t.planned = true;
                            return 2;
                        }
                        return child(39, -1);
                    }
                    // / S16: the price is the chief's vt+0x64,
                    // 0x579820 = Constants[118] + Constants[119] * res(me) / 255 (C7's
                    // 17,803 at counter 0, 17,098 at counter 1).
                    const std::int64_t price =
                        police_chief_price(chief_, static_cast<int>(g), constants_);
                    std::int64_t& funds = gangs_[g].ledger.ai_budget;
                    if (price < funds) {
                        // Under the budget +0x518: the budget pays it, and a kind-41
                        // order (0x566900, the chief at +0x18) goes on the lawyer's list
                        // (0x760A70). 0x760880 checks the list: its Crime row times
                        // summed within city+0x86E8 and the wealth not below 0, else
                        // 0x760BF0 takes the order off again; the budget is not
                        // refunded (C7's counter-5 CourtCases proposal). Either way 36
                        // returns 2. The lawyer walks it to the chief (0x75F940;
                        // OrderSystem::execute_chief_bribe).
                        funds -= price;
                        const std::size_t li = gangs_[g].attorney_index1 - 1;
                        const auto row_time = [&](OrderKind k) {
                            const auto row = static_cast<std::size_t>(k);
                            return crime_table_ && row < crime_table_->size()
                                       ? (*crime_table_)[row].order_time
                                       : 0;
                        };
                        long long list_time = row_time(OrderKind::BribeOfficial);
                        if (const OrderQueue* lq = orders_.queue(li)) {
                            if (lq->has_current()) list_time += row_time(lq->current()->kind);
                            for (const Order& q : lq->pending()) list_time += row_time(q.kind);
                        }
                        const auto& post = justice_.chief_post(0);
                        if (list_time <= kGroupTimeBudget && post.col >= 0 &&
                            lawyer_order_refusal(g, OrderKind::BribeOfficial, 0) == kRefusalNone) {
                            Order o;
                            o.kind = OrderKind::BribeOfficial;
                            o.flags = kOrderAutoIssued;
                            o.dest_col = static_cast<std::uint16_t>(post.col);
                            o.dest_row = static_cast<std::uint16_t>(post.row);
                            orders_.assign(li, o);
                            sim_log("chief: g%zu's lawyer takes a bribe of %lld to him", g,
                                    static_cast<long long>(price));
                        } else {
                            sim_log("chief: g%zu's proposal refused by the lawyer's list", g);
                        }
                        t.planned = true;
                        return 2;
                    }
                    return child(1, static_cast<int>(price));   // GainMoney {price}
                }
                case 32: {   // FBI 0x4B1D50 L22-28
                    if (!ai_fbi_watch(g)) return 0;
                    const bool acct =
                        ai_specialist_live(gangs_[g].accountant_index1);
                    run_child(t, acct ? 3 : 53, -1, 0, false);
                    if (t.children.empty()) return 0;
                    t.planned = true;
                    return 1;
                }
                case 3: {    // Buy Legal 0x6958E0 (069/006958E0.txt, asm tail 0x695B10..)
                    // Retail's only planter of 3 is
                    // task 32 FBI 0x4B1D50 L22-28 (the FBI pressure and an accountant, case
                    // 32 above). TASK3-CANDIDATES, the handler whole:
                    //  - 0x68FDD0: the gang runs more than half of its turf's type-3 cells
                    //    -> 0 (@0x69596B);
                    //  - 0x68FAD0 finds no frontier cell -> child 14 {+8 = 4} run at once
                    //    (0x6773F0): 0 destroys it and returns 0, 1 or 2 adopts it
                    //    (0x677A80, @0x695A08);
                    //  - the 0x68FF20 list, sorted by 0x4FA550 with 0x6906B0 / 0x6906E0;
                    //  - the first cell whose vt+0xE0(g) is under the budget +0x518
                    //    (`jle` @0x695A7E: funds > price) is bought: the budget pays at
                    //    once (@0x695A8C), the cheapest dearer price is kept and never read;
                    //  - nothing bought -> 0 (@0x695B04); with the child -> +0x44 = 1, 1,
                    //    and no order (the money is gone; @0x695B57); else ORDER 6 at the
                    //    cell's own point (a part's possible) and 2 (@0x695B17..@0x695B50).
                    //    S21: the order's money word keeps the ctor's 0 (0x566900 L28).
                    // The old staged pick (the first unrun business on turf in grid order at
                    // 500 + till) is gone.
                    if (!plan_orders || g >= 4) return 0;
                    if (ai_buy_legal_gate(g)) return 0;
                    bool expand = false;
                    if (!ai_buy_legal_scan(g, *rng_, nullptr)) {
                        if (run_child(t, 14, 4, 0, true) == 0) return 0;
                        expand = true;
                    }
                    std::vector<const Cell*> cands;
                    ai_buy_legal_scan(g, *rng_, &cands);
                    ai_buy_legal_sort(g, cands, *rng_);
                    std::int64_t& funds = gangs_[g].ledger.ai_budget;
                    const Cell* bought = nullptr;
                    for (const Cell* c : cands) {
                        const std::int64_t price = ai_legal_price(*c);
                        if (funds > price) {
                            sim_log("task3: g%zu wk %u buys (%u,%u) price %lld budget %lld "
                                    "of %zu", g, week_, c->fine_col, c->fine_row,
                                    static_cast<long long>(price),
                                    static_cast<long long>(funds), cands.size());
                            funds -= price;
                            bought = c;
                            break;
                        }
                    }
                    if (!bought) return 0;
                    if (expand) {
                        t.planned = true;
                        return 1;
                    }
                    next_free_unit();   // as task 6's Buy (the recode's unit cursor)
                    if (u < units.size()) {
                        Order o;
                        o.kind = OrderKind::BuyPremises;
                        o.flags = kOrderAutoIssued;
                        o.dest_col = bought->fine_col;
                        o.dest_row = bought->fine_row;
                        o.money = 0;
                        plan_for(u++, o);
                    }
                    return 2;
                }
                case 43: {   // New HQ 0x4B6320 (NEW-HQ; plan_new_hq above)
                    if (!plan_orders || g >= 4 || !econ_state_ || !economy_) return 0;
                    const NewHqStep st = plan_new_hq(t);
                    if (st.ret != 0) return st.ret;
                    // Nothing planted. A price too dear (v84): child 1 GainMoney {+8 = i}
                    // (@0x4B71C4..); else child 14 Expand {+8 = 4} (@0x4B7220..). Each is run
                    // once (0x6773F0): 0 deletes it and 43 returns 0 (@0x4B71F7 / @0x4B7283);
                    // 1 or 2 adopts it (0x677A80), +0x44 := 1, and 1 (@0x4B720A / @0x4B7296).
                    const int r = st.dear
                                      ? run_child(t, 1, static_cast<int>(st.dearest), 0, true)
                                      : run_child(t, 14, 4, 0, true);
                    if (r == 0) return 0;
                    t.planned = true;
                    return 1;
                }
                case 39:     // Recruit Lawyer 0x676D60
                case 53: {   // Recruit Accountant 0x6768D0
                    const std::uint8_t tag = t.type == 39 ? 27 : 26;
                    const std::uint32_t slot = tag == 27
                                                   ? gangs_[g].attorney_index1
                                                   : gangs_[g].accountant_index1;
                    if (ai_specialist_live(slot)) return 2;
                    ai_recruit_specialist(g, tag, specialist_sites);
                    emit_specialist_sites();
                    t.planned = true;
                    return 1;
                }
                case 41: {   // Assets 0x4B3C50
                    t.force = true;
                    t.planned = false;
                    if (!t.has_descendant(18))
                        t.planned = run_child(t, 18, -1, 0, false) == 1;
                    ai_staff_pay(g);   // L128-L129: 0x408F85, then 0x406311 = 0x4B4D40
                    // Merge 37: 0x4B3C50 L139-L143 order - staff pay 0x406311, the business
                    // pass 0x405CB8 (W2/W6), then the keeper pass / bribe block (W1).
                    // L141: 0x405CB8 = 0x4B5AF0, the business pass: the open /
                    // close flag writes, and an ORDER 2 Run Business for each site it
                    // lists (planted in list order; the crew byte is the GangOrder ctor's
                    // 0x16FC table byte, not read: the recode's Order default).
                    for (const std::uint32_t site : ai_business_pass(g)) {
                        if (!plan_orders || u >= units.size()) break;
                        Order o;
                        o.kind = OrderKind::RunBusiness;
                        o.flags = kOrderAutoIssued;
                        o.dest_col = static_cast<std::uint16_t>(site & 0xFFFF);
                        o.dest_row = static_cast<std::uint16_t>(site >> 16);
                        plan_for(u, o);
                        if (planned_per_unit[u] >= 4) ++u;
                    }
                    // NEW-HQ (.1): L142 0x4082BA = 0x4B5DA0, after the
                    // business pass and before the keeper pass. It sets +0x46 (@0x4B5DB1).
                    //  HQ arm: the cell at +0x2D0 (0x664D50) of GetType 2; v2 = a rival's
                    //   vt+0x90 holds on it. Unless a task 42 is below 41 (0x677970), it is
                    //   compromised when vt+0x88 & 0x20, vt+0xC8 != 0, or v2 and
                    //   rand(0x129) % 20 == 0 (drawn only then). Compromised: the +0x1FC walk
                    //   takes the first premises of kind +0x54 == 10 with neither 0x20 nor
                    //   works and no rival's vt+0x90 on the HQ CELL (@0x4B5EE6 calls edi's,
                    //   the HQ's, not the premises'), and 0x6DBC70 moves the HQ there; none,
                    //   and no task 43 below 41: child 43 run once, adopted on 1 (0x677A80),
                    //   deleted on 0 or 2.
                    //  Hideaway arm (LABEL_54): the cell at +0x2D6 of GetType 2 and not the
                    //   HQ cell (`cmp esi, edi` @0x4B60A1; edi = the task when the HQ is not
                    //   GetType 2, @0x4B605F). Unless a task 44 is below 41: compromised as
                    //   above with its own vt+0x90 and rand(0x12A). The walk's rival test reads
                    //   edi's vt+0x90 (the HQ cell; @0x4B619A); with edi the task, vt+0x90 is
                    //   0x7390E0 (the task vtable 0x780F5C runs out at +8), a bare `retn` that
                    //   leaves al = 0x5C (the vtable pointer's low byte, loaded @0x4B6199):
                    //   true, so no premises takes it. The move is 0x6DBC40; none, and no task
                    //   43: child 43 (push 2Bh @0x4B629E: 43, not 44), as the HQ arm.
                    // 0x4B5DA0 never plants task 44 (its handler 0x4B7300 returns 0).
                    if (grid_ && g < 4) {
                        t.force = true;
                        const auto cell_at = [&](int col, int row) -> Cell* {
                            if (col < 0 || row < 0) return nullptr;
                            return grid_->at_mutable(static_cast<std::uint32_t>(col),
                                                     static_cast<std::uint32_t>(row));
                        };
                        const auto get_type2 = [&](const Cell* c) {
                            const Cell* m = c ? t2_master(*grid_, *c) : nullptr;
                            return m && t2_get_type(*m) == 2;
                        };
                        Cell* hq = cell_at(gangs_[g].hq_col, gangs_[g].hq_row);
                        const bool hq_t2 = get_type2(hq);
                        if (!hq_t2) hq = nullptr;   // v3 = the task (never a cell)
                        const auto office_walk = [&](bool hideaway) -> bool {
                            for (Cell* p : ai_premises_list(g)) {
                                const bool block = hq ? ai_rival_knows(g, *hq) : true;
                                if (p->premises->ill_type == 10 && !ai_cell_flag20(*p) &&
                                    ai_cell_works(*p) == 0 && !block) {
                                    if (hideaway) ai_move_hideaway(g, *p);
                                    else ai_move_hq(g, *p);
                                    return true;
                                }
                            }
                            return false;
                        };
                        const auto compromised = [&](const Cell& c, bool known) {
                            if (ai_cell_flag20(c) || ai_cell_works(c) != 0) return true;
                            return known && rng_->next_u32() % 20 == 0;   // rand(0x129 / 0x12A)
                        };
                        if (hq && !t.has_descendant(42) &&
                            compromised(*hq, ai_rival_knows(g, *hq))) {
                            sim_log("newhq: g%zu wk %u HQ (%d,%d) compromised", g, week_,
                                    gangs_[g].hq_col, gangs_[g].hq_row);
                            if (!office_walk(false) && !t.has_descendant(43))
                                run_child(t, 43, -1, 0, false);
                        }
                        Cell* hide = cell_at(gangs_[g].hideaway_col, gangs_[g].hideaway_row);
                        if (get_type2(hide) && hide != hq && !t.has_descendant(44) &&
                            compromised(*hide, ai_rival_knows(g, *hide))) {
                            sim_log("newhq: g%zu wk %u hideaway (%d,%d) compromised", g, week_,
                                    gangs_[g].hideaway_col, gangs_[g].hideaway_row);
                            if (!office_walk(true) && !t.has_descendant(43))
                                run_child(t, 43, -1, 0, false);
                        }
                    }
                    // W1: L132 0x4B4500 (the keepers over tolerance), then with a count the
                    // bribe block (L133-L316). Planted: on to the sour test (LABEL_100). Too
                    // dear: GainMoney {price} (L284-L314): 1 adopts it (+0x44 = 1), 2 deletes
                    // it (+0x44 = 0), either skipping the sour test (LABEL_115); 0 deletes it
                    // and the sour test runs.
                    if (ai_keeper_tolerance(g, &attack) > 0) {
                        std::int64_t price = 0;
                        if (ai_assets_bribe(g, &attack, &price) == 2) {
                            auto gm = strat.make(1);
                            gm->p8 = static_cast<int>(price);
                            const int r = strat.execute(*gm, handler);
                            if (r == 1) {
                                strat.adopt(t, std::move(gm));
                                t.planned = true;
                                return 1;
                            }
                            strat.destroy(std::move(gm));
                            if (r == 2) {
                                t.planned = false;
                                return 1;
                            }
                        }
                    }
                    // L454-466: GainMoney {10,000,000} whenever the wage bill
                    // differs from the income lanes' low bytes.
                    long wages = 0;
                    for (const Entity& e : entities_.all())
                        if (e.kind == EntityKind::Person && e.alive &&
                            e.gang == gi_me)
                            wages += e.wage;
                    const auto& led = g < last_week_.gang_ledgers.size()
                                          ? last_week_.gang_ledgers[g]
                                          : gangs_[g].ledger;
                    const long sour = wages - (led.illegal_income & 0xFF) -
                                      (led.legal_income & 0xFF);
                    if (!t.has_descendant(1) && sour != 0 &&
                        run_child(t, 1, 10000000, 0, false) == 1)
                        t.planned = true;
                    return 1;
                }
                case 18: {   // Protection 0x694DE0: 7 then 8, never adopted
                    if (run_child(t, 7, -1, 0, false) != 0) t.planned = true;
                    if (run_child(t, 8, -1, 0, false) != 0) t.planned = true;
                    return t.planned ? 2 : 0;
                }
                case 8: {    // Increase Protection 0x694A70
                    increase_protection(g);
                    return t.planned ? 2 : 0;
                }
                case 7: {    // Collect Protection 0x694CF0
                    if (plan_orders) plan_collect();
                    t.planned = true;
                    return 2;
                }
                case 1: {    // Gain Money 0x695CE0
                    static const std::array<std::array<std::array<int, 2>, 6>, 4>
                        kRows = {{
                            {{{15, 0}, {12, 0}, {4, 0}, {6, 2000}, {9, 0}, {10, 0}}},
                            {{{6, 2000}, {4, 0}, {15, 0}, {12, 0}, {9, 0}, {10, 0}}},
                            {{{6, 2000}, {15, 0}, {12, 0}, {4, 0}, {9, 0}, {10, 0}}},
                            {{{15, 0}, {4, 0}, {6, 2000}, {12, 0}, {9, 0}, {10, 0}}},
                        }};
                    const auto& row = kRows[gangs_[g].profile[2] & 3];
                    t.force = true;
                    bool done = false;
                    if (!t.children.empty()) {
                        const int first = t.children.front()->type;
                        for (const auto& pair : row) {
                            if (pair[0] == first) break;
                            if (!strat.active[static_cast<std::size_t>(pair[0])] &&
                                pair[1] < t.p8) {
                                for (auto& c : t.children) strat.destroy(std::move(c));
                                t.children.clear();
                                break;
                            }
                        }
                        done = true;
                    } else {
                        if (gangs_[g].ledger.ai_budget >= t.p8) return 2;
                        for (const auto& pair : row) {
                            if (strat.active[static_cast<std::size_t>(pair[0])] ||
                                pair[1] >= t.p8)
                                continue;
                            if (run_child(t, static_cast<std::uint8_t>(pair[0]), t.p8,
                                          0, true) != 0) {
                                done = true;
                                break;
                            }
                        }
                        for (const auto& pair : row) {
                            if (done) break;
                            if (pair[0] == 6 || pair[1] >= t.p8) continue;
                            if (run_child(t, static_cast<std::uint8_t>(pair[0]), t.p8,
                                          0, true) != 0)
                                done = true;
                        }
                        if (!done && run_child(t, 19, t.p8, 0, true) != 0)
                            done = true;
                    }
                    if (!done) return 0;
                    t.planned = true;
                    return 1;
                }
                case 6: {    // Set Up Illegal 0x6937D0
                    if (!plan_orders) return 0;
                    const int r = plan_illegal();
                    if (r > 0) {
                        t.planned = r == 2;
                        // A step plants no Expand of its own. The
                        // reduction did (standing in for the bribe tasks'
                        // GainMoney), and gave every gang an Extort batch in the opening
                        // plan; retail's counter 0 has none for g1 / g2 and one for g3
                        // (its second GainMoney's, serial 6). Extort reaches the buying
                        // gangs through task 22 and the GainMoney rows, as retail's.
                        // / S15: the premises (mode 2) sets +0x44 and returns 2
                        // (@0x694201, @0x6942F6), so its GainMoney re-plans in the same
                        // pass; any other step clears +0x44 and returns 1 (@0x693D6F).
                        return r == 2 ? 2 : 1;
                    }
                    // / S15: a price too dear (v108, @0x694580) returns 0 with no
                    // child; the dearest price 0x6937D0 tracks is never read. Its
                    // GainMoney then destroys it and walks on down its row to 15 (s12:
                    // g2's counter 1, funds -545). The recode planted a GainMoney
                    // under 6 here (" "; 0x6937D0 builds no
                    // type 1), which kept 6 under its GainMoney.
                    if (r < 0) return 0;
                    // Nothing to price: Expand {+8 = 4} (@0x6949BF, no descendant test).
                    // Adopted: +0x44 = 1 and 1 (@0x694A17), so the 6 waits on it and
                    // finishes with it; refused: 0 (@0x694A00).
                    if (run_child(t, 14, 4, 0, false) != 1) return 0;
                    t.planned = true;
                    return 1;
                }
                case 12: {   // Rob Business 0x691F10: members / 2 picks without
                    // replacement off the 0x6911E0 candidates (rng 0x6A), each a
                    // Raid of crew tier + 2. Retail divides by zero once its list
                    // runs out before the picks do; the recode stops.
                    if (!plan_orders) return 0;
                    std::vector<const Cell*> pool = ai_rob_candidates(g);
                    if (pool.empty()) return 0;
                    const int picks = members_of[g & 3] / 2;
                    for (int k = 0; k < picks && !pool.empty() && u < units.size(); ++k) {
                        const std::size_t at = rng_->next_u32() % pool.size();
                        const Cell* x = pool[at];
                        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(at));
                        Order o;
                        o.kind = OrderKind::Raid;
                        o.flags = kOrderAutoIssued;
                        o.crew = 2;   // 0x528FB0 tier + 2; tier is not modelled
                        o.dest_col = x->fine_col;
                        o.dest_row = x->fine_row;
                        ai_note(g, g, 12, o);
                        plan_for(u, o);
                        if (planned_per_unit[u] >= 4) ++u;
                    }
                    t.planned = true;
                    return 2;
                }
                case 19: {   // Dump Assets 0x691DD0
                    // W1 (.2): the row 0x7BAF28[4 * +0x4B6 + i] (the .data words
                    // read: personalities 0 / 1 {21, 20, 5, 13}, 2 / 3 {5, 21, 13, 20}); a type
                    // already active is skipped (+0xC + t); each child is created and run once:
                    // 1 adopts it, 2 and 0 delete it, and a 1 or a 2 counts. Counted, or with
                    // children (+0x45), +0x44 = 1 and 1; else 0. 20 and 5 are stubs (return 0).
                    static const std::array<std::array<std::uint8_t, 4>, 4> kDumpRows = {{
                        {{21, 20, 5, 13}}, {{21, 20, 5, 13}}, {{5, 21, 13, 20}}, {{5, 21, 13, 20}},
                    }};
                    bool counted = false;
                    for (const std::uint8_t k : kDumpRows[gangs_[g].profile[2] & 3]) {
                        if (strat.active[k]) continue;
                        auto c = strat.make(k);
                        const int r = strat.execute(*c, handler);
                        if (r != 0) counted = true;
                        if (r == 1)
                            strat.adopt(t, std::move(c));
                        else
                            strat.destroy(std::move(c));
                    }
                    if (!counted && t.children.empty()) return 0;
                    t.planned = true;
                    return 1;
                }
                case 13: {   // Sell Business 0x6918C0 (0 or 2): the staged sweep
                    return dump_assets() ? 2 : 0;
                }
                case 21: {   // Sell Empty Land 0x691C20 (W1)
                    if (!ai_sell_empty_land(g)) return 0;
                    t.planned = true;   // @0x691D7F: +0x44 = 1, then 2
                    return 2;
                }
                case 45: {   // Buy Weapons 0x4B76B0
                    // S22: the GainMoney child only when the budget could not arm every
                    // unarmed man (L129 -> L136-L148), for the whole unarmed sum (L141).
                    const long long short_by = ai_buy_weapons(g);
                    if (short_by <= 0) return 0;
                    run_child(t, 1, static_cast<int>(short_by), 0, false);
                    if (t.children.empty()) return 0;
                    t.planned = true;
                    return 1;
                }
                case 46: {   // Buy Vehicles 0x4B79B0
                    if (!gangs_[g].need_vehicles) return 0;
                    const long long cheap = armory_price(3);
                    if (gangs_[g].cash - kAiPurchaseFloor < cheap ||
                        gangs_[g].ledger.ai_budget < cheap) {
                        run_child(t, 1, 5000, 0, false);
                        if (t.children.empty()) return 0;
                        t.planned = true;
                        return 1;
                    }
                    ai_buy_vehicles(g);
                    return 2;
                }
                case 23: {   // Make them Weak 0x73A130
                    t.force = true;
                    t.planned = false;
                    std::array<bool, 4> covered{};
                    for (const auto& c : t.children)
                        if (c->type == 26 && c->p8 >= 0 && c->p8 < 4)
                            covered[static_cast<std::size_t>(c->p8)] = true;
                    int k = 0;
                    for (;;) {
                        int best = -1;
                        // 0x73A130 has no self test, so a gang whose
                        // authored self byte reads Cease-fire (Scene1 g1, g2) plants
                        // 26 on itself every week: retail's week-1 census holds
                        // 26 x 1, 56, 57, 58, 59, 60 and 29 x 3 for g1 and g2 and
                        // none for g3 (self byte 1). Its intel on itself is never
                        // rebuilt (0x6D6070 skips the self slot), so the only
                        // orders are the 29 scouts, kind 12, seeded at its own HQ:
                        // this is how a gang comes to know the city.
                        for (std::size_t i = 0; i < gangs_.size() && i < 4; ++i) {
                            if (!gangs_[i].active || covered[i] ||
                                gangs_[g].stance[i] < kStanceCeaseFire)
                                continue;
                            if (best < 0 ||
                                gangs_[g].perceived_power[i] >
                                    gangs_[g].perceived_power[static_cast<std::size_t>(best)])
                                best = static_cast<int>(i);
                        }
                        if (best < 0) break;
                        covered[static_cast<std::size_t>(best)] = true;
                        if (run_child(t, 26, best, 4 * k, false) != 0) t.planned = true;
                        ++k;
                    }
                    return t.planned || !t.children.empty() ? 1 : 0;
                }
                case 26: {   // Attack Enemy 0x73A3D0
                    const std::size_t tg = static_cast<std::size_t>(t.p8 & 3);
                    if (gangs_[g].stance[tg] < kStanceCeaseFire || !gangs_[tg].active) {
                        for (auto& c : t.children) strat.destroy(std::move(c));
                        t.children.clear();
                        t.planned = true;
                        t.force = false;
                        return 2;
                    }
                    t.force = true;
                    const int income = intel_[g & 3][tg].income_task;
                    for (const int k : {60, income, 58, 59}) {
                        const auto kk = static_cast<std::uint8_t>(k);
                        if (t.has_descendant(kk)) continue;
                        run_child(t, kk, t.p8, 0, false);
                    }
                    return t.children.empty() ? 0 : 1;
                }
                case 60: {   // Attack GL 0x740100
                    const std::size_t tg = static_cast<std::size_t>(t.p8 & 3);
                    if (!gangs_[tg].active) return 2;
                    if (!plan_orders) return 0;
                    return ai_attack_gl(g, tg, attack) ? 2 : 0;
                }
                case 54:     // Attack Robbery 0x73C200: kinds 8 / 10, reduced
                    return 0;
                case 55:     // Attack IBusiness 0x73C3B0
                case 57: {   // Attack Legal 0x73DEE0
                    const std::size_t tg = static_cast<std::size_t>(t.p8 & 3);
                    const RivalIntel& in = intel_[g & 3][tg];
                    const auto& list = t.type == 55 ? in.illegal : in.legal;
                    // An empty list only skips the waves (0x73C3B0 L85-89 goes to
                    // LABEL_235, the scout chain).
                    if (!list.empty() && plan_orders) {
                        ai_attack_income(g, tg, t.type, attack);
                        t.planned = true;
                    }
                    if (list.size() < 3 && !t.has_descendant(29) &&
                        run_child(t, 29, t.p8 | 0x40, 0, false) != 0)
                        t.planned = true;
                    // Tail @0x73D3B0: children ? 1 : (+0x44 ? 2 : 0). A planted 29
                    // returns 2, so 26 usually keeps no child and fails, and 23
                    // re-plants next week (23 x 21, 26 x 11, and the
                    // AILog's "Failed").
                    if (!t.children.empty()) {
                        t.planned = true;
                        return 1;
                    }
                    return t.planned ? 2 : 0;
                }
                case 56: {   // Attack Protection 0x73D500
                    const std::size_t tg = static_cast<std::size_t>(t.p8 & 3);
                    const RivalIntel& in = intel_[g & 3][tg];
                    if (plan_orders && ai_attack_protection(g, tg, attack)) t.planned = true;
                    // @0x73DD20: the scout chain when the known territory is under a
                    // third of the rival's own (+0x54C).
                    int known = 0;
                    for (const std::uint8_t b : in.blocks) known += b != 0;
                    if (known < grid_->claimed_blocks(static_cast<int>(tg)) / 3 &&
                        !t.has_descendant(29) && run_child(t, 29, t.p8 | 0x40, 0, false) != 0)
                        t.planned = true;
                    if (!t.children.empty()) {
                        t.planned = true;
                        return 1;
                    }
                    return t.planned ? 2 : 0;
                }
                case 58: {   // Raise Suspicion 0x73ED70
                    const std::size_t tg = static_cast<std::size_t>(t.p8 & 3);
                    if (!gangs_[tg].active) return 0;
                    run_child(t, 57, t.p8, 0, false);
                    const std::uint32_t acct = gangs_[tg].accountant_index1;
                    // Retail plants this order on itself too: 0x73ED70 has no self test
                    // (L72-L82 take the accountant of the gang of task+8), and the
                    // census holds kind 26 x 1 for g1 and g2 each week,
                    // yet its accountant stands through week 12 (run 2 rosters). The
                    // order used to be left out here because the recode's Kill landed;
                    // it ends at the door now (execute_kill), so it is
                    // planted as retail plants it.
                    if (ai_specialist_live(acct) && plan_orders && u < units.size()) {
                        const Entity& a = entities_.all()[acct - 1];
                        Order o;
                        o.kind = OrderKind::KillPerson;
                        o.flags = kOrderAutoIssued;
                        o.target_id = a.id;
                        o.target_index1 = acct;
                        ai_note(g, tg, 58, o);
                        plan_for(u, o);
                        if (planned_per_unit[u] >= 4) ++u;
                        t.planned = true;
                    }
                    if (!t.children.empty()) return 1;
                    return t.planned ? 2 : 0;
                }
                case 59: {   // Stop Them Winning 0x73F0F0
                    const std::size_t tg = static_cast<std::size_t>(t.p8 & 3);
                    const RivalIntel& in = intel_[g & 3][tg];
                    const std::uint32_t boss = designated_boss_index1(tg);
                    const bool alive = gangs_[tg].active && boss > 0 &&
                                       boss <= entities_.all().size() &&
                                       entities_.all()[boss - 1].alive;
                    if (alive && plan_orders && ai_stop_winning(g, tg, attack)) t.planned = true;
                    // @0x73FFA1: the scout chain while the rival holds more than is
                    // known of it: legal sites (+0x1E8), illegal sites (+0x208) or
                    // blocks (+0x54C).
                    if (!t.has_descendant(29)) {
                        std::size_t legal = 0, illegal = 0;
                        for (const Cell& x : grid_->cells()) {
                            if (x.master_col != 0xFFFF || x.master_row != 0xFFFF) continue;
                            if (x.premises && x.premises->owner_gang == static_cast<int>(tg))
                                ++illegal;
                            else if ((x.type == 3 || x.type == 9) &&
                                     x.runner_gang == static_cast<int>(tg))
                                ++legal;
                        }
                        int known = 0;
                        for (const std::uint8_t b : in.blocks) known += b != 0;
                        if ((legal > in.legal.size() || illegal > in.illegal.size() ||
                             grid_->claimed_blocks(static_cast<int>(tg)) > known) &&
                            run_child(t, 29, t.p8 | 0x40, 0, false) != 0)
                            t.planned = true;
                    }
                    // @0x740069: children ? 1 : (+0x44 ? 2 : 0).
                    if (!t.children.empty()) {
                        t.planned = true;
                        return 1;
                    }
                    return t.planned ? 2 : 0;
                }
                case 29: {   // Obtain Info 0x6761B0. Bit 7 (buy intel) is
                    // planted only by the dead task 28.
                    if ((t.p8 & 0x80) != 0 || !plan_orders) return 0;
                    const int n = ai_plan_scouts(g, t.p8 & 0xF, units, u, planned,
                                                 planned_per_unit);
                    if (n == 0) return 0;
                    t.planned = true;
                    return 2;
                }
                default:     // 4, 9, 10, 11: no case; 5, 20, 33, 35, 42, 44: stubs
                    return 0;
            }
        };
        strat.execute(*strat.root, handler);
        handler = nullptr;
        handler_body = nullptr;

        if (!plan_orders) continue;

        // ---- the team binding, one 0x4917D0 week per team --------
        plan_tags.resize(planned.size());
        // W1: 0x6D4690's free pool (L228) and its picks skip +0x84 0x40000 (ai_staff_pay).
        if (g < 4 && !ai_week_hot_[g].empty())
            field_units.erase(std::remove_if(field_units.begin(), field_units.end(),
                                             [&](std::size_t i) {
                                                 return std::find(ai_week_hot_[g].begin(),
                                                                  ai_week_hot_[g].end(),
                                                                  i) != ai_week_hot_[g].end();
                                             }),
                              field_units.end());
        bool recruit_flag = false;
        std::vector<AiTeamWeek> teams =
            ai_bind_week(g, field_units, planned, plan_tags, &recruit_flag);
        if (recruit_flag)   // S23: step 7, L484-L668 (+0x148 read at L235)
            ai_recruit_wave(g, field_units.size(), quota_men, teams);
        muster_ai_teams(g, std::move(teams));
    }

    // Hostility-window fold + age (WeeklyAIThink step 4 — runs for
    // every live AI gang AFTER the planner, even when the planning body
    // above bailed early; "all gangs, dead-boss path skips
    // only the planner").
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g) {
        // S23: an eliminated gang's list is emptied too (0x6CFB30 L401-L427, the +0x4CD arm).
        if (!gangs_[g].active) recruit_lists_[g].clear();
        if (gangs_[g].human || !gangs_[g].active) continue;
        ai_fold_hostility_window(g);
        // S23: 0x6D6070 L89-L107, after 0x6D7080 and the weekly turn 0x6D4690: every man
        // left on +0x27C leaves it (a free one goes back to faction 15 and the city's
        // list), so an accepted man waits one turn at most.
        // S26: the free ones (+0x74 null) are appended to the reserve city+0x124 (0x40829C).
        for (const std::uint32_t i1 : recruit_lists_[g])
            if (i1 > 0 && i1 <= entities_.all().size() && entities_.all()[i1 - 1].gang < 0 &&
                entities_.all()[i1 - 1].alive)
                reserve_list_.push_back(i1);
        recruit_lists_[g].clear();
    }
}

// ---- the team binding and one 0x4917D0 week per team ---------------
// 0x6D4690. The week's orders are grouped
// by the creating task's serial (0x6D4290), the groups sorted by their start
// (0x4027D4 -> 0x6DA340 under the 0x6E9D80 list sort), sized (0x6D5BA0, the
// wanted crew clamped to 10, L189-L190), and the gang's free men bound to them
// (L249-L438: ai_assign_men). Each group with men is one team: its orders,
// sorted by 0x6DA270 (the kind's Crime.xtx AI priority, then the 0x60ACF0
// distance of the 0x5674D0 location from the HQ), are offered one at a time to
// 0x4917D0 on the team's list (L769-L864), with retail's reactions:
//   -1 / -2 on kinds 7, 12, 15, 18, 19: 0x492E80, then once more, which in the
//     AI's path cannot change the answer (the trim misses the team's copy);
//   >= 0 kept; otherwise the order leaves the list, and
//   -6 sets the weapons flag (gang+0x340 += 5 after the loop, L648-L649),
//   -1 / -2 set the recruit flag;
//   -3 / -2 with fewer than 4 team cars: a car off the garage and the order
//     goes to the back of the list (L815-L833), or need-vehicles when empty;
//   else -6: the team's bomb allowance +0x198 + 1 and to the back (L835-L840).
//     0x4917D0 counts ++team+0x19C per Bomb on the list against +0x198, so a
//     Bomb is never dropped for want of a bomb: with k Bombs in the group the
//     re-offers end after at most k (the allowance only grows);
//   else the kind's bit in gang+0x828 (L843).
// A group no man was bound to has its orders deleted and sets the recruit flag
// (L714-L768). Reductions: a team with no order kept is dropped (0x48FF60 /
// 0x6D87A0, not read); the team's position is its lieutenant's cell (+0x250);
// CHOICE: the list sorts take pivot 0 (the AI's sorts do not draw the LCG in the
// recode, as ai_schedule_week did not); the man an order goes to is the bin
// grid row 0x4917D0 placed it on (rows are the team's men in binding order,
// the lieutenant first; a whole-week order takes the men past the grid), as the
// dispatch 0x6DBFE0 (not read in full) hands the grid out.

// S14: 0x6D7080's lieutenant quota (L436-L466), as 0x6D6070 orders it. 0x6D6DA0 runs
// first and releases every lieutenant on +0xFC and +0x11C into the pool +0x13C (vt+0x158
// 0x48D8F0 sends his men there, then a new 0xCC hood record of him), so the quota pass
// finds the team count +0x128 at 0. While it is under clamp(15 * (2 * pool +0x148) / 100,
// 1, 3) the pass takes the pool's first best by 0x6D55E0(0) (no criteria bits: Intelligence
// alone), makes him a fresh 0x284 team (0x48C950 / 0x499F80) and adds the team to +0x11C
// (0x68BE60). He leaves the pool, so 0x6D4690's free count (L213-L229) is the pool less
// the quota. The recode's pool is `pool` (ai_field_units after the weekly recall), and a
// quota man is a tag-28 lieutenant with no order and no team of the week's binding.
// Reductions: with the pool empty, retail falls back to roster +0xFC and then to a
// type-29 straight off the recruit list +0x27C (L468-L530), which the recode does not
// keep; the pass stops. The recruit wave that offers its Recruiting orders to the +0x11C
// teams (0x6D4690 step 7) is not ported, so a quota team holds no order for the week.
std::vector<std::size_t> World::ai_quota_lieutenants(std::size_t g, std::vector<std::size_t>& pool) {
    std::vector<std::size_t> made;
    int quota = 15 * (2 * static_cast<int>(pool.size())) / 100;
    if (quota < 1) quota = 1;
    if (quota > 3) quota = 3;
    auto& all = entities_.all_mutable();
    while (static_cast<int>(made.size()) < quota && !pool.empty()) {
        std::vector<AiPoolMan> men;
        for (const std::size_t i : pool) {
            AiPoolMan m;
            m.entity = i;
            m.intelligence = all[i].intelligence;
            m.skills = all[i].hood_skills();
            men.push_back(m);
        }
        const std::size_t k = ai_pick_man(men, 0, false);   // 0x6D55E0(0)
        if (k == SIZE_MAX) break;
        Entity& e = all[pool[k]];
        e.raw_tag = 28;   // a 0x284 team record
        // (.1): 0x499F80 writes class byte 31 (L31); the base copy
        // 0x409016 and 0x48C950 / 0x49B470 never call 0x460870: wage and demand kept.
        e.type_index = 31;
        e.team_name = default_team_name(e);   // UI-TEAMNAME: 0x499F80
        e.crew_leader_index1 = 0;
        made.push_back(pool[k]);
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(k));
    }
    sim_log("ai quota: g%zu %zu lieutenants of %zu in the pool", g, made.size(), pool.size() + made.size());
    return made;
}

// (FLAG-100): Assets' business pass 0x4B5AF0 (thunk 0x405CB8, 0x4B3C50 L141, after
// the staff pay, on every path). Two walks of the command:
//  - the legal list +0x1DC (+476): v7 = vt+0x154 (0x626D90: the int16 +0x56, the money
//    tick's last profit). v7 >= 0: with 0x100 set, an occupier other than the command skips
//    the cell, else an ORDER 2 (0x6751F0(2), the dest = the cell's +4 / +5) is listed; with
//    0x100 clear, vt+0x124 (0x627F70: flags |= 0x100) opens it and the ORDER 2 is listed.
//    v7 < 0 with 0x100 set: vt+0x120 (0x627F10) closes it: flags &= ~0x100 and a class-28
//    occupier goes back to his command (his +0x150 bit 0 cleared, vt+0xAC(his +0x74)).
//  - the premises list +0x1FC (+508), skipping kind 10 (the Office, +0x54): the same arms
//    with the take 0x6EC840 (thunk 0x4011D6) and the premises pair 0x6ED9B0 / 0x6ED950.
//    0x6EC840 = IG(block band, the kind's profit group) * 0x4FB880(kind) * (+0xB5 + +0xAF) /
//    6300 for a class-28 occupier, 0 without one or when the legal record [kind] +100 (NP)
//    is 0 (its +0x138 add is dead and not ported).
// Reductions: the legal list is the type-3/9 masters the gang runs (Consolidate's), the
// premises list the gang's premises, both in grid order; the recode's stationed runner is
// the class-28 occupier and a cell without one is hosted by the command (class 30).
// Returns the ORDER 2 sites (col | row << 16).
std::vector<std::uint32_t> World::ai_business_pass(std::size_t g) {
    std::vector<std::uint32_t> run;
    if (!grid_ || g >= gangs_.size()) return run;
    const int gi = static_cast<int>(g);
    const auto runner_live = [&](const Cell& c) {
        if (c.runner_entity == 0 || c.runner_entity > entities_.size()) return false;
        const Entity& r = entities_.all()[c.runner_entity - 1];
        return r.alive && r.gang == gi;
    };
    const auto close = [&](Cell& c) {   // 0x627F10 / 0x6ED950
        c.order_flags = static_cast<std::uint16_t>(c.order_flags & ~0x100u);
        if (runner_live(c)) {
            sim_log("assets: g%zu closes (%u,%u), its manager back to the command", g,
                    c.fine_col, c.fine_row);
            c.runner_entity = 0;
        }
    };
    const auto step = [&](Cell& c, bool take_ok) {
        const bool open = (c.order_flags & 0x100) != 0;
        if (take_ok) {
            if (open && runner_live(c)) return;   // a class-28 occupier keeps it
            if (!open)   // 0x627F70 / 0x6ED9B0
                c.order_flags = static_cast<std::uint16_t>(c.order_flags | 0x100);
            run.push_back(static_cast<std::uint32_t>(c.fine_col) |
                          (static_cast<std::uint32_t>(c.fine_row) << 16));
        } else if (open) {
            close(c);
        }
    };
    for (Cell& c : grid_->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 && c.type != 9) continue;
        if (c.runner_gang != gi || c.premises) continue;
        step(c, static_cast<std::int16_t>(c.biz_profit) >= 0);
    }
    for (Cell& c : grid_->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!c.premises || c.premises->ill_type > 14 || c.premises->owner_gang != gi) continue;
        if (c.premises->ill_type == 10) continue;
        step(c, ai_front_take(c) >= 0);
    }
    return run;
}

// 0x6EC840 as a pure estimator: the take of a premises cell for its class-28
// occupier, 0 without one or when the legal record [kind] (the retail quirk: indexed by the
// illegal kind) has NP 0.
int World::ai_front_take(const Cell& c) const {
    if (!c.premises || !econ_state_) return 0;
    const int k = c.premises->ill_type;
    if (k < 0 || static_cast<std::size_t>(k) >= econ_state_->illegal_records.size() ||
        static_cast<std::size_t>(k) >= econ_state_->records.size())
        return 0;
    if (econ_state_->records[static_cast<std::size_t>(k)].number_present == 0) return 0;
    if (c.runner_entity == 0 || c.runner_entity > entities_.size()) return 0;
    const Entity& r = entities_.all()[c.runner_entity - 1];
    if (!r.alive) return 0;
    const data::IllegalRecord& rec = econ_state_->illegal_records[static_cast<std::size_t>(k)];
    const auto& igt = econ_state_->income_groups;   // the IG lookup (Economy::table_at)
    const int band = Economy::band_of(c.land_value);
    long long ig = 0;
    if (band < static_cast<int>(igt.size()) && rec.profit_group >= 0 &&
        static_cast<std::size_t>(rec.profit_group) < igt[static_cast<std::size_t>(band)].size())
        ig = igt[static_cast<std::size_t>(band)][static_cast<std::size_t>(rec.profit_group)];
    const long long pr = econ_state_->illegal_pr(k);
    return static_cast<int>(ig * pr * (static_cast<int>(r.organisation) + r.business) / 6300);
}

// C19 follow-up 1 (.6): Assets' staff pay 0x4B4D40 (thunk 0x406311, called from
// 0x4B3C50 L129 after child 18 on every path), the one AI writer that sets a man's wage +0x7E
// to his demand +0x9A (0x40355D = 0x4633B0, `this[63] = a2`). Each list person in its order:
// diff = demand - wage; if diff < the budget +0x518, the budget pays diff and the wage becomes
// the demand (a wage over the demand falls to it and the budget gains the difference). Order:
// the lawyer +0x48C, the accountant +0x488 (a held one, +0x84 & 0x80, is released instead,
// 0x40819D = 0x6D87A0), the pool +0x13C, the posted managers +0x1BC, each lieutenant on +0xFC
// followed by the men under him (+0x1C0, then each one's +0x114), +0x11C (walked with +0xFC,
// as weekly_reset_order). C19 (G3-LEAD-CAPTURE): retail's g3 box holders read wage == demand
// at every counter (16267: 174 / 174 at counter 1, 224 / 224 at counter 3), so the box's
// underpaid cut (0x48E140 L262-L290) never fires; the recode raised the demand at the reset
// and kept the wage, and from week 2 every remit cut about 7/8.
// W1 (.3):
// - The heat flag: every man the pool and lieutenant walks pay (not the specialists, not the
//   +0x1BC managers) whose +0x7C (Entity::suspicion, i16) is over 5 * (4 * +0x4BA + 32) takes
//   +0x84 0x40000. Its readers are the binding of the same plan: 0x6D4690's free pool (L228),
//   the draft 0x6D55E0 and the promotion 0x6D5870; its clears are the ctor 0x460120 and the
//   weekly reset 0x460300 (@0x460338), which runs ahead of the next think. So it lives one plan:
//   ai_week_hot_ holds it (no saved state) and ai_bind_week's pool skips it.
// - The +0x15C tail (L744-L792): a parked man whose vt+0x10C reads under 32 goes through
//   0x6D8360 (thunk 0x4061EA), and the walk starts again from the head. vt+0x10C of the 0xCC
//   hood (vt 0x781878, the record 0x48E140 parks) and of the 0x284 lieutenant (vt 0x77E848) is
//   0x6F95C0, (+0x80 / 4 + the ten skills) / 11 (person_stat_mean). 0x6D8360's +0x15C arm:
//   0x6D40A0(-10) while he is still listed (gang_lists_loyalty_add), the unlink, his vt+8
//   (0x6F98F0: the crew links +0xBC / +0xC0, then 0x4633C0: goals, order, +0x74 gang, cleared),
//   +0x24 := dead (0x10000000), and each man on the pool +0x13C takes 0x5A2BB0(g, 16), fear
//   toward his gang (person_add_fear). No crime, no telegram, no corpse.
// - Not ported: the +0x1BC arm's business management (L242-L312: +0x150 bit 1 set, then the
//   ratio 100 * +0x13C / +0x138, the week's skim over the week's take (0x4C3AA0), picks by the
//   band release 0x6D87A0, the command's take-over vt+0xAC(command) or 0x6D8360). No writer of
//   person +0x150 bit 1 is in the image (.3 lists the scans), so it never runs in a
//   game the recode plays.
void World::ai_staff_pay(std::size_t g) {
    if (g >= gangs_.size() || g > 3) return;
    auto& all = entities_.all_mutable();
    std::int64_t& budget = gangs_[g].ledger.ai_budget;
    const auto raise = [&](Entity& e) {
        const int demand = static_cast<std::int16_t>(e.wage_demand);
        const int diff = demand - static_cast<int>(e.wage);
        if (diff < budget) {
            budget -= diff;
            e.wage = static_cast<std::uint16_t>(demand);
        }
    };
    const auto member = [&](std::size_t i) {
        const Entity& e = all[i];
        return e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(g) &&
               ((e.raw_tag >= 26 && e.raw_tag <= 30) || e.source_section == 0xFF);
    };
    GangDef& gd = gangs_[g];
    for (std::uint32_t* slot : {&gd.attorney_index1, &gd.accountant_index1}) {
        const std::uint32_t i1 = *slot;
        if (i1 == 0 || i1 > all.size() || !member(i1 - 1)) continue;
        Entity& s = all[i1 - 1];
        if (s.arrested || s.custody) {
            release_gang_member(i1 - 1);
            *slot = 0;
        } else {
            raise(s);
        }
    }
    const std::vector<char> posted = posted_managers(grid_ ? &*grid_ : nullptr, all.size());
    const auto specialist = [&](std::size_t i) {
        return i + 1 == gd.accountant_index1 || i + 1 == gd.attorney_index1;
    };
    const auto is_head = [&](const Entity& e) { return e.raw_tag == 28; };
    std::vector<char> paid(all.size(), 0);
    const int heat_bar = 5 * (4 * static_cast<int>(gd.profile[6]) + 32);   // v134
    const auto pay = [&](std::size_t i) {
        if (paid[i] || !member(i) || specialist(i) || all[i].parked) return;
        paid[i] = 1;
        raise(all[i]);
        if (!posted[i] && all[i].suspicion > heat_bar) ai_week_hot_[g].push_back(i);   // 0x40000
    };
    const auto in_pool = [&](std::size_t i) {
        return member(i) && !is_head(all[i]) && !posted[i] && all[i].crew_leader_index1 == 0 &&
               !specialist(i) && !all[i].parked;
    };
    for (std::size_t i = 0; i < all.size(); ++i)   // the pool +0x13C
        if (in_pool(i)) pay(i);
    for (std::size_t i = 0; i < all.size(); ++i)   // +0x1BC
        if (posted[i]) pay(i);
    const auto walk_head = [&](const auto& self, std::size_t h, int depth) -> void {
        pay(h);
        if (depth >= 8) return;
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (i == h || paid[i] || posted[i] || all[i].crew_leader_index1 != h + 1) continue;
            if (is_head(all[i])) self(self, i, depth + 1);
            else pay(i);
        }
    };
    for (std::size_t i = 0; i < all.size(); ++i) {   // +0xFC / +0x11C
        const Entity& e = all[i];
        if (!member(i) || !is_head(e) || posted[i] || paid[i]) continue;
        if (e.source_section == 15) continue;   // on no gang list
        if (e.crew_leader_index1 == 0 || e.crew_leader_index1 == i + 1) walk_head(walk_head, i, 0);
    }
    // The +0x15C tail: 0x6D8360 on each parked man under 32.
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (!e.parked || e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g))
            continue;
        if (person_stat_mean(e) >= 32) continue;
        gang_lists_loyalty_add(all, static_cast<int>(g), -10);   // 0x6D40A0(-10)
        e.parked = false;
        orders_.clear(i);
        const auto i1 = static_cast<std::uint32_t>(i + 1);
        for (Entity& m : all)
            if (m.crew_leader_index1 == i1) {
                m.crew_leader_index1 = 0;
                m.head_index1 = 0;   // ROSTER-LINKS: both links
            }
        e.crew_leader_index1 = 0;
        e.head_index1 = 0;
        e.gang = -1;
        e.wage = 0;
        e.alive = false;
        for (std::size_t k = 0; k < all.size(); ++k)
            if (in_pool(k)) person_add_fear(all[k], static_cast<int>(g), 16);
        sim_log("staff pay: g%zu wk %u executes parked #%zu (mean %d)", g, week_, i,
                person_stat_mean(e));
    }
}

// W1 (.2): task 21 Sell Empty Land 0x691C20 (planted only by 19 Dump Assets).
// - The scan: x = 0 .. 5 * blocks wide (outer), y = 0 .. 5 * blocks high (inner), the cell
//   0x664D50(x, y) of type 1 (vt+0x20) whose vt+0xDC and vt+0x58(g) are true goes on a list
//   (0x697A80). On a Lot (vt 0x77F710) vt+0xDC = 0x527520 is +0x28 bit 4, which the Lot's
//   vt+0xD8 = 0x5274F0 forces to 1 on every write (type 1 ignores the argument), and every
//   occupier change 0x525710 writes it (L581 / L680): an owned Lot reads 1. vt+0x58 =
//   0x61FBE0: an occupier of class 28..31 whose +0x84 & 0x1F is g (the recode's
//   runner_gang).
// - The pick (@0x691D2B-@0x691D50): the first entry, replaced by each later one that
//   0x691B80 ranks above it: 0x691B80 compares the two cells' block +0x68 (land value), so
//   the first Lot of the lowest land value in scan order.
// - The sale (@0x691D69): 0x6D8E60(gang, lot), its result ignored; then +0x44 = 1 and 2.
//   0x6D8E60 needs vt+0x58(g) and, for type 1, the occupier vt+0xA8 to be the command itself
//   (a class-30 host: no posted man, runner_entity 0), else it sells nothing. It adds the
//   Lot's vt+0xE8 to the wealth +0x514 and the sales lane +0x4F8. The Lot's vt+0xE8 is
//   0x527890: vt+0xAC(0), the 0x525710 null arm (the host's claim -1, the known bits
//   (vt+0x9C 0x527910), vt+0xBC(4) = 0x526880 the +0x34 timer, the racket cleared:
//   vacate_cell), then vt+0xE0(15) = 0x527530, 6 * ELC[land value >> 4] / 5.
// - No Lot: 0 (the list's empty head reads dword_7BAF9C, a .bss word that stays 0).
bool World::ai_sell_empty_land(std::size_t g) {
    if (!grid_ || g >= gangs_.size() || g > 3) return false;
    const int W = static_cast<int>(grid_->width()) * 5;
    const int H = static_cast<int>(grid_->height()) * 5;
    Cell* pick = nullptr;
    for (int x = 0; x < W; ++x)
        for (int y = 0; y < H; ++y) {
            Cell* c = grid_->at_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c || c->type != 1 || c->runner_gang != static_cast<int>(g)) continue;
            if (!pick || c->land_value < pick->land_value) pick = c;
        }
    if (!pick) return false;
    if (pick->runner_entity != 0) {   // a posted man hosts it: 0x6D8E60 case 1 returns 0
        sim_log("sell land: g%zu wk %u (%u,%u) hosted by a man, not sold", g, week_,
                pick->fine_col, pick->fine_row);
        return true;
    }
    vacate_cell(*grid_, *pick);
    const std::int64_t price = economy_ ? economy_->quote_empty_land(pick->land_value) : 0;
    gangs_[g].cash += price;
    gangs_[g].ledger.sales_income += price;
    sim_log("sell land: g%zu wk %u (%u,%u) lv %u for %lld", g, week_, pick->fine_col,
            pick->fine_row, static_cast<unsigned>(pick->land_value), static_cast<long long>(price));
    return true;
}

// W1 (.1): Assets' keeper pass 0x4B4500 (thunk 0x4089FE, 0x4B3C50 @0x4B3DCA).
// - For each block of the gang's turf (+0x54C, 0x411D30), rows outer and columns inner, the
//   inner 3x3 (block +0x18: cells 6, 7, 8 / 11 .. / 16 ..): a cell of type 1..11 (vt+0x20;
//   types 3 / 9 also need vt+0x11C == 0, and the business 0x626DB0 returns 0) that is its own
//   master (0x5C4610), whose occupier (vt+0xA8) is a class-15 keeper and whose racket owner
//   (vt+0xB0) is this gang. A keeper whose 0x5A4400(g) ((hostility - fear + 256) >> 1, as a
//   byte) is at most 3 * +0x4B4 + 140 takes vt+0xA4(g, 0) (0x527980, the +0x40 nibble; lane
//   Y3, Cell::gang_nibbles); over it, the count +1 and the cell's bit (0x411E80 on a
//   200 x 160 bitmap).
// - With a count, by +0x4BA: 0 -> 0x6753B0(bitmap, kind 19, out): Intimidate tours over those
//   cells (ai_extort_tour, as task 15's batch, ten at most); 1 -> Torch (28) and 2 -> Bomb (25)
//   orders (V3, ASSETS-B; @0x4B479F / @0x4B4826): while the bitmap holds a bit (0x4125C0), a
//   new order of the kind (0x6751F0), its +0x18 point a random bit (0x414140: rand(0x137) %
//   the bit count, the k-th set bit with x outer 0..199 and y inner 0..159), the +-5 cell
//   square round it cleared (0x413090), the point walked off any gang's premises (0x60DCC0,
//   ecx = the order's +0x18) and the order appended to the plan (0x4B9D60; band 2 inlines the
//   same append). Each bit cleared ends the loop.
// - Returns the count (eax = var_30 @0x4B4769).
int World::ai_keeper_tolerance(std::size_t g, AiPlanCtx* c) {
    if (!grid_ || g >= gangs_.size() || g > 3) return 0;
    const GangDef& gd = gangs_[g];
    const int bar = 3 * static_cast<int>(gd.profile[0]) + 140;   // v34
    OrderArea marks;
    marks.resize(static_cast<std::uint16_t>(grid_->width() * 5),
                 static_cast<std::uint16_t>(grid_->height() * 5));
    // The 200 x 160 cell bitmap (0x406F00(200, 160)), as 0x414140 / 0x413090 read it.
    constexpr int kBw = 200, kBh = 160;
    std::vector<std::uint8_t> bits(static_cast<std::size_t>(kBw) * kBh, 0);
    int count = 0;
    for (std::uint32_t br = 0; br < grid_->height(); ++br)
        for (std::uint32_t bc = 0; bc < grid_->width(); ++bc) {
            const auto* claims = grid_->block_claims(bc, br);
            if (!claims || (*claims)[g] == 0) continue;
            for (std::uint32_t r = 1; r <= 3; ++r)
                for (std::uint32_t k = 1; k <= 3; ++k) {
                    Cell* m = grid_->at_mutable(bc * 5 + k, br * 5 + r);
                    if (!m || m->type < 1 || m->type > 11) continue;
                    if (m->master_col != 0xFFFF || m->master_row != 0xFFFF) continue;
                    if (!keeper_is_class15(*m) || m->racket_gang != static_cast<int>(g)) continue;
                    const int res = ((static_cast<int>(m->occ_hostility[g]) -
                                      static_cast<int>(m->occ_fear[g]) + 256) >> 1) & 0xFF;
                    if (res <= bar) {   // Y3: vt+0xA4(g, 0) (0x4B4500 L124)
                        set_gang_nibble(*m, static_cast<int>(g), 0);
                        continue;
                    }
                    ++count;
                    marks.set(static_cast<int>(m->fine_col), static_cast<int>(m->fine_row));
                    if (m->fine_col < kBw && m->fine_row < kBh)
                        bits[static_cast<std::size_t>(m->fine_row) * kBw + m->fine_col] = 1;
                }
        }
    const int band = static_cast<int>(gd.profile[6]);
    if (count > 0 && c && (band == 1 || band == 2)) {
        // V3 (ASSETS-B): 0x4B4500's bands 1 / 2, @0x4B479F / @0x4B4826.
        const OrderKind kind = band == 1 ? OrderKind::TorchBusiness : OrderKind::BombBusiness;
        int planted = 0, orders = 0;
        for (;;) {
            int set = 0;   // 0x4125C0 / 0x414140's count
            for (const std::uint8_t b : bits) set += b;
            if (set <= 0) break;
            int skip = static_cast<int>(rng_->next_u32() % static_cast<std::uint32_t>(set));
            int px = -1, py = -1;   // 0x414140: x outer, y inner, the skip-th set bit
            for (int x = 0; x < kBw && px < 0; ++x)
                for (int y = 0; y < kBh; ++y) {
                    if (!bits[static_cast<std::size_t>(y) * kBw + x]) continue;
                    if (skip-- != 0) continue;
                    px = x;
                    py = y;
                    break;
                }
            if (px < 0) break;
            for (int x = px - 5; x <= px + 5; ++x)   // 0x413090(x - 5, y - 5, x + 5, y + 5)
                for (int y = py - 5; y <= py + 5; ++y)
                    if (x >= 0 && y >= 0 && x < kBw && y < kBh)
                        bits[static_cast<std::size_t>(y) * kBw + x] = 0;
            int col = px, row = py;
            ai_point_off_gang(col, row);   // 0x60DCC0 (thunk 0x402ABD) on the order's +0x18
            ++orders;
            if (c->u >= c->units.size()) continue;   // the bind has no man for it
            Order o;
            o.kind = kind;
            o.flags = kOrderAutoIssued;
            o.dest_col = static_cast<std::uint16_t>(col);
            o.dest_row = static_cast<std::uint16_t>(row);
            ai_attack_order(*c, o);   // 0x4B9D60 (thunk 0x402AE0)
            ++planted;
        }
        sim_log("keepers: g%zu wk %u over tolerance %d, band %d orders %d (planted %d)", g,
                week_, count, band, orders, planted);
    } else if (count > 0 && c && band == 0) {
        int planted = 0;
        for (int n = 0; n < 10; ++n) {
            const Order o =
                ai_extort_tour(marks, gd.hq_col, gd.hq_row, OrderKind::IntimidatePerson);
            if (o.area.count() == 0) break;
            if (!ai_attack_tour(*c, o)) break;
            ++planted;
        }
        sim_log("keepers: g%zu wk %u over tolerance %d, intimidate orders %d", g, week_, count,
                planted);
    } else if (count > 0) {
        sim_log("keepers: g%zu wk %u over tolerance %d (band %u)", g, week_, count,
                static_cast<unsigned>(gd.profile[6]));
    }
    return count;
}

// W1 (.1): Assets' bribe block, 0x4B3C50 L238-L316 (@0x4B3DD7-@0x4B42C6), run when
// 0x4B4500 counted a keeper. C19's priest 16281 (class 24, g1 hostility 178) was bribed by g1
// through this order (0x4D0060 -> 0x4DD6A0 at counter 9).
// - The turf: the gang's +0x54C spread to a 200 x 160 cell set (0x412BE0).
// - The list: the newspaper orgs on city+0x44 (each once), then every class-24 priest on the
//   city +0x4 list (0x434660), in list order.
// - Each: hostility toward g (0x5A2AB0) - 32 * +0x4BA over 160. Its spot: a class-35 org its
//   office +0xCC (radius 50), else the person's +0x70 (radius 25). The count of turf cells in
//   the square spot +- radius (0x413020, 0x412320, 0x4125C0); a positive count over the best
//   so far (the first best on a tie) takes the pick.
// - The pick's price vt+0x64(g): a priest's 0x469250 is Constants RELIGIOUS, 2000 + 2000 *
//   (u8)0x5A4400(g) / 255 (file indices 114 / 115). Under the budget +0x518
//   (budget > price): the budget pays it and an order of kind 0x11 (0x6751F0) takes +0x20 the
//   target, +0x18 the spot and +0x24 the price, appended to the plan (0x4B9D60). Else 2: the
//   caller runs GainMoney {price}.
// Reduction: the recode's newspaper orgs are no entities, so the order system's Bribe exec
// cannot walk to one. An org that wins the pick plants nothing (logged), so no priest is
// bribed in its place. Scene1's four orgs leave city+0x44 at the first rollover
// (ReporterPatrol::weekly).
int World::ai_assets_bribe(std::size_t g, AiPlanCtx* c, std::int64_t* price_out) {
    if (!grid_ || g >= gangs_.size() || g > 3) return 0;
    GangDef& gd = gangs_[g];
    const int band = static_cast<int>(gd.profile[6]);
    const int fw = static_cast<int>(grid_->width()) * 5;
    const int fh = static_cast<int>(grid_->height()) * 5;
    const auto turf_cells = [&](int x, int y, int r) {
        int n = 0;
        for (int xx = x - r; xx <= x + r; ++xx)
            for (int yy = y - r; yy <= y + r; ++yy) {
                if (xx < 0 || yy < 0 || xx >= 200 || yy >= 160 || xx >= fw || yy >= fh) continue;
                const auto* claims = grid_->block_claims(static_cast<std::uint32_t>(xx) / 5u,
                                                         static_cast<std::uint32_t>(yy) / 5u);
                if (claims && (*claims)[g] > 0) ++n;
            }
        return n;
    };
    int best = 0;
    int pick_org = -1;
    std::size_t pick_person = SIZE_MAX;
    int pick_x = 0, pick_y = 0;
    const auto consider = [&](int hostility, int x, int y, int r, int org, std::size_t person) {
        if (hostility - 32 * band <= 160) return;
        const int n = turf_cells(x, y, r);
        if (n <= 0) return;
        if ((pick_org >= 0 || pick_person != SIZE_MAX) && best >= n) return;
        best = n;
        pick_org = org;
        pick_person = person;
        pick_x = x;
        pick_y = y;
    };
    const auto& orgs = reporters_.orgs();
    for (std::size_t oi = 0; oi < newspaper_orgs_.size(); ++oi) {
        if (oi < orgs.size() && orgs[oi].gone) continue;
        const NewspaperOrg& n = newspaper_orgs_[oi];
        if (n.office_col < 0) continue;
        consider(n.hostility[g], n.office_col, n.office_row, 50, static_cast<int>(oi), SIZE_MAX);
    }
    const auto& all = entities_.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Building || e.raw_tag != 24 || !e.alive) continue;
        consider(e.attitude_hostility[g], e.anchor_col, e.anchor_row, 25, -1, i);
    }
    if (pick_org < 0 && pick_person == SIZE_MAX) return 0;
    if (pick_org >= 0) {
        sim_log("assets bribe: g%zu wk %u picks newspaper org %d (no exec in the recode)", g,
                week_, pick_org);
        return 0;
    }
    const Entity& p = all[pick_person];
    const int res = ((static_cast<int>(p.attitude_hostility[g]) -
                      static_cast<int>(p.attitude_fear[g]) + 256) >> 1) & 0xFF;
    const std::int64_t price =
        static_cast<std::int64_t>(data::constant_or(constants_, 114, 2000)) +
        static_cast<std::int64_t>(data::constant_or(constants_, 115, 2000)) * res / 255;
    std::int64_t& budget = gd.ledger.ai_budget;
    if (budget <= price) {
        if (price_out) *price_out = price;
        sim_log("assets bribe: g%zu wk %u priest #%zu at %lld, the budget %lld", g, week_,
                pick_person, static_cast<long long>(price), static_cast<long long>(budget));
        return 2;
    }
    budget -= price;
    Order o;
    o.kind = OrderKind::BribePerson;
    o.flags = kOrderAutoIssued;
    o.target_id = p.id;
    o.target_index1 = static_cast<std::uint32_t>(pick_person) + 1;
    o.dest_col = static_cast<std::uint16_t>(pick_x);
    o.dest_row = static_cast<std::uint16_t>(pick_y);
    o.money = static_cast<std::int32_t>(price);
    sim_log("assets bribe: g%zu wk %u priest #%zu (hostility %u, turf %d) for %lld", g, week_,
            pick_person, static_cast<unsigned>(p.attitude_hostility[g]), best,
            static_cast<long long>(price));
    if (c && c->u < c->units.size()) ai_attack_order(*c, o);
    return 1;
}

std::vector<std::size_t> World::ai_field_units(std::size_t g) const {
    const auto& all = entities_.all();
    // A stationed front owner keeps his shop (retail's legal lane
    // holds steady week on week), and the section-15 tag-28 owners stand on
    // no gang list (the 0x6D3B20 lists of Scene1 g0 hold 25 people, none of
    // them), so neither is drafted.
    std::vector<char> stationed(all.size(), 0);
    for (const Cell& c : grid_->cells())
        if (c.runner_entity > 0 && c.runner_entity <= all.size())
            stationed[c.runner_entity - 1] = 1;
    std::vector<std::size_t> units;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        // RIDER-POOL: a man riding a car (goal 10) is in the pool like any
        // other team member. 0x6D6DA0 / 0x48D8F0 / 0x4D9720 move every member to
        // +0x13C with no test of a ride, and 0x6D4690's free count (L222-L236) skips
        // only +0x84 bit 0x40000. The dead and the held stay out (on_map's other arms).
        const bool riding = e.aboard && e.alive && !e.custody;
        if (e.kind != EntityKind::Person || !(e.on_map() || riding)) continue;
        if (e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31 &&
            e.source_section != 0xFF)
            continue;
        if (gang_specialist(e)) continue;   // No field unit
        if (e.parked) continue;   // -B: on +0x15C, not the pool +0x13C, until the reset
        if (stationed[i] || (e.source_section == 15 && e.raw_tag == 28))
            continue;
        // SG5-05: the DESIGNATED boss is not a field unit. In retail
        // the gang leader IS the GangCommand object itself (kind 30 —
        // its ctor chains the person base 0x460120 and the succession
        // caller reads gang+0x24 life-state), and mission teams draft
        // from the pool/team rosters only (0x6DA6D0/0x6CC190 — the
        // kind-30 brain is in no draft list). The recode planner used
        // to hand him attack legs like any tag-31, which walked bosses
        // solo across town into rival HQs (the QA6 s20 wk-10/11 triple
        // decapitation: g1's boss died RAIDING at (74,54), g3's died
        // at g2's HQ on his own kill order). He holds the HQ; other
        // tag-31s (section-15 team leaders, retail kind 31 = 0x284
        // Team) stay field units.
        if (g < gang_boss_index1_.size() &&
            i + 1 == gang_boss_index1_[g])
            continue;
        const OrderQueue* q = orders_.queue(i);
        if (q && q->has_current()) continue;   // busy
        units.push_back(i);
    }
    return units;
}

std::vector<World::AiTeamWeek> World::ai_bind_week(std::size_t g,
                                                   const std::vector<std::size_t>& units,
                                                   std::vector<CapturedOrder>& planned,
                                                   const std::vector<AiPlanTag>& tags,
                                                   bool* recruit_flag_out) {
    GangDef& me = gangs_[g];
    me.need_vehicles = false;   // gang+0x58C, cleared after the tree ran (L174)
    OrderTimeEnv env;
    group_time_env(env, false);
    const auto& ents = entities_.all();
    const auto priority_byte = [&](OrderKind k) {
        const auto row = static_cast<std::size_t>(k);
        return crime_table_ && row < crime_table_->size() ? (*crime_table_)[row].ai_priority : 0;
    };
    const auto log_drop = [&](const CapturedOrder& c, const char* why) {
        sim_log("plan drop: g%zu %s at (%d,%d) target %u crew %u: %s", g, order_name(c.order.kind),
                c.order.dest_col == 0xFFFF ? -1 : static_cast<int>(c.order.dest_col),
                c.order.dest_row == 0xFFFF ? -1 : static_cast<int>(c.order.dest_row),
                c.order.target_index1, static_cast<unsigned>(c.order.crew), why);
    };
    std::vector<AiPlanItem> items(planned.size());
    for (std::size_t i = 0; i < planned.size(); ++i) {
        items[i].kind = static_cast<std::uint8_t>(planned[i].order.kind);
        items[i].crew = planned[i].order.crew;
        if (i < tags.size()) {
            items[i].key = tags[i].key;
            items[i].prio = tags[i].prio;
        }
        items[i].priority_byte = priority_byte(planned[i].order.kind);
    }
    // L175-L176: the groups, sorted by their start.
    std::vector<AiGroup> made = ai_group_orders(items);
    std::vector<AiGroup*> by_start;
    for (AiGroup& x : made) by_start.push_back(&x);
    retail_list_sort(by_start, [](const AiGroup* p, const AiGroup* e) {
        return p->start < e->start ? -1 : (p->start > e->start ? 1 : 0);
    }, env.rng);
    std::vector<AiGroup> groups;
    for (AiGroup* x : by_start) groups.push_back(std::move(*x));
    // L179-L209: sized, the wanted crew clamped to 10.
    for (AiGroup& x : groups) {
        ai_size_group(x, items);
        if (x.wanted > 10) x.wanted = 10;
    }
    // L213-L438: the free men bound to the groups.
    std::vector<AiPoolMan> pool;
    for (const std::size_t i : units) {
        AiPoolMan m;
        m.entity = i;
        m.intelligence = ents[i].intelligence;
        m.skills = ents[i].hood_skills();
        pool.push_back(m);
    }
    std::vector<std::pair<int, int>> sized;   // the log's want / big before the passes
    for (const AiGroup& x : groups) sized.push_back({x.wanted, x.largest});
    ai_assign_men(groups, std::move(pool));
    // C17GRP's shape (.1): each group's key, start, crew, want / big and the team.
    if (sim_log_enabled()) {
        sim_log("ai bind: g%zu avail %zu groups %zu", g, units.size(), groups.size());
        for (std::size_t n = 0; n < groups.size(); ++n) {
            const AiGroup& x = groups[n];
            int per_kind[64] = {};
            for (const std::size_t i : x.items)
                if (items[i].kind < 64) ++per_kind[items[i].kind];
            char kinds[160] = {};
            std::size_t at = 0;
            for (int k = 0; k < 64 && at + 12 < sizeof(kinds); ++k)
                if (per_kind[k] > 0)
                    at += static_cast<std::size_t>(std::snprintf(kinds + at, sizeof(kinds) - at,
                                                                 "%dx%d ", per_kind[k], k));
            sim_log("ai bind:   key %u start %d crew %d want %d big %d -> size %zu [%s]", x.key,
                    x.start, x.crew, sized[n].first, sized[n].second, x.men.size(), kinds);
        }
    }

    std::vector<AiTeamWeek> teams;
    std::vector<CapturedOrder> kept_all;
    long cars_left = me.garage_vehicles;   // Whole again at the next plan
    bool recruit_flag = false, weapons_flag = false;
    long long others_money = 0;   // 0x4917D0 -7: the gang's other teams' money orders
    const int hq_c = me.hq_col, hq_r = me.hq_row;
    for (AiGroup& grp : groups) {
        if (grp.men.empty()) {   // L714-L768
            for (const std::size_t idx : grp.items) log_drop(planned[idx], "no man for its group");
            recruit_flag = true;
            continue;
        }
        // L770: 0x6DA270 over the group's orders.
        std::vector<std::size_t> list = grp.items;
        retail_list_sort(list, [&](std::size_t p, std::size_t e) {
            const int pp = items[p].priority_byte, pe = items[e].priority_byte;
            if (pp != pe) return pp < pe ? -1 : 1;
            const int dp = order_distance_from(planned[p].order, hq_c, hq_r, env);
            const int de = order_distance_from(planned[e].order, hq_c, hq_r, env);
            return dp < de ? -1 : (dp > de ? 1 : 0);
        }, env.rng);
        GroupTimeTeam team;
        team.ai_gang = true;
        team.cash = me.cash;
        team.others_money = others_money;
        team.people = static_cast<int>(grp.men.size()) - 1;
        // S34 / C17.1: 0x4917D0 costs every order from team+0x250, which held the gang's
        // HQ cell at every call of C17's run (g1 (107,47), g2 (142,82), g3 (82,67)), not the
        // lead's cell; its writer was not traced. Sub bytes 48 / 48 (the Pos6 ctor's; the
        // capture read the cell only).
        team.from_col = me.hq_col;
        team.from_row = me.hq_row;
        team.from_sub_x = 48;
        team.from_sub_y = 48;
        int cars = 0;
        std::vector<std::size_t> kept;
        std::vector<GroupTimePlacement> placed;
        for (std::size_t j = 0; j < list.size(); ++j) {
            const std::size_t idx = list[j];
            Order& o = planned[idx].order;
            team.car = cars > 0;
            team.orders.clear();
            for (const std::size_t k : kept) team.orders.push_back(&planned[k].order);
            team.orders.push_back(&o);
            std::vector<GroupTimePlacement> at;
            int r = group_time_check(team, env, &at);
            const int k = static_cast<int>(o.kind);
            // L786-L794: on -1 / -2 an area kind (7 / 12 / 15 / 18 / 19) goes through
            // 0x492E80 and 0x4917D0 again. 0x492E80 trims the area of the order it is
            // handed, the GangOrder's +8 (`sub_409115(v126 + 8)`), but tests the team's
            // list, which holds the 0x74 copy 0x48F860 made of it (L784, copied by
            // 0x567220): no trim reaches the list, every trial fails, the area is put
            // back, and the second 0x4917D0 refuses as the first did. Retail's run
            // 123 retries, all -1 again. So the order is dropped.
            if (r >= 0) {
                kept.push_back(idx);
                placed = std::move(at);
                continue;
            }
            if (r == -6) weapons_flag = true;
            if (r == -1 || r == -2) recruit_flag = true;
            if ((r == -3 || r == -2) && cars < 4) {   // L815-L833
                if (cars_left > 0) {
                    --cars_left;
                    ++cars;
                    list.push_back(idx);
                    continue;
                }
                me.need_vehicles = true;
            } else if (r == -6) {   // L835-L840: +0x198 + 1, re-offered
                ++team.bombs;
                list.push_back(idx);
                continue;
            } else if (k < 32) {
                me.failed_kinds |= 1u << k;   // L843
            }
            // C17.1: 0x4917D0's -1 comes from pass 1 (@0x492160, the order's own time over the
            // week) or from the bin-packer (@0x492DBD, every man-row of the team full); C17 saw
            // only the packer's.
            const bool over = r == -1 && sim_log_enabled() &&
                              order_time_cost(o, team.from_col, team.from_row, team.car, env) >
                                  kGroupTimeBudget;
            log_drop(planned[idx], over      ? "order time over the week"
                                   : r == -1 ? "every man-row of the team full"
                                   : r == -2 ? "no room in the team's week"
                                   : r == -6 ? "no bomb for it"
                                             : "refused by the group time");
        }
        sim_log("ai bind:   key %u team %zu kept %zu of %zu", grp.key, grp.men.size(), kept.size(),
                grp.items.size());
        if (kept.empty()) continue;   // 0x48FF60 == 0: the team is let go
        for (const std::size_t k : kept)
            if (k < planned.size()) {
                const auto kk = planned[k].order.kind;
                if (kk == OrderKind::BuyPremises || kk == OrderKind::DeliverMoney ||
                    kk == OrderKind::SetUpBusiness || kk == OrderKind::BribePerson)
                    others_money += planned[k].order.money;
            }
        // Each order to the man of the grid row it was placed on.
        AiTeamWeek tw;
        tw.men = grp.men;
        const int free_rows = static_cast<int>(grp.men.size());
        int whole_week_next = 0;
        std::vector<std::pair<int, std::size_t>> by_slot;
        for (std::size_t n = 0; n < kept.size(); ++n) {
            const GroupTimePlacement pl = n < placed.size() ? placed[n] : GroupTimePlacement{};
            int row = pl.row;
            if (row < 0) {
                // CHOICE: a whole-week order (not on the grid) takes the men past
                // the grid rows, the lieutenant when there are none.
                row = std::max(0, free_rows - 1 - whole_week_next);
                whole_week_next += std::max<int>(1, planned[kept[n]].order.crew);
            }
            row = std::min(row, free_rows - 1);
            CapturedOrder c = planned[kept[n]];
            c.unit_index1 = static_cast<std::uint32_t>(grp.men[static_cast<std::size_t>(row)]) + 1;
            tw.orders.push_back(c);
            by_slot.push_back({pl.slot < 0 ? 0 : pl.slot, n});
        }
        std::stable_sort(by_slot.begin(), by_slot.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<CapturedOrder> ordered;
        for (const auto& [s, n] : by_slot) ordered.push_back(tw.orders[n]);
        tw.orders = std::move(ordered);
        for (const CapturedOrder& c : tw.orders) kept_all.push_back(c);
        teams.push_back(std::move(tw));
    }
    planned = std::move(kept_all);
    // S23: the recruit flag is step 7's own gate (ai_recruit_wave); the recode folded it
    // into the failed-kind mask +0x828 for its HQ spawn, which retail does not do (L843
    // writes only the other refusals).
    if (recruit_flag_out) *recruit_flag_out = recruit_flag;
    // S28: 0x6D4690 L669-L670 (@0x6D542E add [eax+340h], 5; eax = the gang,
    // k = a1 at L154) raises the gang's +0x340 word, the bomb stock the exec 0x4D2950 reads
    // (@0x4D2CE1). The recode kept the bump in GangDef::armory_budget, a second copy of that
    // word which nothing reads; the field stays (saved) with no writer.
    if (weapons_flag && armories_.size() >= (g + 1) * kArmorySlots)
        armories_[g * kArmorySlots + kArmoryBomb] += 5;
    return teams;
}
// S23: 0x6D4690 step 7, L484-L668, the recruit wave. With the recruit
// flag up (a group with no man, or a -1 / -2 from 0x4917D0) and the pool count +0x148
// under the cap read at L235 (60 at opponents 0, 80 at 1..3, none above 3), task 30
// 0x6760B0 plants into a fresh list, which is sorted as L770 sorts a team's orders
// (0x4079DC: the Crime.xtx AI priority, then the distance from the HQ) and culled from
// the tail to count / 2 (opponents 0) or 3 * count / 4 (1, 3), at least 1, all at 2
// (L506-L556). Each team on +0x11C (this week's quota teams, ai_quota_lieutenants) then
// takes, in turn, every order its 0x4917D0 week still fits (L560-L640); the rest are
// destroyed. These Recruiting orders are what fill the +0x27C list the weekly hire
// draws on. The recode used to stand the wave in with a hood minted at the HQ.
// Task 30 0x6760B0's site test, 0x675F50 on one cell: a type-3 master (0x5C4610 maps it to
// itself) of business kind 91 / 57 / 124, or the anchor of a type-8 Employment Exchange
// (0x6FD860 sub-kind 2), past the road-exit gate 0x609F40. S23: there is
// no knowledge gate (the recode's `known_to` let a gang recruit only where it had
// explored, so at the load no rival knew a site). Reduction kept: 0x609F40 is not ported.
bool World::ai_recruit_site(const Cell& c) const {
    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return false;
    if (c.type == 3) return c.biz_kind == 91 || c.biz_kind == 57 || c.biz_kind == 124;
    if (c.type != 8 || c.civic_kind != 2 || !grid_) return false;
    // S25: 0x675F50 marks a type-8 cell of sub-kind 2 (0x6FD860) only when 0x408AEE
    // (0x5C4610) maps it to itself, and 0x5C4610 case 8 is 0x5C4A60 (thunk 0x403DCD): the
    // least x, then y, of the block's inner cells of the same sub-kind whose door test
    // 0x60A510 (thunk 0x404B38) passes, else the first such cell of the block, x outer -
    // police_anchor_cell's rule. C11 reads Scene1's Exchange at (111,107), where its five
    // L6 hoods stand; the supply's sibling rule (the block's first cell, 0x661160) read
    // (111,106).
    return police_anchor_cell(c);
}

// S24: task 30 0x6760B0 in full.
//  - The marks: a 200 x 160 cell bitmap (0x4124E0) and the 0x60AD60 spiral over the fine
//    cells from the HQ (+0x2D0 / +0x2D2) with 0x675F20 -> 0x675F50 on each cell. A site
//    (ai_recruit_site) is marked (0x411E80) and counted; the walk stops once the count
//    reaches 0x568160(15) (0x675F50 returns count < cap).
//  - Some cell marked: 0x6753B0 (thunk 0x402A8B) with kind 15, this[68] := 1, return 2;
//    none: return 0 (@0x67614D).
//  - 0x6753B0: at most 10 orders (0x6751F0), each crew 1 (+0x15), its area filled by
//    0x6756F0 (ai_extort_tour: nearest-next from the HQ while the 0x5679E0 case-15 tour
//    stays within city+0x86E8) and trimmed by 0x567860 (a no-op after that fill); an empty
//    area deletes the order and ends the batch.
// Retail, Scene1 counter 0: g1's 4 orders of 5 / 7 / 5 / 3 cells, g2's 7 / 7 / 2 / 4.
// S23 took the first 10 sites in grid order, one order each.
std::vector<Order> World::ai_recruit_batch(std::size_t g, int* marked_out) const {
    std::vector<Order> out;
    if (marked_out) *marked_out = 0;
    if (!grid_ || g >= gangs_.size()) return out;
    const int W = static_cast<int>(grid_->width()) * 5;
    const int H = static_cast<int>(grid_->height()) * 5;
    OrderArea pool;
    pool.resize(static_cast<std::uint16_t>(W), static_cast<std::uint16_t>(H));
    const int cap = ai_order_capacity(OrderKind::Recruit);
    const int hq_c = gangs_[g].hq_col, hq_r = gangs_[g].hq_row;
    int marked = 0;
    ring_walk(hq_c, hq_r, W, H, [&](int x, int y) {
        if (x >= 0 && y >= 0 && x < W && y < H) {
            const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (c && ai_recruit_site(*c)) {
                pool.set(x, y);
                ++marked;
            }
        }
        return !(marked < cap);
    });
    if (marked_out) *marked_out = marked;
    for (int n = 0; n < 10; ++n) {
        Order o = ai_extort_tour(pool, hq_c, hq_r, OrderKind::Recruit);
        if (o.area.count() == 0) break;
        o.crew = 1;
        out.push_back(std::move(o));
    }
    return out;
}

// S24: 0x568160 (thunk 0x403837), the cells one week's order of a kind can
// hold. A scratch order of the kind (0x566900) gets the whole map as its area, all set
// (0x412380 hands back the complement of the fresh bitmap, 0x4121D0 copies it in): 40 x 32
// blocks for 7 / 12 / 14, 200 x 160 cells for 15 / 18 / 19. 0x5679E0 prices it from (100,
// 80) on foot (a3 = 0), and the capacity is 11000 * the set count / that time (cdq / idiv,
// @0x5682A7-@0x5682AF). Any other kind, or a time <= 0, returns 1 (@0x5681CD). On Scene1's
// Crime table case 18 reads 24, which C6's spiral cap 1,296 = 6 * (int16)(9 * 24) confirms.
int World::ai_order_capacity(OrderKind kind) const {
    int w = 0, h = 0;
    switch (static_cast<int>(kind)) {
        case 7: case 12: case 14: w = 40; h = 32; break;
        case 15: case 18: case 19: w = 200; h = 160; break;
        default: return 1;
    }
    Order o;
    o.kind = kind;
    o.area.resize(static_cast<std::uint16_t>(w), static_cast<std::uint16_t>(h));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) o.area.set(x, y);
    OrderTimeEnv env;
    env.grid = grid_ ? &*grid_ : nullptr;
    env.entities = &entities_;
    env.crimes = crime_table_;
    const int n = o.area.count();
    int t = order_time_cost(o, 100, 80, false, env);
    // CHOICE (S15's, as ai_extort_tour): no Crime table (headless fixtures) prices the
    // cell kinds' CrimeTime at 166, as Crime.xtx has for 15 and 18.
    if (!crime_table_ && w == 200) t += 166 * n;
    if (t <= 0) return 1;
    return static_cast<int>(11000LL * n / t);
}

void World::ai_recruit_wave(std::size_t g, std::size_t pool_count,
                            const std::vector<std::size_t>& quota_men,
                            std::vector<AiTeamWeek>& teams) {
    if (!grid_ || g >= gangs_.size()) return;
    const int opp = victory_.opponents_ai;
    if (opp <= 3 && pool_count >= (opp == 0 ? 60u : 80u)) return;
    GangDef& me = gangs_[g];
    // S25: the Exchange anchor's door test (0x5C4A60 -> 0x60A510) reads through these; a
    // moved World re-anchors them only on its next advance (police_details_step's rule).
    movement_.set_grid(&*grid_);
    civilians_.set_grid(&*grid_);
    // Task 30 0x6760B0 (0x6D5144), the same batch the case-30 handler plants.
    std::vector<CapturedOrder> wave;
    for (Order& o : ai_recruit_batch(g)) {
        CapturedOrder co;
        co.order = std::move(o);
        wave.push_back(std::move(co));
    }
    if (wave.empty()) return;
    OrderTimeEnv env;
    group_time_env(env, false);
    const int hq_c = me.hq_col, hq_r = me.hq_row;
    retail_list_sort(wave, [&](const CapturedOrder& p, const CapturedOrder& e) {
        const int dp = order_distance_from(p.order, hq_c, hq_r, env);
        const int de = order_distance_from(e.order, hq_c, hq_r, env);
        return dp < de ? -1 : (dp > de ? 1 : 0);
    }, env.rng);
    const std::size_t n = wave.size();
    std::size_t keep = n;
    if (opp == 0) keep = std::max<std::size_t>(1, n / 2);
    else if (opp == 1 || opp == 3) keep = std::max<std::size_t>(1, 3 * n / 4);
    while (wave.size() > keep) wave.pop_back();
    const auto& ents = entities_.all();
    for (const std::size_t q : quota_men) {
        if (wave.empty()) break;
        if (q >= ents.size()) continue;
        GroupTimeTeam team;
        team.ai_gang = true;
        team.cash = me.cash;
        team.people = 0;
        // S34 / C17.1: 0x4917D0 costs every order from team+0x250, which held the gang's
        // HQ cell at every call of C17's run (g1 (107,47), g2 (142,82), g3 (82,67)), not the
        // lead's cell; its writer was not traced. Sub bytes 48 / 48 (the Pos6 ctor's; the
        // capture read the cell only).
        team.from_col = me.hq_col;
        team.from_row = me.hq_row;
        team.from_sub_x = 48;
        team.from_sub_y = 48;
        std::vector<CapturedOrder> kept;
        std::vector<GroupTimePlacement> placed;
        for (std::size_t j = 0; j < wave.size();) {
            team.orders.clear();
            for (CapturedOrder& k : kept) team.orders.push_back(&k.order);
            team.orders.push_back(&wave[j].order);
            std::vector<GroupTimePlacement> at;
            if (group_time_check(team, env, &at) >= 0) {
                kept.push_back(wave[j]);
                placed = std::move(at);
                wave.erase(wave.begin() + static_cast<std::ptrdiff_t>(j));
                continue;
            }
            ++j;
        }
        if (kept.empty()) continue;
        AiTeamWeek tw;
        tw.men = {q};
        std::vector<std::pair<int, std::size_t>> by_slot;
        for (std::size_t k = 0; k < kept.size(); ++k) {
            const GroupTimePlacement pl = k < placed.size() ? placed[k] : GroupTimePlacement{};
            kept[k].unit_index1 = static_cast<std::uint32_t>(q) + 1;
            by_slot.push_back({pl.slot < 0 ? 0 : pl.slot, k});
        }
        std::stable_sort(by_slot.begin(), by_slot.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [s, k] : by_slot) tw.orders.push_back(kept[k]);
        sim_log("recruit wave: g%zu team of #%zu takes %zu Recruiting order(s)", g, q,
                tw.orders.size());
        teams.push_back(std::move(tw));
    }
}

std::vector<CapturedOrder> World::debug_ai_schedule_week(std::size_t g,
                                                         std::vector<CapturedOrder> planned) {
    if (g >= gangs_.size()) return planned;
    const std::vector<std::size_t> units = ai_field_units(g);
    const std::vector<AiPlanTag> tags(planned.size());
    ai_bind_week(g, units, planned, tags);
    return planned;
}

// One muster per team ('s meeting machine). The team's first
// man is the group's lieutenant: 0x6D5870 promotes a pool member into a new
// 0x284 Team record, which the recode reads as raw tag 28 (a tag 31 keeps his
// rank); the rest are drafted onto him (0x48DE90), crew_leader_index1. Retail's
// next AI weekly releases every lieutenant first (0x6D6DA0 -> vt+0x158); S34b: the
// recode's release makes every team and head a hood again before the plan, so the
// meeting's second-leader arm no longer fires for an AI week. The orders travel as
// the meeting's captured week orders and are released to the men they were bound
// to, each row's man a class-28 head (S34b, C17.2).
void World::muster_ai_teams(std::size_t g, std::vector<AiTeamWeek> teams) {
    std::vector<CapturedOrder> all_orders;
    for (const AiTeamWeek& t : teams)
        all_orders.insert(all_orders.end(), t.orders.begin(), t.orders.end());
    arm_dispatched_members(g, all_orders);   // (0x6DBFE0)
    auto& mall = entities_.all_mutable();
    for (AiTeamWeek& t : teams) {
        if (t.men.empty()) continue;
        const std::size_t lead = t.men.front();
        if (lead >= mall.size()) continue;
        Entity& head = mall[lead];
        if (head.raw_tag == 29) {
            head.raw_tag = 28;   // 0x6D5870
            head.team_name = default_team_name(head);   // UI-TEAMNAME: 0x6D5870 -> 0x499F80
        }
        if (head.raw_tag == 28) {
            head.crew_leader_index1 = 0;
            // (.1): the week's head is a fresh 0x284 record (0x6D5870 ->
            // 0x48C950 + 0x499F80: class byte 31, wage and demand kept); the release above
            // left every old lieutenant at 29.
            head.type_index = 31;
        }
        std::vector<std::uint32_t> members;
        for (std::size_t k = 1; k < t.men.size(); ++k) {
            if (t.men[k] >= mall.size()) continue;
            mall[t.men[k]].crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
            mall[t.men[k]].head_index1 = 0;   // ROSTER-LINKS: 0x48DE90's +0xBC := 0
            members.push_back(static_cast<std::uint32_t>(t.men[k]) + 1);
        }
        const std::uint32_t mid =
            meetings_.create(static_cast<int>(g), static_cast<std::uint32_t>(lead) + 1, members,
                             t.orders, entities_, orders_, movement_, *rng_);
        if (mid == 0)
            for (const CapturedOrder& c : t.orders)
                if (c.unit_index1 > 0 && c.unit_index1 <= mall.size()) {
                    orders_.assign(c.unit_index1 - 1, c.order);
                    // S34b / C17.2: each row's man is made a class-28 head under the team, as
                    // MeetingSystem::finish does at a muster's release (0x495C00 @0x495D47).
                    // ROSTER-LINKS: 0x4D9C20 keeps his +0xC0 (the team draft
                    // above) and stores +0xBC := 0.
                    Entity& r = mall[c.unit_index1 - 1];
                    if (c.unit_index1 != lead + 1 && r.raw_tag == 29) {
                        r.raw_tag = 28;
                        r.type_index = 28;
                        r.head_index1 = 0;
                    }
                }
    }
}

// Crew muster: form the weekly rendezvous meetings for gang
// g and hand them the captured orders. Crews key on the lieutenant
// backrefs; the boss plans directly (he holds the HQ instead of walking to
// street musters). The rendezvous executes promote/demote/hand-over on
// arrival and releases the captured week orders when the crew has
// assembled. Shared by the AI weekly planner and begin_working_week's
// human-plan commit (the booked orders travel the same release path).
void World::muster_gang_orders(std::size_t g,
                               std::vector<CapturedOrder> planned) {
    // Arm the dispatched members (0x6DBFE0, step 8 of the weekly
    // turn 0x6D4690) — the AI's path only. The human's men are armed from
    // their crew head's armory by 0x494410 (arm_human_gang) at
    // the plan commit; the reduction that gave them this arming is
    // retired.
    if (g >= gangs_.size() || !gangs_[g].human) arm_dispatched_members(g, planned);
    auto& mall = entities_.all_mutable();
    // Idle field units of this gang (same filter as the planners: roster
    // tags 28/29/31 + hired members, on-map, no live order).
    std::vector<std::size_t> units;
    for (std::size_t i = 0; i < mall.size(); ++i) {
        const Entity& e = mall[i];
        if (e.kind != EntityKind::Person || !e.on_map() || !e.alive) continue;
        if (e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31 &&
            e.source_section != 0xFF)
            continue;
        // The accountant and the lawyer attend no muster (they were
        // bound to the smallest crew, summoned to the rendezvous and armed).
        if (gang_specialist(e)) continue;
        const OrderQueue* q = orders_.queue(i);
        if (q && q->has_current()) continue;   // busy
        units.push_back(i);
    }
    std::vector<std::size_t> leaders;
    std::vector<std::size_t> hoods_pool;
    std::size_t boss_slot = SIZE_MAX;
    for (std::size_t s = 0; s < units.size(); ++s) {
        Entity& e = mall[units[s]];
        if (e.raw_tag == 31) { boss_slot = s; continue; }
        if (e.raw_tag == 28) leaders.push_back(units[s]);
        else hoods_pool.push_back(units[s]);
    }
    // Bind crew-less hoods to the smallest crew (join at the meeting).
    // "crew-less" was "his leader is not among the IDLE leaders", so a
    // hood whose lieutenant was out on a job changed crews at every muster. For
    // the human gang that undoes the player's own arrangement (the human weekly
    // 0x6D6860 moves nobody): his hood stays where he is unless he has no leader,
    // or the leader is dead, out of the gang or no longer a crew head. The rivals
    // keep the old rule: their weekly 0x6D6070 runs 0x6D6DA0 ahead of the planner,
    // which releases every lieutenant (vt+0x158) and re-makes him as a 0xCC hood,
    // and 0x6D4690 then builds the week's teams from the whole pool.
    const bool human_gang = g < gangs_.size() && gangs_[g].human;
    if (!leaders.empty()) {
        std::vector<int> crew_size(leaders.size(), 0);
        for (std::size_t h : hoods_pool) {
            Entity& e = mall[h];
            std::size_t li = SIZE_MAX;
            for (std::size_t k = 0; k < leaders.size(); ++k)
                if (e.crew_leader_index1 ==
                    static_cast<std::uint32_t>(leaders[k]) + 1)
                    li = k;
            if (li == SIZE_MAX && human_gang && e.crew_leader_index1 != 0 &&
                e.crew_leader_index1 <= mall.size()) {
                const Entity& head = mall[e.crew_leader_index1 - 1];
                if (head.alive && head.gang == static_cast<int>(g) &&
                    (head.raw_tag == 28 || head.raw_tag == 31))
                    continue;   // his own lieutenant's man still
            }
            if (li == SIZE_MAX) {
                std::size_t smallest = 0;
                for (std::size_t k = 1; k < leaders.size(); ++k)
                    if (crew_size[k] < crew_size[smallest]) smallest = k;
                e.crew_leader_index1 =
                    static_cast<std::uint32_t>(leaders[smallest]) + 1;
                e.head_index1 = 0;   // ROSTER-LINKS: a team join (0x48DE90)
                li = smallest;
            }
            ++crew_size[li];
        }
    }
    // Partition the planned orders per crew; the boss's direct-assign.
    const auto crew_of = [&](std::uint32_t unit1) -> std::uint32_t {
        if (unit1 == 0 || unit1 > mall.size()) return 0;
        const Entity& e = mall[unit1 - 1];
        if (e.raw_tag == 28) return unit1;          // leads own crew
        if (e.raw_tag == 31) return 0;              // boss: no muster
        if (e.crew_leader_index1 != 0) return e.crew_leader_index1;
        return leaders.empty()
                   ? 1                              // leaderless crew key
                   : static_cast<std::uint32_t>(leaders.front()) + 1;
    };

    // ---- crew drafting (team build) --------
    // The retail planner BUILDS teams to the mission's crew demand (group
    // crew-wanted summed <= 10; 0x6DA6D0 assigns teams from the available-
    // gangster pool, 0x6CC190 recruits into them): a lieutenant whose
    // captured orders demand more heads than his crew carries DRAFTS idle
    // order-less hoods from sibling crews with surplus. A demand no draft
    // can cover destroys the order at the muster and latches the recruit
    // flag (03 §6.1 step 6: "groups that never got a team: destroy their
    // orders, recruit flag := 1") instead of the silent weekly meeting-prune
    // replan loop. AI gangs only: the human's booked plan is
    // the player's own crew arrangement — the meeting machine handles it.
    if (!leaders.empty() && !gangs_[g].human) {
        // Per-unit planned load: 0 = free, 1 = crew-1 work (drafts and the
        // orders travel along), 2 = anchored (carries a crew order itself).
        std::vector<std::uint8_t> work_class(mall.size() + 1, 0);
        for (const CapturedOrder& c : planned) {
            if (c.unit_index1 > mall.size()) continue;
            std::uint8_t cls = c.order.crew > 1 ? 2 : 1;
            if (cls > work_class[c.unit_index1])
                work_class[c.unit_index1] = cls;
        }
        const auto leader_slot = [&](std::uint32_t key) -> std::size_t {
            for (std::size_t k = 0; k < leaders.size(); ++k)
                if (static_cast<std::uint32_t>(leaders[k]) + 1 == key)
                    return k;
            return SIZE_MAX;
        };
        // Capacity (leader + bound idle hoods) and demand (max order crew).
        std::vector<int> cap(leaders.size(), 1);
        std::vector<int> req(leaders.size(), 1);
        std::vector<std::vector<std::size_t>> free_hoods(leaders.size());
        std::vector<std::vector<std::size_t>> busy_hoods(leaders.size());
        for (std::size_t h : hoods_pool) {
            const std::size_t k = leader_slot(mall[h].crew_leader_index1);
            if (k == SIZE_MAX) continue;
            ++cap[k];
            if (work_class[h + 1] == 0) free_hoods[k].push_back(h);
            else if (work_class[h + 1] == 1) busy_hoods[k].push_back(h);
        }
        for (const CapturedOrder& c : planned) {
            const std::size_t k = leader_slot(crew_of(c.unit_index1));
            if (k == SIZE_MAX) continue;
            if (static_cast<int>(c.order.crew) > req[k])
                req[k] = static_cast<int>(c.order.crew);
        }
        // Two draft passes, mirroring the retail team build running BEFORE
        // scheduling (03 §6.1 step 5 — the pool is the whole idle roster):
        // order-less hoods first, then hoods whose planned week orders
        // simply TRAVEL with them (the captured orders re-key to the new
        // crew through crew_of and still release to their planned unit).
        for (int pass = 0; pass < 2; ++pass) {
            auto& pool_of = pass == 0 ? free_hoods : busy_hoods;
            for (std::size_t k = 0; k < leaders.size(); ++k) {
                while (cap[k] < req[k]) {
                    // Donor: the sibling crew with the largest spare margin
                    // beyond its own demand (the leader always stays).
                    std::size_t donor = SIZE_MAX;
                    int best_spare = 0;
                    for (std::size_t j = 0; j < leaders.size(); ++j) {
                        if (j == k || pool_of[j].empty()) continue;
                        const int spare = cap[j] - (req[j] > 1 ? req[j] : 1);
                        if (spare > best_spare) {
                            best_spare = spare;
                            donor = j;
                        }
                    }
                    if (donor == SIZE_MAX) break;   // pass pool exhausted
                    const std::size_t h = pool_of[donor].back();
                    pool_of[donor].pop_back();
                    mall[h].crew_leader_index1 =
                        static_cast<std::uint32_t>(leaders[k]) + 1;
                    mall[h].head_index1 = 0;   // ROSTER-LINKS: a team join (0x48DE90)
                    --cap[donor];
                    ++cap[k];
                    ++telemetry_.wk_drafts;
                    sim_log("muster draft: gang %zu hood #%zu joins crew of "
                            "#%zu (demand %d)",
                            g, h, leaders[k], req[k]);
                }
            }
        }
        // Shortfall: the roster cannot field the crew anywhere — destroy
        // the order NOW and set the failure mask (kind bit + the kind-15
        // recruit-wave bit) so next week's recruiting covers it.
        std::vector<CapturedOrder> staffed;
        staffed.reserve(planned.size());
        for (CapturedOrder& c : planned) {
            const std::size_t k = leader_slot(crew_of(c.unit_index1));
            if (k != SIZE_MAX && static_cast<int>(c.order.crew) > cap[k]) {
                const int kind = static_cast<int>(c.order.kind);
                if (kind < 32) gangs_[g].failed_kinds |= 1u << kind;
                gangs_[g].failed_kinds |= 1u << 0x0F;
                ++telemetry_.wk_crew_drops;
                sim_log("muster shortfall: gang %zu '%s' crew %d > roster "
                        "%d — order destroyed, recruit flag set",
                        g, order_name(c.order.kind),
                        static_cast<int>(c.order.crew), cap[k]);
                continue;
            }
            staffed.push_back(std::move(c));
        }
        planned = std::move(staffed);
    }

    std::vector<std::uint32_t> crew_keys;
    for (const CapturedOrder& c : planned) {
        const std::uint32_t key = crew_of(c.unit_index1);
        if (key != 0 &&
            std::find(crew_keys.begin(), crew_keys.end(), key) ==
                crew_keys.end())
            crew_keys.push_back(key);
    }
    // Every idle field unit attends its crew's muster even without
    // planned work (the Monday cluster); leaderless crews promote.
    for (std::uint32_t key : crew_keys) {
        const bool leaderless = leaders.empty();
        const std::uint32_t host1 = leaderless ? 0 : key;
        std::vector<std::uint32_t> members;
        for (std::size_t s = 0; s < units.size(); ++s) {
            if (s == boss_slot) continue;
            const std::uint32_t u1 =
                static_cast<std::uint32_t>(units[s]) + 1;
            if (crew_of(u1) == key) members.push_back(u1);
        }
        std::vector<CapturedOrder> captured;
        for (const CapturedOrder& c : planned)
            if (crew_of(c.unit_index1) == key) captured.push_back(c);
        std::uint32_t mid = 0;
        if (!members.empty())
            mid = meetings_.create(static_cast<int>(g), host1, members,
                                   captured, entities_, orders_, movement_,
                                   *rng_);
        if (mid == 0) {
            // Rendezvous could not form (or no attendable member — e.g. a
            // planning-window edge where the whole crew is indoors):
            // release the booked orders directly so no plan entry is lost.
            for (const CapturedOrder& c : captured)
                if (c.unit_index1 > 0 && c.unit_index1 <= mall.size())
                    orders_.assign(c.unit_index1 - 1, c.order);
        }
    }
    // Boss orders (and units outside any crew) release immediately.
    for (const CapturedOrder& c : planned)
        if (crew_of(c.unit_index1) == 0 && c.unit_index1 > 0 &&
            c.unit_index1 <= mall.size())
            orders_.assign(c.unit_index1 - 1, c.order);
}

}  // namespace goc::core
