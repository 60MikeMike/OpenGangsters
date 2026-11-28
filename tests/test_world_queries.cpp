// pins: the read-only World query layer the app shell
// moved out of run() (game/world_queries.h), on the stock Scene1 world.
// The FND steps are behaviour-preserving: each query is pinned against the
// app's former inline logic, re-derived here by brute force.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/cell_info.h"
#include "game/world_queries.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

std::optional<goc::core::World> wq_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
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

}  // namespace

// ---- the human gang ----------------------------------------------------------
GOC_TEST(world_queries_human_gang) {
    // No gangs: -1 / the 0 slot fallback.
    const goc::core::World empty;
    EXPECT_EQ(goc::game::human_gang_idx(empty), -1);
    EXPECT_EQ(goc::game::human_gang_slot(empty), static_cast<std::size_t>(0));
    auto w = wq_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int h = goc::game::human_gang_idx(*w);
    EXPECT(h >= 0);
    if (h < 0) return;
    // The FIRST human gang — and the only one (the invariant the
    // first-match lookup rests on: exactly one gang carries the flag).
    int humans = 0, first = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) {
            ++humans;
            if (first < 0) first = static_cast<int>(g);
        }
    EXPECT_EQ(humans, 1);
    EXPECT_EQ(h, first);
    EXPECT_EQ(goc::game::human_gang_slot(*w), static_cast<std::size_t>(h));
}

// ---- the book roster (clip_rebuild_roster's query) ------------------------
GOC_TEST(world_queries_gang_roster) {
    auto w = wq_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int h = goc::game::human_gang_idx(*w);
    const auto& all = w->entities().all();
    // Brute force: every live human-gang Person of tag 28, in order, less the
    // section-15 team / owner records (T1 re-pin, main's approval: 0x450F80 cases 28 / 31
    // put them on the city's mobile list, not on a gang list; C13's team list).
    // U13 re-pin (main's approval): the roster 0x5FF5E0 (L174-L178) walks gang +0xFC
    // alone - GangCommand_Load 0x4474A0 banks the first 0x284 list there, the 0x160
    // owners on +0x1BC and the hoods on +0x13C / +0x15C - so the boss, the hoods and the
    // authored owners are no rows.
    std::vector<std::uint32_t> owners;
    if (w->scenario_extras().gang_detail.ok && h >= 0 && h < 4)
        for (const auto& m :
             w->scenario_extras().gang_detail.gangs[static_cast<std::size_t>(h)].owners)
            owners.push_back(m.id);
    const auto owner = [&](const goc::core::Entity& e) {
        return e.source_section == 6 + h &&
               std::find(owners.begin(), owners.end(), e.id) != owners.end();
    };
    std::vector<std::size_t> want;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.gang == h && e.raw_tag == 28 && e.source_section != 15 && !owner(e))
            want.push_back(i);
    }
    EXPECT(!want.empty());
    const std::vector<std::size_t> r8 = goc::game::gang_roster(*w);
    std::vector<std::size_t> want8(want.begin(),
                                   want.begin() + std::min<std::size_t>(
                                                      8, want.size()));
    EXPECT(r8 == want8);
    EXPECT(r8.size() <= 8u);
    // The cap is the only truncation.
    EXPECT(goc::game::gang_roster(*w, 1000) == want);
    const std::vector<std::size_t> r2 = goc::game::gang_roster(*w, 2);
    EXPECT_EQ(r2.size(), std::min<std::size_t>(2, want.size()));
    for (std::size_t i = 0; i < r2.size(); ++i) EXPECT_EQ(r2[i], want[i]);
}

// ---- the WorldQueries identity / place / order / business layer --
namespace {

std::optional<goc::data::NamesDat> wq_names() {
    return goc::data::NamesDat::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Names" / "Names.dat").string());
}

std::optional<goc::data::EconomicsTable> wq_econ() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx",
                    std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                  std::istreambuf_iterator<char>()};
    const auto dec = goc::data::xtx_decode(raw);
    return goc::data::EconomicsTable::parse(
        std::string(dec.begin(), dec.end()));
}

}  // namespace

GOC_TEST(world_queries_text_helpers) {
    using goc::game::wrap_text;
    // 7 px/char without a font: "aaa bbb" = 49 fits 49, the next word breaks.
    const auto l = wrap_text(nullptr, "aaa bbb ccc", 49);
    EXPECT_EQ(l.size(), 2u);
    if (l.size() == 2) {
        EXPECT(l[0] == "aaa bbb");
        EXPECT(l[1] == "ccc");
    }
    EXPECT(wrap_text(nullptr, "", 10).empty());
    // A single over-long word stays whole (never split mid-word).
    const auto one = wrap_text(nullptr, "abcdefghij", 7);
    EXPECT_EQ(one.size(), 1u);
    // verb_caption: the Tooltips.dat row, else the table's fallback.
    const goc::game::ui::BookVerb v{0x0E, 0, 3, "Patrol", false, false};
    EXPECT(goc::game::verb_caption(v, {}) == "Patrol");
    EXPECT(goc::game::verb_caption(v, {"a", "b", "c", "PATROL AREA"}) ==
           "PATROL AREA");
    EXPECT(goc::game::verb_caption(v, {"a", "b", "c", ""}) == "Patrol");
    // The menu's leader display name.
    EXPECT(goc::game::leader_initial_name("Luigi", "Hothouse") ==
           "L. Hothouse");
    EXPECT(goc::game::leader_initial_name("", "Hothouse") == "Hothouse");
}

GOC_TEST(world_queries_person_identity) {
    auto w = wq_scene1();
    auto names = wq_names();
    if (!w || !names) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const goc::game::WorldQueries q{*w, &*names, nullptr};
    const goc::game::WorldQueries bare{*w, nullptr, nullptr};
    const auto& all = w->entities().all();
    const std::vector<std::size_t> roster = goc::game::gang_roster(*w);
    EXPECT(!roster.empty());
    int plain = 0, bosses = 0;
    for (std::size_t pos = 0; pos < roster.size(); ++pos) {
        const std::size_t idx = roster[pos];
        const goc::core::Entity& e = all[idx];
        // The name is the person's own identity bytes (T1 re-pin, main's approval: retail's
        // getters 0x461A90 / 0x461AC0 over +0x3C / +0x3D / ethnic; test_lane_t1 pins the
        // literal Scene1 names).
        EXPECT(q.person_name(e) == goc::core::person_full_name(&*names, e));
        EXPECT(bare.person_name(e).empty());
        std::string nick, sur;
        EXPECT(q.person_ident(e, nick, sur));
        EXPECT(!bare.person_ident(e, nick, sur));
        const std::string bn = q.designated_boss_name(idx);
        const std::string ns = q.person_nick_sur(idx);
        if (!bn.empty()) {
            // The designated boss shows his authored display name.
            ++bosses;
            EXPECT_EQ(e.raw_tag, 31);
            EXPECT(ns == bn);
            EXPECT(bare.person_nick_sur(idx) == bn);
        } else {
            ++plain;
            std::string n2, s2;
            q.person_ident(e, n2, s2);
            EXPECT(ns == "\"" + n2 + "\"" + (s2.empty() ? "" : " " + s2));
            EXPECT(bare.person_nick_sur(idx).empty());
            // member_label without pools: the 1-based roster position.
            EXPECT(bare.member_label(idx, roster) ==
                   std::string(e.raw_tag == 28 ? "Lieutenant " : "Hood ") +
                       std::to_string(pos + 1));
        }
        EXPECT(q.member_label(idx, roster) == ns);
        const char* rank = e.raw_tag == 31   ? "Boss"
                           : e.raw_tag == 28 ? "Lieutenant"
                                             : "Gangster";
        EXPECT(q.person_rank_name(idx) == std::string(rank) + " " + ns);
    }
    EXPECT(plain > 0);
    EXPECT(bosses <= 1);
    EXPECT(q.designated_boss_name(all.size() + 5).empty());
    EXPECT(q.person_nick_sur(all.size() + 5).empty());
}

GOC_TEST(world_queries_orders_and_members) {
    auto w = wq_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const goc::game::WorldQueries q{*w, nullptr, nullptr};
    const auto& all = w->entities().all();
    const int h = goc::game::human_gang_idx(*w);
    const std::vector<std::size_t> roster = goc::game::gang_roster(*w);
    EXPECT(!roster.empty());
    if (roster.empty()) return;
    // Out of range / no queue.
    EXPECT(q.order_status_text(all.size() + 3) == "No current orders.");
    for (std::size_t idx : roster) {
        const goc::core::OrderQueue* oq = w->orders().queue(idx);
        if (oq == nullptr || !oq->has_current())
            EXPECT(q.order_status_text(idx) == "No current orders.");
        EXPECT(q.live_member(idx));
    }
    EXPECT(!q.live_member(all.size()));
    // A rival's member is not ours.
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang >= 0 && all[i].gang != h) {
            EXPECT(!q.live_member(i));
            break;
        }
    // popup_unit: the selected roster unit when free, else the first free
    // field unit in store order.
    std::size_t first_free = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && first_free == SIZE_MAX; ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.gang == h &&
            (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) &&
            !e.arrested && !e.custody && e.jail_weeks == 0)
            first_free = i;
    }
    EXPECT(q.popup_unit({}, 0) == first_free);
    const std::size_t last = roster.size() - 1;
    EXPECT(q.popup_unit(roster, static_cast<int>(last)) == roster[last]);
    // roster_sel clamps into the roster.
    EXPECT(q.popup_unit(roster, 99) == roster[last]);
    EXPECT(q.popup_unit(roster, -4) == roster[0]);
}

GOC_TEST(world_queries_places_and_business) {
    auto w = wq_scene1();
    auto econ = wq_econ();
    if (!w || !econ || !w->grid()) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const goc::game::WorldQueries q{*w, nullptr, &*econ};
    const goc::game::WorldQueries noecon{*w, nullptr, nullptr};
    const goc::core::CityGrid& g = *w->grid();
    const int h = goc::game::human_gang_idx(*w);
    int biz = 0, named = 0;
    for (std::uint32_t r = 0; r < g.fine_height(); r += 3) {
        for (std::uint32_t c = 0; c < g.fine_width(); c += 3) {
            const int fc = static_cast<int>(c), fr = static_cast<int>(r);
            const goc::core::Cell* cell = g.at(c, r);
            if (!cell) continue;
            // biz_cell = the master of the clicked cell.
            const goc::core::Cell* m = q.biz_cell(fc, fr);
            EXPECT(m == goc::game::resolve_master(g, *cell));
            // place_label: the venue name when there is one, else the
            // street grammar (never a raw cell reference).
            const std::string pn = q.cell_place_name(fc, fr);
            const std::string pl = q.place_label(fc, fr);
            EXPECT(pl == (pn.empty() ? w->location_text(fc, fr) : pn));
            EXPECT(noecon.cell_place_name(fc, fr).empty());
            if (!pn.empty()) ++named;
            if (!m || !m->is_business()) continue;
            ++biz;
            // KNOWN = known_to(human) || OURS.
            EXPECT_EQ(q.biz_known(m), m->known_to(h) || q.biz_ours(m));
            // A masked venue reads "Unknown" exactly when neither known nor
            // run by the player.
            if (!pn.empty())
                EXPECT_EQ(pn == "Unknown", !m->known_to(h) && !q.biz_ours(m));
            // The gates never enable a sack without a manager of ours.
            const goc::game::BizActionGates ga = q.biz_action_gates(fc, fr);
            EXPECT_EQ(ga.manager, q.biz_manager(fc, fr));
            if (ga.sack_ok) EXPECT(ga.manager != SIZE_MAX);
            // The exterior card for an unknown business: one appearance row.
            goc::game::CellInfo info;
            info.is_business = true;
            const auto body = q.biz_body_lines(info, m, nullptr, 216);
            if (!q.biz_known(m)) {
                EXPECT_EQ(body.size(), 1u);
                if (!body.empty())
                    EXPECT(body[0].text.rfind("Business appears to be ", 0) ==
                           0);
            } else {
                EXPECT(!body.empty());
            }
        }
    }
    EXPECT(biz > 0);
    EXPECT(named > 0);
    EXPECT(!q.biz_ours(nullptr));
    EXPECT(!q.biz_known(nullptr));
    // A non-business wraps its one-liner at the given width.
    goc::game::CellInfo plain;
    plain.type_text = "aaa bbb ccc";
    const auto pl = q.biz_body_lines(plain, nullptr, nullptr, 49);
    EXPECT_EQ(pl.size(), 2u);
    // Buy quotes are never negative.
    for (std::uint32_t r = 0; r < g.fine_height(); r += 11)
        for (std::uint32_t c = 0; c < g.fine_width(); c += 11)
            EXPECT(q.buy_quote_at(static_cast<int>(c), static_cast<int>(r)) >=
                   0);
}

// The HoF scorer's live reads (0x667DA0) on Scene1 - the wealth
// term is the 0x6DD2A0 rating, not the treasury; the bases are
// the weekly high-water fields; +80 is the designated boss's entity id.
GOC_TEST(world_queries_hof_live_metrics) {
    auto w = wq_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const std::size_t hg = goc::game::human_gang_slot(*w);
    const goc::game::HofLiveMetrics m = goc::game::hof_live_metrics(*w, hg);
    EXPECT_EQ(m.blocks, static_cast<std::int64_t>(
                            w->grid()->claimed_blocks(static_cast<int>(hg))));
    EXPECT_EQ(m.wealth, w->gang_wealth_rating(hg));
    EXPECT_EQ(m.base_blocks, static_cast<std::int64_t>(w->hof_base_blocks(hg)));
    EXPECT_EQ(m.base_members,
              static_cast<std::int64_t>(w->hof_base_members(hg)));
    EXPECT_EQ(m.base_wealth, static_cast<std::int64_t>(w->hof_base_wealth(hg)));
    EXPECT_EQ(m.crime, w->hof_crime_composite(hg));
    EXPECT_EQ(m.kills, w->hof_kills(hg));
    std::int64_t live = 0;
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.gang == static_cast<int>(hg))
            ++live;
    EXPECT_EQ(m.members, live);
    EXPECT(m.members > 0);
    // the rating is the term (treasury + premises + weapons), so it
    // is at least the treasury on a stock start
    EXPECT(m.wealth >= w->gangs()[hg].cash);
    const std::uint32_t b1 = w->designated_boss_index1(hg);
    EXPECT(b1 > 0);
    if (b1 > 0)
        EXPECT_EQ(goc::game::command_person_id(*w, hg),
                  w->entities().all()[b1 - 1].id);
    // no boss: 0 (an out-of-range gang)
    EXPECT_EQ(goc::game::command_person_id(*w, 99), 0u);
}
