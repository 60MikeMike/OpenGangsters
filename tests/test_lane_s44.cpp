// (wave 36): CLASS30-READERS. Retail's gang boss is the gang's 0x844
// command object, person class 30 (set @0x6CB196 by 0x6CBE10); the recode spawns
// him with raw_tag 31, so the class switches that list 28 / 29 / 31 but not 30 took
// him on their field arm. Each pin stages Scene1's own designated boss (or a
// person flagged as the command) and reads the retail arm.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/bout.h"
#include "core/entity/person_class.h"
#include "core/fire/fire_system.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "game/frame_context.h"
#include "game/ui/biz_popup.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// Scene1 loaded in place (the World never moves), with the Crime table.
struct Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

std::size_t human_of(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// The first rival gang with a designated boss; SIZE_MAX if none.
std::size_t rival_with_boss(const World& w, std::size_t human) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (g != human && w.designated_boss_index1(g) != 0) return g;
    return SIZE_MAX;
}

std::vector<Entity>& store(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// The first live person of gang g with class `tag` who is not the command.
std::size_t member_of(World& w, std::size_t g, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(g) && all[i].raw_tag == tag &&
            w.designated_boss_index1(g) != i + 1)
            return i;
    return SIZE_MAX;
}

struct CountingRng final : goc::core::IRng {
    int calls = 0;
    std::uint32_t next_u32() override {
        ++calls;
        return 6;   // & 3 -> 2 -> class 3
    }
    void seed(std::uint32_t) override {}
};

}  // namespace

// ---- combat ------------------------------------------------------------------

// The helper reads the command off the gang's command index, and a raw-28 lieutenant
// record off his type_index (class 31).
GOC_TEST(s44_person_class_names_the_command_and_the_lieutenant_record) {
    goc::core::GangCommands cmd{0, 7, 0, 0};
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 31;
    e.gang = 1;
    EXPECT_EQ(goc::core::person_class(e, 7, &cmd), 30);
    EXPECT_EQ(goc::core::person_class(e, 8, &cmd), 31);
    EXPECT_EQ(goc::core::person_class(e, 7, nullptr), 31);
    e.raw_tag = 28;
    e.type_index = 31;
    EXPECT_EQ(goc::core::person_class(e, 8, &cmd), 31);
    e.type_index = 28;
    EXPECT_EQ(goc::core::person_class(e, 8, &cmd), 28);
    e.gang = -1;
    EXPECT(!goc::core::is_gang_command(e, 7, &cmd));
}

// 0x516860 @0x5168B3 and 0x465150 @0x4651D4: class 30 is a default case of both
// jumptables, so the boss rolls rng & 3 + 1 (one draw each, RNG tags 0x188 / 0x155)
// instead of the Stealth dodge.
GOC_TEST(s44_boss_rolls_the_default_dodge_in_fire_and_close_combat) {
    using OS = goc::core::OrderSystem;
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 31;
    e.stealth = 200;   // the Stealth arm would read (200 >> 3) + 1 = 26
    {
        CountingRng rng;
        EXPECT_EQ(OS::fire_defender_class(e, rng, false), 26);
        EXPECT_EQ(OS::cc_defender_class(e, rng, false), 26);
        EXPECT_EQ(rng.calls, 0);
    }
    {
        CountingRng rng;
        EXPECT_EQ(OS::fire_defender_class(e, rng, true), 3);
        EXPECT_EQ(OS::cc_defender_class(e, rng, true), 3);
        EXPECT_EQ(rng.calls, 2);
    }
    // The goal-13 swing (0x465150 off the anim set): the command draws 0x155 too.
    goc::data::HitDamageTables t{};
    Entity a = e;
    a.raw_tag = 29;
    {
        CountingRng rng;
        (void)goc::core::bout_swing(t, a, e, rng, false);
        EXPECT_EQ(rng.calls, 2);   // 0x156, 0x157
    }
    {
        CountingRng rng;
        (void)goc::core::bout_swing(t, a, e, rng, true);
        EXPECT_EQ(rng.calls, 3);   // 0x155, 0x156, 0x157
    }
}

// ---- fire --------------------------------------------------------------------

// 0x524820: the occupant table @0x524C17 puts class 30 under "default, cases
// 21-27,30" (flat 32), the perpetrator test @0x524C8B compares 1Ch / 1Fh / 1Dh only.
// A Stealth-200 boss on a bombed cell (bar 32 + 40 = 72) dies; a bomb planted by a
// boss draws no tough answer from a surviving sergeant.
GOC_TEST(s44_blast_boss_takes_the_flat_defence_and_draws_no_answer) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = store(w);
    const std::size_t human = human_of(w);
    const std::size_t rg = rival_with_boss(w, human);
    EXPECT(rg != SIZE_MAX);
    if (rg == SIZE_MAX) return;
    const std::size_t boss = w.designated_boss_index1(rg) - 1;
    const std::size_t my_boss = w.designated_boss_index1(human) - 1;
    const std::size_t lt = member_of(w, rg, 28);
    const std::size_t sgt = member_of(w, rg, 29);   // re-staged as a sergeant
    EXPECT(lt != SIZE_MAX && sgt != SIZE_MAX);
    if (lt == SIZE_MAX || sgt == SIZE_MAX) return;
    goc::core::Cell* c = nullptr;
    for (auto& cc : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!cc.is_business() || cc.biz_kind == 0x80) continue;
        if (cc.master_col != 0xFFFF || cc.master_row != 0xFFFF) continue;
        if (cc.works_weeks > 0 || cc.runner_gang >= 0) continue;
        c = &cc;
        break;
    }
    EXPECT(c != nullptr);
    if (!c) return;
    for (std::size_t i : {boss, lt, sgt}) {
        all[i].fine_col = c->fine_col;
        all[i].fine_row = c->fine_row;
        all[i].stealth = 200;
    }
    all[sgt].raw_tag = 18;
    all[sgt].gang = -1;
    all[sgt].police_stats[0] = 200;
    all[my_boss].fine_col = static_cast<std::uint16_t>(c->fine_col + 6);
    all[my_boss].fine_row = c->fine_row;
    goc::core::FireContext fc;
    fc.grid = const_cast<goc::core::CityGrid*>(w.grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    std::vector<goc::core::WorksDressingEvent> dressing;
    fc.dressing = &dressing;
    goc::core::DefaultRng rng(7);
    w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, /*bomb*/ 1,
                                 static_cast<std::uint32_t>(my_boss) + 1, rng);
    EXPECT(!all[boss].alive);   // flat 32 < 72
    EXPECT(all[lt].alive);      // the field rank's Stealth 200 rides it out
    EXPECT(all[sgt].alive);
    int answers = 0;
    for (const auto& ev : dressing)
        if (ev.kind == goc::core::WorksDressingEvent::Kind::ToughReaction) ++answers;
    EXPECT_EQ(answers, 0);   // the perpetrator is class 30
    std::printf("  boss %zu burns, lieutenant %zu and sergeant %zu live, %d answers\n", boss, lt,
                sgt, answers);
}

// ---- kidnap ------------------------------------------------------------------

// 0x4D45B0's jumptable @0x4D5785 takes cases 28 and 31 to the prisoner record
// (0x4D5A1B); class 30 is a default case (0x4D59FD): a kidnapped boss tells nothing.
GOC_TEST(s44_kidnapped_boss_keeps_no_prisoner_record) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = store(w);
    const std::size_t human = human_of(w);
    const std::size_t rg = rival_with_boss(w, human);
    const std::size_t mine = member_of(w, human, 28);
    EXPECT(rg != SIZE_MAX && mine != SIZE_MAX);
    if (rg == SIZE_MAX || mine == SIZE_MAX) return;
    const std::size_t boss = w.designated_boss_index1(rg) - 1;
    const auto bbit = static_cast<std::uint8_t>(1u << human);
    for (auto& e : all)
        if (e.gang == static_cast<int>(rg))
            e.identity_known_mask = static_cast<std::uint8_t>(e.identity_known_mask & ~bbit);
    all[boss].age_base = 80;
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(mine) + 1;
    ab.captive_index1 = static_cast<std::uint32_t>(boss) + 1;
    w.orders().draw_prisoner_told(ab, w.entities_mutable());
    EXPECT(ab.told_persons.empty());
    EXPECT(ab.told_cells.empty());
}

// ---- orders ------------------------------------------------------------------

// 0x4DD1B0 @0x4DD2A1-@0x4DD2A9 compares 1Dh / 1Ch / 1Fh: a known rival boss alone on
// the goal cell is no danger, and the walk proceeds.
GOC_TEST(s44_a_rival_boss_on_the_goal_cell_does_not_stop_the_squad) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = store(w);
    const std::size_t human = human_of(w);
    const std::size_t rg = rival_with_boss(w, human);
    const std::size_t mine = member_of(w, human, 29);
    EXPECT(rg != SIZE_MAX && mine != SIZE_MAX);
    if (rg == SIZE_MAX || mine == SIZE_MAX) return;
    const std::size_t boss = w.designated_boss_index1(rg) - 1;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    gangs[human].stance[rg] = 3;
    const auto rbit = static_cast<std::uint8_t>(1u << rg);
    const auto hbit = static_cast<std::uint8_t>(1u << human);
    all[mine].identity_known_mask = static_cast<std::uint8_t>(all[mine].identity_known_mask | rbit);
    all[mine].squad.clear();
    all[boss].identity_known_mask = static_cast<std::uint8_t>(all[boss].identity_known_mask | hbit);
    const std::uint16_t col = static_cast<std::uint16_t>(all[mine].fine_col + 3);
    const std::uint16_t row = all[mine].fine_row;
    // Nobody else of a rival gang stands there.
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != boss && all[i].fine_col == col && all[i].fine_row == row) all[i].fine_col += 40;
    all[boss].fine_col = col;
    all[boss].fine_row = row;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    EXPECT(w.orders().squad_proceeds(all[mine], o, col, row, w.entities()));
    // A rival lieutenant there does stop it (the 28 / 29 / 31 arm).
    const std::size_t lt = member_of(w, rg, 28);
    if (lt != SIZE_MAX) {
        all[lt].identity_known_mask = static_cast<std::uint8_t>(all[lt].identity_known_mask | hbit);
        all[lt].fine_col = col;
        all[lt].fine_row = row;
        EXPECT(!w.orders().squad_proceeds(all[mine], o, col, row, w.entities()));
    }
}

// ---- suspicion ---------------------------------------------------------------

// 0x4DB700's jumptable @0x4DB8C3 sends cases 28 / 29 / 31 to the tenth (0x4DB8D1);
// class 30 is a default case (0x4DB8D9): killing the boss heats the full byte.
GOC_TEST(s44_killing_the_boss_heats_the_full_suspicion) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr && ctx->crime.has_value());
    if (!ctx || !ctx->crime) return;
    World& w = ctx->w;
    auto& all = store(w);
    const std::size_t human = human_of(w);
    const std::size_t rg = rival_with_boss(w, human);
    const std::size_t perp = member_of(w, human, 29);
    const std::size_t lt = member_of(w, rg, 28);
    EXPECT(rg != SIZE_MAX && perp != SIZE_MAX && lt != SIZE_MAX);
    if (rg == SIZE_MAX || perp == SIZE_MAX || lt == SIZE_MAX) return;
    const std::size_t boss = w.designated_boss_index1(rg) - 1;
    for (auto& e : all)   // no team mates share the heat
        if (e.crew_leader_index1 == perp + 1) e.crew_leader_index1 = 0;
    goc::core::DefaultRng rng(3);
    const auto file = [&](std::size_t victim) {
        all[perp].suspicion = 0;
        w.justice().file_crime(26, w.entities_mutable(), perp,
                               static_cast<std::uint32_t>(victim) + 1, all[perp].fine_col,
                               all[perp].fine_row, w.grid(), rng);
        return static_cast<int>(all[perp].suspicion);
    };
    const int on_lt = file(lt);
    const int on_boss = file(boss);
    std::printf("  Kill suspicion: lieutenant %d, boss %d\n", on_lt, on_boss);
    EXPECT(on_boss > 59);
    EXPECT_EQ(on_lt, on_boss / 10);
}

// ---- meetings ----------------------------------------------------------------

// 0x5226D0: the command is never checked in (both arms send class 30 out), and a
// lieutenant record (class 31: the recode's raw 28 / type 31) takes the host's crew
// over (0x522B12): the host is rebuilt as a hood under him.
GOC_TEST(s44_meeting_lieutenant_record_takes_over_and_the_boss_is_not_summoned) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = store(w);
    const std::size_t human = human_of(w);
    const std::size_t g = rival_with_boss(w, human);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    const std::size_t boss = w.designated_boss_index1(g) - 1;
    std::size_t host = SIZE_MAX, lieut = SIZE_MAX, hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() ||
            e.gang != static_cast<int>(g) || i == boss)
            continue;
        if (e.raw_tag == 28 && e.type_index == 31) {
            if (host == SIZE_MAX) host = i;
            else if (lieut == SIZE_MAX) lieut = i;
        } else if (e.raw_tag == 29 && hood == SIZE_MAX) {
            hood = i;
        }
    }
    EXPECT(host != SIZE_MAX && lieut != SIZE_MAX && hood != SIZE_MAX);
    if (host == SIZE_MAX || lieut == SIZE_MAX || hood == SIZE_MAX) return;
    const auto i1 = [](std::size_t i) { return static_cast<std::uint32_t>(i) + 1; };
    goc::core::DefaultRng rng(5);
    const std::uint32_t mid = w.meetings().create(
        static_cast<int>(g), i1(host), {i1(hood), i1(lieut), i1(boss)}, {},
        w.entities_mutable(), w.orders(), w.movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;
    const goc::core::Meeting& m = w.meetings().meetings().back();
    EXPECT(std::find(m.en_route.begin(), m.en_route.end(), i1(boss)) == m.en_route.end());
    // Host first, then the hood, then the lieutenant arrive.
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    const auto pump = [&](std::size_t who) {
        all[who].fine_col = m.anchor_col;
        all[who].fine_row = m.anchor_row;
        for (int k = 0; k < 64; ++k)
            w.meetings().tick(w.entities_mutable(), w.orders(), w.movement(), gangs, w.grid(),
                              w.ticks_per_week());
    };
    for (std::size_t who : {host, hood, lieut}) {
        all[who].fine_col = static_cast<std::uint16_t>(m.anchor_col + 30);
        all[who].fine_row = m.anchor_row;
    }
    pump(host);
    pump(hood);
    pump(lieut);
    EXPECT_EQ(static_cast<int>(all[host].raw_tag), 29);           // rebuilt as a hood
    EXPECT_EQ(all[host].head_index1, i1(lieut));
    EXPECT_EQ(all[hood].head_index1, i1(lieut));           // the crew is his
    EXPECT_EQ(static_cast<int>(all[lieut].raw_tag), 28);          // still a head
}

// ---- street look ----------------------------------------------------------------

// The command's vt+0x5C is 0x5D6B70, not 0x4C9A60 (vtable off_781428): handing the boss
// a "threat spotted" event runs none of the head's dispatch.
GOC_TEST(s44_street_look_event_to_the_boss_runs_no_head_dispatch) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    const std::size_t human = human_of(w);
    const std::size_t rg = rival_with_boss(w, human);
    EXPECT(rg != SIZE_MAX);
    if (rg == SIZE_MAX) return;
    const std::size_t boss = w.designated_boss_index1(human) - 1;
    const std::size_t threat = member_of(w, rg, 29);
    const std::size_t lt = member_of(w, human, 28);
    EXPECT(threat != SIZE_MAX && lt != SIZE_MAX);
    if (threat == SIZE_MAX || lt == SIZE_MAX) return;
    w.orders().clear(boss);
    w.orders().clear(lt);
    const auto before = w.street_look_stats().event0;
    w.debug_street_look_event(boss, threat, 0);
    EXPECT_EQ(w.street_look_stats().event0, before);
    w.debug_street_look_event(lt, threat, 0);   // a head of his runs it
    EXPECT_EQ(w.street_look_stats().event0, before + 1);
}

// ---- street selection ----------------------------------------------------------

namespace {

struct S44StreetRig {
    rev3::BookRig book;
    goc::game::ui::RooftopWindow rooftop{book.assets};
    goc::game::ui::CityPlanWindow city_plan{book.assets};
    goc::game::ui::StreetScreen street{book.world, *book.wq, book.assets, rooftop, city_plan};
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup{
        *book.ctx, *book.wq, book.cues,
        [](std::uint32_t) -> const goc::assets::Sprite* { return nullptr; }, book.st.roster,
        book.st.roster_sel};
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    bool ok = false;
    int hq_col = -1, hq_row = -1;

    explicit S44StreetRig(const char* tag) : book(tag) {
        ok = book.load() && book.session->view != nullptr;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
        if (!ok) return;
        street.view = book.session->view.get();
        for (const goc::core::GangDef& g : book.world.gangs())
            if (g.human && g.hq_col >= 0) {
                hq_col = g.hq_col;
                hq_row = g.hq_row;
            }
    }
    goc::game::FrameContext frame() { return {fb, cam, 1, sel}; }
    const std::vector<Entity>& all() const { return book.world.entities().all(); }
    bool flat_cell(int n, int& col, int& row) const {
        const goc::core::CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const goc::core::Cell* cell =
                        g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
                    if (!cell || cell->type != 0 || cell->levels.size() > 1) continue;
                    if (n-- == 0) {
                        col = c;
                        row = rr;
                        return true;
                    }
                }
        return false;
    }
    void stand_outdoors(std::size_t i, int n) {
        int c = 0, r = 0;
        if (!flat_cell(n, c, r)) return;
        Entity& e = book.ent(i);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = 48;
        e.sub_y = 48;
    }
    void map_point(std::size_t i, float& sx, float& sy) const {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.world_to_screen(static_cast<float>(wx + wy),
                            static_cast<float>((wy - wx) / 2 - 48 - 1),
                            static_cast<float>(fb.w), static_cast<float>(fb.h), sx, sy);
    }
    void look_at(std::size_t i) {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy), static_cast<float>((wy - wx) / 2 - 49));
    }
    bool press_man(std::size_t who, bool ctrl) {
        float px = 0.0f, py = 0.0f;
        map_point(who, px, py);
        py -= 20.0f;
        goc::platform::InputFrame in;
        in.clicked = true;
        in.ctrl = ctrl;
        in.click_x = in.mouse_x = px;
        in.click_y = in.mouse_y = py;
        auto fc = frame();
        street.world_click(fc, in, chip, popup, false);
        return street.person_at(fc, px, py) == who;
    }
    bool in_list(std::size_t who) const {
        const auto l = street.street_selection_list();
        return std::find(l.begin(), l.end(), who) != l.end();
    }
};

}  // namespace

// 0x70C0D0 @0x70C0DE-@0x70C0EA compares 1Ch / 1Dh / 1Fh: the player never selects
// (nor orders) his own boss, the command object, on the street.
GOC_TEST(s44_the_player_cannot_select_his_boss_on_the_street) {
    S44StreetRig r("s44_sel");
    if (!r.ok || !r.book.assets.winicons_bank || r.hq_col < 0) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const int h = r.book.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    const std::uint32_t b1 = r.book.world.designated_boss_index1(static_cast<std::size_t>(h));
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    const std::size_t boss = b1 - 1;
    r.stand_outdoors(boss, 0);
    r.look_at(boss);
    EXPECT(r.press_man(boss, false));   // he is drawn and under the mouse
    EXPECT(!r.in_list(boss));
    EXPECT(r.press_man(boss, true));
    EXPECT(!r.in_list(boss));
}

// ---- group D -----------------------------------------------------------------------

// 0x6DBFE0 walks the command's own lists (a1 = the 0x844 command: +0xFC / +0x11C), so
// the command is no node of the dispatch arming and keeps his hands empty.
GOC_TEST(s44_the_dispatch_arming_does_not_arm_the_boss) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = store(w);
    const std::size_t human = human_of(w);
    const std::size_t rg = rival_with_boss(w, human);
    const std::size_t hood = rg != SIZE_MAX ? member_of(w, rg, 29) : SIZE_MAX;
    EXPECT(rg != SIZE_MAX && hood != SIZE_MAX);
    if (rg == SIZE_MAX || hood == SIZE_MAX) return;
    const std::size_t boss = w.designated_boss_index1(rg) - 1;
    all[boss].weapon = 0;
    all[hood].weapon = 0;
    w.debug_arm_dispatched(rg, {});
    EXPECT_EQ(static_cast<int>(all[boss].weapon), 0);
    EXPECT(all[hood].weapon != 0);   // a list man is armed
}
