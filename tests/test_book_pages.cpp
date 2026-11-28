// pins: the management book's page modules
// (game/ui/book/*_page). Each page lays out ONE widget list per pass â€” the
// rects the click chain and the cursor pick share â€” on the page space of a
// given client size; the actions write the world through SimCommands and
// ring the UI cues. Pixels stay the golden clip_* / qa_* shots' job.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/frame_context.h"
#include "present/camera/camera.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/biz_popup.h"
#include "assets/heads/photo_remap.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/book_screen.h"
#include "game/ui/drag_payload.h"
#include "game/ui/graphs_layout.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;
using goc::game::ui::PageSpace;
using goc::game::ui::UiCue;
using goc::game::ui::WidgetList;

namespace {

struct CueLog final : goc::game::ui::UiCues {
    std::vector<std::pair<UiCue, float>> rows;
    void play(UiCue c) override { rows.emplace_back(c, 0.0f); }
};

// One book over a world: the shell's services as the page modules see
// them (AppContext + WorldQueries + cues + the book state + confirm).
void core_walkout(goc::core::Entity& e, int gang) {
    e.deserted_gang = static_cast<std::int8_t>(gang);
    e.gang = -1;
}

struct BookRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    bool assets_ok = false;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::WorldQueries> wq;
    CueLog cues;
    book::BookState st;
    book::BookConfirm confirm;
    std::vector<int> refusals;
    std::optional<goc::data::ScenarioManifest> manifest;
    std::string scene_name = "Scene1";
    std::unique_ptr<goc::game::Session> session;   // the map's view seam
    bool help_mode = false;                   // the chrome's shell state
    std::string help_popup;
    goc::game::ui::BizHover spine_hover;
    goc::game::ui::DragPayload drag;
    std::unique_ptr<book::BookScreen> screen;

    BookRig() {
        assets_ok = assets.load(vfs);
        if (auto mp = vfs.resolve("Data/Scenario.xtx"))
            manifest = goc::data::ScenarioManifest::load(mp->string());
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_book_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
        session = std::make_unique<goc::game::Session>(*ctx);
        if (assets_ok)
            screen = std::make_unique<book::BookScreen>(
                book::BookContext{
                    *ctx, *wq, cues, st, confirm, book::book_inks(assets),
                    [this](int reason) { refusals.push_back(reason); }},
                book::BookShell{manifest, scene_name, *session},
                book::ChromeShell{help_mode, help_popup, spine_hover, drag},
                book::GangShell{drag});
    }
};

bool load_scene1(goc::core::World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

// The rect a page lays out = the page-space test the click chain ran.
bool rect_is(const goc::game::ui::Widget& w, const PageSpace& ps, int x,
             int y, int ww, int hh) {
    return w.rect.x == ps.X(x) && w.rect.y == ps.Y(y) &&
           w.rect.w == ps.W(ww) && w.rect.h == ps.W(hh);
}

// A cleared 640x480 page target (the 640 rung maps page px 1:1).
constexpr goc::assets::Rgba kPageBg{1, 2, 3, 255};
goc::present::Framebuffer page_fb(int w = 640, int h = 480) {
    goc::present::Framebuffer fb;
    fb.w = w;
    fb.h = h;
    fb.px.assign(static_cast<std::size_t>(w) * h, kPageBg);
    return fb;
}
// Any pixel of the window rect painted over the cleared target.
bool painted(const goc::present::Framebuffer& fb, int x, int y, int w,
             int h) {
    for (int yy = y; yy < y + h && yy < fb.h; ++yy)
        for (int xx = x; xx < x + w && xx < fb.w; ++xx) {
            const goc::assets::Rgba c =
                fb.px[static_cast<std::size_t>(yy) * fb.w + xx];
            if (c.r != kPageBg.r || c.g != kPageBg.g || c.b != kPageBg.b)
                return true;
        }
    return false;
}

// Fire widget `id` of the page's current layout (its action, as the click
// chain would run it; false = not laid out).
template <typename Page>
bool click_id(const Page& page, const PageSpace& ps, int id) {
    WidgetList wl;
    book::BookScreen::page_layout(page, ps, wl, -1.0f, -1.0f);
    for (const auto& w : wl.widgets())
        if (w.id == id) {
            if (w.on_click) w.on_click();
            return true;
        }
    return false;
}

}  // namespace

// The Resources spread (10,10). The give / Move-Sell
// buttons move stock between the gang pool and the lieutenant; the Black
// Market buys into the lieutenant at the price word; a left-icon drag in a
// shop quotes half the word and the right-page drop sells; the Â± pair takes
// no press; the vehicle pool gives cars to the lieutenant's own list.
namespace {
const goc::game::ui::Widget* find_widget(const WidgetList& wl, int id) {
    for (const auto& w : wl.widgets())
        if (w.id == id) return &w;
    return nullptr;
}
bool click_widget(BookRig& r, const PageSpace& ps, int id) {
    WidgetList wl;
    r.screen->resources.layout(ps, wl);
    const auto* w = find_widget(wl, id);
    if (!w) return false;
    return book::BookScreen::page_click(
        r.screen->resources, ps, static_cast<float>(w->rect.x + w->rect.w / 2),
        static_cast<float>(w->rect.y + w->rect.h / 2));
}
}  // namespace

GOC_TEST(book_resources_sweep2_weapons_and_vehicles) {
    using W = goc::core::World;
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    book::rebuild_roster(r.st, r.world);
    book::ResourcesPage::enter_weapons(r.st, r.confirm);
    EXPECT(r.st.left_mode == goc::game::ui::BookLeft::Resources);
    EXPECT(r.st.right_mode == goc::game::ui::BookRight::Resources);
    EXPECT_EQ(r.st.res_view, static_cast<int>(book::kResWeaponPool));
    const std::uint32_t t1 = r.screen->resources.target_index1();
    EXPECT(t1 != 0);
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    // Pool kind 0 (twin pistols) = the gang armory's carried-code-10 slot.
    r.world.debug_set_armory(hg, 7, 3);
    EXPECT_EQ(r.world.res_weapon_pool(hg, 0), 3);
    const int held0 = r.world.res_person_weapons(t1, 0);
    {
        WidgetList wl;
        r.screen->resources.layout(ps, wl);
        EXPECT(find_widget(wl, book::kResGiveId0) != nullptr);
        EXPECT(find_widget(wl, book::kResShopId) != nullptr);
        EXPECT(find_widget(wl, book::kResMinusId) == nullptr);   // inert
        EXPECT(find_widget(wl, book::kResPlusId) == nullptr);
    }
    EXPECT(click_widget(r, ps, book::kResGiveId0));   // cmd 27
    EXPECT_EQ(r.world.res_weapon_pool(hg, 0), 2);
    EXPECT_EQ(r.world.res_person_weapons(t1, 0), held0 + 1);
    EXPECT(click_widget(r, ps, book::kResMoveId0));   // cmd 28
    EXPECT_EQ(r.world.res_weapon_pool(hg, 0), 3);
    EXPECT_EQ(r.world.res_person_weapons(t1, 0), held0);
    // The Black Market: pick id 260 = kind 0 at word 4769 ($3000).
    EXPECT(click_widget(r, ps, book::kResShopId));
    EXPECT_EQ(r.st.res_view, static_cast<int>(book::kResBlackMarket));
    r.world.debug_set_gang_cash(hg, 0);
    EXPECT(click_widget(r, ps, 260));
    EXPECT_EQ(r.st.res_price, 3000);
    EXPECT(!click_widget(r, ps, book::kResAcceptId));   // cash < price
    r.world.debug_set_gang_cash(hg, 100000);
    EXPECT(click_widget(r, ps, book::kResAcceptId));    // cmd 29
    EXPECT_EQ(r.world.res_person_weapons(t1, 0), held0 + 1);
    EXPECT_EQ(r.world.gangs()[hg].cash, 100000 - 3000);
    EXPECT_EQ(r.world.res_weapon_pool(hg, 0), 3);       // not the pool
    // Sell by dragging the lieutenant's icon: half the word, cmd 30 on the
    // right page.
    {
        WidgetList wl;
        r.screen->resources.layout(ps, wl);
        EXPECT(find_widget(wl, book::kResMoveId0) == nullptr);   // shop: no click
    }
    // The left kind-0 icon berth (51,175) on the 640 rung.
    const int code = r.screen->resources.drag_source(ps, 60.0f, 185.0f);
    EXPECT_EQ(code, book::kResDragLeftWeapon);
    EXPECT_EQ(r.st.res_price, 1500);
    EXPECT(r.st.res_sell);
    EXPECT(r.screen->resources.drop(code, ps, 450.0f, 200.0f));
    EXPECT_EQ(r.world.res_person_weapons(t1, 0), held0);
    EXPECT_EQ(r.world.gangs()[hg].cash, 100000 - 3000 + 1500);
    // Vehicles: the pool's sedan row moves onto the lieutenant's list.
    book::ResourcesPage::enter_vehicles(r.st, r.confirm, 0);
    r.world.debug_set_armory(hg, W::kArmorySedan, 1);
    EXPECT_EQ(r.world.res_vehicle_pool(hg, 0), 1);
    const int v0 = r.world.res_person_vehicles(t1, 0);
    EXPECT(click_widget(r, ps, book::kResGiveId0));   // cmd 31
    EXPECT_EQ(r.world.res_vehicle_pool(hg, 0), 0);
    EXPECT_EQ(r.world.res_person_vehicles(t1, 0), v0 + 1);
    EXPECT(!click_widget(r, ps, book::kResGiveId0));  // the pool is empty
    // Both pages paint (the SP_Res1 fr15 / fr14 plates).
    auto fb = page_fb();
    const book::BookPaint paint{fb, ps, r.assets};
    r.screen->resources.draw(paint);
    EXPECT(painted(fb, 380, 60, 40, 40));
    r.screen->resources.draw_left(paint);
    EXPECT(painted(fb, 50, 172, 40, 40));
}
// Right page 8 = the Most Wanted report (0x475DA0) â€” no live
// widgets; with the report open each wanted member gets a LieutRight1 fr4
// card at (387, 49+69i); closed, the page paints nothing.
GOC_TEST(book_court_page_is_the_most_wanted_report) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    WidgetList wl;
    r.screen->court.layout(ps, wl);
    EXPECT(wl.empty());
    const auto& all = r.world.entities().all();
    const int hg = static_cast<int>(goc::game::human_gang_slot(r.world));
    // The cards are the city top-6 table (the
    // 0x5C4C20 weekly rebuild), not the old wanted-flag list - a wanted
    // flag alone shows nothing; suspicion >= 10 at the rebuild does.
    std::size_t pick = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == hg) {
            r.world.entities_mutable().all_mutable()[i].wanted = true;
            pick = i;
            break;
        }
    EXPECT(pick != SIZE_MAX);
    if (pick == SIZE_MAX) return;
    for (auto& e : r.world.entities_mutable().all_mutable()) e.suspicion = 0;
    r.world.rebuild_top_six();
    EXPECT(r.screen->court.most_wanted().empty());
    r.world.entities_mutable().all_mutable()[pick].suspicion = 40;
    r.world.rebuild_top_six();
    EXPECT_EQ(r.screen->court.most_wanted().size(), static_cast<std::size_t>(1));
    goc::present::Framebuffer fb = page_fb();
    const book::BookPaint p{fb, ps, r.assets};
    r.st.law_report = -1;
    r.screen->court.draw(p);
    EXPECT(!painted(fb, 387, 49, 60, 40));
    r.st.law_report = book::kLawRepMostWanted;
    r.screen->court.draw(p);
    EXPECT(painted(fb, 387, 49, 60, 40));
    EXPECT(r.cues.rows.empty());
}
// Objectives (left 9, the 0x704E30 port): read-only â€” no widgets; the
// heading + the first standings rows paint on the left page; the briefing
// tail never prints the authored "XXX" placeholder: a type-0 game (no
// territory target) excises the dead "control XXX blocks" clause.
GOC_TEST(book_objectives_page_report_and_briefing) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    WidgetList wl;
    r.screen->objectives.layout(ps, wl);
    EXPECT(wl.empty());
    goc::present::Framebuffer fb = page_fb();
    const book::BookPaint p{fb, ps, r.assets};
    r.screen->objectives.draw(p);
    EXPECT(painted(fb, 62, 46, 80, 12));    // "OBJECTIVES"
    EXPECT(painted(fb, 62, 78, 200, 60));   // header + standings
    const std::string brief = r.screen->objectives.briefing();
    if (r.world.victory().target_blocks <= 0)
        EXPECT(brief.find(", or be the first Gang Leader to control XXX "
                          "blocks") == std::string::npos);
    EXPECT(r.cues.rows.empty());
}

// Ledger (right 7): the retail close control 146 (re-pin: the
// EVADE TAX / AUDIT chips moved to the left accountant page's 'g' /
// 729 â€”); no week markers or paging (retail has neither);
// 146 closes the Finances report (0x5207F0 case 0:
// the map returns, the selection drops).
GOC_TEST(book_ledger_page_no_week_markers) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    WidgetList wl;
    r.screen->ledger.layout(ps, wl);
    const bool has_acc = r.screen->accountant.accountant() != SIZE_MAX;
    const std::size_t n0 = has_acc ? 1 : 0;
    // No marker widgets: 0x474F80 draws none (the old 0x7A8FDC berths
    // are the left accountant table's and the 800 run sat on the spine).
    EXPECT_EQ(wl.size(), n0);
    if (has_acc)
        EXPECT(wl.widgets()[0].id == book::kLedgerCloseId &&
               rect_is(wl.widgets()[0], ps, 578, 40, 22, 21) &&
               wl.widgets()[0].live);
    EXPECT(!book::BookScreen::page_live(r.screen->ledger, ps, 284.0f, 310.0f));
    // The old EVADE chip berth is dead paper now.
    EXPECT(!book::BookScreen::page_live(r.screen->ledger, ps, 470.0f,
                                        350.0f));
    if (has_acc) {
        // 146 closes the Finances report: the map returns.
        r.st.left_mode = goc::game::ui::BookLeft::Accountant;
        r.st.right_mode = goc::game::ui::BookRight::Ledger;
        r.st.acct_report = 0;
        r.st.acct_fin = true;
        EXPECT(book::BookScreen::page_click(r.screen->ledger, ps, 580.0f,
                                            42.0f));
        EXPECT(r.st.right_mode == goc::game::ui::BookRight::Map &&
               r.st.left_mode == goc::game::ui::BookLeft::Accountant &&
               !r.st.acct_fin && r.st.acct_report == -1);
    }
    goc::present::Framebuffer fb = page_fb();
    const book::BookPaint p{fb, ps, r.assets};
    r.screen->ledger.draw(p);
    EXPECT(painted(fb, 578, 40, 22, 21));     // the 146 close control
}

// Graphs (the 12,12 spread): the eleven authored icon buttons (retail ids
// 100..110) at (129+35i | 378+35(i-7), 383) 32x32 pick the series / the
// line-bar view / the data scope; the draw's hover caption follows the
// same widget list (an icon under the pointer prints its name).
GOC_TEST(book_graphs_page_icons) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    WidgetList wl;
    r.screen->graphs.layout(ps, wl);
    EXPECT_EQ(wl.size(), static_cast<std::size_t>(11));
    for (int t = 0; t < 11; ++t) {
        const auto& w = wl.widgets()[static_cast<std::size_t>(t)];
        EXPECT_EQ(w.id, book::kGraphIconId0 + t);
        EXPECT(rect_is(w, ps, goc::game::ui::graph_icon_x(t), 383, 32, 32));
    }
    const auto click_icon = [&](int t) {
        return book::BookScreen::page_click(
            r.screen->graphs, ps,
            static_cast<float>(goc::game::ui::graph_icon_x(t) + 10), 390.0f);
    };
    EXPECT(click_icon(2) && r.st.graph_series == 2);
    EXPECT(click_icon(8) && r.st.graph_bars);
    EXPECT(click_icon(7) && !r.st.graph_bars);
    EXPECT(click_icon(9) && !r.st.graph_all);
    EXPECT(click_icon(10) && r.st.graph_all);
    EXPECT_EQ(r.cues.rows.size(), static_cast<std::size_t>(5));
    // No hover caption band: the icon names are tooltip rows only.
    goc::present::Framebuffer idle = page_fb(), hov = page_fb();
    r.screen->graphs.draw(book::BookPaint{idle, ps, r.assets}, -1.0f, -1.0f);
    r.screen->graphs.draw(book::BookPaint{hov, ps, r.assets}, 140.0f, 390.0f);
    bool differs = false;
    for (std::size_t i = 0; i < idle.px.size() && !differs; ++i)
        differs = idle.px[i].r != hov.px[i].r || idle.px[i].g != hov.px[i].g ||
                  idle.px[i].b != hov.px[i].b;
    EXPECT(!differs);
    EXPECT(painted(idle, 47, 39, 100, 40));   // the GraphScreen1 plate
}

// Lawyer (left 8): the chips and the member rows (none in
// trouble on a fresh Scene1) â€” every one cursor-live; removed the
// recode BAIL / BRIBE plates (retail has no such verbs). GO STRAIGHT either
// names its blocker or raises the book confirm whose YES commits.
GOC_TEST(book_lawyer_page_chips_rows_and_plates) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    WidgetList wl;
    r.screen->lawyer.layout(ps, wl);
    // 0x475570: the header's sack / kill / pay (with a lawyer), the column
    // toggles 118 / 119 and the Reports strip 719-724 (no report open: no pager,
    // no type strip).
    for (const auto& w : wl.widgets()) EXPECT(w.live);
    for (const auto& w : wl.widgets()) EXPECT(w.id != book::kLawPrevId);
    bool saw719 = false;
    for (const auto& w : wl.widgets()) saw719 = saw719 || w.id == book::kLawReportId0;
    EXPECT(saw719);
    // The Orders column: 729-732 open the job card; Go Straight's Confirm commits
    // through the same gate the old chip used (a blocker refuses, no confirm).
    r.st.law_orders = true;
    WidgetList ol;
    r.screen->lawyer.layout(ps, ol);
    bool saw729 = false;
    for (const auto& w : ol.widgets())
        if (w.id == book::kLawOrderId0 + 2) {
            saw729 = true;
            w.on_click();
        }
    EXPECT(saw729);
    EXPECT_EQ(r.st.law_order, 2);
    WidgetList cl;
    r.screen->lawyer.layout(ps, cl);
    bool confirmed = false;
    for (const auto& w : cl.widgets())
        if (w.id == book::kLawConfirmId) {
            confirmed = true;
            w.on_click();
        }
    EXPECT(confirmed);
    if (r.confirm.active) {
        EXPECT(r.confirm.on_yes != nullptr);
        r.confirm.on_yes();
        EXPECT(r.world.politics().straight[goc::game::human_gang_slot(r.world)]);
    } else {
        EXPECT(!r.st.lawyer_status.empty());
    }
    r.st.law_orders = false;
    r.st.law_order = -1;
    goc::present::Framebuffer fb = page_fb();
    r.screen->lawyer.draw(book::BookPaint{fb, ps, r.assets});
    EXPECT(painted(fb, 62, 46, 60, 12));      // "LAWYER"
    EXPECT(painted(fb, 62, 80, 122, 15));     // the GO STRAIGHT chip
    // The Reports strip. 721 opens Crimes (the
    // first type with records), a second press closes it (0x6C7A90); 719
    // opens Most Wanted on right page 8. The strip types are Bribe..Torch.
    EXPECT_EQ(book::law_order_type(0x19), 7);        // Bomb
    EXPECT(book::law_type_order(10) == 0x1C);        // Torch
    EXPECT_EQ(book::law_order_type(0x16), -1);       // Meeting: no type
    const auto rep_click = [&](int rep) {
        WidgetList w2;
        r.screen->lawyer.layout(ps, w2);
        for (const auto& w : w2.widgets())
            if (w.id == book::kLawReportId0 + rep)
                return book::BookScreen::page_click(
                    r.screen->lawyer, ps,
                    static_cast<float>(w.rect.x + w.rect.w / 2),
                    static_cast<float>(w.rect.y + w.rect.h / 2));
        return false;
    };
    r.confirm = book::BookConfirm{};
    EXPECT(rep_click(book::kLawRepCrimes));
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepCrimes));
    EXPECT(rep_click(book::kLawRepCrimes));
    EXPECT_EQ(r.st.law_report, -1);
    r.st.left_mode = goc::game::ui::BookLeft::Lawyer;
    EXPECT(rep_click(book::kLawRepMostWanted));
    EXPECT(r.st.right_mode == goc::game::ui::BookRight::Court);
    EXPECT_EQ(r.st.law_report, static_cast<int>(book::kLawRepMostWanted));
}

// Diplomacy (left 14): per rival block (82-px pitch from y 78) the five
// setting chips then the snitch chip; then the prisoner rows. A setting
// chip writes the player's own stance byte through SimCommands with the
// click cue â€” the WAR level rings the telegram cue.
GOC_TEST(book_diplomacy_page_settings_and_snitch) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const auto rivals = r.screen->diplomacy.rival_rows();
    EXPECT(!rivals.empty() && rivals.size() <= 3);
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    const std::size_t g0 = rivals[0];
    // The gang tab 709 + g picks the gang, 100-104 set the stance.
    const auto press = [&](int id) {
        WidgetList l;
        r.screen->diplomacy.layout(ps, l);
        for (const auto& w : l.widgets())
            if (w.id == id && w.on_click) {
                EXPECT(w.live);
                w.on_click();
                return true;
            }
        return false;
    };
    EXPECT(press(book::kDiploTabId0 + static_cast<int>(g0)));
    EXPECT_EQ(r.st.dip_gang, static_cast<int>(g0));
    EXPECT(press(book::kDiploStanceId0 + 1));
    EXPECT_EQ(static_cast<int>(r.world.gangs()[hg].stance[g0]), 1);
    EXPECT(r.cues.rows.back().first == UiCue::Click);
    EXPECT(press(book::kDiploStanceId0 + 4));
    EXPECT_EQ(static_cast<int>(r.world.gangs()[hg].stance[g0]), 4);
    EXPECT(r.cues.rows.back().first == UiCue::Message);
    // The Snitch tab, an offer, Accept: the old chip's purchase.
    EXPECT(press(book::kDiploSnitchTabId0));
    EXPECT_EQ(r.st.dip_snitch, 0);
    EXPECT(press(book::kDiploOfferId0 + static_cast<int>(g0)));
    EXPECT_EQ(r.st.dip_offer, static_cast<int>(g0));
    EXPECT(press(book::kDiploAcceptId));
    EXPECT(!r.st.diplo_status.empty());
    r.st.dip_snitch = -1;
    r.st.dip_offer = -1;
    r.st.dip_gang = static_cast<int>(g0);
    // Map / Gangsters toggles the name list.
    EXPECT(press(book::kDiploListId));
    EXPECT(r.st.dip_list);
    goc::present::Framebuffer fb = page_fb();
    r.screen->diplomacy.draw(book::BookPaint{fb, ps, r.assets});
    EXPECT(painted(fb, 58, 202, 38, 35));   // the first setting button
    // No rival cash on the spread - the page
    // draws byte-identical whatever the rivals hold.
    for (const std::size_t g : rivals) r.world.debug_set_gang_cash(g, 1);
    goc::present::Framebuffer fa = page_fb();
    r.screen->diplomacy.draw(book::BookPaint{fa, ps, r.assets});
    for (const std::size_t g : rivals) r.world.debug_set_gang_cash(g, 987654);
    goc::present::Framebuffer fz = page_fb();
    r.screen->diplomacy.draw(book::BookPaint{fz, ps, r.assets});
    bool same = fa.px.size() == fz.px.size();
    for (std::size_t i = 0; same && i < fa.px.size(); ++i)
        same = fa.px[i].r == fz.px[i].r && fa.px[i].g == fz.px[i].g &&
               fa.px[i].b == fz.px[i].b;
    EXPECT(same);
}

// The scroll-arrow rules of the fills 0x601390 /
// 0x601760 and the releases 0x5E7990 / 0x5E8140 â€” four cards per click,
// up floors at 0, PERSONNEL's down clamps to count - 4, the HOODS fill
// steps a past-the-end scroll back by 4; enable = scroll > 0 / count -
// scroll > 4.
GOC_TEST(book_hire_arrows_regrade44) {
    EXPECT(!book::hire_up_enabled(0));
    EXPECT(book::hire_up_enabled(4));
    EXPECT(!book::hire_down_enabled(0, 4));
    EXPECT(book::hire_down_enabled(0, 5));
    EXPECT(!book::hire_down_enabled(4, 8));
    EXPECT_EQ(book::hire_scroll_up(4), 0);
    EXPECT_EQ(book::hire_scroll_up(2), 0);
    EXPECT_EQ(book::hire_scroll_up(9), 5);
    EXPECT_EQ(book::hire_scroll_down(0, 6, true), 2);    // clamp count - 4
    EXPECT_EQ(book::hire_scroll_down(0, 9, true), 4);
    EXPECT_EQ(book::hire_scroll_down(0, 6, false), 4);   // HOODS: no clamp
    EXPECT_EQ(book::hire_fill_clamp(4, 6), 4);
    EXPECT_EQ(book::hire_fill_clamp(8, 8), 4);           // >= count: -4
    EXPECT_EQ(book::hire_fill_clamp(4, 2), 0);
    EXPECT_EQ(book::kHireUpId, 231);
    EXPECT_EQ(book::kHireDownId, 232);
}

// The retail HOODS / PERSONNEL furniture. PERSONNEL
// (right 6) lists the selected type tab (743-745; hood tab = 2) with 165,
// 233, the arrows and the slot portraits 166-169; a portrait press selects
// the slot and lays out the hood detail buttons 157 / 158 / 159 / 155
// (x 568, y 319 + 27i); a broke 155 refuses with the deny cue + the -7
// voice. HOODS (right 5) sorts the pool by the key (743-753), 155 raises
// the sack confirm, 158 opens the money clip on the current pay, 162 steps
// it and the second 158 commits it (0x416BF0 -> cmd 12).
GOC_TEST(book_hire_page_rows_scroll_and_actions) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const auto find = [](const WidgetList& wl, int id) {
        const goc::game::ui::Widget* f = nullptr;
        for (const auto& w : wl.widgets())
            if (w.id == id) f = &w;
        return f;
    };
    const auto click = [&](int x, int y) {
        return book::BookScreen::page_click(r.screen->hire, ps,
                                            static_cast<float>(x),
                                            static_cast<float>(y));
    };
    r.st.right_mode = goc::game::ui::BookRight::Personnel;
    r.st.pers_tab = 2;
    r.st.roster = goc::game::gang_roster(r.world);
    // (re-pinned on main's approval): the rows are the men on the human's
    // +0x27C list (0x602230); five free hoods listed.
    for (int k = 0; k < 5; ++k) {
        goc::core::Entity fm;
        fm.id = 0xFB100000u + static_cast<std::uint32_t>(k);
        fm.kind = goc::core::EntityKind::Person;
        fm.raw_tag = 29;
        fm.gang = -1;
        fm.fine_col = 10;
        fm.fine_row = 10;
        r.world.entities_mutable().add(fm);
        r.world.debug_list_recruit(goc::game::human_gang_slot(r.world),
                                   static_cast<std::uint32_t>(r.world.entities().size()));
    }
    const std::vector<std::size_t> prow = book::personnel_rows(r.world, 2);
    EXPECT_EQ(prow.size(), std::size_t{5});
    for (std::size_t i : prow) EXPECT_EQ(static_cast<int>(r.world.entities().all()[i].raw_tag), 29);
    {
        WidgetList wl;
        r.screen->hire.layout(ps, wl);
        const auto* close = find(wl, book::kHpCloseId);
        EXPECT(close && rect_is(*close, ps, 578, 40, 22, 21));
        EXPECT(find(wl, book::kHpAllPoolId) != nullptr);
        EXPECT(find(wl, book::kHireUpId) == nullptr);
        EXPECT((find(wl, book::kHireDownId) != nullptr) == (prow.size() > 4));
        EXPECT(find(wl, book::kHpPromoteId) == nullptr);   // nothing selected
        if (!prow.empty()) {
            const auto* s0 = find(wl, book::kHpSlotId0);
            EXPECT(s0 && rect_is(*s0, ps, 383, 44, 64, 64));
        }
    }
    if (!prow.empty()) {
        EXPECT(click(390, 50));
        EXPECT_EQ(r.st.pers_sel, 0);
        WidgetList wl;
        r.screen->hire.layout(ps, wl);
        EXPECT(find(wl, book::kHpPayId) != nullptr);
        const auto* pool = find(wl, book::kHpSackId);
        EXPECT(pool && rect_is(*pool, ps, 568, 400, 24, 24));
        // Cmd 26 (0x6813A0 / 0x681460) has no cash gate: a broke gang hires.
        r.world.debug_set_gang_cash(goc::game::human_gang_slot(r.world), 0);
        const std::size_t refusals = r.refusals.size();
        EXPECT(click(570, 402));
        EXPECT(r.cues.rows.back().first == UiCue::Message);
        EXPECT_EQ(r.refusals.size(), refusals);
        EXPECT_EQ(r.world.entities().all()[prow[0]].gang, goc::game::human_gang_idx(r.world));
    }
    // HOODS: the pool sorted by Intelligence (key 0), descending.
    r.confirm = book::BookConfirm{};
    r.st.right_mode = goc::game::ui::BookRight::Hoods;
    const std::vector<std::size_t> hoods = book::hoods_sorted(r.world, 0);
    EXPECT_EQ(hoods.size(), book::pool_hoods(r.world).size());
    const auto& all = r.world.entities().all();
    for (std::size_t i = 1; i < hoods.size(); ++i)
        EXPECT(all[hoods[i - 1]].intelligence >= all[hoods[i]].intelligence);
    if (!hoods.empty()) {
        EXPECT(click(390, 50));
        EXPECT_EQ(r.st.hood_sel, 0);
        EXPECT(click(570, 321));   // 155 sack
        EXPECT(r.confirm.active && r.confirm.on_yes != nullptr);
        EXPECT(r.confirm.text.find("sack") != std::string::npos);
        r.confirm = book::BookConfirm{};
        const int pay0 = all[hoods[0]].paid_wage();
        EXPECT(click(570, 402));   // 158 opens the clip
        EXPECT(r.st.hp_clip && r.st.hp_clip_val == pay0);
        EXPECT(click(345, 406));   // 162 +1
        EXPECT_EQ(r.st.hp_clip_val, std::min(999, pay0 + 1));
        goc::present::Framebuffer fc = page_fb();
        r.screen->hire.draw(book::BookPaint{fc, ps, r.assets});
        EXPECT(painted(fc, 384, 312, 200, 100));   // notepad + clip
        EXPECT(click(570, 402));   // 158 closes + commits the pay
        EXPECT(!r.st.hp_clip);
        EXPECT_EQ(all[hoods[0]].paid_wage(), std::min(999, pay0 + 1));
    }
    // The sort strip: key 3 (Firearms) deselects and re-sorts.
    EXPECT(click(324 + goc::game::ui::kVerbSlotX + 2,
                 43 + goc::game::ui::verb_slot_y(3) + 2));
    EXPECT_EQ(r.st.hood_key, 3);
    EXPECT_EQ(r.st.hood_sel, -1);
    goc::present::Framebuffer fb = page_fb();
    r.screen->hire.draw(book::BookPaint{fb, ps, r.assets});
    EXPECT(painted(fb, 324, 43, 54, 100));   // the strip
    if (!hoods.empty()) EXPECT(painted(fb, 387, 49, 100, 40));   // card 0
}

// The 0x601E80 star table (half-stars; Intelligence keys >> 4, the
// rest >> 2) and the 0x602560 key -> skill byte map.
GOC_TEST(book_hire_page_stars_and_keys_ui4) {
    EXPECT_EQ(book::hp_half_stars(0, 0), 1);
    EXPECT_EQ(book::hp_half_stars(0, 0xFF), 10);
    EXPECT_EQ(book::hp_half_stars(0, 128), 6);    // 128 >> 4 = 8
    EXPECT_EQ(book::hp_half_stars(3, 32), 6);     // 32 >> 2 = 8
    EXPECT_EQ(book::hp_half_stars(3, 63), 10);
    EXPECT_EQ(book::hp_half_stars(3, 200), 10);   // past the table: clamped
    goc::core::Entity e;
    e.intelligence = 1;
    e.organisation = 2;
    e.business = 3;
    e.firearms = 4;
    e.skills_aux = {7, 5, 10, 8, 6};   // Arson, Fists, Driving, Explosives, Knives
    e.intimidation = 9;
    e.stealth = 11;
    for (int k = 0; k < 11; ++k)
        EXPECT_EQ(book::hp_skill(e, k), k + 1);
}

// Net cmd 47 (0x681980 L146-L150) moves every listed man not a 26 / 27
// into the gang pool; the specialists stay listed. (re-pinned on main's
// approval): the list is the human's +0x27C, not the retired rolled pool.
GOC_TEST(world_hire_all_to_pool_cmd47) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    for (int k = 0; k < 4; ++k) {
        goc::core::Entity fm;
        fm.id = 0xFB110000u + static_cast<std::uint32_t>(k);
        fm.kind = goc::core::EntityKind::Person;
        fm.raw_tag = k == 1 ? 26 : 29;   // three hoods and an accountant
        fm.gang = -1;
        fm.fine_col = 10;
        fm.fine_row = 10;
        r.world.entities_mutable().add(fm);
        r.world.debug_list_recruit(hg, static_cast<std::uint32_t>(r.world.entities().size()));
    }
    const std::size_t pool0 = book::pool_hoods(r.world).size();
    EXPECT_EQ(r.world.hire_listed_all_to_pool(), 3);
    EXPECT_EQ(r.world.recruit_list(hg).size(), std::size_t{1});   // the accountant
    EXPECT_EQ(book::pool_hoods(r.world).size(), pool0 + 3);
}

// The (268,44) / (243,44) column toggles' authored captions â€” the
// Tooltips.dat rows the record read names (0-based 144 / 145 =
// the records' 1-based tooltip ids 145 / 146): REPORTS is widget 118.
GOC_TEST(book_column_toggle_captions_ui13) {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets a;
    if (!a.load(vfs) || a.tooltips.size() <= 146) {
        std::printf("  (skipped: install or Tooltips.dat absent)\n");
        return;
    }
    EXPECT(a.tooltips[goc::game::ui::kTogReportsTip] == "Reports");
    EXPECT(a.tooltips[goc::game::ui::kTogOrdersTip] == "Orders");
    // The six report tabs follow at rows 146.. ("This Week's Orders").
    EXPECT(a.tooltips[goc::game::ui::kRepTipBase] == "This Week's Orders");
}

// The bottom curl is the retail "Hit the streets!" button (record
// +350, widget 400): its authored caption + help topic (0-based rows of
// the 1-based record ids 109); while planning the vault's bottom curl
// requests the week (the shell's begin_week hook), mid-week it returns.
GOC_TEST(book_bottom_curl_hits_the_streets_ui14) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    if (r.assets.tooltips.size() > 108)
        EXPECT(r.assets.tooltips[goc::game::ui::kHitStreetsTip] ==
               "Hit the streets!");
    if (r.assets.help_topics.size() > 108)
        EXPECT(r.assets.help_topics[goc::game::ui::kHitStreetsHelp].rfind(
                   "HIT THE STREETS!", 0) == 0);
    book::SaveLoadPage& v = r.screen->saveload;
    int begins = 0;
    v.set_hooks(book::SaveLoadHooks{{}, {}, {}, [&]() { ++begins; }});
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.saveload = true;
    r.st.left_mode = goc::game::ui::BookLeft::SaveLoad;
    // Mid-week: the bottom curl (599,427) returns to the book page.
    EXPECT(!r.world.planning());
    EXPECT(book::BookScreen::page_click(v, ps, 610.0f, 440.0f));
    EXPECT(begins == 0 && !r.st.saveload);
    // Planning: the same curl requests the week; the page stays.
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    EXPECT(r.world.planning());
    r.st.saveload = true;
    r.st.left_mode = goc::game::ui::BookLeft::SaveLoad;
    EXPECT(book::BookScreen::page_click(v, ps, 610.0f, 440.0f));
    EXPECT(begins == 1 && r.st.saveload);
    // The top curl stays the return either way.
    EXPECT(book::BookScreen::page_click(v, ps, 620.0f, 30.0f));
    EXPECT(begins == 1 && !r.st.saveload);
}

// The newspaper's input (mode 11): the seven section tabs (strip order:
// sections first, the front page last), a reader-opened paper's top-tab
// map (click-live, cursor-dead â€” the preserved quirk) + the fold back to
// the book; the auto-presented paper's whole-window dismiss to the city.
GOC_TEST(book_news_page_tabs_fold_and_dismiss) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    int homes = 0;
    r.screen->news.set_hooks(book::NewsHooks{[&]() { ++homes; }});
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.news = true;
    r.st.left_mode = goc::game::ui::BookLeft::News;
    WidgetList wl;
    r.screen->news.layout(ps, wl);
    EXPECT_EQ(wl.size(), static_cast<std::size_t>(15));
    // Re-pin: the paper's top tab strip is live (0x5FF080 maps
    // the 700-818 tab ids to the arrow 8; it was dead to the cursor).
    EXPECT(wl.widgets()[7].id == 700 && wl.widgets()[7].live);
    EXPECT(wl.widgets()[14].id == book::kNewsFoldId && wl.widgets()[14].live);
    // Strip slot 0 = section 1; the last slot = the front page.
    EXPECT(book::BookScreen::page_click(r.screen->news, ps, 60.0f, 100.0f));
    EXPECT_EQ(r.st.news_tab, 1);
    EXPECT(book::BookScreen::page_click(r.screen->news, ps, 500.0f, 100.0f));
    EXPECT_EQ(r.st.news_tab, 0);
    // A plain page point is dead paper on a reader-opened paper.
    EXPECT(!book::BookScreen::page_live(r.screen->news, ps, 320.0f, 300.0f));
    // The fold returns to the book page (restore token), not the city.
    EXPECT(book::BookScreen::page_click(r.screen->news, ps, 610.0f, 440.0f));
    EXPECT(!r.st.news && homes == 0);
    // The auto paper: anywhere dismisses to the city.
    r.st.news = true;
    r.st.news_auto = true;
    WidgetList wa;
    r.screen->news.layout(ps, wa);
    EXPECT_EQ(wa.size(), static_cast<std::size_t>(9));
    EXPECT(book::BookScreen::page_live(r.screen->news, ps, 320.0f, 300.0f));
    EXPECT(book::BookScreen::page_click(r.screen->news, ps, 320.0f, 300.0f));
    EXPECT_EQ(homes, 1);
}

// The setMode port (0x414BA0): the lawyer page insists on its court half,
// the graphs own the spread, the Restore token resolves from the stash
// (map modes never stash), leaving the gang page closes the orders book,
// and every switch drops the pending order target and the confirm.
GOC_TEST(book_set_pages_setmode_port) {
    book::BookState st;
    book::BookConfirm cf;
    using goc::game::ui::BookLeft;
    using goc::game::ui::BookRight;
    st.book_open = true;
    st.order_pending = 7;
    cf.active = true;
    book::set_pages(st, cf, BookLeft::Lawyer, BookRight::Map);
    EXPECT(st.left_mode == BookLeft::Lawyer &&
           st.right_mode == BookRight::Court);
    EXPECT(!st.book_open && st.order_pending == -1 && !cf.active);
    book::set_pages(st, cf, BookLeft::Graphs, BookRight::Map);
    EXPECT(st.right_mode == BookRight::Graphs);
    EXPECT(st.prev_left == BookLeft::Lawyer &&
           st.prev_right == BookRight::Court);
    book::set_pages(st, cf, BookLeft::Restore, BookRight::Restore);
    EXPECT(st.left_mode == BookLeft::Lawyer &&
           st.right_mode == BookRight::Court);
    book::set_pages(st, cf, BookLeft::SaveLoad, BookRight::SaveLoad);
    EXPECT(st.saveload && !st.news);
}

// Save & Load (the 13,13 vault): the tab strip (live to the click, dead to
// the cursor â€” the preserved quirk), twelve slot rows on the per-rung grid,
// SAVE / LOAD through the shell hooks, the two curls back to the page.
GOC_TEST(book_saveload_page_slots_and_plates) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    book::SaveLoadPage& v = r.screen->saveload;
    EXPECT(v.slot_path(0) == "saves/slot1_Scene1.gocsave");
    // Slots 11 / 12 are the weekly autosave pair (retail
    // "Week %i.011" even weeks / ".012" odd weeks, 0x7041E0).
    EXPECT(v.slot_path(10) == "saves/auto_even_Scene1.gocsave");
    EXPECT(v.slot_path(11) == "saves/auto_odd_Scene1.gocsave");
    std::string saved;
    int loads = 0;
    v.set_hooks(book::SaveLoadHooks{
        [&](const std::string& p) { saved = p; return true; },
        [&](const std::string&, bool*) { ++loads; return true; }, {}});
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.open = true;
    book::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::SaveLoad,
                    goc::game::ui::BookRight::SaveLoad);
    WidgetList wl;
    v.layout(ps, wl);
    // Re-pin (was 23: the always-on slot rows + plates): the
    // closed view = 7 tabs + the button row (100, 101, 105, 124, 127, 140)
    // + the two curls; the slot list is a sub-panel now.
    EXPECT_EQ(wl.size(), static_cast<std::size_t>(15));
    // Re-pin: the vault's tab strip is live (0x5FF080, ids
    // 700-818 -> arrow 8; it was dead to the cursor).
    for (int t = 0; t < 7; ++t)
        EXPECT(wl.widgets()[static_cast<std::size_t>(t)].live);
    EXPECT(wl.widgets()[7].id == book::kVaultSaveId);
    EXPECT(wl.widgets()[8].id == book::kVaultLoadId);
    // Load is greyed (state 2, no hit id) while no slot holds a file.
    EXPECT(wl.widgets()[8].live == v.any_slot());
    // 100 Save: the save list (mode 4) opens; the rows are the records
    // @444+20i / @684+20i (pitch 22 at 640).
    EXPECT(click_id(v, ps, book::kVaultSaveId));
    EXPECT(r.st.opt.panel == book::OptPanel::SlotList &&
           r.st.opt.slot_mode == 4 && r.st.slot_sel == -1);
    // Slot 3's name row at (139, 90 + 22*3).
    EXPECT(book::BookScreen::page_click(v, ps, 150.0f, 164.0f));
    EXPECT_EQ(r.st.slot_sel, 3);
    // A picked slot shows Accept 103 / Reject 104; Reject drops the pick.
    EXPECT(click_id(v, ps, book::kVaultRejectId));
    EXPECT_EQ(r.st.slot_sel, -1);
    // Slot 11 (the even-week autosave) is not selectable in the save list.
    EXPECT(book::BookScreen::page_click(v, ps, 150.0f, 90.0f + 22.0f * 10 + 4));
    EXPECT_EQ(r.st.slot_sel, -1);
    // Accept on an empty slot saves at once (0x703F80 via 0x703F60). U13 re-pin
    // (UI-SAVENAME, main's approval): the pick builds the name edit (0x703E70); an
    // empty slot's leaves Accept dead (+16815 = 2) until a name is typed, and the
    // save goes to <name>.0<slot> (0x703F80).
    EXPECT(book::BookScreen::page_click(v, ps, 150.0f, 164.0f));
    if (!v.slot_exists(3)) {
        click_id(v, ps, book::kVaultAcceptId);
        EXPECT(saved.empty() && r.st.slot_sel == 3);
        book::save_name_type(r.st, "Mine");
        EXPECT(click_id(v, ps, book::kVaultAcceptId));
        EXPECT(saved == book::SaveLoadPage::named_slot_path("Mine", 3) &&
               r.st.slot_sel == -1);
        EXPECT(!r.confirm.active);
        EXPECT(r.st.opt.panel == book::OptPanel::SlotList);
    }
    // 100 again closes the save list.
    EXPECT(click_id(v, ps, book::kVaultSaveId));
    EXPECT(r.st.opt.panel == book::OptPanel::None);
    // The News tab (704) leaves the vault for the paper.
    EXPECT(book::BookScreen::page_click(v, ps, 340.0f, 10.0f));
    EXPECT(r.st.news && !r.st.saveload);
    EXPECT_EQ(loads, 0);
}

// (Â§3.4): the Game Options view's sub-panels are
// exclusive (a panel button closes its own panel, else resets the view and
// opens its own), the Quit verbs sit behind YES / NO confirms (the button
// lit while its dialog is up), the knobs drag both volumes live (0x7049D0),
// the mutes apply live, the CD controls run the apply 0x704BA0, and
// Objectives 140 is not hit under the Volume panel and greyed in a
// tutorial.
GOC_TEST(book_options_panels_regrade2) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    book::SaveLoadPage& v = r.screen->saveload;
    int restarts = 0, news = 0, quits = 0, vol_calls = 0, applies = 0;
    int last_sfx = -1, last_cd = -1;
    bool mute_sfx = false, mute_cd = false;
    goc::game::CdPanel applied;
    book::SaveLoadHooks h;
    h.volumes = [&](int s, int c) {
        ++vol_calls;
        last_sfx = s;
        last_cd = c;
    };
    h.mutes = [&](bool s, bool c) {
        mute_sfx = s;
        mute_cd = c;
    };
    h.cd_apply = [&](goc::game::CdPanel& c) {
        ++applies;
        applied = c;
    };
    h.quit_game = [&] { ++quits; };
    h.new_city = [&] { ++news; };
    h.restart_city = [&] { ++restarts; };
    v.set_hooks(h);
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.open = true;
    book::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::SaveLoad,
                    goc::game::ui::BookRight::SaveLoad);
    // 105 Quit -> the Quit panel; 108 raises the restart confirm, lit.
    EXPECT(click_id(v, ps, book::kOptQuitId));
    EXPECT(r.st.opt.panel == book::OptPanel::Quit);
    EXPECT(click_id(v, ps, book::kOptRestartId));
    EXPECT(r.confirm.active && r.confirm.buttons == 4 &&
           r.confirm.text == book::kOptRestartAsk);
    EXPECT_EQ(r.st.opt.quit_lit, book::kOptRestartId);
    // YES runs the verb (the dialog callback slot +5308).
    auto yes = std::move(r.confirm.on_yes);
    r.confirm = book::BookConfirm{};
    yes();
    EXPECT_EQ(restarts, 1);
    // The lit drops once the dialog is gone (the per-frame track).
    v.track(ps, 0.0f, 0.0f, false);
    EXPECT_EQ(r.st.opt.quit_lit, 0);
    EXPECT(click_id(v, ps, book::kOptNewCityId));
    EXPECT(r.confirm.text == book::kOptNewCityAsk);
    r.confirm = book::BookConfirm{};
    EXPECT(click_id(v, ps, book::kOptQuitGameId));
    EXPECT(r.confirm.text == book::kOptQuitAsk);
    yes = std::move(r.confirm.on_yes);
    r.confirm = book::BookConfirm{};
    yes();
    EXPECT(quits == 1 && news == 0);
    // 124 Volume closes Quit (exclusive) and lays the knobs out from the
    // volumes (0x704990: off = 215 - (215*vol >> 8)).
    r.st.opt.sfx_vol = 200;
    r.st.opt.cd_vol = 100;
    EXPECT(click_id(v, ps, book::kOptVolumeId));
    EXPECT(r.st.opt.panel == book::OptPanel::Volume);
    WidgetList wv;
    v.layout(ps, wv);
    bool has140 = false;
    for (const auto& w : wv.widgets())
        has140 = has140 || w.id == book::kOptObjectivesId;
    EXPECT(!has140);   // 140 is not hit while Volume is open
    EXPECT_EQ(r.st.opt.sfx_off, 215 - ((215 * 200) >> 8));
    EXPECT_EQ(r.st.opt.cd_off, 215 - ((215 * 100) >> 8));
    // Press the SFX knob, hold LMB at y = 86 + 10 + 43 (grabbed 10 px
    // below its top): off 43 -> vol (172 << 8) / 215 = 204; the music
    // knob keeps its offset (vol re-derived from it).
    EXPECT(click_id(v, ps, book::kOptSfxKnobId));
    EXPECT_EQ(r.st.opt.drag, book::kOptSfxKnobId);
    v.track(ps, 140.0f, 86.0f + 10.0f + 43.0f, true);
    EXPECT_EQ(r.st.opt.sfx_off, 43);
    EXPECT_EQ(last_sfx, (172 << 8) / 215);
    EXPECT_EQ(last_cd, ((215 - r.st.opt.cd_off) << 8) / 215);
    // Above the travel clamps to 0 = full scale 255.
    v.track(ps, 140.0f, 0.0f, true);
    EXPECT(r.st.opt.sfx_off == 0 && last_sfx == 255);
    // Release clears the latch: no more applies.
    const int calls = vol_calls;
    v.track(ps, 140.0f, 300.0f, false);
    EXPECT_EQ(r.st.opt.drag, 0);
    v.track(ps, 140.0f, 300.0f, false);
    EXPECT_EQ(vol_calls, calls);
    // 125 / 126: the mutes apply live.
    EXPECT(click_id(v, ps, book::kOptMuteSfxId));
    EXPECT(mute_sfx && !mute_cd && r.st.opt.sfx_mute);
    EXPECT(click_id(v, ps, book::kOptMuteCdId));
    EXPECT(mute_sfx && mute_cd);
    // 124 again closes the panel.
    EXPECT(click_id(v, ps, book::kOptVolumeId));
    EXPECT(r.st.opt.panel == book::OptPanel::None);
    // 127 CD: 128 Random runs the apply with the radio bytes set.
    EXPECT(click_id(v, ps, book::kOptCdId));
    EXPECT(r.st.opt.panel == book::OptPanel::Cd);
    EXPECT(click_id(v, ps, book::kOptRandomId));
    EXPECT(applies == 1 && applied.random == 1 && applied.cont == 0);
    // A track row with Random lit falls back to Continuous, sets the
    // track (id - 133) and applies.
    r.st.opt.cd.random = 1;
    EXPECT(click_id(v, ps, book::kOptTrackId0 + 1));
    EXPECT(applies == 2 && applied.track == 3 && applied.cont == 1 &&
           applied.random == 0);
    // Both ambients on: the radios are greyed (no hit id).
    r.st.opt.cd.random = r.st.opt.cd.cont = r.st.opt.cd.repeat = 2;
    EXPECT(click_id(v, ps, book::kOptRandomId));
    EXPECT_EQ(applies, 2);
    // 140 Objectives: resets the view (CD closes) and raises the popup.
    EXPECT(click_id(v, ps, book::kOptObjectivesId));
    EXPECT(r.st.opt.objectives &&
           r.st.opt.panel == book::OptPanel::None);
    EXPECT(click_id(v, ps, book::kOptObjectivesId));
    EXPECT(!r.st.opt.objectives);
    // Leaving the view resets it (0x414BA0 -> 0x703A20).
    EXPECT(click_id(v, ps, book::kOptQuitId));
    book::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::Gang,
                    goc::game::ui::BookRight::Map);
    EXPECT(r.st.opt.panel == book::OptPanel::None);
    // A tutorial session greys 140 (city+11970).
    r.scene_name = "tutorial:Tutorial1";
    book::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::SaveLoad,
                    goc::game::ui::BookRight::SaveLoad);
    EXPECT(v.tutorial());
    EXPECT(click_id(v, ps, book::kOptObjectivesId));   // consumed, inert
    EXPECT(!r.st.opt.objectives);
}

// Test SFX 139 opens the looping Sound\Test.wav
// stream (lit while live, the handle +17032 is the switch), a second click
// closes it, and any reset closes it too â€” another panel opened (0x402270
// -> 0x703A20), the view left (0x414BA0's reset) or the book closed. A
// stream that fails to open leaves the button unlit.
GOC_TEST(book_options_test_sfx_loop_sweep12) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    book::SaveLoadPage& v = r.screen->saveload;
    int starts = 0, stops = 0;
    bool can_open = true;
    book::SaveLoadHooks h;
    h.test_start = [&] {
        ++starts;
        return can_open;
    };
    h.test_stop = [&] { ++stops; };
    v.set_hooks(h);
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    r.st.open = true;
    book::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::SaveLoad,
                    goc::game::ui::BookRight::SaveLoad);
    EXPECT(click_id(v, ps, book::kOptVolumeId));
    // First click: the stream opens, the button lights.
    EXPECT(click_id(v, ps, book::kOptTestId));
    EXPECT(starts == 1 && r.st.opt.test);
    v.track(ps, 0.0f, 0.0f, false);   // a live, lit stream keeps playing
    EXPECT_EQ(stops, 0);
    // Second click: closed, unlit.
    EXPECT(click_id(v, ps, book::kOptTestId));
    EXPECT(stops == 1 && !r.st.opt.test);
    // Opening another panel resets the view: the stream closes.
    EXPECT(click_id(v, ps, book::kOptTestId));
    EXPECT(starts == 2 && r.st.opt.test);
    EXPECT(click_id(v, ps, book::kOptCdId));
    EXPECT(!r.st.opt.test);
    v.track(ps, 0.0f, 0.0f, false);
    EXPECT_EQ(stops, 2);
    // Leaving the view (a tab) closes it.
    EXPECT(click_id(v, ps, book::kOptVolumeId));
    EXPECT(click_id(v, ps, book::kOptTestId));
    EXPECT(starts == 3 && r.st.opt.test);
    book::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::Gang,
                    goc::game::ui::BookRight::Map);
    v.track(ps, 0.0f, 0.0f, false);
    EXPECT(stops == 3 && !r.st.opt.test);
    // Closing the book closes it.
    book::set_pages(r.st, r.confirm, goc::game::ui::BookLeft::SaveLoad,
                    goc::game::ui::BookRight::SaveLoad);
    EXPECT(click_id(v, ps, book::kOptVolumeId));
    EXPECT(click_id(v, ps, book::kOptTestId));
    r.st.open = false;
    v.track(ps, 0.0f, 0.0f, false);
    EXPECT(stops == 4 && !r.st.opt.test);
    // A stream that cannot open (no device / SP_SOUND off) stays unlit.
    r.st.open = true;
    can_open = false;
    EXPECT(click_id(v, ps, book::kOptTestId));
    EXPECT(starts == 5 && !r.st.opt.test);
    v.track(ps, 0.0f, 0.0f, false);
    EXPECT_EQ(stops, 4);
    // The shipped sample suits the mono loop voice (PCM
    // 22050 Hz / 16-bit / mono, ~13.1 s).
    if (auto tp = r.vfs.resolve("Sound/Test.wav")) {
        const goc::platform::SoundBuffer tw =
            goc::platform::load_wav_sound(tp->string());
        EXPECT(tw.valid() && tw.channels == 1 && tw.freq == 22050);
        EXPECT(tw.pcm.size() / 2 > 22050u * 13u);
    }
}

// The team rows 121-129 are live: no job card = the hood's sheet with its
// five buttons; a job card up = the preferred person (0x5E5E70 L628, 0x5B6900),
// who takes the booked order. A roster tab reverts it.
GOC_TEST(book_gang_team_rows_click) {
    BookRig r;
    if (!r.assets_ok) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(1024, 768);
    r.st.open = true;
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    if (r.st.roster.size() < 2) goc::game::ui::book::rebuild_roster(r.st, r.world);
    if (r.st.roster.size() < 2) return;
    r.st.roster_sel = 0;
    const std::size_t lead = r.st.roster[0], hood = r.st.roster[1];
    r.world.entities_mutable().all_mutable()[hood].crew_leader_index1 =
        static_cast<std::uint32_t>(lead) + 1;
    const auto find = [&](int id) -> goc::game::ui::Widget* {
        static WidgetList wl;
        wl = WidgetList{};
        r.screen->gang.layout(ps, wl);
        for (auto& w : wl.widgets())
            if (w.id == id) return const_cast<goc::game::ui::Widget*>(&w);
        return nullptr;
    };
    goc::game::ui::Widget* row = find(book::kTeamRowId0);
    EXPECT(row != nullptr);
    if (!row) return;
    EXPECT_EQ(row->rect.x, ps.BX(goc::game::ui::kBTeamRow0));
    EXPECT_EQ(row->rect.y, ps.BY(goc::game::ui::kBTeamRow0));
    EXPECT(find(book::kHoodBtnId0) == nullptr);
    EXPECT(find(book::kSheetBackId) != nullptr);  // 0x58F810 L41-L43, the list shown (rec+62)
    find(book::kTeamRowId0)->on_click();
    EXPECT_EQ(r.st.team_sel, hood);
    for (int i = 0; i < 5; ++i) EXPECT(find(book::kHoodBtnId0 + i) != nullptr);
    // (re-pinned to retail; was "again = back"): with the sheet up
    // the rows take no press - the hit pre-pass 0x58F810 L36-L38 skips them
    // while the row's sheet flag +32 is up, and the no-card row press
    // (0x5E5E70 L628-L640 -> 0x417AF0(1)) only ever sets that flag. The
    // sheet goes back to the list through widget 107 (0x417780(1)).
    EXPECT(find(book::kTeamRowId0) == nullptr);
    goc::game::ui::Widget* back = find(book::kSheetBackId);
    EXPECT(back != nullptr);
    if (!back) return;
    EXPECT_EQ(back->rect.x, ps.BX(goc::game::ui::kBWatermark));
    EXPECT_EQ(back->rect.y, ps.BY(goc::game::ui::kBWatermark));
    back->on_click();
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    EXPECT(find(book::kTeamRowId0) != nullptr);
    EXPECT(find(book::kSheetBackId) != nullptr);  // 0x58F810 L41-L43, the list shown (rec+62)
    r.st.book_open = true;
    r.st.order_pending = static_cast<int>(goc::core::OrderKind::Patrol);
    find(book::kTeamRowId0)->on_click();
    EXPECT_EQ(r.st.order_pref, hood);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    r.st.order_pending = -1;
    r.st.order_pref = SIZE_MAX;
    r.st.book_open = false;
}

// Map page (right 2 / the 2,2 spread): the zoom strip keeps the
// retail ids 779-781 (0x5E52D0) and the filter strip 782-791 at the
// (598, 39/137 + kMapStripY) berths; 779 / 780 pick City Plan / Rooftop, a
// filter slot toggles its mask on the retail layer word and 791 clears it.
// No tile cache yet (map_scale 0) -> no map client.
GOC_TEST(book_map_page_strips) {
    BookRig r;
    if (!r.assets_ok) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    WidgetList wl;
    r.screen->map.layout(ps, wl, -1.0f, -1.0f);
    EXPECT_EQ(wl.size(), static_cast<std::size_t>(13));
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(wl.widgets()[static_cast<std::size_t>(i)].id,
                  book::kMapZoomId0 + i);
        EXPECT(rect_is(wl.widgets()[static_cast<std::size_t>(i)], ps, 598,
                       39 + goc::game::ui::kMapStripY[i], 40, 28));
    }
    // All nine filter slots + the clear (782-791).
    for (int i = 0; i < 9; ++i)
        EXPECT(rect_is(wl.widgets()[static_cast<std::size_t>(3 + i)], ps,
                       598, 137 + goc::game::ui::kMapStripY[i], 40, 28));
    EXPECT_EQ(wl.widgets()[12].id, book::kMapClearId);
    r.st.map_zoom = 1;
    const auto press = [&](int id) {
        WidgetList l2;
        r.screen->map.layout(ps, l2, -1.0f, -1.0f);
        for (const auto& w : l2.widgets())
            if (w.id == id && w.on_click) w.on_click();
    };
    // 779 = City Plan, 780 = Rooftop (tooltip rows 216 / 217).
    press(book::kMapZoomId0);
    EXPECT_EQ(r.st.map_zoom, 1);
    press(book::kMapZoomId0 + 1);
    EXPECT_EQ(r.st.map_zoom, 2);
    press(book::kMapZoomId0 + 1);
    EXPECT_EQ(r.st.map_zoom, 2);
    press(book::kMapZoomId0);
    press(book::kMapZoomId0 + 1);
    EXPECT_EQ(r.st.map_zoom, 2);
    // Filter slot 784 = mask 0x20 on the retail layer word; 791 clears.
    EXPECT_EQ(r.st.map_layers, 0u);
    press(book::kMapFilterId0 + 2);
    EXPECT_EQ(r.st.map_layers, 0x20u);
    press(book::kMapClearId);
    EXPECT_EQ(r.st.map_layers, 0u);
    EXPECT_EQ(r.cues.rows.size(), static_cast<std::size_t>(7));
    EXPECT_EQ(book::book_map_rect(r.st).x, 325);
    r.st.left_mode = goc::game::ui::BookLeft::Map;
    EXPECT_EQ(book::book_map_rect(r.st).w, 553);
}

// Spread chrome: the tab strips keep the retail ids (right 704-707
// ahead of left 700-703, the click chain's order) at the tab_rect berths;
// the tail slot lays the bookmarks 739/740, the planning curl 400 only
// while planning, the 172 curls and one spine tab per roster row; the
// confirm slot's NO tears the dialog down; the help slot's "?" pad toggles
// help mode and an open popup dismisses on any click.
GOC_TEST(book_spread_chrome_slots) {
    BookRig r;
    if (!r.assets_ok) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    namespace ui = goc::game::ui;
    const PageSpace ps = ui::page_space(640, 480);
    WidgetList tabs;
    r.screen->chrome.tabs().layout(ps, tabs);
    EXPECT_EQ(tabs.size(), static_cast<std::size_t>(8));
    for (int k = 0; k < 4; ++k) {
        const auto& wr = tabs.widgets()[static_cast<std::size_t>(k)];
        const auto& wl = tabs.widgets()[static_cast<std::size_t>(4 + k)];
        EXPECT_EQ(wr.id, book::kTabRId0 + k);
        EXPECT_EQ(wl.id, book::kTabLId0 + k);
        const ui::PageRect rr = ui::tab_rect_r(k), rl = ui::tab_rect_l(k);
        EXPECT(rect_is(wr, ps, rr.x, rr.y, rr.w, rr.h));
        EXPECT(rect_is(wl, ps, rl.x, rl.y, rl.w, rl.h));
    }
    // Lawyer tab -> (8,2) with a lawyer; none retained (no world here) ->
    // the 0x414BA0 guard keeps (8,8).
    tabs.widgets()[6].on_click();
    EXPECT(r.st.left_mode == ui::BookLeft::Lawyer);
    EXPECT(r.st.right_mode == ui::BookRight::Court);
    // G9: the roster spine tabs are laid out where they are
    // drawn, the gang page and Resources (retail 0x5E5E70 / 0x5E98F0 are the
    // only handlers with a 709-716 arm). This pin read them on the Lawyer
    // page the tab click above had just opened; it now reads the same three
    // tabs and the same click on the gang page.
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.roster = {1, 2, 3};
    WidgetList tail;
    r.screen->chrome.tail().layout(ps, tail);
    // Three bookmarks 739-741 (Pool / Vehicles / Weapons). The
    // Clipboard's spine plate 230 is the tail's last widget on the left 3 / 7 / 8.
    EXPECT_EQ(tail.size(), static_cast<std::size_t>(3 + 2 + 3 + 1));
    EXPECT_EQ(tail.widgets()[8].id, book::kClipOpenId);
    EXPECT_EQ(tail.widgets()[0].id, book::kBmPoolId);
    EXPECT_EQ(tail.widgets()[1].id, book::kBmVehId);
    EXPECT_EQ(tail.widgets()[2].id, book::kBmWpnId);
    EXPECT_EQ(tail.widgets()[3].id, book::kCurlId);
    EXPECT(rect_is(tail.widgets()[5], ps, 16, 47, 33, 52));
    EXPECT(rect_is(tail.widgets()[7], ps, 16, 47 + 104, 33, 52));
    tail.widgets()[7].on_click();
    EXPECT_EQ(r.st.roster_sel, 2);
    // The curl from a sub-page returns to the gang/map spread.
    tail.widgets()[3].on_click();
    EXPECT(r.st.left_mode == ui::BookLeft::Gang);
    EXPECT(r.st.right_mode == ui::BookRight::Map);
    // Confirm: YES fires the stored commit, NO only tears down.
    int fired = 0;
    r.confirm.active = true;
    r.confirm.on_yes = [&] { ++fired; };
    WidgetList cf;
    r.screen->chrome.confirm().layout(ps, cf);
    EXPECT_EQ(cf.size(), static_cast<std::size_t>(2));
    EXPECT(rect_is(cf.widgets()[0], ps, book::kCfYesX, book::kCfYesY,
                   book::kCfBtnW, book::kCfBtnH));
    cf.widgets()[1].on_click();
    EXPECT(!r.confirm.active);
    EXPECT_EQ(fired, 0);
    r.confirm.active = true;
    r.confirm.on_yes = [&] { ++fired; };
    cf.widgets()[0].on_click();
    EXPECT(!r.confirm.active);
    EXPECT_EQ(fired, 1);
    // Help: the "?" pad toggles, an open popup dismisses first.
    const float hx = static_cast<float>(ps.X(ui::kHelpPadHit.x + 2));
    const float hy = static_cast<float>(ps.Y(ui::kHelpPadHit.y + 2));
    EXPECT(r.screen->chrome.help_live(ps, hx, hy));
    EXPECT(r.screen->chrome.help_click(ps, hx, hy) ==
           book::HelpClick::Toggled);
    EXPECT(r.help_mode);
    r.help_popup = "TOPIC";
    EXPECT(r.screen->chrome.help_click(ps, 1.0f, 1.0f) ==
           book::HelpClick::Done);
    EXPECT(r.help_popup.empty());
}

// Gang page: ONE list in the click chain's order â€” the five card
// buttons, the orders book (category tabs 729-732, verb slots 743+i, the
// job-card chips, the 736/737 tray), then the 119/118 toggles.
// Every widget that takes a click is live to the cursor.
GOC_TEST(book_gang_page_orders_book_list) {
    BookRig r;
    if (!r.assets_ok) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    namespace ui = goc::game::ui;
    const PageSpace ps = ui::page_space(640, 480);
    {
        WidgetList wl;
        r.screen->gang.layout(ps, wl);
        EXPECT_EQ(wl.size(), static_cast<std::size_t>(2));
        EXPECT_EQ(wl.widgets()[0].id, book::kTogOrdersId);
        EXPECT_EQ(wl.widgets()[1].id, book::kTogReportsId);
        // The toggles are live whenever they take the click.
        EXPECT(wl.widgets()[0].live && wl.widgets()[1].live);
    }
    r.st.roster = {1, 2};
    r.st.book_open = true;
    r.st.book_cat = 3;
    r.st.order_pending =
        static_cast<int>(goc::core::OrderKind::SmashUpBusiness);
    WidgetList wl;
    r.screen->gang.layout(ps, wl);
    const int nverbs = ui::kVerbCats[3].count;
    // 107 with the team list shown (0x58F810 L41-L43), +1.
    EXPECT_EQ(wl.size(),
              static_cast<std::size_t>(5 + 4 + nverbs + 4 + 2 + 2 + 1));
    bool has107 = false;
    for (const auto& w : wl.widgets()) has107 |= w.id == book::kSheetBackId;
    EXPECT(has107);
    for (int cb = 0; cb < 5; ++cb) {
        const auto& w = wl.widgets()[static_cast<std::size_t>(cb)];
        EXPECT_EQ(w.id, book::kCardBtnId0 + cb);
        EXPECT(rect_is(w, ps, 54 + 31 * cb, 132, 26, 25));
        // G2: Sack / Kill / Demote are greyed under a job
        // card and read as dead paper to the cursor (0x62A6C0 state 2 ->
        // hit 0 -> 0x5FF080 cursor 9).
        EXPECT_EQ(w.live, cb >= 3);
    }
    EXPECT_EQ(wl.widgets()[5].id, book::kCatTabId0);
    EXPECT_EQ(wl.widgets()[9].id, book::kVerbSlotId0);
    const std::size_t c0 = static_cast<std::size_t>(9 + nverbs);
    EXPECT_EQ(wl.widgets()[c0].id, book::kJcPrioId);
    EXPECT_EQ(wl.widgets()[c0 + 1].id, book::kJcSpecId);   // public/private
    // The job-card chips are live (orders-page widgets).
    for (std::size_t k = 0; k < 4; ++k) EXPECT(wl.widgets()[c0 + k].live);
    EXPECT_EQ(wl.widgets()[c0 + 4].id, book::kTrayIssueId);
    EXPECT_EQ(wl.widgets()[c0 + 5].id, book::kTrayCancelId);
    // Confirm / Cancel are the card's own buttons (0x4735E0 records).
    EXPECT_EQ(wl.widgets()[c0 + 4].rect.x, ps.BX(goc::game::ui::kBJcConfirm));
    EXPECT_EQ(wl.widgets()[c0 + 5].rect.x, ps.BX(goc::game::ui::kBJcCancel));
    EXPECT_EQ(wl.widgets()[c0 + 5].rect.y, ps.BY(goc::game::ui::kBJcCancel));
    EXPECT(wl.widgets()[c0 + 6].live);   // the ORDERS toggle, with a roster
    // The Private chip toggles; the REPORTS toggle leaves orders mode.
    wl.widgets()[c0 + 1].on_click();
    EXPECT(r.st.opt_private);
    wl.widgets()[c0 + 7].on_click();
    EXPECT(!r.st.book_open);
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT_EQ(r.st.report_tab, -1);
}

// The BookScreen is a ui::Screen â€” hit() is the 0x5FF080 cursor
// pick (arrow 8 on a live widget, deny 9 on dead paper, 20 while help is
// armed; a pending confirm leaves only YES / NO live) and click() runs the
// precedence chain, consuming every press while the book is open.
GOC_TEST(book_screen_is_a_screen) {
    BookRig r;
    if (!r.assets_ok) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    namespace ui = goc::game::ui;
    goc::present::Framebuffer fb = page_fb();
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    const PageSpace ps = ui::page_space(640, 480);
    goc::game::ui::Screen& s = *r.screen;
    const ui::PageRect lt = ui::tab_rect_l(2);
    const float tx = static_cast<float>(ps.X(lt.x + 4));
    const float ty = static_cast<float>(ps.Y(lt.y + 4));
    EXPECT_EQ(s.hit(fc, tx, ty), 8);                 // the Lawyer tab
    EXPECT_EQ(s.hit(fc, 300.0f, 470.0f), 9);         // dead paper
    EXPECT(s.click(fc, 300.0f, 470.0f));             // still consumed
    EXPECT(s.click(fc, tx, ty));
    EXPECT(r.st.left_mode == ui::BookLeft::Lawyer);
    r.help_mode = true;
    EXPECT_EQ(s.hit(fc, 300.0f, 470.0f), 20);
    r.help_mode = false;
    r.confirm.active = true;
    EXPECT_EQ(s.hit(fc, tx, ty), 9);
    EXPECT_EQ(s.hit(fc, static_cast<float>(ps.X(book::kCfNoX + 2)),
                    static_cast<float>(ps.Y(book::kCfNoY + 2))),
              8);
}

// (0x703BC0): a one-button factory message box â€” code 0 ("Game
// loaded successfully.") lays ONE button (Buttons.spr fr 10, 55x30) centred
// on the plaque's button row; it alone is live while the box is up, and
// its click closes the box. Code 9000 (the corrupt-save text) uses fr 4.
GOC_TEST(book_load_message_box_ui16) {
    BookRig r;
    if (!r.assets_ok) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    namespace ui = goc::game::ui;
    EXPECT(r.assets.msgbox_buttons.has_value());
    EXPECT_EQ(book::confirm_button_frame(0), 10);
    EXPECT_EQ(book::confirm_button_frame(9000), 4);
    EXPECT_EQ(book::confirm_button_frame(4), -1);
    const PageSpace ps = ui::page_space(640, 480);
    r.confirm.active = true;
    r.confirm.buttons = 0;
    r.confirm.text = "Game loaded successfully.";
    WidgetList cf;
    r.screen->chrome.confirm().layout(ps, cf);
    EXPECT_EQ(cf.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(cf.widgets()[0].id, book::kCfOkId);
    EXPECT(rect_is(cf.widgets()[0], ps, book::kCfPlX + (book::kCfPlW - 55) / 2,
                   book::kCfYesY, 55, 30));
    goc::present::Framebuffer fb = page_fb();
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    r.st.saveload = true;
    goc::game::ui::Screen& s = *r.screen;
    EXPECT_EQ(s.hit(fc, static_cast<float>(ps.X(book::kCfYesX + 2)),
                    static_cast<float>(ps.Y(book::kCfYesY + 2))),
              9);   // the YES berth is dead paper under a one-button box
    s.draw(fc);
    EXPECT(painted(fb, ps.X(book::kCfPlX + 122), ps.Y(book::kCfYesY), 55,
                   30));
    EXPECT(s.click(fc, static_cast<float>(ps.X(book::kCfPlX + 140)),
                   static_cast<float>(ps.Y(book::kCfYesY + 10))));
    EXPECT(!r.confirm.active);
    EXPECT_EQ(r.confirm.buttons, 4);
}

// The card buttons hit-test their DRAWN per-rung berths â€” at the
// 800 rung (1024x768: ox 112, oy 84, s 1.0) button i sits at (62+39i,165)
// of the authored grid, not the 640 rect scaled 1.25 (4-5 px off).
GOC_TEST(book_gang_card_buttons_drawn_berths_fnd16c) {
    BookRig r;
    if (!r.assets_ok) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    const PageSpace hi = goc::game::ui::page_space(1024, 768);
    r.st.roster = {1};
    WidgetList wl;
    r.screen->gang.layout(hi, wl);
    for (int cb = 0; cb < 5; ++cb) {
        const auto& w = wl.widgets()[static_cast<std::size_t>(cb)];
        EXPECT_EQ(w.id, book::kCardBtnId0 + cb);
        const goc::game::ui::B& bb = goc::game::ui::kBCardBtn[cb];
        EXPECT_EQ(w.rect.x, hi.BX(bb));
        EXPECT_EQ(w.rect.y, hi.BY(bb));
        EXPECT_EQ(w.rect.w, hi.W(26));
    }
    // The 640 rung keeps (54+31i, 132).
    const PageSpace lo = goc::game::ui::page_space(640, 480);
    WidgetList w6;
    r.screen->gang.layout(lo, w6);
    EXPECT(rect_is(w6.widgets()[2], lo, 116, 132, 26, 25));
}

// The LEFT accountant page (left 7). Tab 701 opens it
// beside the city map (0x5E5E70 case 701: setMode(7,2)); the Reports strip
// (719-723) lays out only its enabled items (a state-2 item hits 11, no id
// â€” 0x62ACA0); Finances (719, always enabled) is the only route to the
// right-page ledger, and clicking it again deselects + closes (0x5E84B0
// psL223-239 / 0x5207F0 case 0); the Orders toggle swaps the strip to the
// one-item Audit column; the Tax Evasion ring reads newest first.
GOC_TEST(book_accountant_page_sweep1) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    using goc::game::ui::BookLeft;
    using goc::game::ui::BookRight;
    // The ring order (0x51F450): WEEK 1 = ring[slot], wrapping 0 -> 15.
    EXPECT_EQ(book::acct_ring_index(5, 0), 5);
    EXPECT_EQ(book::acct_ring_index(5, 5), 0);
    EXPECT_EQ(book::acct_ring_index(5, 6), 15);
    EXPECT_EQ(book::acct_ring_index(0, 1), 15);
    // The 0x6004C0 pip table.
    EXPECT_EQ(book::kAcctIntPips[0], 1);
    EXPECT_EQ(book::kAcctIntPips[8], 6);
    EXPECT_EQ(book::kAcctIntPips[15], 10);
    // Tab 701 -> (7,2).
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const goc::game::ui::PageRect t1 = goc::game::ui::tab_rect_l(1);
    EXPECT(book::BookScreen::page_click(r.screen->chrome.tabs(), ps,
                                        static_cast<float>(t1.x + 5),
                                        static_cast<float>(t1.y + 5)));
    EXPECT(r.st.left_mode == BookLeft::Accountant &&
           r.st.right_mode == BookRight::Map);
    // The Reports column is the default strip; Finances is enabled.
    const auto rs = r.screen->accountant.report_states();
    EXPECT_EQ(rs[0], 0);
    if (r.screen->accountant.accountant() == SIZE_MAX) {
        EXPECT_EQ(rs[3], 2);   // Tax Evasion needs the accountant
        EXPECT_EQ(r.screen->accountant.audit_order_state(), 2);
    }
    EXPECT_EQ(rs[4], 2);       // acct+0xF4 unset -> Audit results disabled
    WidgetList wl;
    r.screen->accountant.layout(ps, wl);
    bool fin = false, audit_res = false;
    for (const auto& w : wl.widgets()) {
        if (w.id == book::kAcctReportId0)
            fin = rect_is(w, ps, 260, 82, 34, 34);
        if (w.id == book::kAcctReportId0 + 4) audit_res = true;
    }
    EXPECT(fin && !audit_res);
    // Finances -> the ledger on the right, the item lit; again -> closed.
    EXPECT(book::BookScreen::page_click(r.screen->accountant, ps, 270.0f,
                                        90.0f));
    EXPECT(r.st.right_mode == BookRight::Ledger && r.st.acct_fin &&
           r.st.acct_report == 0 && r.st.left_mode == BookLeft::Accountant);
    EXPECT(book::BookScreen::page_click(r.screen->accountant, ps, 270.0f,
                                        90.0f));
    EXPECT(r.st.right_mode == BookRight::Map && !r.st.acct_fin &&
           r.st.acct_report == -1);
    // Orders toggle ('w', (243,44)) -> the Orders column; Reports ('v',
    // (268,44)) returns with the selection cleared.
    EXPECT(book::BookScreen::page_click(r.screen->accountant, ps, 250.0f,
                                        50.0f));
    EXPECT_EQ(r.st.acct_strip, book::BookState::kAcctStripOrders);
    EXPECT(book::BookScreen::page_click(r.screen->accountant, ps, 285.0f,
                                        50.0f));
    EXPECT_EQ(r.st.acct_strip, book::BookState::kAcctStripReports);
    // Leaving the page drops the report state (the 0x5207F0 leave hook).
    r.st.acct_tax = true;
    r.st.acct_report = 3;
    book::set_pages(r.st, r.confirm, BookLeft::Gang, BookRight::Map);
    EXPECT(!r.st.acct_tax && r.st.acct_report == -1);
    // The page paints its header plate + the reports column.
    r.st.left_mode = BookLeft::Accountant;
    goc::present::Framebuffer fb = page_fb();
    const book::BookPaint p{fb, ps, r.assets};
    r.screen->accountant.draw(p, -1.0f, -1.0f);
    EXPECT(painted(fb, 45, 38, 200, 100));    // LL1 fr84 header plate
    EXPECT(painted(fb, 243, 82, 60, 200));    // the AcctLeft reports column
}


// (0x5E5E70 psL104-153): the spine bookmarks open the
// Pool (right 5), Vehicles and Weapons (right 10 + the section latch,
// target the selected lieutenant); a lit clip closes by restoring; on the
// accountant page only 740 acts (0x5E84B0: +15184 = 1, the accountant's
// vehicles) â€” 739 / 741 are inert there. Help 399+i -> rows 398+i.
GOC_TEST(book_spine_bookmarks_sweep4) {
    BookRig r;
    if (!r.assets_ok) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    namespace ui = goc::game::ui;
    const PageSpace ps = ui::page_space(640, 480);
    // A page lays out only the bookmarks its handler has an
    // arm for (the accountant: 740 alone), so the press finds the clip by its
    // id; an absent clip is the inert press this pinned before.
    const auto press = [&](int i) {
        WidgetList tail;
        r.screen->chrome.tail().layout(ps, tail);
        for (const auto& w : tail.widgets())
            if (w.id == book::kBmPoolId + i) {
                w.on_click();
                return;
            }
    };
    press(0);   // Pool
    EXPECT(r.st.right_mode == ui::BookRight::Hoods &&
           r.st.left_mode == ui::BookLeft::Gang);
    press(0);   // lit -> restore the right half
    EXPECT(r.st.right_mode != ui::BookRight::Hoods);
    press(1);   // Vehicles
    EXPECT(r.st.right_mode == ui::BookRight::Resources &&
           r.st.res_section == book::BookState::kResSectionVehicles &&
           r.st.res_target == 0);
    press(2);   // Weapons (switches section)
    EXPECT(r.st.res_section == book::BookState::kResSectionWeapons);
    press(2);   // lit -> setMode(1,1)
    EXPECT(r.st.right_mode != ui::BookRight::Resources &&
           r.st.res_section == book::BookState::kResSectionNone);
    // The accountant page: 739 / 741 inert, 740 targets the accountant.
    book::set_pages(r.st, r.confirm, ui::BookLeft::Accountant,
                    ui::BookRight::Map);
    press(0);
    press(2);
    EXPECT(r.st.right_mode == ui::BookRight::Map);
    press(1);
    EXPECT(r.st.right_mode == ui::BookRight::Resources &&
           r.st.res_section == book::BookState::kResSectionVehicles &&
           r.st.res_target == 1 &&
           // Re-pin: Enter Vehicles 0x5312D0 is setMode(10,10)
           // â€” the accountant arm sets +15184 = 1 first.
           r.st.left_mode == ui::BookLeft::Resources);
    // Help on the Pool clip opens row 398 (the id - 1 rule).
    r.help_mode = true;
    const float bx = static_cast<float>(ps.X(ui::kBmHit[0].x + 4));
    const float by = static_cast<float>(ps.Y(ui::kBmHit[0].y + 4));
    EXPECT(r.screen->chrome.help_click(ps, bx, by) == book::HelpClick::Done);
    if (r.assets.help_topics.size() > 398 &&
        !r.assets.help_topics[398].empty())
        EXPECT(r.help_popup == r.assets.help_topics[398]);
}

// The person face is the Heads.dat portrait,
// composed by 0x53D690 from the PERSON - the kind's outfit class, the +0x24
// parts (Entity::face_bits) and srand(id) - not a name-seeded suit-6 face.
GOC_TEST(book_person_portrait_inputs_0x53D690) {
    using goc::game::ui::book::person_outfit_class;
    EXPECT_EQ(person_outfit_class(0x10, 4), 6);
    EXPECT_EQ(person_outfit_class(0x24, 4), 6);
    EXPECT_EQ(person_outfit_class(0x11, 4), 4);
    EXPECT_EQ(person_outfit_class(0x22, 4), 9);
    EXPECT_EQ(person_outfit_class(0x1E, 4), 3);
    EXPECT_EQ(person_outfit_class(0x1A, 4), 3);
    EXPECT_EQ(person_outfit_class(0x18, 4), 8);
    EXPECT_EQ(person_outfit_class(0x23, 4), 10);
    EXPECT_EQ(person_outfit_class(0x1C, 7), 1);   // odd id
    EXPECT_EQ(person_outfit_class(0x1D, 8), 2);   // even id
    EXPECT_EQ(person_outfit_class(0x1F, 8), 0);
    BookRig r;
    if (!r.assets_ok || !r.assets.heads_cat) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    goc::core::Entity e;
    e.id = 1234;
    e.raw_tag = 0x1E;
    // head 5, hair 2, eyes 3, nose 1, mouth 4.
    e.face_bits = 5u | (2u << 6) | (3u << 8) | (1u << 11) | (4u << 12);
    const auto ap =
        goc::game::ui::book::person_appearance(*r.assets.heads_cat, e);
    EXPECT_EQ(ap.head, 5u);
    EXPECT_EQ(ap.hair, 2u);
    EXPECT_EQ(ap.eyes, 3u);
    EXPECT_EQ(ap.nose, 1u);
    EXPECT_EQ(ap.mouth, 4u);
    EXPECT_EQ(ap.outfit_class, 3);
    EXPECT_EQ(ap.seed, 1234u);
    goc::game::ui::book::BookState st;
    const auto* pt = goc::game::ui::book::person_portrait(st, r.assets, e);
    EXPECT(pt != nullptr && pt->w == 64 && pt->h == 64);
    EXPECT(st.faces.size() == 1 && st.faces[0].first == 1235u);
    // The city+0x16E0 bias adds to the srand seed.
    const auto biased =
        goc::game::ui::book::person_appearance(*r.assets.heads_cat, e, 77u);
    EXPECT_EQ(biased.seed, 1234u + 77u);
    EXPECT_EQ(biased.head, 5u);   // the +0x24 parts do not move
}

// The photo style composes the 8-bit surface over the
// in-game Faces banks and 0x5D0C30 remaps the WHOLE surface through
// byte_7A4D78 - every pixel of a photo is opaque and one of the 22
// warm-grey game.pal shades the table lands on (incl. the index-100 fill
// -> kPhotoRemap[100] = 70).
GOC_TEST(heads_photo_compose_remaps_through_byte_7A4D78) {
    BookRig r;
    if (!r.assets_ok || !r.assets.heads_cat || !r.assets.pal) {
        std::printf("  (skipped: install absent)\n");
        return;
    }
    std::vector<goc::assets::Rgba> shades;
    for (int i = 0; i < 256; ++i) {
        const auto c = (*r.assets.pal)[goc::assets::kPhotoRemap[
            static_cast<std::size_t>(i)]];
        shades.push_back(c);
    }
    goc::core::Entity e;
    e.id = 77;
    e.raw_tag = 0x1E;
    e.face_bits = 3u | (1u << 6) | (2u << 8);
    const auto ap =
        goc::game::ui::book::person_appearance(*r.assets.heads_cat, e);
    const goc::assets::Sprite ph = r.assets.heads_cat->compose(ap, 64, true);
    EXPECT(ph.w == 64 && ph.h == 64);
    int bad = 0, opaque = 0;
    for (const auto& px : ph.pixels) {
        if (px.a == 255) ++opaque;
        bool hit = false;
        for (const auto& s : shades)
            if (s.r == px.r && s.g == px.g && s.b == px.b) hit = true;
        if (!hit) ++bad;
    }
    EXPECT_EQ(opaque, 64 * 64);
    EXPECT_EQ(bad, 0);
    // The corner is the index-100 COLORFILL, remapped.
    const auto f = (*r.assets.pal)[goc::assets::kPhotoRemap[100]];
    EXPECT(ph.pixels[0].r == f.r && ph.pixels[0].g == f.g &&
           ph.pixels[0].b == f.b);
    // The portrait (non-photo) style is untouched: not all-grey.
    const goc::assets::Sprite pt = r.assets.heads_cat->compose(ap, 64, false);
    int off_ramp = 0;
    for (const auto& px : pt.pixels) {
        if (px.a == 0) continue;
        bool hit = false;
        for (const auto& s : shades)
            if (s.r == px.r && s.g == px.g && s.b == px.b) hit = true;
        if (!hit) ++off_ramp;
    }
    EXPECT(off_ramp > 0);
}

// The retail Clipboard. Masks from 0x5BC170, lists on Scene1's
// entities, the row stage (0x5B85F0) and the Lawyer's Bribe pick.
GOC_TEST(clipboard_verb_masks_retail_tables) {
    using goc::game::ui::book::clipboard_verb_mask;
    const auto kidnap = clipboard_verb_mask(17, 0);
    EXPECT_EQ(kidnap[4], 0x38 | 3);      // G3: the other gangs, leaders, specialists
    EXPECT_EQ(kidnap[5], 0xFF);
    EXPECT_EQ(kidnap[1], 0);
    EXPECT_EQ(kidnap[0], 3);
    const auto audit = clipboard_verb_mask(24, 0);
    EXPECT_EQ(audit[0], 4);
    const auto bribe = clipboard_verb_mask(25, 0);
    EXPECT_EQ(bribe[1], 0xFF);
    EXPECT_EQ(bribe[2], 0xFF);
    EXPECT_EQ(bribe[12], 0xFF);
    EXPECT_EQ(bribe[3], 0);
    const auto none = clipboard_verb_mask(0, 0);
    EXPECT_EQ(none[0], 0x1F);
    EXPECT_EQ(none[9], 0xFF);
    EXPECT_EQ(goc::game::ui::book::clipboard_building_bit(6), 1);
    EXPECT_EQ(goc::game::ui::book::clipboard_building_bit(5), 7);
}

GOC_TEST(clipboard_opens_lists_and_closes) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const auto& bx = r.screen->context();
    using namespace goc::game::ui::book;
    // Judges and D.A.s are the census' 12 + 12; rows sort on "surname, first".
    const auto judges = clipboard_people(bx, 3);
    EXPECT_EQ(judges.size(), static_cast<std::size_t>(12));
    EXPECT_EQ(clipboard_people(bx, 5).size(), static_cast<std::size_t>(12));
    EXPECT(judges[0].text <= judges[1].text);
    EXPECT(judges[0].text.find(", ") != std::string::npos);
    // Orphanage and Soup Kitchens are dead in retail (0x502CD0).
    EXPECT(clipboard_people(bx, 20).empty());
    EXPECT(clipboard_people(bx, 21).empty());
    EXPECT_EQ(clipboard_people(bx, 1).size(), static_cast<std::size_t>(1));   // the chief
    clipboard_open(bx);
    EXPECT(r.st.cb.open);
    EXPECT_EQ(r.st.cb.mode, 0);
    EXPECT_EQ(r.st.cb.cat, 0);
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    WidgetList wl;
    clipboard_layout(bx, ps, wl);
    bool has_close = false, has_row = false, has_back = false;
    for (const auto& w : wl.widgets()) {
        has_close = has_close || w.id == kClipCloseId;
        has_row = has_row || w.id == kClipRowId0;
        has_back = has_back || w.id == kClipBackId;
    }
    EXPECT(has_close && has_row && has_back);
    // The buildings tray: one row per type name, sorted, no repeat.
    r.st.cb.mode = 1;
    r.st.cb.cat = -1;
    clipboard_refresh(bx);
    EXPECT_EQ(r.st.cb.mode, 1);
    EXPECT(!r.st.cb.rows.empty());
    for (std::size_t i = 1; i < r.st.cb.rows.size(); ++i)
        EXPECT(r.st.cb.rows[i - 1].text < r.st.cb.rows[i].text);
    clipboard_close(bx);
    EXPECT(!r.st.cb.open);
    EXPECT(r.st.cb.highlight.empty());
}

// Accountant 720 / 721 (0x5E84B0 cases 1, 2): 720 is the Clipboard in
// mode 3, 721 People masked to Police > On Payroll; an empty list shuts it again.
GOC_TEST(clipboard_accountant_reports_open_modes) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const auto& bx = r.screen->context();
    using namespace goc::game::ui::book;
    EXPECT(!clipboard_bribed_any(bx));
    EXPECT(!clipboard_open_bribed(bx));
    EXPECT(!r.st.cb.open);
    EXPECT(!clipboard_open_payroll(bx));
    EXPECT(!r.st.cb.open);
    // A policeman on the human gang's payroll (0x51B320's bit) fills both.
    int h = -1;
    for (std::size_t g = 0; g < r.world.gangs().size(); ++g)
        if (r.world.gangs()[g].human) h = static_cast<int>(g);
    EXPECT(h >= 0);
    if (h < 0) return;
    std::size_t cop = SIZE_MAX;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].raw_tag == 17)
            cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    r.world.entities_mutable().all_mutable()[cop].payroll_flags =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(h));
    EXPECT(clipboard_bribed_any(bx));
    EXPECT(clipboard_payroll_any(bx));
    EXPECT(clipboard_open_bribed(bx));
    EXPECT_EQ(r.st.cb.mode, 3);
    EXPECT_EQ(r.st.cb.rows.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(r.st.cb.rows[0].ent, cop);
    EXPECT(!r.st.cb.rows[0].tick);   // 0x50E000: mode 3 shows +11550, not the tick
    EXPECT(!r.st.cb.rows[0].mark);
    clipboard_close(bx);
    EXPECT(clipboard_open_payroll(bx));
    EXPECT_EQ(r.st.cb.mode, 0);
    EXPECT_EQ(r.st.cb.cat, 1);
    EXPECT_EQ(r.st.cb.sub, 1);
    EXPECT_EQ(r.st.cb.cat_state[0], 2);
    EXPECT_EQ(r.st.cb.tray[1], 2);
    EXPECT_EQ(r.st.cb.rows.size(), static_cast<std::size_t>(1));
    EXPECT(r.st.cb.rows[0].tick);
    // The mask dies with the panel: C then offers everything again.
    clipboard_close(bx);
    clipboard_open(bx);
    EXPECT(r.st.cb.cat_state[0] != 2);
    clipboard_close(bx);
}

// The report buttons. 228 is up for a failed order the book can issue
// and brings its card back; 743-746 follow 0x4AE3A0; 226 / 227 page 743's card.
GOC_TEST(gang_reports_retry_and_prisoner_buttons) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    using namespace goc::game::ui::book;
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const auto has = [&](int id) {
        WidgetList wl;
        r.screen->gang.layout(ps, wl);
        for (const auto& w : wl.widgets())
            if (w.id == id) return true;
        return false;
    };
    const auto press = [&](int id) {
        WidgetList wl;
        r.screen->gang.layout(ps, wl);
        for (const auto& w : wl.widgets())
            if (w.id == id) { w.on_click(); return true; }
        return false;
    };
    int h = -1;
    for (std::size_t g = 0; g < r.world.gangs().size(); ++g)
        if (r.world.gangs()[g].human) h = static_cast<int>(g);
    auto& all = r.world.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == h &&
            (all[i].raw_tag == 28 || all[i].raw_tag == 31))
            r.st.roster.push_back(i);
    EXPECT(h >= 0 && !r.st.roster.empty());
    if (h < 0 || r.st.roster.empty()) return;
    const std::size_t mine = r.st.roster[0];
    r.st.roster_sel = 0;
    r.world.orders().log_order_result(mine, all[mine], goc::core::OrderKind::ExtortBusiness, 40, 41,
                                      goc::core::kResultCompleted);
    r.st.report_tab = 1;
    EXPECT(!has(kRepRetryId));   // 0x4AF490: a completed order does not retry
    r.world.orders().log_order_result(mine, all[mine], goc::core::OrderKind::BombBusiness, 50, 51,
                                      goc::core::kResultFailed);
    r.st.report_idx = 1;
    EXPECT(has(kRepRetryId));
    EXPECT(press(kRepRetryId));
    EXPECT(r.st.book_open);
    EXPECT_EQ(r.st.report_tab, -1);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(goc::core::OrderKind::BombBusiness));
    EXPECT(r.st.target_staged);
    EXPECT_EQ(static_cast<int>(r.st.target_fc), 50);
    // No limit on repeats: 0x4AF560 clears the done bit on its copy, not on the node.
    r.st.book_open = false;
    r.st.report_tab = 1;
    r.st.report_idx = 1;
    EXPECT(has(kRepRetryId));
    // Kinds 7, 18 and 19 with no target need the node's person list (0x4AF490),
    // and the recode's sweep reporters file none.
    r.world.orders().log_order_result(mine, all[mine], goc::core::OrderKind::ExtortBusiness, 60, 61,
                                      goc::core::kResultFailed);
    r.st.report_idx = 2;
    EXPECT(!has(kRepRetryId));
    r.world.orders().log_order_result(mine, all[mine], goc::core::OrderKind::ExtortBusiness, 62, 63,
                                      goc::core::kResultFailed, {1u});
    r.st.report_idx = 3;
    EXPECT(has(kRepRetryId));
    // The order copy keeps its target (0x4AF560 L149-151), and a fallen one greys it (L24-30).
    std::size_t victim = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && victim == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang >= 0 &&
            all[i].gang != h && all[i].raw_tag == 29)
            victim = i;
    EXPECT(victim != SIZE_MAX);
    if (victim != SIZE_MAX) {
        r.world.orders().log_order_result(mine, all[mine], goc::core::OrderKind::KillPerson, 64, 65,
                                          goc::core::kResultFailed, {},
                                          static_cast<std::uint32_t>(victim) + 1);
        r.st.report_idx = 4;
        EXPECT(has(kRepRetryId));
        EXPECT(press(kRepRetryId));
        EXPECT_EQ(r.st.order_pending, static_cast<int>(goc::core::OrderKind::KillPerson));
        EXPECT(r.st.target_staged);
        EXPECT_EQ(r.st.target_victim, victim);
        r.st.book_open = false;
        r.st.report_tab = 1;
        r.st.report_idx = 4;
        all[victim].alive = false;
        EXPECT(!has(kRepRetryId));
        all[victim].alive = true;
    }

    // A prisoner: all four up.
    std::size_t rival = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && rival == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang >= 0 &&
            all[i].gang != h && all[i].raw_tag == 28)
            rival = i;
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(mine) + 1;
    ab.captive_index1 = static_cast<std::uint32_t>(rival) + 1;
    r.world.orders().abductions_mutable().push_back(ab);
    r.st.report_tab = 4;
    r.st.report_idx = 0;
    for (int i = 0; i < 4; ++i) EXPECT(has(kRepStripId0 + i));
    EXPECT(!has(kRepToldNextId));
    // Talked (0x4AE3A0): Assault greys. Interrogate opens the card; it greys in turn.
    {
        auto& rec = r.world.orders().abductions_mutable().back();
        rec.talked = true;
        rec.told_persons = {static_cast<std::uint32_t>(rival) + 1};
        rec.told_cells.emplace_back(std::uint16_t{10}, std::uint16_t{11});
    }
    EXPECT(!has(kRepStripId0 + 1));
    EXPECT(press(kRepStripId0 + 0));
    EXPECT(r.world.orders().abductions().back().read);
    EXPECT(!has(kRepStripId0 + 0));
    EXPECT(has(kRepToldNextId));
    EXPECT(!has(kRepToldPrevId));
    EXPECT(press(kRepToldNextId));
    EXPECT_EQ(r.world.orders().abductions().back().read_cursor, 1);
    EXPECT(has(kRepToldPrevId));
    EXPECT(!has(kRepToldNextId));
    // Kill: applied now, the record stays on the card, every button greys.
    EXPECT(press(kRepStripId0 + 2));
    EXPECT(!all[rival].alive);
    EXPECT_EQ(static_cast<int>(r.world.orders().abductions().back().status), 2);
    for (int i = 0; i < 4; ++i) EXPECT(!has(kRepStripId0 + i));
}

// Deaths shows the walk-out (0x4ADD10), Other Gangs the seen rival
// (0x4ADFD0): both page by colour on the strip.
GOC_TEST(gang_reports_deserters_and_seen_rivals) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    using namespace goc::game::ui::book;
    const auto& bx = r.screen->context();
    int h = -1;
    for (std::size_t g = 0; g < r.world.gangs().size(); ++g)
        if (r.world.gangs()[g].human) h = static_cast<int>(g);
    auto& all = r.world.entities_mutable().all_mutable();
    std::size_t mine = SIZE_MAX, rival = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].raw_tag >= 26 &&
            all[i].raw_tag <= 30) {
            if (all[i].gang == h && mine == SIZE_MAX) mine = i;
            if (all[i].gang >= 0 && all[i].gang != h && rival == SIZE_MAX) rival = i;
        }
    EXPECT(h >= 0 && mine != SIZE_MAX && rival != SIZE_MAX);
    if (h < 0 || mine == SIZE_MAX || rival == SIZE_MAX) return;
    EXPECT(!gang_report_enabled(bx, nullptr, 2));
    EXPECT(!gang_report_enabled(bx, nullptr, 3));
    core_walkout(all[mine], h);
    EXPECT(gang_report_enabled(bx, nullptr, 2));
    r.world.orders().book_seen_rival(1, static_cast<std::uint32_t>(rival) + 1, 3, 4);
    EXPECT(gang_report_enabled(bx, nullptr, 3));
    r.world.orders().clear_seen_rival_log();
    EXPECT(!gang_report_enabled(bx, nullptr, 3));
}

GOC_TEST(diplomacy_opens_with_cards) {
    BookRig r;
    if (!r.assets_ok || !load_scene1(r.world)) {
        std::printf("  (skipped: install or Scene1 absent)\n");
        return;
    }
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    WidgetList tabs;
    r.screen->chrome.tabs().layout(ps, tabs);
    // Tab 703 is (14,14), 0x5E52D0 case 3.
    for (const auto& w : tabs.widgets())
        if (w.id == goc::game::ui::book::kTabLId0 + 3) w.on_click();
    EXPECT(r.st.left_mode == goc::game::ui::BookLeft::Diplomacy);
    EXPECT(r.st.right_mode == goc::game::ui::BookRight::Diplomacy);
    r.st.dip_gang = goc::game::human_gang_idx(r.world);
    const auto rows = r.screen->diplomacy.card_rows();
    EXPECT(!rows.empty());
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        EXPECT(all[rows[i]].raw_tag != 31);   // the boss object is never a card
    }
}

GOC_TEST(world_ledger_risk_bands) {
    goc::core::World w;
    EXPECT_EQ(w.gang_risk_level(0), 0);
    EXPECT_EQ(w.gang_risky_money(0), 0);
}
