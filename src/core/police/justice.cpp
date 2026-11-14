#include "core/police/justice.h"

#include <algorithm>
#include <cstdlib>

#include "core/sim/gang.h"
#include "core/sim/sim_log.h"

namespace goc::core {
namespace {

// Debug tracing of the pipeline stages (crime filed -> witnesses -> suspect
// linked -> solved -> in-court -> verdict), for QA starvation forensics.
// Gated on GOC_JUS_DEBUG; lines ride the "[sim]" channel (which needs
// GOC_SIM_DEBUG / GOC_SIM_LOG_FILE), so unit tests stay quiet by default.
bool jus_trace_enabled() {
    static const bool on = [] {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_JUS_DEBUG");
        return len != 0;
#else
        return std::getenv("GOC_JUS_DEBUG") != nullptr;
#endif
    }();
    return on && sim_log_enabled();
}

#define JUS_TRACE(...)                          \
    do {                                        \
        if (jus_trace_enabled()) sim_log(__VA_ARGS__); \
    } while (0)

bool is_gang_rank(const Entity& e) {
    return (e.raw_tag >= 26 && e.raw_tag <= 31) || e.source_section == 0xFF;
}
bool is_police(const Entity& e) { return e.raw_tag >= 17 && e.raw_tag <= 20; }

// "Arrested and chargeable" for the court machine: the original tests
// person flag 0x80 + the custody-transfer entity state (0x24 & 0x38000000
// == 0x10000000); in the recode custody == banked at the station.
bool in_custody(const Entity& e) { return e.alive && e.custody; }

// White-collar / racket crime rows (04 §6.3: kind in {37, 41, 44..58}) —
// the informant channel that arms FBI op records on conviction.
bool is_financial_kind(int kind) {
    return kind == 37 || kind == 41 || (kind >= 44 && kind <= 58);
}

int favor_of(const Entity& e, int gang) {
    return (gang >= 0 && gang <= 3)
               ? e.official_favor[static_cast<std::size_t>(gang)]
               : 0;
}

void favor_adjust(Entity& e, int gang, int delta) {
    if (gang < 0 || gang > 3) return;
    int v = e.official_favor[static_cast<std::size_t>(gang)] + delta;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    e.official_favor[static_cast<std::size_t>(gang)] =
        static_cast<std::uint8_t>(v);
}

// Entity::cop_kills holds the person's +0xA0 low byte — bits 0-4
// the cop-killer counter, bits 5-7 the 0x460300 8-week decay sub-counter.
// The filing's +2 replaces the low 5 bits with those of (byte + 2) — it
// WRAPS (`v ^ ((u8)v ^ (u8)(v+2)) & 0x1F`, 0x4DB700 case 26); the
// delete-time -1 only steps a nonzero count (0x56D5E0 L929-933).
void cop_kills_add2(Entity& e) {
    const unsigned v = e.cop_kills;
    e.cop_kills = static_cast<std::uint8_t>((v & 0xE0u) | ((v + 2u) & 0x1Fu));
}
void cop_kills_sub1(Entity& e) {
    const unsigned v = e.cop_kills;
    if ((v & 0x1Fu) == 0) return;
    e.cop_kills = static_cast<std::uint8_t>((v & 0xE0u) | ((v - 1u) & 0x1Fu));
}

constexpr int kMaxWitnesses = 6;
constexpr int kJurorTarget = 12;

// 0x4BF160 — the accountant's positive evasion-ring slots, the FBI's
// "evasion weeks" (0x4BF140, any slot > 0, is evasion_weeks() > 0).
int evasion_weeks(const Entity& e) {
    int n = 0;
    for (const std::int32_t v : e.evasion_ring)
        if (v > 0) ++n;
    return n;
}

}  // namespace

void JusticeSystem::clear() {
    crimes_.clear();
    court_cases_.clear();
    alerts_.clear();
    next_serial_ = 1;
    filed_since_tick_ = 0;
    witnessed_since_tick_ = 0;
    dept_favor_.fill(0);
    fbi_ = FbiState{};
    // The week's press arrests and the queued chief strikes are
    // session state as well (one World is reused from game to game). The
    // chiefs' posts are scene data that World::load sets ahead of this call;
    // they are not touched here.
    news_arrests_.clear();
    chief_hits_ = 0;
}

data::CrimeRow JusticeSystem::row_for(int order_type) const {
    data::CrimeRow rowdef;
    if (crimes_table_ && order_type >= 0 &&
        static_cast<std::size_t>(order_type) < crimes_table_->size())
        rowdef = (*crimes_table_)[static_cast<std::size_t>(order_type)];
    return rowdef;
}

CrimeEvent* JusticeSystem::find_by_serial(std::uint32_t serial) {
    for (CrimeEvent& c : crimes_)
        if (c.serial == serial) return &c;
    return nullptr;
}

int JusticeSystem::official_skill(std::uint32_t entity_id) {
    // Stable 64..191 roll from the id (stand-in for the person +0x70 byte).
    std::uint32_t h = entity_id * 2654435761u;
    h ^= h >> 16;
    return 64 + static_cast<int>(h % 128u);
}

void JusticeSystem::bribe_police_chief(int gang, int favor_delta) {
    if (gang < 0 || gang > 3) return;
    int v = dept_favor_[static_cast<std::size_t>(gang)] + favor_delta;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    dept_favor_[static_cast<std::size_t>(gang)] = static_cast<std::int16_t>(v);
}

bool JusticeSystem::bribe_court(int gang, EntityStore& entities,
                                bool bribe_judge) {
    if (gang < 0 || gang > 3) return false;
    auto& all = entities.all_mutable();
    // Oldest live case against the gang with court staff attached.
    for (CrimeEvent& c : crimes_) {
        if (c.gang != gang) continue;
        if (c.state != CrimeState::InCourt && c.state != CrimeState::Solved)
            continue;
        if (bribe_judge) {
            if (c.judge_index1 == 0 || c.judge_index1 > all.size()) continue;
            Entity& judge = all[c.judge_index1 - 1];
            if (!judge.alive || favor_of(judge, gang) == 0) continue;
            favor_adjust(judge, gang, -64);   // JUDGE_CASE_BRIBE swing
            return true;
        }
        // Most hostile juror (0x7250F0 max-heat pick).
        Entity* worst = nullptr;
        for (std::uint32_t j1 : c.jurors) {
            if (j1 == 0 || j1 > all.size()) continue;
            Entity& j = all[j1 - 1];
            if (!j.alive) continue;
            if (!worst || favor_of(j, gang) > favor_of(*worst, gang))
                worst = &j;
        }
        if (!worst || favor_of(*worst, gang) == 0) continue;
        favor_adjust(*worst, gang, -64);   // PEOPLE_CASE_BRIBE swing
        return true;
    }
    return false;
}

std::uint32_t JusticeSystem::file_tipped_crime(int order_type,
                                               EntityStore& entities,
                                               std::size_t perp_index,
                                               std::uint32_t victim_index1,
                                               std::uint16_t col,
                                               std::uint16_t row,
                                               const CityGrid* grid, IRng& rng) {
    const std::uint32_t serial = file_crime(order_type, entities, perp_index,
                                            victim_index1, col, row, grid, rng);
    if (CrimeEvent* c = serial != 0 ? find_by_serial(serial) : nullptr) {
        c->suspicion += 5;
        c->tip_age = 1;
    }
    return serial;
}

void JusticeSystem::age_news_tips() {
    for (CrimeEvent& c : crimes_) {
        if (c.tip_age == 0) continue;
        c.tip_age = c.tip_age >= 8 ? std::uint8_t{0}
                                   : static_cast<std::uint8_t>(c.tip_age + 1);
    }
}

std::uint32_t JusticeSystem::file_crime(int order_type, EntityStore& entities,
                                        std::size_t perp_index,
                                        std::uint32_t victim_index1,
                                        std::uint16_t col, std::uint16_t row,
                                        const CityGrid* grid, IRng& rng) {
    auto& all = entities.all_mutable();
    if (perp_index >= all.size()) return 0;
    Entity& perp = all[perp_index];
    const Entity* victim =
        (victim_index1 > 0 && victim_index1 <= all.size())
            ? &all[victim_index1 - 1]
            : nullptr;
    const std::uint32_t perp1 = static_cast<std::uint32_t>(perp_index) + 1;
    // The perpetrator's +0x114 team list: the same-gang persons whose +0xBC
    // crew-leader backref (crew_leader_index1) names him.
    const auto on_team = [&](const Entity& m) {
        return m.kind == EntityKind::Person && m.crew_leader_index1 == perp1 &&
               m.gang == perp.gang;
    };

    // (0x4DB700 head): no crime when the victim IS the perpetrator
    // (`if (this == a3) return 0`) or sits on his team list (the +0x114 walk
    // returns 0 on a match — a dead teammate is still listed at filing).
    if (victim_index1 == perp1) return 0;
    if (victim && on_team(*victim)) return 0;

    // Victim-suppression (p4 §5.3.1): extort(0x12)/intimidate(0x13)/
    // assault(0x18)/smash-up(0x1B) against a business owner/runner (tag 28)
    // file no crime.
    if ((order_type == 0x12 || order_type == 0x13 || order_type == 0x18 ||
         order_type == 0x1B) &&
        victim && victim->raw_tag == 28)
        return 0;

    const data::CrimeRow rowdef = row_for(order_type);

    CrimeEvent ev;
    ev.serial = next_serial_++;
    ev.order_type = static_cast<std::uint8_t>(order_type);
    ev.state = CrimeState::Pending;
    ev.owner = 0;   // street filings land on the police docket
    ev.suspicion = rowdef.suspicion;
    ev.grace = rowdef.investigation > 0 ? rowdef.investigation : 4;
    ev.gang = perp.gang >= 0 ? perp.gang : 15;
    ev.col = col;
    ev.row = row;
    ev.victim_index1 = victim_index1;

    // Cop-killer counter (0x4DB700 case 26, BEFORE the filing):
    // murder of a police/FBI victim (classes 17..20) adds +2 to the low-5
    // count of the perpetrator AND every team member (wrapping, no clamp);
    // the police docket's delete pass gives each suspect -1 back and the
    // person weekly decays it -1 every 8 weeks (0x460300).
    if (order_type == 26 && victim && is_police(*victim)) {
        ev.cop_victim = true;
        cop_kills_add2(perp);
        for (Entity& m : all)
            if (m.alive && on_team(m)) cop_kills_add2(m);
    }

    // Suspect heat (0x4DB700 @0x4DB88A-0x4DB95B): the Crime row's
    // suspicion byte counts ONLY above 59 — `cmp eax,3Bh; jle` skips the
    // add outright, so bribe/extort/intimidate (20), raid/assault (40),
    // the rackets (20) and evade-tax (10) heat nobody; kidnap/smash-up
    // (60), bomb/torch (80) and ambush/kill (100) do. A police victim
    // (tag 17/18 — the FBI classes 19/20 are NOT halved) halves it, a
    // gang victim (tag 28/29/31) tenths it. The 16-bit add (`add
    // [esi+7Ch],ax`, wraps) lands on the perpetrator AND on every member
    // of his team list +0x114 — the persons whose +0xBC crew-leader
    // backref (crew_leader_index1) names him. Persons shed a tenth of it
    // weekly (0x460300 step 5 — World::run_weekly_person_upkeep).
    int s = rowdef.suspicion;
    if (s > 59) {
        if (victim) {
            if (victim->raw_tag == 17 || victim->raw_tag == 18)
                s /= 2;
            else if (victim->raw_tag == 28 || victim->raw_tag == 29 ||
                     victim->raw_tag == 31)
                s /= 10;
        }
        perp.suspicion = static_cast<std::int16_t>(perp.suspicion + s);
        for (Entity& m : all) {
            if (!m.alive || !on_team(m)) continue;
            m.suspicion = static_cast<std::int16_t>(m.suspicion + s);
        }
    }
    // The perpetrator, then every team member, are suspects
    // (0x723A10 addSuspect, cap 10).
    ev.suspects.push_back(perp1);
    for (std::size_t i = 0; i < all.size() && ev.suspects.size() < 10; ++i)
        if (all[i].alive && on_team(all[i]))
            ev.suspects.push_back(static_cast<std::uint32_t>(i) + 1);

    // Witness sweep (p4 §5.3.8): outdoors radius 5, indoors 3; candidate =
    // civilian (tag 16) whose OWN per-gang attitude passes
    // hostility(gang) - fear(gang) > CIVIL_SPLIT (Constants #127 = 64).
    // The original rolls each civilian's hostility/fear once at creation
    // from the Constants bases/ranges (#38/39 hostility 20+%130, #12/13
    // fear -20+%100); the recode's civilians carry no attitude fields, so
    // a stable id/gang hash reproduces the same once-per-person, per-gang
    // distribution. (the old CELL occ-attitude proxy read 128-128=0
    // everywhere -> "cowed populace" -> ZERO witnesses ever attached in
    // live play, so case values never grew and courts acquitted.)
    const bool outdoors = [&] {
        if (!grid) return true;
        const Cell* c = grid->at(col, row);
        return !c || c->type == 0 || c->type == 12;
    }();
    const int radius = outdoors ? 5 : 3;
    const int g = perp.gang >= 0 && perp.gang < 4 ? perp.gang : -1;
    const int host_base = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCivilianHostilityBase, 20));
    const int host_range = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCivilianHostilityRange, 130));
    const int fear_base = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCivilianFearBase, -20));
    const int fear_range = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCivilianFearRange, 100));
    const int split = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kSplitHostility, 64));
    const auto attitude_passes = [&](const Entity& w) {
        if (g < 0) return true;   // gangless perp: no attitude axis
        std::uint32_t h = (w.id ^ (static_cast<std::uint32_t>(g) * 0x9E3779B9u)) *
                          2654435761u;
        h ^= h >> 16;
        const int hostility =
            host_base + static_cast<int>(h % static_cast<std::uint32_t>(
                                                 host_range > 0 ? host_range : 1));
        std::uint32_t f = (w.id * 0x85EBCA6Bu) ^
                          (static_cast<std::uint32_t>(g) * 0xC2B2AE35u);
        f ^= f >> 13;
        const int fear =
            fear_base + static_cast<int>(f % static_cast<std::uint32_t>(
                                                 fear_range > 0 ? fear_range : 1));
        return hostility - fear > split;
    };
    for (std::size_t i = 0;
         i < all.size() && ev.witnesses.size() < kMaxWitnesses; ++i) {
        const Entity& w = all[i];
        if (w.kind != EntityKind::Person || !w.alive || w.raw_tag != 16)
            continue;
        if (std::max(std::abs(static_cast<int>(w.fine_col) - col),
                     std::abs(static_cast<int>(w.fine_row) - row)) > radius)
            continue;
        if (!attitude_passes(w)) continue;   // cowed civilian looks away
        ev.witnesses.push_back(static_cast<std::uint32_t>(i) + 1);
        // 0x723AC0 addWitness: each add grows the case value by a quarter.
        ev.suspicion += ev.suspicion / 4;
    }
    // Stealth shedding then the cap (0x4DB700 tail): drop
    // nWitness*stealth/64 witnesses, then keep removing while more than 4
    // remain — BOTH at random (`list[rand % n]`), and every removal cuts
    // the value by a fifth (0x723BB0 `+0x24 += +0x24 / -5`). The trim used
    // to pop the last-swept witnesses with no value effect.
    const auto remove_random = [&] {
        ev.witnesses.erase(ev.witnesses.begin() +
                           static_cast<std::ptrdiff_t>(rng.below(
                               static_cast<std::uint32_t>(ev.witnesses.size()))));
        ev.suspicion += ev.suspicion / -5;
    };
    if (!ev.witnesses.empty()) {
        int shed = static_cast<int>(ev.witnesses.size()) *
                   static_cast<int>(perp.stealth) / 64;
        for (; shed > 0 && !ev.witnesses.empty(); --shed) remove_random();
        while (ev.witnesses.size() > 4) remove_random();
    }

    // Witnessed crimes broadcast the immediate alert (0x7224D0) so nearby
    // constables converge on the perpetrator. NOTE: the wanted flag is NOT
    // set at filing (04 §11.4) — the alert response IS the caught-in-the-act
    // channel (constables arrest crime-scene subjects directly).
    if (!ev.witnesses.empty()) {
        CrimeAlert al;
        al.col = col;
        al.row = row;
        al.perp_index1 = perp1;
        alerts_.push_back(al);
    }

    ++filed_since_tick_;
    if (!ev.witnesses.empty()) ++witnessed_since_tick_;
    JUS_TRACE("jus: filed #%u kind %d at (%u,%u) witnesses %zu suspect "
              "tag-%u g%d",
              ev.serial, order_type, col, row, ev.witnesses.size(),
              perp.raw_tag, perp.gang);
    crimes_.push_back(std::move(ev));
    return crimes_.back().serial;
}

bool JusticeSystem::assign_investigator(std::uint32_t serial, int skill) {
    CrimeEvent* c = find_by_serial(serial);
    if (!c || c->state != CrimeState::Pending) return false;
    c->state = CrimeState::Investigating;
    c->investigator_skill = skill < 0 ? 0 : (skill > 255 ? 255 : skill);
    const data::CrimeRow rowdef = row_for(c->order_type);
    c->investigation_weeks =
        rowdef.investigation > 0 ? rowdef.investigation : 4;
    return true;
}

void JusticeSystem::mark_suspect_captured(std::uint32_t suspect_index1) {
    // Custody insert solves open crimes naming this suspect — including
    // duplicate crimes naming the same person (0x578A30 cross-match).
    // 0x40829C's callers book the type-9 press record first: the
    // person's lowest-state crime (0x578A30 / 0x4F7FC0, police docket, then
    // FBI when the police have none), once per person this week (0x438C80).
    {
        const CrimeEvent* best = nullptr;
        for (const std::uint8_t owner : {std::uint8_t{0}, std::uint8_t{1}}) {
            for (const CrimeEvent& c : crimes_) {
                if (c.owner != owner) continue;
                if (std::find(c.suspects.begin(), c.suspects.end(),
                              suspect_index1) == c.suspects.end())
                    continue;
                if (!best || static_cast<int>(c.state) < static_cast<int>(best->state))
                    best = &c;
            }
            if (best) break;
        }
        const bool booked = std::any_of(
            news_arrests_.begin(), news_arrests_.end(),
            [&](const NewsArrest& a) { return a.person_index1 == suspect_index1; });
        if (best && !booked) news_arrests_.push_back({suspect_index1, best->serial});
    }
    int solved = 0;
    for (CrimeEvent& c : crimes_) {
        if (c.state != CrimeState::Pending &&
            c.state != CrimeState::Investigating)
            continue;
        for (std::uint32_t s1 : c.suspects) {
            if (s1 == suspect_index1) {
                c.state = CrimeState::Solved;
                ++solved;
                JUS_TRACE("jus: captured suspect idx1=%u solves crime #%u",
                          suspect_index1, c.serial);
                break;
            }
        }
    }
    if (solved == 0)
        JUS_TRACE("jus: captured suspect idx1=%u names NO open crime",
                  suspect_index1);
}

int JusticeSystem::open_crimes_against(int gang) const {
    int n = 0;
    for (const CrimeEvent& c : crimes_)
        if (c.gang == gang &&
            (c.state == CrimeState::Pending ||
             c.state == CrimeState::Investigating ||
             c.state == CrimeState::Solved || c.state == CrimeState::InCourt))
            ++n;
    return n;
}

// ---- weekly sub-passes -----------------------------------------------------

// 04 §4 step 2: crime favor blends toward the dept channel — the conduit
// police-chief bribes use to bleed into individual cases. The dept favor
// itself RISES with the gang's live docket ("raised by police pressure",
// 04 §9 — the exact writer is an open question §13.1; staged: +1 per 3
// open crimes per week, capped 255) and falls only through chief bribes.
void JusticeSystem::favor_blend() {
    for (int g = 0; g < 4; ++g) {
        const int pressure = open_crimes_against(g) / 3;
        if (pressure > 0) {
            int v = dept_favor_[static_cast<std::size_t>(g)] +
                    (pressure > 4 ? 4 : pressure);
            if (v > 255) v = 255;
            dept_favor_[static_cast<std::size_t>(g)] =
                static_cast<std::int16_t>(v);
        }
    }
    for (CrimeEvent& c : crimes_)
        for (int g = 0; g < 4; ++g)
            c.favor[static_cast<std::size_t>(g)] = static_cast<std::int16_t>(
                (3 * c.favor[static_cast<std::size_t>(g)] +
                 dept_favor_[static_cast<std::size_t>(g)]) /
                4);
}

// 04 §4 step 6 / §8 step 4 (shared shape): prisoners held at the stations.
//   not wanted        -> release home (gang HQ if gang, else stay put)
//   wanted, live case -> hold
//   wanted, no case   -> clear wanted+arrested, release
//   wanted accountants (tag 26) are always held and, while their evasion
//   ring holds a positive slot, draw a fresh pre-solved row-37 filing on
//   the police docket every week.
void JusticeSystem::prisoner_pass(EntityStore& entities,
                                  std::vector<GangDef>* gangs,
                                  JusticeWeekly& out) {
    auto& all = entities.all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.custody) continue;
        if (e.convicted) continue;   // jailed list: awaiting world removal
        const std::uint32_t idx1 = static_cast<std::uint32_t>(i) + 1;
        // (04 §4 step 6): the held lawyer's +0xEC / accountant's
        // +0xAC list head is zeroed — their vehicle lists ('s
        // Entity::lt_vehicles) are orphaned while in the cells.
        if (e.raw_tag == 27 || e.raw_tag == 26) e.lt_vehicles = {};

        const auto release_home = [&] {
            e.custody = false;
            e.arrested = false;
            e.escort_officer = 0;
            if (gangs && e.gang >= 0 &&
                static_cast<std::size_t>(e.gang) < gangs->size()) {
                const GangDef& gd = (*gangs)[static_cast<std::size_t>(e.gang)];
                if (gd.hq_col >= 0) {
                    e.fine_col = static_cast<std::uint16_t>(gd.hq_col);
                    e.fine_row = static_cast<std::uint16_t>(gd.hq_row);
                }
            }
            ++out.releases;
        };

        if (!e.wanted) {
            JUS_TRACE("jus: prisoner idx1=%u tag-%u released (not wanted)",
                      idx1, e.raw_tag);
            release_home();
            continue;
        }
        // (0x56D5E0 L552-605): an ACCOUNTANT prisoner (tag 26) has his
        // own branch. Wanted, he is HELD — never the generic "no naming
        // crime" release below — and while any slot of his evasion ring is
        // positive (0x4BF140) a FRESH tax-evasion crime (row 37) is filed
        // EVERY week (no already-filed check in retail): police docket,
        // pre-solved (state 4), value = Crime[37].suspicion x his positive
        // slots (0x4BF160), at his gang's HQ (else his own cell). The old
        // filing counted the gang's positive LEDGER lanes x 25 — an honest
        // gang's accountant was charged just because the gang earned.
        if (e.raw_tag == 26) {
            const int weeks = evasion_weeks(e);
            if (weeks > 0) {
                CrimeEvent tc;
                tc.serial = next_serial_++;
                tc.order_type = 37;
                tc.state = CrimeState::Solved;   // filed pre-solved
                tc.owner = 0;
                tc.suspicion = row_for(37).suspicion * weeks;
                tc.grace = 1;
                tc.gang = e.gang >= 0 ? e.gang : 15;
                tc.col = e.fine_col;
                tc.row = e.fine_row;
                if (gangs && e.gang >= 0 &&
                    static_cast<std::size_t>(e.gang) < gangs->size()) {
                    const GangDef& gd =
                        (*gangs)[static_cast<std::size_t>(e.gang)];
                    if (gd.hq_col >= 0) {
                        tc.col = static_cast<std::uint16_t>(gd.hq_col);
                        tc.row = static_cast<std::uint16_t>(gd.hq_row);
                    }
                }
                tc.suspects.push_back(idx1);
                crimes_.push_back(std::move(tc));
                ++out.tax_filings;
            }
            continue;   // held
        }
        // Wanted: hold while a live crime still names them.
        bool named = false;
        for (const CrimeEvent& c : crimes_) {
            if (c.state == CrimeState::Deleting) continue;
            for (std::uint32_t s1 : c.suspects)
                if (s1 == idx1) { named = true; break; }
            if (named) break;
        }
        if (!named) {
            JUS_TRACE("jus: prisoner idx1=%u tag-%u released (no naming "
                      "crime)",
                      idx1, e.raw_tag);
            e.wanted = false;
            release_home();
            continue;
        }
        // Hold: stays in custody (re-placed at the HQ in the original).
    }
}

// The 0x576B30 / 0x578500 detective draw (justice.h).
std::size_t pick_detective(const std::vector<std::size_t>& pool, std::size_t from,
                           const std::vector<Entity>& all, int gang) {
    const int R = 128;   // the department's resistance (reduction, see header)
    std::size_t best = pool.size();
    int best_score = 0;
    for (std::size_t k = from; k < pool.size(); ++k) {
        if (pool[k] >= all.size()) continue;
        const Entity& o = all[pool[k]];
        int res = 128;
        if (gang >= 0 && gang < 4) {
            const auto g = static_cast<std::size_t>(gang);
            res = (static_cast<int>(o.attitude_hostility[g]) -
                   static_cast<int>(o.attitude_fear[g]) + 256) >> 1;
        }
        const int sc = std::abs(R - res) + std::abs(R - static_cast<int>(o.police_stats[0]));
        if (best == pool.size() || sc < best_score) {
            best = k;
            best_score = sc;
        }
    }
    return best;
}

// 0x724AD0 CrimeEvent_SquealCheck: each ARRESTED suspect talks when the
// interrogator skill (the detective's +0x70 >> 3, default 16:
// the officer pick_detective drew) plus Constants #123 beats
// loyalty>>3. On talk every non-arrested suspect is flagged wanted.
// Returns false when nothing NEW was issued.
bool JusticeSystem::squeal_check(CrimeEvent& c, EntityStore& entities) {
    auto& all = entities.all_mutable();
    const int add = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCourtSquealAdd, 0));
    const int skill =
        c.investigator_skill >= 0 ? (c.investigator_skill >> 3) : 16;
    bool talked = false;
    for (std::uint32_t s1 : c.suspects) {
        if (s1 == 0 || s1 > all.size()) continue;
        const Entity& s = all[s1 - 1];
        if (!s.alive || !(s.arrested || s.custody)) continue;
        if (skill + add > (s.loyalty >> 3)) { talked = true; break; }
    }
    if (!talked) return false;
    bool anything_new = false;
    for (std::uint32_t s1 : c.suspects) {
        if (s1 == 0 || s1 > all.size()) continue;
        Entity& s = all[s1 - 1];
        if (!s.alive || s.arrested || s.custody) continue;
        if (!s.wanted) anything_new = true;
        s.wanted = true;
    }
    return anything_new;
}

// 0x723FC0 CrimeEvent_CourtPipeline (docket-pass service for states 2/4/5).
void JusticeSystem::court_pipeline(CrimeEvent& c, EntityStore& entities,
                                   IRng& rng, JusticeWeekly& out) {
    auto& all = entities.all_mutable();

    // Prune dead/invalid suspect refs (0x724770 shape).
    c.suspects.erase(std::remove_if(c.suspects.begin(), c.suspects.end(),
                                    [&](std::uint32_t s1) {
                                        return s1 == 0 || s1 > all.size() ||
                                               !all[s1 - 1].alive;
                                    }),
                     c.suspects.end());

    // No suspects left -> "Dropped a crime event, no perps".
    if (c.suspects.empty() && c.state != CrimeState::Concluded &&
        c.state != CrimeState::Dropped) {
        JUS_TRACE("jus: crime #%u dropped, no perps", c.serial);
        c.state = CrimeState::Dropped;
        c.grace = 1;
        ++out.dropped;
        return;
    }

    const auto refund_and_drop = [&] {
        // Suspicion refund: every gang suspect gets value/2 back (04 §5).
        for (std::uint32_t s1 : c.suspects) {
            if (s1 == 0 || s1 > all.size()) continue;
            Entity& s = all[s1 - 1];
            if (s.gang >= 0)
                s.suspicion =
                    static_cast<std::int16_t>(s.suspicion + c.suspicion / 2);
        }
        c.state = CrimeState::Dropped;
        c.grace = 1;
        ++out.dropped;
    };

    switch (c.state) {
        case CrimeState::Investigating: {
            // Investigator missing/dead -> pending again (04 §5 state 2).
            if (c.investigator_skill < 0) {
                c.state = CrimeState::Pending;
                break;
            }
            // Detail work (0x580360): captured suspects solve the case;
            // the investigation budget runs out -> dropped.
            bool captured = false;
            for (std::uint32_t s1 : c.suspects)
                if (s1 > 0 && s1 <= all.size() &&
                    (all[s1 - 1].arrested || all[s1 - 1].custody))
                    captured = true;
            if (captured) {
                c.state = CrimeState::Solved;
                break;
            }
            if (--c.investigation_weeks <= 0) {
                // "Dropped a crime event, investigation out of time."
                c.state = CrimeState::Dropped;
                c.grace = 1;
                c.investigator_skill = -1;
                ++out.dropped;
            }
            break;
        }
        case CrimeState::Dropped:
            c.grace = 1;
            break;
        case CrimeState::Solved: {
            // Seat jurors up to 12 from the civilian pool (RNG picks; skip
            // persons already seated on another live case). When the pool
            // runs dry the DEFAULT JUROR fills the remaining seats
            // (dword_7BFF90 fallback — sentinel index 0, favor 0).
            if (static_cast<int>(c.jurors.size()) < kJurorTarget) {
                std::vector<std::uint32_t> pool;
                for (std::size_t i = 0; i < all.size(); ++i) {
                    const Entity& p = all[i];
                    if (p.kind != EntityKind::Person || !p.alive ||
                        p.raw_tag != 16 || p.custody)
                        continue;
                    const std::uint32_t idx1 = static_cast<std::uint32_t>(i) + 1;
                    bool busy = false;
                    for (const CrimeEvent& o : crimes_) {
                        if (&o == &c) continue;
                        if (o.state != CrimeState::Solved &&
                            o.state != CrimeState::InCourt)
                            continue;
                        for (std::uint32_t j : o.jurors)
                            if (j != 0 && j == idx1) { busy = true; break; }
                        if (busy) break;
                    }
                    if (!busy &&
                        std::find(c.jurors.begin(), c.jurors.end(), idx1) ==
                            c.jurors.end())
                        pool.push_back(idx1);
                }
                while (static_cast<int>(c.jurors.size()) < kJurorTarget &&
                       !pool.empty()) {
                    const std::size_t pick = rng.below(
                        static_cast<std::uint32_t>(pool.size()));
                    c.jurors.push_back(pool[pick]);
                    pool.erase(pool.begin() +
                               static_cast<std::ptrdiff_t>(pick));
                }
                while (static_cast<int>(c.jurors.size()) < kJurorTarget)
                    c.jurors.push_back(0);   // default juror
            }
            if (static_cast<int>(c.jurors.size()) < kJurorTarget) {
                JUS_TRACE("jus: crime #%u solved, jury short (%zu/12)",
                          c.serial, c.jurors.size());
                break;
            }

            // 12 seated: every suspect goes wanted; need >= 1 arrested to
            // open court, plus a judge and a prosecuting attorney.
            int arrested = 0;
            for (std::uint32_t s1 : c.suspects) {
                if (s1 == 0 || s1 > all.size()) continue;
                Entity& s = all[s1 - 1];
                s.wanted = true;
                if (s.arrested || s.custody) ++arrested;
            }
            if (arrested == 0) {   // "...couldn't arrest anyone"
                JUS_TRACE("jus: crime #%u dropped, couldn't arrest anyone",
                          c.serial);
                refund_and_drop();
                break;
            }
            // Least-loaded judge (tag 21) / attorney (tag 22) picks — load
            // = live court crimes naming them (the +0x70 caseload dwords).
            const auto least_loaded = [&](std::uint8_t tag) -> std::uint32_t {
                std::uint32_t best = 0;
                int best_load = 1 << 30;
                for (std::size_t i = 0; i < all.size(); ++i) {
                    const Entity& p = all[i];
                    if (p.kind != EntityKind::Person || !p.alive ||
                        p.raw_tag != tag)
                        continue;
                    const std::uint32_t idx1 = static_cast<std::uint32_t>(i) + 1;
                    int load = 0;
                    for (const CrimeEvent& o : crimes_)
                        if (o.state == CrimeState::InCourt &&
                            (o.judge_index1 == idx1 ||
                             o.attorney_index1 == idx1))
                            ++load;
                    if (load < best_load) { best_load = load; best = idx1; }
                }
                return best;
            };
            c.judge_index1 = least_loaded(21);
            c.attorney_index1 = least_loaded(22);
            if (c.judge_index1 == 0 || c.attorney_index1 == 0) {
                // "...no judges/attourneys available"
                JUS_TRACE("jus: crime #%u dropped, no %s available", c.serial,
                          c.judge_index1 == 0 ? "judges" : "attorneys");
                refund_and_drop();
                break;
            }
            JUS_TRACE("jus: crime #%u gone to court (arrested %d, judge "
                      "idx1=%u, attorney idx1=%u)",
                      c.serial, arrested, c.judge_index1, c.attorney_index1);
            c.state = CrimeState::InCourt;   // "Crime event has gone to court"
            // Docket pressure: opening court raises the seated officials'
            // hostility toward the charged gang (the favor channel's riser;
            // bribes are the counter-play — 04 §9 heat summary).
            if (c.gang >= 0 && c.gang < 4) {
                Entity& judge = all[c.judge_index1 - 1];
                favor_adjust(judge, c.gang, c.suspicion / 8 + 4);
                for (std::uint32_t j1 : c.jurors)
                    if (j1 > 0 && j1 <= all.size())
                        favor_adjust(all[j1 - 1], c.gang,
                                     c.suspicion / 16 + 2);
            }
            ++out.to_court;
            break;
        }
        case CrimeState::InCourt: {
            // Re-resolve judge/attorney if lost; the case-record existence
            // check lives in the sync pass (the record is created there in
            // the same weekly the crime is promoted).
            const auto live = [&](std::uint32_t idx1) {
                return idx1 > 0 && idx1 <= all.size() && all[idx1 - 1].alive;
            };
            if (!live(c.judge_index1)) c.judge_index1 = 0;
            if (!live(c.attorney_index1)) c.attorney_index1 = 0;
            break;
        }
        default:
            break;
    }
}

// 04 §4 step 9 / §8 step 5: the crime docket pass for one owner.
void JusticeSystem::docket_pass(EntityStore& entities, std::uint8_t owner,
                                JusticeWeekly& out, IRng& rng) {
    auto& all = entities.all_mutable();

    // Dedupe pending crimes: same kind, same cell, same suspect set.
    for (std::size_t i = 0; i < crimes_.size(); ++i) {
        CrimeEvent& a = crimes_[i];
        if (a.owner != owner || a.state != CrimeState::Pending) continue;
        for (std::size_t j = i + 1; j < crimes_.size(); ++j) {
            CrimeEvent& b = crimes_[j];
            if (b.owner != owner || b.state != CrimeState::Pending) continue;
            if (b.order_type != a.order_type || b.col != a.col ||
                b.row != a.row || b.suspects != a.suspects)
                continue;
            b.state = CrimeState::Deleting;   // "Duplicate crime deleted"
            b.cop_victim = false;             // dupes don't own the counter
        }
    }

    for (CrimeEvent& c : crimes_) {
        if (c.owner != owner) continue;
        switch (c.state) {
            case CrimeState::Pending:
                if (c.decay != 0) --c.decay;   // 0x723DA0 head
                court_pipeline(c, entities, rng, out);
                break;
            case CrimeState::Dropped:
                // Grace ONLY ticks here (04 §11.3): -1/week, delete at 0.
                if (c.grace > 0) { --c.grace; break; }
                c.state = CrimeState::Deleting;   // "Crime deleted"
                break;
            case CrimeState::Deleting:
                break;
            default:   // Investigating / Solved / InCourt / Concluded
                if (c.decay != 0) --c.decay;   // 0x723DA0 head
                court_pipeline(c, entities, rng, out);
                break;
        }
    }

    // Physical erase of Deleting records; kind-26 crimes with a police
    // victim give every suspect their cop-killer decrement back — on the
    // POLICE docket only (0x56D5E0 L915-933; the FBI docket's delete in
    // 0x4F4340 has no such step). A zero count stays 0.
    for (CrimeEvent& c : crimes_) {
        if (c.owner != owner || c.state != CrimeState::Deleting) continue;
        if (owner == 0 && c.cop_victim && c.order_type == 26)
            for (std::uint32_t s1 : c.suspects)
                if (s1 > 0 && s1 <= all.size()) cop_kills_sub1(all[s1 - 1]);
    }
    crimes_.erase(std::remove_if(crimes_.begin(), crimes_.end(),
                                 [owner](const CrimeEvent& c) {
                                     return c.owner == owner &&
                                            c.state == CrimeState::Deleting;
                                 }),
                  crimes_.end());
}

// The FBI gang-suspicion engine 0x4F5860 (functions/04f/004F5860.txt;
// called once per gang from 0x65FA00 L485-488, after the four finance cores):
//   factor = AI ? (opp == 2 ? 14 : 10) : (opp == 0 ? 16 : opp == 2 ? 8 : 10)
//   base   = factor * legal(+0x4F0) / 10, floor 100
//   v2     = retained accountant's +0x80 (AI) or 2*+0x80/3 (human); 0 -> 1
//   rise   = (i64)(((double)(illegal(+0x4F4) / base) - (v2*0.12 + 9.88))*2.0)
// clamped 0..255 (the three doubles are exactly 0.12 / 9.88 / 2.0 at
// 0x77F3E0/E8/F0; __ftol truncates toward zero); the GangCommand's +0x7C word
// takes the rise capped at 255, and above 200 it arms the op record
// {18, Crime[18].suspicion} (city+0x1944) over any weaker op. fbi+0x190 =
// the rise. A negative illegal lane zeroes the pressure and adds nothing.
// The gang must stand (the command's alive gate) — inactive gangs are left
// untouched.
void JusticeSystem::fbi_gang_suspicion_weekly(std::vector<GangDef>& gangs,
                                              const std::vector<GangLedger>& week,
                                              const EntityStore& entities,
                                              int opponents) {
    const auto& all = entities.all();
    const int op18 = row_for(18).suspicion;
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        GangDef& gd = gangs[g];
        if (!gd.active) continue;
        const bool ai = !gd.human;   // 0x407AF4 = the city+1532+g AI byte
        int factor = 10;
        if (ai) {
            if (opponents == 2) factor = 14;
        } else if (opponents == 0) {
            factor = 16;
        } else if (opponents == 2) {
            factor = 8;
        }
        const std::int64_t legal = g < week.size() ? week[g].legal_income : 0;
        const std::int64_t illegal =
            g < week.size() ? week[g].illegal_income : 0;
        if (illegal < 0) {
            fbi_.pressure[g] = 0;
            continue;
        }
        std::int64_t base = factor * legal / 10;
        if (base < 100) base = 100;
        int v2 = 0;
        const std::uint32_t a1 = gd.accountant_index1;
        if (a1 > 0 && a1 <= all.size() && all[a1 - 1].alive &&
            all[a1 - 1].gang == static_cast<int>(g)) {
            // +0x80 = the recode's accountant skill proxy (Entity::stealth,
            // the same byte the levy skim reads).
            const int skill = all[a1 - 1].stealth;
            v2 = ai ? skill : 2 * skill / 3;
        }
        if (v2 == 0) v2 = 1;
        const double r =
            (static_cast<double>(illegal / base) -
             (static_cast<double>(v2) * 0.12 + 9.88)) *
            2.0;
        std::int64_t rise = static_cast<std::int64_t>(r);
        if (rise < 0) rise = 0;
        if (rise > 255) rise = 255;
        const std::int64_t word = gd.fbi_suspicion + rise;
        gd.fbi_suspicion = static_cast<std::int16_t>(word <= 255 ? word : 255);
        if (gd.fbi_suspicion > 200 && fbi_.ops[g].value < op18) {
            // "FBI suspicion high enough for prosecution of gang %d"
            fbi_.ops[g].kind = 18;
            fbi_.ops[g].value = op18;
        }
        fbi_.pressure[g] = static_cast<std::int32_t>(rise);
    }
}

// 0x4F5AE0 FBI_PlanWeeklyRaids: op-record consumption (leader arrests),
// accountant flagging, docket dispatch (investigations), street flagging.
void JusticeSystem::fbi_weekly_plan(EntityStore& entities,
                                    std::vector<GangDef>* gangs,
                                    JusticeWeekly& out, IRng& rng) {
    auto& all = entities.all_mutable();
    const std::size_t gang_n = gangs ? gangs->size() : 0;

    // Steps 1-2 run per gang under the GangCommand gate (0x4F5AE0 L95-148:
    // the command alive and not arrested — the recode's command person is
    // the gang's tag-31 leader, alive and at large).
    for (std::size_t g = 0; g < gang_n && g < 4; ++g) {
        std::uint32_t boss1 = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive) continue;
            if (e.gang != static_cast<int>(g) || e.raw_tag != 31) continue;
            if (e.arrested || e.custody) continue;
            boss1 = static_cast<std::uint32_t>(i) + 1;
            break;
        }
        if (boss1 == 0) continue;
        const GangDef& gd = (*gangs)[g];

        // 1. Leader arrest op — an armed record whose order row carries a
        // sentence weight is consumed as a pre-solved FBI raid on the boss
        // ("Organised a raid to arrest gang leader %d for %s"); consumption
        // zeroes the whole record (kind AND value, 0x4F5AE0 L128-129).
        FbiOpRecord& rec = fbi_.ops[g];
        if (rec.value > 0 && row_for(rec.kind).sentence > 0) {
            CrimeEvent ev;
            ev.serial = next_serial_++;
            ev.order_type = rec.kind;
            ev.state = CrimeState::Solved;   // pre-solved
            ev.owner = 1;                    // FBI docket
            ev.suspicion = rec.value;
            ev.grace = 1;
            ev.gang = static_cast<int>(g);
            ev.col = static_cast<std::uint16_t>(
                gd.hq_col >= 0 ? gd.hq_col : all[boss1 - 1].fine_col);
            ev.row = static_cast<std::uint16_t>(
                gd.hq_row >= 0 ? gd.hq_row : all[boss1 - 1].fine_row);
            ev.suspects.push_back(boss1);
            all[boss1 - 1].wanted = true;
            crimes_.push_back(std::move(ev));
            rec = FbiOpRecord{};   // op consumed
            ++out.fbi_ops_consumed;
        }

        // 2. Accountant flag (0x4F5AE0 L137-147): the RETAINED
        // accountant (+0x488) is flagged wanted ("Flagging accountant %d for
        // arrest") when `Crime[37].suspicion x evasion_weeks(acct) + zeal >
        // (acct+0x80 >> 1) + 150` — his 16-week ring of levy skims against
        // his skill (+0x80 = the Entity::stealth proxy). The old pass here
        // was a ledger-ratio roll misattributed to 0x4F6220 (which is the
        // FBI laundering/fencing raid).
        const std::uint32_t a1 = gd.accountant_index1;
        if (a1 > 0 && a1 <= all.size() && all[a1 - 1].alive &&
            all[a1 - 1].gang == static_cast<int>(g)) {
            Entity& acct = all[a1 - 1];
            const int evidence = row_for(37).suspicion * evasion_weeks(acct) +
                                 static_cast<int>(fbi_.zeal);
            if (evidence > (static_cast<int>(acct.stealth) >> 1) + 150 &&
                !acct.wanted) {
                acct.wanted = true;
                ++out.street_wanted;
            }
        }
    }

    // 3. Docket dispatch (FBI crimes, unassigned): pending street crimes
    // (kind < 44) open an investigation when `value + zeal + (rand&0x1F) -
    // 255 > 0` (0x4F5AE0 L173-176 — the ZEAL byte fbi+0x04, not the
    // per-gang pressure, which only the kind >= 44 racket branch reads:
    // `value + zeal + pressure[mgrGang] > mgr+0xB5 + mgr+0xAF + 180` against
    // the tag-28 manager of the crime cell, which must be an illegal-
    // premises cell (vt+0x20 GetType == 2). That gate keeps the
    // laundering/fencing rows 0x3B/0x3C — filed on LEGAL fronts, types 3/9
    // — out of the branch; its live inputs are the 0x4F7750 racket events
    // (World::report_premises_to_fbi, rows 45..58 at an illegal
    // premises). The branch draws NO random number. Both branches open the
    // investigation through 0x4F6BC0 (the recode's stand-in: state 2,
    // interrogation skill 128, the Crime.xtx week budget; retail draws a
    // pool agent into a 0xC8 detail and leaves the crime pending when the
    // pool is empty). Solved/court crimes keep their suspects on the wanted
    // rolls (the raid squads flag every occupant — folded to suspects); the
    // state-4 raid arm for the racket rows is World::run_police_raids.
    const auto open_investigation = [&](CrimeEvent& c) {
        c.state = CrimeState::Investigating;
        c.investigator_skill = 128;   // FBI agent interrogators
        const data::CrimeRow rowdef = row_for(c.order_type);
        c.investigation_weeks =
            rowdef.investigation > 0 ? rowdef.investigation : 4;
    };
    for (CrimeEvent& c : crimes_) {
        if (c.owner != 1) continue;
        if (c.state == CrimeState::Pending && c.investigator_skill < 0 &&
            c.order_type < 44) {
            if (c.suspicion + static_cast<int>(fbi_.zeal) +
                    static_cast<int>(rng.below(32)) >
                255)
                open_investigation(c);
        } else if (c.state == CrimeState::Pending &&
                   c.investigator_skill < 0 && grid_) {
            // The kind >= 44 racket branch (0x4F5AE0 L178-197).
            // The crime cell must be an illegal premises (vt+0x20 == 2 —
            // the recode's premises-bearing cell) whose occupier (vt+0xA8 =
            // the stationed runner) is a tag-28 manager; then
            //   value + zeal + pressure[mgr+0x84 & 0x1F]
            //       > mgr+0xB5 Organisation + mgr+0xAF Business + 180.
            const Cell* cell = grid_->at(c.col, c.row);
            if (!cell || !cell->premises || cell->premises->ill_type > 14)
                continue;
            if (cell->runner_entity == 0 || cell->runner_entity > all.size())
                continue;
            const Entity& mgr = all[cell->runner_entity - 1];
            if (!mgr.alive || mgr.raw_tag != 28) continue;
            const int mg = mgr.gang;
            const int press =
                (mg >= 0 && mg < 4) ? fbi_.pressure[static_cast<std::size_t>(mg)]
                                    : 0;
            if (c.suspicion + static_cast<int>(fbi_.zeal) + press >
                static_cast<int>(mgr.organisation) +
                    static_cast<int>(mgr.business) + 180)
                open_investigation(c);
        }
        if (c.state == CrimeState::Solved || c.state == CrimeState::InCourt)
            for (std::uint32_t s1 : c.suspects)
                if (s1 > 0 && s1 <= all.size()) all[s1 - 1].wanted = true;
    }

    // 4. Street flagging: >10 cop-kills = arrest-on-sight (person flag
    // 0x20); else suspicion beats 200 + rng%64 -> wanted (04 §8 step 4).
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.gang < 0 || !is_gang_rank(e)) continue;
        if ((e.cop_kills & 0x1F) > 10) {   // the +0xA0 low-5 count
            if (!e.arrest_on_sight) {
                e.arrest_on_sight = true;
                ++out.street_wanted;
            }
        } else if (!e.wanted &&
                   static_cast<int>(rng.below(64)) + 200 < e.suspicion) {
            e.wanted = true;
            ++out.street_wanted;
        }
    }
}

// 0x484670 CourtCase_VerdictRoll — the exact inequality (04 §6.4):
//   caseStrength = judgeSkill + judgeFavor[g] + 2*(ceil(jurySum/n) + value)
//   defence      = retained attorney skill, else rng%40 + 80
//   guilty      <=> CASE_FOR * (defence/2 + 255 + rng%66)
//                 < CASE_AGAINST * caseStrength
int JusticeSystem::verdict_roll(CourtCase& cc, CrimeEvent& crime,
                                EntityStore& entities,
                                std::vector<GangDef>* gangs, IRng& rng) {
    auto& all = entities.all_mutable();
    if (crime.suspects.empty() || crime.state == CrimeState::Dropped) return 3;
    const std::uint32_t first1 = crime.suspects.front();
    if (first1 == 0 || first1 > all.size()) return 3;
    int g = all[first1 - 1].gang;
    if (g < 0 || g > 3) g = (crime.gang >= 0 && crime.gang < 4) ? crime.gang : 0;

    if (crime.jurors.empty()) return 3;
    int jury_sum = 0;
    for (std::uint32_t j1 : crime.jurors)
        if (j1 > 0 && j1 <= all.size()) jury_sum += favor_of(all[j1 - 1], g);
    const int n = static_cast<int>(crime.jurors.size());
    const int jury_avg = (jury_sum + n - 1) / n;   // ceil

    if (crime.judge_index1 == 0 || crime.judge_index1 > all.size() ||
        !all[crime.judge_index1 - 1].alive) {
        // (Re)pick the least-loaded judge; none -> void.
        std::uint32_t best = 0;
        int best_load = 1 << 30;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& p = all[i];
            if (p.kind != EntityKind::Person || !p.alive || p.raw_tag != 21)
                continue;
            const std::uint32_t idx1 = static_cast<std::uint32_t>(i) + 1;
            int load = 0;
            for (const CrimeEvent& o : crimes_)
                if (o.state == CrimeState::InCourt && o.judge_index1 == idx1)
                    ++load;
            if (load < best_load) { best_load = load; best = idx1; }
        }
        crime.judge_index1 = best;
        if (best == 0) return 3;
    }
    // The roll's officer is the
    // case's PROSECUTING ATTORNEY (case+52, the tag-22 official) — retail
    // 0x484670 reads ITS +0x70 skill byte @0x48476E and ITS favor channel;
    // the old §6.4 transcription labelled that read "judge.skill". The
    // judge plays no part in the roll itself (his +0x70 block is the
    // per-gang caseload the assignment bumps). A missing attorney is
    // (re)picked at roll time (retail seeds the pick (jurySum+n-1)%n and
    // bumps the +0x74 caseload; the recode keeps its least-loaded re-pick
    // shape — the same observable class), void when the pool is empty.
    if (crime.attorney_index1 == 0 || crime.attorney_index1 > all.size() ||
        !all[crime.attorney_index1 - 1].alive) {
        std::uint32_t best = 0;
        int best_load = 1 << 30;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& p = all[i];
            if (p.kind != EntityKind::Person || !p.alive || p.raw_tag != 22)
                continue;
            const std::uint32_t idx1 = static_cast<std::uint32_t>(i) + 1;
            int load = 0;
            for (const CrimeEvent& o : crimes_)
                if (o.state == CrimeState::InCourt &&
                    o.attorney_index1 == idx1)
                    ++load;
            if (load < best_load) { best_load = load; best = idx1; }
        }
        crime.attorney_index1 = best;
        if (best == 0) return 3;
    }
    const Entity& pros = all[crime.attorney_index1 - 1];
    // The authored/minted prosecutor skill (+0x70) rides Entity::stealth
    // for tag-22 officials (s22 authors 140..253; minted 128+rng%128;
    // the 128 field default = a neutral mid-skill for legacy-save
    // officials that predate the seeding).
    const int pros_skill = static_cast<int>(pros.stealth);
    const int pros_favor = favor_of(pros, g);
    const int case_strength =
        pros_skill + pros_favor + 2 * (jury_avg + crime.suspicion);

    // Defence (0x484670 L60-83): the gang's retained lawyer
    // (gang+0x48C) defends with HIS +0x80 skill byte (the recode's
    // Entity::stealth proxy, as for the accountant); only a gang without
    // one draws hired counsel rand%40 + 80 — the draw happens in that branch
    // alone, before the rand%66. (Was: the draw always ran, and a lawyer's
    // skill was the official_skill id hash.)
    int defence = -1;
    if (gangs && g >= 0 && static_cast<std::size_t>(g) < gangs->size()) {
        const std::uint32_t att1 = (*gangs)[static_cast<std::size_t>(g)]
                                       .attorney_index1;
        if (att1 > 0 && att1 <= all.size() && all[att1 - 1].alive)
            defence = all[att1 - 1].stealth;
    }
    if (defence < 0) defence = static_cast<int>(rng.below(40)) + 80;

    const int case_for = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCaseForMult, 1));
    const int case_against = static_cast<int>(data::constant_or(
        constants_, data::GameConstants::kCaseAgainstMult, 1));
    const bool guilty =
        case_for * ((defence >> 1) + static_cast<int>(rng.below(66)) + 255) <
        case_against * case_strength;
    (void)cc;
    return guilty ? 2 : 1;
}

// 0x4849C0 CourtCase_Delete: the convicts named by the case are PERMANENTLY
// removed from the world (jailed-list members with the convicted marker).
// A cleared jail_weeks (the app's bail action) rescues them: released home.
void JusticeSystem::case_delete(CourtCase& cc, EntityStore& entities,
                                JusticeWeekly& out) {
    CrimeEvent* crime = find_by_serial(cc.crime_serial);
    if (!crime) return;
    auto& all = entities.all_mutable();
    for (std::uint32_t s1 : crime->suspects) {
        if (s1 == 0 || s1 > all.size()) continue;
        Entity& s = all[s1 - 1];
        if (!s.alive || !s.custody || !s.convicted) continue;
        if (s.jail_weeks > 0) {
            // Conviction is for ever: the person vanishes from the world.
            s.alive = false;
            s.custody = false;
            s.convicted = false;
            s.jail_weeks = 0;
            s.wanted = false;
            s.arrested = false;
            ++out.removed;
        } else {
            // Bailed out between verdict and removal: released home.
            s.custody = false;
            s.convicted = false;
            s.arrested = false;
            s.wanted = false;
            ++out.releases;
        }
    }
}

// 0x484CF0 Police_WeeklyWantedRebuild + 0x485030 CourtCase_StateMachineStep:
// first step every case, then sync case records against both dockets.
void JusticeSystem::court_case_sync(EntityStore& entities,
                                    std::vector<GangDef>* gangs,
                                    JusticeWeekly& out, IRng& rng) {
    auto& all = entities.all_mutable();

    for (CourtCase& cc : court_cases_) {
        if (cc.state == 0xFF) continue;   // already closed this pass
        CrimeEvent* crime = find_by_serial(cc.crime_serial);
        if (!crime) {
            cc.state = 3;
            cc.verdict = 3;
            cc.timer = 1;
            continue;
        }
        // Abort guard: nobody chargeable in custody, or crime dropped.
        bool any_custody = false;
        for (std::uint32_t s1 : crime->suspects)
            if (s1 > 0 && s1 <= all.size() && in_custody(all[s1 - 1]))
                any_custody = true;
        if ((!any_custody || crime->state == CrimeState::Dropped) &&
            cc.state != 3) {
            JUS_TRACE("jus: case #%u voided (%s)", cc.crime_serial,
                      any_custody ? "crime dropped" : "nobody in custody");
            cc.state = 3;
            cc.verdict = 3;
            cc.timer = 1;
            crime->state = CrimeState::Concluded;
            continue;
        }
        switch (cc.state) {
            case 0: {   // interrogation (timer starts 4)
                bool all_arrested = true;
                for (std::uint32_t s1 : crime->suspects) {
                    if (s1 == 0 || s1 > all.size()) continue;
                    const Entity& s = all[s1 - 1];
                    if (s.alive && !(s.arrested || s.custody))
                        all_arrested = false;
                }
                if (--cc.timer == 0 || all_arrested) {
                    JUS_TRACE("jus: case #%u to TRIAL (all arrested %d)",
                              cc.crime_serial, all_arrested ? 1 : 0);
                    cc.timer = 4;
                    cc.state = 1;   // to trial
                } else if (squeal_check(*crime, entities)) {
                    // "Crime solved, someone squealed" — adjourn 4 weeks
                    // (the arrest window for the newly wanted men).
                    cc.timer = 4;
                    cc.state = 2;
                    ++out.squealed;
                }
                break;
            }
            case 2:   // adjourned
                if (--cc.timer == 0) { cc.timer = 4; cc.state = 1; }
                break;
            case 1: {   // trial (4 weeks)
                if (--cc.timer) break;
                cc.timer = 1;
                cc.state = 3;
                crime->state = CrimeState::Concluded;
                cc.verdict = static_cast<std::uint8_t>(
                    verdict_roll(cc, *crime, entities, gangs, rng));
                JUS_TRACE("jus: case #%u VERDICT %s (value %d)",
                          cc.crime_serial,
                          cc.verdict == 2
                              ? "GUILTY"
                              : (cc.verdict == 1 ? "acquitted" : "void"),
                          crime->suspicion);
                if (cc.verdict == 1) {   // acquitted: free + unwanted
                    for (std::uint32_t s1 : crime->suspects) {
                        if (s1 == 0 || s1 > all.size()) continue;
                        Entity& s = all[s1 - 1];
                        s.arrested = false;
                        s.wanted = false;
                    }
                    ++out.acquittals;
                } else if (cc.verdict == 2) {   // guilty
                    const bool fin_biz = is_financial_kind(crime->order_type);
                    const int loyalty_add = static_cast<int>(data::constant_or(
                        constants_, data::GameConstants::kCourtLoyaltyAdd, 100));
                    const data::CrimeRow rowdef = row_for(crime->order_type);
                    for (std::uint32_t s1 : crime->suspects) {
                        if (s1 == 0 || s1 > all.size()) continue;
                        Entity& s = all[s1 - 1];
                        if (!s.alive || !(s.arrested || s.custody)) continue;
                        const int g = s.gang;
                        // Low-loyalty convict turns informant: the FBI
                        // learns the racket (arms the op record).
                        // (0x485030 L230-243): the bar is the case's
                        // PROSECUTING ATTORNEY's +0x70 skill (crime+0x34 —
                        // Entity::stealth on tag-22 officials, the byte the
                        // verdict roll reads), not the judge's id hash.
                        if (fin_biz && crime->attorney_index1 > 0 &&
                            crime->attorney_index1 <= all.size() && g >= 0 &&
                            g < 4) {
                            const int pros_skill =
                                all[crime->attorney_index1 - 1].stealth;
                            if (loyalty_add + s.loyalty < pros_skill &&
                                fbi_.ops[static_cast<std::size_t>(g)].value <
                                    crime->suspicion) {
                                fbi_.ops[static_cast<std::size_t>(g)] = {
                                    crime->order_type,
                                    static_cast<std::int32_t>(
                                        crime->suspicion)};
                                ++out.fbi_ops_armed;
                            }
                        }
                        // Gang_RemoveMemberForJail: leaves "arrested",
                        // stripped from the gang, into the jailed list.
                        s.arrested = false;
                        s.custody = true;
                        s.convicted = true;
                        s.jail_weeks = 1;   // bail-UI hook: clearing it
                                            // before the delete pass rescues
                        const bool human_boss =
                            s.raw_tag == 31 && g >= 0 && gangs &&
                            static_cast<std::size_t>(g) < gangs->size() &&
                            (*gangs)[static_cast<std::size_t>(g)].human;
                        s.gang = -1;
                        ++out.convictions;
                        if (human_boss) {
                            // GameOver_BossArrested 0x67C390: immediate
                            // game over. Sentence/10 picks prison vs chair
                            // (outcome flavor only — 04 §11.1).
                            out.human_boss_convicted = true;
                            int weeks = rowdef.sentence / 10;
                            if (weeks < 1) weeks = 1;
                            if (weeks > 52) weeks = 52;
                            if (weeks > out.human_boss_sentence)
                                out.human_boss_sentence = weeks;
                        }
                    }
                }
                break;
            }
            case 3:   // verdict/closing (timer 1 = one week at verdict stage)
                if (cc.timer > 0) --cc.timer;
                if (cc.timer > 0) {
                    crime->state = CrimeState::Concluded;
                } else {
                    // 04 §6.5 net timeline: convicts are world-removed ONE
                    // week after the verdict (CourtCase_Delete).
                    crime->state = CrimeState::Deleting;
                    case_delete(cc, entities, out);
                    cc.state = 0xFF;   // unlinked below
                }
                break;
            default:
                break;
        }
    }
    court_cases_.erase(std::remove_if(court_cases_.begin(), court_cases_.end(),
                                      [](const CourtCase& cc) {
                                          return cc.state == 0xFF;
                                      }),
                       court_cases_.end());

    // Sync: crimes in court need a case record; dropped crimes close theirs.
    for (CrimeEvent& c : crimes_) {
        CourtCase* rec = nullptr;
        for (CourtCase& cc : court_cases_)
            if (cc.crime_serial == c.serial) { rec = &cc; break; }
        if (c.state == CrimeState::InCourt && !rec) {
            CourtCase cc;
            cc.state = 0;   // 4-week interrogation clock
            cc.timer = 4;
            cc.docket = (c.owner == 0) ? 1 : 0;
            cc.verdict = 0;
            cc.crime_serial = c.serial;
            court_cases_.push_back(cc);
        } else if (c.state == CrimeState::Dropped && rec && rec->state != 3) {
            rec->state = 3;
            rec->verdict = 3;
            rec->timer = 1;
            c.state = CrimeState::Concluded;
        }
    }
}

JusticeWeekly JusticeSystem::weekly_tick(EntityStore& entities,
                                         std::vector<GangDef>* gangs,
                                         IRng& rng) {
    JusticeWeekly out;
    out.filed = filed_since_tick_;
    out.witnessed = witnessed_since_tick_;
    filed_since_tick_ = 0;
    witnessed_since_tick_ = 0;
    // The original weekly order (02 §6 steps 25-26):
    //   PoliceForce_Weekly 0x56D5E0 -> FBI_Weekly 0x4F4340 (raid planner
    //   tail) -> Police_WeeklyWantedRebuild 0x484CF0 (court machine).
    //
    // The DOCKET passes run BEFORE the prisoner pass (the original's
    // 0x56D5E0 runs prisoners at step 6, docket at step 9 — but its custody
    // inserts happen INSIDE the weekly machinery, so a solved crime always
    // reaches the court pipeline while the captive is still banked). The
    // recode's custody insert (mark_suspect_captured) runs at cuff time
    // MID-week (§11.6 documented deviation), so with prisoners-first every
    // caught-in-the-act captive — never wanted, per §11.4 — was released
    // one line before his solved crime hit the pipeline: "couldn't arrest
    // anyone", dropped, refund; the court half never ran live (~89 QA
    // soak-weeks, 26+ arrests, 0 convictions). Docket-first lets the jury
    // seating mark the suspects wanted (0x723FC0's own mechanism), so the
    // prisoner pass then HOLDS them — the net timeline: arrest ->
    // prisoner bank -> crime solved -> court -> verdict, held throughout.
    // Captives with no live naming crime are still released (original
    // catch-and-release).
    favor_blend();                                   // §4 step 2
    docket_pass(entities, /*owner=*/0, out, rng);    // §4 step 9
    docket_pass(entities, /*owner=*/1, out, rng);    // §8 step 5
    prisoner_pass(entities, gangs, out);             // §4 step 6 / §8 step 4
    fbi_weekly_plan(entities, gangs, out, rng);      // §8 steps 1-4 (0x4F5AE0)
    court_case_sync(entities, gangs, out, rng);      // §6 (0x484CF0/0x485030)
    // End-of-pass pipeline snapshot for the always-on digest line.
    for (const CrimeEvent& c : crimes_) {
        switch (c.state) {
            case CrimeState::Pending: ++out.dk_pending; break;
            case CrimeState::Investigating: ++out.dk_investigating; break;
            case CrimeState::Solved: ++out.dk_solved; break;
            case CrimeState::InCourt: ++out.dk_in_court; break;
            default: break;
        }
    }
    out.cases_open = static_cast<int>(court_cases_.size());
    for (const Entity& e : entities.all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.custody) ++out.in_custody;
        if (e.raw_tag == 21) ++out.judges;
        if (e.raw_tag == 22) ++out.attorneys;
    }
    return out;
}

}  // namespace goc::core
