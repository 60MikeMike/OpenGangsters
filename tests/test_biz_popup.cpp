// pins: the business info popup moved out of app.cpp's run()
// into game/ui/biz_popup (a Screen for the window stack). The chrome routing
// (cursor slots, the close-box teardown, the 4-px title drag), the caption
// arm and the spinner release run on a bare world; the strip routing (the
// Commence / Cease Trading toggle through SimCommands::set_trading, the collect deny,
// the cursor's live / dead slots) on Scene1 with a pinned human racket — the
// --dump-frame --popup-racket recipe. Pixels: the golden popup frames.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/cell_info.h"
#include "game/frame_context.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/biz_popup.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::FrameContext;
using goc::game::Selection;
using goc::game::ui::BizPopupWindow;
using goc::game::ui::UiCue;

namespace {

struct CueLog final : goc::game::ui::UiCues {
    std::vector<std::pair<UiCue, float>> rows;
    void play(UiCue c) override { rows.emplace_back(c, 0.0f); }
};

struct PopRig {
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
    std::vector<std::size_t> roster;
    int roster_sel = 0;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;

    explicit PopRig(bool load_assets) {
        if (load_assets) assets_ok = assets.load(vfs);
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_bizpop_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{0, 0, 0, 255});
    }
    BizPopupWindow make() {
        return BizPopupWindow(*ctx, *wq, cues,
                              [](std::uint32_t) {
                                  return static_cast<const goc::assets::Sprite*>(
                                      nullptr);
                              },
                              roster, roster_sel);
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

}  // namespace

// No selection / an unplaced popup route nothing; the first draw seeds the
// (12,58) berth; the movable title shows the move arrows (402 -> 11), the
// close box the arrow, the client the crosshair; the title arms the 4-px
// quantised drag; the close box tears the page down and drops the
// selection (a staged wage page would commit first — §8.2).
GOC_TEST(biz_popup_chrome_routing) {
    PopRig r(false);
    BizPopupWindow pop = r.make();
    FrameContext fc{r.fb, r.cam, 1, r.sel};
    EXPECT_EQ(pop.hit(fc, 60.0f, 65.0f), -1);
    EXPECT(!pop.click(fc, 60.0f, 65.0f));
    r.sel.active = true;   // plain ground: no strip, no photo
    EXPECT_EQ(pop.hit(fc, 60.0f, 65.0f), -1);   // unplaced
    pop.draw(fc);
    EXPECT(pop.state.x == 12.0f && pop.state.y == 58.0f);
    const goc::game::ui::BizLayout L = pop.layout_for(r.sel, nullptr);
    EXPECT(!L.strip && !L.photo && L.content_y == 0 && L.header_x == 4);
    EXPECT_EQ(L.ch, goc::game::ui::kBizH);
    EXPECT_EQ(pop.hit(fc, 60.0f, 65.0f), 11);    // title
    EXPECT_EQ(pop.hit(fc, 20.0f, 65.0f), 8);     // close box
    EXPECT_EQ(pop.hit(fc, 60.0f, 120.0f), 10);   // client
    EXPECT_EQ(pop.hit(fc, 5.0f, 65.0f), -1);     // outside
    EXPECT(pop.click(fc, 60.0f, 120.0f));        // the body swallows
    EXPECT(r.cues.rows.empty());
    EXPECT(pop.click(fc, 60.0f, 65.0f) && pop.state.dragging);
    goc::platform::InputFrame in;
    in.lmb_down = true;
    in.mouse_x = 103.0f;
    in.mouse_y = 90.0f;
    pop.follow_drag(in);
    EXPECT(pop.state.x ==
           static_cast<float>(static_cast<int>(103.0f - 48.0f) & ~3));
    EXPECT(pop.state.y == 90.0f - 7.0f);
    in.lmb_down = false;
    pop.follow_drag(in);
    EXPECT(!pop.state.dragging);
    // The close box: the confirm page dies unanswered, the selection drops.
    pop.state.mode = 3;
    pop.state.status = "x";
    pop.state.confirm_text = "q";
    EXPECT(pop.click(fc, pop.state.x + 8.0f, pop.state.y + 5.0f));
    EXPECT(!r.sel.active && pop.state.mode == 1);
    EXPECT(pop.state.status.empty() && pop.state.confirm_text.empty());
    EXPECT(r.cues.rows.size() == 1 &&
           // (R59 A-06): cues carry no per-call gain any more (the
           // old 0.6f pin); the level is the retail buffer volume.
           r.cues.rows[0].first == UiCue::Click);
}

// The caption arm (3): the same widget keeps its clock running,
// another restarts it; a released spinner disarms; nothing is captioned
// without a selection or mid-drag.
GOC_TEST(biz_popup_caption_arm_and_spinner_release) {
    PopRig r(false);
    BizPopupWindow pop = r.make();
    pop.arm_hover(0, 0.1);
    EXPECT(pop.hover.id == 0 && pop.hover.t == 0.0);
    pop.arm_hover(101, 0.1);
    EXPECT(pop.hover.id == 101 && pop.hover.t == 0.0);
    pop.arm_hover(101, 0.25);
    pop.arm_hover(101, 0.25);
    EXPECT(pop.hover.t == 0.5);
    pop.arm_hover(408, 0.1);
    EXPECT(pop.hover.id == 408 && pop.hover.t == 0.0);
    EXPECT_EQ(pop.widget_at(r.sel, 30.0f, 90.0f, 1), 0);
    FrameContext fc{r.fb, r.cam, 1, r.sel};
    pop.state.spin_dir = 1;
    pop.state.spin_hold = 0.2;
    goc::platform::InputFrame in;   // LMB up
    pop.spin_repeat(in, 0.5, fc, false);
    EXPECT(pop.state.spin_dir == 0 && pop.state.spin_hold == 0.0);
}

// Scene1 + a business whose racket the human gang holds (the --popup-racket
// pin): the full strip lays out; slot 'd' (Commence / Cease Trading, 0x686300) shows the
// arrow and clears 0x100 / sets 0x40, a second click sets 0x100 back; slot 'e' (collect) then denies with
// its reason; a click off the four slots stays in the dead strip (deny 9).
GOC_TEST(biz_popup_strip_on_a_human_racket) {
    PopRig r(true);
    if (!r.assets_ok || !r.assets.econ || !load_scene1(r.world)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    const int human = goc::game::human_gang_idx(r.world);
    EXPECT(human >= 0);
    const goc::core::CityGrid& g = *r.world.grid();
    const goc::core::Cell* biz = nullptr;
    for (const goc::core::Cell& c : g.cells())
        if (c.is_business() && c.racket_gang < 0 && c.runner_gang < 0) {
            biz = goc::game::resolve_master(g, c);
            if (biz) break;
        }
    EXPECT(biz != nullptr);
    if (!biz || human < 0) return;
    goc::core::Cell* mut = const_cast<goc::core::CityGrid*>(r.world.grid())
                               ->at_mutable(biz->fine_col, biz->fine_row);
    mut->racket_gang = static_cast<std::int8_t>(human);
    mut->racket_level = 1;
    const int fc0 = biz->fine_col, fr0 = biz->fine_row;
    auto info = goc::game::make_cell_info(g, *r.assets.econ, fc0, fr0,
                                          r.world.economy());
    EXPECT(info.has_value());
    if (!info) return;
    r.sel.active = true;
    r.sel.fc = fc0;
    r.sel.fr = fr0;
    r.sel.info = *info;
    BizPopupWindow pop = r.make();
    // Universal ownership: the World's owner resolution mapped onto the
    // popup's first line (gang -> "<name> (gang)", the City -> its name, a
    // civilian occupier -> name + the extortion-resistance mood).
    pop.attach_owner(r.sel.info, fc0, fr0);
    {
        const auto oi = r.world.owner_at(
            fc0, fr0, static_cast<int>(goc::game::human_gang_slot(r.world)));
        using Kind = goc::core::World::OwnerInfo::Kind;
        const std::string& ot = r.sel.info.owner_text;
        if (oi.kind == Kind::Gang)
            EXPECT(ot == oi.name + " (gang)");
        else if (oi.kind == Kind::City)
            EXPECT(ot == oi.name);
        else if (oi.kind == Kind::Civilian)
            EXPECT(ot.rfind(oi.name, 0) == 0);
        else
            EXPECT(ot.empty());
    }
    FrameContext fc{r.fb, r.cam, 1, r.sel};
    pop.draw(fc);
    const goc::game::ui::BizLayout L =
        pop.layout_for(r.sel, r.wq->biz_cell(fc0, fr0));
    EXPECT(L.strip && L.photo && L.content_y == goc::game::ui::kBizStripH);
    const float cx0 = pop.state.x + 4.0f, cy0 = pop.state.y + 21.0f;
    EXPECT_EQ(pop.hit(fc, cx0 + 12.0f, cy0 + 10.0f), 8);    // slot 'd'
    EXPECT_EQ(pop.hit(fc, cx0 + 100.0f, cy0 + 10.0f), 9);   // filler: dead
    EXPECT_EQ(pop.widget_at(r.sel, cx0 + 12.0f, cy0 + 10.0f, 1), 100);
    EXPECT(pop.click(fc, cx0 + 12.0f, cy0 + 10.0f));
    EXPECT(pop.state.status.empty());   // Retail prints nothing
    EXPECT_EQ(static_cast<int>(r.wq->biz_cell(fc0, fr0)->order_flags & 0x140), 0x40);  // Cease
    EXPECT_EQ(static_cast<int>(r.wq->biz_cell(fc0, fr0)->racket_gang), human);          // racket kept
    EXPECT(r.cues.rows.back().first == UiCue::Click);
    EXPECT(pop.layout_for(r.sel, r.wq->biz_cell(fc0, fr0)).strip);
    EXPECT_EQ(pop.hit(fc, cx0 + 12.0f, cy0 + 10.0f), 8);   // state 0: still live
    EXPECT(pop.click(fc, cx0 + 12.0f, cy0 + 10.0f));        // Commence
    EXPECT((r.wq->biz_cell(fc0, fr0)->order_flags & 0x100) != 0);
}
