#include "game/world_queries.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "core/economy/economy.h"
#include "core/map/city_grid.h"
#include "core/sim/business_rows.h"
#include "core/sim/command_tabs.h"
#include "core/sim/person_identity.h"
#include "game/spr_font.h"
#include "present/views/gang_text.h"

namespace goc::game {

// ---- the human gang + the book roster ------------------------------------

int human_gang_idx(const core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

std::size_t human_gang_slot(const core::World& w) {
    const int h = human_gang_idx(w);
    return h < 0 ? 0 : static_cast<std::size_t>(h);
}

// ---- the HoF scorer's inputs ----------------------------------

HofLiveMetrics hof_live_metrics(const core::World& w, std::size_t g) {
    HofLiveMetrics m;
    m.blocks = w.grid() ? w.grid()->claimed_blocks(static_cast<int>(g)) : 0;
    for (const core::Entity& e : w.entities().all())
        if (e.kind == core::EntityKind::Person && e.alive &&
            e.gang == static_cast<int>(g))
            ++m.members;
    m.wealth = w.gang_wealth_rating(g);
    m.base_blocks = w.hof_base_blocks(g);
    m.base_members = w.hof_base_members(g);
    m.base_wealth = w.hof_base_wealth(g);
    m.crime = w.hof_crime_composite(g);
    m.kills = w.hof_kills(g);
    return m;
}

std::uint32_t command_person_id(const core::World& w, std::size_t g) {
    const std::uint32_t b1 = w.designated_boss_index1(g);
    const auto& all = w.entities().all();
    return b1 > 0 && b1 <= all.size() ? all[b1 - 1].id : 0;
}

std::vector<std::size_t> gang_roster(const core::World& w, std::size_t cap) {
    // U13 (.1): the roster 0x5FF5E0 (L174-L178) walks the gang's +0xFC list
    // alone: GangCommand_Load 0x4474A0 puts the first 0x284 list there (the second on
    // +0x11C, the 0x160 owners on +0x1BC, the hoods on +0x13C / +0x15C), and the
    // promotion 0x67DC90 (@0x67DD7B) and the listed hire 0x680E40 (@0x681020) add to it
    // (the AI's builder 0x6D7080 adds to +0x11C). The boss (the 0x844 command itself)
    // and the unassigned hoods (the HOODS page's pool) are no tabs. The
    // predicate moved to core (core/sim/command_tabs.h), where the tab readers
    // 0x682980 / 0x680980 read it too.
    return core::command_tabs(w, human_gang_idx(w), cap);
}

// ---- text helpers ----------------------------------------------------------

std::vector<std::string> wrap_text(const SprFont* font,
                                   const std::string& text, int width) {
    std::vector<std::string> out;
    std::string line;
    std::size_t i = 0;
    const auto measure = [&](const std::string& t) {
        return font ? font->text_width(t, 1)
                    : static_cast<int>(t.size()) * 7;
    };
    while (i < text.size()) {
        std::size_t j = text.find(' ', i);
        if (j == std::string::npos) j = text.size();
        const std::string word = text.substr(i, j - i);
        const std::string cand = line.empty() ? word : line + " " + word;
        if (!line.empty() && measure(cand) > width) {
            out.push_back(line);
            line = word;
        } else {
            line = cand;
        }
        i = j + 1;
    }
    if (!line.empty()) out.push_back(line);
    return out;
}

std::string verb_caption(const ui::BookVerb& v,
                         const std::vector<std::string>& tooltips) {
    if (v.caption < tooltips.size() && !tooltips[v.caption].empty())
        return tooltips[v.caption];
    return v.name;
}

std::string leader_initial_name(const std::string& first,
                                const std::string& last) {
    if (first.empty()) return last;
    return std::string(1, first[0]) + ". " + last;
}

// ---- person identity --------------------------------------------------------
// UX8-05 — the person DISPLAY identity for every book/roster surface.
// Retail model (0x5FF5E0 roster refresh + 0x601760 personnel rows +
// 0x6B4BC0 manager line + 0x481000): a person carries first,
// last AND nickname; compact surfaces print the NICKNAME FORM
// (`Nick' Surname on book rows, `Rank "Nick" Surname` on telegram/
// manager lines). The recode's identity is the two-part Names.dat
// roll (person_name) — the forename doubles as the nickname, the
// established sack-confirm/telegram convention (world.cpp
// telegram_from) — and the double-quote wrapping is standardized
// (retail's book rows used backquotes, its sprintf surfaces quotes).
//
// AUTHORED-CAST GUARD: the recode's one authored person identity is
// the gang display slot (scenario char[20]@+700 / boss first+last /
// the New Game leader name — scenario_load parse_gangs). The gang's
// DESIGNATED boss therefore shows that name, never a generated roll
// (Scene1's cast and the player's own leader stay authored); every
// other member shows the Names.dat identity the telegrams use.
// Successions are AI-only (run_weekly_succession skips me.human), so
// the designated arm can never freeze a renamed human header.

// T1: retail's getters over the person's own identity bytes (vt+0x70 / +0x74 /
// 0x461AF0, core::person_name_parts); the id-keyed pick only for a person without them.
std::string WorldQueries::person_name(const core::Entity& e) const {
    if (!names_) return {};
    return core::person_full_name(names_, e);
}

bool WorldQueries::person_triple(const core::Entity& e, std::string& first, std::string& nick,
                                 std::string& sur) const {
    core::PersonName n;
    if (!core::person_name_parts(names_, e, n) || n.first.empty()) return false;
    first = n.first;
    nick = n.nick;
    sur = n.sur;
    return true;
}

bool WorldQueries::person_ident(const core::Entity& e, std::string& nick,
                                std::string& sur) const {
    core::PersonName n;
    if (!core::person_name_parts(names_, e, n) || n.first.empty()) return false;
    nick = n.first;   // the forename doubles as the nickname here (whole cell, T1)
    sur = n.sur;
    return true;
}

// The citygen fallback names gangs "Surname's Team" (CLI --new-game boots
// pass no player name); the person surface strips the team suffix — the
// surname IS the rolled boss identity — so the header stays a person name
// in every mode.
std::string WorldQueries::designated_boss_name(std::size_t ent_idx) const {
    const auto& all = w_.entities().all();
    if (ent_idx >= all.size()) return {};
    const core::Entity& e = all[ent_idx];
    if (e.raw_tag != 31 || e.gang < 0 ||
        static_cast<std::size_t>(e.gang) >= w_.gangs().size())
        return {};
    if (w_.designated_boss_index1(static_cast<std::size_t>(e.gang)) !=
        static_cast<std::uint32_t>(ent_idx) + 1)
        return {};
    std::string n = w_.gangs()[static_cast<std::size_t>(e.gang)].name;
    for (const char* suf : {"'s Team", "' Team"}) {
        const std::size_t sl = std::strlen(suf);
        if (n.size() > sl && n.compare(n.size() - sl, sl, suf) == 0) {
            n.resize(n.size() - sl);
            break;
        }
    }
    return n;
}

// The card/confirm identity slot (retail sack string 0x7A5290
// `sack "%s" %s?`).
std::string WorldQueries::person_nick_sur(std::size_t ent_idx) const {
    const std::string bn = designated_boss_name(ent_idx);
    if (!bn.empty()) return bn;
    const auto& all = w_.entities().all();
    if (ent_idx >= all.size()) return {};
    std::string n, s;
    if (!person_ident(all[ent_idx], n, s)) return {};
    std::string out = "\"" + n + "\"";
    if (!s.empty()) out += " " + s;
    return out;
}

// The same rank ladder World::telegram_from prints (the header/tooltip
// surface).
std::string WorldQueries::person_rank_name(std::size_t ent_idx) const {
    const std::string ns = person_nick_sur(ent_idx);
    if (ns.empty()) return {};
    const core::Entity& e = w_.entities().all()[ent_idx];
    const char* rank = e.raw_tag == 31   ? "Boss"
                       : e.raw_tag == 28 ? "Lieutenant"
                       : e.raw_tag == 26 ? "Accountant"
                       : e.raw_tag == 27 ? "Lawyer"
                                         : "Gangster";
    return std::string(rank) + " " + ns;
}

// Confirm-string name slots: retail prints `"nick" surname` (the 0x7A5290
// sack string); the recode's person identity is the Names.dat roll in its
// standard quoted form. Empty pools fall back to the roster label.
std::string WorldQueries::member_label(
    std::size_t ent_idx, const std::vector<std::size_t>& roster) const {
    const std::string n = person_nick_sur(ent_idx);
    if (!n.empty()) return n;
    const core::Entity& e = w_.entities().all()[ent_idx];
    int pos = 0;
    for (std::size_t i = 0; i < roster.size(); ++i)
        if (roster[i] == ent_idx) pos = static_cast<int>(i) + 1;
    return std::string(e.raw_tag == 28 ? "Lieutenant " : "Hood ") +
           std::to_string(pos);
}

// ---- places ------------------------------------------------------------------
// Knownness-gated display name for a cell target (the vtbl+248 name behind
// the vt+0x90 gate — the same rule order_status_text applies inline).
// Shared by the plan rolodex rows + job-card target readouts (§3.10: the rolodex
// shows "details of any target").
std::string WorldQueries::cell_place_name(int fc, int fr) const {
    if (!econ_ || !w_.grid() || fc < 0 || fr < 0) return {};
    std::string nm;
    if (auto ci = make_cell_info(*w_.grid(), *econ_, fc, fr, w_.economy()))
        nm = ci->kind_name;
    if (nm.empty()) return {};
    const core::Cell* kc = w_.grid()->at(static_cast<std::uint32_t>(fc),
                                         static_cast<std::uint32_t>(fr));
    if (kc) kc = game::resolve_master(*w_.grid(), *kc);
    const int human = human_gang_idx(w_);
    if (kc && (kc->is_business() || kc->type == 2 || kc->type == 4) &&
        !kc->known_to(human) &&
        !(human >= 0 &&
          (kc->racket_gang == human || kc->runner_gang == human ||
           (kc->premises && kc->premises->owner_gang == human))))
        nm = "Unknown";
    return nm;
}

std::string WorldQueries::place_label(int fc, int fr) const {
    std::string nm = cell_place_name(fc, fr);
    if (!nm.empty()) return nm;
    return w_.location_text(fc, fr);
}

// The retail job-card cost row (Property_QuoteOrderPrice 0x5271C0 by
// branch: type-3 business / type-6 warehouse / type-7 charity). The
// confirm stamps this on Order.money; the settle debits exactly it.
std::int32_t WorldQueries::buy_quote_at(int fc, int fr) const {
    if (!w_.grid() || !w_.economy()) return 0;
    const core::Cell* bc = w_.grid()->at(static_cast<std::uint32_t>(fc),
                                         static_cast<std::uint32_t>(fr));
    if (bc && (bc->master_col != 0xFFFF || bc->master_row != 0xFFFF))
        bc = w_.grid()->at(bc->master_col, bc->master_row);
    if (!bc) return 0;
    std::int32_t q = 0;
    switch (core::buy_target_class(*w_.grid(), fc, fr)) {
        case core::BuyTarget::Kitchen:
            q = w_.economy()->quote_order_money(7, 0, bc->land_value);
            break;
        case core::BuyTarget::Warehouse:
            q = w_.economy()->quote_order_money(6, 0, bc->land_value);
            break;
        case core::BuyTarget::Business:
        case core::BuyTarget::ClosedShell:
            if (bc->biz_kind != 0x80)
                q = w_.economy()->quote_order_money(3, bc->biz_kind,
                                                    bc->land_value);
            break;
        case core::BuyTarget::Lot:
            // U12 item 4: a Lot on the Buy card (the +0xFC mask holds Lots):
            // the settle's own Lot price, vt+0xE0 on a Lot = 0x527530, 6 *
            // ELC[band] / 5 (OrderSystem::settle_buy).
            q = w_.economy()->quote_empty_land(bc->land_value);
            break;
        default:
            break;
    }
    return q > 0 ? q : 0;
}

// U9.4 (.4): retail reads the cell at the picked person's home tile
// (+62 / +63) and 0x55EC80 takes its block's land value (block +104); the
// recode's Donate target is the cell itself (the KnownBuilding stage), whose
// land_value is that block byte.
std::int32_t WorldQueries::donate_quote_at(int fc, int fr) const {
    if (!w_.grid()) return 0;
    const core::Cell* c = w_.grid()->at(static_cast<std::uint32_t>(fc),
                                        static_cast<std::uint32_t>(fr));
    return c ? core::Economy::quote_corner_lot(c->land_value) : 0;
}

// ---- orders --------------------------------------------------------------------
// person_order_status_text port (0x68E120): the canonical
// verb table keyed by the order-kind byte + the target suffix builders
// (person target -> initial+'.', cell target -> vtbl+248 cell name with
// the "road" fallback for Go to).
std::string WorldQueries::order_status_text(std::size_t ent_idx) const {
    const auto& all = w_.entities().all();
    if (ent_idx >= all.size()) return "No current orders.";
    const core::Entity& p = all[ent_idx];
    if (!p.alive) return "Dead";
    if (p.arrested || p.custody || p.jail_weeks > 0)
        return "I've been arrested!";
    const core::OrderQueue* q = w_.orders().queue(ent_idx);
    if (q == nullptr || !q->has_current()) return "No current orders.";
    const core::Order& o = *q->current();
    const auto k = static_cast<std::uint8_t>(o.kind);
    const char* verb = "Waiting";
    switch (k) {
        case 0x00: verb = o.dest_col != 0xFFFF ? "Go to" : "Waiting"; break;
        case 0x01: verb = "Guard"; break;
        case 0x02: verb = "Run"; break;
        case 0x03: verb = "Kill"; break;
        case 0x05: verb = "Adjusting protection"; break;
        case 0x06: verb = "Buying"; break;
        case 0x07: verb = "Collect protection"; break;
        case 0x08: verb = "Donate to"; break;
        case 0x09: verb = "Set up"; break;
        case 0x0C: verb = "Exploring"; break;
        case 0x0D: verb = "Working"; break;
        case 0x0E: verb = "Patrolling"; break;
        case 0x0F: verb = "Recruiting"; break;   // Row 0xF
        case 0x10: verb = "Returning to base"; break;
        case 0x11: verb = "Bribing"; break;
        case 0x12: verb = "Extorting"; break;
        case 0x13: verb = "Intimidating"; break;
        case 0x14: verb = "Kidnapping"; break;
        case 0x15: verb = "Raiding"; break;
        case 0x17: verb = "Ambushing"; break;
        case 0x18: verb = "Assaulting"; break;
        case 0x19: verb = "Bombing"; break;
        case 0x1A: verb = "Killing"; break;
        case 0x1B: verb = "Smashing up"; break;
        case 0x1C: verb = "Torching"; break;
        case 0x1D: verb = "Tailing"; break;
        case 0x1E: verb = "Waiting"; break;
        case 0x1F: verb = "Exporting goods"; break;
        case 0x20: verb = "Escorting"; break;
        case 0x24: verb = "Auditing"; break;
        case 0x25: verb = "Evading tax"; break;
        case 0x26: verb = "Employing police"; break;
        case 0x27: verb = "Going straight"; break;
        case 0x28: verb = "Running for office"; break;
        case 0x29: verb = "Bribing"; break;
        default: break;
    }
    std::string line = verb;
    // Person-target verbs append the target's initial + '.'.
    const bool person_target = k == 0x03 || k == 0x11 || k == 0x13 ||
                               k == 0x14 || k == 0x18 || k == 0x1A ||
                               k == 0x1D || k == 0x29;
    if (person_target && o.target_index1 > 0 &&
        o.target_index1 - 1 < all.size()) {
        const std::string nm = person_name(all[o.target_index1 - 1]);
        if (!nm.empty()) line += std::string(" ") + nm[0] + ".";
    } else if (!person_target && o.dest_col != 0xFFFF && econ_) {
        // Cell-target verbs append the cell's display name (vtbl+248);
        // "Go to" falls back to "road" on unnamed ground.
        std::string nm = order_cell_name(o.dest_col, o.dest_row);
        if (nm.empty() && k == 0x00) nm = "road";
        if (!nm.empty()) line += " " + nm;
    }
    if (q->pending_count() > 0)
        line += "  (+" + std::to_string(q->pending_count()) + " queued)";
    return line;
}

// The cell's display name (vtbl+248) for an order line, "" when it has none.
std::string WorldQueries::order_cell_name(std::uint16_t col, std::uint16_t row) const {
    if (!econ_ || !w_.grid()) return {};
    std::string nm;
    if (auto ci = make_cell_info(*w_.grid(), *econ_, col, row, w_.economy()))
        nm = ci->kind_name;
    // UX10-03: the status line obeys the same name gate as the
    // chip/popup title (vt+0x90 predicate) — a masked
    // venue's REAL type must not leak through the in-book order row
    // while the popup still says "Unknown". (Inline known-or-ours
    // union, kept self-contained like the app's composer.)
    if (!nm.empty()) {
        const core::Cell* kc = w_.grid()->at(static_cast<std::uint32_t>(col),
                                             static_cast<std::uint32_t>(row));
        if (kc) kc = game::resolve_master(*w_.grid(), *kc);
        const int human = human_gang_idx(w_);
        if (kc && (kc->is_business() || kc->type == 2 || kc->type == 4) &&
            !kc->known_to(human) &&
            !(human >= 0 &&
              (kc->racket_gang == human || kc->runner_gang == human ||
               (kc->premises && kc->premises->owner_gang == human))))
            nm = "Unknown";
    }
    return nm;
}

// WATCH-STRIP-B: 0x68E120 as the watch window's band
// reads it (0x4AB250 drops the leading tab, so the line here has none).
//  - Dead ((+0x24 & 0x38000000) == 0x10000000): "Dead".
//  - Class 0x1A..0x1F (0x712D30) with +0x84 bit 0x80: "I've been arrested!".
//  - A hood (class 29) with +0xBC set shows that man's order (L45-46).
//  - No order (+0x54): "No current orders."; OTGT flag 0x8000: "Waiting for hoods".
//  - The verb by the kind byte (cases 4, 5, 10, 11, 13, 22, 32-35 and any other:
//    "Waiting"). Suffixes, "\t%s %s": a person kind (3, 0x11, 0x13, 0x18, 0x1A,
//    0x1D, 0x29) appends the target's forename initial, '.', and his surname with
//    no space (v33 / v34 share one buffer: "J.Smith"); Guard, Run, Buying, Donate
//    to, Raiding, Bombing, Smashing up, Torching append the destination cell's
//    name when its type (vt+32) is 1..10; Go to the same, else "road"; Set up the
//    type's name (0x68E6D0: mode 2 the illegal row, mode 3 the Economics row);
//    Recruiting " an accountant" / " a lawyer" / " a hood" by the order's class
//    byte. No other kind takes a suffix, and nothing counts the queued orders.
// Reductions: the recode's arrest is arrested / custody / jail_weeks; it sets no
// OTGT bit 15 and keeps no recruit class on the order (Recruiting is bare); the
// cell name is order_cell_name (with the UX10-03 gate).
std::string WorldQueries::order_band_text(std::size_t ent_idx) const {
    const auto& all = w_.entities().all();
    if (ent_idx >= all.size()) return "No current orders.";
    const core::Entity& p0 = all[ent_idx];
    if (!p0.alive) return "Dead";
    if (p0.raw_tag >= 0x1A && p0.raw_tag <= 0x1F &&
        (p0.arrested || p0.custody || p0.jail_weeks > 0))
        return "I've been arrested!";
    std::size_t who = ent_idx;
    if (p0.raw_tag == 29 && p0.squad_leader1 > 0 && p0.squad_leader1 <= all.size())
        who = p0.squad_leader1 - 1;
    const core::OrderQueue* q = w_.orders().queue(who);
    if (q == nullptr || !q->has_current()) return "No current orders.";
    const core::Order& o = *q->current();
    if ((o.flags & 0x8000u) != 0) return "Waiting for hoods";
    const auto k = static_cast<std::uint8_t>(o.kind);
    const char* verb = "Waiting";
    enum class Sfx { None, Person, Cell, GoTo, SetUp, Recruit } sfx = Sfx::None;
    switch (k) {
        case 0x00:
            if (o.dest_col != 0xFFFF) {
                verb = "Go to";
                sfx = Sfx::GoTo;
            }
            break;
        case 0x01: verb = "Guard"; sfx = Sfx::Cell; break;
        case 0x02: verb = "Run"; sfx = Sfx::Cell; break;
        case 0x03: verb = "Kill"; sfx = Sfx::Person; break;
        case 0x06: verb = "Buying"; sfx = Sfx::Cell; break;
        case 0x07: verb = "Collect protection"; break;
        case 0x08: verb = "Donate to"; sfx = Sfx::Cell; break;
        case 0x09: verb = "Set up"; sfx = Sfx::SetUp; break;
        case 0x0C: verb = "Exploring"; break;
        case 0x0E: verb = "Patrolling"; break;
        case 0x0F: verb = "Recruiting"; sfx = Sfx::Recruit; break;
        case 0x10: verb = "Returning to base"; break;
        case 0x11: verb = "Bribing"; sfx = Sfx::Person; break;
        case 0x12: verb = "Extorting"; break;
        case 0x13: verb = "Intimidating"; sfx = Sfx::Person; break;
        case 0x14: verb = "Kidnapping"; break;
        case 0x15: verb = "Raiding"; sfx = Sfx::Cell; break;
        case 0x17: verb = "Ambushing"; break;
        case 0x18: verb = "Assaulting"; sfx = Sfx::Person; break;
        case 0x19: verb = "Bombing"; sfx = Sfx::Cell; break;
        case 0x1A: verb = "Killing"; sfx = Sfx::Person; break;
        case 0x1B: verb = "Smashing up"; sfx = Sfx::Cell; break;
        case 0x1C: verb = "Torching"; sfx = Sfx::Cell; break;
        case 0x1D: verb = "Tailing"; sfx = Sfx::Person; break;
        case 0x1E: verb = "Waiting"; break;
        case 0x1F: verb = "Exporting goods"; break;
        case 0x24: verb = "Auditing"; break;
        case 0x25: verb = "Evading tax"; break;
        case 0x26: verb = "Employing police"; break;
        case 0x27: verb = "Going straight"; break;
        case 0x28: verb = "Running for office"; break;
        case 0x29: verb = "Bribing"; sfx = Sfx::Person; break;
        default: break;
    }
    std::string line = verb;
    const auto cell_typed = [&]() {
        if (!w_.grid() || o.dest_col == 0xFFFF) return false;
        const core::Cell* c = w_.grid()->at(static_cast<std::uint32_t>(o.dest_col),
                                            static_cast<std::uint32_t>(o.dest_row));
        return c && c->type >= 1 && c->type <= 10;
    };
    switch (sfx) {
        case Sfx::Person:
            if (o.target_index1 > 0 && o.target_index1 - 1 < all.size()) {
                core::PersonName n;
                if (core::person_name_parts(names_, all[o.target_index1 - 1], n) &&
                    !n.first.empty())
                    line += std::string(" ") + n.first[0] + "." + n.sur;
            }
            break;
        case Sfx::Cell:
            if (cell_typed()) {
                const std::string nm = order_cell_name(o.dest_col, o.dest_row);
                line += " " + nm;
            }
            break;
        case Sfx::GoTo:
            line += " " + (cell_typed() ? order_cell_name(o.dest_col, o.dest_row)
                                        : std::string("road"));
            break;
        case Sfx::SetUp:
            if (o.setup_mode == 2) {
                line += std::string(" ") + core::illegal_row_name(o.bkind);
            } else if (o.setup_mode == 3) {
                line += " ";
                if (econ_ && o.bkind < econ_->size()) line += (*econ_)[o.bkind].name;
            } else {
                line += " ";
            }
            break;
        case Sfx::Recruit:
        case Sfx::None:
            break;
    }
    return line;
}

// Popup action plumbing: orders go to the clipboard's selected roster unit
// when valid, else the first free field unit (tags 28/29/31).
std::size_t WorldQueries::popup_unit(const std::vector<std::size_t>& roster,
                                     int roster_sel) const {
    const int human = human_gang_idx(w_);
    if (human < 0) return SIZE_MAX;
    const auto& all = w_.entities().all();
    if (!roster.empty()) {
        const std::size_t sel_i = roster[static_cast<std::size_t>(
            std::clamp(roster_sel, 0, static_cast<int>(roster.size()) - 1))];
        if (sel_i < all.size() && all[sel_i].alive &&
            all[sel_i].gang == human && !all[sel_i].arrested &&
            !all[sel_i].custody && all[sel_i].jail_weeks == 0)
            return sel_i;
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        const core::Entity& e = all[i];
        if (e.kind == core::EntityKind::Person && e.alive &&
            e.gang == human &&
            (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) &&
            !e.arrested && !e.custody && e.jail_weeks == 0)
            return i;
    }
    return SIZE_MAX;
}

// The dragged/selected person is only actionable while he is a live member
// of the human gang (retail verbs re-validate the payload person against
// the page's live list at drop time).
bool WorldQueries::live_member(std::size_t ent_idx) const {
    const int hgi = human_gang_idx(w_);
    if (hgi < 0) return false;
    const auto& all = w_.entities().all();
    return ent_idx < all.size() && all[ent_idx].alive &&
           all[ent_idx].gang == hgi &&
           all[ent_idx].kind == core::EntityKind::Person;
}

// ---- the business popup ---------------------------------------------------------
// The strip/action set is live when the selected cell is a business the
// player can act on. Resolves the MASTER cell (multi-tile shops).
const core::Cell* WorldQueries::biz_cell(int fc, int fr) const {
    if (!w_.grid()) return nullptr;
    const core::Cell* c = w_.grid()->at(static_cast<std::uint32_t>(fc),
                                        static_cast<std::uint32_t>(fr));
    if (!c) return nullptr;
    return game::resolve_master(*w_.grid(), *c);
}

// ownership/knownness split (Round-3 §1 — the v0.13.49
// correction to WSS §8.7): OURS = the cell is OCCUPIED by the player's gang
// (vt+0x5C = Cell_IsOccupiedByPlayerGang 0x61FB40: racket marker / runner /
// premises occupier of the player gang) and picks the full action strip
// (style 7 + mode 1); KNOWN = the player's per-cell knownness bit (vt+0x90
// = Cell_IsKnownToGang, cell+0x28 nibble) and gates the INFORMATION
// surfaces — title, body intel lines, owner header, chip name (0x6B3C90 /
// 0x6B1840 / 0x754570).
bool WorldQueries::biz_ours(const core::Cell* cc) const {
    const int human = human_gang_idx(w_);
    if (!cc || human < 0) return false;
    if (cc->racket_gang == human || cc->runner_gang == human) return true;
    if (cc->premises && cc->premises->owner_gang == human) return true;
    if (cc->runner_entity != 0) {
        const auto& all = w_.entities().all();
        const std::size_t idx =
            static_cast<std::size_t>(cc->runner_entity - 1);
        if (idx < all.size() && all[idx].gang == human) return true;
    }
    return false;
}

// The populate's +0x150 || +0x154 intel predicate (12 body sites).
bool WorldQueries::biz_known(const core::Cell* cc) const {
    if (!cc) return false;
    if (cc->known_to(human_gang_idx(w_))) return true;
    return biz_ours(cc);
}

// The cell's occupier-manager when he is OURS to pay (1: the
// panel target = cell vt+0xA8, the tag-28 runner person; the wage page only
// operates on a business the player's own hood runs).
std::size_t WorldQueries::biz_manager(int fc, int fr) const {
    const core::Cell* cc = biz_cell(fc, fr);
    const int human = human_gang_idx(w_);
    if (!cc || human < 0 || cc->runner_entity == 0) return SIZE_MAX;
    const std::size_t idx = static_cast<std::size_t>(cc->runner_entity - 1);
    const auto& all = w_.entities().all();
    if (idx >= all.size()) return SIZE_MAX;
    const core::Entity& e = all[idx];
    if (e.kind != core::EntityKind::Person || !e.alive || e.gang != human)
        return SIZE_MAX;
    return idx;
}

BizActionGates WorldQueries::biz_action_gates(int fc, int fr) const {
    BizActionGates ga;
    const core::Cell* cc = biz_cell(fc, fr);
    const int human = human_gang_idx(w_);
    if (!cc || human < 0) return ga;
    // Retail refuses a disposal without text.
    const auto rs = w_.disposal_gate(cc->fine_col, cc->fine_row, human, false);
    const auto rl = w_.disposal_gate(cc->fine_col, cc->fine_row, human, true);
    ga.shut_ok = rs == core::World::DisposalRefusal::Ok;
    ga.sell_ok = rl == core::World::DisposalRefusal::Ok;
    ga.manager = biz_manager(fc, fr);
    ga.sack_ok = ga.manager != SIZE_MAX;
    if (ga.sack_ok && w_.entities().all()[ga.manager].raw_tag == 31) {
        ga.sack_ok = false;   // the card-sack boss guard
        ga.sack_deny = "";    // Refused without text
    }
    return ga;
}

// Body text rows in the original §1.9 order: control
// line (gang-coloured), protection line, empty/bankrupt enders,
// Profit:/Loss: (loss red, palette 176), Value:, Security: (skipped for
// type 9). Non-businesses show their one-liner, wrapped.
std::vector<BizLine> WorldQueries::biz_body_lines(const CellInfo& info,
                                                  const core::Cell* cell,
                                                  const SprFont* font,
                                                  int wrap_width) const {
    using assets::Rgba;
    std::vector<BizLine> out;
    const Rgba ink{10, 10, 10, 255};
    const Rgba red{158, 23, 29, 255};   // palette 176 (loss/alert red)
    if (info.is_business && !biz_known(cell)) {
        // Neither ours nor known -> the popup body is only the
        // EXTERIOR card (0x6B1840's else arm, disasm 006B1CFD-006B1DFC):
        // empty/bankrupt enders, else the appearance tier off the trend
        // byte (+0x15C appearance in the populate — the recode's biz_trend
        // 0..15). No control/protection/profit/value/security.
        if (info.empty) {
            out.push_back({"This business is empty.", ink});
        } else if (info.bankrupt) {
            out.push_back({"This business is bankrupt.", ink});
        } else {
            static const char* kAppear[4] = {"poor", "reasonable", "good",
                                             "excellent"};
            const int tier = cell ? std::clamp(cell->biz_trend / 4, 0, 3) : 1;
            out.push_back({std::string("Business appears to be ") +
                               kAppear[tier] + ".",
                           ink});
        }
        return out;
    }
    if ((info.type == 2 || info.type == 4) && !biz_known(cell)) {
        // Unknown special building (retail type-2 title/intel gate): the
        // exterior one-liner only — no HQ / operation reveal.
        out.push_back({"Just looks like a warehouse boss.", ink});
        return out;
    }
    if (info.is_business) {
        const int human = human_gang_idx(w_);
        if (cell && cell->racket_gang >= 0) {
            const std::size_t g = static_cast<std::size_t>(cell->racket_gang);
            const bool ours = human >= 0 && cell->racket_gang == human;
            // A racket gang is always valid; no line without one.
            if (ours || g < w_.gangs().size()) {
                const std::string who =
                    ours ? "You are" : w_.gangs()[g].name + " is";
                out.push_back({who + " in control of this place.",
                               present::gang_text_colour(g)});   // T22 text LUT
            }
            char pl[64];
            std::snprintf(
                pl, sizeof(pl), "Protection: %s a week (level %d)",
                game::format_money(
                    static_cast<long long>(cell->biz_prot_demand))
                    .c_str(),
                cell->racket_level);
            out.push_back({pl, ink});
        }
        if (info.empty) {
            out.push_back({"This business is empty.", ink});
        } else if (info.bankrupt) {
            out.push_back({"This business is bankrupt.", ink});
        } else {
            // Profit==0 prints aProfit_2 = "Profit: Broke even" (IDA
            // 0x6B242D's == branch; the old bare "Profit:" mis-read
            // the original as quirky).
            if (info.profit > 0)
                out.push_back(
                    {"Profit: " + game::format_money(info.profit), ink});
            else if (info.profit < 0)
                out.push_back(
                    {"Loss: " + game::format_money(-info.profit), red});
            else
                out.push_back({"Profit: Broke even", ink});
            out.push_back({"Value: " + game::format_money(info.value), ink});
            if (info.type != 9)
                out.push_back({"Security: " + info.security_text, ink});
        }
    } else if (!info.type_text.empty()) {
        for (const std::string& l : wrap_text(font, info.type_text, wrap_width))
            out.push_back({l, ink});
    }
    return out;
}

}  // namespace goc::game
