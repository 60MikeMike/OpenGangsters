// (wave 43): RAID-RECLASS stage 3, the raid's tag-30 arm and the F.B.I.'s weekly release
// (.3 / N1.3 / O4).
//  - 0x585CB0 reads a class-30 occupant (the gang command; the recode's raw-31 boss) through his
//    vt+0x104 0x4616D0: +0xA4 := the detail, +0x84 |= 0x80, "I've been arrested!" (0x480E30)
//    for a gang man, and for a class 30 nothing else (no goal flush, no follow, no escort). The
//    arm then puts him on the force's +0xF8 list and, when the police (0x578A30) or the F.B.I.
//    (0x4F7FC0) docket holds a crime naming him, books the press record (0x438C80) and moves
//    him to the station (vt+4(+344)). He is never the escorted captive.
//  - His per-tick slot 0x462F30: holder dead or held -> +0xA4 := 0, bit 0x80 clear, goals
//    flushed and a goal-16 walk to his HQ (+720).
//  - The F.B.I. weekly 0x4F4340 walks the list: each man's goal deleted; wanted and named on
//    the F.B.I. docket -> the station, stays; wanted, not named -> 0x40 / 0x80 clear, home,
//    off; not wanted -> 0x80 clear, home, off.
// Before this lane the recode ran the boss through the lieutenant's surrender test, so an
// unarmed boss became the detail's escorted captive.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::RaidSquadPhase;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

std::uint32_t i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

// test_lane_n1.cpp's site (an operational type-12 premises 8..24 cells from a precinct stack;
// a seeded racket case naming nobody) and its detail run to the Execute phase.
Cell* o4_install_premises(goc::core::World& w, int gang) {
    std::vector<std::pair<int, int>> stacks;
    std::vector<int> counts;
    for (const Entity& e : w.entities().all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag < 17 || e.raw_tag > 20) continue;
        const std::pair<int, int> key{e.fine_col, e.fine_row};
        const auto it = std::find(stacks.begin(), stacks.end(), key);
        if (it == stacks.end()) {
            stacks.push_back(key);
            counts.push_back(1);
        } else {
            ++counts[static_cast<std::size_t>(it - stacks.begin())];
        }
    }
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (int pass = 0; pass < 2; ++pass)
        for (Cell& c : grid.cells_mutable()) {
            if (!c.is_business() || c.premises) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (c.closed_weeks != 0) continue;
            bool near = false;
            for (std::size_t i = 0; i < stacks.size(); ++i) {
                if (counts[i] < 4) continue;
                const int d = std::max(std::abs(stacks[i].first - static_cast<int>(c.fine_col)),
                                       std::abs(stacks[i].second - static_cast<int>(c.fine_row)));
                if (d >= 8 && d <= 24) near = true;
            }
            if (pass == 0 && !near) continue;
            if (!w.install_premises(c.fine_col, c.fine_row, 12, gang, 500)) continue;
            c.premises->status = 0;
            return &c;
        }
    return nullptr;
}

Cell* o4_raid_to_phase3(goc::core::World& w) {
    const int hg = human_gang(w);
    Cell* host = o4_install_premises(w, hg);
    if (!host) return nullptr;
    w.debug_run_ticks(2);
    w.telegram_feed().composed().clear();
    (void)w.take_raid_barks();
    goc::core::CrimeEvent c;
    c.serial = w.justice().next_serial();
    w.justice().set_next_serial(c.serial + 1);
    c.order_type = 57;
    c.state = goc::core::CrimeState::Solved;
    c.owner = 1;
    c.gang = hg;
    c.suspicion = 100;
    c.col = static_cast<std::uint16_t>(host->fine_col);
    c.row = static_cast<std::uint16_t>(host->fine_row);
    w.justice().crimes_mutable().push_back(c);
    w.debug_run_police_raids();
    if (w.raid_squads().squads().size() != 1) return nullptr;
    for (int t = 0; t < 12000; ++t) {
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Travel) break;
    }
    const auto& sqs = w.raid_squads().squads();
    if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute) return nullptr;
    return host;
}

std::uint32_t escort_target(goc::core::World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (q && q->has_current() && q->current()->kind == OrderKind::ArrestEscort)
            return q->current()->target_index1;
    }
    return 0;
}

void clear_site(goc::core::World& w, const Cell& host, std::size_t keep) {
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.gang < 0 || i == keep) continue;
        if (e.fine_col == host.fine_col && e.fine_row == host.fine_row)
            e.fine_col = static_cast<std::uint16_t>(e.fine_col + 3);
    }
}

bool on_fbi_list(const goc::core::World& w, std::size_t i) {
    const auto& l = w.justice().fbi_custody();
    return std::find(l.begin(), l.end(), i1(i)) != l.end();
}

// The raided boss, unarmed (so the lieutenant's surrender test would submit him: 161), held on
// the site while the dwell runs, a GoTo of his own in hand (re-issued while the dwell runs).
struct Held {
    std::size_t boss = 0;
    std::uint32_t leader1 = 0;   // the detail (the squad's leader) at the walk
    std::uint16_t goto_c = 0, goto_r = 0;
    Cell* host = nullptr;
};

std::optional<Held> o4_raid_the_boss(goc::core::World& w, bool police_crime = false) {
    Held h;
    h.host = o4_raid_to_phase3(w);
    if (!h.host) return std::nullopt;
    const int hg = human_gang(w);
    const std::uint32_t b1 = w.designated_boss_index1(static_cast<std::size_t>(hg));
    if (b1 == 0) return std::nullopt;
    h.boss = b1 - 1;
    auto& all = w.entities_mutable().all_mutable();
    all[h.boss].weapon = 0;
    all[h.boss].squad.clear();
    if (police_crime) {
        goc::core::CrimeEvent c;
        c.serial = w.justice().next_serial();
        w.justice().set_next_serial(c.serial + 1);
        c.order_type = 20;
        c.state = goc::core::CrimeState::Pending;
        c.owner = 0;
        c.gang = hg;
        c.suspicion = 50;
        c.col = static_cast<std::uint16_t>(h.host->fine_col);
        c.row = static_cast<std::uint16_t>(h.host->fine_row);
        c.suspects.push_back(b1);
        w.justice().crimes_mutable().push_back(c);
    }
    clear_site(w, *h.host, h.boss);
    h.leader1 = w.raid_squads().squads().front().members.front().index1;
    h.goto_c = static_cast<std::uint16_t>(h.host->fine_col + 6);
    h.goto_r = static_cast<std::uint16_t>(h.host->fine_row);
    for (int t = 0; t < 3000; ++t) {
        all[h.boss].fine_col = static_cast<std::uint16_t>(h.host->fine_col);
        all[h.boss].fine_row = static_cast<std::uint16_t>(h.host->fine_row);
        w.orders().clear(h.boss);
        Order o;
        o.kind = OrderKind::GoTo;
        o.dest_col = h.goto_c;
        o.dest_row = h.goto_r;
        w.orders().assign(h.boss, o);
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute) return h;
    }
    return std::nullopt;
}

bool current_goto(goc::core::World& w, std::size_t i, int c, int r) {
    const goc::core::OrderQueue* q = w.orders().queue(i);
    return q && q->has_current() && q->current()->kind == OrderKind::GoTo &&
           q->current()->dest_col == c && q->current()->dest_row == r;
}

}  // namespace

// 0x585CB0 case 0x1E / 0x4616D0 (class 30): the boss is held standing - bit 0x80 with the
// detail as his holder, on the F.B.I.'s list, his own GoTo kept, no escort, no custody - and
// the human hears "I've been arrested!".
GOC_TEST(o4_raid_holds_the_boss_standing) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto h = o4_raid_the_boss(*w);
    EXPECT(h.has_value());
    if (!h) return;
    w->debug_run_ticks(1);
    const Entity& b = w->entities().all()[h->boss];
    bool told = false;
    for (const goc::core::Telegram& t : w->telegram_feed().composed())
        if (t.type == static_cast<std::uint8_t>(goc::core::TelegramKind::Arrested)) told = true;
    std::printf("  boss %u: arrested %d held %d by %u (leader %u) custody %d wanted %d list %d "
                "escort %u told %d\n",
                i1(h->boss), b.arrested ? 1 : 0, b.held_standing ? 1 : 0, b.held_by1, h->leader1,
                b.custody ? 1 : 0, b.wanted ? 1 : 0, on_fbi_list(*w, h->boss) ? 1 : 0,
                escort_target(*w), told ? 1 : 0);
    EXPECT(b.arrested);
    EXPECT(b.held_standing);
    EXPECT_EQ(b.held_by1, h->leader1);
    EXPECT(!b.custody);
    EXPECT(b.wanted);
    EXPECT(on_fbi_list(*w, h->boss));
    EXPECT(escort_target(*w) != i1(h->boss));
    EXPECT(current_goto(*w, h->boss, h->goto_c, h->goto_r));
    EXPECT(told);
}

// 0x462F30: with his holder dead, the held command clears bit 0x80 and +0xA4, his goals go and
// a walk to his HQ is installed. He stays on the F.B.I.'s list (the slot does not unlink him).
GOC_TEST(o4_held_boss_walks_home_when_his_holder_dies) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto h = o4_raid_the_boss(*w);
    EXPECT(h.has_value());
    if (!h) return;
    auto& all = w->entities_mutable().all_mutable();
    EXPECT(all[h->boss].held_standing);
    EXPECT(h->leader1 != 0 && h->leader1 <= all.size());
    if (h->leader1 == 0 || h->leader1 > all.size()) return;
    all[h->leader1 - 1].alive = false;
    w->debug_run_held_release();
    const goc::core::GangDef& gd = w->gangs()[static_cast<std::size_t>(human_gang(*w))];
    const Entity& b = all[h->boss];
    EXPECT(!b.arrested);
    EXPECT(!b.held_standing);
    EXPECT_EQ(b.held_by1, 0u);
    EXPECT(current_goto(*w, h->boss, gd.hq_col, gd.hq_row));
    EXPECT(on_fbi_list(*w, h->boss));
}

// 0x4F4340, wanted with no F.B.I.-docket crime naming him: 0x40 and 0x80 clear, his goal goes,
// he is set down at his +720 (the HQ) and leaves the list.
GOC_TEST(o4_fbi_weekly_sends_the_unnamed_boss_home) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto h = o4_raid_the_boss(*w);
    EXPECT(h.has_value());
    if (!h) return;
    EXPECT(w->entities().all()[h->boss].held_standing);
    w->debug_run_justice_weekly();
    const goc::core::GangDef& gd = w->gangs()[static_cast<std::size_t>(human_gang(*w))];
    const Entity& b = w->entities().all()[h->boss];
    std::printf("  boss %u: arrested %d held %d custody %d wanted %d at (%u,%u) hq (%d,%d)\n",
                i1(h->boss), b.arrested ? 1 : 0, b.held_standing ? 1 : 0, b.custody ? 1 : 0,
                b.wanted ? 1 : 0, b.fine_col, b.fine_row, gd.hq_col, gd.hq_row);
    EXPECT(!b.arrested);
    EXPECT(!b.held_standing);
    EXPECT(!b.custody);
    EXPECT(!b.wanted);
    EXPECT_EQ(static_cast<int>(b.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(b.fine_row), gd.hq_row);
    EXPECT(!on_fbi_list(*w, h->boss));
    const goc::core::OrderQueue* q = w->orders().queue(h->boss);
    EXPECT(!(q && q->has_current()));
}

// 0x4F4340, wanted and named on the F.B.I. docket (0x4F7FC0): moved to the station (the
// recode's custody), still held, still on the list.
GOC_TEST(o4_fbi_weekly_holds_the_boss_named_on_its_docket) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto h = o4_raid_the_boss(*w);
    EXPECT(h.has_value());
    if (!h) return;
    goc::core::CrimeEvent c;
    c.serial = w->justice().next_serial();
    w->justice().set_next_serial(c.serial + 1);
    c.order_type = 57;
    c.state = goc::core::CrimeState::Investigating;
    c.owner = 1;
    c.gang = human_gang(*w);
    c.suspicion = 100;
    c.suspects.push_back(i1(h->boss));
    w->justice().crimes_mutable().push_back(c);
    w->debug_run_justice_weekly();
    const Entity& b = w->entities().all()[h->boss];
    EXPECT(b.arrested);
    EXPECT(b.custody);
    EXPECT(!b.held_standing);
    EXPECT(b.wanted);
    EXPECT(on_fbi_list(*w, h->boss));
}

// 0x585CB0 L452-L462: a police-docket crime names him at the raid: the press record on that
// crime (no crime solved) and the move to the station. The F.B.I.'s weekly then finds no crime
// on ITS docket and sends him home (the police pass does not walk the F.B.I.'s list).
GOC_TEST(o4_raid_moves_a_named_boss_to_the_station) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto h = o4_raid_the_boss(*w, /*police_crime=*/true);
    EXPECT(h.has_value());
    if (!h) return;
    const Entity& b = w->entities().all()[h->boss];
    std::uint32_t serial = 0;
    for (const goc::core::CrimeEvent& c : w->justice().crimes())
        if (c.owner == 0 && std::find(c.suspects.begin(), c.suspects.end(), i1(h->boss)) !=
                                c.suspects.end())
            serial = c.serial;
    EXPECT(serial != 0);
    bool pressed = false;
    for (const auto& a : w->justice().news_arrests())
        if (a.person_index1 == i1(h->boss) && a.crime_serial == serial) pressed = true;
    bool pending = false;
    for (const goc::core::CrimeEvent& c : w->justice().crimes())
        if (c.serial == serial) pending = c.state == goc::core::CrimeState::Pending;
    std::printf("  boss %u: arrested %d custody %d held %d list %d pressed %d pending %d escort "
                "%u\n",
                i1(h->boss), b.arrested ? 1 : 0, b.custody ? 1 : 0, b.held_standing ? 1 : 0,
                on_fbi_list(*w, h->boss) ? 1 : 0, pressed ? 1 : 0, pending ? 1 : 0,
                escort_target(*w));
    EXPECT(b.arrested);
    EXPECT(b.custody);
    EXPECT(on_fbi_list(*w, h->boss));
    EXPECT(pressed);
    EXPECT(pending);
    EXPECT(escort_target(*w) != i1(h->boss));
    w->debug_run_justice_weekly();
    const Entity& b2 = w->entities().all()[h->boss];
    EXPECT(!b2.custody);
    EXPECT(!b2.arrested);
    EXPECT(!b2.wanted);
    EXPECT(!on_fbi_list(*w, h->boss));
}

// GOCS v100: the held state, the holder and the F.B.I.'s list ride the save.
GOC_TEST(o4_save_keeps_the_held_command) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    const std::uint32_t b1 = w->designated_boss_index1(static_cast<std::size_t>(hg));
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    auto& all = w->entities_mutable().all_mutable();
    std::uint32_t cop1 = 0;
    for (std::size_t i = 0; i < all.size() && cop1 == 0; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 20)
            cop1 = i1(i);
    if (cop1 == 0) cop1 = 1;
    all[b1 - 1].arrested = true;
    all[b1 - 1].wanted = true;
    all[b1 - 1].held_standing = true;
    all[b1 - 1].held_by1 = cop1;
    w->justice().fbi_custody().push_back(b1);
    const std::string tmp = goctest::temp_fixture("goc_lane_o4_v100");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& b = w2->entities().all();
    EXPECT(b1 <= b.size());
    if (b1 <= b.size()) {
        EXPECT(b[b1 - 1].arrested);
        EXPECT(b[b1 - 1].held_standing);
        EXPECT_EQ(b[b1 - 1].held_by1, cop1);
    }
    const auto& l = w2->justice().fbi_custody();
    EXPECT_EQ(l.size(), 1u);
    if (!l.empty()) EXPECT_EQ(l.front(), b1);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The bit-0x80 reader audit: the rollover's delete of the human's orders (0x460300 / 0x4C3AA0
// L22-L27 delete +0x54 before any test) kept a held man's order because the recode's escort
// rode on it (N2's CHOICE). A held-standing command has no escort: his order goes like a free
// man's.
GOC_TEST(o4_rollover_deletes_the_held_boss_order) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    const std::uint32_t b1 = w->designated_boss_index1(static_cast<std::size_t>(hg));
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    auto& all = w->entities_mutable().all_mutable();
    Entity& b = all[b1 - 1];
    b.arrested = true;
    b.held_standing = true;
    Order o;
    o.kind = OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(b.fine_col + 4);
    o.dest_row = b.fine_row;
    w->orders().assign(b1 - 1, o);
    const goc::core::OrderQueue* q = w->orders().queue(b1 - 1);
    EXPECT(q && q->has_current());
    w->debug_delete_human_week_orders();
    q = w->orders().queue(b1 - 1);
    EXPECT(!(q && q->has_current()));
}
