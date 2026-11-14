// / (the 2026-11-11 sweep): the rig the
// lane's pins share. One management book over a world: the shell's services
// as the page modules see them (the BookRig of tests/test_book_pages.cpp), with
// the scene built through the Session so the map page has its view.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/book_screen.h"
#include "game/ui/drag_payload.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace rev3 {

namespace book = goc::game::ui::book;
using goc::game::ui::PageSpace;
using goc::game::ui::UiCue;
using goc::game::ui::Widget;
using goc::game::ui::WidgetList;

struct CueLog final : goc::game::ui::UiCues {
    std::vector<UiCue> rows;
    void play(UiCue c) override { rows.push_back(c); }
};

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
    std::unique_ptr<goc::game::Session> session;
    bool help_mode = false;
    std::string help_popup;
    goc::game::ui::BizHover spine_hover;
    goc::game::ui::DragPayload drag;
    std::unique_ptr<book::BookScreen> screen;

    explicit BookRig(const char* tag) {
        assets_ok = assets.load(vfs);
        cfg.game_root = GOC_GAME_ROOT;
        const std::filesystem::path ini = std::filesystem::path(
            goctest::temp_fixture_dir(std::string("goc_rev3_") + tag).string() +
            ".ini");
        std::error_code ec;
        std::filesystem::remove(ini, ec);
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

    // Scene1 through the session (tables injected, the iso view built), the
    // book open on the gang / map spread with its roster rows.
    bool load() {
        if (!assets_ok || !session->load_scene("Scene1")) return false;
        st.open = true;
        book::rebuild_roster(st, world);
        return true;
    }
    const book::BookContext& bx() const { return screen->context(); }
    int human() const { return goc::game::human_gang_idx(world); }
    goc::core::Entity& ent(std::size_t i) {
        return world.entities_mutable().all_mutable()[i];
    }
    // The first roster row carrying `tag` (SIZE_MAX none).
    std::size_t roster_row_with_tag(int tag) const {
        const auto& all = world.entities().all();
        for (std::size_t i = 0; i < st.roster.size(); ++i)
            if (all[st.roster[i]].raw_tag == tag) return i;
        return SIZE_MAX;
    }
};

// Widget `id` of a laid-out list (nullptr = not laid out).
inline const Widget* find_widget(const WidgetList& wl, int id) {
    for (const Widget& w : wl.widgets())
        if (w.id == id) return &w;
    return nullptr;
}
// Lay the page out and run widget `id`'s action, as the click chain would
// (false = not laid out).
template <typename Page>
bool press(const Page& page, const PageSpace& ps, int id) {
    WidgetList wl;
    book::BookScreen::page_layout(page, ps, wl, -1.0f, -1.0f);
    const Widget* w = find_widget(wl, id);
    if (!w) return false;
    if (w->on_click) w->on_click();
    return true;
}

}  // namespace rev3
