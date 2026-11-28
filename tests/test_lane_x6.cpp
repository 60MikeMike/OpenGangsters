// (wave 36): the police raid's site work and its raze, the lawyer's
// Employ Police card. Retail reads are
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

#include "core/orders/orders.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/frame_context.h"
#include "game/ui/area_band.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::press;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::RaidSquadPhase;
using goc::core::Telegram;

namespace {

namespace fs = std::filesystem;

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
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

// test_lane_x5.cpp's site: an operational type-12 premises on a business 8..24
// cells from a precinct stack (4+ officers in one cell).
Cell* install_operational_premises(goc::core::World& w, int gang) {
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

void seed_racket_case(goc::core::World& w, const Cell& host, int gang) {
    goc::core::CrimeEvent c;
    c.serial = w.justice().next_serial();
    w.justice().set_next_serial(c.serial + 1);
    c.order_type = 57;   // 0x4F7750: illegal type 12 -> row 57
    c.state = goc::core::CrimeState::Solved;
    c.owner = 1;
    c.gang = gang;
    c.suspicion = 100;
    c.col = static_cast<std::uint16_t>(host.fine_col);
    c.row = static_cast<std::uint16_t>(host.fine_row);
    w.justice().crimes_mutable().push_back(c);
}

// The composed telegrams with `text`, the feed cleared.
int count_telegrams(goc::core::World& w, const char* text) {
    int n = 0;
    for (const Telegram& t : w.telegram_feed().composed())
        if (t.message == text) ++n;
    return n;
}

// A raid on a fresh premises of the human gang, run until the squad stands
// gathered (phase 3). Returns the host or nullptr.
Cell* raid_to_phase3(goc::core::World& w) {
    const int hg = human_gang(w);
    Cell* host = install_operational_premises(w, hg);
    if (!host) return nullptr;
    w.debug_run_ticks(2);
    w.telegram_feed().composed().clear();
    (void)w.take_raid_barks();
    seed_racket_case(w, *host, hg);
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

constexpr const char* kSkipX6 = "  (no install - skip)\n";

struct Shot {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc;
    Shot(int w, int h) : fc{fb, cam, 1, sel} {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * h, goc::assets::Rgba{1, 2, 3, 255});
    }
};

// The window point of fine cell (fc, fr)'s centre on the book map.
bool cell_point(const BookRig& r, const PageSpace& ps, int fc, int fr, float& x, float& y) {
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const ui::BookMapProj pj = book::book_map_proj(r.st, ps, r.world.grid());
    x = static_cast<float>(wr.x) + pj.px_x(ui::book_cell_world(fc));
    y = static_cast<float>(wr.y) + pj.px_y(ui::book_cell_world(fr));
    return x > static_cast<float>(wr.x) + 1 && y > static_cast<float>(wr.y) + 1 &&
           x < static_cast<float>(wr.x + wr.w) - 1 && y < static_cast<float>(wr.y + wr.h) - 1;
}

// Scroll the map onto (fc, fr), press there through the book's click chain and
// release (the area pick applies at the release, 0x755FF0).
void click_cell(BookRig& r, Shot& s, const PageSpace& ps, int fc, int fr) {
    const book::BookPaint paint{s.fb, ps, r.assets};
    r.st.map_cx = ui::book_cell_world(fc);
    r.st.map_cy = ui::book_cell_world(fr);
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    float x = 0, y = 0;
    EXPECT(cell_point(r, ps, fc, fr, x, y));
    EXPECT(r.screen->click(s.fc, x, y));
    r.screen->map.band_step(ps, x, y, x, y, false, false, false);
}

}  // namespace

// EMPLOY-POLICE-AREA: the lawyer page's Employ Police (730) opens job card page
// 0x1A (0x5E8D70 L201-L222 -> 0x5B1D70 case 0x1A), whose 0x5B6DA0 arms the map
// in cell mode 3; the picked cells go block-reduced into the order's area
// (0x5B8DC0 case 0x1A) and the lawyer gets order kind 0x26. At base the card
// armed nothing and Confirm ran the stand-in (the nearest unpaid
// officer, no order).
GOC_TEST(x6_lawyer_employ_police_card_picks_an_area_and_books_the_order) {
    BookRig r("x6epa");
    if (!r.load()) {
        std::printf(kSkipX6);
        return;
    }
    const goc::core::CityGrid* g = r.world.grid();
    EXPECT(g != nullptr);
    if (!g) return;
    const int h = r.human();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(r.world.gangs());
    auto& ents = r.world.entities_mutable();
    std::size_t law = SIZE_MAX;
    for (std::size_t i = 0; i < ents.all().size() && law == SIZE_MAX; ++i) {
        const goc::core::Entity& e = ents.all()[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == h && e.raw_tag == 29) law = i;
    }
    EXPECT(law != SIZE_MAX);
    if (law == SIZE_MAX) return;
    r.ent(law).raw_tag = 27;
    gangs[static_cast<std::size_t>(h)].attorney_index1 = static_cast<std::uint32_t>(law) + 1;
    r.st.left_mode = ui::BookLeft::Lawyer;
    r.st.right_mode = ui::BookRight::Map;
    r.st.law_orders = true;
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(press(r.screen->lawyer, ps, book::kLawOrderId0 + 1));
    EXPECT_EQ(r.st.law_order, 1);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::EmployPolice));
    // A street cell away from the map's edge.
    int fc = -1, fr = -1;
    for (int y = 10; y < static_cast<int>(g->fine_height()) - 10 && fc < 0; ++y)
        for (int x = 10; x < static_cast<int>(g->fine_width()) - 10 && fc < 0; ++x) {
            const goc::core::Cell* c = g->at(static_cast<std::uint32_t>(x),
                                             static_cast<std::uint32_t>(y));
            if (c && c->type == 0) {
                fc = x;
                fr = y;
            }
        }
    EXPECT(fc >= 0);
    if (fc < 0) return;
    Shot s(640, 480);
    click_cell(r, s, ps, fc, fr);
    EXPECT(r.st.target_staged);
    EXPECT(!r.st.area_sel.empty());
    EXPECT(press(r.screen->lawyer, ps, book::kLawConfirmId));
    // The order: in the week plan while planning, else on the lawyer's queue.
    const goc::core::Order* booked = nullptr;
    if (r.world.planning()) {
        for (const auto& e : r.world.week_plan(static_cast<std::size_t>(h)).entries)
            if (e.unit_index1 == law + 1) booked = &e.order;
    } else if (const goc::core::OrderQueue* q = r.world.orders().queue(law)) {
        booked = q->current();
    }
    EXPECT(booked != nullptr);
    if (!booked) return;
    EXPECT(booked->kind == OrderKind::EmployPolice);
    EXPECT_EQ(static_cast<int>(booked->area.w), static_cast<int>(g->fine_width() / 5));
    EXPECT(booked->area.test(fc / 5, fr / 5));
    EXPECT_EQ(r.st.order_pending, -1);   // the card went down with the issue
    EXPECT_EQ(r.st.law_order, -1);
}

// RAID-TICK-B (X6.1): the raid squad is retail's FBI detail (0x4F6ED0, tag 20),
// so the occupant's notify-22 handler 0x4C9A60 takes its non-18 arm 0x406E9C =
// 0x480C60: the human's site telegram is "The F.B.I. are raiding my site!".
// At base the squad's entry filed the police one (0x480A90, the tag-18 arm).
GOC_TEST(x6_raid_entry_files_the_fbi_telegram) {
    if (!install_present()) { std::printf("%s", kSkipX6); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    w->debug_run_ticks(1);   // the composer's drain
    EXPECT_EQ(count_telegrams(*w, "The F.B.I. are raiding my site!"), 1);
    EXPECT_EQ(count_telegrams(*w, "The police are raiding my site!"), 0);
}

namespace {

// Hold men `ids` on the host cell (orders dropped) and tick until the squad
// leaves phase 3 (the site work ran). Returns false on a timeout.
bool run_site_work(goc::core::World& w, const Cell& host, const std::vector<std::size_t>& ids) {
    auto& all = w.entities_mutable().all_mutable();
    for (int t = 0; t < 3000; ++t) {
        for (const std::size_t i : ids) {
            all[i].fine_col = static_cast<std::uint16_t>(host.fine_col);
            all[i].fine_row = static_cast<std::uint16_t>(host.fine_row);
            w.orders().clear(i);
        }
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute) return true;
    }
    return false;
}

// `n` live men of gang `g` (not the boss), made tag 28 heads with no crew.
std::vector<std::size_t> pick_heads(goc::core::World& w, int g, std::size_t n) {
    std::vector<std::size_t> out;
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size() && out.size() < n; ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.gang != g || e.raw_tag == 31 ||
            e.raw_tag < 26)
            continue;
        e.raw_tag = 28;
        e.squad.clear();
        out.push_back(i);
    }
    return out;
}

}  // namespace

// RAID-RAZE-LINK (X6.2): 0x584940's tail books window bit 0x80 on the dest
// (not an Office) instead of tearing anything down; the weekly per-block pass
// 0x557A40 razes the master through 0x557AF0 (a Lot the gang keeps, timer 4).
// At base the work removed the premises at once and closed the front 4 weeks.
GOC_TEST(x6_raid_books_the_raze_and_the_weekly_pass_razes_it) {
    if (!install_present()) { std::printf("%s", kSkipX6); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    const std::uint32_t col = host->fine_col, row = host->fine_row;
    EXPECT(run_site_work(*w, *host, {}));
    EXPECT_EQ(static_cast<int>(host->pending_disposal()), 1);
    EXPECT(host->premises.has_value());          // the raze is the week's
    EXPECT_EQ(static_cast<int>(host->closed_weeks), 0);
    w->set_ticks_per_week(400);
    const std::uint32_t wk0 = w->week();
    for (int i = 0; i < 8000 && w->week() == wk0; ++i) w->advance(0.05);
    EXPECT(w->week() > wk0);
    const Cell* after = w->grid()->at(col, row);
    EXPECT(after != nullptr);
    if (!after) return;
    std::printf("  after the rollover: type %d, runner g%d, timer %d\n", after->type,
                after->runner_gang, after->closed_weeks);
    EXPECT_EQ(static_cast<int>(after->type), 1);   // a Lot
    EXPECT(!after->premises.has_value());
    EXPECT_EQ(static_cast<int>(after->runner_gang), human_gang(*w));
    EXPECT_EQ(static_cast<int>(after->pending_disposal()), 0);
}

// RAID-TICK-B (X6.1): 0x585CB0 holds one captive per detail (+0xB8): the first
// occupant whose vt+0x104 accepts (two unarmed heads: 0x4D9FB0 case 0x14 scores
// 161, both would submit) is the only one taken. At base every officer took
// one occupant (two arrests).
GOC_TEST(x6_raid_takes_one_captive) {
    if (!install_present()) { std::printf("%s", kSkipX6); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    const auto heads = pick_heads(*w, human_gang(*w), 2);
    EXPECT_EQ(heads.size(), 2u);
    if (heads.size() != 2) return;
    auto& all = w->entities_mutable().all_mutable();
    for (const std::size_t i : heads) all[i].weapon = 0;
    EXPECT(run_site_work(*w, *host, heads));
    int escorts = 0;
    std::uint32_t target1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::OrderQueue* q = w->orders().queue(i);
        if (q && q->has_current() && q->current()->kind == OrderKind::ArrestEscort) {
            ++escorts;
            target1 = q->current()->target_index1;
        }
    }
    std::printf("  escorts %d\n", escorts);
    EXPECT_EQ(escorts, 1);
    EXPECT_EQ(target1, static_cast<std::uint32_t>(heads[0]) + 1);
}

// RAID-TICK-B (X6.1): an armed head facing a larger detail scores 64 +
// Intelligence + (rand & 31) - 16 (0x4D9FB0 case 0x14); at Intelligence 44
// that is 92..123, inside 20..128, so he refuses and runs to his gang's HQ
// (at Intelligence 60 it was 108..139, and a draw over 20 submitted)
// (goal 13 to gang +726 / +730). Nobody is taken. At base he was arrested.
GOC_TEST(x6_raid_armed_head_runs_to_his_hq) {
    if (!install_present()) { std::printf("%s", kSkipX6); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    const int hg = human_gang(*w);
    const auto heads = pick_heads(*w, hg, 1);
    EXPECT_EQ(heads.size(), 1u);
    if (heads.empty()) return;
    const std::size_t h = heads[0];
    auto& all = w->entities_mutable().all_mutable();
    all[h].weapon = 9;   // a pistol (0x6F9AA0)
    all[h].intelligence = 44;
    const std::size_t agents = w->raid_squads().squads().front().members.size();
    std::printf("  agents %zu\n", agents);
    EXPECT(agents >= 3);   // v4 - 2 > v5: +64
    EXPECT(run_site_work(*w, *host, heads));
    const goc::core::OrderQueue* q = w->orders().queue(h);
    EXPECT(q != nullptr && q->has_current());
    if (q && q->has_current()) {
        EXPECT(q->current()->kind == OrderKind::GoTo);
        EXPECT_EQ(static_cast<int>(q->current()->dest_col),
                  w->gangs()[static_cast<std::size_t>(hg)].hq_col);
        EXPECT_EQ(static_cast<int>(q->current()->dest_row),
                  w->gangs()[static_cast<std::size_t>(hg)].hq_row);
    }
    EXPECT(!all[h].arrested);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::OrderQueue* qq = w->orders().queue(i);
        EXPECT(!(qq && qq->has_current() && qq->current()->kind == OrderKind::ArrestEscort));
    }
}

// RAID-TICK-B (X6.1): a refusal hands the detail goal 26 (0x1A, KillPerson) on
// the man through 0x406EF1 = 0x587310, which makes it the detail's current goal;
// with no captive after the walk the detail ends on it. The squad's leader takes
// KillPerson on the armed head who ran (0x4D9FB0 case 0x14: 92..123). At
// 317fc23b the leader walked home.
GOC_TEST(x6_raid_refusal_seeds_the_squads_kill) {
    if (!install_present()) { std::printf("%s", kSkipX6); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    const auto heads = pick_heads(*w, human_gang(*w), 1);
    EXPECT_EQ(heads.size(), 1u);
    if (heads.empty()) return;
    const std::size_t h = heads[0];
    auto& all = w->entities_mutable().all_mutable();
    all[h].weapon = 9;
    all[h].intelligence = 44;
    const std::uint32_t lead1 = w->raid_squads().squads().front().members.front().index1;
    EXPECT(run_site_work(*w, *host, heads));
    const goc::core::OrderQueue* q = lead1 ? w->orders().queue(lead1 - 1) : nullptr;
    EXPECT(q != nullptr && q->has_current());
    if (q && q->has_current()) {
        std::printf("  leader order kind 0x%02X\n", static_cast<unsigned>(q->current()->kind));
        EXPECT(q->current()->kind == OrderKind::KillPerson);
        EXPECT_EQ(q->current()->target_index1, static_cast<std::uint32_t>(h) + 1);
    }
}

// RAID-TICK-B (X6.1): under 20 (0x4D9FB0 case 0x14) the head fights: vt+0x14C
// (the detail) = 0x4C8520 engages the detail's first man (0x6F7360, a Shoot
// goal pushed on him). An armed head of Intelligence 0 facing a larger detail
// scores 64 + 0 + (rand & 31) - 16 = 48..79, so the test drops the detail's
// edge: one agent left (v4 = 2, v5 = 1: no adjustment), 0 + 0..31 - 16 < 20.
// At 317fc23b he refused and stood.
GOC_TEST(x6_raid_low_score_head_fights_the_squad) {
    if (!install_present()) { std::printf("%s", kSkipX6); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    const auto heads = pick_heads(*w, human_gang(*w), 1);
    EXPECT_EQ(heads.size(), 1u);
    if (heads.empty()) return;
    const std::size_t h = heads[0];
    auto& all = w->entities_mutable().all_mutable();
    all[h].weapon = 9;
    all[h].intelligence = 0;
    // Keep only the leader of the squad alive at the site's count.
    auto& sq = const_cast<goc::core::RaidSquad&>(w->raid_squads().squads().front());
    if (sq.members.size() > 1) sq.members.resize(1);
    // The leader stands in the site cell with him, in sight (0x4C8520's
    // candidates pass vt+0x44: within 10 cells and a clear line).
    const std::size_t lead = sq.members.front().index1 - 1;
    bool done = false;
    for (int t = 0; t < 3000 && !done; ++t) {
        all[h].fine_col = static_cast<std::uint16_t>(host->fine_col);
        all[h].fine_row = static_cast<std::uint16_t>(host->fine_row);
        all[lead].fine_col = static_cast<std::uint16_t>(host->fine_col);
        all[lead].fine_row = static_cast<std::uint16_t>(host->fine_row);
        all[lead].sub_x = all[h].sub_x;
        all[lead].sub_y = all[h].sub_y;
        w->orders().clear(h);
        w->debug_run_ticks(1);
        const auto& sqs = w->raid_squads().squads();
        done = sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute;
    }
    EXPECT(done);
    const goc::core::OrderQueue* q = w->orders().queue(h);
    EXPECT(q != nullptr && q->has_current());
    if (q && q->has_current()) {
        std::printf("  head order kind 0x%02X target %u\n",
                    static_cast<unsigned>(q->current()->kind), q->current()->target_index1);
        EXPECT(q->current()->kind == OrderKind::Shoot);
        EXPECT_EQ(q->current()->target_index1, static_cast<std::uint32_t>(lead) + 1);
    }
    EXPECT(!all[h].arrested);
}
