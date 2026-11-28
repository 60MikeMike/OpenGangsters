// Justice pipeline tests (deep-RE parity): crime filing
// with witness sweep + victim suppression + NO wanted-at-filing, the
// court-case state machine (interrogation -> trial -> verdict on the right
// week), the exact verdict inequality (high-value convicts / low-value
// acquits), PERMANENT removal of convicts, the FBI op-record informant
// channel + leader-arrest raid, street flagging thresholds, prisoner
// release, the squad-role rosters, and the live arrest/dispersal behaviors
// from the prior round.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/police/payroll.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "data/xtx/xtx.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::data::CrimeTable> crime_table() {
    return goc::data::CrimeTable::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
}

std::optional<goc::data::EconomicsTable> economics_table() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx",
                    std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                  std::istreambuf_iterator<char>()};
    const auto dec = goc::data::xtx_decode(raw);
    return goc::data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
}

std::optional<goc::core::World> scene1_world(const goc::data::CrimeTable* ct) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (ct) w.set_crime_table(ct);
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t find_person(const goc::core::World& w, int tag, int gang = -2) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive)
            continue;
        if (all[i].raw_tag != tag) continue;
        if (gang != -2 && all[i].gang != gang) continue;
        return i;
    }
    return SIZE_MAX;
}

// First gang field unit (tags 26..29, 31 — whichever the scene carries).
std::size_t find_gangster(const goc::core::World& w) {
    for (int tag : {29, 28, 27, 26, 31}) {
        const std::size_t i = find_person(w, tag);
        if (i != SIZE_MAX) return i;
    }
    return SIZE_MAX;
}

// Stock scenes ship gang HOODS as roster data (sections 6-9), not placed
// tag-29 entities — synthesize one for machine-level tests.
std::size_t spawn_hood(goc::core::World& w, int gang) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    goc::core::Entity e;
    e.id = 0xEE100000u + static_cast<std::uint32_t>(ents.size());
    e.kind = goc::core::EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    e.fine_col = 100;
    e.fine_row = 80;
    ents.add(e);
    return ents.size() - 1;
}

// First active AI gang index.
int ai_gang_of(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && !w.gangs()[g].human)
            return static_cast<int>(g);
    return 0;
}

}  // namespace

GOC_TEST(justice_file_crime_no_wanted_and_pending_persists) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t perp = find_gangster(*w);
    EXPECT(perp != SIZE_MAX);
    if (perp == SIZE_MAX) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    const std::int16_t heat0 = all[perp].suspicion;

    goc::core::DefaultRng rng(1234);
    const std::uint32_t serial = w->justice().file_crime(
        0x12, ents, perp, 0, all[perp].fine_col, all[perp].fine_row,
        w->grid(), rng);
    EXPECT(serial != 0);
    EXPECT_EQ(w->justice().crimes().size(), 1u);
    // Re-pin (0x4DB700 `cmp eax,3Bh; jle` skips the add): the extort
    // row carries suspicion 20, so this filing heats NOBODY. (Was "heat
    // landed" — the every-crime misreading the review overturned.)
    EXPECT_EQ(all[perp].suspicion, heat0);
    // 04 §11.4: filing NEVER sets the wanted flag.
    EXPECT(!all[perp].wanted);

    // Victim suppression: assault (0x18) on a tag-28 owner files NOTHING.
    const std::size_t owner = find_person(*w, 28);
    if (owner != SIZE_MAX) {
        const std::uint32_t s2 = w->justice().file_crime(
            0x18, ents, perp, static_cast<std::uint32_t>(owner) + 1,
            all[owner].fine_col, all[owner].fine_row, w->grid(), rng);
        EXPECT_EQ(s2, 0u);
        EXPECT_EQ(w->justice().crimes().size(), 1u);
    }

    // CONSTABLE-CUFF-SOLVE: a pending crime never ages out of its state, but its
    // +0x28 byte steps down every weekly (0x723FC0 LABEL_143) and wraps at 0.
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const int grace0 = w->justice().crimes()[0].grace;
    for (int i = 0; i < 6; ++i) w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(w->justice().crimes().size(), 1u);
    EXPECT_EQ(static_cast<int>(w->justice().crimes()[0].state),
              static_cast<int>(goc::core::CrimeState::Pending));
    EXPECT_EQ(w->justice().crimes()[0].grace, (grace0 - 6) & 0xFF);

    // Dropped crimes DO age out on the grace countdown.
    w->justice().crimes_mutable()[0].state = goc::core::CrimeState::Dropped;
    w->justice().crimes_mutable()[0].grace = 2;
    for (int i = 0; i < 4; ++i) w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(w->justice().crimes().size(), 0u);
}

// (0x4DB700 @0x4DB88A-0x4DB95B): the Crime-row suspicion heats only
// above 59, a police victim (17/18) halves it while the FBI classes (19/20)
// do not, a gang victim (28/29/31) tenths it, and the add lands on the
// perpetrator AND his +0x114 team (live same-gang persons whose +0xBC
// crew-leader backref names him).
GOC_TEST(justice_law1_suspicion_gate_divisors_and_team) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    using namespace goc::core;
    // The stock rows the gate reads: extort 20, assault 40, kidnap 60,
    // kill 100.
    EXPECT_EQ((*ct)[0x12].suspicion, 20);
    EXPECT_EQ((*ct)[0x18].suspicion, 40);
    EXPECT_EQ((*ct)[0x14].suspicion, 60);
    EXPECT_EQ((*ct)[0x1A].suspicion, 100);
    EntityStore ents;
    const auto person = [&](std::uint8_t tag, int gang, std::uint32_t lead1,
                            bool alive) {
        Entity e;
        e.id = 7000u + static_cast<std::uint32_t>(ents.size());
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.gang = gang;
        e.head_index1 = lead1;
        e.alive = alive;
        e.fine_col = 50;
        e.fine_row = 50;
        ents.add(e);
        return ents.size() - 1;
    };
    const std::size_t perp = person(28, 0, 0, true);   // the lieutenant
    const std::size_t mate = person(29, 0, 1, true);   // his team
    const std::size_t other = person(29, 0, 0, true);  // same gang, no backref
    const std::size_t stray = person(29, 1, 1, true);  // backref, rival gang
    const std::size_t dead = person(29, 0, 1, false);  // dead team member
    const std::size_t cop = person(17, -1, 0, true);
    const std::size_t agent = person(19, -1, 0, true);
    const std::size_t rival = person(29, 1, 0, true);
    JusticeSystem js;
    js.set_crime_table(&*ct);
    DefaultRng rng(5);
    auto& all = ents.all_mutable();
    const auto heat = [&](std::size_t i) {
        return static_cast<int>(all[i].suspicion);
    };
    const auto file = [&](int kind, std::size_t victim) {
        return js.file_crime(
            kind, ents, perp,
            victim == SIZE_MAX ? 0u : static_cast<std::uint32_t>(victim) + 1,
            50, 50, nullptr, rng);
    };
    // <= 59: the crimes FILE, but nobody heats.
    EXPECT(file(0x12, SIZE_MAX) != 0);
    EXPECT(file(0x18, SIZE_MAX) != 0);
    EXPECT_EQ(heat(perp), 0);
    EXPECT_EQ(heat(mate), 0);
    // 60, the first row past the gate: perpetrator AND team.
    file(0x14, SIZE_MAX);
    EXPECT_EQ(heat(perp), 60);
    EXPECT_EQ(heat(mate), 60);
    EXPECT_EQ(heat(other), 0);
    EXPECT_EQ(heat(stray), 0);
    EXPECT_EQ(heat(dead), 0);
    // Kill (100): police victim /2, FBI victim full, gang victim /10.
    file(0x1A, cop);
    EXPECT_EQ(heat(perp), 110);
    file(0x1A, agent);
    EXPECT_EQ(heat(perp), 210);
    file(0x1A, rival);
    EXPECT_EQ(heat(perp), 220);
    EXPECT_EQ(heat(mate), 220);   // the team takes every add
    EXPECT_EQ(heat(other), 0);
    std::printf("  perp %d / team %d after kidnap + 3 kills (cop/FBI/hood)\n",
                heat(perp), heat(mate));
}

// (0x460300 step 5): every person sheds a tenth of the +0x7C word a
// week, C truncation (a word under 10 never decays), negatives clamp to 0;
// and the pass runs AFTER the FBI street flagging (retail dispatches the
// person weeklies after the police/FBI weeklies — 0x65FA00 L462-482).
GOC_TEST(justice_law1_weekly_tenth_decay_after_street_pass) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const int g = ai_gang_of(*w);
    const std::int16_t seeds[6] = {255, 10, 9, 0, -5, 32767};
    const std::int16_t after[6] = {230, 9, 9, 0, 0, 29491};
    std::size_t idx[6];
    for (int k = 0; k < 6; ++k) {
        idx[k] = spawn_hood(*w, g);
        all[idx[k]].suspicion = seeds[k];
    }
    w->debug_run_person_upkeep();
    for (int k = 0; k < 6; ++k)
        EXPECT_EQ(static_cast<int>(all[idx[k]].suspicion),
                  static_cast<int>(after[k]));

    // Order pin: eight hoods at 264 always beat 200 + rng%64 (max 263) on a
    // pre-decay read; a decay-first order would read 238 and flag each with
    // odds 38/64 (all eight ~1.5%). One live rollover: all wanted, all 238.
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    std::size_t hot[8];
    for (auto& h : hot) {
        h = spawn_hood(*w, g);
        all[h].suspicion = 264;
    }
    const std::uint32_t wk = w->week();
    int guard = 0;
    while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    int wanted = 0, decayed = 0;
    for (const std::size_t h : hot) {
        if (all[h].wanted) ++wanted;
        if (all[h].suspicion == 238) ++decayed;
    }
    std::printf("  rollover: %d/8 wanted, %d/8 decayed to 238\n", wanted,
                decayed);
    EXPECT_EQ(wanted, 8);
    EXPECT_EQ(decayed, 8);
}

// The FBI gang-suspicion engine 0x4F5860, exact arithmetic. Per gang:
// base = max(100, factor*legal/10) (factor AI 10 / 14 at opponents 2; human
// 16 at 0, 8 at 2, else 10); rise = trunc(((double)(illegal/base) -
// (v2*0.12 + 9.88)) * 2.0) clamped 0..255 with v2 = the retained
// accountant's skill (2/3 for a human; 1 when absent); the word caps at 255;
// > 200 arms {18, Crime[18].suspicion} over a weaker op only; pressure = the
// rise; a negative illegal lane zeroes the pressure and adds nothing. The
// GangCommand weekly (0x6CFB30 L675) decays the word a tenth.
GOC_TEST(justice_law2_gang_fbi_suspicion_engine_exact) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    using namespace goc::core;
    const int op18 = (*ct)[18].suspicion;
    EXPECT_EQ(op18, 20);   // the stock extortion row
    EntityStore ents;
    for (int g : {2, 3}) {   // retained accountants for gangs 2 and 3
        Entity a;
        a.kind = EntityKind::Person;
        a.raw_tag = 26;
        a.gang = g;
        a.stealth = 150;     // the +0x80 skill proxy
        ents.add(a);
    }
    std::vector<GangDef> gangs(4);
    for (auto& gd : gangs) gd.active = true;
    gangs[1].human = true;
    gangs[3].human = true;
    gangs[2].accountant_index1 = 1;
    gangs[3].accountant_index1 = 2;
    std::vector<GangLedger> wk(4);
    for (std::size_t g = 0; g < 4; ++g) {
        wk[g].legal_income = 5000;
        wk[g].illegal_income = g < 2 ? 100000 : 200000;
    }
    JusticeSystem js;
    js.set_crime_table(&*ct);
    // {AI, human, AI + acct 150, human + acct 2/3*150} per opponents byte
    // (exact doubles: 0.12 + 9.88 == 10.0, so k = 20 -> (20-10)*2 = 20).
    const int expect[4][4] = {
        {20, 4, 24, 6}, {20, 20, 24, 36}, {8, 30, 0, 56}, {20, 20, 24, 36}};
    for (int opp = 0; opp < 4; ++opp) {
        for (auto& gd : gangs) gd.fbi_suspicion = 0;
        js.fbi_gang_suspicion_weekly(gangs, wk, ents, opp);
        for (std::size_t g = 0; g < 4; ++g) {
            EXPECT_EQ(js.fbi().pressure[g], expect[opp][g]);
            EXPECT_EQ(static_cast<int>(gangs[g].fbi_suspicion),
                      expect[opp][g]);
        }
    }
    // Floor + clamp + cap + arming: legal 0 -> base 100; k 300 -> 580 ->
    // 255; the word caps at 255 (> 200) and arms the extortion op.
    wk[0].legal_income = 0;
    wk[0].illegal_income = 30000;
    gangs[0].fbi_suspicion = 100;
    js.fbi().ops[0] = {};
    // k = 11 rises 2 (k = 10 would sit exactly on the 10.0 line -> 0).
    wk[1].legal_income = 5000;
    wk[1].illegal_income = 55000;
    gangs[1].fbi_suspicion = 0;
    // A negative illegal lane: pressure 0, word untouched.
    wk[2].illegal_income = -1;
    gangs[2].fbi_suspicion = 50;
    js.fbi().pressure[2] = 99;
    // An inactive gang is left alone.
    gangs[3].active = false;
    gangs[3].fbi_suspicion = 7;
    js.fbi().pressure[3] = 5;
    js.fbi_gang_suspicion_weekly(gangs, wk, ents, 1);
    EXPECT_EQ(js.fbi().pressure[0], 255);
    EXPECT_EQ(static_cast<int>(gangs[0].fbi_suspicion), 255);
    EXPECT_EQ(static_cast<int>(js.fbi().ops[0].kind), 18);
    EXPECT_EQ(js.fbi().ops[0].value, op18);
    EXPECT_EQ(js.fbi().pressure[1], 2);
    EXPECT_EQ(js.fbi().pressure[2], 0);
    EXPECT_EQ(static_cast<int>(gangs[2].fbi_suspicion), 50);
    EXPECT_EQ(js.fbi().pressure[3], 5);
    EXPECT_EQ(static_cast<int>(gangs[3].fbi_suspicion), 7);
    // A stronger (informant) op is never displaced by the 18/20 arming.
    js.fbi().ops[0] = {37, 300};
    js.fbi_gang_suspicion_weekly(gangs, wk, ents, 1);
    EXPECT_EQ(static_cast<int>(js.fbi().ops[0].kind), 37);
    EXPECT_EQ(js.fbi().ops[0].value, 300);
    // The GangCommand weekly's tenth decay (weekly_finance_pass step 0):
    // 255 -> 230; an inactive gang keeps its word.
    std::vector<GangLedger> snap;
    weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, &snap);
    EXPECT_EQ(static_cast<int>(gangs[0].fbi_suspicion), 230);
    EXPECT_EQ(static_cast<int>(gangs[3].fbi_suspicion), 7);
}

// Weekly order (0x65FA00 L465-489): the FBI weekly runs BEFORE the
// finance cores and 0x4F5860 after them, so an op armed this week is only
// consumed by NEXT week's leader-raid step. Every gang starts hot (250 ->
// 225 after the GangCommand decay): week 1 arms {18, 20} for each gang whose
// illegal lane closed >= 0 (a negative lane zeroes the pressure and arms
// nothing — `if (v14 >= 0) ... else +0x190 = 0`; stock Scene1's week-1
// lanes are all negative, the HQ premises' running costs) and files no
// raid; week 2 files the pre-solved FBI extortion raid for each gang armed
// in week 1. One AI gang books $100,000 of illegal takings this week.
GOC_TEST(justice_law2_op_armed_after_justice_raid_next_week) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w || !ct) return;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const std::size_t n = gangs.size() < 4 ? gangs.size() : 4;
    for (std::size_t g = 0; g < n; ++g) gangs[g].fbi_suspicion = 250;
    gangs[static_cast<std::size_t>(ai_gang_of(*w))].ledger.illegal_income +=
        100000;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const auto raids18 = [&](std::size_t g) {
        int k = 0;
        for (const auto& c : w->justice().crimes())
            if (c.owner == 1 && c.order_type == 18 &&
                c.gang == static_cast<int>(g))
                ++k;
        return k;
    };
    const auto roll = [&] {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    };
    roll();
    std::array<bool, 4> armed{};
    int armed_n = 0;
    for (std::size_t g = 0; g < n; ++g) {
        if (!gangs[g].active) continue;
        const auto& op = w->justice().fbi().ops[g];
        const long long il = g < w->last_week().gang_ledgers.size()
                                 ? w->last_week().gang_ledgers[g].illegal_income
                                 : 0;
        std::printf("  week 1 g%zu: illegal %lld, word %d, op {%d, %d}, "
                    "pressure %d, raids %d\n",
                    g, il, static_cast<int>(gangs[g].fbi_suspicion),
                    static_cast<int>(op.kind), op.value,
                    w->justice().fbi().pressure[g], raids18(g));
        EXPECT(gangs[g].fbi_suspicion > 200);
        EXPECT_EQ(raids18(g), 0);   // never consumed in the arming week
        if (il >= 0) {
            EXPECT_EQ(static_cast<int>(op.kind), 18);
            EXPECT_EQ(op.value, (*ct)[18].suspicion);
            armed[g] = true;
            ++armed_n;
        } else {
            EXPECT_EQ(op.value, 0);
            EXPECT_EQ(w->justice().fbi().pressure[g], 0);
        }
    }
    EXPECT(armed_n >= 1);
    roll();
    for (std::size_t g = 0; g < n; ++g) {
        if (!armed[g]) continue;
        std::printf("  week 2 g%zu: kind-18 FBI raids %d\n", g, raids18(g));
        EXPECT_EQ(raids18(g), 1);
    }
}

// The FBI zeal byte fbi+0x04 is the AUTHORED first byte of the
// section-10 tag-34 walk (0x44AB30 -> dept+4): Scene1 156, Scene2 131,
// Scene10 196 — and it, not the per-gang pressure, keys the state-1
// street-crime investigation roll `value + zeal + (rand&0x1F) - 255 > 0`
// (0x4F5AE0 L173-176).
GOC_TEST(justice_law15_zeal_authored_and_keys_the_street_roll) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    const auto scene = [&](const char* name) -> std::optional<goc::core::World> {
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / name,
                        std::ios::binary);
        if (!f) return std::nullopt;
        Bytes raw{std::istreambuf_iterator<char>(f),
                  std::istreambuf_iterator<char>()};
        Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        goc::core::World w;
        if (ct) w.set_crime_table(&*ct);
        if (!w.load(secs)) return std::nullopt;
        return w;
    };
    const std::pair<const char*, int> authored[] = {
        {"Scene1.dat", 156}, {"Scene2.dat", 131}, {"Scene10.dat", 196}};
    for (const auto& [name, zeal] : authored) {
        auto w = scene(name);
        EXPECT(w.has_value());
        if (!w) return;
        std::printf("  %s: zeal %d\n", name,
                    static_cast<int>(w->justice().fbi().zeal));
        EXPECT_EQ(static_cast<int>(w->justice().fbi().zeal), zeal);
    }
    auto w = scene("Scene1.dat");
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const int g = ai_gang_of(*w);
    const std::size_t hood = spawn_hood(*w, g);
    const auto fbi_street_crime = [&](int value) {
        goc::core::CrimeEvent c;
        c.serial = w->justice().next_serial();
        w->justice().set_next_serial(c.serial + 1);
        c.order_type = 0x12;   // extortion: kind < 44, the street branch
        c.state = goc::core::CrimeState::Pending;
        c.owner = 1;           // FBI docket
        c.suspicion = value;
        c.gang = g;
        // Distinct cells: same kind + cell + suspects would be deduped.
        c.col = static_cast<std::uint16_t>(5 + value / 100);
        c.row = 5;
        c.suspects.push_back(static_cast<std::uint32_t>(hood) + 1);
        w->justice().crimes_mutable().push_back(c);
        return c.serial;
    };
    const auto state_of = [&](std::uint32_t serial) {
        for (const auto& c : w->justice().crimes())
            if (c.serial == serial) return c.state;
        return goc::core::CrimeState::Deleting;
    };
    goc::core::DefaultRng rng(31);
    // value 0: 0 + 156 + (<= 31) never clears 255 — even with the per-gang
    // pressure at its 255 cap (the old pressure-keyed roll would open it on
    // 31 draws of 32).
    w->justice().fbi().pressure[static_cast<std::size_t>(g)] = 255;
    const std::uint32_t cold = fbi_street_crime(0);
    for (int k = 0; k < 6; ++k) w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(static_cast<int>(state_of(cold)),
              static_cast<int>(goc::core::CrimeState::Pending));
    // value 100: 100 + 156 + r > 255 on every draw — opened at once.
    const std::uint32_t hot = fbi_street_crime(100);
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(static_cast<int>(state_of(hot)),
              static_cast<int>(goc::core::CrimeState::Investigating));
}

// (0x4F5AE0 L137-147): the FBI flags the RETAINED accountant wanted
// when `Crime[37].suspicion (10) x evasion_weeks + zeal > (+0x80 >> 1) + 150`
// — with skill 100 and Scene1's zeal 156 the bar is 200: four positive ring
// slots (196) stay clear, five (206) flag him.
GOC_TEST(justice_law6_accountant_flag_reads_the_evasion_ring) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w || !ct) return;
    EXPECT_EQ((*ct)[37].suspicion, 10);
    EXPECT_EQ(static_cast<int>(w->justice().fbi().zeal), 156);
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    int g = -1;
    for (std::size_t k = 0; k < gangs.size() && k < 4 && g < 0; ++k)
        if (gangs[k].active && !gangs[k].human && gangs[k].accountant_index1)
            g = static_cast<int>(k);
    EXPECT(g >= 0);
    if (g < 0) return;
    auto& acct = all[gangs[static_cast<std::size_t>(g)].accountant_index1 - 1];
    acct.stealth = 100;
    goc::core::DefaultRng rng(8);
    for (int slots : {4, 5}) {
        acct.wanted = false;
        acct.evasion_ring.fill(0);
        for (int k = 0; k < slots; ++k)
            acct.evasion_ring[static_cast<std::size_t>(k)] = 50;
        w->justice().weekly_tick(ents, &gangs, rng);
        std::printf("  %d evasion weeks -> wanted %d\n", slots,
                    acct.wanted ? 1 : 0);
        EXPECT_EQ(acct.wanted, slots == 5);
    }
}

// (0x56D5E0 L552-605): an accountant prisoner who is wanted is HELD
// (no "no naming crime" release) and, while his ring holds a positive slot,
// draws a FRESH pre-solved row-37 filing every week, value = 10 x his
// positive slots, at the gang HQ; an empty ring files nothing; once not
// wanted he is released.
GOC_TEST(justice_law6_held_accountant_files_row37_from_the_ring) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w || !ct) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    int g = -1;
    for (std::size_t k = 0; k < gangs.size() && k < 4 && g < 0; ++k)
        if (gangs[k].active && gangs[k].accountant_index1) g = static_cast<int>(k);
    EXPECT(g >= 0);
    if (g < 0) return;
    const std::uint32_t a1 = gangs[static_cast<std::size_t>(g)].accountant_index1;
    auto& acct = all[a1 - 1];
    acct.stealth = 255;   // keep the FBI flag quiet (bar 277)
    acct.custody = true;
    acct.wanted = true;
    acct.evasion_ring.fill(0);
    for (int k = 0; k < 3; ++k) acct.evasion_ring[static_cast<std::size_t>(k)] = 40;
    const auto filings = [&] {
        int n = 0;
        for (const auto& c : w->justice().crimes())
            if (c.order_type == 37 && c.owner == 0 && !c.suspects.empty() &&
                c.suspects.front() == a1)
                ++n;
        return n;
    };
    goc::core::DefaultRng rng(9);
    auto r1 = w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(r1.tax_filings, 1);
    EXPECT_EQ(filings(), 1);
    for (const auto& c : w->justice().crimes())
        if (c.order_type == 37 && c.suspects.front() == a1) {
            EXPECT_EQ(c.suspicion, 30);   // 10 x 3 evasion weeks
            // SK01-ORDER: the prisoner walk files it (0x56DCC5) before the crime loop
            // (@0x56E249) of the same weekly, whose case 4 seats the jury and, the accountant
            // held, opens court.
            EXPECT_EQ(static_cast<int>(c.state),
                      static_cast<int>(goc::core::CrimeState::InCourt));
            EXPECT_EQ(static_cast<int>(c.col),
                      gangs[static_cast<std::size_t>(g)].hq_col);
        }
    EXPECT(acct.custody);
    // Retail files again the next week (no already-filed guard).
    w->justice().weekly_tick(ents, &gangs, rng);
    std::printf("  row-37 filings after 2 weeks: %d\n", filings());
    EXPECT_EQ(filings(), 2);
    // An empty ring files nothing, but the wanted accountant stays held.
    acct.evasion_ring.fill(0);
    auto r3 = w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(r3.tax_filings, 0);
    EXPECT(acct.custody);
    // Not wanted: released home.
    acct.wanted = false;
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT(!acct.custody);
}

// 0x4F6220 is the FBI LAUNDERING / FENCING raid on stocked legal
// fronts (not an accountant flag): a gang-run front whose tag-28 manager's
// bar (Org + Stealth + Business + 63; Org+Business = the stealth+intimidation
// proxy until) sits under the zeal rolls 10*held/(held+room) +
// rand%10 > 10 over its contraband; counterfeit crates file row 0x3B on the
// FBI docket naming the manager at the front, and the front is raided at
// once. A full counterfeit store (room 0) passes on any draw but 0. A
// manager whose bar reaches the zeal draws nothing.
GOC_TEST(justice_law3_fbi_laundering_raid_on_stocked_front) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w || !w->econ_state()) return;
    const auto& recs = w->econ_state()->records;
    int kind = -1;   // a counterfeit-only front kind (no liquor/stolen room)
    for (std::size_t k = 0; k < recs.size() && kind < 0; ++k)
        if (recs[k].cfeit && !recs[k].liquor && !recs[k].stolen &&
            recs[k].capacity > 0)
            kind = static_cast<int>(k);
    EXPECT(kind >= 0);
    if (kind < 0) return;
    auto& cells = const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
    goc::core::Cell* front = nullptr;
    for (auto& c : cells)
        if (c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && !c.premises && c.runner_gang < 0) {
            front = &c;
            break;
        }
    EXPECT(front != nullptr);
    if (!front) return;
    const int g = ai_gang_of(*w);
    const std::size_t mgr = spawn_hood(*w, g);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[mgr].raw_tag = 28;
    // The 0x4F6220 bar is Organisation + Stealth + Business + 63
    // (the real bytes; the stealth + intimidation proxy is retired).
    all[mgr].stealth = 10;
    all[mgr].business = 10;
    all[mgr].organisation = 10;   // bar = 10 + 10 + 10 + 63 = 93 < zeal 156
    all[mgr].fine_col = front->fine_col;
    all[mgr].fine_row = front->fine_row;
    front->biz_kind = static_cast<std::uint8_t>(kind);
    front->runner_gang = static_cast<std::int8_t>(g);
    front->runner_entity = static_cast<std::uint32_t>(mgr) + 1;
    front->biz_stock_cfeit =
        static_cast<std::uint16_t>(100 * recs[static_cast<std::size_t>(kind)].capacity);
    const auto filed = [&](int row) {
        int n = 0;
        for (const auto& c : w->justice().crimes())
            if (c.order_type == row && c.owner == 1 && c.col == front->fine_col &&
                c.row == front->fine_row && !c.suspects.empty() &&
                c.suspects.front() == static_cast<std::uint32_t>(mgr) + 1)
                ++n;
        return n;
    };
    // High bar first: organisation 80 -> 80 + 10 + 10 + 63 = 163 >= 156,
    // no raid.
    all[mgr].organisation = 80;
    for (int k = 0; k < 5; ++k) w->debug_run_fbi_laundering_raids();
    EXPECT_EQ(filed(0x3B), 0);
    all[mgr].organisation = 10;
    int passes = 0;
    while (filed(0x3B) == 0 && passes < 5) {
        w->debug_run_fbi_laundering_raids();
        ++passes;
    }
    std::printf("  laundering raid filed after %d pass(es); squads %zu, "
                "manager wanted %d\n",
                passes, w->raid_squads().squads().size(),
                all[mgr].wanted ? 1 : 0);
    EXPECT_EQ(filed(0x3B), 1);
    EXPECT_EQ(filed(0x3C), 0);   // no stolen crates: no fencing filing
    for (const auto& c : w->justice().crimes())
        if (c.order_type == 0x3B)
            EXPECT_EQ(static_cast<int>(c.state),
                      static_cast<int>(goc::core::CrimeState::Pending));
    // The 0x4F6ED0 stand-in: a squad bound for the front, or (no squad
    // free) the occupants flagged wanted on the spot.
    EXPECT(w->raid_squads().targeting(
               static_cast<std::uint16_t>(front->fine_col),
               static_cast<std::uint16_t>(front->fine_row)) ||
           all[mgr].wanted);
}

// (0x4DB700): a victim who IS the perpetrator or sits on his +0x114
// team files nothing; the team are suspects too (cap 10); a police murder
// adds a WRAPPING +2 to the +0xA0 low-5 count of the perp and his team;
// the police docket's delete refunds -1 (never below 0) while an FBI-docket
// delete refunds nothing; and the person weekly steps the count
// down once every 8 weeks (0x460300 step 2).
GOC_TEST(justice_law12_team_suspects_cop_kills_and_decay) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    using namespace goc::core;
    EntityStore ents;
    const auto person = [&](std::uint8_t tag, int gang, std::uint32_t lead1) {
        Entity e;
        e.id = 8100u + static_cast<std::uint32_t>(ents.size());
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.gang = gang;
        e.head_index1 = lead1;
        e.fine_col = 40;
        e.fine_row = 40;
        ents.add(e);
        return ents.size() - 1;
    };
    const std::size_t perp = person(28, 0, 0);
    const std::size_t mate = person(29, 0, 1);
    const std::size_t cop = person(17, -1, 0);
    JusticeSystem js;
    js.set_crime_table(&*ct);
    DefaultRng rng(3);
    auto& all = ents.all_mutable();
    const auto file = [&](int kind, std::size_t victim) {
        return js.file_crime(kind, ents, perp,
                             static_cast<std::uint32_t>(victim) + 1, 40, 40,
                             nullptr, rng);
    };
    // Self and teammate victims: nothing files.
    EXPECT_EQ(file(0x1A, perp), 0u);
    EXPECT_EQ(file(0x1A, mate), 0u);
    EXPECT(js.crimes().empty());
    // A police murder: both suspects, +2 each (from 30: wraps to 0).
    all[perp].cop_kills = 30;
    const std::uint32_t s = file(0x1A, cop);
    EXPECT(s != 0);
    EXPECT_EQ(js.crimes().back().suspects.size(), 2u);
    EXPECT_EQ(js.crimes().back().suspects[1],
              static_cast<std::uint32_t>(mate) + 1);
    EXPECT_EQ(static_cast<int>(all[perp].cop_kills), 0);   // (30+2)&0x1F
    EXPECT_EQ(static_cast<int>(all[mate].cop_kills), 2);
    // Police-docket delete: -1 to each suspect, a zero count stays 0.
    std::vector<GangDef> gangs(1);
    js.crimes_mutable().back().state = CrimeState::Deleting;
    js.weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(static_cast<int>(all[perp].cop_kills & 0x1F), 0);
    EXPECT_EQ(static_cast<int>(all[mate].cop_kills & 0x1F), 1);
    // FBI-docket delete: no refund.
    all[mate].cop_kills = 5;
    file(0x1A, cop);   // +2 -> 7
    EXPECT_EQ(static_cast<int>(all[mate].cop_kills & 0x1F), 7);
    js.crimes_mutable().back().owner = 1;
    js.crimes_mutable().back().state = CrimeState::Deleting;
    js.weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(static_cast<int>(all[mate].cop_kills & 0x1F), 7);
}

// (0x460300 step 2): bits 5-7 of the +0xA0 byte count weeks; every
// 8th rollover the low-5 cop-killer count steps down by one.
GOC_TEST(justice_law12_cop_kill_count_decays_every_8_weeks) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t h = spawn_hood(*w, ai_gang_of(*w));
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[h].cop_kills = 12;
    for (int week = 1; week <= 16; ++week) {
        w->debug_run_person_upkeep();
        const int count = all[h].cop_kills & 0x1F;
        const int expect = 12 - week / 8;
        if (count != expect)
            std::printf("  week %d: count %d (expect %d)\n", week, count,
                        expect);
        EXPECT_EQ(count, expect);
    }
    EXPECT_EQ(static_cast<int>(all[h].cop_kills), 10);   // sub-counter 0
}

// (0x484670 / 0x485030): the defence is the gang's retained lawyer's
// +0x80 skill (rand%40+80 only without one) and the informant test reads the
// case attorney's +0x70 skill. Bench isolated to ONE attorney (skill 0, no
// favor); a murder at value 177 opens court with fresh jurors at +13 favor,
// so caseStrength = 2*(13+177) = 380: a skill-255 lawyer's side is >= 382
// (always acquits), hired counsel's <= 379 (always convicts). Financial
// convictions arm the FBI op only when loyaltyAdd(100) + loyalty(8) beats
// the ATTORNEY's skill.
GOC_TEST(justice_law11_defence_lawyer_skill_and_attorney_informant) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w || !ct) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    for (auto& e : all)
        if (e.kind == goc::core::EntityKind::Person && e.raw_tag == 22)
            e.alive = false;   // retire the authored bench
    goc::core::Entity a;
    a.id = 950001;
    a.kind = goc::core::EntityKind::Person;
    a.raw_tag = 22;
    a.stealth = 0;
    ents.add(a);
    const std::size_t att = ents.size() - 1;
    goc::core::Entity j;
    j.id = 950002;
    j.kind = goc::core::EntityKind::Person;
    j.raw_tag = 21;
    ents.add(j);
    const int g = ai_gang_of(*w);
    auto& gd = gangs[static_cast<std::size_t>(g)];
    std::size_t lawyer = SIZE_MAX;
    if (gd.attorney_index1 > 0 && gd.attorney_index1 <= all.size() &&
        all[gd.attorney_index1 - 1].alive) {
        lawyer = gd.attorney_index1 - 1;
    } else {
        lawyer = spawn_hood(*w, g);
        all[lawyer].raw_tag = 27;
        gd.attorney_index1 = static_cast<std::uint32_t>(lawyer) + 1;
    }
    all[lawyer].stealth = 255;
    goc::core::DefaultRng rng(13);
    const auto run_case = [&](int kind, int value, std::uint8_t loyalty) {
        const std::size_t hood = spawn_hood(*w, g);
        const std::uint32_t s = w->justice().file_crime(
            kind, ents, hood, 0, all[hood].fine_col, all[hood].fine_row,
            w->grid(), rng);
        for (auto& c : w->justice().crimes_mutable())
            if (c.serial == s) c.suspicion = value;
        all[hood].wanted = true;
        all[hood].custody = true;
        all[hood].loyalty = loyalty;
        w->justice().mark_suspect_captured(static_cast<std::uint32_t>(hood) + 1);
        for (int week = 1; week <= 10; ++week) {
            const auto r = w->justice().weekly_tick(ents, &gangs, rng);
            if (r.convictions > 0) return 2;
            if (r.acquittals > 0) return 1;
        }
        return 0;
    };
    const int with_lawyer = run_case(0x1A, 177, 250);
    const std::uint32_t keep = gd.attorney_index1;
    gd.attorney_index1 = 0;
    const int hired = run_case(0x1A, 177, 250);
    gd.attorney_index1 = keep;
    std::printf("  verdicts: lawyer-255 %d, hired counsel %d (1 acquit, 2 "
                "guilty)\n",
                with_lawyer, hired);
    EXPECT_EQ(with_lawyer, 1);
    EXPECT_EQ(hired, 2);
    // Informant: 100 + 8 = 108 is NOT under an attorney of skill 100 ...
    w->justice().fbi().ops[static_cast<std::size_t>(g)] = {};
    all[att].stealth = 100;
    EXPECT_EQ(run_case(37, 300, 8), 2);
    EXPECT_EQ(w->justice().fbi().ops[static_cast<std::size_t>(g)].value, 0);
    // ... but is under one of skill 200: the op arms with the case.
    all[att].stealth = 200;
    EXPECT_EQ(run_case(37, 300, 8), 2);
    EXPECT_EQ(static_cast<int>(w->justice().fbi().ops[static_cast<std::size_t>(g)].kind),
              37);
}

GOC_TEST(justice_court_case_machine_and_verdicts) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    goc::core::DefaultRng rng(99);

    // Seed the bench: a judge (tag 21) with a HIGH derived skill byte (the
    // official_skill hash is stable per id) and one attorney (tag 22).
    std::uint32_t judge_id = 1;
    while (goc::core::JusticeSystem::official_skill(judge_id) < 170)
        ++judge_id;
    {
        goc::core::Entity j;
        j.id = judge_id;
        j.kind = goc::core::EntityKind::Person;
        j.raw_tag = 21;
        j.fine_col = 10;
        j.fine_row = 10;
        ents.add(j);
        goc::core::Entity a;
        a.id = judge_id + 7777;
        a.kind = goc::core::EntityKind::Person;
        a.raw_tag = 22;
        a.fine_col = 10;
        a.fine_row = 11;
        ents.add(a);
    }

    // HIGH-VALUE case: murder (kind 0x1A = 26) -> conviction expected.
    const std::size_t perp = find_gangster(*w);
    EXPECT(perp != SIZE_MAX);
    if (perp == SIZE_MAX) return;
    const int perp_gang = all[perp].gang;
    const std::uint32_t s_murder = w->justice().file_crime(
        0x1A, ents, perp, 0, all[perp].fine_col, all[perp].fine_row,
        w->grid(), rng);
    EXPECT(s_murder != 0);
    // Pin the case value high (witness count varies per scene layout).
    for (auto& c : w->justice().crimes_mutable())
        if (c.serial == s_murder) c.suspicion = 260;
    // Capture the perp: wanted (the prisoner pass releases un-wanted
    // holds) + custody; the custody insert solves the naming crime.
    all[perp].wanted = true;
    all[perp].custody = true;
    all[perp].loyalty = 250;   // no informant path on this one
    w->justice().mark_suspect_captured(static_cast<std::uint32_t>(perp) + 1);
    {
        bool solved = false;
        for (const auto& c : w->justice().crimes())
            if (c.serial == s_murder &&
                c.state == goc::core::CrimeState::Solved)
                solved = true;
        EXPECT(solved);
    }

    // Week 1: solved -> jurors seated -> IN COURT + case record created.
    auto r1 = w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(r1.to_court, 1);
    EXPECT_EQ(w->justice().court_cases().size(), 1u);
    if (w->justice().court_cases().empty()) return;
    EXPECT_EQ(static_cast<int>(w->justice().court_cases()[0].state), 0);
    {
        bool wanted_all = true;
        std::size_t jurors = 0;
        for (const auto& cr : w->justice().crimes())
            if (cr.serial == s_murder) {
                jurors = cr.jurors.size();
                for (std::uint32_t s1 : cr.suspects)
                    if (!all[s1 - 1].wanted && !all[s1 - 1].custody)
                        wanted_all = false;
            }
        EXPECT(wanted_all);   // going to court marks every suspect wanted
        EXPECT_EQ(jurors, 12u);
    }

    // Week 2: interrogation short-circuits (ALL suspects in custody) ->
    // trial (state 1, timer 4). Weeks 3-5 tick the trial; week 6 = VERDICT.
    int convicted_week = -1;
    for (int week = 2; week <= 8; ++week) {
        auto r = w->justice().weekly_tick(ents, &gangs, rng);
        if (r.convictions > 0) { convicted_week = week; break; }
    }
    std::printf("  murder verdict on machine week %d (expect 6)\n",
                convicted_week);
    EXPECT_EQ(convicted_week, 6);
    EXPECT(all[perp].convicted);
    EXPECT(all[perp].custody);
    EXPECT_EQ(all[perp].gang, -1);   // stripped from the gang at the verdict
    EXPECT(all[perp].alive);         // still on the jailed list...

    // COURT-STAGE3 (main's approval): 0x485030 L507-L519
    // (@0x4856D5): the pass after the verdict steps the stage-3 timer 1 -> 0
    // and holds the crime in state 7; nobody is removed yet.
    auto r_hold = w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(r_hold.removed, 0);
    EXPECT(all[perp].alive);
    EXPECT_EQ(w->justice().court_cases().size(), 1u);
    if (!w->justice().court_cases().empty()) {
        EXPECT_EQ(static_cast<int>(w->justice().court_cases()[0].state), 3);
        EXPECT_EQ(static_cast<int>(w->justice().court_cases()[0].timer), 0);
    }
    {
        int st = -1;
        for (const auto& cr : w->justice().crimes())
            if (cr.serial == s_murder) st = static_cast<int>(cr.state);
        EXPECT_EQ(st, 7);
    }

    // One more week: the case record closes -> PERMANENT world removal
    // (04 §6.5: no jail countdown exists; conviction is for ever).
    // COURT-STAGE3: timer 0 -> state 6, CourtCase_Delete 0x4849C0
    auto r_close = w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(r_close.removed, 1);
    EXPECT(!all[perp].alive);
    EXPECT_EQ(w->justice().court_cases().size(), 0u);
    std::printf("  convict removed for ever (gang %d lost him)\n", perp_gang);

    // LOW-VALUE case: petty extortion -> acquittal expected.
    const std::size_t perp2 = find_gangster(*w);
    EXPECT(perp2 != SIZE_MAX);
    if (perp2 == SIZE_MAX) return;
    const std::uint32_t s_petty = w->justice().file_crime(
        0x12, ents, perp2, 0, all[perp2].fine_col, all[perp2].fine_row,
        w->grid(), rng);
    EXPECT(s_petty != 0);
    for (auto& c : w->justice().crimes_mutable())
        if (c.serial == s_petty) c.suspicion = 20;   // low case value
    all[perp2].wanted = true;
    all[perp2].custody = true;
    all[perp2].loyalty = 250;
    w->justice().mark_suspect_captured(static_cast<std::uint32_t>(perp2) + 1);
    int acquitted_week = -1;
    for (int week = 1; week <= 8; ++week) {
        auto r = w->justice().weekly_tick(ents, &gangs, rng);
        EXPECT_EQ(r.convictions, 0);   // must never convict a value-20 case
        if (r.acquittals > 0) { acquitted_week = week; break; }
    }
    std::printf("  petty case acquitted on machine week %d (expect 6)\n",
                acquitted_week);
    EXPECT_EQ(acquitted_week, 6);
    EXPECT(!all[perp2].convicted);
    EXPECT(!all[perp2].wanted);
    EXPECT(all[perp2].alive);
    // The prisoner pass releases the acquitted man next weekly.
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT(!all[perp2].custody);
}

// Seeded verdict math (04 §6.4, keying): the roll's officer is the
// case's PROSECUTING ATTORNEY (the tag-22 official's +0x70 skill byte —
// Entity::stealth), and the inequality decides exactly:
//   guilty <=> defence/2 + 255 + rng%66 < prosSkill + favor + 2*(juryAvg + value)
GOC_TEST(justice_verdict_inequality_exact) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    goc::core::DefaultRng rng(7);

    goc::core::Entity j;
    j.id = 900001;
    j.kind = goc::core::EntityKind::Person;
    j.raw_tag = 21;
    ents.add(j);
    goc::core::Entity a;
    a.id = 900002;
    a.kind = goc::core::EntityKind::Person;
    a.raw_tag = 22;
    a.stealth = 200;   // the authored-style +0x70 prosecutor skill
    ents.add(a);
    // The seeded s22 bench carries authored skills too — whichever
    // attorney the least-loaded pick lands on, its skill is >= 0, so a
    // value clearing the FULL defence bound convicts deterministically.

    const std::size_t perp = find_gangster(*w);
    EXPECT(perp != SIZE_MAX);
    if (perp == SIZE_MAX) return;
    const std::uint32_t s = w->justice().file_crime(
        0x1A, ents, perp, 0, all[perp].fine_col, all[perp].fine_row,
        w->grid(), rng);
    EXPECT(s != 0);
    all[perp].wanted = true;
    all[perp].custody = true;
    all[perp].loyalty = 250;
    w->justice().mark_suspect_captured(static_cast<std::uint32_t>(perp) + 1);

    // Boundary value: defence max = (119>>1) + 255 + 65 = 379. With favor 0
    // and juryAvg 0, conviction needs prosSkill + 2*value > 379; value 190
    // (2*190 = 380) convicts for ANY prosecutor skill — deterministic
    // regardless of which bench attorney the pick lands on.
    const int value = 190;
    for (auto& c : w->justice().crimes_mutable())
        if (c.serial == s) c.suspicion = value;
    std::printf("  pinned value %d (deterministic guilty, any prosecutor)\n",
                value);
    int convictions = 0;
    for (int week = 1; week <= 8 && convictions == 0; ++week)
        convictions += w->justice().weekly_tick(ents, &gangs, rng).convictions;
    EXPECT_EQ(convictions, 1);
    // The keying: the convicting case carries a live prosecutor.
    bool pros_ok = false;
    for (const auto& c : w->justice().crimes_mutable())
        if (c.serial == s && c.attorney_index1 > 0 &&
            c.attorney_index1 <= all.size() &&
            all[c.attorney_index1 - 1].raw_tag == 22)
            pros_ok = true;
    EXPECT(pros_ok);
}

GOC_TEST(justice_fbi_op_records_and_street_flags) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    goc::core::DefaultRng rng(4242);

    // Bench with a strong judge (informant test: 100 + loyalty < skill).
    std::uint32_t judge_id = 1;
    while (goc::core::JusticeSystem::official_skill(judge_id) < 180)
        ++judge_id;
    {
        goc::core::Entity j;
        j.id = judge_id;
        j.kind = goc::core::EntityKind::Person;
        j.raw_tag = 21;
        ents.add(j);
        goc::core::Entity a;
        a.id = judge_id + 31337;
        a.kind = goc::core::EntityKind::Person;
        a.raw_tag = 22;
        ents.add(a);
    }

    // A LOW-loyalty hood convicted of a FINANCIAL crime (row 37 tax
    // evasion) turns informant: the FBI op record arms with the case.
    const int g = ai_gang_of(*w);
    const std::size_t hood = spawn_hood(*w, g);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    const std::uint32_t s37 = w->justice().file_crime(
        37, ents, hood, 0, all[hood].fine_col, all[hood].fine_row, w->grid(),
        rng);
    EXPECT(s37 != 0);
    for (auto& c : w->justice().crimes_mutable())
        if (c.serial == s37) c.suspicion = 300;   // big financial case
    all[hood].wanted = true;
    all[hood].custody = true;
    all[hood].loyalty = 8;   // 100 + 8 < 180: informant
    w->justice().mark_suspect_captured(static_cast<std::uint32_t>(hood) + 1);

    int armed_week = -1;
    for (int week = 1; week <= 12 && armed_week < 0; ++week) {
        auto r = w->justice().weekly_tick(ents, &gangs, rng);
        if (r.fbi_ops_armed > 0) armed_week = week;
    }
    std::printf("  FBI op armed on machine week %d (gang %d)\n", armed_week, g);
    EXPECT(armed_week > 0);
    EXPECT(w->justice().fbi().ops[static_cast<std::size_t>(g)].value > 0);
    EXPECT_EQ(w->justice().fbi().ops[static_cast<std::size_t>(g)].kind, 37);

    // Next weekly: the op is consumed as a pre-solved leader-arrest raid
    // (row 37 carries a sentence weight in the stock Crime table).
    const bool prosecutable = ct && 37 < ct->size() && (*ct)[37].sentence > 0;
    auto r_raid = w->justice().weekly_tick(ents, &gangs, rng);
    if (prosecutable) {
        EXPECT_EQ(r_raid.fbi_ops_consumed, 1);
        EXPECT_EQ(w->justice().fbi().ops[static_cast<std::size_t>(g)].value, 0);
        // The gang boss is now wanted with a pre-solved FBI case.
        const std::size_t boss = find_person(*w, 31, g);
        if (boss != SIZE_MAX) EXPECT(all[boss].wanted);
        bool fbi_case = false;
        for (const auto& c : w->justice().crimes())
            if (c.owner == 1 && c.order_type == 37) fbi_case = true;
        EXPECT(fbi_case);
        std::printf("  leader-arrest raid filed (boss wanted)\n");
    } else {
        std::printf("  (row 37 sentence 0 on this data - consume skipped)\n");
    }

    // Street flagging thresholds: suspicion > 200+rng%64 -> wanted;
    // cop-kills > 10 -> arrest-on-sight.
    const std::size_t hot = spawn_hood(*w, g);
    const std::size_t killer = spawn_hood(*w, g);
    if (hot != SIZE_MAX && killer != SIZE_MAX) {
        all[hot].suspicion = 300;    // beats 200..263 always
        all[killer].cop_kills = 12;  // > 10
        w->justice().weekly_tick(ents, &gangs, rng);
        EXPECT(all[hot].wanted);
        EXPECT(all[killer].arrest_on_sight);
        std::printf("  street flags: hot wanted=%d, killer on-sight=%d\n",
                    all[hot].wanted ? 1 : 0,
                    all[killer].arrest_on_sight ? 1 : 0);
    }
}

// The five squad-role rosters: after the dept weekly the
// formers fill guard details (Economics "mn/mx Pl G"), station posts ("Mn
// POut"), patrol details ("mn/mx Pl P", mayor-budget capped) and keep a
// backup reserve; the roster counts mirror the 0x61C550 debug page.
GOC_TEST(justice_police_squad_rosters_formed) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto econ = economics_table();
    EXPECT(econ.has_value());
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    if (econ) w->set_economics_table(&*econ);

    // Roll one week (the dept weekly runs the six formers at its tail).
    w->set_ticks_per_week(300);
    w->scheduler().set_speed_level(0);
    const std::uint32_t wk = w->week();
    int guard = 0;
    while (w->week() == wk && ++guard < 40000) w->advance(0.002);

    const auto n = w->police_roster_counts();
    std::printf("  rosters: guard=%d posts=%d patrol=%d invest=%d backup=%d\n",
                n.guard, n.posts, n.patrol, n.investigation, n.backup);
    EXPECT(n.guard > 0);           // banks/jewelers etc demand guards
    EXPECT(n.posts > 0);           // precinct station posts
    EXPECT(n.patrol > 0);          // mayor-budget beats
    EXPECT(n.backup > 100);        // the reserve holds the bulk of the force
    // Street allocation stays bounded (the caa05eb swarm regression).
    const auto& all2 = w->entities().all();
    std::size_t outdoors = 0;
    for (std::size_t i = 0; i < all2.size(); ++i) {
        const auto& e = all2[i];
        if (e.kind != goc::core::EntityKind::Person) continue;
        if (e.raw_tag < 17 || e.raw_tag > 20 || !e.on_map()) continue;
        if (w->movement().walkable(e.fine_col, e.fine_row)) ++outdoors;
    }
    std::printf("  street presence: %zu\n", outdoors);
    EXPECT(outdoors <= 150u);
}

GOC_TEST(justice_arrest_escort_and_custody) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();

    // Wanted hood near a constable: the weekly dispatch pairs them.
    const std::size_t cop = find_person(*w, 17);
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    const std::size_t crook = find_gangster(*w);
    EXPECT(crook != SIZE_MAX);
    if (crook == SIZE_MAX) return;
    // Keep the crook out of the weekly AI's hands (it would march him around
    // the city all week and the constable never closes): human-gang units
    // receive no automatic orders.
    std::size_t human_g = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human_g = g; break; }
    all[crook].gang = static_cast<int>(human_g);
    // And out of the weekly reset's HQ setPos: a member with an employer
    // stands in his HQ at every rollover, the human gang's too (0x460300
    // L79-L91; 0x6CFB30 runs for all four gangs), and the dispatch below runs
    // at the rollover after it, so the constable would be sent to the HQ. No
    // employer: the recode's stand-in for +0x74 is a wage over 0
    // (run_weekly_crew_morale). Set-up only.
    all[crook].wage = 0;
    w->orders().clear(crook);
    // Park the crook outdoors next to the constable so the chase is short.
    auto& mv = w->movement();
    bool placed = false;
    for (int r = 1; r <= 6 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(all[cop].fine_col + dx, all[cop].fine_row + dy)) {
                    all[crook].fine_col =
                        static_cast<std::uint16_t>(all[cop].fine_col + dx);
                    all[crook].fine_row =
                        static_cast<std::uint16_t>(all[cop].fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    all[crook].wanted = true;

    // Weekly justice pass dispatches the arrest; run ticks to execute it.
    // (Re-fetch the store each poll: weekly replenish grows the vector.)
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    int guard = 0;
    while (!ents.all()[crook].custody && ++guard < 20000) w->advance(0.002);
    const goc::core::Entity& crook_e = ents.all()[crook];
    std::printf("  arrest: custody=%d after %d slices (arrested=%d)\n",
                crook_e.custody ? 1 : 0, guard, crook_e.arrested ? 1 : 0);
    EXPECT(crook_e.custody);
    EXPECT(!crook_e.on_map());
}

// Regression — the LIVE input path end-to-end, NOT the fixture
// shortcut. QA round 2: 26+ arrests across ~89 soak-weeks, ZERO convictions.
// Live arrests come from the caught-in-the-act alert channel (witnessed
// crimes / fire blasts): the captive is cuffed and banked WITHOUT the wanted
// flag (04 §11.4 — filing/arrest never set it; the older tests set it by
// hand, which is why they stayed green). Pre-fix, the weekly prisoner pass
// ran before the docket pass and released the un-wanted prisoner one line
// before his solved crime hit the court pipeline: "couldn't arrest anyone",
// dropped, refund — the court half never ran. Post-fix (docket-first), the
// jury seating marks him wanted (0x723FC0's own mechanism), the prisoner
// pass HOLDS him, and the net timeline runs: arrest -> bank ->
// solved -> court -> verdict -> guilty convict world-removed a week later.
// Everything below the crime filing + alert (the executors' exact live
// products) runs through World::advance — dispatch, escort, banking, the
// weekly justice call — with zero entity-flag pokes.
GOC_TEST(justice_live_arrest_convicts_end_to_end) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    EXPECT(ct.has_value());
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    goc::core::DefaultRng rng(20260713);

    // A constable and a hood parked on a walkable cell next to him. Human
    // gang: the weekly AI issues no orders, so the crook stays put.
    const std::size_t cop = find_person(*w, 17);
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    std::size_t human_g = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human_g = g; break; }
    const std::size_t crook = spawn_hood(*w, static_cast<int>(human_g));
    all[crook].loyalty = 250;   // no squeal/informant noise on the timeline
    auto& mv = w->movement();
    bool placed = false;
    for (int r = 1; r <= 6 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(all[cop].fine_col + dx,
                                all[cop].fine_row + dy)) {
                    all[crook].fine_col =
                        static_cast<std::uint16_t>(all[cop].fine_col + dx);
                    all[crook].fine_row =
                        static_cast<std::uint16_t>(all[cop].fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);

    // Warm up one week first: the recode synthesizes the judge/attorney
    // bench in the weekly population pass (the original ships it in the
    // scenario sections), and at live cadence no arrest ever completes
    // before rollover 1 — the escort walk alone spans a rollover. Without
    // this, the week-1 docket drops the solved crime "no judges available".
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    {
        const std::uint32_t wk_start = w->week();
        int warm = 0;
        while (w->week() == wk_start && ++warm < 40000) w->advance(0.002);
    }

    // The live filing (what execute_shoot does on a kill) + the live alert
    // (what the witness sweep / fire system broadcasts). NO wanted flag.
    const std::uint32_t serial = w->justice().file_crime(
        0x1A, ents, crook, 0, all[crook].fine_col, all[crook].fine_row,
        w->grid(), rng);
    EXPECT(serial != 0);
    for (auto& c : w->justice().crimes_mutable())
        if (c.serial == serial) c.suspicion = 260;   // deterministic verdict
    // A witness who fears the gang stays on the list (0x7425E0's walk), so the
    // investigation squad's roll (value + rand % 50 + skill > 300) can solve the crime.
    {
        std::size_t wit = SIZE_MAX;
        for (std::size_t i = 0; i < all.size() && wit == SIZE_MAX; ++i)
            if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
                all[i].raw_tag == 16 && all[i].on_map())
                wit = i;
        EXPECT(wit != SIZE_MAX);
        if (wit == SIZE_MAX) return;
        all[wit].attitude_hostility[human_g] = 0;
        all[wit].attitude_fear[human_g] = 255;
        for (auto& c : w->justice().crimes_mutable())
            if (c.serial == serial) {
                c.witnesses.clear();
                c.witnesses.push_back(static_cast<std::uint32_t>(wit) + 1);
            }
    }
    {
        goc::core::CrimeAlert al;
        al.col = all[crook].fine_col;
        al.row = all[crook].fine_row;
        al.perp_index1 = static_cast<std::uint32_t>(crook) + 1;
        w->justice().alerts().push_back(al);
    }
    EXPECT(!all[crook].wanted);   // the live channel never pre-flags

    // Run the world: alert dispatch -> chase -> cuff (solves nothing) ->
    // escort -> custody bank, all through the real tick path.
    int guard = 0;
    while (!ents.all()[crook].custody && ++guard < 20000) w->advance(0.002);
    EXPECT(ents.all()[crook].custody);
    if (!ents.all()[crook].custody) return;
    std::printf("  live arrest banked after %d slices (wanted=%d)\n", guard,
                ents.all()[crook].wanted ? 1 : 0);

    // Weekly rollovers via the live path: the docket must promote the
    // solved crime to court WHILE the un-wanted prisoner is still held
    // (pre-fix: released + "couldn't arrest anyone" every time).
    const std::uint32_t wk0 = w->week();
    guard = 0;
    while (!ents.all()[crook].convicted && w->week() < wk0 + 24 &&
           ++guard < 400000) {
        const std::uint32_t wb = w->week();
        w->advance(0.002);
        if (w->week() != wb) {
            const goc::core::CrimeEvent* cc = nullptr;
            for (const auto& c : w->justice().crimes()) if (c.serial == serial) cc = &c;
            std::printf("  wk+%u: crime %d grace %d inv %d wit %zu val %d | wanted %d custody %d arrested %d\n",
                w->week() - wk0, cc ? (int)cc->state : -1, cc ? cc->grace : -1,
                cc ? cc->investigator_skill : -9, cc ? cc->witnesses.size() : 0, cc ? cc->suspicion : -1,
                ents.all()[crook].wanted ? 1 : 0, ents.all()[crook].custody ? 1 : 0,
                ents.all()[crook].arrested ? 1 : 0);
            // Stand-in (WANTED-REACH): released home, the idle human
            // gang's man stays in his HQ, where no retail officer sees him (nothing pursues the
            // wanted bit 0x40; sight needs line of sight on street cells), and the recode's
            // dispatch never cuffs him there. He is put back on the constable's street with an
            // alert, for the retail channel that would take him: seen on the street re-offending
            // (the codes 0 / 0xA broadcast to the constable).
            if (ents.all()[crook].wanted && !ents.all()[crook].custody &&
                !ents.all()[crook].arrested) {
                all[crook].fine_col = all[cop].fine_col;
                all[crook].fine_row = all[cop].fine_row;
                goc::core::CrimeAlert al;
                al.col = all[crook].fine_col;
                al.row = all[crook].fine_row;
                al.perp_index1 = static_cast<std::uint32_t>(crook) + 1;
                w->justice().alerts().push_back(al);
            }
        }
    }
    const goc::core::Entity& crook_e = ents.all()[crook];
    std::printf("  convicted=%d at week +%u (custody=%d gang=%d)\n",
                crook_e.convicted ? 1 : 0, w->week() - wk0,
                crook_e.custody ? 1 : 0, crook_e.gang);
    EXPECT(crook_e.convicted);
    EXPECT(crook_e.custody);
    EXPECT_EQ(crook_e.gang, -1);   // stripped from the gang at the verdict
    if (!crook_e.convicted) return;

    // The sentence is served the case record closes one
    // weekly later and the convict is PERMANENTLY world-removed.
    guard = 0;
    while (ents.all()[crook].alive && w->week() < wk0 + 26 &&
           ++guard < 200000)
        w->advance(0.002);
    EXPECT(!ents.all()[crook].alive);
    EXPECT(!ents.all()[crook].custody);
    std::printf("  convict world-removed at week +%u (court cases %zu)\n",
                w->week() - wk0, w->justice().court_cases().size());
}

// Responders disperse after the incident resolves (§5.4 step 3 + §5.2): the
// officer pulled onto an arrest returns to duty —
// a beat officer resumes their patrol, a station reserve walks back and
// re-enters the station. Regression for officers piling up as idle wanderers
// around the station after every arrest.
GOC_TEST(justice_responders_disperse_after_arrest) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();

    // Scene1 station rosters: (101,72) and (96,52). Nearly all constables
    // start ON a station cell; only the beat allocation gets Patrol orders.
    std::size_t reserve = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != goc::core::EntityKind::Person) continue;
        if (all[i].raw_tag != 17) continue;
        const auto* q = w->orders().queue(i);
        if (q && q->has_current()) continue;   // beat officer
        reserve = i;
        break;
    }
    EXPECT(reserve != SIZE_MAX);
    if (reserve == SIZE_MAX) return;
    const std::uint16_t station_c = all[reserve].fine_col;
    const std::uint16_t station_r = all[reserve].fine_row;

    // A wanted crook right next to the station: the alert/dispatch pulls an
    // idle officer (the reserve is nearest).
    const std::size_t crook = find_gangster(*w);
    EXPECT(crook != SIZE_MAX);
    if (crook == SIZE_MAX) return;
    std::size_t human_g = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human_g = g; break; }
    all[crook].gang = static_cast<int>(human_g);   // no weekly AI orders
    // No employer (wage 0, the recode's +0x74 stand-in): the weekly reset's HQ
    // setPos (0x460300 L79-L91, every gang's members) leaves him where he is
    // placed. Set-up only (S13; see justice_arrest_escort_and_custody).
    all[crook].wage = 0;
    w->orders().clear(crook);
    auto& mv = w->movement();
    bool placed = false;
    for (int r = 1; r <= 6 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(station_c + dx, station_r + dy)) {
                    all[crook].fine_col =
                        static_cast<std::uint16_t>(station_c + dx);
                    all[crook].fine_row =
                        static_cast<std::uint16_t>(station_r + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    all[crook].wanted = true;

    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    int guard = 0;
    while (!ents.all()[crook].custody && ++guard < 20000) w->advance(0.002);
    EXPECT(ents.all()[crook].custody);

    // Find who made the arrest (the escorting officer banked the prisoner);
    // every officer must be back ON DUTY within a couple of weeks: either
    // walking a beat (Patrol current) or standing inside a station roster
    // cell — nobody left idling on the pavement.
    guard = 0;
    while (++guard < 30000) {
        w->advance(0.002);
        std::size_t stray = 0;
        for (std::size_t i = 0; i < ents.all().size(); ++i) {
            const auto& e = ents.all()[i];
            if (e.kind != goc::core::EntityKind::Person) continue;
            if (e.raw_tag < 17 || e.raw_tag > 20 || !e.on_map()) continue;
            const auto* q = w->orders().queue(i);
            if (q && q->has_current()) continue;   // on a beat / working
            // Idle officer: must be at a station roster cell (indoors).
            if (mv.walkable(e.fine_col, e.fine_row)) ++stray;
        }
        if (stray == 0) break;
    }
    std::size_t stray = 0;
    for (std::size_t i = 0; i < ents.all().size(); ++i) {
        const auto& e = ents.all()[i];
        if (e.kind != goc::core::EntityKind::Person) continue;
        if (e.raw_tag < 17 || e.raw_tag > 20 || !e.on_map()) continue;
        const auto* q = w->orders().queue(i);
        if (q && q->has_current()) continue;
        if (mv.walkable(e.fine_col, e.fine_row)) ++stray;
    }
    std::printf("  idle officers stranded outdoors: %zu (after %d slices)\n",
                stray, guard);
    EXPECT_EQ(stray, 0u);
}

// ---- the lawyer's police payroll ---------------------------
// 0x75D3B0: an officer joins the lawyer's +0xCC list at fee (resistance >>
// 1) + 50, his hostility toward the gang halves and flag A (+0x90 bit g) is
// set; a second enlistment is refused; no money moves. The 0x7496F0 gate
// then makes him look away from gang members whose suspicion + h < f + 64.
// Was: a flat Constants quote that cleared every member's wanted flag.
GOC_TEST(justice_law7_payroll_enlist_and_sighting_gate) {
    using goc::core::Entity;
    Entity lawyer;
    lawyer.kind = goc::core::EntityKind::Person;
    lawyer.raw_tag = 27;
    lawyer.gang = 1;
    Entity cop;
    cop.kind = goc::core::EntityKind::Person;
    cop.raw_tag = 17;
    goc::core::EntityStore store;
    store.add(lawyer);
    store.add(cop);
    auto& all = store.all_mutable();
    EXPECT(goc::core::payroll_enlist(all[0], 1, store));
    EXPECT_EQ(all[0].payroll.size(), 1u);
    EXPECT_EQ(all[0].payroll[0].officer_index1, 2u);
    EXPECT_EQ(all[0].payroll[0].fee, (128 >> 1) + 50);   // neutral officer: 114
    EXPECT_EQ(static_cast<int>(all[1].attitude_hostility[1]), 64);   // halved
    EXPECT(goc::core::on_payroll_of(all[1], 1));
    EXPECT(!goc::core::on_payroll_of(all[1], 0));
    EXPECT(!goc::core::payroll_enlist(all[0], 1, store));   // already flagged
    EXPECT_EQ(all[0].payroll.size(), 1u);

    Entity suspect;
    suspect.kind = goc::core::EntityKind::Person;
    suspect.gang = 1;
    suspect.suspicion = 127;            // 127 + 64 < 128 + 64: looked away
    EXPECT(goc::core::police_sighting_ignores(all[1], suspect));
    suspect.suspicion = 128;
    EXPECT(!goc::core::police_sighting_ignores(all[1], suspect));
    suspect.gang = 0;                   // another gang: the neutral bytes
    suspect.suspicion = 0;
    EXPECT(!goc::core::police_sighting_ignores(all[1], suspect));
    suspect.gang = 1;
    suspect.suspicion = 0;
    suspect.arrested = true;            // the gate covers at-large members
    EXPECT(!goc::core::police_sighting_ignores(all[1], suspect));
}

// 0x75DA90: full pay while the treasury covers the running total,
// then half (h += h >> 1, the half flag), then let go (h += h, off the list,
// flag A cleared); an officer whose h - f > 128 quits (off the list, flag A
// kept, +32 h) and scares the rest (fear -32 each). The total is booked into
// the wages lane only (the finance pass test below).
GOC_TEST(justice_econ15_weekly_retainer_ladder) {
    using goc::core::Entity;
    goc::core::EntityStore store;
    Entity lawyer;
    lawyer.kind = goc::core::EntityKind::Person;
    lawyer.raw_tag = 27;
    lawyer.gang = 2;
    store.add(lawyer);
    for (int k = 0; k < 4; ++k) {
        Entity cop;
        cop.kind = goc::core::EntityKind::Person;
        cop.raw_tag = 17;
        store.add(cop);
    }
    auto& all = store.all_mutable();
    for (std::size_t k = 1; k <= 4; ++k)
        EXPECT(goc::core::payroll_enlist(all[0], k, store));
    // Ample cash: everyone paid in full, nobody changes.
    EXPECT_EQ(goc::core::payroll_weekly_retainer(all[0], 100000, store),
              4ll * 114);
    EXPECT_EQ(all[0].payroll.size(), 4u);
    // Cash for one and a half: #1 full, #2 half (57), #3 half then let go.
    const std::int64_t paid =
        goc::core::payroll_weekly_retainer(all[0], 114 + 100, store);
    std::printf("  retainer on $214: $%lld, list %zu\n",
                static_cast<long long>(paid), all[0].payroll.size());
    EXPECT_EQ(paid, 114ll + 57);
    EXPECT_EQ(all[0].payroll.size(), 2u);
    EXPECT(all[0].payroll[1].half_paid);
    EXPECT_EQ(static_cast<int>(all[2].attitude_hostility[2]), 64 + 32);
    EXPECT(!goc::core::on_payroll_of(all[3], 2));   // let go: flag cleared
    EXPECT(!goc::core::on_payroll_of(all[4], 2));
    EXPECT_EQ(static_cast<int>(all[4].attitude_hostility[2]), 128);   // +h
    // A hostile officer quits: flag A stays, +32, the next one's fear -32.
    all[1].attitude_hostility[2] = 255;
    all[1].attitude_fear[2] = 100;      // 155 > 128
    const std::uint8_t fear2 = all[2].attitude_fear[2];
    (void)goc::core::payroll_weekly_retainer(all[0], 100000, store);
    EXPECT_EQ(all[0].payroll.size(), 1u);
    EXPECT_EQ(all[0].payroll[0].officer_index1, 3u);
    EXPECT(goc::core::on_payroll_of(all[1], 2));
    EXPECT_EQ(static_cast<int>(all[2].attitude_fear[2]),
              static_cast<int>(fear2) - 32);
}

// The finance core books the retainer into wages_paid (+0x4FC) with NO
// treasury debit (0x75DA90 only reads +0x514), between the wage ladder and
// the levy; the world-level chip enlists without paying or clearing wanted.
GOC_TEST(justice_law7_finance_books_retainer_without_cash) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world(nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    int g = -1;
    for (std::size_t k = 0; k < w->gangs().size(); ++k)
        if (w->gangs()[k].human) g = static_cast<int>(k);
    EXPECT(g >= 0);
    if (g < 0) return;
    const auto gs = static_cast<std::size_t>(g);
    std::size_t law = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && law == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == g && all[i].raw_tag != 31)
            law = i;
    EXPECT(law != SIZE_MAX);
    if (law == SIZE_MAX) return;
    all[law].raw_tag = 27;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    gangs[gs].attorney_index1 = static_cast<std::uint32_t>(law) + 1;
    std::size_t wanted = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && wanted == SIZE_MAX; ++i)
        if (i != law && all[i].kind == goc::core::EntityKind::Person &&
            all[i].alive && all[i].gang == g)
            wanted = i;
    if (wanted != SIZE_MAX) all[wanted].wanted = true;
    const std::int64_t cash0 = w->gangs()[gs].cash;
    const int quote = w->employ_police_quote(gs);
    EXPECT(w->employ_police(gs));
    // Re-pin: the officer carries the scene's authored attitude pair,
    // so the quote is HIS (resistance >> 1) + 50 (0x75D3B0), not the
    // neutral-128 stand-in's 114.
    EXPECT_EQ(all[law].payroll.size(), 1u);
    if (all[law].payroll.empty()) return;
    const int fee = all[law].payroll[0].fee;
    EXPECT_EQ(quote, fee);
    EXPECT_EQ(w->politics().employed_police[gs], 1);
    EXPECT_EQ(w->gangs()[gs].cash, cash0);              // nothing up front
    if (wanted != SIZE_MAX) EXPECT(all[wanted].wanted);   // no wanted-clear
    // The finance core: wages +114 against a no-payroll twin, same cash.
    auto with = w->gangs();
    auto without = w->gangs();
    goc::core::EntityStore twin = w->entities();
    twin.all_mutable()[law].payroll.clear();
    std::vector<goc::core::GangLedger> la, lb;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    goc::core::weekly_finance_pass(with, ents, nullptr, nullptr, nullptr, &la, 0);
    goc::core::weekly_finance_pass(without, twin, nullptr, nullptr, nullptr, &lb, 0);
    std::printf("  wages with payroll $%lld, without $%lld\n",
                static_cast<long long>(la[gs].wages_paid),
                static_cast<long long>(lb[gs].wages_paid));
    EXPECT_EQ(la[gs].wages_paid - lb[gs].wages_paid, static_cast<long long>(fee));
    EXPECT(with[gs].cash >= without[gs].cash);   // the levy shrank, no debit
}

// The investigator gate (0x7425E0): an officer drafted to investigate a
// crime whose first suspect's gang has him on its payroll drops the event.
GOC_TEST(justice_law7_payroll_investigator_drops_the_crime) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = crime_table();
    auto w = scene1_world(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t perp = find_gangster(*w);
    EXPECT(perp != SIZE_MAX);
    if (perp == SIZE_MAX) return;
    const int g = all[perp].gang;
    for (auto& e : all)
        if (e.kind == goc::core::EntityKind::Person &&
            (e.raw_tag == 17 || e.raw_tag == 18))
            e.payroll_flags = static_cast<std::uint8_t>(1u << g);
    goc::core::CrimeEvent ev;
    ev.serial = 900001;
    ev.order_type = 1;
    ev.owner = 0;
    ev.state = goc::core::CrimeState::Pending;
    ev.suspicion = 50;
    ev.col = all[perp].fine_col;
    ev.row = all[perp].fine_row;
    ev.suspects.push_back(static_cast<std::uint32_t>(perp) + 1);
    w->justice().crimes_mutable().push_back(ev);
    w->advance(0.0);   // re-anchor the moved World's system pointers
    w->debug_run_police_upkeep();
    goc::core::CrimeState st = goc::core::CrimeState::Pending;
    for (const auto& c : w->justice().crimes())
        if (c.serial == 900001) st = c.state;
    EXPECT(st == goc::core::CrimeState::Dropped);
}
// The order (0x75FFF0): the lawyer walks to the named officer and enlists
// him on arrival; a non-police target enlists nothing.
GOC_TEST(justice_law7_employ_police_order_enlists_named_officer) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world(nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].on_map() &&
            all[i].raw_tag == 17)
            cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    const int g = ai_gang_of(*w);
    const std::size_t law = spawn_hood(*w, g);
    auto& all2 = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all2[law].raw_tag = 27;
    all2[law].fine_col = all2[cop].fine_col;
    all2[law].fine_row = all2[cop].fine_row;
    w->orders().bind(const_cast<goc::core::EntityStore&>(w->entities()), true);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::EmployPolice;
    o.target_id = all2[cop].id;
    o.target_index1 = static_cast<std::uint32_t>(cop) + 1;
    w->orders().clear(law);
    w->orders().assign(law, o);
    for (int t = 0; t < 600 && w->orders().queue(law)->has_current(); ++t)
        w->debug_run_ticks(1);
    const auto& l = w->entities().all()[law];
    const auto& c = w->entities().all()[cop];
    EXPECT_EQ(l.payroll.size(), 1u);
    EXPECT(goc::core::on_payroll_of(c, g));
    EXPECT_EQ(w->politics().employed_police[static_cast<std::size_t>(g)], 1);
}
// ---- the FBI payroll crackdown 0x4F6750 ------------------------------
// Week A counts the police officers on ANY gang's payroll (flag A); > 100
// arms fbi+0x16C. Week B disarms and dismisses count * zeal / 512 random
// officers off each lawyer's list - out of the city (world-removed).
GOC_TEST(justice_law8_fbi_payroll_crackdown) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world(nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);   // re-anchor the moved World's system pointers
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const int g = ai_gang_of(*w);
    const std::size_t law = spawn_hood(*w, g);
    auto& all2 = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all2[law].raw_tag = 27;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    gangs[static_cast<std::size_t>(g)].attorney_index1 =
        static_cast<std::uint32_t>(law) + 1;
    std::vector<std::size_t> cops;
    for (std::size_t i = 0; i < all2.size(); ++i)
        if (all2[i].kind == goc::core::EntityKind::Person && all2[i].alive &&
            (all2[i].raw_tag == 17 || all2[i].raw_tag == 18))
            cops.push_back(i);
    std::printf("  police officers %zu\n", cops.size());
    EXPECT(cops.size() > 101);
    if (cops.size() <= 101) return;
    (void)all;
    // 100 on the payroll never arms the crackdown.
    for (std::size_t k = 0; k < 100; ++k)
        EXPECT(goc::core::payroll_enlist(all2[law], cops[k], const_cast<goc::core::EntityStore&>(w->entities())));
    w->debug_run_fbi_payroll_crackdown();
    EXPECT(!w->justice().fbi().payroll_crackdown);
    // The 101st arms it (week A) - nobody leaves yet.
    EXPECT(goc::core::payroll_enlist(all2[law], cops[100], const_cast<goc::core::EntityStore&>(w->entities())));
    w->debug_run_fbi_payroll_crackdown();
    EXPECT(w->justice().fbi().payroll_crackdown);
    EXPECT_EQ(all2[law].payroll.size(), 101u);
    // Week B: disarm + dismiss 101 * zeal / 512.
    const int zeal = w->justice().fbi().zeal;
    w->debug_run_fbi_payroll_crackdown();
    EXPECT(!w->justice().fbi().payroll_crackdown);
    const std::size_t gone = 101 * static_cast<std::size_t>(zeal) / 512;
    EXPECT_EQ(all2[law].payroll.size(), 101u - gone);
    std::size_t dead = 0;
    for (std::size_t k = 0; k <= 100; ++k)
        if (!all2[cops[k]].alive) ++dead;
    std::printf("  zeal %d: dismissed %zu (list %zu)\n", zeal, dead,
                all2[law].payroll.size());
    EXPECT_EQ(dead, gone);
    EXPECT_EQ(w->politics().employed_police[static_cast<std::size_t>(g)],
              static_cast<int>(101u - gone));
}