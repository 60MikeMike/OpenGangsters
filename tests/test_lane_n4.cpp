// (wave 42, 2026-11-23): GEN-OFFICE-PROMINENCE - the generated office's +0x44 from
// 0x6EC950 off its front (0x6566A0 L725-L755); and a diagnostic for GEN-IDLE-KILLED /
// GEN-IDLE-RAIDS on a generated idle city wired as the app wires it..
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/world.h"
#include "data/names/names_dat.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CellClass;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool n4_env(const char* name) {
#if defined(_MSC_VER)
    char buf[16];
    std::size_t len = 0;
    return getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0;
#else
    return std::getenv(name) != nullptr;
#endif
}

struct N4Gen {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
    std::optional<goc::data::GameConstants> constants;
    std::optional<goc::data::CharGenTable> chargen;
    std::optional<goc::data::CrimeTable> crime;
    std::optional<goc::data::IntTable> suspicion;   // Business Suspicion, 15 a row
};

N4Gen& n4_gen() {
    static N4Gen f = [] {
        N4Gen x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.constants = goc::data::GameConstants::load_from_dir((root / "Data").string());
        x.chargen = goc::data::CharGenTable::load(
            (root / "Data" / "Character Generation.xtx").string());
        x.crime = goc::data::CrimeTable::load_from_dir((root / "Data").string());
        {   // As the app's assets read it (game/app_assets.cpp): decode, 15 ints a row.
            std::ifstream sf(root / "Data" / "Business Suspicion.xtx", std::ios::binary);
            if (sf) {
                const std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(sf),
                                                    std::istreambuf_iterator<char>()};
                const std::vector<std::uint8_t> dec = goc::data::xtx_decode(raw);
                x.suspicion =
                    goc::data::IntTable::parse(std::string(dec.begin(), dec.end()), 15);
            }
        }
        x.ok = x.names.has_value() && x.crime.has_value() && x.suspicion.has_value();
        return x;
    }();
    return f;
}

goc::core::CityGenParams n4_params(std::uint32_t seed) {
    goc::core::CityGenParams p;   // test_sg4.cpp's boot_generated (the app's defaults)
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.difficulty = 1;
    p.ai_difficulty = 1;
    p.starting_cash = 6000;
    p.starting_crew = 6;
    return p;
}

std::optional<goc::core::CityGenResult> n4_generate(std::uint32_t seed, bool with_tables) {
    N4Gen& f = n4_gen();
    if (!f.ok) return std::nullopt;
    return goc::core::generate_city(
        n4_params(seed), f.tables, f.app.ok() ? &f.app : nullptr, &*f.names, f.ver_pool,
        f.hor_pool, f.constants ? &*f.constants : nullptr, f.chargen ? &*f.chargen : nullptr,
        with_tables ? &*f.crime : nullptr, with_tables ? &*f.suspicion : nullptr);
}

// 0x6EC950 for the Office (+0x54 = 10, the default Crime row 44) written out on its own from
// 006EC950.txt: a type-3 front with vt+0xC8 == 0 takes Business Suspicion[10 + 15 * kind]
// 0 / 1 / 2 -> 4x / 2x / 1x; a type-3 front under works, a type-9 front (the Office is in no
// case of the type-9 arm's 0 / 3 / 4 / 5 / 7 / 9 list) and any other cell take 4x.
int n4_office_expected(const Cell* front, const goc::data::CrimeTable& crime,
                       const goc::data::IntTable& cover) {
    const int s = crime[44].suspicion;
    if (front && front->type == 3 && front->works_state == 0) {
        const int c = cover.at(front->biz_kind, 10);
        return c == 0 ? 4 * s : c == 1 ? 2 * s : s;
    }
    return 4 * s;
}

}  // namespace

// The generated office's +0x44 is 0x6EC950's off its front cell (the +0x56 / +0x58 tile), not
// the old stamp 255. Red against cff72f61's src (every office read 255).
GOC_TEST(n4_generated_office_prominence_is_0x6EC950_off_its_front) {
    N4Gen& f = n4_gen();
    if (!f.ok) {
        std::printf("  [skip] no install\n");
        return;
    }
    // The tables as read: Crime row 44 (antiques, the Office's default row) carries
    // suspicion 20; the Office column 10 of Business Suspicion holds 0s and 2s only.
    EXPECT_EQ((*f.crime)[44].suspicion, 20);
    int zeros = 0, ones = 0, twos = 0;
    for (std::size_t k = 0; k < f.suspicion->rows(); ++k) {
        const int c = f.suspicion->at(k, 10);
        zeros += c == 0;
        ones += c == 1;
        twos += c == 2;
    }
    EXPECT_EQ(f.suspicion->rows(), 150u);
    EXPECT_EQ(zeros, 33);
    EXPECT_EQ(ones, 0);
    EXPECT_EQ(twos, 117);

    int offices = 0, at80 = 0, at20 = 0, at255 = 0;
    for (const std::uint32_t seed : {20260715u, 424242u, 0x0FA5073Bu, 0x13780E46u, 7u}) {
        auto r = n4_generate(seed, true);
        EXPECT(r.has_value());
        if (!r) continue;
        for (const Cell& c : r->grid.cells()) {
            if (!c.premises || c.premises->ill_type != 10 || c.type != 2) continue;
            ++offices;
            const Cell* front = r->grid.at(c.premises->tile_col, c.premises->tile_row);
            const int want = n4_office_expected(front, *f.crime, *f.suspicion);
            EXPECT_EQ(static_cast<int>(c.premises->suspicion), want);
            at80 += c.premises->suspicion == 80;
            at20 += c.premises->suspicion == 20;
            at255 += c.premises->suspicion == 255;
            std::printf("  seed %u office (%u,%u) g%d front (%u,%u) type %d kind %u works %u "
                        "cover %d -> +0x44 %u\n",
                        seed, static_cast<unsigned>(c.fine_col), static_cast<unsigned>(c.fine_row),
                        static_cast<int>(c.premises->owner_gang),
                        static_cast<unsigned>(c.premises->tile_col),
                        static_cast<unsigned>(c.premises->tile_row), front ? front->type : -1,
                        front ? static_cast<unsigned>(front->biz_kind) : 0u,
                        front ? static_cast<unsigned>(front->works_state) : 0u,
                        front && front->type == 3 ? f.suspicion->at(front->biz_kind, 10) : -1,
                        static_cast<unsigned>(c.premises->suspicion));
        }
    }
    EXPECT_EQ(offices, 20);   // four gangs, five cities
    EXPECT_EQ(at255, 0);
    EXPECT_EQ(at80 + at20, offices);
    std::printf("  offices %d: 80 x %d, 20 x %d\n", offices, at80, at20);

    // Without the tables the generator keeps its stand-in (the stamp before the port).
    auto r0 = n4_generate(20260715u, false);
    EXPECT(r0.has_value());
    if (r0)
        for (const Cell& c : r0->grid.cells())
            if (c.premises && c.premises->ill_type == 10 && c.type == 2)
                EXPECT_EQ(static_cast<int>(c.premises->suspicion), 255);
}

// premises_base_suspicion's arms (0x6EC950), on staged front cells with the install's tables.
GOC_TEST(n4_premises_base_suspicion_arms_0x6EC950) {
    N4Gen& f = n4_gen();
    if (!f.ok) {
        std::printf("  [skip] no install\n");
        return;
    }
    const goc::data::CrimeTable& crime = *f.crime;
    const goc::data::IntTable& cov = *f.suspicion;
    using goc::core::premises_base_suspicion;
    // Kind 0 (Accountants): Office cover 2; kind 4 (Auction Rooms): Prizefight (11) cover 1;
    // kind 75 (Lumber Merchant): Card Game (0) cover 0.
    EXPECT_EQ(cov.at(0, 10), 2);
    EXPECT_EQ(cov.at(4, 11), 1);
    EXPECT_EQ(cov.at(75, 0), 0);
    Cell shop;
    shop.type = 3;
    shop.cls = CellClass::Business;
    shop.works_state = 0;
    shop.biz_kind = 0;
    EXPECT_EQ(premises_base_suspicion(&shop, 10, 0, crime, cov), 20);   // 1 x row 44
    shop.biz_kind = 4;
    EXPECT_EQ(premises_base_suspicion(&shop, 11, 0, crime, cov), 40);   // 2 x row 56
    shop.biz_kind = 75;
    EXPECT_EQ(premises_base_suspicion(&shop, 0, 0, crime, cov), 80);    // 4 x row 45
    shop.biz_kind = 0;
    shop.works_state = 2;   // vt+0xC8 non-zero: 4x, no cover read
    EXPECT_EQ(premises_base_suspicion(&shop, 10, 0, crime, cov), 80);
    Cell t9;
    t9.type = 9;
    t9.works_state = 0;
    EXPECT_EQ(premises_base_suspicion(&t9, 3, 0, crime, cov), 40);    // dice: 2x
    EXPECT_EQ(premises_base_suspicion(&t9, 10, 0, crime, cov), 80);   // the Office: 4x
    t9.works_state = 1;
    EXPECT_EQ(premises_base_suspicion(&t9, 3, 0, crime, cov), 80);
    Cell lot;
    lot.type = 1;
    EXPECT_EQ(premises_base_suspicion(&lot, 2, 0, crime, cov), 80);
    EXPECT_EQ(premises_base_suspicion(nullptr, 2, 0, crime, cov), 80);
    // The Teamsters (13) fall to the default row 44 (suspicion 20), not row 58 (0).
    EXPECT_EQ(crime[58].suspicion, 0);
    EXPECT_EQ(premises_base_suspicion(nullptr, 13, 0, crime, cov), 80);
}

namespace {

// The app's world: generate with every table the session hands the generator, then the
// session's inject_tables before load_generated (game/session.cpp: inject_tables, then
// generate_city, then World::load_generated).
std::optional<World> n4_boot_app(std::uint32_t seed) {
    N4Gen& f = n4_gen();
    if (!f.ok) return std::nullopt;
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool loaded = a.load(vfs);
    (void)loaded;
    auto r = n4_generate(seed, true);
    if (!r) return std::nullopt;
    World w;
    if (a.actions) w.set_actions_table(&*a.actions);
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.crime_table) w.set_crime_table(&*a.crime_table);
    if (a.game_constants) w.set_constants(&*a.game_constants);
    if (a.suspicion_table) w.set_suspicion_table(&*a.suspicion_table);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.chargen_table) w.set_chargen_table(&*a.chargen_table);
    if (a.hoods_table) w.set_hoods_table(&*a.hoods_table);
    if (a.names_dat) w.set_names(&*a.names_dat);
    w.set_economics_table(a.econ ? &*a.econ : nullptr);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    if (!w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                          std::move(r->entities), r->victory))
        return std::nullopt;
    w.set_economy_strength(100);
    w.set_opponents_ai(1);
    w.set_ticks_per_week(24000);
    w.scheduler().set_speed_level(4);
    return w;
}

}  // namespace

// Diagnostic (GOC_N4_DIAG=1): on a generated idle city wired as the app wires it, per seed the
// week each rival first knows the human's HQ office / front, every rival man holding a Kill
// on the human's boss (first sight per man and phase, his distance to the boss) and the end.
GOC_TEST(n4_diag_generated_idle_kill_on_the_boss) {
    if (!n4_env("GOC_N4_DIAG")) {
        std::printf("  (skipped: set GOC_N4_DIAG=1 to run)\n");
        return;
    }
    for (const std::uint32_t seed : {20260715u, 424242u, 0x0FA5073Bu, 0x13780E46u}) {
        auto w = n4_boot_app(seed);
        EXPECT(w.has_value());
        if (!w || !w->grid()) continue;
        std::size_t human = 0;
        for (std::size_t g = 0; g < w->gangs().size(); ++g)
            if (w->gangs()[g].human) human = g;
        const int hc = w->gangs()[human].hq_col, hr = w->gangs()[human].hq_row;
        const Cell* hq = w->grid()->at(static_cast<std::uint32_t>(hc), static_cast<std::uint32_t>(hr));
        const Cell* fr = hq && hq->premises ? w->grid()->at(hq->premises->tile_col,
                                                           hq->premises->tile_row)
                                            : nullptr;
        const std::uint32_t boss1 = w->designated_boss_index1(human);
        std::printf("  seed %u: human g%zu HQ (%d,%d) +0x44 %u front (%d,%d) boss #%u\n", seed,
                    human, hc, hr, hq && hq->premises ? hq->premises->suspicion : 0u,
                    fr ? fr->fine_col : -1, fr ? fr->fine_row : -1, boss1 ? boss1 - 1 : 0u);
        std::array<int, 4> hq_wk{-1, -1, -1, -1}, fr_wk{-1, -1, -1, -1};
        std::map<std::pair<std::size_t, int>, int> seen;   // (man, phase) -> first week
        int guard = 0;
        while (w->week() < 14 && w->outcome() == goc::core::Outcome::None && ++guard < 400000) {
            w->advance(0.25);
            for (int g = 0; g < 4; ++g) {
                if (g == static_cast<int>(human)) continue;
                if (hq && hq_wk[static_cast<std::size_t>(g)] < 0 && hq->known_to(g))
                    hq_wk[static_cast<std::size_t>(g)] = static_cast<int>(w->week());
                if (fr && fr_wk[static_cast<std::size_t>(g)] < 0 && fr->known_to(g))
                    fr_wk[static_cast<std::size_t>(g)] = static_cast<int>(w->week());
            }
            if (!boss1) continue;
            const auto& all = w->entities().all();
            const Entity& boss = all[boss1 - 1];
            for (std::size_t i = 0; i < all.size(); ++i) {
                const Entity& e = all[i];
                if (e.kind != EntityKind::Person || !e.alive || e.gang < 0 || e.gang > 3 ||
                    e.gang == static_cast<int>(human))
                    continue;
                const auto* q = w->orders().queue(i);
                const auto* o = q ? q->current() : nullptr;
                if (!o || o->target_index1 != boss1) continue;
                if (o->kind != goc::core::OrderKind::KillPerson &&
                    o->kind != goc::core::OrderKind::AssaultPerson)
                    continue;
                const auto key = std::make_pair(i, static_cast<int>(o->kind) * 16 + o->phase());
                if (seen.count(key)) continue;
                seen[key] = static_cast<int>(w->week());
                const int d = std::max(std::abs(static_cast<int>(e.fine_col) - boss.fine_col),
                                       std::abs(static_cast<int>(e.fine_row) - boss.fine_row));
                std::printf("    wk %u g%d #%zu %s ph %d at (%u,%u) boss (%u,%u) alive %d d %d\n",
                            w->week(), e.gang, i,
                            o->kind == goc::core::OrderKind::KillPerson ? "Kill" : "Assault",
                            o->phase(), static_cast<unsigned>(e.fine_col),
                            static_cast<unsigned>(e.fine_row), static_cast<unsigned>(boss.fine_col),
                            static_cast<unsigned>(boss.fine_row), boss.alive ? 1 : 0, d);
            }
        }
        std::printf("  seed %u: HQ known wk g1 %d g2 %d g3 %d | front g1 %d g2 %d g3 %d | end wk %u "
                    "outcome %d cash %lld\n",
                    seed, hq_wk[1], hq_wk[2], hq_wk[3], fr_wk[1], fr_wk[2], fr_wk[3], w->week(),
                    static_cast<int>(w->outcome()), static_cast<long long>(w->gangs()[human].cash));
    }
}
