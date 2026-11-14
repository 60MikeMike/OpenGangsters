// (game half) / pins (and
// the Load-row item of): the game shell's findings. The frame
// driver itself (app.cpp's run()) has no test seam, so each finding is pinned
// on the unit the fix lives in: the jukebox, the sound observer, the session
// reset of the book state, the input eats, the catalog sort, the menu rows.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_dumps.h"
#include "game/display_modes.h"
#include "game/frame_context.h"
#include "game/hof.h"
#include "game/input_router.h"
#include "game/menu_catalog.h"
#include "game/menu_flow.h"
#include "game/music_director.h"
#include "game/page_transitions.h"
#include "game/sound_events.h"
#include "game/soundtrack.h"
#include "game/ui/menu_screen.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using rev3::BookRig;

namespace {

constexpr const char* kSkipShell = "  (no install - skip)\n";

// A second, independent Scene1 world (the "other session").
std::unique_ptr<goc::core::World> scene1_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

}  // namespace

// The Load-row item: a second press on the selected Load Game row activates
// it only when the page's Load Game button would - the button greys for an
// original slot whose container does not read (robustness obs-1), and the
// row's double-pick went round that test.
namespace {
struct MenuRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    rev3::CueLog cues;
    goc::game::MenuCatalog catalog{vfs, "Scene1"};
    goc::game::PageTransitions transitions;
    goc::game::DisplayModes display;
    goc::platform::AudioSystem audio;
    std::vector<goc::game::HofRecord> hof;
    int hof_highlight = -1;
    bool session_live = false;
    std::unique_ptr<ui::MenuScreen> menu;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    std::vector<std::string> picks;

    MenuRig() {
        const fs::path ini =
            fs::path(goctest::temp_fixture_dir("goc_rev3_menu").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(
            goc::game::AppContext{cfg, vfs, assets, *settings, world, world, cmd});
        menu = std::make_unique<ui::MenuScreen>(*ctx, catalog, transitions, display, audio,
                                                cues, hof, hof_highlight, session_live);
        menu->hooks.start = [this](const std::string& p) { picks.push_back(p); };
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    }
    void step(const goc::platform::InputFrame& in) {
        goc::game::FrameContext fc{fb, cam, 2, sel};
        transitions.tick(1.0 / 60.0);
        if (transitions.at_black()) {
            if (std::function<void()> swap = transitions.take_pending()) swap();
            transitions.begin_in(5, 0);
        }
        goc::platform::InputFrame f = in;
        transitions.filter_input(f);
        menu->tick(1.0 / 60.0);
        menu->layout(fc);
        menu->update(fc, f);
    }
    void settle() {
        for (int i = 0; i < 300 && transitions.active(); ++i) step({});
        step({});
    }
    // A press on list row `row` (false = the row is not laid out).
    bool click_row(int row) {
        step({});
        for (const ui::MenuWidget& w : menu->items())
            if (w.id == ui::menu_id::kIdListBase + row) {
                goc::platform::InputFrame in;
                in.clicked = true;
                in.click_x = in.mouse_x = static_cast<float>(w.rect.x + w.rect.w / 2);
                in.click_y = in.mouse_y = static_cast<float>(w.rect.y + w.rect.h / 2);
                step(in);
                return true;
            }
        return false;
    }
};
}  // namespace

GOC_TEST(rev3_load_row_second_press_respects_the_load_gate) {
    MenuRig r;
    r.menu->state.page = goc::game::MenuPage::LoadGame;
    const std::string bad = "save:rev3_no_such_slot.01";      // the peek fails
    const std::string good = "gocsave:rev3_listed.gocsave";   // a listed native row
    r.catalog.load_entries = {bad, good};
    r.catalog.gocsave_invalid.clear();
    EXPECT(!r.catalog.retail_peek(bad).ok);
    // First press selects; the Load Game button is grey for it.
    EXPECT(r.click_row(0));
    EXPECT_EQ(r.menu->state.sel, 0);
    r.step({});
    bool primary_on = true;
    for (const ui::MenuWidget& w : r.menu->items())
        if (w.id == ui::menu_id::kIdPagePrimary) primary_on = w.enabled;
    EXPECT(!primary_on);
    // The second press does what the button does: nothing.
    EXPECT(r.click_row(0));
    r.settle();
    EXPECT(r.picks.empty());
    EXPECT(!r.transitions.active());
    EXPECT(r.menu->state.page == goc::game::MenuPage::LoadGame);
    // A row the button would load still activates on its second press.
    EXPECT(r.click_row(1));
    EXPECT_EQ(r.menu->state.sel, 1);
    EXPECT(r.click_row(1));
    r.settle();
    EXPECT_EQ(r.picks.size(), static_cast<std::size_t>(1));
    EXPECT(!r.picks.empty() && r.picks.back() == good);
}

// F1: the jukebox can pick a track the disc has no audio for, and the
// soundtrack indexed its seven-track bank with `id - 2` unchecked. The path:
// settings InterfaceAmbient=1 / GameAmbient=0, Game Options > CD player, any
// click (the apply), close the book. Retail's panel open (0x704A50) does not
// seed the panel's track (+17020), its tail (0x5EC440 L334-344) leaves it
// alone in that ambient pair, and the apply (0x704BA0) copies it to CD+8
// unconditionally - so the street's next pick is 1, the data track. Retail's
// MCI play fails quietly; the recode read tracks[size_t(-1)]. The jukebox
// stays retail's; the soundtrack has no slot for an id outside 2..8.
GOC_TEST(rev3_f1_soundtrack_has_no_slot_for_a_track_off_the_disc) {
    using goc::game::Soundtrack;
    goc::game::MusicDirector j;
    j.interface_ambient = true;
    goc::game::CdPanel ui;
    goc::game::cd_panel_open(j, ui);
    goc::game::cd_panel_frame(j, ui);
    EXPECT_EQ(ui.track, 0);
    ui.cont = 1;   // "Continuous Play"
    goc::game::CdKeys k;
    goc::game::cd_panel_apply(j, ui, &k);
    EXPECT_EQ(j.current(), 0);
    const int id = j.next_track(false);   // the book closes: the street's pick
    EXPECT_EQ(id, 1);
    EXPECT_EQ(Soundtrack::bank_slot(id), -1);
    EXPECT_EQ(j.next_track(false), 2);    // the pick after it is on the disc
    // The seven audio tracks and nothing else.
    for (int t = 2; t <= 8; ++t) EXPECT_EQ(Soundtrack::bank_slot(t), t - 2);
    for (const int t : {-3, -1, 0, 1, 9, 100}) EXPECT_EQ(Soundtrack::bank_slot(t), -1);
    // Repeat Play on that panel track: RepeatTrack 0 (0x704BA0's `+0xC = +8`).
    goc::game::MusicDirector rep;
    goc::game::CdPanel ui2;
    goc::game::cd_panel_open(rep, ui2);
    ui2.repeat = 1;
    ui2.cont = 0;
    ui2.track = 0;
    goc::game::cd_panel_apply(rep, ui2, &k);
    EXPECT_EQ(Soundtrack::bank_slot(rep.next_track(false)), -1);
}

#include "game/ui/book/saveload_page.h"

// F2: the Save plate's hook made saves\ with the throwing
// std::filesystem::create_directories; nothing in run() or main() catches,
// so a working directory where it cannot be made ended the process. The
// directory is now made without throwing and a failure is a failed save.
GOC_TEST(rev3_f2_save_slot_dir_never_throws) {
    const fs::path root = goctest::temp_fixture_dir("goc_rev3_f2");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    // A FILE where the directory's parent should be.
    const fs::path blocker = root / "blocker";
    {
        std::ofstream f(blocker, std::ios::binary);
        f << "x";
    }
    const fs::path blocked = blocker / "saves";
    // (Control: the call the hook used to make throws in this state.)
    bool std_threw = false;
    try {
        fs::create_directories(blocked);
    } catch (const fs::filesystem_error&) {
        std_threw = true;
    }
    EXPECT(std_threw);
    bool threw = false, ok = true;
    try {
        ok = book::ensure_slot_dir((blocked / "slot1_Scene1.gocsave").string());
    } catch (const std::exception&) {
        threw = true;
    }
    EXPECT(!threw);
    EXPECT(!ok);
    // A FILE named like the directory itself.
    EXPECT(!book::ensure_slot_dir((blocker / "slot1_Scene1.gocsave").string()));
    // The ordinary case: made on first use, there on the second.
    const fs::path good = root / "saves";
    EXPECT(book::ensure_slot_dir((good / "slot1_Scene1.gocsave").string()));
    EXPECT(fs::is_directory(good, ec));
    EXPECT(book::ensure_slot_dir((good / "slot2_Scene1.gocsave").string()));
    // A bare file name saves into the working directory.
    EXPECT(book::ensure_slot_dir("slot.gocsave"));
    fs::remove_all(root, ec);
}

// F5: a session build restarts the sound observer. Its per-entity snapshots
// are keyed by store index, and a scene swap was only noticed through a
// changed cell count - every generated city is 40x32 and a reload of the
// same scene keeps its size - so the new session's first frame was diffed
// against the old one: each index alive there and dead here played the
// gunshot, the scream and the death voice. After the reset the first frame
// primes (adopts the world, voices nothing), and the old session's pending
// card-kill marks are gone.
GOC_TEST(rev1_f5_sound_observer_restarts_with_the_session) {
    using namespace goc::game;
    auto a = scene1_world();
    auto b = scene1_world();
    if (!a || !b) {
        std::printf(kSkipShell);
        return;
    }
    // Two people of the new session under the camera: `gone` is already dead
    // there (alive in the old one), `next` dies later.
    auto& ball = b->entities_mutable().all_mutable();
    std::size_t gone = SIZE_MAX, next = SIZE_MAX;
    for (std::size_t i = 0; i < ball.size(); ++i) {
        if (ball[i].kind != goc::core::EntityKind::Person || !ball[i].alive ||
            !ball[i].on_map())
            continue;
        if (gone == SIZE_MAX) {
            gone = i;
        } else {
            next = i;
            break;
        }
    }
    EXPECT(gone != SIZE_MAX && next != SIZE_MAX);
    if (gone == SIZE_MAX || next == SIZE_MAX) return;
    ball[next].fine_col = ball[gone].fine_col;
    ball[next].fine_row = static_cast<std::uint16_t>(ball[gone].fine_row + 1);
    SoundListener lis;
    {
        int ex = 0, ey = 0;
        SoundEventService::entity_iso_pos(ball[gone], ex, ey);
        lis.x = static_cast<float>(ex);
        lis.y = static_cast<float>(ey);
    }
    ball[gone].alive = false;
    int shots = 0, screams = 0, voices = 0;
    const auto pump = [&](SoundEventService& svc, goc::core::World& w, int frames) {
        shots = screams = voices = 0;
        for (int t = 0; t < frames; ++t)
            for (const AudioEvent& ev : svc.update(w, lis, 0.25)) {
                if (ev.type == AudioEvent::Type::Voice) ++voices;
                if (ev.type != AudioEvent::Type::Clip) continue;
                if (std::strcmp(ev.what, "death gunshot") == 0) ++shots;
                if (std::strcmp(ev.what, "death scream") == 0) ++screams;
            }
        return shots + screams + voices;
    };
    SoundEventService svc;
    svc.set_pan_curve(PanCurve::synthetic());
    EXPECT_EQ(pump(svc, *a, 2), 0);   // the old session: prime, a quiet frame
    // A card-kill mark left pending in the old session.
    svc.note_card_kill(static_cast<std::uint32_t>(next) + 1);
    svc.reset();                      // the session build
    EXPECT_EQ(pump(svc, *b, 3), 0);   // the new session's first frames
    EXPECT_EQ(svc.queued_speech(), static_cast<std::size_t>(0));
    // The observer is live on the new session, and the stale mark did not
    // carry: this death has its gunshot and scream (a marked one is
    // voice-only).
    ball[next].alive = false;
    EXPECT(pump(svc, *b, 3) > 0);
    EXPECT(shots > 0 && screams > 0 && voices > 0);
}

#include "game/ui/book/book_faces.h"

// F6 + G11 (with G3 / G4 / G7's stale indices): the session reset of the
// book state. A session build replaces the entity store; everything in the
// book that named an entity of the old one - by index, by id (the portrait
// cache) or by map cell - is dropped, and the portrait seed bias is read
// from the world as it is now, not captured once at boot.
GOC_TEST(rev1_f6_g11_session_reset_drops_the_old_store) {
    BookRig r("f6");
    if (!r.load()) {
        std::printf(kSkipShell);
        return;
    }
    book::BookState& st = r.st;
    const auto& all = r.world.entities().all();
    EXPECT(st.roster.size() >= 3);
    if (st.roster.size() < 3 || !r.assets.heads_cat) return;
    // The cache hands a face back by entity id: the same id with another
    // face (another session's person) gets the OLD face until the reset.
    const goc::core::Entity e = all[st.roster[1]];
    const goc::assets::Sprite* first = book::person_portrait(st, r.assets, e, 0);
    EXPECT(first != nullptr);
    if (!first) return;
    const goc::assets::Sprite kept = *first;
    goc::core::Entity other = e;
    const std::uint32_t head0 = book::person_appearance(*r.assets.heads_cat, e, 0).head;
    for (std::uint32_t h = 1; h < 0x3F; ++h) {
        other.face_bits = h;
        if (book::person_appearance(*r.assets.heads_cat, other, 0).head != head0) break;
    }
    EXPECT(book::person_appearance(*r.assets.heads_cat, other, 0).head != head0);
    EXPECT(book::person_portrait(st, r.assets, other, 0) == first);   // the stale hit

    // Every per-store field, staged.
    st.cb.open = true;
    st.cb.rows.push_back({});
    st.roster_sel = 2;
    st.team_sel = 5;
    st.order_pending = static_cast<int>(goc::core::OrderKind::GoTo);
    st.target_staged = true;
    st.order_pref = 6;
    st.target_victim = 7;
    st.area_sel.assign(16, 1);
    st.area_sel_kind = st.order_pending;
    st.area_band = true;
    st.area_click_pending = true;
    st.law_pick = 2;
    st.law_pick_ent = 8;
    st.dip_row = 9;
    st.dip_card = 1;
    st.acct_audit_l = 10;
    st.hood_sel = 3;
    st.pers_sel = 4;
    st.hp_clip = true;
    st.map_dirty = false;
    const ui::BookLeft left = st.left_mode;
    const int zoom = st.map_zoom;
    const int sfx = st.opt.sfx_vol;

    book::reset_session(st);
    EXPECT(st.faces.empty());
    EXPECT(!st.cb.open && st.cb.rows.empty());
    EXPECT(st.roster.empty());
    EXPECT_EQ(st.roster_sel, 0);
    EXPECT_EQ(st.team_sel, SIZE_MAX);
    EXPECT_EQ(st.order_pending, -1);
    EXPECT(!st.target_staged);
    EXPECT_EQ(st.order_pref, SIZE_MAX);
    EXPECT_EQ(st.target_victim, SIZE_MAX);
    EXPECT(st.area_sel.empty() && st.area_sel_kind == -1);
    EXPECT(!st.area_band && !st.area_click_pending);
    EXPECT(st.law_pick == -1 && st.law_pick_ent == SIZE_MAX);
    EXPECT(st.dip_row == SIZE_MAX && st.dip_card == -1);
    EXPECT_EQ(st.acct_audit_l, SIZE_MAX);
    EXPECT(st.hood_sel == -1 && st.pers_sel == -1 && !st.hp_clip);
    EXPECT(st.map_dirty);
    // The pages, the map view and the options are the player's, not the store's.
    EXPECT(st.left_mode == left && st.map_zoom == zoom && st.opt.sfx_vol == sfx);
    // The roster the shell rebuilds next starts on its first row.
    book::rebuild_roster(st, r.world);
    EXPECT(!st.roster.empty());
    EXPECT_EQ(st.roster_sel, 0);
    // The face is composed afresh for the new person.
    const goc::assets::Sprite* fresh = book::person_portrait(st, r.assets, other, 0);
    EXPECT(fresh != nullptr);
    const auto same_pixels = [](const goc::assets::Sprite& x, const goc::assets::Sprite& y) {
        return x.w == y.w && x.h == y.h && x.pixels.size() == y.pixels.size() &&
               std::memcmp(x.pixels.data(), y.pixels.data(),
                           x.pixels.size() * sizeof(goc::assets::Rgba)) == 0;
    };
    EXPECT(fresh && !same_pixels(*fresh, kept));
    // The seed bias is the live world's (0 without a grid).
    EXPECT(r.world.grid() != nullptr);
    EXPECT_EQ(book::face_seed_bias(r.world), r.world.grid()->appearance_seed());
    goc::core::World none;
    EXPECT_EQ(book::face_seed_bias(none), 0u);
}

// F7: the restart target of a session resumed from a save is the underlying
// city (W19-5: retail restarts the level, never the snapshot). The cold menu
// Continue never set it, so the outcome screen's "R - PLAY THIS CITY AGAIN"
// and the Game Options "Restart this City" did nothing after it; it now takes
// this rule (the one Session::start_pick applies to a menu load).
GOC_TEST(rev3_f7_restart_pick_for_a_resumed_scene) {
    using goc::game::restart_pick_for_scene;
    EXPECT(restart_pick_for_scene("New City #12345") == "new:12345");
    EXPECT(restart_pick_for_scene("Scene4") == "Scene4");
    EXPECT(restart_pick_for_scene("save:Mob.01") == "save:Mob.01");
    EXPECT(restart_pick_for_scene("tutorial:Tutorial1") == "tutorial:Tutorial1");
    EXPECT(!restart_pick_for_scene("New City #7").empty());
    EXPECT(restart_pick_for_scene("").empty());
}

#include "game/session_tick.h"
#include "game/sound_director.h"
#include "game/ui/msg_reader.h"
#include "game/ui/street_overlays.h"

// F8: a finished game does not run. The outcome block pauses the scheduler
// at the end of each street frame, but P, the strip's Pause, the clock and
// the menu's Continue un-pause it, and the frame's sim step then ran before
// the next re-pause. The step is skipped once the outcome has latched
// (retail ends the session there, 0x72C570).
GOC_TEST(rev3_f8_finished_game_does_not_tick) {
    BookRig r("f8");
    if (!r.load()) {
        std::printf(kSkipShell);
        return;
    }
    goc::game::SoundDirector snd;
    ui::MsgReader reader{*r.ctx, r.cues};
    ui::WeekEnd week_end;
    const std::string scene = "Scene1";
    goc::game::SessionTick tick{*r.ctx, snd,      r.st, reader, r.cues,
                                week_end, scene, false, [] {},  [] {}};
    double perf = 0.0;
    // Control: the live game ticks under the same calls.
    r.cmd.set_paused({false});
    const std::uint64_t live0 = r.world.sim_ticks();
    for (int i = 0; i < 4; ++i) tick.step(0.25, perf);
    EXPECT(r.world.sim_ticks() > live0);
    // The same world with its outcome latched: saved, the header's outcome
    // byte set (v14+: FNV-1a of the body at bytes 8..11), loaded back.
    const std::string tmp = goctest::temp_fixture("goc_rev3_f8");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", tmp));
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(bytes.size() > 64);
        if (bytes.size() <= 64) return;
        const std::size_t slen = static_cast<unsigned char>(bytes[12]);
        const std::size_t ofs = 12 + 1 + slen + 4 + 8;
        EXPECT_EQ(static_cast<int>(bytes[ofs]), 0);   // Outcome::None
        bytes[ofs] = static_cast<char>(goc::core::Outcome::WinEliminate);
        std::uint32_t h = 2166136261u;
        for (std::size_t i = 12; i < bytes.size(); ++i) {
            h ^= static_cast<std::uint8_t>(bytes[i]);
            h *= 16777619u;
        }
        std::memcpy(bytes.data() + 8, &h, 4);
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    EXPECT(goc::core::load_world_state(r.world, "Scene1", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
    EXPECT(r.world.outcome() == goc::core::Outcome::WinEliminate);
    if (r.world.outcome() == goc::core::Outcome::None) return;
    r.cmd.set_paused({false});   // P / the strip's Pause / the menu's Continue
    const std::uint64_t t0 = r.world.sim_ticks();
    const std::uint32_t week0 = r.world.week();
    for (int i = 0; i < 12; ++i) {
        const std::uint32_t wb = tick.step(0.25, perf);
        EXPECT_EQ(wb, week0);
    }
    EXPECT_EQ(r.world.sim_ticks(), t0);
    EXPECT_EQ(r.world.week(), week0);
}

// F10: the three input eats take the gamepad. A fade, the quit dialog and the
// rotate glide each cleared the keyboard and the pointer but left
// InputFrame::pad, so pad buttons still reached the action table: East said
// No to the quit dialog and then ran the Esc ladder underneath (on a finished
// game: straight to the menu), and Back / the shoulders paused and re-timed
// the game under it.
GOC_TEST(rev3_f10_modal_input_eats_take_the_gamepad) {
    using goc::game::Action;
    using goc::game::ActionFrame;
    using goc::platform::PadButton;
    const auto loaded = [] {
        goc::platform::InputFrame in;
        in.clicked = in.right_clicked = in.escape = in.enter = true;
        in.qa_book_toggle = in.space = in.lmb_down = in.rmb_down = true;
        in.text = "pR]";
        in.keys = {goc::platform::Key::F1, goc::platform::Key::CtrlQ};
        in.pad = {PadButton::East, PadButton::Start, PadButton::Back, PadButton::North,
                  PadButton::LeftShoulder, PadButton::RightStick};
        in.pan_x = 3.0f;
        in.pan_y = -2.0f;
        in.zoom_mul = 1.5f;
        in.mouse_x = 320.0f;
        in.mouse_y = 240.0f;
        in.pad_dpad_x = 1;
        in.pad_dpad_y = -1;
        return in;
    };
    EXPECT(ActionFrame::route(loaded()).fired(Action::Cancel));

    // The fade (PageTransitions::filter_input).
    {
        goc::game::PageTransitions t;
        int swaps = 0;
        t.begin(5, [&] { ++swaps; });
        EXPECT(t.active());
        goc::platform::InputFrame in = loaded();
        in.lmb_down = in.rmb_down = false;   // (the held chord is not an event)
        t.filter_input(in);
        EXPECT(in.pad.empty());
        EXPECT(in.pad_dpad_x == 0 && in.pad_dpad_y == 0);
        EXPECT(ActionFrame::route(in).events().empty());
        EXPECT_EQ(swaps, 0);
        // Idle: the pad passes through untouched.
        goc::game::PageTransitions idle;
        goc::platform::InputFrame live;
        live.pad = {PadButton::East};
        live.pad_dpad_x = 1;
        idle.filter_input(live);
        EXPECT_EQ(live.pad.size(), static_cast<std::size_t>(1));
        EXPECT_EQ(live.pad_dpad_x, 1);
        EXPECT(ActionFrame::route(live).fired(Action::Cancel));
    }
    // The quit dialog's grab: every source, the pointer included.
    {
        goc::platform::InputFrame in = loaded();
        goc::game::eat_dialog_input(in);
        EXPECT(in.pad.empty() && in.keys.empty() && in.text.empty());
        EXPECT(!in.clicked && !in.right_clicked && !in.escape && !in.enter && !in.space);
        EXPECT(!in.lmb_down && !in.rmb_down && !in.qa_book_toggle);
        EXPECT(in.mouse_x == -1.0f && in.mouse_y == -1.0f);
        EXPECT(in.pan_x == 0.0f && in.pan_y == 0.0f && in.zoom_mul == 1.0f);
        EXPECT(ActionFrame::route(in).events().empty());
    }
    // The rotate glide: the pointer and Return stay, the rest goes.
    {
        goc::platform::InputFrame in = loaded();
        in.lmb_down = in.rmb_down = false;
        goc::game::eat_glide_input(in);
        EXPECT(in.pad.empty() && in.keys.empty() && in.text.empty());
        EXPECT(!in.clicked && !in.right_clicked && !in.escape && !in.space);
        EXPECT(in.enter);
        EXPECT(in.mouse_x == 320.0f && in.mouse_y == 240.0f);
        const ActionFrame act = ActionFrame::route(in);
        EXPECT(!act.fired(Action::Cancel) && !act.fired(Action::GlideAbort));
        EXPECT(!act.fired(Action::PauseToggle, goc::game::kCtxStreet));
        EXPECT(act.fired(Action::Confirm));
    }
}

// F11: the catalog's natural sort compares digit runs as numbers of any
// length. std::stoll threw std::out_of_range on a run past 19 digits, inside
// std::sort at boot, for any scenario or save file named that way.
GOC_TEST(rev3_f11_natural_sort_takes_any_digit_run) {
    using goc::game::natural_less;
    const std::string big = "save99999999999999999999999";   // 23 digits
    bool threw = false;
    bool lt = false, gt = false;
    try {
        lt = natural_less("save1", big);
        gt = natural_less(big, "save1");
    } catch (const std::exception&) {
        threw = true;
    }
    EXPECT(!threw);
    if (threw) return;
    EXPECT(lt && !gt);
    // Longer runs: by value, digit for digit.
    EXPECT(natural_less("a123456789012345678901", "a123456789012345678902"));
    EXPECT(!natural_less("a123456789012345678902", "a123456789012345678901"));
    EXPECT(natural_less("a99999999999999999999", "a100000000000000000000"));
    EXPECT(!natural_less("a100000000000000000000", "a99999999999999999999"));
    // The established order stands: by value, leading zeros equal, case-blind
    // text, the shorter name first on a full tie.
    EXPECT(natural_less("Scene2", "Scene10"));
    EXPECT(!natural_less("Scene10", "Scene2"));
    EXPECT(natural_less("scene1", "Scene2"));
    EXPECT(natural_less("x007a", "x7b") && !natural_less("x7b", "x007a"));
    EXPECT(natural_less("x7", "x007") && !natural_less("x007", "x7"));
    EXPECT(natural_less("x0000000000000000000000007", "x8"));
    EXPECT(!natural_less("x8", "x0000000000000000000000007"));
    EXPECT(!natural_less("same", "same"));
    // It sorts (a strict weak order over a mixed set, long runs included).
    std::vector<std::string> v = {"s10", big, "s2", "S1", "s100000000000000000000000", "s"};
    std::sort(v.begin(), v.end(), natural_less);
    EXPECT(v.front() == "s" && v[1] == "S1" && v[2] == "s2" && v[3] == "s10");
    EXPECT(v[4] == "s100000000000000000000000" && v.back() == big);
}

#include "game/instance_guard.h"

// F12: the single-instance guard's key. GetCurrentDirectoryA returns the
// path's length when it fits and the size it NEEDS (larger than the buffer)
// when it does not; the old loop used that return as its length and read
// past a MAX_PATH buffer. The key hashes only what the call filled.
GOC_TEST(rev3_f12_instance_key_never_reads_past_the_buffer) {
    using goc::game::instance_dir_key;
    const unsigned long long empty = instance_dir_key("", 1, 0);
    char buf[64];
    std::memset(buf, 'x', sizeof(buf));
    // "The path needs 40 bytes" into a 16-byte buffer: nothing is read.
    const unsigned long long k1 = instance_dir_key(buf, 16, 40);
    buf[3] = 'Q';    // inside the buffer
    buf[20] = 'Z';   // past it
    EXPECT_EQ(instance_dir_key(buf, 16, 40), k1);
    EXPECT_EQ(k1, empty);
    EXPECT_EQ(instance_dir_key(buf, 16, 16), empty);   // == cap: not terminated
    EXPECT_EQ(instance_dir_key(nullptr, 16, 4), empty);
    // A path that fits: FNV-1a over its bytes, ASCII case folded.
    const char a[] = "c:\\Games\\goc", b[] = "C:\\GAMES\\GOC", c[] = "C:\\GAMES\\GOD";
    EXPECT_EQ(instance_dir_key(a, sizeof(a), sizeof(a) - 1),
              instance_dir_key(b, sizeof(b), sizeof(b) - 1));
    EXPECT(instance_dir_key(b, sizeof(b), sizeof(b) - 1) !=
           instance_dir_key(c, sizeof(c), sizeof(c) - 1));
    EXPECT(instance_dir_key(a, sizeof(a), sizeof(a) - 1) != empty);
    // The old loop's value for a fitting path (the mutex name does not move).
    unsigned long long h = 1469598103934665603ull;
    for (std::size_t i = 0; i + 1 < sizeof(b); ++i) {
        h ^= static_cast<unsigned char>(b[i]);
        h *= 1099511628211ull;
    }
    EXPECT_EQ(instance_dir_key(a, sizeof(a), sizeof(a) - 1), h);
}
