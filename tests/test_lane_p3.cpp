// (wave 39 fix, 2026-11-21): the AI's on-site lawyer / accountant hire leaves the
// city's reserve city+0x124, so the next site supply does not take him back.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

std::optional<World> p3_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

bool p3_on_reserve(const World& w, std::uint32_t i1) {
    const auto& r = w.reserve_list();
    return std::find(r.begin(), r.end(), i1) != r.end();
}

}  // namespace

// Retail's Recruit Lawyer 0x676D60 hires only a man off the gang's +0x27C list (L83-L107),
// whom the Recruit sweep's accept has already taken off the reserve city+0x124 (0x4CF0A0
// L632-L720). The recode's reduction also hired a free lawyer standing on a site the gang
// knew, straight off the reserve. Left there, the next site supply 0x661160 (the lawyer
// arm: a reserve man of the tag whose faction bits are not 15, L500 / L1411) moved him back
// onto the site as a free man and emptied the gang's +0x48C slot, every week: task 50
// (0x6AFA90) never saw a lawyer and the gang never entered the race (P3,
// politics_two_candidate_war_on_campaigner_live at a7a6fec5). ON-SITE-HIRE (main's
// approval): the on-site hire is gone; the lawyer is listed as the sweep's accept lists him.
GOC_TEST(p3_ai_site_lawyer_hire_leaves_the_reserve) {
    auto w = p3_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();   // the supply staffs the sites from the reserve
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // No lawyer: the set-up one leaves the city, so the hire takes a free one.
    if (gd.attorney_index1 != 0 && gd.attorney_index1 <= all.size())
        all[gd.attorney_index1 - 1].alive = false;
    gd.attorney_index1 = 0;
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.gang == static_cast<int>(g) && e.raw_tag == 27)
            e.alive = false;
    w->debug_set_gang_cash(g, 10000000);   // affordable (treasury / 20 > the wage bill)
    // ON-SITE-HIRE (Z2): the first free reserve lawyer is listed on the gang's +0x27C as the
    // sweep's accept lists him (off the reserve, 0x4CF0A0 L632-L720).
    int free_lawyers = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.raw_tag != 27 ||
            !e.on_map() || !p3_on_reserve(*w, static_cast<std::uint32_t>(i + 1)))
            continue;
        if (free_lawyers++ == 0) w->debug_list_recruit_accepted(g, static_cast<std::uint32_t>(i + 1));
    }
    std::printf("  %d free reserve lawyers on the city\n", free_lawyers);
    EXPECT(free_lawyers > 0);
    w->debug_ai_recruit_specialist(g, 27);
    const std::uint32_t l1 = w->gangs()[g].attorney_index1;
    EXPECT(l1 != 0 && l1 <= all.size());
    if (l1 == 0 || l1 > all.size()) return;
    std::printf("  hired #%u at (%u,%u), on the reserve after the hire: %d\n", l1,
                all[l1 - 1].fine_col, all[l1 - 1].fine_row, p3_on_reserve(*w, l1) ? 1 : 0);
    EXPECT_EQ(all[l1 - 1].gang, static_cast<int>(g));
    EXPECT(!p3_on_reserve(*w, l1));
    // A week's supply later he is still the gang's lawyer.
    w->debug_run_weekly_population();
    std::printf("  after the supply: slot #%u, his gang %d\n", w->gangs()[g].attorney_index1,
                all[l1 - 1].gang);
    EXPECT_EQ(w->gangs()[g].attorney_index1, l1);
    EXPECT_EQ(all[l1 - 1].gang, static_cast<int>(g));
}
