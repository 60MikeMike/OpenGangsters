// (batch 2, 2026-11-04): the AI / population / economy rows —
// (the never-planted task 48, the 32-FBI
// planter of task 3, the 39/53 specialist recruits) and, plus the
// GOCS v41 ladder.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<goc::core::GangDef>& gangs_of(goc::core::World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}

std::vector<Entity>& people_of(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::size_t first_ai_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) return g;
    return SIZE_MAX;
}

// Every order gang g holds after a think: the crew meetings' captured
// lists plus the directly released queues.
std::vector<goc::core::Order> orders_of(const goc::core::World& w, int g) {
    std::vector<goc::core::Order> out;
    const auto& all = w.entities().all();
    for (const auto& mt : w.meetings().meetings())
        for (const auto& c : mt.captured)
            if (c.unit_index1 > 0 && c.unit_index1 <= all.size() &&
                all[c.unit_index1 - 1].gang == g)
                out.push_back(c.order);
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].gang != g) continue;
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (!q) continue;
        if (q->current()) out.push_back(*q->current());
        for (const auto& o : q->pending()) out.push_back(o);
    }
    return out;
}

int count_kind(const std::vector<goc::core::Order>& v, OrderKind k) {
    int n = 0;
    for (const auto& o : v)
        if (o.kind == k) ++n;
    return n;
}

std::vector<char> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool restamp(const std::string& path, std::uint32_t version) {
    std::vector<char> b = slurp(path);
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    std::ofstream f(path, std::ios::binary);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

}  // namespace

// Task 3 Buy Legal has ONE retail planter, 32 FBI (0x4B1D50
// L22-28: the FBI pressure dword > 0 AND an accountant). The old
// fat-treasury trigger planted it on cash > 12000 alone.
GOC_TEST(sweep14_buy_legal_needs_fbi_pressure_and_accountant) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int buys[2] = {0, 0};
    for (int watched = 0; watched <= 1; ++watched) {
        auto w = world_of("Scene1");
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        const std::size_t g = first_ai_gang(*w);
        EXPECT(g != SIZE_MAX);
        if (g == SIZE_MAX) return;
        for (std::size_t k = 0; k < 4; ++k) w->justice().fbi().pressure[k] = 0;
        w->debug_set_gang_cash(g, 200000);
        w->debug_set_gang_budget(g, 200000);
        // Task 6's shop buy (0x6937D0 kind 6, no FBI read) is retail's; kept
        // out so the count is task 3's (0x6958E0 L101): GainMoney's row 0
        // (0x7BAE68) puts Extort first. Set-up only (S13; the other half is
        // sweep14_unwatched_task6_buys_a_shop below).
        gangs_of(*w)[g].profile[2] = 0;
        // Buy Legal's order joins Officials' group (key 4: task 31 opens it
        // and task 7's Collect batch, built next, takes it too). With the
        // load's free men that group gets one man, two Collect tours fill his
        // week, and the buy is refused -2 and dropped: retail's manning
        // (0x4917D0 on the team's list, 0x6D4690 L797-L866). Four of the
        // human gang's idle hoods join this gang so the group is manned.
        // Set-up only (S14, on main's ruling). S15 (main's ruling): eight, since the
        // weekly quota 0x6D7080 L436-L466 (89f15a35) now takes up to three of the pool
        // into fresh teams before the binding; with four the Officials group got one man
        // again and the buy was dropped ("no room in the team's week").
        {
            int extra = 8;
            auto& all = people_of(*w);
            for (std::size_t i = 0; i < all.size() && extra > 0; ++i)
                if (all[i].kind == EntityKind::Person && all[i].on_map() && all[i].gang == 0 &&
                    all[i].raw_tag == 29) {
                    all[i].gang = static_cast<int>(g);
                    all[i].crew_leader_index1 = 0;
                    --extra;
                }
        }
        if (watched) {
            w->justice().fbi().pressure[g] = 40;
            auto& gd = gangs_of(*w)[g];
            // An accountant on the books (+0x488): the gang's own tag-26,
            // else any person promoted into the slot for the fixture.
            auto& all = people_of(*w);
            if (gd.accountant_index1 == 0 ||
                !all[gd.accountant_index1 - 1].alive)
                for (std::size_t i = 0; i < all.size(); ++i)
                    if (all[i].kind == EntityKind::Person && all[i].alive &&
                        all[i].gang == static_cast<int>(g)) {
                        gd.accountant_index1 = static_cast<std::uint32_t>(i) + 1;
                        break;
                    }
        }
        w->debug_run_gang_ai();
        buys[watched] =
            count_kind(orders_of(*w, static_cast<int>(g)), OrderKind::BuyPremises);
    }
    std::printf("  Buy Legal orders: no FBI watch %d, watched + accountant %d\n",
                buys[0], buys[1]);
    EXPECT_EQ(buys[0], 0);
    EXPECT(buys[1] >= 1);
}

// The other half: task 6 Set Up Illegal (0x6937D0) buys its host shop as a
// kind-6 order (L197 / L274 / L618 / L662 / L780 `sub_4075E0(6)`, the kind
// task 3 emits at 0x6958E0 L101) with no FBI or accountant read. A gang whose
// GainMoney row (0x7BAE68 personality 1) puts {6, 2000} first plants it
// unwatched (retail's run 3 bought shops at $2,300-5,900).
GOC_TEST(sweep14_unwatched_task6_buys_a_shop) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    for (std::size_t k = 0; k < 4; ++k) w->justice().fbi().pressure[k] = 0;
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, 200000);
    gangs_of(*w)[g].profile[2] = 1;
    w->debug_run_gang_ai();
    const int buys = count_kind(orders_of(*w, static_cast<int>(g)), OrderKind::BuyPremises);
    std::printf("  unwatched, task 6 first: Buy orders %d\n", buys);
    EXPECT(buys >= 1);
}

// Task 48 is never planted. Task 15's candidate test
// 0x690F50 is what reaches rival rackets: a type-3/9 master no gang OWNS
// (vt+0x58) that does not pay ME (vt+0x60) — a rival's protection racket is
// extortable, a rival-RUN business is not.
GOC_TEST(sweep14_extort_takes_rival_rackets_not_owned_sites) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int hits[2] = {0, 0};
    for (int owned = 0; owned <= 1; ++owned) {
        auto w = world_of("Scene1");
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        const std::size_t g = first_ai_gang(*w);
        if (g == SIZE_MAX) return;
        const std::size_t rival = (g + 1) % 4;
        auto& gd = gangs_of(*w)[g];
        // Re-pin: task 15 now runs from GainMoney's row, one
        // child a week (0x695CE0). Personality 0's row 0x7BAE68 puts 15 first;
        // rows 1 and 2 put 6 first, which plants a premises instead.
        gd.profile[2] = 0;
        auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
        // The business master nearest the HQ that is not ours.
        goc::core::Cell* pick = nullptr;
        int best = 1 << 30;
        for (goc::core::Cell& c : grid->cells_mutable()) {
            if (!c.is_business() || c.master_col != 0xFFFF ||
                c.master_row != 0xFFFF)
                continue;
            if (c.racket_gang == static_cast<int>(g) ||
                c.runner_gang == static_cast<int>(g))
                continue;
            const int d = std::max(std::abs(static_cast<int>(c.fine_col) - gd.hq_col),
                                   std::abs(static_cast<int>(c.fine_row) - gd.hq_row));
            if (d < best) { best = d; pick = &c; }
        }
        EXPECT(pick != nullptr);
        if (!pick) return;
        pick->premises.reset();
        pick->racket_gang = static_cast<std::int8_t>(rival);
        pick->runner_gang =
            static_cast<std::int8_t>(owned ? static_cast<int>(rival) : -1);
        w->debug_run_gang_ai();
        for (const auto& o : orders_of(*w, static_cast<int>(g)))
            if (o.kind == OrderKind::ExtortBusiness &&
                o.area.test(pick->fine_col, pick->fine_row))
                ++hits[owned];
    }
    std::printf("  extorts on the rival site: racketed %d, rival-run %d\n",
                hits[0], hits[1]);
    EXPECT(hits[0] >= 1);
    EXPECT_EQ(hits[1], 0);
}

// (task 53, 0x6768D0): an FBI-watched gang with no accountant
// knows no candidate -> it sets the strategy latch +0x4A once and batches
// kind-15 Recruiting at the accountancy sites (type 3 kind 0 / 67); with a
// free tag-26 agent on its +0x27C list (ON-SITE-HIRE: 0x6768D0 hires only
// off +0x27C, @0x67695C-@0x6769EC) it hires him into +0x488 through the 0x6D8D10
// register (wage = the 0x460A20 quote).
GOC_TEST(sweep14_task53_recruit_accountant_latch_and_hire) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int known = 0; known <= 1; ++known) {
        auto w = world_of("Scene1");
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        const std::size_t g = first_ai_gang(*w);
        if (g == SIZE_MAX) return;
        auto& gd = gangs_of(*w)[g];
        auto& all = people_of(*w);
        // No accountant: strip the slot and the profession from the gang.
        gd.accountant_index1 = 0;
        for (Entity& e : all)
            if (e.gang == static_cast<int>(g) && e.raw_tag == 26) e.gang = -1;
        for (Entity& e : all)
            if (e.raw_tag == 26 && e.gang < 0) e.raw_tag = 12;   // no free ones
        gd.ai_recruit_latch = 0;
        w->debug_set_gang_cash(g, 200000);
        w->debug_set_gang_budget(g, 200000);
        for (std::size_t k = 0; k < 4; ++k) w->justice().fbi().pressure[k] = 0;
        w->justice().fbi().pressure[g] = 40;
        auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
        goc::core::Cell* site = nullptr;
        for (goc::core::Cell& c : grid->cells_mutable())
            if (c.type == 3 && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
                (c.biz_kind == 0 || c.biz_kind == 67)) {
                site = &c;
                break;
            }
        EXPECT(site != nullptr);
        if (!site) return;
        std::size_t agent = SIZE_MAX;
        if (known) {
            // ON-SITE-HIRE (Z2): he is listed on the gang's +0x27C as the Recruit sweep's
            // accept lists him (off the reserve, 0x4CF0A0 L632-L720), not found on a site.
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].kind == EntityKind::Person && all[i].alive &&
                    all[i].gang < 0 && all[i].raw_tag == 12) {
                    agent = i;
                    break;
                }
            EXPECT(agent != SIZE_MAX);
            if (agent == SIZE_MAX) return;
            all[agent].raw_tag = 26;
            all[agent].fine_col = site->fine_col;
            all[agent].fine_row = site->fine_row;
            w->debug_list_recruit_accepted(g, static_cast<std::uint32_t>(agent) + 1);
        }
        w->debug_run_gang_ai();
        if (!known) {
            EXPECT_EQ(static_cast<int>(gd.ai_recruit_latch & 2), 2);
            const int recruits =
                count_kind(orders_of(*w, static_cast<int>(g)), OrderKind::Recruit);
            std::printf("  no candidate: latch %u, recruit orders %d\n",
                        static_cast<unsigned>(gd.ai_recruit_latch), recruits);
            EXPECT(recruits >= 1);
            // Once per turn (0x677DE0 @0x677DF1 / @0x677DF5 clears the latches at each
            // turn's start): the next turn batches again and sets the latch again.
            const auto before = orders_of(*w, static_cast<int>(g)).size();
            w->debug_run_gang_ai();
            EXPECT_EQ(static_cast<int>(gd.ai_recruit_latch & 2), 2);
            (void)before;
        } else {
            std::printf("  known candidate: slot %u (agent %zu) wage %u\n",
                        gd.accountant_index1, agent + 1, all[agent].wage);
            EXPECT_EQ(gd.accountant_index1, static_cast<std::uint32_t>(agent) + 1);
            EXPECT_EQ(all[agent].gang, static_cast<int>(g));
            EXPECT_EQ(static_cast<int>(all[agent].wage),
                      goc::core::wage_quote(all[agent]));
            EXPECT_EQ(static_cast<int>(gd.ai_recruit_latch & 2), 0);
        }
    }
}

// / (task 39, 0x676D60 via 50 Elections @0x6AFB2E): a gang
// eligible to stand (race open, >= the Constants min blocks, treasury over
// the contribution) with no lawyer plants 39 instead of entering — the old
// arm was a no-op ("task 39 UNPORTED").
GOC_TEST(ai19_election_no_lawyer_plants_task39) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    const std::size_t g = first_ai_gang(*w);
    if (g == SIZE_MAX) return;
    auto& gd = gangs_of(*w)[g];
    auto& pol = w->politics();
    pol.mayor_counter = 21;   // Opens the race at the rollover
    {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    }
    EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    for (std::uint32_t br = 0; br < grid->height(); ++br)
        for (std::uint32_t bc = 0; bc < grid->width(); ++bc) {
            auto* cl = grid->block_claims_mutable(bc, br);
            bool taken = false;
            for (int k = 0; k < 4; ++k)
                if ((*cl)[static_cast<std::size_t>(k)] > 0) taken = true;
            if (!taken) (*cl)[g] = 1;
        }
    auto& all = people_of(*w);
    gd.attorney_index1 = 0;
    for (Entity& e : all)
        if (e.raw_tag == 27 && (e.gang == static_cast<int>(g) || e.gang < 0))
            e.raw_tag = 12;   // no lawyer anywhere: the latch branch
    gd.ai_recruit_latch = 0;
    pol.campaigning[g] = false;
    w->debug_set_gang_cash(g, 500000);
    w->debug_set_gang_budget(g, 500000);
    w->debug_run_gang_ai();
    std::printf("  g%zu blocks %d latch %u campaigning %d\n", g,
                grid->claimed_blocks(static_cast<int>(g)),
                static_cast<unsigned>(gd.ai_recruit_latch),
                pol.campaigning[g] ? 1 : 0);
    EXPECT_EQ(static_cast<int>(gd.ai_recruit_latch & 1), 1);
    EXPECT(!pol.campaigning[g]);   // no lawyer: 39 first, never enters
}

// ---- GOCS v41 ladder (latches) ----------------------------
GOC_TEST(savestate_v41_sweep14_recruit_latch_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    gangs_of(*w)[1].ai_recruit_latch = 3;
    gangs_of(*w)[2].ai_recruit_latch = 2;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v41_b3");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        // Stitch: the v40 rung sits between v39 and v41.
        std::size_t img = 0, e39 = 0, e40 = 0, e41 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img)) {
            if (name == "v39") e39 = end;
            if (name == "v40") e40 = end;
            if (name == "v41") e41 = end;
        }
        EXPECT(e39 > 0 && e39 < e40 && e40 + 4 == e41 && e41 <= img);
    }
    {
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        gangs_of(*w2)[1].ai_recruit_latch = 1;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT_EQ(static_cast<int>(w2->gangs()[1].ai_recruit_latch), 3);
        EXPECT_EQ(static_cast<int>(w2->gangs()[2].ai_recruit_latch), 2);
    }
    EXPECT(restamp(tmp, 39));   // a v39 file: no latches
    {
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        gangs_of(*w3)[1].ai_recruit_latch = 1;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        for (const auto& gd : w3->gangs())
            EXPECT_EQ(static_cast<int>(gd.ai_recruit_latch), 0);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// (0x661160 L434-497): a minted recruiting-site agent takes the
// site's attitude seed - an OCCUPIED site copies its occupier's hostility
// into BOTH rows (0x403468 twice, same k: the fear row is the hostility) -
// jittered by (rand & 0xF) - 8 per byte, and the site as his home.
GOC_TEST(ai11b_minted_staff_copy_occupier_seed_and_home) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    goc::core::Cell* site = nullptr;
    for (goc::core::Cell& c : grid->cells_mutable())
        if (c.type == 3 && c.biz_kind == 70 && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && !(c.fine_col % 5 == 2 && c.fine_row % 5 == 2) &&
            w->debug_site_has_door(c.fine_col, c.fine_row)) {
            site = &c;
            break;
        }
    EXPECT(site != nullptr);
    if (!site) return;
    auto& all = people_of(*w);
    for (Entity& e : all)
        if (e.raw_tag == 27 && e.gang < 0) e.raw_tag = 12;   // no free lawyers
    site->occupied = 1;
    for (int k = 0; k < 4; ++k)
        site->occ_hostility[k] = static_cast<std::uint8_t>(60 + 30 * k);
    const std::size_t before = all.size();
    w->debug_run_weekly_population();
    auto& now = people_of(*w);
    std::size_t minted = SIZE_MAX;
    for (std::size_t i = before; i < now.size(); ++i)
        if (now[i].raw_tag == 27 && now[i].fine_col == site->fine_col &&
            now[i].fine_row == site->fine_row) {
            minted = i;
            break;
        }
    EXPECT(minted != SIZE_MAX);
    if (minted == SIZE_MAX) return;
    const Entity& e = now[minted];
    for (int k = 0; k < 4; ++k) {
        const int seed = 60 + 30 * k;
        EXPECT(e.attitude_hostility[k] >= seed - 8 && e.attitude_hostility[k] <= seed + 7);
        EXPECT(e.attitude_fear[k] >= seed - 8 && e.attitude_fear[k] <= seed + 7);
    }
    EXPECT(e.has_home);
    EXPECT_EQ(static_cast<int>(e.home_col), static_cast<int>(site->fine_col));
    EXPECT_EQ(static_cast<int>(e.home_row), static_cast<int>(site->fine_row));
}
