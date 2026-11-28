#include "game/app.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "assets/bmp/bmp.h"
#include "assets/damage/damage_dat.h"
#include "assets/furniture/furniture.h"
#include "assets/heads/heads.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/sound_dat.h"
#include "assets/spr/spr.h"
#include "assets/tooltips_dat.h"
#include "assets/tyl/tyl.h"
#include "core/economy/economy.h"
#include "core/fire/appearance_gen.h"   // W19-6: simworks ground mask
#include "core/map/city_gen.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "data/scenario/scenario_load.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/scenario_manifest.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "game/app_dumps.h"
#include "game/armed_orders.h"
#include "game/cell_info.h"
#include "game/command_log.h"
#include "game/display_modes.h"
#include "game/frame_context.h"
#include "game/hof.h"
#include "game/input_router.h"
#include "game/menu_catalog.h"
#include "game/menu_flow.h"
#include "game/modal_stack.h"
#include "game/music_director.h"
#include "game/news_seam.h"
#include "game/page_transitions.h"
#include "game/pick_mode.h"
#include "game/pixel_font.h"
#include "game/qa_script.h"
#include "game/reel_player.h"
#include "game/session.h"
#include "game/session_tick.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/smk_player.h"
#include "game/sound_events.h"
#include "game/sound_director.h"
#include "game/soundtrack.h"
#include "game/spr_font.h"
#include "game/target_gate.h"
#include "game/world_queries.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/book_screen.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book_tables.h"
#include "game/ui/chrome.h"
#include "game/ui/clock_window.h"
#include "game/ui/desk_surround.h"
#include "game/ui/drag_payload.h"
#include "game/ui/focus_ring.h"
#include "game/ui/fb_rgba.h"
#include "game/ui/hud_style.h"
#include "game/ui/layout_file.h"
#include "game/ui/menu_screen.h"
#include "game/ui/msg_reader.h"
#include "game/ui/newspaper.h"
#include "game/ui/page_space.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/person_chip.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "game/ui/ui_cues.h"
#include "game/ui/watch_windows.h"
#include "game/ui/graphs_layout.h"
#include "game/ui/verb_picker.h"
#include "game/ui/widget.h"
#include "game/ui/window_stack.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/quit_dialog.h"
#include "game/ui/world_strip.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/stall_watchdog.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "present/views/gang_text.h"
#include "present/views/iso_view.h"
#include "present/views/poi_icons.h"
#include "util/png.h"

namespace goc::game {
namespace {

using goc::assets::Rgba;
namespace poi = goc::present::poi;   // T17 POI frame semantics
using ui::BookLeft;    // the setMode page pair (ui/book_tables.h)
using ui::BookRight;
using ui::PageSpace;   // the book's window transform (ui/page_space.h)
using ui::page_space;

// The shell palette (kBg .. kAccent) and the hud_text helpers live in
// game/ui/hud_style.h, shared with the extracted screen modules.

enum class AppState { Menu, Playing };

// The per-gang HUD colours (hud_gang_colour) live in game/ui/hud_style.h
// Shared with the book's page modules.
// Gang-coloured TEXT takes the retail byte_7AF9FC palette:
// gang_text.h resolves gang -> game.pal entry through the established
// row binding, so names/numbers print in retail's exact text tones.
using goc::present::gang_text_colour;

// The street selection (Selection) lives in game/frame_context.h.

// The sound-event playback adapter (SoundDirector) lives in game/
// sound_director.h, shared with the frame driver's sound feed.

// The nearest-neighbour stretch blits (game/ui/scaled_blit.h, shared
// with the extracted dump drivers).
using ui::draw_sprite_scaled;
using ui::draw_tile_scaled;

// Outcome byte -> the CUT/*.smk cutscene reel (end cutscenes
// sub_72C570). Empty = no reel for this outcome.
const char* outcome_video(core::Outcome o) {
    switch (o) {
        case core::Outcome::WinEliminate: return "Video/CUT/eliminate competition.smk";
        case core::Outcome::WinMayor: return "Video/CUT/become mayor.smk";
        case core::Outcome::WinStraight: return "Video/CUT/Go straight.smk";
        case core::Outcome::WinMoney: return "Video/CUT/win money.smk";
        case core::Outcome::WinTerritory: return "Video/CUT/win territory.smk";
        case core::Outcome::WinPower: return "Video/CUT/win power.smk";
        case core::Outcome::LoseKilled: return "Video/CUT/killed.smk";
        case core::Outcome::LoseBankrupt: return "Video/CUT/Bankrupt.smk";
        case core::Outcome::LosePrison: return "Video/CUT/prison.smk";
        case core::Outcome::LoseChair: return "Video/CUT/chair.smk";
        case core::Outcome::LoseElection: return "Video/CUT/lose election.smk";
        case core::Outcome::LoseMoney: return "Video/CUT/lose money.smk";
        case core::Outcome::LoseTerritory: return "Video/CUT/lose territory.smk";
        case core::Outcome::LosePower: return "Video/CUT/lose power.smk";
        default: return "";
    }
}

// Outcome byte -> banner text (cutscene names).
const char* outcome_label(core::Outcome o) {
    switch (o) {
        case core::Outcome::WinEliminate: return "VICTORY - COMPETITION ELIMINATED";
        case core::Outcome::WinMayor: return "VICTORY - BECOME MAYOR";
        case core::Outcome::WinStraight: return "VICTORY - GONE STRAIGHT";
        case core::Outcome::WinMoney: return "VICTORY - ASSETS TARGET REACHED";
        case core::Outcome::WinTerritory: return "VICTORY - TERRITORY TARGET REACHED";
        case core::Outcome::WinPower: return "VICTORY - MOST POWERFUL";
        case core::Outcome::LoseKilled: return "DEFEAT - YOU WERE KILLED";
        case core::Outcome::LoseBankrupt: return "DEFEAT - BANKRUPT";
        case core::Outcome::LosePrison: return "DEFEAT - PRISON";
        case core::Outcome::LoseChair: return "DEFEAT - THE CHAIR";
        case core::Outcome::LoseElection: return "DEFEAT - RIVAL BECAME MAYOR";
        case core::Outcome::LoseMoney: return "DEFEAT - RIVAL REACHED ASSETS TARGET";
        case core::Outcome::LoseTerritory: return "DEFEAT - RIVAL TOOK THE TERRITORY";
        case core::Outcome::LosePower: return "DEFEAT - OUT-POWERED";
        default: return "";
    }
}

// Scene stems flow into save FILENAMES ("save:Week 1.011",
// "tutorial:Tutorial1") — on Windows the ':' turns the path into an NTFS
// alternate data stream on a 0-byte host file: the payload is invisible to
// every directory scan and silently lost on any non-NTFS copy. Every
// save-path composition routes the stem through core::sanitize_save_stem
// (save_state.h; Windows-illegal chars -> '_'). The GOCS header keeps the
// ORIGINAL stem, so loads and Continue resolve the right scene regardless
// of the filename.
using core::sanitize_save_stem;

// Bottom-left selection panel (in-window version of the click printf).
void draw_selection_panel(present::Framebuffer& fb, const Selection& sel,
                          const SprFont* font) {
    if (!sel.active) return;
    const int pad = 10, scale = 2;
    const int lh = hud_line_height(font, scale);
    std::vector<std::string> lines;
    // U1: the place row is the retail street form; the raw
    // cell reference never reaches the player surface.
    std::string pos = sel.location;
    if (sel.info.is_business) {
        lines.push_back(sel.info.kind_name);
        lines.push_back("PROFIT " + game::format_money(sel.info.profit) + "/WK" +
                        (sel.info.bankrupt ? "  [BANKRUPT]" : ""));
        lines.push_back("VALUE " + game::format_money(sel.info.value));
        lines.push_back("SECURITY " + sel.info.security_text);
    } else {
        lines.push_back(sel.info.kind_name.empty() ? "CITY GROUND" : sel.info.kind_name);
        if (!sel.info.type_text.empty()) lines.push_back(sel.info.type_text);
    }
    if (!pos.empty()) lines.push_back(pos);
    int w = 0;
    for (const auto& l : lines) w = std::max(w, hud_text_width(font, l, scale));
    const int h = static_cast<int>(lines.size()) * lh + pad * 2;
    const int x = 12, y = fb.h - h - 12;
    fill_rect_alpha(fb, x, y, w + pad * 2, h, kPanel, 215);
    outline_rect(fb, x, y, w + pad * 2, h, 2, kAccent);
    int ty = y + pad;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        hud_text(fb, font, x + pad, ty, scale, i == 0 ? kAccent : kWhite, lines[i]);
        ty += lh;
    }
}

// Hire / personnel card rows (640-space, right page) — game/ui/
// book/hire_page.h (shared with the drag machine's row-portrait registrar).

}  // namespace

int run(const AppConfig& cfg) {
    platform::Vfs vfs(cfg.game_root);

    // A fatal boot failure on an INTERACTIVE launch also
    // raises a modal error box (platform::show_fatal_error) — the single
    // stderr line was invisible to a player starting the game from Explorer
    // or PLAY.cmd. QA / tooling launches (the dumps, --qa-script,
    // --autoplay, --frames) stay stderr-only so an unattended run never
    // blocks on a dialog. Returns the exit code (1).
    const auto fatal_boot = [&](const std::string& what) {
        if (!tooling_launch(cfg))
            platform::show_fatal_error("OpenGangsters", what);
        return 1;
    };
    const std::string game_dir = vfs.root().string();

    // --- art + data tables (scene-independent) ---
    // game/app_assets owns the loads (palette, tiles, fonts, the
    // data tables, the mg_*/mh_* 640/800 book banks, the menu BMPs, the UI
    // sounds); false = the fatal art set is missing. run() keeps its
    // historical names as references into the one AppAssets object.
    AppAssets app_assets;
    if (!app_assets.load(vfs))
        return fatal_boot(
            "The original game's art could not be loaded (Graphics\\game.pal "
            "and the locations.tyl / locations.dat tile set).\n\nGame "
            "folder: " +
            game_dir +
            "\n\nOpenGangsters plays from an installed copy of "
            "Gangsters: Organised Crime. Check that install, or start the "
            "game with --game-root <folder>.");
    auto& pal = app_assets.pal; auto& names_dat = app_assets.names_dat;
    auto& ui_font = app_assets.ui_font; auto& menu_font = app_assets.menu_font;
    // (tip_font: read by the StreetScreen's chip sizing.)
    // (The menu page BMPs + Menu Buttons.spr are read by game/ui/
    // menu_screen through the AppContext.)
    auto& ui_chrome = app_assets.ui_chrome;
    auto& heads_cat = app_assets.heads_cat;
    // (The 800 twins mh_* resolve inside game/ui/book/book_paint.)
    auto& sound_dat = app_assets.sound_dat; auto& econ = app_assets.econ;
    auto& help_topics = app_assets.help_topics;
    auto& mgmt_ok = app_assets.mgmt_ok;
    // --dump-help N (QA/tooling): print one Help.dat topic and exit
    // (game/app_dumps).
    if (cfg.dump_help_topic >= 0) {
        print_help_topic(help_topics, cfg.dump_help_topic);
        return 0;
    }

    // The audio device (the UI sound buffers it plays are app_assets').
    platform::AudioSystem audio;
    // The UI cues the extracted screen modules ring (click / deny /
    // telegram) behind game/ui/ui_cues.h; app.cpp rings them through it too
    // (one retail buffer volume, set below from the Log.dat curve).
    ui::AudioUiCues ui_cues{audio, app_assets};

    // Speech barks (Samples\{Male,Female}\*.wav via Speech_BarkNameTable),
    // positional one-shots and looping engine/footstep voices run through
    // the SoundEventService (game/sound_events) with the SoundDirector
    // adapter mapping its commands onto the device; buffers decode lazily.
    SoundDirector snd;
    snd.audio = &audio;
    snd.vfs = &vfs;
    snd.dat = sound_dat ? &*sound_dat : nullptr;
    snd.service.set_sound_dat(snd.dat);
    {
        std::string log_path;
        if (auto p = vfs.resolve("Data/Log.dat")) log_path = p->string();
        snd.service.set_pan_curve(PanCurve::from_file_or_synthetic(log_path));
        // The UI raws' buffer volume = Log.dat entry 2000 (0x6A57B0).
        ui_cues.set_gain(ui::ui_raw_gain(snd.service.pan_curve()));
        std::printf("[app] Log.dat pan curve %s\n",
                    log_path.empty() ? "absent - synthetic fallback" : "loaded");
    }


    // --- per-scene state; reloadable from the scenario menu ---
    // `sim_world` IS the World. Only the session lifecycle (the
    // Session below — scene load / generate, the GOCS snapshot apply, the
    // table injection) and the frame driver (advance + the sound
    // observer's feed drains) name it directly; the dump modes reach it
    // through the labelled QA-ONLY
    // `qa_world` alias (the --qa-script sim ops go through SimCommands' QA
    // verbs since). The UI layer READS the const
    // `world` view and WRITES through `cmd` (game/sim_commands.h: stable
    // command ids, CmdResult refusals, ONE post-command hook installed
    // beside clip_rebuild_roster below) — compile-time purity.
    core::World sim_world;
    const core::World& world = sim_world;
    SimCommands cmd(sim_world, &snd.service);
    // GOC_CMD_LOG=<path> records the session's commands (tick + id +
    // payload, game/command_log) and writes the log at exit — the bug-repro
    // seam (replay() reproduces the sim from the same start). Each session
    // build restarts the log with that start's state hash; off = no log.
    const std::string cmd_log_path = []() -> std::string {
#if defined(_MSC_VER)
        char v[512] = {};
        std::size_t len = 0;
        if (getenv_s(&len, v, sizeof(v), "GOC_CMD_LOG") != 0 || len == 0)
            return {};
        return v;
#else
        const char* v = std::getenv("GOC_CMD_LOG");
        return v ? v : "";
#endif
    }();
    CommandLog cmd_log;
    if (!cmd_log_path.empty()) cmd.set_log(&cmd_log);
    // GOC_LAYOUT=<path> overrides the geometry tables from a
    // layout file (game/ui/layout_file.h) before any screen lays out; unset
    // = the built-in retail layout.
    {
#if defined(_MSC_VER)
        char lp[512] = {};
        std::size_t lpn = 0;
        const bool have = getenv_s(&lpn, lp, sizeof(lp), "GOC_LAYOUT") == 0 &&
                          lpn > 1;
#else
        const char* lp = std::getenv("GOC_LAYOUT");
        const bool have = lp != nullptr && lp[0] != '\0';
#endif
        if (have) {
            const ui::LayoutLoadResult lr = ui::load_layout_file(lp);
            std::printf("[layout] %s: %d table(s) applied, %zu refused\n", lp,
                        lr.applied, lr.errors.size());
            for (const std::string& e : lr.errors)
                std::printf("[layout]   %s\n", e.c_str());
        }
    }
    // The cut-away master (map+0x2534) lives on the session's view
    // (IsoView::cutaway): ON at every session start (Session::rebuild_view,
    // retail 0x650EE0), toggled by B below.

    // ---- persistent settings store ------------
    // Keys are the ORIGINAL registry value names; the file sits beside the
    // saves/ dir in the working directory. First run without an ini imports
    // the original HKLM registry group so an install's options carry over.
    Settings settings("settings.ini");
    if (!settings.loaded_from_disk()) {
        const int imported = settings.import_registry();
        if (imported > 0)
            std::printf("[settings] imported %d original registry values\n",
                        imported);
    }
    // SP_SOUND master gate applies from boot (I2 consumer).
    audio.set_sfx_enabled(settings.get_int("SP_SOUND", 1) != 0);
    // A-03 mixer volumes + mutes (0x4BB6C0 at App_Init: the
    // MIXER_* keys applied to the mixer, seeded 200 / 100 / 0 / 0 when
    // missing) apply from boot; the Game Options Volume panel (book tab
    // 707) drives them live and the shutdown writes them back (0x4BB7A0).
    audio.set_sfx_volume(static_cast<float>(std::clamp(
                             settings.get_int("MIXER_SFX_VOLUME", 200), 0,
                             255)) /
                         255.0f);
    audio.set_music_volume(static_cast<float>(std::clamp(
                               settings.get_int("MIXER_CD_VOLUME", 100), 0,
                               255)) /
                           255.0f);
    audio.set_sfx_muted(settings.get_int("MIXER_SFX_MUTE", 0) != 0);
    audio.set_music_muted(settings.get_int("MIXER_CD_MUTE", 0) != 0);
    // A-01/R6: the human leader's DEFAULT_GENDER identity bit routes their
    // barks/screams/death voice to the Female sample set.
    snd.service.set_human_leader_female(
        settings.get_int("DEFAULT_GENDER", 0) != 0);
    snd.leader_female = settings.get_int("DEFAULT_GENDER", 0) != 0;

    // ---- the session lifecycle (game/session) ----------------------
    // Every world build — the scenario/save/tutorial loader, the procedural
    // New Game, the in-session GOCS reload, the boot session, the menu
    // start's pick dispatch — runs through ONE Session, the owner-side
    // handle of the World for those paths. run() keeps the historical
    // names as references / thin forwards.
    // The shell's shared services as ONE explicit context the
    // extracted modules take (game/app_context.h) — the Session today, the
    // screens extract them.
    const AppContext app_ctx{cfg, vfs, app_assets, settings,
                             sim_world, world, cmd};
    Session session(app_ctx);
    auto& view_ptr = session.view;
    auto& scene_name = session.scene_name;
    auto& minx = session.minx;
    auto& miny = session.miny;
    auto& maxx = session.maxx;
    auto& maxy = session.maxy;
    auto echo_sim_config = [&](const char* origin) {
        session.echo_sim_config(origin);
    };
    auto reload_session_from_save = [&](const std::string& spath,
                                        core::SaveView& sv,
                                        bool* rebuilt) -> bool {
        return session.reload_from_save(spath, sv, rebuilt);
    };

    if (!session.boot())
        return fatal_boot(
            (cfg.new_game ? std::string("The starting city could not be "
                                        "generated.")
                          : "The starting scenario \"" + cfg.scene +
                                "\" could not be loaded (Scenarios "
                                "folder of the install).") +
            "\n\nGame folder: " + game_dir);

    // The front end's scenario / save / tutorial browsing model
    // (game/menu_catalog — the boot scan of the install's Scenarios / Saved
    // Games / Tutorials + the local saves\, the row labels, the retail-slot
    // peeks, the per-entry GOCS rescan). `manifest` keeps its name for the
    // book's objectives page (the briefing tail).
    MenuCatalog catalog(vfs, cfg.scene);
    auto& manifest = catalog.manifest;

    // ---- options-page Screen Resolution state (the retail F7 row, re-armed)
    // game/display_modes owns the selectable mode list, the window-
    // mode mirror and the resize-persistence watcher (the cycler's retail
    // notes live there); run() keeps the historical names as references.
    DisplayModes display;
    auto& win_mode_fs = display.fullscreen;

    // A session is "live" once a scene has been started (Playing entered).
    // Quit Game keeps it warm: Continue then RESUMES it instead of
    // reloading the newest save (the original only loads from disk when no
    // game is running - cold boot).
    bool session_live = false;

    // The book's window-space transform (the W-D presentation ladder) and
    // its hit tests live in ui/page_space.h (PageSpace / page_space /
    // PageProbe).

    // Hall of Fame data (game/hof: 11 x 104B records, layout).
    // Reads prefer a LOCAL override next to settings.ini — Program Files
    // installs are read-only without elevation, so Clear / the end-of-game
    // writer fall back there; the install file is still tried first for
    // writes (the original's home). Missing everywhere -> regenerate from
    // Data\DefaultHST.xtx (HallOfFame_resetFromDefaults 0x646FA0).
    const std::filesystem::path hof_local = "Hall Of Fame.local.dat";
    auto hof_defaults = [&]() -> std::vector<game::HofRecord> {
        if (auto raw = vfs.read("Data/DefaultHST.xtx")) {
            const auto dec = data::xtx_decode(*raw);
            if (auto rows = game::hof_defaults_from_hst(
                    std::string(dec.begin(), dec.end())))
                return *rows;
        }
        return {};
    };
    auto hof_write = [&](const std::vector<game::HofRecord>& rows) -> bool {
        const std::vector<std::uint8_t> img = game::hof_serialize(rows);
        const auto try_write = [&](const std::filesystem::path& p) {
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f.write(reinterpret_cast<const char*>(img.data()),
                    static_cast<std::streamsize>(img.size()));
            return static_cast<bool>(f);
        };
        if (auto p = vfs.resolve("Data/Hall Of Fame.dat"))
            if (try_write(*p)) {
                std::error_code ec;
                std::filesystem::remove(hof_local, ec);   // install file wins
                return true;
            }
        return try_write(hof_local);
    };
    auto hof_load = [&]() -> std::vector<game::HofRecord> {
        std::error_code ec;
        if (std::filesystem::exists(hof_local, ec)) {
            std::ifstream f(hof_local, std::ios::binary);
            std::vector<std::uint8_t> raw(
                (std::istreambuf_iterator<char>(f)),
                std::istreambuf_iterator<char>());
            if (raw.size() >= game::kHofRecordSize) return game::hof_parse(raw);
        }
        if (auto raw = vfs.read("Data/Hall Of Fame.dat"))
            return game::hof_parse(*raw);
        auto d = hof_defaults();
        if (!d.empty()) hof_write(d);   // regen like 0x634B20 step 4
        return d;
    };
    std::vector<game::HofRecord> hof = hof_load();
    // Newest personal entry (dword_80CB94): red row until the process ends.
    int hof_highlight = -1;

    // ---- the front-end menu (game/ui/menu_screen) ------------------
    // The original page flow: the page state,
    // the per-frame layout / paint / input, the face editor's identity
    // helpers and the briefing deck, seeded from the settings store (§A.8
    // defaults on read-miss). Its R-11 page swaps run through the one
    // PageTransitions service (game/page_transitions); the app-level actions
    // (resume, Continue, start, quit, the credits reel, the HoF rewrite, the
    // leader's voice set) are MenuHooks installed once the session machinery
    // exists below. run() keeps `menu_state` as its page state's name.
    PageTransitions transitions;
    ui::MenuScreen menu(app_ctx, catalog, transitions, display, audio, ui_cues,
                        hof, hof_highlight, session_live);
    auto& menu_state = menu.state;

    // ---- management clipboard (panel 13) -------------
    // The book's page state lives in game/ui/book/book_state.h (the
    // page modules under game/ui/book/ read and write it); run() keeps the
    // historical `clip` name.
    ui::book::BookState clip;
    // (0x703260 at book ctor time): the Volume panel's state reads
    // the mixer — the boot-applied MIXER_* values.
    clip.opt.sfx_vol =
        std::clamp(settings.get_int("MIXER_SFX_VOLUME", 200), 0, 255);
    clip.opt.cd_vol =
        std::clamp(settings.get_int("MIXER_CD_VOLUME", 100), 0, 255);
    clip.opt.sfx_mute = settings.get_int("MIXER_SFX_MUTE", 0) != 0;
    clip.opt.cd_mute = settings.get_int("MIXER_CD_MUTE", 0) != 0;
    // ---- gang-book drag-and-drop person management -------------
    // The shared payload slot + latch (game/ui/drag_payload.h, the
    // 0x62F800-family engine) and the book confirm dialog (the retail
    // 2-button factory dialog 0x406F32, confirm callback slot book[1327]).
    // While a confirm is up the WHOLE book denies except the two buttons —
    // the retail "+272 net verb pending" window, which the SP
    // recode previously kept structurally empty; the drag verbs' confirms
    // are its first live occupant.
    ui::DragLatch drag_latch;
    ui::DragPayload drag;
    // In-game HELP (the retail "?"-mode, widget 438 +
    // dword_7C0BD8 + the case-11 popup): armed by the gold ? baked on
    // the book's top-right curl; the NEXT book click opens the authored
    // Help.dat topic for the clicked widget instead of acting (the
    // retail click-conversion); any click dismisses the popup. The
    // record help ids are 1-BASED over the .dat tables (the wave's
    // pinned convention: array row = id - 1).
    bool help_mode = false;
    std::string help_popup;
    using BookConfirm = ui::book::BookConfirm;   // game/ui/book/book_state.h
    BookConfirm book_confirm;
    // Confirm dialog furniture + the ghost art switch — game/ui/
    // book/spread_chrome.
    using ui::book::kCfPlX, ui::book::kCfPlY, ui::book::kCfPlW,
        ui::book::kCfPlH, ui::book::kCfYesX, ui::book::kCfYesY,
        ui::book::kCfBtnW, ui::book::kCfBtnH, ui::book::kCfNoX,
        ui::book::kCfNoY, ui::book::kDragGhostPortrait;
    // Ink colours = game.pal indices (spec §2.2 notes).
    const Rgba kInk = (*pal)[21], kInkBlue = (*pal)[87], kInkRed = (*pal)[176];

    // The roster rows — game/ui/book/book_state (rebuild_roster).
    auto clip_rebuild_roster = [&]() { ui::book::rebuild_roster(clip, world); };
    // The ONE post-command hook — the hand-written
    // `clip_rebuild_roster(); clip.map_dirty = true;` pair that followed the
    // UI's world writes, now run after every command that applied
    // (refusals change nothing; the clock commands move no roster/map
    // content and never carried the pair; game/sim_commands.h).
    cmd.set_post_hook([&](CmdId id, const CmdResult& r) {
        if (!r.ok || is_clock_command(id) || is_qa_command(id)) return;
        clip_rebuild_roster();
        clip.map_dirty = true;
    });

    // The setMode port (0x414BA0) — game/ui/book/book_state
    // (set_pages); run() keeps the historical name.
    auto clip_set_pages = [&](BookLeft l, BookRight r) {
        ui::book::set_pages(clip, book_confirm, l, r);
    };

    // The read-only query layer over the live world — the person
    // identity / place / order / business-popup lookups (game/
    // world_queries.h). Names.dat + the Economics table load once at boot.
    const WorldQueries wq{world, names_dat ? &*names_dat : nullptr,
                          econ ? &*econ : nullptr};
    // The panel font as the text queries' measure (null when absent).
    const auto ui_font_ptr = [&]() -> const SprFont* {
        return ui_font ? &*ui_font : nullptr;
    };

    // ---- the book's page modules (game/ui/book/) ------------------
    // One module per page, each owning ONE enumeration of its live widgets
    // per pass (game/ui/book/book_page.h); the draw / cursor / click passes
    // below call each moved page at its own site.
    // UX8-05: spine (roster-tab) hover — id = 1 + tab index, 0 = none.
    // Same 400 ms arm/decay model as the popup captions (ui::BizHover); the
    // plate names the tab's member (retail help.dat 131 is the static
    // "LIEUTENANT TAB." caption — the identity tooltip is a recode
    // legibility aid).
    ui::BizHover spine_hover;
    ui::book::BookScreen book_screen{
        ui::book::BookContext{app_ctx, wq, ui_cues, clip, book_confirm,
                              ui::book::book_inks(app_assets),
                              [&](int reason) { snd.play_refusal(reason); }},
        ui::book::BookShell{manifest, scene_name, session},
        ui::book::ChromeShell{help_mode, help_popup, spine_hover, drag},
        ui::book::GangShell{drag}};



    // The MoneyClip digit renderer (§6) — game/ui/book/book_paint.
    using ui::book::draw_digits;

    // ---- floating window chrome (wnd_draw_chrome 0x736FA0, spec §1/§2) -----
    // Themed frame from Sprites.spr: cap fr 17 (one close box) + fr 1 corner +
    // fr 2 top tiles; fr 3/4 side columns; fr 5/6 bottom corners + fr 7 tiles.
    // Geometry: borders L/R 4px, title 21px, bottom 4px; outer = (w+8, h+25).
    //
    // UX8-03: the popup/reader/toast chrome SCALE is a client-size TIER,
    // like retail's two interface banks (Interface\640 vs \800 select by
    // resolution): 1x below the certified 1280x720 baseline (at the
    // 640x480 floor the 2x popup covered ~2/3 of the client and the toast
    // clipped), 2x from 1280x720 up — that presentation is unchanged.
    // Updated each frame from the output size (draw + hit paths share it);
    // every headless dump picks it from its own output size too (the menu /
    // clipboard dumps used to keep the initial tier 2). The tier
    // rule is game::wnd_tier (game/frame_context.h).
    int kWndScale = 2;
    // The chrome draw + title-bar hit test (wnd_draw_chrome 0x736FA0 /
    // wnd_hit_test 0x735820) live in game/ui/chrome.h, shared by every
    // extracted floating window.

    // The composed-portrait cache (entities: id+1; a loaded news lead's
    // subject_name: the name hash) — game/ui/book/book_faces (the cache rides the book
    // state). Consumers: the clipboard pages, the drag ghost, and the
    // popup's occupier plate (UX8-07).
    // An entity seed (id+1) composes the PERSON's portrait
    // (0x53D690 inputs: +0x24 parts, the kind's outfit class, srand(id));
    // other seeds are name hashes (book_faces.h name_seed).
    // The city+0x16E0 seed bias (section-2 header +20). Read from the live world at use
    // (ui::book::face_seed_bias) - the
    // old boot-time capture seeded every later session's faces with the
    // boot scene's word.
    auto cached_portrait = [&](std::uint32_t seed) -> const assets::Sprite* {
        for (const core::Entity& e : world.entities().all())
            if (e.id != 0 && e.id + 1 == seed)
                return ui::book::person_portrait(
                    clip, app_assets, e, ui::book::face_seed_bias(world));
        return ui::book::cached_portrait(clip, app_assets, seed);
    };
    auto clip_portrait = [&](std::size_t ent_idx) -> const assets::Sprite* {
        const auto& all = world.entities().all();
        if (ent_idx >= all.size()) return nullptr;   // a stale index: no face
        return ui::book::person_portrait(clip, app_assets, all[ent_idx],
                                         ui::book::face_seed_bias(world));
    };
    using ui::book::name_seed;

    // ---- business info popup (factory case 10; spec §8)
    // game/ui/biz_popup.{h,cpp} (a Screen for the window stack): the
    // layout, the draw, the hover captions, the cursor slots, the click
    // routing (strip / triplet / wage page / the wave-16 confirm page) and
    // its commands, all through SimCommands. The target is the frame's
    // street selection; the occupier plate reads the book's face cache and
    // the order recipient the book's roster. run() keeps `biz` for the
    // state the world click, the Esc ladder and the dump pins still write.
    ui::BizPopupWindow biz_popup{
        app_ctx, wq, ui_cues,
        [&](std::uint32_t seed) { return cached_portrait(seed); },
        clip.roster, clip.roster_sel};
    auto& biz = biz_popup.state;
    ui::BizCaptionWindow biz_captions{biz_popup};
    // The popup was opened from the open book's map, so it sits over
    // the book (made after it, on top of the z-list). One opened on the street
    // before the book came up stays under it until the book goes. Cleared
    // whenever the book is down (each open puts the book on top again).
    bool biz_over_book = false;

    // ---- person WATCH WINDOWS (retail type 6, 0x4A89E0,
    // opened by 0x752820) + the type-8 tagged
    // list (106) — game/ui/watch_windows.{h,cpp} (a
    // Screen for the window stack: the registry, the z-order, drag / edge
    // resize, the follow view). run() keeps the historical names for the
    // registry the book's watch button and the session reset still touch.
    ui::WatchWindows watch_windows{world, app_assets, wq, view_ptr};
    auto& watch_wins = watch_windows.wins;

    // ---- clock window (0x74DD30 family) ----------
    // game/ui/clock_window.{h,cpp} (a Screen for the window stack):
    // face + 25-angle hand + day disc + gauge + speed buttons. run()
    // keeps the historical `clock` name for the state the frame driver's
    // drag follow and press-latch release still write.
    ui::ClockWindow clock_window{world, app_assets, cmd, ui_cues};
    auto& clock = clock_window.state;

    // ---- the drag-and-drop verb set — game/ui/
    // book/drag_verbs (BookScreen::verbs; every verb commits through
    // SimCommands).


    // ---- message inbox (Inbox 0x47FF60, enqueue 0x481C20,
    // reader panel 21 0x69A8E0) — game/ui/msg_reader.{h,cpp} owns
    // the model (Msg / Inbox, the insert, the reader's nav) and its street
    // surfaces. Declared BEFORE the book draw lambdas — the wave-23 REPORTS
    // BOOK pages read the retained message log (the retail 0x4ADxxx report
    // pages read the same per-gang inbox lists).
    ui::MsgReader msg_reader{app_ctx, ui_cues};
    auto& inbox = msg_reader.inbox;
    // The gang page's shell services (the card's demote verbs, the
    // face cache, the REPORTS pages' message log).
    book_screen.gang.set_hooks(ui::book::GangHooks{
        [&](std::size_t e) { book_screen.verbs.drag_demote_lieutenant(e); },
        [&](std::size_t e) { book_screen.verbs.drag_demote_member(e); },
        [&](std::size_t e) { return clip_portrait(e); }, &msg_reader.inbox,
        [&](std::size_t e) { book_screen.verbs.drag_promote_member(e); }});
    book_screen.chrome.set_report_enabled([&](int t) {
        return ui::book::gang_report_enabled(book_screen.context(), book_screen.gang.inbox(), t);
    });
    book_screen.lawyer.set_portrait([&](std::size_t e) { return clip_portrait(e); });
    book_screen.diplomacy.set_portrait([&](std::size_t e) { return clip_portrait(e); });
    // The hoods / personnel buttons 157 / 159 reuse the drag verbs'
    // gates and confirms (0x5EDA60 / 0x67ED30 / 0x5EDC40 / 0x5EDE80).
    book_screen.hire.set_hooks(ui::book::HireHooks{
        [&](std::size_t e) { book_screen.verbs.drag_promote_member(e); },
        [&](std::size_t e) { book_screen.verbs.drag_assign_to_team(e); },
        [&](int r) { book_screen.verbs.drag_hire_as_lieutenant(r); },
        [&](int r) { book_screen.verbs.drag_hire_as_member(r); }});
    // The accountant page's face cache.
    book_screen.accountant.set_hooks(ui::book::AccountantHooks{
        [&](std::size_t e) { return clip_portrait(e); }});
    using ui::Msg;
    using ui::Inbox;

    // ---- the newspaper page (mode 11) — game/ui/newspaper.{h,cpp}
    // (the masthead pick, the front page's lead + the W19-4 photo layout,
    // the six section pages, the page art, the hatless photo cache) over the
    // sim-side rollover digest (core/sim/news_digest.h, World::news_digest()).
    // `news_qa_stage` = the --dump-clipboard newsphotos smoke's staged
    // digest (QA-only; empty in play).
    ui::Newspaper newspaper{app_ctx, wq};
    std::optional<core::NewsDigest> news_qa_stage;
    // The book screen paints the paper through the module above.
    book_screen.set_hooks(ui::book::BookHooks{
        [&](present::Framebuffer& out) {
            newspaper.draw(out, clip.news_tab,
                           news_qa_stage ? *news_qa_stage : world.news_digest(),
                           clip.news_tab >= 1 && clip.news_tab <= 6
                               ? clip.news_sub[static_cast<std::size_t>(
                                     clip.news_tab - 1)]
                               : 0);
        },
        // The card photo's plain click opens the watch window.
        [&](const FrameContext& fc, std::size_t sel_e) {
            watch_windows.open(static_cast<std::uint32_t>(sel_e) + 1,
                               fc.fb.w / kWndScale,
                               fc.fb.h / kWndScale, kWndScale);
            ui_cues.play(ui::UiCue::Click);
            std::printf("[watch] window opened for entity %zu"
                        " (%zu open)\n",
                        sel_e, watch_wins.size());
        }});

    // The Save & Load spread (mode 13: the slot paths + labels, the vault
    // draw, its widgets) — game/ui/book/saveload_page.

    // Headless portrait sheet (--dump-portraits): all heads, variation 0
    // (game/app_dumps).
    if (!cfg.dump_portraits_png.empty() && heads_cat) {
        write_portrait_sheet(*heads_cat, cfg.dump_portraits_png);
        return 0;
    }

    // Headless menu snapshot (--dump-menu [--menu-page P]).
    if (!cfg.dump_menu_png.empty()) {
        // The --menu-page token grammar (game/app_dumps).
        menu.apply_dump_page(parse_menu_dump_page(cfg.menu_page));
        present::Framebuffer mfb;
        mfb.w = cfg.width;
        mfb.h = cfg.height;
        mfb.px.assign(static_cast<std::size_t>(mfb.w) * mfb.h, kMenuBg);
        kWndScale = wnd_tier(mfb.w, mfb.h);   // The live tier
        // The screen over the dump's own target; no pointer (hover off).
        present::Camera mcam;
        Selection msel;
        FrameContext mfc{mfb, mcam, kWndScale, msel};
        menu.layout(mfc);
        menu.hit(mfc, -1.0f, -1.0f);
        menu.draw(mfc);
        const std::vector<std::uint8_t> mrgba = ui::fb_to_rgba(mfb, false);
        if (!util::write_png_rgba(cfg.dump_menu_png, mfb.w, mfb.h, mrgba)) return 1;
        std::printf("[app] dumped menu to %s (%dx%d)\n", cfg.dump_menu_png.c_str(),
                    mfb.w, mfb.h);
        return 0;
    }

    // QA-ONLY: the dump modes' sim pokes (debug_run_ticks, the
    // quick-week rolls, the planning + popup pins) write the world through
    // this alias, never through the UI's const view — no live-session path
    // runs them (each dump returns). The --qa-script simorder / simworks
    // ops left it (game/qa_script -> SimCommands' QA verbs).
    core::World& qa_world = sim_world;

    // Headless clipboard snapshot (--dump-clipboard [--menu-page news]).
    if (!cfg.dump_clipboard_png.empty()) {
        if (cfg.sim_ticks > 0) qa_world.debug_run_ticks(cfg.sim_ticks);
        if (cfg.menu_page == "graphs") {
            // Graphs need weekly history: roll 8 quick weeks.
            qa_world.set_ticks_per_week(100);
            qa_world.scheduler().set_speed_level(0);
            while (world.week() < 8) qa_world.advance(0.001);
        }
        if (cfg.menu_page.rfind("ledger", 0) == 0) {
            // The accountant page shows the finance snapshot: roll six quick
            // weeks so the last rollover has figures.
            qa_world.set_ticks_per_week(100);
            qa_world.scheduler().set_speed_level(0);
            while (world.week() < 6) qa_world.advance(0.001);
        }
        clip_rebuild_roster();
        clip.map_dirty = true;
        if (cfg.menu_page.rfind("news", 0) == 0) {   // news / news1..news6
            clip.news = true;
            if (cfg.menu_page.size() > 4 && cfg.menu_page != "newsphotos")
                clip.news_tab =
                    std::clamp(cfg.menu_page[4] - '0', 0, 6);
        }
        if (cfg.menu_page == "newsphotos") {
            // W19-4 photo-layout smoke (the jobcard staging precedent): a
            // person-led headline (the election-result channel carries the
            // lead photo) + staged casualty ids on the secondary grid, so
            // the dump shows the v2 layout + both photo surfaces without
            // waiting out an organic election/kill window.
            // The staging rides a QA-only copy of the digest (the
            // sim-side feed stays untouched).
            clip.news_tab = 0;
            news_qa_stage = world.news_digest();
            const auto& all = world.entities().all();
            for (std::size_t i = 0; i < all.size(); ++i) {
                const auto& e = all[i];
                if (e.kind == core::EntityKind::Person && e.alive) {
                    news_qa_stage->election_result = 3;   // official seated
                    news_qa_stage->result_person =
                        static_cast<std::uint32_t>(i) + 1;
                    break;
                }
            }
            int staged = 0;
            for (const auto& e : all) {
                if (staged >= 8) break;
                if (e.kind == core::EntityKind::Person && e.gang >= 0 &&
                    e.raw_tag >= 26) {
                    news_qa_stage->dead_faces.push_back(e.id);
                    ++staged;
                }
            }
        }
        if (cfg.menu_page.rfind("ledger", 0) == 0) {
            // The ledger is the accountant page's Finances report
            // (left 7 + right 7, report 719 lit).
            clip.left_mode = BookLeft::Accountant;
            clip.right_mode = BookRight::Ledger;
            clip.acct_report = 0;
            clip.acct_fin = true;
        }
        // views: the accountant page (7,2) — "accountant" (Reports
        // column), "acctorders" (Orders column), "accttax" (Tax Evasion
        // panel), "acctaudit" (Audit panel over the first lieutenant as the
        // acct+0xF4 stand-in — nothing in play writes it yet).
        if (cfg.menu_page.rfind("acc", 0) == 0) {
            clip.left_mode = BookLeft::Accountant;
            clip.right_mode = BookRight::Map;
            if (cfg.menu_page == "acctorders")
                clip.acct_strip = ui::book::BookState::kAcctStripOrders;
            if (cfg.menu_page == "accttax") {
                clip.acct_report = 3;
                clip.acct_tax = true;
            }
            if (cfg.menu_page == "acctaudit") {
                const auto& all = world.entities().all();
                for (std::size_t i = 0; i < all.size(); ++i)
                    if (all[i].alive && all[i].raw_tag == 28 &&
                        static_cast<int>(all[i].gang) == human_gang_idx(world)) {
                        clip.acct_audit_l = i;
                        break;
                    }
                clip.acct_report = 4;
                clip.acct_audit = true;
            }
        }
        if (cfg.menu_page == "citymap") {   // the (2,2) full-spread map
            clip.left_mode = BookLeft::Map;
            clip.right_mode = BookRight::Map;
        }
        if (cfg.menu_page == "objectives")
            clip.left_mode = BookLeft::Objectives;
        // "lawyer" = setMode(8,2) when a lawyer is retained (the
        // 0x414BA0 guard keeps 8 otherwise); "lawyer_wanted" / "_crimes" /
        // "_legal" open the Most Wanted / Crimes / Legal Proceedings reports.
        if (cfg.menu_page.rfind("lawyer", 0) == 0) {
            clip.left_mode = BookLeft::Lawyer;
            clip.right_mode = ui::book::lawyer_retained(world)
                                  ? BookRight::Map
                                  : BookRight::Court;
            if (cfg.menu_page == "lawyer_orders") {   // smoke
                clip.law_orders = true;
                clip.law_order = 0;
                clip.law_pick = 1;
            }
            if (cfg.menu_page == "lawyer_wanted") {
                clip.law_report = ui::book::kLawRepMostWanted;
                clip.right_mode = BookRight::Court;
            }
            if (cfg.menu_page == "lawyer_crimes")
                clip.law_report = ui::book::kLawRepCrimes;
            if (cfg.menu_page == "lawyer_legal")
                clip.law_report = ui::book::kLawRepLegal;
        }
        if (cfg.menu_page == "saveload") clip.saveload = true;
        // The Game Options view's sub-panels:
        // "optsave" / "optquit" / "optvolume" / "optcd" / "optobjectives".
        if (cfg.menu_page.rfind("opt", 0) == 0) {
            clip.saveload = true;
            clip.left_mode = BookLeft::SaveLoad;
            clip.right_mode = BookRight::SaveLoad;
            ui::book::OptionsState& o = clip.opt;
            if (cfg.menu_page == "optsave") {
                o.panel = ui::book::OptPanel::SlotList;
                o.slot_mode = 4;
                clip.slot_sel = 2;
            } else if (cfg.menu_page == "optquit") {
                o.panel = ui::book::OptPanel::Quit;
            } else if (cfg.menu_page == "optvolume") {
                o.panel = ui::book::OptPanel::Volume;
            } else if (cfg.menu_page == "optcd") {
                o.panel = ui::book::OptPanel::Cd;
                const MusicDirector jb;   // the registry-default jukebox
                cd_panel_open(jb, o.cd);
                cd_panel_frame(jb, o.cd);
            } else if (cfg.menu_page == "optobjectives") {
                o.objectives = true;
            }
        }
        // "hire" / "personnel" = the market (right 6), "hoods" =
        // the pool page (right 5).
        if (cfg.menu_page == "hire" || cfg.menu_page == "personnel")
            clip.right_mode = BookRight::Personnel;
        if (cfg.menu_page == "hoods") clip.right_mode = BookRight::Hoods;
        // "resources" = the Weapons bookmark's entry (741
        // -> 0x531030), "vehicles" = the Vehicles one (740 -> 0x5312D0), the
        // (10,10) spread; "_bm" / "_shop" open the two shop sections.
        if (cfg.menu_page.rfind("resources", 0) == 0 ||
            cfg.menu_page.rfind("vehicles", 0) == 0) {
            const bool veh = cfg.menu_page.rfind("vehicles", 0) == 0;
            clip.left_mode = BookLeft::Resources;
            clip.right_mode = BookRight::Resources;
            clip.res_section =
                veh ? ui::book::BookState::kResSectionVehicles
                    : ui::book::BookState::kResSectionWeapons;
            clip.res_view = veh ? ui::book::kResVehiclePool
                                : ui::book::kResWeaponPool;
            if (cfg.menu_page == "resources_bm")
                clip.res_view = ui::book::kResBlackMarket;
            if (cfg.menu_page == "vehicles_shop")
                clip.res_view = ui::book::kResVehiclePurchase;
        }
        if (cfg.menu_page == "graphs") {
            clip.left_mode = BookLeft::Graphs;   // W-C: the graphs SPREAD
            clip.right_mode = BookRight::Graphs;
        }
        if (cfg.menu_page.rfind("diplomacy", 0) == 0) clip.right_mode = BookRight::Diplomacy;
        if (cfg.menu_page.rfind("diplomacy", 0) == 0) clip.left_mode = BookLeft::Diplomacy;
        if (cfg.menu_page == "diplomacy_gang") {   // smoke
            clip.dip_gang = 1;
            clip.dip_card = 0;
        }
        if (cfg.menu_page == "diplomacy_snitch") {
            clip.dip_gang = -1;
            clip.dip_snitch = 0;
            clip.dip_offer = 1;
        }
        if (cfg.menu_page.rfind("orders", 0) == 0) {
            // "orders" / "orders3" (category tab 0..3) — the gang-page
            // book with the right-page verb strip (map page hosts it).
            clip.book_open = true;
            if (cfg.menu_page.size() > 6)
                clip.book_cat = std::clamp(cfg.menu_page[6] - '0', 0, 3);
        }
        if (cfg.menu_page.rfind("report", 0) == 0 && cfg.menu_page.size() == 7)
            clip.report_tab = cfg.menu_page[6] - '0';   // smoke: report0..5
        if (cfg.menu_page == "teamrows" || cfg.menu_page == "hoodsheet") {
            // smoke: a team under the first tab, its rows and hood sheet.
            auto& ents = qa_world.entities_mutable().all_mutable();
            for (std::size_t m = 1; m < clip.roster.size() && m < 3; ++m)
                ents[clip.roster[m]].crew_leader_index1 =
                    static_cast<std::uint32_t>(clip.roster[0]) + 1;
            if (cfg.menu_page == "hoodsheet" && clip.roster.size() > 1)
                clip.team_sel = clip.roster[1];
        }
        // Smoke tokens: not in the golden list.
        if (cfg.menu_page.rfind("clipb", 0) == 0) {
            const auto& cctx = book_screen.context();
            if (cfg.menu_page == "clipb_kidnap") {
                clip.book_open = true;
                clip.order_pending = static_cast<int>(core::OrderKind::Kidnap);
            }
            if (cfg.menu_page == "clipb_lawyer") {
                clip.left_mode = BookLeft::Lawyer;
                clip.law_orders = true;
                clip.law_order = 0;
            }
            ui::book::clipboard_open(cctx);
            if (cfg.menu_page == "clipb_bld") {
                clip.cb.mode = 1;
                clip.cb.cat = -1;
                ui::book::clipboard_refresh(cctx);
            }
            if (cfg.menu_page == "clipb_gang") {
                clip.cb.cat = 3;
                clip.cb.sub = -1;
                ui::book::clipboard_refresh(cctx);
            }
            if (cfg.menu_page == "clipb_citizens") {
                clip.cb.cat = 7;
                clip.cb.sub = -1;
                ui::book::clipboard_refresh(cctx);
                clip.cb.sel = 2;
            }
        }
        if (cfg.menu_page.rfind("report", 0) == 0 && cfg.menu_page.size() == 7) {
            clip.report_tab = cfg.menu_page[6] - '0';
        }
        // Smoke tokens, not in the golden list: a filled Prisoners card
        // (with the 743 card open, and closed), a walk-out on Deaths, a rival seen on
        // Other Gangs, a failed order with 228 lit, the Accountant's 720 Clipboard.
        if (cfg.menu_page.rfind("b24_", 0) == 0) {
            auto& ents = qa_world.entities_mutable().all_mutable();
            const auto h24 = static_cast<int>(human_gang_slot(world));
            std::size_t rival = SIZE_MAX;
            std::size_t mine = clip.roster.empty() ? SIZE_MAX : clip.roster[0];
            for (std::size_t i = 0; i < ents.size() && rival == SIZE_MAX; ++i)
                if (ents[i].kind == core::EntityKind::Person && ents[i].alive && ents[i].gang >= 0 &&
                    ents[i].gang != h24 && ents[i].raw_tag == 28)
                    rival = i;
            if (cfg.menu_page.rfind("b24_prison", 0) == 0 && rival != SIZE_MAX && mine != SIZE_MAX) {
                core::Abduction ab;
                ab.captor_index1 = static_cast<std::uint32_t>(mine) + 1;
                ab.captive_index1 = static_cast<std::uint32_t>(rival) + 1;
                ab.held = true;
                ents[rival].age_base = 80;   // ten names, five sites
                qa_world.orders().draw_prisoner_told(ab, qa_world.entities_mutable());
                qa_world.orders().abductions_mutable().push_back(ab);
                ents[rival].arrested = true;
                ents[mine].intimidation = 255;
                ents[rival].loyalty = 0;
                clip.report_tab = 4;
                if (cfg.menu_page != "b24_prison") {
                    qa_world.debug_run_weekly_knowledge();
                    const std::size_t ai = qa_world.orders().abductions().size() - 1;
                    if (cfg.menu_page != "b24_prison_talked")
                        cmd.set_prisoner_action({static_cast<std::uint32_t>(ai),
                                                 core::kPrisonerInterrogate,
                                                 static_cast<std::uint32_t>(h24)});
                    if (cfg.menu_page == "b24_prison_place")
                        cmd.set_prisoner_read_cursor(
                            {static_cast<std::uint32_t>(ai),
                             static_cast<std::int32_t>(qa_world.orders().abductions()[ai].told_persons.size())});
                    if (cfg.menu_page == "b24_prison_killed")
                        cmd.set_prisoner_action({static_cast<std::uint32_t>(ai), core::kPrisonerKill,
                                                 static_cast<std::uint32_t>(h24)});
                }
            }
            if (cfg.menu_page == "b24_desert" && clip.roster.size() > 1) {
                core::Entity& e = ents[clip.roster[1]];
                e.deserted_gang = static_cast<std::int8_t>(h24);
                e.gang = -1;
                clip.report_tab = 2;
                clip.report_gang = world.gangs()[static_cast<std::size_t>(h24)].colour_index;
            }
            if (cfg.menu_page == "b24_seen" && rival != SIZE_MAX && mine != SIZE_MAX) {
                qa_world.orders().book_seen_rival(static_cast<std::uint32_t>(mine) + 1,
                                                  static_cast<std::uint32_t>(rival) + 1,
                                                  ents[rival].fine_col, ents[rival].fine_row);
                ents[rival].identity_known_mask |= static_cast<std::uint8_t>(1u << h24);
                clip.report_tab = 3;
                clip.report_gang = world.gangs()[static_cast<std::size_t>(ents[rival].gang)].colour_index;
            }
            // B25: a sighting with its order copy (0x4C9A60 case 20, 0x4ADFD0 L57-77).
            if (cfg.menu_page == "b24_seen_order" && rival != SIZE_MAX && mine != SIZE_MAX) {
                core::SeenRival sr;
                sr.looker_index1 = static_cast<std::uint32_t>(mine) + 1;
                sr.seen_index1 = static_cast<std::uint32_t>(rival) + 1;
                sr.col = ents[rival].fine_col;
                sr.row = ents[rival].fine_row;
                sr.has_order = true;
                sr.kind = core::OrderKind::Recruit;
                sr.dest_col = ents[rival].fine_col;
                sr.dest_row = ents[rival].fine_row;
                qa_world.orders().book_seen_rival(sr);
                ents[rival].identity_known_mask |= static_cast<std::uint8_t>(1u << h24);
                clip.report_tab = 3;
                clip.report_gang = world.gangs()[static_cast<std::size_t>(ents[rival].gang)].colour_index;
            }
            if (cfg.menu_page == "b24_retry" && mine != SIZE_MAX) {
                qa_world.orders().log_order_result(mine, ents[mine], core::OrderKind::KillPerson,
                                                   ents[mine].fine_col, ents[mine].fine_row,
                                                   core::kResultFailed, {},
                                                   rival != SIZE_MAX
                                                       ? static_cast<std::uint32_t>(rival) + 1
                                                       : 0);
                clip.report_tab = 1;
            }
            // B25: the Clipboard's Officials tab on the Mayor (and, with _fbi, the FBI
            // Head), armed with Bribe Officials and the row picked: the job card's rows.
            if (cfg.menu_page.rfind("b24_officials", 0) == 0) {
                clip.left_mode = BookLeft::Lawyer;
                clip.law_orders = true;
                clip.law_order = 0;
                const bool fbi = cfg.menu_page == "b24_officials_fbi";
                clip.law_pick = fbi ? ui::book::kClipOfficialFbiHead : ui::book::kClipOfficialMayor;
                clip.law_pick_ent = SIZE_MAX;
                qa_world.debug_set_official_bribed(fbi ? 1 : 0, static_cast<std::uint8_t>(1u << h24));
                auto cctx = book_screen.context();
                ui::book::clipboard_open(cctx);
                clip.cb.cat = 0;
                clip.cb.sub = fbi ? 2 : 0;
                ui::book::clipboard_refresh(cctx);
            }
            if (cfg.menu_page == "b24_bribes") {
                for (auto& e : ents)
                    if (e.kind == core::EntityKind::Person && e.alive && e.raw_tag == 17) {
                        e.payroll_flags = static_cast<std::uint8_t>(1u << h24);
                        break;
                    }
                clip.left_mode = BookLeft::Accountant;
                clip.acct_report = 1;
                ui::book::clipboard_open_bribed(book_screen.context());
            }
        }
        if (cfg.menu_page == "jobcard") {
            // smoke: the orders book with a staged violent card —
            // the job-card option chips, MEN spinner and risk readout.
            clip.book_open = true;
            clip.book_cat = 3;
            clip.order_pending =
                static_cast<int>(core::OrderKind::BombBusiness);
            clip.target_staged = true;
            clip.target_fc = 50;
            clip.target_fr = 50;
            clip.opt_priority = true;
            clip.opt_private = true;
            clip.opt_crew = 3;
        }
        if (cfg.menu_page.rfind("planning", 0) == 0) {
            // PRE-WEEK PLANNING dump ("planning" = orders book open,
            // "planning0" = book closed / squad-plate list; "planningN"
            // N=1..9 = book open with N orders per member - the R2-P3-2
            // row-berth matrix needs 1 / 2 / full-page counts): force the
            // halt, book a demo plan for the first two roster members,
            // open the gang page so the plan rows + roster badges + the
            // begin-week gate render.
            int per_member = 2;
            if (cfg.menu_page.size() > 8 && cfg.menu_page != "planning0")
                per_member =
                    std::clamp(cfg.menu_page[8] - '0', 1, 9);
            qa_world.set_planning_enabled(true);
            qa_world.enter_planning();
            const int hgi = human_gang_idx(world);
            if (hgi >= 0) {
                const std::size_t hg = static_cast<std::size_t>(hgi);
                const auto& all = world.entities().all();
                for (std::size_t m = 0; m < clip.roster.size() && m < 2;
                     ++m) {
                    const core::Entity& e = all[clip.roster[m]];
                    for (int k = 0; k < per_member; ++k) {
                        core::Order o;
                        o.kind = k % 2 == 0
                                     ? core::OrderKind::CollectProtection
                                     : core::OrderKind::GoTo;
                        o.dest_col = e.fine_col;
                        o.dest_row = e.fine_row;
                        qa_world.plan_append(hg, clip.roster[m], o);
                    }
                }
            }
            clip.open = true;
            clip.left_mode = BookLeft::Gang;
            clip.book_open = cfg.menu_page != "planning0";
            clip.order_status = "Planned: Go to";
        }
        present::Framebuffer cfb;
        cfb.w = cfg.width;
        cfb.h = cfg.height;
        cfb.px.assign(static_cast<std::size_t>(cfb.w) * cfb.h, kBg);
        kWndScale = wnd_tier(cfb.w, cfb.h);   // The live tier
        // The book screen over the dump's own target; no pointer.
        present::Camera ccam;
        Selection csel;
        FrameContext cfc{cfb, ccam, kWndScale, csel};
        book_screen.set_pointer(-1.0f, -1.0f);
        book_screen.draw(cfc);
        const std::vector<std::uint8_t> crgba = ui::fb_to_rgba(cfb, false);
        if (!util::write_png_rgba(cfg.dump_clipboard_png, cfb.w, cfb.h, crgba))
            return 1;
        std::printf("[app] dumped clipboard to %s (%dx%d)\n",
                    cfg.dump_clipboard_png.c_str(), cfb.w, cfb.h);
        return 0;
    }

    // Debug: render ONE frame exactly like the interactive loop would (same
    // camera default, same culling) and write it to a PNG. No window needed.
    if (!cfg.dump_png.empty()) {
        if (cfg.sim_ticks > 0) {
            qa_world.debug_run_ticks(cfg.sim_ticks);
            std::printf("[app] ran %d sim ticks before dump\n", cfg.sim_ticks);
        }
        present::Framebuffer dfb;
        dfb.w = cfg.width;
        dfb.h = cfg.height;
        dfb.px.assign(static_cast<std::size_t>(dfb.w) * dfb.h, kBg);
        // UX8-03: dumps pick the same chrome tier the live frame would.
        kWndScale = wnd_tier(dfb.w, dfb.h);
        present::Camera dcam;
        dcam.set_focus((minx + maxx) * 0.5f, (miny + maxy) * 0.5f);
        if (cfg.focus_col >= 0 && cfg.focus_row >= 0) {
            // The cell's diamond centre.
            float vx = 0.0f, vy = 0.0f;
            present::IsoView::cell_centre_view(cfg.focus_col, cfg.focus_row,
                                               vx, vy);
            dcam.set_focus(vx, vy);
        }
        if (cfg.dump_zoom != 1.0f) dcam.set_zoom(cfg.dump_zoom);
        // The frame dumps keep their explicit switch (--cutaway); the live
        // session starts with it ON.
        view_ptr->set_cutaway(cfg.dump_cutaway);
        // R-01/R-03/R-04: signal phases + train/tram followers step on the
        // sim clock in dumps exactly like the interactive frame.
        // debug_run_ticks does not advance the scheduler clock, so the
        // requested tick count joins it (the goc_render_scene convention).
        view_ptr->set_anim_time(static_cast<std::uint64_t>(
                                    std::max(0, cfg.sim_ticks)) +
                                world.sim_ticks());
        view_ptr->render(dfb, dcam);
        view_ptr->render_entities(dfb, dcam, world.entities());
        // --no-hud (QA P2e): pure city render - skip the clock and the
        // pinned sample popup. (the interactive frame's chrome is the
        // retail set - the clock - so the dump draws no week strip, gang
        // panel or minimap either.)
        if (!cfg.no_hud) {
            Selection dump_none;   // the clock reads no selection
            FrameContext dfc{dfb, dcam, kWndScale, dump_none};
            clock_window.draw(dfc);
            if (econ) {
                Selection dsel;
                const core::CityGrid& g = *world.grid();
                if (cfg.popup_col >= 0 && cfg.popup_row >= 0) {
                    // Popup QA: pin the popup to a requested cell, optionally
                    // stamping a racket binding for the display-state shot
                    // (QA-ONLY dump pins: the grid is written through
                    // qa_world's grid — World has no non-const accessor).
                    if (cfg.popup_racket_gang >= 0) {
                        const core::Cell* c =
                            g.at(static_cast<std::uint32_t>(cfg.popup_col),
                                 static_cast<std::uint32_t>(cfg.popup_row));
                        const core::Cell* m =
                            c ? game::resolve_master(g, *c) : nullptr;
                        core::Cell* mut =
                            m ? const_cast<core::CityGrid*>(qa_world.grid())
                                    ->at_mutable(
                                    m->fine_col, m->fine_row)
                              : nullptr;
                        if (mut) {
                            mut->racket_gang = static_cast<std::int8_t>(
                                cfg.popup_racket_gang);
                            mut->racket_level = static_cast<std::uint8_t>(
                                std::clamp(cfg.popup_racket_level, 0, 4));
                            int prot = 20;
                            if (world.econ_state() &&
                                mut->biz_kind <
                                    world.econ_state()->records.size())
                                prot = world.econ_state()
                                           ->records[mut->biz_kind]
                                           .protection;
                            mut->biz_prot_demand = static_cast<std::uint32_t>(
                                prot * mut->racket_level / 2);
                        }
                    }
                    auto info = make_cell_info(g, *econ, cfg.popup_col,
                                               cfg.popup_row,
                                               world.economy());
                    if (info) {
                        biz_popup.attach_owner(*info, cfg.popup_col, cfg.popup_row);
                        dsel.active = true;
                        dsel.fc = cfg.popup_col;
                        dsel.fr = cfg.popup_row;
                        dsel.info = *info;
                        dsel.location = world.location_text(cfg.popup_col,
                                                            cfg.popup_row);
                        if (cfg.popup_rate) {
                            // Wage-page pin: mode 4 needs OUR manager
                            // occupying — stamp the human gang's first live
                            // person as the runner for the display shot.
                            const core::Cell* c2 = g.at(
                                static_cast<std::uint32_t>(cfg.popup_col),
                                static_cast<std::uint32_t>(cfg.popup_row));
                            const core::Cell* m2 =
                                c2 ? game::resolve_master(g, *c2) : nullptr;
                            core::Cell* mut2 =
                                m2 ? const_cast<core::CityGrid*>(
                                         qa_world.grid())
                                         ->at_mutable(m2->fine_col,
                                                     m2->fine_row)
                                   : nullptr;
                            const int hg = human_gang_idx(world);
                            const auto& all_p = world.entities().all();
                            std::size_t mgr = SIZE_MAX;
                            for (std::size_t i = 0;
                                 i < all_p.size() && mgr == SIZE_MAX; ++i)
                                if (all_p[i].kind ==
                                        core::EntityKind::Person &&
                                    all_p[i].alive && all_p[i].gang == hg)
                                    mgr = i;
                            if (mut2 && mgr != SIZE_MAX) {
                                mut2->runner_gang =
                                    static_cast<std::int8_t>(hg);
                                mut2->runner_entity =
                                    static_cast<std::uint32_t>(mgr + 1);
                                biz.mode = 4;
                                const std::uint16_t w0 = all_p[mgr].wage;
                                biz.wage = std::clamp<int>(
                                    w0 > 0 ? w0 : 24, 1, 999);
                            }
                        }
                    }
                } else {
                    // Sample selection: first business cell near map centre.
                    const int cfc = static_cast<int>(g.fine_width()) / 2;
                    const int cfr = static_cast<int>(g.fine_height()) / 2;
                    for (int r = 0; r < 40 && !dsel.active; ++r) {
                        for (int dc = -r; dc <= r && !dsel.active; ++dc) {
                            for (int dr = -r; dr <= r && !dsel.active; ++dr) {
                                auto info = make_cell_info(g, *econ, cfc + dc,
                                                           cfr + dr,
                                                           world.economy());
                                if (info && info->is_business) {
                                    biz_popup.attach_owner(*info, cfc + dc, cfr + dr);
                                    dsel.active = true;
                                    dsel.fc = cfc + dc;
                                    dsel.fr = cfr + dr;
                                    dsel.info = *info;
                                    dsel.location = world.location_text(
                                        cfc + dc, cfr + dr);
                                }
                            }
                        }
                    }
                }
                FrameContext dpc{dfb, dcam, kWndScale, dsel};
                biz_popup.draw(dpc);
            }
        }
        const std::vector<std::uint8_t> drgba = ui::fb_to_rgba(dfb, false);
        if (!util::write_png_rgba(cfg.dump_png, dfb.w, dfb.h, drgba)) {
            std::fprintf(stderr, "[app] dump-frame write failed\n");
            return 1;
        }
        std::printf("[app] dumped frame to %s (%dx%d)\n", cfg.dump_png.c_str(), dfb.w, dfb.h);
        return 0;
    }

    platform::WindowConfig wc;
    wc.title = DisplayModes::window_title();
    wc.width = cfg.width;
    wc.height = cfg.height;
    // Restore the persisted window size (options-page Screen Resolution).
    // DEFAULT_SCREENRES is the retail key (width tiers 640/800/1024) so an
    // imported registry preference maps to its retail pair via the height
    // fallback; the recode-new DEFAULT_SCREENRESH completes modern sizes.
    // Explicit --width/--height wins (the QA/scripting surface stays
    // deterministic); the 640x480 floor matches set_minimum_size below.
    DisplayModes::restore_size(settings, cfg.size_from_cli, wc.width,
                               wc.height);
    platform::Window window(wc);
    if (!window.valid()) {
        std::fprintf(stderr, "[app] window failed\n");
        return fatal_boot(
            "The game window could not be created (SDL video / renderer "
            "initialisation failed).");
    }
    // Belt-and-braces: keep the resize grip from producing degenerate
    // clients (the original ran a fixed 640x480; every HUD layout assumes at
    // least that). The dot-plot fb clamp covers externally forced sizes.
    window.set_minimum_size(640, 480);
    // (wave-15): apply the persisted SP_VSYNC state (ctor default ON).
    if (!menu_state.opt_vsync) window.set_vsync(false);
    // The options page drives the window (vsync, the resolution cycler, the
    // window-mode toggle) from here on.
    menu.attach_window(window);

    // ---- Screen Resolution machinery (the options-page cycler) ------------
    // How scaled frames reach the window (0 nearest, 1 sharp bilinear,
    // 2 linear, the default: the original reaches a modern panel through a
    // display scaler).
    window.set_present_filter(static_cast<platform::Window::PresentFilter>(
        std::clamp(settings.get_int("PRESENT_FILTER", 2), 0, 2)));
    // game/display_modes (rebuild / the live applies / the boot
    // restore: mode list log, oversize clamp, window-mode restore); the
    // cycler's rebuild + resolution applies live in the menu screen.
    auto apply_window_mode = [&](bool fs) {
        display.apply_window_mode(window, settings, fs);
    };
    display.boot(window, settings, cfg.size_from_cli);

    // Smacker playback (libsmacker): intro/credits/outcome reels. Pass 1
    // pre-decodes the audio track into one buffer; pass 2 streams the video
    // paced by the file's usf. Any click/ESC/Enter skips. Returns false only
    // when the file is missing/unreadable (caller falls through silently).
    const bool videos_enabled = cfg.max_frames == 0 && !window.headless() &&
                                cfg.dump_png.empty() &&
                                cfg.dump_menu_png.empty() &&
                                cfg.dump_clipboard_png.empty() &&
                                cfg.dump_portraits_png.empty();

    // ---- soundtrack (the original CD audio: game/soundtrack — the
    // background decode of Music\1..7.mp3 + the MusicDirector jukebox).
    Soundtrack soundtrack;
    soundtrack.start(vfs, !window.headless() && audio.valid());
    soundtrack.seed(settings);

    // ---- reels (game/reel_player — prep + playback + the env-gated
    // [video] instrumentation; Alt+Enter stays live during a reel).
    ReelPlayer reels(vfs, window, audio, videos_enabled,
                     [&] { apply_window_mode(!win_mode_fs); });
    auto play_video = [&](const std::string& rel) -> bool {
        return reels.play_video(rel);
    };
    if (window.headless()) {
        std::printf("[app] headless build: map extent %dx%d iso px; no display\n",
                    maxx - minx, maxy - miny);
        std::printf("[app] this exe was built WITHOUT SDL3 (CI/tooling build).\n"
                    "[app] to play, run build_sdl\\bin\\RelWithDebInfo\\gangsters.exe"
                    " (or PLAY.cmd in the repo root).\n");
        return 0;
    }

    // Custom cursor set: Sprites.spr frames 8-24 are the shipped cursor bank
    // (contact sheet
    // cursor_sheet.png). Registered as reusable platform cursor slots at 2x
    // for modern DPI; the engine blits frames at mouse+hot, so the SDL
    // hotspot (the pointed-at pixel) is -hot. Contexts wired below (frame
    // tail): fr 8 arrow (widgets/book, wnd_cursor_for_hit 0x735F80 default),
    // fr 9 deny (non-movable title, 0x735F80 hit 402), fr 10 crosshair
    // (window/world client, hit 9 -> 10), fr 11 move arrows (movable title,
    // hit 402 -> 11). Adds the armed-order target frames
    // 21-24 (StreetView_CursorForHit 0x707860: client + mode 0-3 armed ->
    // fr 21+mode) and fr 19, the rotate pivot-pick arm (+0x148). The menu
    // selects slot -1 = the OS arrow (the original front-end used
    // IDC_ARROW, 0x62E520).
    //
    // Fr 25-36 are the animated busy pocket
    // watch. Retail runs a watchdog thread (0x62EED0 @0x62EFB8) that swaps
    // cursor id 25 in when the frame stamp goes stale > 500 ms and advances
    // the phase every 200 ms; same model here — the frames feed the platform
    // StallWatchdog (native cursor twins of the slot art) and every pump()
    // stamps it, so scene loads / big saves show the ticking watch and
    // normal frames never trip it.
    platform::StallWatchdog stall_watchdog;
    if (ui_chrome) {
        for (int fr : {8, 9, 10, 11, 19, 21, 22, 23, 24, 25, 26, 27, 28, 29,
                       30, 31, 32, 33, 34, 35, 36}) {
            if (ui_chrome->size() <= static_cast<std::size_t>(fr)) continue;
            const goc::assets::Sprite& ar = (*ui_chrome)[static_cast<std::size_t>(fr)];
            if (ar.w <= 0 || ar.h <= 0) continue;
            const int cs = 2;
            std::vector<std::uint8_t> cur(static_cast<std::size_t>(ar.w * cs) *
                                          (ar.h * cs) * 4);
            for (int y = 0; y < ar.h * cs; ++y)
                for (int x = 0; x < ar.w * cs; ++x) {
                    const Rgba c =
                        ar.pixels[static_cast<std::size_t>(y / cs) * ar.w + x / cs];
                    const std::size_t o =
                        (static_cast<std::size_t>(y) * ar.w * cs + x) * 4;
                    cur[o + 0] = c.r; cur[o + 1] = c.g;
                    cur[o + 2] = c.b; cur[o + 3] = c.a;
                }
            const int hx = std::clamp(-ar.hotspot_x * cs, 0, ar.w * cs - 1);
            const int hy = std::clamp(-ar.hotspot_y * cs, 0, ar.h * cs - 1);
            window.register_cursor(fr, ar.w * cs, ar.h * cs, cur.data(), hx, hy);
            if (fr >= 25 && fr <= 36)
                stall_watchdog.add_frame(ar.w * cs, ar.h * cs, cur.data(),
                                         hx, hy);
        }
        window.select_cursor(8);   // arrow until the frame loop takes over
    }
    stall_watchdog.start();            // no-op if the watch frames are absent
    window.set_heartbeat(&stall_watchdog);
    int cursor_slot = 8;
    const bool cursor_debug = []() {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_CURSOR_DEBUG");
        return len != 0;
#else
        return std::getenv("GOC_CURSOR_DEBUG") != nullptr;
#endif
    }();
    // The [perf] / [driving] 5-second telemetry rows are a QA
    // instrument (fps + sim/draw cost, the tick profile, the per-window
    // executed-tick count the QA drivers read as the pause oracle, the
    // driver-model assert) — off in release play; GOC_PERF=1 turns them on
    // (*.ps1 set it; lists it).
    const bool perf_log = []() {
#if defined(_MSC_VER)
        char v[8] = {};
        std::size_t len = 0;
        if (getenv_s(&len, v, sizeof(v), "GOC_PERF") != 0 || len == 0)
            return false;
        return v[0] != '\0' && v[0] != '0';
#else
        const char* v = std::getenv("GOC_PERF");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
#endif
    }();

    present::Camera cam;
    cam.set_focus((minx + maxx) * 0.5f, (miny + maxy) * 0.5f);
    if (cfg.focus_col >= 0 && cfg.focus_row >= 0) {
        // QA drivers: start the windowed camera on a known fine cell (the
        // dump path honours these already). Its diamond centre.
        float vx = 0.0f, vy = 0.0f;
        present::IsoView::cell_centre_view(cfg.focus_col, cfg.focus_row, vx,
                                           vy);
        cam.set_focus(vx, vy);
    }
    float zoom = 1.0f;
    cmd.set_speed({0});
    cmd.set_paused({true});  // sim starts when Play is clicked

    // Facade-aware click pick ('s sprite-accurate
    // refinement): now IsoView::pick_cell — the probe runs in the view's
    // RENDER frame so it stays correct under the R7 flipped map (the old
    // in-app lambda probed normal-frame candidates only; view lane hunk,
    // logic unchanged for normal views).
    auto pick_cell = [&](float px, float py, const present::Framebuffer& pfb,
                         const present::Camera& pcam, int& fc, int& fr) -> bool {
        return view_ptr->pick_cell(px, py, pfb, pcam, fc, fr);
    };

    // ---- R-11 page-transition fades ------------
    // game/page_transitions (`transitions`, declared with the menu above —
    // the menu's page swaps need it from construction): the fade ramp, the
    // deferred page swap (run once at black by the frame driver below) and
    // the UX8-04 buffered click — every transition site calls
    // transitions.begin(out_step, swap).

    present::Framebuffer fb;
    // UX8-02: the composed Framebuffer presents DIRECTLY — Rgba's byte
    // layout {r,g,b,a} is exactly the ABGR8888 stream present_frame()
    // uploads, so the old per-frame repack into a second byte buffer was
    // pure memory traffic (profiled at 5.5-6.5 ms/f at 1920x1200, ~24% of
    // the frame). The asserts pin the layout the reinterpret_cast relies
    // on; fade/screenshots operate on the same bytes in place.
    static_assert(sizeof(assets::Rgba) == 4 &&
                      offsetof(assets::Rgba, r) == 0 &&
                      offsetof(assets::Rgba, g) == 1 &&
                      offsetof(assets::Rgba, b) == 2 &&
                      offsetof(assets::Rgba, a) == 3,
                  "present_frame passes Framebuffer::px as raw RGBA bytes");
    const auto fb_bytes = [&fb]() -> std::uint8_t* {
        return reinterpret_cast<std::uint8_t*>(fb.px.data());
    };
    AppState state = AppState::Menu;
    if (cfg.autoplay) {   // QA shortcut: the scene is already loaded
        state = AppState::Playing;
        session_live = true;
        cmd.set_paused({false});
        if (cfg.speed_level > 0)   // QA: start fast-forwarded (--speed 0..4)
            cmd.set_speed({std::clamp(cfg.speed_level, 0, 4)});
        // The roster selection exists from frame 0 (the §5.5 ring + the
        // armed-order selection both read it; interactive
        // sessions built it lazily on the first book open).
        clip_rebuild_roster();
        // Banner names the LOADED scene (scene_name tracks the world;
        // cfg.scene printed the default stem on --new-game boots).
        std::printf("[menu] PLAY -> %s (autoplay, speed level %d)\n",
                    scene_name.c_str(), world.scheduler().speed_level());
    }
    Selection sel;
    // ---- armed-order target modes + rotate glide ----------
    // ONE PickMode variant (game/pick_mode.h): Armed = street-view
    // +0x1E0 (0 kill / 1 assault / 2 tail / 3 move-to-cell; mode 4 stop
    // never persists — End issues immediately and auto-disarms, per §2.2),
    // Rotate = +0x148 (the strip-108 arm; F is the recode binding), Glide =
    // the 0x707EB0 flight. Retail keeps separate flags but its cursor/click
    // chains only ever service one, so arming one drops the other — the
    // variant makes that exclusivity structural.
    PickMode pick;
    // (the table + cursor ride StreetScreen::kCheatHanson /
    // cheat_pos.)
    // Rotate glide state (0x707EB0) = PickGlide: scroll target
    // +0x120/+0x124 (world px, x quantised &~3), glide-active +0x144 (the
    // variant holding PickGlide), pending-flip +0x140. The working point
    // glides in INTs (retail scroll coords) at the retail per-present
    // cadence — a 60 Hz accumulator, dt-scaled so high-refresh displays keep
    // the retail speed. Input is modal during flight (dword_7B3B7C);
    // numpad-5 aborts glide+flip (DIK 0x4C), Esc = recode ergonomic twin.
    // Plan-view tooltip chip (planview_click 0x754420 / tooltip 0x754570):
    // the first click on a cell shows a name chip anchored above the click
    // point for 4 s; a second click on the same cell — or on the chip
    // itself, which acts as a button — opens the info window.
    // game/ui/street_overlays.{h,cpp} paints it; the street click arms and
    // fires it through the historical `chip` state.
    ui::TooltipChip chip_window{app_assets};
    auto& chip = chip_window.state;
    // The recode-only centre notice banner (`week_banner`)
    // is gone with the WEEK/SPEED bar it was drawn in. Each notice either
    // rides its retail channel (the armed / pivot cursors, the reader's
    // Weekly report message + the week-end interstitial) or was dropped
    // where retail shows nothing - the cues and the [armed] / [rotate] /
    // [save] / [load] / [autosave] log lines stay. The second-
    // instance warning keeps its main.cpp log line.
    // The weekly rotating autosave failed SILENTLY when the saves
    // dir went unwritable mid-session (the rollover writer had no failure
    // arm - the crash-recovery rotation just stopped). Streak latch: the
    // invalid cue fires on the FIRST failed rollover only (state-change
    // gating, so a permanently read-only dir doesn't re-cue every week);
    // every failed week still logs, and any success resets the latch.
    // (Retail Autosave_WeeklySave 0x7041E0 returns the writer's result
    // and shows nothing - no notice is drawn.)
    // (the streak latch is SessionTick::autosave_fail_streak.)

    // The telegram arrival toast + the UX10-01(c) scout-reveal toast + the
    // reader window — game/ui/msg_reader.{h,cpp} (Screens for the
    // window stack over the one inbox model). run() keeps the historical
    // names for the reveal state the flip drain writes.
    ui::RevealToast reveal_toast{inbox, app_assets};
    auto& reveal_toast_t = reveal_toast.t;
    auto& reveal_toast_text = reveal_toast.text;
    // ---- week-ended interstitial (factory type 18, ctor 0x43DCE0 / update
    // 0x43DE20) — game/ui/street_overlays.{h,cpp}. Spawned at the
    // rollover; RETURN / the OK widget (408) / the autoplay auto-advance
    // open the management book on the newspaper; ESC does nothing
    // (0x43DE20 has no street exit).
    ui::WeekEndWindow week_end_window{app_assets};
    auto& week_end = week_end_window.state;
    // Week-end newspaper presentation (P2-4): the original's rollover
    // chain is WeekEndedPanel OK/RETURN -> clipboard open 0x738AA0 ->
    // Hud_enterNewspaperView setMode(11,11). The recode presents the news
    // front page
    // directly at the boundary (the interstitial's auto-advance path).
    // (SETTLED live): retail holds the sim on the
    // week-complete latch city+0x16E8 from "Week N has ended" through the
    // paper and the planning book until "Begin the Working Week" clears it
    // (0x738C50); the UI flag +0x14E4 is only the Pause toggle. The recode's
    // halt is the Planning phase below (planning on whenever the paper
    // auto-presents and the session is not autoplay). Live play only:
    // never in --frames smokes or headless runs (dump modes exit earlier).
    // (--shot-after soak runs keep the city visible: no auto paper.)
    const bool auto_present_news =
        mgmt_ok && cfg.max_frames == 0 && !window.headless() &&
        cfg.shot_after == 0;
    // PRE-WEEK PLANNING policy (week_plan.h): interactive sessions halt
    // into the planning phase at each weekly rollover; autoplay/QA soaks
    // keep the continuous flow (the attract-mode analog).
    cmd.set_planning_enabled({auto_present_news && !cfg.autoplay});
    // Close the book back to the city with the §1.3 player-HQ scroll.
    auto close_clipboard_home = [&]() {
        clip.open = false;
        clip.news = false;
        clip.news_auto = false;
        clip.saveload = false;
        // A book CLOSE tears the pending map-order down like a page switch
        // (0x5B1B60(0)) — the wave-22 Esc/right-click ladder
        // disarms before it ever closes, but the TAB toggle skipped the
        // ladder and leaked the armed deny state (job card + deny hover)
        // into the next book open (the stuck-cursor report's sticky half).
        ui::book::drop_job_card(clip);   // The preferred person too
        clip.target_victim = SIZE_MAX;
        clip.order_status.clear();
        clip.map_dirty = true;
        // Leaving the Organizer shuts the Clipboard
        // (0x5E4500 exit state 7 -> 0x50ED00(0)); its search box would
        // otherwise still hold the keyboard at the next week's book.
        ui::book::clipboard_close(book_screen.context());
        // Reopen lands on a book page, not the paper/vault (mode 11/13
        // never persists across a close — the +284/+288 stash skips them).
        if (clip.left_mode == BookLeft::News ||
            clip.left_mode == BookLeft::SaveLoad)
            clip.left_mode = clip.prev_left;
        if (clip.right_mode == BookRight::Blank ||
            clip.right_mode == BookRight::News ||
            clip.right_mode == BookRight::SaveLoad)
            clip.right_mode = clip.prev_right;
        for (const core::GangDef& g : world.gangs())
            if (g.human && g.hq_col >= 0) {
                // The HQ cell's diamond centre.
                float vx = 0.0f, vy = 0.0f;
                present::IsoView::cell_centre_view(g.hq_col, g.hq_row, vx, vy);
                cam.set_focus(vx, vy);
                break;
            }
        // The retail confirm dialog is owned by the spread that raised it —
        // a book close tears any pending confirm down with it.
        book_confirm = BookConfirm{};
    };
    // The auto paper's Esc dismisses to the city through it.
    book_screen.set_close_home(close_clipboard_home);
    // The paper's exits to the city (game/ui/book/news_page).
    book_screen.news.set_hooks(
        ui::book::NewsHooks{[&]() { close_clipboard_home(); },
                            // The tab disable + the pager.
                            [&](int tab) {
                                return static_cast<int>(
                                    newspaper
                                        .section_pages(
                                            tab, news_qa_stage
                                                     ? *news_qa_stage
                                                     : world.news_digest())
                                        .size());
                            }});
    // ---- the explicit start-the-week action -------------------
    // Retail gates the planning->working transition behind the modal "Begin
    // the Working Week?" prompt (UI_ShowBeginWorkingWeekDialog 0x5EE370,
    // titled "Week %i" — "Week %i of %i" in the type-3 power campaign — with
    // week# city+0x2594 printed +1). The week-cycle FSM (mgmt+0x4298,
    // answers/coverage_06_10): the GO/exit commands request the week start
    // (state 4), the dialog waits (state 3), and ONLY the confirm callback
    // 0x5EE440 commits it (state 5 -> run the week). The dialog is a type-14
    // two-option window — the recode's book_confirm IS that family (§1.4), so
    // both begin-week controls raise it over the management book.
    auto begin_week_commit = [&]() {
        cmd.begin_working_week();
        ui::book::drop_job_card(clip);
        clip.order_status.clear();
        close_clipboard_home();
        ui_cues.play(ui::UiCue::Click);
    };
    auto open_begin_week_confirm = [&]() {
        if (!world.planning()) return;
        if (!clip.open) {
            // The prompt rides the management screen (retail: the dialog is
            // a mgmt-owned window; the view-side GO commands route into the
            // same FSM) — a world-side request opens the book under it.
            clip.open = true;
            week_end.active = false;
            week_end.ok = false;
            clip_set_pages(BookLeft::Restore, BookRight::Restore);
            clip_rebuild_roster();
            ui::book::team_line_drop(clip);   // UI-TEAMNAME: a new store, no commit
            ui::book::pay_clip_drop(clip);    // UI-PAYCLIP: likewise
            clip.map_dirty = true;
        }
        char t[96];
        if (world.victory().type == 3 && world.victory().target_weeks > 0)
            std::snprintf(t, sizeof(t),
                          "Week %u of %d. Begin the Working Week?",
                          world.week() + 1, world.victory().target_weeks);
        else
            std::snprintf(t, sizeof(t), "Week %u. Begin the Working Week?",
                          world.week() + 1);
        book_confirm.active = true;
        book_confirm.text = t;
        book_confirm.on_yes = begin_week_commit;
        ui_cues.play(ui::UiCue::Click);
    };
    // The spread chrome's shell services (the drag ghost's face
    // cache, the planning curl's begin-week confirm).
    book_screen.chrome.set_hooks(ui::book::ChromeHooks{
        [&](std::uint32_t seed) { return cached_portrait(seed); },
        [&]() { open_begin_week_confirm(); }});
    // PRE-WEEK PLANNING plaque (world layer, top-centre) — game/ui/
    // street_overlays.{h,cpp}. The bracketed begin-week hotspot is a view-
    // side GO command: it requests the week start (retail FSM state 4) and
    // raises the "Begin the Working Week?" confirm over the management book
    // (wave-11 R1); the plaque hides under the book and the interstitial.
    ui::PlanningPlaque planning_plaque{world, app_assets, clip.open, week_end,
                                       [&] { open_begin_week_confirm(); }};
    // The street view's floating windows as ONE stack (game/ui/
    // window_stack.h), walked in today's three orders — the click routing,
    // the cursor ladder, the paint — preserved exactly.
    // The street view's icon strip — retail window type 2's
    // STYLE-1 strip (WindowIcons fr 0, ids 100..111; game/ui/
    // world_strip.h). Live slots: 100 Pause
    // (Game_TogglePause 0x46AF90 -> the scheduler pause, the P/Space keys'
    // command), 101 Help (the shared '?' latch), 105 Center on
    // Headquarters (0x709380 'i': vtable+0x74 on the local gang's HQ tile
    // — the recode centres immediately, the book-close HQ focus formula),
    // 108 Flip Screen (the +0x148 rotate arm, F's twin) and 109 Remove
    // Buildings (map+0x984). The other slots are documented no-ops.
    // The ROOFTOP VIEW (retail window type 1; game/ui/
    // rooftop_window.h). The views are exclusive full-screen windows: the
    // street's 103 / Space open it on the street camera's world point
    // (0x707B80 -> 0x754180 mode 1, the footprint flash); its Space / a
    // 104-armed footprint click reopen the Street view (0x754E30 L184-207 /
    // 0x753FD0). The strip restyles with the view (style 1 <-> 2).
    ui::RooftopWindow rooftop{app_assets};
    ui::WorldStripWindow* world_strip_ptr = nullptr;   // bound below
    // The quit dialog behind the close box (0x738EB0).
    ui::QuitDialogWindow quit_dialog{app_assets};
    int title_fc = -1, title_fr = -1;   // the cell the title was last asked for
    const present::IsoView* rooftop_owner = nullptr;   // the session's view
    const auto street_word = [&]() -> unsigned {
        return view_ptr->overlay_layers() |
               (view_ptr->territory_overlay() ? 0x800u : 0u);
    };
    const auto open_rooftop = [&]() {
        if (!world.grid() || !view_ptr) return;
        int wx = 0, wy = 0;
        ui::RooftopWindow::focus_to_world(cam.x(), cam.y(), wx, wy);
        rooftop.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, true);
        // 0x707B80 L76-85: the layer word carries over ({1, mask & ~0x128}
        // + the 8/0x20/0x100 re-toggles = the whole word).
        rooftop.layers = street_word();
        rooftop_owner = view_ptr.get();
        if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::Rooftop);
    };
    const auto close_rooftop = [&](int wx, int wy) {
        float fx = 0.0f, fy = 0.0f;
        ui::RooftopWindow::world_to_focus(wx, wy, fx, fy);
        cam.set_focus(fx, fy);
        rooftop.close();
        rooftop_owner = nullptr;
        if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::Street);
    };
    // 102: the CITY PLAN (retail window type 0; game/ui/
    // city_plan_window.h). The street's 102 opens it on the street camera's
    // world point (0x707B80 L34-59 -> 0x4EBB10 mode 1), the Rooftop's 102
    // on the Rooftop's view centre (0x753DD0 L52-76, mode 3), both carrying
    // the layer word; Insert forces 102 in both. On the plan, an armed
    // 103 / 104 footprint press opens the Rooftop / Street view on the
    // footprint centre (0x4EB730, vt+0x74 mode 4: no flash).
    ui::CityPlanWindow city_plan{app_assets};
    const present::IsoView* city_plan_owner = nullptr;
    const auto open_city_plan = [&]() {
        if (!world.grid() || !view_ptr || city_plan.active()) return;
        int wx = 0, wy = 0;
        unsigned word = 0;
        int mode = 1;
        if (rooftop.active()) {
            rooftop.centre_world(fb.w, fb.h, kWndScale, wx, wy);
            word = rooftop.layers;
            mode = 3;
            rooftop.close();
            rooftop_owner = nullptr;
        } else {
            ui::RooftopWindow::focus_to_world(cam.x(), cam.y(), wx, wy);
            word = street_word();
        }
        city_plan.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, mode);
        city_plan.layers = word;
        city_plan_owner = view_ptr.get();
        if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::CityPlan);
    };
    // 0x4EB730: the plan closes and the footprint's view opens on (wx, wy).
    const auto leave_city_plan = [&](bool to_rooftop, int wx, int wy) {
        const unsigned word = city_plan.layers;
        city_plan.close();
        city_plan_owner = nullptr;
        float fx = 0.0f, fy = 0.0f;
        ui::RooftopWindow::world_to_focus(wx, wy, fx, fy);
        cam.set_focus(fx, fy);
        if (to_rooftop && world.grid()) {
            rooftop.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, false);
            rooftop.layers = word;
            rooftop_owner = view_ptr.get();
            if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::Rooftop);
            return;
        }
        if (world_strip_ptr) world_strip_ptr->set_style(ui::StripStyle::Street);
    };
    ui::WorldStripWindow world_strip{
        app_assets,
        ui::StripStyle::Street,
        {[&] { cmd.set_paused({!world.scheduler().paused()}); },
         [&] {
             for (const core::GangDef& g : world.gangs())
                 if (g.human && g.hq_col >= 0) {
                     if (city_plan.active() && world.grid()) {
                         // 0x4EC770 'i': vt+0x74 0x4EBB10 mode 1.
                         city_plan.open(*world.grid(), 96 * g.hq_col + 48,
                                        96 * g.hq_row + 48, fb.w, fb.h,
                                        kWndScale, 1);
                         break;
                     }
                     if (rooftop.active() && world.grid()) {
                         // 0x754E30 105: vt+0x74 0x754180 on the HQ tile.
                         rooftop.open(*world.grid(), 96 * g.hq_col + 48,
                                      96 * g.hq_row + 48, fb.w, fb.h,
                                      kWndScale, true);
                         break;
                     }
                     // The HQ cell's diamond centre, the street twin of
                     // the 96 * hq + 48 above.
                     float vx = 0.0f, vy = 0.0f;
                     present::IsoView::cell_centre_view(g.hq_col, g.hq_row,
                                                        vx, vy);
                     cam.set_focus(vx, vy);
                     break;
                 }
         },
         // 108-117 -> 0x754960 on the view's layer word: the Rooftop's
         // own word; bit 0x800 of the street word is the territory
         // overlay.
         [&](unsigned mask) {
             if (city_plan.active()) {   // 0x4EBF00 on the plan's word
                 city_plan.layers =
                     ui::WorldStripWindow::toggle_layers(city_plan.layers, mask);
                 return;
             }
             if (rooftop.active()) {
                 rooftop.layers =
                     ui::WorldStripWindow::toggle_layers(rooftop.layers, mask);
                 return;
             }
             const unsigned nw =
                 ui::WorldStripWindow::toggle_layers(street_word(), mask);
             view_ptr->set_territory_overlay((nw & 0x800u) != 0);
             view_ptr->set_overlay_layers(nw & ~0x800u);
         },
         // 108 'l': toggle the rotate arm (the F key's chain);
         // a glide in flight is input-modal (dword_7B3B7C).
         [&] {
             if (gliding(pick)) return;
             const bool now_armed = !rotate_armed(pick);
             if (now_armed)
                 pick = PickRotate{};
             else
                 pick = PickIdle{};
             std::printf("[rotate] %s\n", now_armed ? "armed (strip 108)"
                                                    : "disarmed (strip 108)");
         },
         // 109 'm': toggle map+0x984 (Remove Buildings).
         [&] {
             view_ptr->set_buildings_removed(!view_ptr->buildings_removed());
         },
         // The latched faces (0x7074E0 L43-47 + L130; the Rooftop's
         // 0x756FE0 104/100 + its set filter bits).
         [&](int id) {
             if (city_plan.active()) {   // 0x4EE5B0 L1090-1098
                 if (id == 100) return world.scheduler().paused();
                 if (id == 103)
                     return city_plan.footprint_armed() &&
                            city_plan.footprint_rooftop();
                 if (id == 104)
                     return city_plan.footprint_armed() &&
                            !city_plan.footprint_rooftop();
                 const int m = ui::WorldStripWindow::layer_mask(id);
                 return m > 0 &&
                        (city_plan.layers & static_cast<unsigned>(m)) != 0;
             }
             if (rooftop.active()) {
                 if (id == 100) return world.scheduler().paused();
                 if (id == 104) return rooftop.footprint_armed();
                 const int m = ui::WorldStripWindow::layer_mask(id);
                 return m > 0 && (rooftop.layers & static_cast<unsigned>(m)) != 0;
             }
             switch (id) {
                 case 100: return world.scheduler().paused();
                 case 108: return rotate_armed(pick);
                 case 109: return view_ptr->buildings_removed();
                 default: return false;
             }
         },
         // Street 103 -> the Rooftop; rooftop 104 -> the footprint.
         [&] { open_rooftop(); },
         [&] {
             if (city_plan.active())
                 city_plan.toggle_footprint(false);   // 0x4EB620 104
             else
                 rooftop.toggle_footprint();
         },
         // 102 -> the City Plan; on the plan 103 -> the rooftop
         // footprint (0x4EB620).
         [&] { open_city_plan(); },
         [&] { city_plan.toggle_footprint(true); },
         // 106 / 107 (all three views): raise / open the type-8
         // tagged list; 0x753150 closes every type-6 watch window.
         [&] { watch_windows.open_tag_list(kWndScale); },
         [&] { watch_windows.close_all(); },
         // The message strip 0x482800 (faces) and its presses —
         // 408-411 open the reader on the category (0x482770), 412 toggles
         // Override (0x482930). Reduction: the RMB-hold centring 0x482960
         // stays on Ctrl+F5-F8.
         [&](int slot) { return msg_reader.strip_face(slot); },
         [&](int id) {
             if (id == 412)
                 inbox.mute_all = !inbox.mute_all;
             else
                 msg_reader.open_on_category(id - 408);
             ui_cues.play(ui::UiCue::Click);
         },
         // The close box. The week-ended box holds the modal grab, so
         // retail's press can't reach it while that's up.
         [&] {
             if (!week_end.active) quit_dialog.raise();
         }},
        &help_mode};
    world_strip_ptr = &world_strip;
    // The watch strip's 100 'd' (0x4A97F0) centres the main view on
    // the person (vt+0x74 at 96*cell + sub; the plan / Rooftop mode 2).
    watch_windows.locate = [&](std::uint32_t id1) {
        const auto& all = world.entities().all();
        if (id1 == 0 || id1 > all.size() || !world.grid()) return;
        const core::Entity& e = all[id1 - 1];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        if (city_plan.active()) {
            city_plan.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, 2);
        } else if (rooftop.active()) {
            rooftop.open(*world.grid(), wx, wy, fb.w, fb.h, kWndScale, true);
        } else {
            float fx = 0.0f, fy = 0.0f;
            ui::RooftopWindow::world_to_focus(wx, wy, fx, fy);
            cam.set_focus(fx, fy);
        }
    };
    // The open city's world pass + its input phases.
    ui::StreetScreen street{world, wq, app_assets, rooftop, city_plan};
    {
        ui::StreetHooks sh{open_city_plan, leave_city_plan, open_rooftop,
                           close_rooftop, {}, {}, {}};
        // The clock rect the Order Box steps aside from
        // (dword_7C0020 +0..+12: the berth and Clock.spr fr 48's size,
        // 0x74DE10), at the clock's chrome tier.
        sh.clock_rect = [&]() {
            ui::OrderBox::ClockRect r;
            const auto& cb = app_assets.clock_bank;
            if (clock.x < 0 || !cb || cb->size() <= 48) return r;
            r.x = static_cast<int>(clock.x);
            r.y = static_cast<int>(clock.y);
            r.w = (*cb)[48].w * clock.scale;
            r.h = (*cb)[48].h * clock.scale;
            return r;
        };
        street.set_hooks(std::move(sh));
    }
    // The watch strip's 102..104 (0x4A97F0 'f' / 'g' / 'h' ->
    // entity sub-commands 14 / 15 / 16 through the SimCommands watch verbs).
    watch_windows.strip_cmd = [&](int id, std::size_t man) {
        const int hgi = human_gang_idx(world);
        const StopUnitCmd c{static_cast<std::uint32_t>(hgi < 0 ? 0 : hgi),
                            static_cast<std::uint32_t>(man)};
        ui_cues.play(ui::UiCue::Click);
        if (id == 102) cmd.watch_cancel_order(c);
        else if (id == 103) cmd.watch_wait_continue(c);
        else if (id == 104) cmd.watch_leave_vehicle(c);
    };
    // WATCH-SCATTER: SetTarget / 0x4A8C90's write of the man's +0x84 0x800000.
    watch_windows.scatter_mark = [&](std::size_t man, bool on) {
        const StopUnitCmd c{0, static_cast<std::uint32_t>(man)};
        if (on) cmd.watch_scatter_mark(c);
        else cmd.watch_scatter_clear(c);
    };
    ui::WindowStack overlays;
    overlays.bind(ui::WindowId::Strip, world_strip);
    overlays.bind(ui::WindowId::Quit, quit_dialog);
    overlays.bind(ui::WindowId::WeekEnd, week_end_window);
    overlays.bind(ui::WindowId::Plaque, planning_plaque);
    overlays.bind(ui::WindowId::Watch, watch_windows);
    overlays.bind(ui::WindowId::Reader, msg_reader);
    overlays.bind(ui::WindowId::RevealToast, reveal_toast);
    overlays.bind(ui::WindowId::BizPopup, biz_popup);
    overlays.bind(ui::WindowId::BizTooltip, biz_captions);
    overlays.bind(ui::WindowId::Chip, chip_window);
    overlays.bind(ui::WindowId::Clock, clock_window);
    auto last = std::chrono::steady_clock::now();
    int frames = 0;
    bool running = true;
    bool outcome_reel_played = false;   // one cutscene per latched outcome
    bool hof_scored = false;            // one HoF write per latched outcome
    // city+0x16D4, the session's HoF slot of the local player's
    // record (0x667DA0 @0x66824C writes it only for the gang at city+0x210;
    // -1 at every session build, 0x650EE0 @0x651C4F).
    int session_hof_rank = -1;
    // W19-3: the career id (retail cmd+2084 — the gang ctor's GetTickCount
    // stamp). Rolled once per career at session start, serialized in the
    // GOCS v26 tail, and used as the HoF same-person dedupe key + the
    // record's person-id portrait seed. |1 keeps it nonzero (0 = the
    // core's "unstamped" sentinel, which fresh test boots keep for
    // determinism).
    auto career_roll = []() -> std::uint32_t {
        return static_cast<std::uint32_t>(std::chrono::steady_clock::now()
                                              .time_since_epoch()
                                              .count()) |
               1u;
    };
    // W19-3: HoF_ScoreAndWrite (0x667DA0), ported whole — runs at EVERY
    // weekly rollover per the retail chain (Victory_EvaluateWeekly →
    // score per human-controlled gang → the
    // outcome subcode reads the fresh rank), plus the final game-over
    // pass that folds the outcome bonus in. Four exact 21-entry threshold
    // buckets over the retail composites — live metric + the authored s15
    // baseline (+1236/+1240/+1244), crime = the +1248 base + the LIFETIME
    // +1264/+1268 income accumulators — the humBonus/type-0-loss modifier
    // (hof_outcome_bonus), clamp 0..100; kills = the +1232 base + the
    // session's attributed kills; the record dedupes by career stamp and
    // insert-sorts into the 11 slots (hof_insert), newest personal row
    // highlighted red (dword_80CB94), file rewritten per write exactly
    // like retail.
    auto hof_score_write = [&]() {
        const int hgi = human_gang_idx(world);
        if (hgi < 0) return;
        const std::size_t hg = static_cast<std::size_t>(hgi);
        if (world.career_stamp() == 0)   // belt-and-braces (start paths stamp)
            cmd.set_career_stamp({career_roll()});
        // (app wiring; 3.19): 0x667DA0
        // scores each live metric + its +1236/+1240/+1244 weekly high-water
        // base, reads the wealth metric from the 0x6DD2A0 total-wealth
        // rating (the treasury was a recode substitution), and STORES the
        // raw v58 / v59 / v60 at +4/+8/+12, the gang command's person id
        // (cmd+64) at +80 and the career id (cmd+2084) at +96 — the dedupe
        // key (game/hof.h hof_fill_scored, game/world_queries.h).
        const game::HofLiveMetrics hm = hof_live_metrics(world, hg);
        const int bonus =
            world.outcome() == core::Outcome::None
                ? 0
                : game::hof_outcome_bonus(static_cast<int>(world.outcome()),
                                          world.victory().type);
        game::HofRecord nr;
        game::hof_fill_scored(nr, hm, bonus, command_person_id(world, hg),
                              world.career_stamp());
        nr.first = menu_state.first;
        nr.last = menu_state.last;
        nr.nick = menu_state.nick;
        // Live entry (bit7) + the R6 identity bit0; the identity's ethnic
        // group byte rides the record's +65 (E18 — the record copies
        // the leader identity prefix).
        nr.gender = static_cast<std::uint8_t>(
            0x80 | (menu_state.gender != 0 ? 1 : 0));
        nr.ethnic = static_cast<std::uint8_t>(menu_state.ethnic & 0xFF);
        nr.occupation = 30;   // gang leader
        nr.is_default = false;
        // The leader identity's face bits (the 0x63A550 packing of
        // the stored head + parts — the record copies the identity).
        if (heads_cat && !heads_cat->heads().empty())
            nr.face_bits = menu.face_bits();
        const int slot = game::hof_insert(hof, nr);
        if (slot >= 0) {
            hof_highlight = slot;
            session_hof_rank = slot;   // (+0x16D4)
            if (hof_write(hof))
                std::printf("[hof] week %u: scored %d (blocks %lld+%lld men "
                            "%lld+%lld wealth %lld+%lld crime %lld kills %d "
                            "bonus %d) -> slot %d\n",
                            world.week(), nr.score,
                            static_cast<long long>(hm.blocks),
                            static_cast<long long>(hm.base_blocks),
                            static_cast<long long>(hm.members),
                            static_cast<long long>(hm.base_members),
                            static_cast<long long>(hm.wealth),
                            static_cast<long long>(hm.base_wealth),
                            static_cast<long long>(hm.crime), nr.kills,
                            bonus, slot);
        }
    };
    // Round-8 soak obs-2 (wave-13): the exit stamp is a SCOPE GUARD, not a
    // loop-tail line — a WM_CLOSE consumed inside a reel's pump loop (the
    // game-over reel especially) leaves run() through whatever path the
    // quit translation takes, and harnesses count clean exits by this
    // line. The guard fires on EVERY return from here on.
    struct ExitStamp {
        const int* frames;
        const core::World* w;
        ~ExitStamp() {
            std::printf(
                "[app] exited after %d frame(s); sim week %u, %llu ticks\n",
                *frames, w->week(),
                static_cast<unsigned long long>(w->sim_ticks()));
        }
    } exit_stamp{&frames, &world};

    // Sound events are observed by the SoundEventService inside the Playing
    // branch (order acks/arrivals, kills, arrests, racket flips, loops); the
    // player-issue click sites need no extra hook - the service sees the new
    // order kind on the same frame it is assigned.
    // Rolling frame-time telemetry (printed every 5 s; lag triage).
    double perf_accum = 0.0, perf_worst = 0.0, perf_sim = 0.0, perf_draw = 0.0;
    int perf_frames = 0;

    // R8: the session receives the leader as "F. Last" — the original (and
    // every scenario/save file) composes the first initial + second name
    // ("L. Hothouse"); the full nick form stays a menu/HoF surface. Face
    // bits + gang colour still have no session-side consumer (parity O7) —
    // staged with the core identity model. (Hoisted from the menu branch:
    // the R-11 deferred transitions run these from the at-black window of a
    // later frame, so they cannot be frame-locals.)
    auto leader_name = [&]() -> std::string {
        return leader_initial_name(menu_state.first, menu_state.last);
    };
    // W19-5 restart wrappers: what "PLAY THIS CITY
    // AGAIN" on the outcome screen re-boots — the session's own city,
    // fresh (retail 0x7045F0 re-runs 0x654C50 on the same level). Seeded
    // "new:<seed>" picks replay the same generated map; gocsave sessions
    // restart their UNDERLYING scene (not the save — retail restarts the
    // level, not the snapshot).
    std::string session_restart_pick;
    // The frame driver's sim step + its post-step feeds (game/
    // session_tick): the advance, the weekly rollover chain (stop-all, the
    // HoF re-score, the paper digest, the ledger bank, the rotating
    // autosave, the Weekly report + the interstitial / paper), the
    // sound-event observer and the telegram feed.
    SessionTick session_tick{app_ctx, snd, clip, msg_reader,
                             ui_cues, week_end, scene_name, auto_present_news,
                             hof_score_write, clip_rebuild_roster};
    // ---- ONE session-UI reset ---------------------------------------
    // Every session build replaces the timeline — a menu start (scenario /
    // generated city / native GOCS save), the cold menu Continue, F9 and the
    // book's LOAD plate once the scene was rebuilt, the autoplay boot — so
    // the transient UI bound to the old one dies with it, on EVERY path (the
    // five hand-kept lists had drifted apart). Retail builds the session's
    // presentation from scratch (Level_InitSession 0x72BA90 creates exactly
    // the street view, the clock and the book slot — no watch window, no
    // reader, no pending dialog survives a session build). The camera stays
    // each path's own. These trackers were frame-loop `static`s that
    // survived every session change:
    // (The case trackers — the chime's last-frame count, the "Police open a
    // case" -1-unprimed count — and the autosave streak ride the
    // SessionTick below.)
    double play_seconds = 0.0;   // --shot-after: in-game seconds this session
    bool auto_shot_done = false;
    auto reset_session_ui = [&]() {
        // The book's entity indices and the face cache go with
        // the old store (the Clipboard among them).
        ui::book::reset_session(clip);
        // The sound observer's snapshots are the old store's.
        snd.reset_session();
        // The window list is rebuilt with the session (0x72BA90).
        overlays.reset_order();
        // A session build restarts the command log.
        if (!cmd_log_path.empty()) {
            cmd_log.clear();
            cmd_log.start_hash = replay_state_hash(sim_world);
        }
        sel.active = false;
        chip.active = false;
        reveal_toast_t = 0.0;
        // The street window is rebuilt with the session.
        quit_dialog.close();
        world_strip.state.title.clear();
        title_fc = title_fr = -1;
        // Armed orders / a glide in flight (transient UI).
        pick = PickIdle{};
        // The §1 drag payload + any pending book confirm (captured entity
        // indices of the replaced store).
        drag.clear();
        drag_latch.reset();
        book_confirm = BookConfirm{};
        // R5 obs-1: the Week-Ended interstitial.
        week_end.active = false;
        week_end.ok = false;
        // The telegram inbox + reader window (a fresh boot of the
        // same save starts empty; the world-side feed is transient too).
        inbox = Inbox{};
        // Watch windows bind by store index: on a rebuilt store they would
        // re-bind to whoever now sits there (and the geometry memo with
        // them).
        watch_wins.clear();
        watch_windows.tags.open = false;
        outcome_reel_played = false;
        hof_scored = false;
        session_hof_rank = -1;
        // W19-3: a career without a stamp rolls one (cmd+2084 GetTickCount
        // semantics); a v26 load carried the save's own stamp — keep it so
        // the resumed career keeps updating ITS HoF row.
        if (world.career_stamp() == 0)
            cmd.set_career_stamp({career_roll()});
        // Rebase the newspaper's week digest (core/sim/
        // news_digest.h). F1 (wave-13): the deaths baseline is reconstructed
        // from world state — never the -1 sentinel, which swallowed the
        // first week's death toll; W19-4: a fresh corpse-id set.
        clip.news_auto = false;
        world.rebase_news_digest();
        // The case trackers prime on the new timeline (existing cases are
        // not "fresh"); --shot-after counts this session's play time.
        session_tick.prev_cases = world.justice().open_crimes_against(
            static_cast<int>(human_gang_slot(world)));
        session_tick.ui_prev_cases = -1;
        play_seconds = 0.0;
        auto_shot_done = false;
        // The store was rebuilt: re-derive the book's cached roster rows
        // (the roster selection exists from frame 0 — armed orders + the
        // §5.5 ring read it).
        clip_rebuild_roster();
        ui::book::team_line_drop(clip);   // UI-TEAMNAME: a new store, no commit
        ui::book::pay_clip_drop(clip);    // UI-PAYCLIP: likewise
        clip.map_dirty = true;
    };
    // ---- every session build opens the street view at the HQ -------
    // Retail Level_InitSession 0x72BA90 builds a FRESH type-2 street view at
    // every session build (0x72C1E0: edx = 2 -> 0x407A54 -> ctor 0x706E30),
    // and the ctor seeds the scroll origin from the human gang command's HQ
    // tile (city+528 -> gang+0x2D0/0x2D2 + the sub-pixel bytes)
    // — a load (mode 4) runs the same build, so no saved viewpoint is ever
    // restored. The recode's QoL zoom returns to the default with the new
    // view. Fallback (no human HQ): the map-extent centre. The GOCS SaveView
    // is still written (format unchanged) — and no longer applied.
    auto park_camera_at_hq = [&]() {
        zoom = 1.0f;
        cam.set_zoom(zoom);
        cam.set_focus((minx + maxx) * 0.5f, (miny + maxy) * 0.5f);
        for (const core::GangDef& g : world.gangs())
            if (g.human && g.hq_col >= 0) {
                // 0x706E30 centres (0x737F20) on the map point
                // 96 * hq + the gang's sub bytes (+0x2D4 / +0x2D5); the
                // recode keeps no sub bytes, so the HQ cell's diamond centre
                // (sub 48, 48 - recorded reduction).
                float vx = 0.0f, vy = 0.0f;
                present::IsoView::cell_centre_view(g.hq_col, g.hq_row, vx, vy);
                cam.set_focus(vx, vy);
                break;
            }
    };
    auto start_scene = [&](const std::string& pick) {
        // The world half (Session::start_pick — generated city /
        // native GOCS save / scenario dispatch + the F2 refusal detail).
        // G2B (W5.4 (a)): the Change Details identity reaches a generated city's human
        // command whole (0x6CBE10's named arm), not only as the "F. Last" gang name.
        {
            core::CityGenParams::LeaderIdentity blob;
            blob.first = menu_state.first;
            blob.nick = menu_state.nick;
            blob.last = menu_state.last;
            blob.female = menu_state.gender != 0;
            blob.ethnic = menu_state.ethnic & 0xF;
            // V3 (GEN-ROSTER-B): the blob's face word (a2 + 12), the identity's packed head
            // and parts (0x63A550, as the Hall of Fame record copies it).
            if (heads_cat && !heads_cat->heads().empty()) blob.face = menu.face_bits();
            session.set_leader_blob(blob);
        }
        Session::StartResult sr = session.start_pick(
            pick, menu_state.economy % 3, menu_state.opponents,
            leader_name());
        // A loaded GOCS snapshot rebuilt the store: re-derive the book's
        // cached roster rows before anything reads them.
        if (sr.gsv_loaded) {
            clip_rebuild_roster();
            ui::book::team_line_drop(clip);   // UI-TEAMNAME: a new store, no commit
            ui::book::pay_clip_drop(clip);    // UI-PAYCLIP: likewise
            clip.map_dirty = true;
        }
        const bool started = sr.started;
        const bool gsv_loaded = sr.gsv_loaded;
        const std::string& load_fail_detail = sr.load_fail_detail;
        const std::string& restart_pick = sr.restart_pick;
        if (started) {
            // The session's two knobs (economy strength, opponents
            // AI) are settled by Session::start_pick for every pick. They
            // were set here from the menu after it, which gave a loaded save
            // the menu's current values instead of its own.
            // / (retail-exact, 2026-11-04): the Change
            // Details identity (names + colour) reaches ONLY a generated
            // city — retail applies the player blob unk_902944 through
            // 0x404C28 -> 0x6CBE10 solely from the new-city build 0x654C50
            // (@0x656177) and the gang respawn 0x6D1410; the scenario
            // loader 0x450F80 never calls it, so a scenario keeps its .dat
            // gang names (GangCommand_Load 0x4474A0) and section-6 colour
            // map. The recode's scenario-boot rename is gone.
            if (pick.rfind("new:", 0) == 0) {
                cmd.set_human_gang_name({leader_name()});
                // R8: the Change Details gang colour reaches the
                // session too (GangDef::colour_index - the swatch
                // consumers land with R7's flag pairs; the FACE
                // bits stay staged with the core identity model).
                cmd.set_gang_colour({menu_state.colour});
            }
            // (retail 0x72BA90 -> 0x706E30): the new session's street
            // view opens at the human HQ — fresh starts AND loads (the
            // gocsave branch's saved viewpoint is no longer restored).
            park_camera_at_hq();
            reset_session_ui();
            session_restart_pick = restart_pick;   // W19-5 play-again target
            state = AppState::Playing;
            session_live = true;
            cmd.set_paused({false});
            // R1 (Level_InitSession 0x72BA90): every fresh retail
            // session starts PARKED — the session build sets the
            // week-complete latch (city[1466]=1, the sim thread parks on
            // it) and creates the management screen over the world view, so
            // play begins in the pre-week PLANNING stage with the book
            // open; the sim only runs after the explicit "Begin the Working
            // Week?" confirm. Loads restore their own serialized phase
            // instead (GOCS v12 — a mid-week save resumes mid-week, the
            // certified F5/F9 contract).
            if (world.planning_enabled() && !gsv_loaded &&
                pick.rfind("save:", 0) != 0) {
                cmd.enter_planning();
                clip.open = true;
                week_end.active = false;
                week_end.ok = false;
                clip_set_pages(BookLeft::Restore, BookRight::Restore);
                clip_rebuild_roster();
                ui::book::team_line_drop(clip);   // UI-TEAMNAME: a new store, no commit
                ui::book::pay_clip_drop(clip);    // UI-PAYCLIP: likewise
                clip.map_dirty = true;
                // (GOG ReadMe §IV): the Organizer's
                // first screen is the NEWSPAPER — "when you first see it,
                // it will be on the Newspaper". Presented auto-style: a
                // click folds it into the planning book (the wave-11
                // planning dismiss branch).
                clip.news = true;
                clip.news_auto = true;
                clip.news_week = world.week();
                clip.news_tab = 0;
            } else if (world.planning_enabled() && world.planning()) {
                // A save restored INTO the parked phase resumes
                // on the planning book. While city+0x16E8 is set retail
                // shows only the interstitial, the paper or the book
                // Never the street; the book's begin-week
                // verb is the way out (0x738C50 clears the latch).
                clip.open = true;
                week_end.active = false;
                week_end.ok = false;
                clip_set_pages(BookLeft::Restore, BookRight::Restore);
                clip_rebuild_roster();
                ui::book::team_line_drop(clip);   // UI-TEAMNAME: a new store, no commit
                ui::book::pay_clip_drop(clip);    // UI-PAYCLIP: likewise
                clip.map_dirty = true;
            }
            std::printf("[menu] PLAY -> %s\n", pick.c_str());
            echo_sim_config("menu");
        }
        if (!started) {
            // The save's scene was rebuilt and its snapshot then
            // refused (Session::start_save). The world behind the menu is a
            // fresh scene nobody asked for: the session that was live is
            // gone, and so are its UI state and its restart target. Continue
            // resumed that scene with the old session's book.
            if (sr.rebuilt) {
                reset_session_ui();
                session_live = false;
                session_restart_pick.clear();
            }
            // load/generate failures surface on the
            // page (previously stderr-only, menu pixel-identical).
            // F2: a diagnosed refusal (map-size mismatch) names itself.
            menu_state.status =
                !load_fail_detail.empty()
                    ? "LOAD REFUSED - " + load_fail_detail
                    : "LOAD FAILED - " + (pick.rfind("gocsave:", 0) == 0
                                              ? pick.substr(8)
                                              : catalog.display_name(pick));
            menu_state.status_t = 4.0;
            ui_cues.play(ui::UiCue::Invalid);
        }
    };

    // The game -> menu teardown (the ESC ladder's session layer:
    // also the Game Options Quit Game verb 0x704530 and the book's Ctrl+Q
    // chord 420). R-11: game -> menu is the retail teardown-to-shell
    // fade-out at step 5 (0x72D4E0 / 0x72C570 family). The sim freezes NOW
    // — the retail blocking loop froze everything the instant the fade
    // began — and the city keeps rendering under the ramp; the menu swap
    // runs at black, then the page fades in at step 5 (0x63BD00).
    // Recorded reduction: retail's exit state 4 ends the session; the
    // recode keeps its warm pause-menu (Main) for every path.
    // The Game Options Test.wav loop (Sound\Test.wav, loaded on
    // first use; the loop-voice handle while live).
    platform::SoundBuffer test_wav;
    bool test_wav_tried = false;
    int test_handle = -1;
    auto go_to_menu = [&](int fade_step = 5) {
        // The view's reset runs on the way out (0x703A20 stops the test
        // stream); the menu frame never services the vault.
        if (test_handle >= 0) {
            audio.loop_stop(test_handle);
            test_handle = -1;
        }
        clip.opt.test = false;
        cmd.set_paused({true});
        transitions.begin(fade_step, [&] {
            state = AppState::Menu;
            menu_state.page = MenuPage::Main;   // keep name/options
            // A FINISHED tutorial session re-enters the menu on the
            // Tutorials page — the retail outcome-1 subcode-6 menu re-entry
            // (0x634B20 step 10 page 6 -> 0x639D00; every retail tutorial
            // exit landed there via the city+11970 week-1/2 guard).
            // A mid-session Quit Game keeps the recode's warm menu -> Main.
            if (world.outcome() != core::Outcome::None &&
                scene_name.rfind("tutorial:", 0) == 0)
                menu_state.page = MenuPage::Tutorials;
            // (0x65FA00 @0x660794): a latched outcome sets
            // the shell page city+0x16D1 from the session's HoF slot -
            // 2 (Hall Of Fame1) for slots 0..2, 3 (Hall Of Fame2) for
            // 3+, untouched (0, the main menu) when the player never
            // ranked; 0x72C570 hands it to 0x634B20, whose pages 2/3
            // keep the red newest-row highlight.
            else if (world.outcome() != core::Outcome::None) {
                const int sub =
                    game::outcome_menu_subcode(session_hof_rank);
                if (sub == 2 || sub == 3) {
                    menu_state.page = MenuPage::HallOfFame;
                    menu_state.hof_page = sub == 2 ? 0 : 1;
                }
            }
            menu_state.sel = -1;
            menu_state.scroll = 0;
            menu_state.focus_id = 0;
            cmd.set_paused({true});
            std::printf("[menu] paused -> menu\n");
        });
    };
    // Yes (0x5A8D40: +0x16D0 and a step-10 fade). Continue resumes the
    // warm session, as every other way back to the menu does.
    quit_dialog.on_yes = [&] { go_to_menu(10); };
    // ---- the Game Options view's services ------------
    // (game/ui/book/saveload_page.h): the slot write carries the street
    // camera's view; LOAD runs the in-session reload (QA4) and, once
    // the scene was rebuilt, the session-UI reset + the HQ
    // park. The mixer volumes / mutes apply live to the device (the OS
    // mixer stand-in; MIXER_* written at shutdown); the CD
    // panel drives the jukebox (its seven keys written on every click);
    // the Test SFX button loops Sound\Test.wav on the SFX line.
    book_screen.saveload.set_hooks(ui::book::SaveLoadHooks{
        [&](const std::string& path) {
            // No exception out of the Save plate.
            if (!ui::book::ensure_slot_dir(path)) return false;
            core::SaveView sv{cam.x(), cam.y(), zoom, true};
            return core::save_world_state(world, scene_name, path, &sv);
        },
        [&](const std::string& path, bool* rebuilt) {
            core::SaveView sv;
            return reload_session_from_save(path, sv, rebuilt);
        },
        [&]() {
            reset_session_ui();
            park_camera_at_hq();
        },
        // The vault's bottom curl is the same widget 400 while
        // planning (retail: every view's dispatcher requests the week).
        [&]() { open_begin_week_confirm(); },
        // 0x7049D0 -> 0x4BB020 (WaveOut = SFX) / 0x4BAEB0 (CD = music).
        [&](int sfx, int cd) {
            audio.set_sfx_volume(static_cast<float>(sfx) / 255.0f);
            audio.set_music_volume(static_cast<float>(cd) / 255.0f);
        },
        // 0x4BB310 (WaveOut + Synth) / 0x4BB190 (the CD line).
        [&](bool sfx, bool cd) {
            audio.set_sfx_muted(sfx);
            audio.set_music_muted(cd);
        },
        [&](CdPanel& ui) { soundtrack.open_panel(ui); },
        [&](CdPanel& ui) { soundtrack.apply_panel(ui, settings); },
        [&](CdPanel& ui) { soundtrack.frame_panel(ui); },
        // SoundStream_open(Sound\Test.wav, flags
        // 0x17 = freq/pan/volume + 0x10 LOOP; 22050 Hz, pan 0, 0 dB) — a
        // looping voice at gains 1,1 under the live SFX volume + mute
        // (loop_start refuses while SP_SOUND is off, like the one-shots).
        [&]() {
            if (!test_wav_tried) {
                test_wav_tried = true;
                if (auto tp = vfs.resolve("Sound/Test.wav"))
                    test_wav = platform::load_wav_sound(tp->string());
            }
            if (!test_wav.valid()) return false;
            test_handle = audio.loop_start(test_wav, 1.0f, 1.0f);
            return test_handle >= 0;
        },
        // SoundStream_close 0x730CB0.
        [&]() {
            audio.loop_stop(test_handle);
            test_handle = -1;
        },
        // 106 Quit Game (0x704530, SP): the exit state 4 -> the menu.
        [&]() { go_to_menu(); },
        // 107 Start a new City (0x704570 -> mode 9 -> 0x7045F0): a fresh
        // map on the current settings.
        [&]() {
            std::printf("[options] new city -> fresh map\n");
            transitions.begin(10, [&] { start_scene("new:"); });
        },
        // 108 Restart this City (0x704750 -> mode 7 -> 0x7047D0): the
        // session's own city again (the stored start snapshot: the same
        // layout; seeded new:<seed> picks replay the same map).
        [&]() {
            if (session_restart_pick.empty()) return;
            std::printf("[options] restart city -> %s\n",
                        session_restart_pick.c_str());
            transitions.begin(10,
                              [&] { start_scene(session_restart_pick); });
        }});

    // ---- the menu's app-level actions (MenuHooks) ------------------
    // Each runs where the inline click chain ran it: inside the menu's R-11
    // fade (at black) for resume / Continue / start / quit / the credits.
    menu.hooks.resume = [&](bool esc) {
        state = AppState::Playing;
        cmd.set_paused({false});
        if (esc)
            std::printf("[menu] RESUME (ESC) -> %s\n", scene_name.c_str());
        else
            std::printf("[menu] RESUME -> %s\n", scene_name.c_str());
    };
    // Cold boot Continue: the NEWEST weekly autosave (the
    // original cold-loads the slot-12 file); with none, the newest original
    // save; every source falling through says so on the page.
    menu.hooks.continue_cold = [&]() {
        bool resumed = false;
        std::string cont_fail_detail;   // F2 diagnosis
        const std::filesystem::path apath = MenuCatalog::newest_autosave();
        std::string ascene;
        std::uint32_t aweek = 0;
        std::uint32_t agw = 0, agh = 0;
        if (!apath.empty() &&
            core::peek_save_state(apath.string(), &ascene, &aweek, &agw,
                                  &agh)) {
            // F3 / F4: the file load is Session::start_save, the one
            // the menu's "gocsave:" pick takes: the gates that need no world
            // run before the scene is rebuilt, a generated city regenerates
            // from the save's own inputs, and the session's knobs are the
            // save's (an older file takes the menu's, as before).
            const Session::StartResult cr = session.start_save(
                apath.string(), menu_state.economy % 3, menu_state.opponents,
                leader_name());
            if (cr.started) {
                park_camera_at_hq();
                reset_session_ui();
                // The outcome screen's "play this city again" and
                // the Game Options Restart need their target on this path
                // too (it was only ever set by start_scene).
                session_restart_pick = restart_pick_for_scene(ascene);
                state = AppState::Playing;
                session_live = true;
                cmd.set_paused({false});
                std::printf("[menu] CONTINUE -> %s week %u (%s)\n",
                            ascene.c_str(), aweek,
                            apath.filename().string().c_str());
                echo_sim_config("continue");
                resumed = true;
            } else if (cr.rebuilt && world.grid() && agw != 0 &&
                       (agw != world.grid()->width() ||
                        agh != world.grid()->height())) {
                // F2: the fixed 40x32 citygen can never rebuild a
                // --map-w/--map-h session's world — name the refusal.
                cont_fail_detail = "SAVE IS A " + std::to_string(agw) + "x" +
                                   std::to_string(agh) +
                                   " CITY (CLI MAP-SIZE SESSION)";
                std::printf("[menu] CONTINUE REFUSED <- %s | %s\n",
                            apath.filename().string().c_str(),
                            cont_fail_detail.c_str());
            }
        }
        if (!resumed && !catalog.save_entries.empty())
            start_scene(catalog.save_entries.front());
        if (!resumed && state == AppState::Menu) {
            // Every Continue source fell through (corrupt autosave /
            // unloadable slot) - say so on the page instead of no-opping.
            const bool already = menu_state.status_t > 0.0;
            menu_state.status = !cont_fail_detail.empty()
                                    ? "CONTINUE REFUSED - " + cont_fail_detail
                                    : "CONTINUE FAILED - SAVE UNREADABLE";
            menu_state.status_t = 4.0;
            if (!already) ui_cues.play(ui::UiCue::Invalid);
        }
    };
    menu.hooks.start = [&](const std::string& pick) { start_scene(pick); };
    // The outcome overlay's R / G restarts (StreetScreen).
    street.set_restart([&] {
        transitions.begin(10, [&] { start_scene(session_restart_pick); });
    }, [&] { transitions.begin(10, [&] { start_scene("new:"); }); });
    // The quit-confirm Yes: the loop exits at black (retail 0x5A8D40 Yes).
    menu.hooks.quit = [&]() { running = false; };
    menu.hooks.play_video = [&](const std::string& rel) {
        return play_video(rel);
    };
    // HoF Clear: rewrite the DefaultHST seeds + reload (0x63C090 pages 2/3
    // Yes path -> 0x646FA0).
    menu.hooks.hof_clear = [&]() {
        auto d = hof_defaults();
        if (d.empty() || !hof_write(d)) return false;
        hof = hof_load();
        hof_highlight = -1;
        return true;
    };
    // A-01: the leader's voice set follows the R6 gender bit.
    menu.hooks.leader_female = [&](bool female) {
        snd.service.set_human_leader_female(female);
        snd.leader_female = female;
    };

    // The autoplay boot is a session build too (it had kept only the
    // roster rebuild — no news baselines, so its first paper swallowed week
    // 1's death toll behind the -1 sentinel).
    if (cfg.autoplay) reset_session_ui();
    // Boot reels: the EIDOS sting then the intro (both skippable
    // ReelPlayer::play_boot_sequence). A window-close during one = quit.
    if (videos_enabled && !cfg.autoplay && !reels.play_boot_sequence())
        running = false;
    // R-11: the first presented page always fades in from black. Frontend:
    // retail MainMenu_Init blanks the palette (0x634B20 -> 0x5CFF80) and the
    // page build arms the step-5 fade-in (0x63BD00 +0x11CC). Autoplay boots
    // land in the CITY: the retail view entry fades in game.pal at step 7
    // two frames after the first in-game frame (0x46FAD0 +0x3AD8 counter ->
    // 0x62CB30). Re-stamp the frame clock: the boot reels above can hold
    // the loop for minutes, and that spike must not complete the ramp (or
    // feed the sim accumulator) on frame 1.
    if (state == AppState::Playing)
        transitions.begin_in(7, 2);
    else
        transitions.begin_in(5, 0);
    last = std::chrono::steady_clock::now();

    // --qa-script (QA-only): synthetic input on the real frame loop.
    // game/qa_script owns the op grammar (its header carries the per-op
    // notes), the parser and the one-step-per-frame executor; the app
    // supplies the hooks below — the view pick, the book's popup unit and
    // city-map projection, and SimCommands for the QA sim verbs.
    QaScript qa;
    if (!cfg.qa_script.empty()) qa.load(cfg.qa_script);
    QaHooks qa_hooks;
    qa_hooks.pick_cell = [&](float px, float py, int& fc, int& fr) {
        return pick_cell(px, py, fb, cam, fc, fr);
    };
    qa_hooks.popup_unit = [&]() {
        return wq.popup_unit(clip.roster, clip.roster_sel);
    };
    // clickmap FC FR: the exact inverse of the map-click handler's
    // screen_to_cell (the projected page position of the fine cell on the
    // book's right-page city map).
    qa_hooks.book_map_point = [&](int tc, int tr, float& x,
                                  float& y) -> bool {
        if (!(clip.open &&
              (clip.right_mode == BookRight::Map ||
               clip.left_mode == BookLeft::Map) &&
              clip.map_scale > 0.0f))
            return false;
        const PageSpace mps = page_space(fb.w, fb.h);
        const ui::WidgetRect qmr = ui::book::book_map_wrect(clip, mps);
        const ui::BookMapProj pj =
            ui::book::book_map_proj(clip, mps, world.grid());
        x = static_cast<float>(qmr.x) + pj.px_x(ui::book_cell_world(tc));
        y = static_cast<float>(qmr.y) + pj.px_y(ui::book_cell_world(tr));
        return true;
    };
    qa_hooks.cmd = &app_ctx.cmd;
    // (The book's wave-22 right-tap latch rides the BookScreen.)

    // The pad's focus ring over the widget lists (game/ui/
    // focus_ring.h): d-pad presses walk the up screen's focusable widgets
    // and the virtual cursor jumps onto the focused one (South presses it
    // through the normal click path). Inert without a pad: the ring only
    // wakes on a d-pad press and the mouse moving drops it.
    ui::FocusRing focus_ring;
    float focus_mx = -1.0f, focus_my = -1.0f;   // where the ring put the cursor
    const auto pad_focus = [&](const ui::WidgetList& wl,
                               platform::InputFrame& fin) {
        if (focus_ring.active() && (std::fabs(fin.mouse_x - focus_mx) > 2.0f ||
                                    std::fabs(fin.mouse_y - focus_my) > 2.0f))
            focus_ring.drop();   // the mouse took over
        focus_ring.refresh(wl);
        for (const platform::PadButton b : fin.pad) {
            int dx = 0, dy = 0;
            if (b == platform::PadButton::DpadUp) dy = -1;
            else if (b == platform::PadButton::DpadDown) dy = 1;
            else if (b == platform::PadButton::DpadLeft) dx = -1;
            else if (b == platform::PadButton::DpadRight) dx = 1;
            else continue;
            focus_ring.step(wl, dx, dy, fin.mouse_x, fin.mouse_y);
        }
        if (!focus_ring.active()) return;
        if (focus_ring.cx() != focus_mx || focus_ring.cy() != focus_my)
            window.warp_cursor(focus_ring.cx(), focus_ring.cy());
        focus_mx = fin.mouse_x = focus_ring.cx();
        focus_my = fin.mouse_y = focus_ring.cy();
    };
    while (running) {
        platform::InputFrame in;
        running = window.pump(in);   // pump() stamps the stall watchdog
        if (!running) break;
        // Busy watch: the watchdog swapped the OS cursor during
        // a stall; re-assert the app's slot once frames resume (the platform
        // select is change-only and would never repaint on its own).
        if (stall_watchdog.take_override_note()) window.reassert_cursor();

        // QA script step (one per frame). Menu frames execute steps too so a
        // NON-autoplay session can be driven end-to-end ('s interactive
        // spot-check needs the player-flow paper, which only exists outside
        // --autoplay); autoplay scripts never see the menu, so the old
        // Playing-only gating is unchanged for them.
        if (qa.pending()) {
            QaScript::Frame qf{in, cam, fb.w, fb.h, world, running};
            qa.step(qf, qa_hooks);
        }
        // The scripted cursor persists across frames so hover states hold
        // through waits/shots; a scripted "down" keeps the button held
        // (drag latch feed) until the "up" step releases it.
        qa.apply_latches(in);

        // Alt+Enter window-mode toggle (real key or scripted "key altenter",
        // so it sits after the QA step feed). Handled BEFORE the fade
        // input-eat: the toggle is window chrome (the F12/M class of key
        // that stays live through modal presentation states), and applying
        // it mid-fade is safe — the ramp keeps compositing per-frame and
        // the framebuffer re-sizes to the new client right below, so no
        // black frame can stick. Menu and game share this one site.
        if (in.fullscreen_toggle) apply_window_mode(!win_mode_fs);

        // Size the CPU framebuffer to the window (1:1 pixels; zoom lives in the
        // camera). Except the book and the menu in a window bigger than
        // their composition: they render at retail's own design size and the
        // present scales that, so a 1080p screen shows the same framebuffer as
        // 1024x768 instead of redrawing every sprite at a fractional scale.
        const int real_w = window.width(), real_h = window.height();
        const std::pair<int, int> logical = ui::book_logical_size(
            real_w, real_h, state == AppState::Menu,
            state == AppState::Playing && clip.open);
        window.set_logical_size(logical.first, logical.second);
        const int vw = logical.first > 0 ? logical.first : real_w;
        const int vh = logical.first > 0 ? logical.second : real_h;
        if (vw > 0 && vh > 0 && (fb.w != vw || fb.h != vh)) {
            fb.w = vw; fb.h = vh;
            fb.px.assign(static_cast<std::size_t>(vw) * vh, kBg);
        }
        if (fb.w <= 0 || fb.h <= 0) continue;
        // UX8-03: pick the chrome tier for this frame (before any hit-test
        // or draw touches it, so boxes and pixels always agree).
        kWndScale = wnd_tier(fb.w, fb.h);
        // The frame's context (remainder: the target, the
        // street camera, the tier, the selection) + the windows' widget
        // lists laid out on that tier — the cursor pick, the click routing
        // and the draw below all consume them.
        FrameContext frame{fb, cam, kWndScale, sel};
        // The street's camera centres on its client (0x737F20), which
        // starts under the title bar and the strip: 20 px below the screen's
        // middle (0x72BA90: client h = screen - 25 - 24).
        {
            const int band = ui::WorldStripWindow::kBandH * kWndScale;
            const int client_h =
                fb.h - (ui::WorldStripWindow::kFrameH + ui::WorldStripWindow::kH) *
                           kWndScale;
            cam.set_centre_dy(static_cast<float>(band + client_h / 2 - fb.h / 2));
            // The compose's window (the cut-away wedge): the street
            // hands 0x5C5400 its outer size (the screen, 0x738490) and
            // centres on the client less the strip (0x737F20, vt+0x6C).
            present::Camera::ComposeWindow cw;
            cw.view_w = fb.w;
            cw.view_h = fb.h;
            cw.client_w = fb.w - 8 * kWndScale;
            cw.client_h = client_h;
            cw.band = true;
            cam.set_compose_window(cw);
        }
        // The strip rides the street view only (the book covers the
        // view; the menu has none).
        world_strip.state.visible = state == AppState::Playing && !clip.open;
        // A new session (menu, load, restart) rebuilds the Street
        // view (0x72BA90); the Rooftop does not outlive its session.
        if (rooftop.active() &&
            (state != AppState::Playing || rooftop_owner != view_ptr.get())) {
            rooftop.close();
            rooftop_owner = nullptr;
            world_strip.set_style(ui::StripStyle::Street);
        }
        if (city_plan.active() && (state != AppState::Playing ||
                                   city_plan_owner != view_ptr.get())) {
            city_plan.close();
            city_plan_owner = nullptr;
            world_strip.set_style(ui::StripStyle::Street);
        }
        overlays.layout(frame);

        // MgmtBook_CursorForHit (0x5FF080) hover hit-test: TRUE
        // iff the point sits on a LIVE widget of the current book spread —
        // exactly the rects the click chain consumes ("Clipboard input"
        // below; keep the two in step). Everything else on the book is dead
        // paper. The retail whitelist is the widget-id set (418..437 |
        // 100..298 | {400,438,10} | 700..818); the recode's equivalent of
        // "a live id exists here" is its own click map.
        // ---- per-context cursor pick (wnd_cursor_for_hit 0x735F80 + the
        // mgmt override 0x5FF080, both byte-verified this lane). Front-end =
        // OS arrow (0x62E520 IDC_ARROW); book = arrow fr 8 over LIVE widgets
        // and deny fr 9 over dead paper (the 0x5FF080 model);
        // floating windows walk the click z-order: movable title -> move
        // arrows fr 11 (402 -> 11), non-movable title -> deny fr 9 (402 -> 9),
        // close box / buttons -> arrow fr 8 (ids > 402 -> 8), disabled popup
        // slots -> deny fr 9 (0x6B0CF0 reports them dead, 0x735F80 maps 0/11
        // -> 9), window client and the open city -> crosshair fr 10 (hit 9 ->
        // 10). Slot selection is change-only in the platform, so this cannot
        // flicker at 60 fps.
        {
            int want = -1;                    // menu: system arrow
            if (state == AppState::Playing) {
                const float mx3 = in.mouse_x, my3 = in.mouse_y;
                want = 10;                    // world / client default
                if (clip.open) {
                    // (0x5FF080): pending confirm verb -> whole
                    // book denies; live widget -> arrow; dead paper -> deny.
                    // The §1 drag confirms now occupy the retail "+272 net
                    // verb pending" window (clip_live_widget serves it:
                    // only the dialog's YES/NO stay live); every other book
                    // verb still posts synchronously. Mid-drag the pick is
                    // unchanged — retail's 0x5FF080 has no payload
                    // awareness, so dead paper keeps the deny cursor while
                    // a person rides under the pointer.
                    want = book_screen.hit(frame, mx3, my3);
                } else {
                    // The window stack's cursor walk (game/ui/
                    // window_stack.h: the ONE z-order): the type-18 interstitial
                    // (not movable, 402 -> deny 9), the reader (402 -> 11,
                    // its control list -> 8), the arrival toast (8), the
                    // business popup (402 -> 11, live widgets 8, dead slots
                    // 9), the plaque's begin-week hotspot (8); a window's
                    // client (10) leaves the ladder open for the next.
                    // The dialog's grab: no window but it answers.
                    want = quit_dialog.active()
                               ? quit_dialog.hit(frame, mx3, my3)
                               : overlays.cursor(frame, mx3, my3);
                }
                // (StreetView_CursorForHit 0x707860):
                // armed modes override the CLIENT crosshair only — fr
                // 21+mode while a target mode 0-3 is armed, fr 19 while
                // the rotate pivot-pick is armed; windows/popups/book keep
                // their own cursors (the retail hit-9 gate). Mode 4 never
                // overrides (it never persists here). The armed frame
                // shows over valid AND invalid ground alike — retail's
                // invalid handling is the deny BEEP at click time
                // (0x408C01), not a deny cursor.
                if (want == 10 && !clip.open && !quit_dialog.active()) {
                    const int am = armed_mode_of(pick);
                    if (rotate_armed(pick))
                        want = kRotatePivotCursorFrame;
                    else if (am >= 0 && am <= 3)
                        want = kArmedOrderModes[static_cast<std::size_t>(am)]
                                   .cursor_frame;
                }
            }
            if (want != cursor_slot) {
                window.select_cursor(want);
                if (cursor_debug)   // stderr: unbuffered, survives kills
                    std::fprintf(stderr, "[cursor] slot %d -> %d\n",
                                 cursor_slot, want);
                cursor_slot = want;
            }
        }

        const auto now = std::chrono::steady_clock::now();
        const double wall_dt = std::chrono::duration<double>(now - last).count();
        last = now;
        // --fixed-dt (QA only) replaces the frame's wall-clock delta
        // with a constant step for every consumer below (sim advance, fades,
        // toast/banner/caret timers, glide, --shot-after), so a --qa-script
        // `wait N` always means the same sim tick. [perf] keeps wall_dt.
        const double dt = cfg.fixed_dt > 0.0 ? cfg.fixed_dt : wall_dt;

        // The ONE present + capture tail — fade apply, present, F12 /
        // --shot-after, the QA-script shot (+ the script-done exit) — shared
        // by the book render path and the shared frame tail. `book` keeps
        // the book path's historical differences exactly: it skips the
        // play_seconds / --shot-after accounting and logs the short F12
        // line (unifying them is a behaviour change for its own flagged
        // commit). The caller owns ++frames and the --frames exit.
        const auto present_and_capture = [&](bool book) {
            // UX8-02 [pprof] pack term (env-gated; off = one bool check).
            // Since the repack removal this times only the fade transfer
            // (idle = ~0).
            const bool pp_on = platform::present_prof_enabled();
            const auto pp_t0 = pp_on
                                   ? std::chrono::steady_clock::now()
                                   : std::chrono::steady_clock::time_point{};
            // R-11 frame-tail ramp: the retail palette fade as a per-pixel
            // transfer on the composed output (idle = no-op). Applied
            // BEFORE the F12/QA shot writes so captures show the exact
            // presented frame. In place on the fb bytes — every surface
            // (menu page, city+HUD, book) recomposes fb from a clear each
            // frame, so mutating the presented pixels never leaks into the
            // next frame.
            transitions.apply(fb_bytes(), fb.px.size());
            if (pp_on)
                platform::present_prof_add_compose(
                    std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - pp_t0)
                        .count());
            window.present_frame(fb.w, fb.h, fb_bytes());
            // F12: dump the exact presented frame (bug reports / parity
            // captures; it works on the book/newspaper too). --shot-after N
            // (autoplay QA): auto-F12 once N seconds in-game pass —
            // unattended soak evidence without fighting for desktop focus.
            bool want_auto_shot = false;
            if (!book) {
                if (state == AppState::Playing) play_seconds += dt;
                want_auto_shot = cfg.shot_after > 0 && !auto_shot_done &&
                                 state == AppState::Playing &&
                                 play_seconds >= cfg.shot_after;
            }
            if (in.screenshot || want_auto_shot) {
                const std::string shot =
                    (std::filesystem::temp_directory_path() /
                     "gangsters_shot.png")
                        .string();
                if (util::write_png_rgba(shot, fb.w, fb.h, fb_bytes())) {
                    if (book)
                        std::printf("[app] screenshot -> %s\n",
                                    shot.c_str());
                    else
                        std::printf(
                            "[app] screenshot -> %s (t=%.0fs week %u)\n",
                            shot.c_str(), play_seconds, world.week());
                }
                if (want_auto_shot) auto_shot_done = true;
            }
            // QA-script shot of the frame just presented; auto-exit at the
            // end. (family: the modal book once starved this tail,
            // deadlocking any script that photographed the presented paper
            // — the shot could never be consumed, so the dismissing click
            // never ran; the book path calls it too.)
            if (!qa.shot_path().empty()) {
                if (util::write_png_rgba(qa.shot_path(), fb.w, fb.h,
                                         fb_bytes()))
                    std::printf("[qa] shot -> %s\n",
                                qa.shot_path().c_str());
                qa.take_shot();
                if (qa.finished()) {
                    std::printf("[qa] script done\n");
                    running = false;
                }
            }
        };

        // Manual window resizes persist like a cycler apply
        // (DisplayModes::persist_tick — one ini write once the size
        // holds
        // ~1 s; never for CLI sizes or while borderless fullscreen).
        display.persist_tick(window, settings, cfg.size_from_cli, real_w, real_h,
                             dt);

        // ---- R-11 transition-fade choreography (presentation frames; the
        // sim scheduler is never gated on fade state). At black the deferred
        // page swap runs — possibly a blocking load or a skippable reel —
        // then the new page fades in: step 7 + 2-frame arm into the game
        // view (retail 0x46FAD0/0x729CB0 -> 0x62CB30), step 5 into frontend
        // pages (retail 0x63BD00). Retail fades BLOCKED the pump, so input
        // is eaten while a fade owns the screen; the debug/chrome surfaces
        // (F12 frame dump, M music) stay live like every other recode modal
        // state (the glide precedent).
        transitions.tick(dt);
        if (transitions.at_black()) {
            if (std::function<void()> swap = transitions.take_pending()) {
                swap();
                // Reel half: a window-close consumed inside a reel's
                // pump loop (credits/outcome swaps) is quit intent.
                if (reels.quit_requested()) running = false;
                if (!running) break;   // quit-at-black (retail 0x5A8D40 Yes)
                // The swap may block for seconds (scene load, video reel).
                // Re-stamp the frame clock so the next frame's dt does not
                // feed the whole block into the fade-in ramp (it would
                // complete instantly) or the sim accumulator.
                last = std::chrono::steady_clock::now();
            }
            transitions.begin_in(state == AppState::Playing ? 7 : 5,
                                 state == AppState::Playing ? 2 : 0);
        }
        // UX8-04: input is eaten while a fade owns the screen (the first
        // click buffered, re-delivered on the first post-fade frame).
        transitions.filter_input(in);

        // ---- soundtrack tick (menu + game; CD audio ran continuously).
        // SP_CD (Advanced Options "Enable CD") silences the jukebox: the
        // pump is skipped and any playing track was stopped by the toggle.
        // No music-pause key (the recode M toggle is gone —
        // retail binds none; the CD panel lives in Game Options).
        if (soundtrack.enabled() && menu_state.opt_cd)
            soundtrack.tick(audio, settings, dt, false,
                            state == AppState::Playing && clip.open);
        if (state == AppState::Menu) {
            // Kill any lingering engine/footstep loop voices from a session.
            snd.stop_loops();
            // ---------- MENU: original page flow (game/ui/
            // menu_screen) — the timers + the p18 narration watch, ONE
            // layout on this frame's target, the input against it (ESC, the
            // name edits, the slider drag, the click), then the hover pass
            // and the paint over the post-input state. (leader_name +
            // start_scene are hoisted above the frame loop: the R-11
            // deferred transitions run them from the at-black window of a
            // LATER frame, so they cannot be frame-locals.)
            menu.tick(dt);
            menu.layout(frame);
            pad_focus(menu.widgets(), in);
            menu.update(frame, in);
            if (!running) break;

            if (state == AppState::Menu) {
                // P3- the pressed face reads the held-LMB state.
                menu_state.lmb_down = in.lmb_down;
                menu.hit(frame, in.mouse_x, in.mouse_y);
                menu.draw(frame);
                ui::draw_focus_ring(fb, focus_ring, kAccent);
            }
        } else {
            // ---------- PLAYING ----------
            // The glide flight is input-MODAL (dword_7B3B7C) —
            // game input is eaten while the camera flies; numpad-5 aborts
            // glide AND pending flip (retail DIK 0x4C, 0x707EB0 — the only
            // abort key: dropped the recode's Esc twin). Debug/
            // chrome surfaces (F12 frame dump) stay live like every other
            // recode modal state; the sim keeps running (retail renders + ticks
            // through the glide — it is just a fast scroll).
            // The street + book keymap comes through the
            // InputRouter (game/input_router.h — ONE binding table); the
            // consumers below query ACTIONS at the point the old inline key
            // gates sat.
            // The pad's focus ring over the open book's widget
            // list; on the street the held d-pad pans like the arrows.
            if (clip.open) {
                ui::WidgetList focus_list;
                book_screen.focus_widgets(frame, focus_list);
                pad_focus(focus_list, in);
            } else {
                focus_ring.drop();
                in.pan_x += 24.0f * static_cast<float>(in.pad_dpad_x);
                in.pan_y += 24.0f * static_cast<float>(in.pad_dpad_y);
            }
            ActionFrame act = ActionFrame::route(in);
            // The street's title follows the pointer (0x7074E0 L49-53:
            // every frame, wherever the pointer is, windows and modal dialogs
            // included; a cell with no line leaves the last one up).
            if (!clip.open && !rooftop.active() && !city_plan.active() && view_ptr) {
                int tfc = 0, tfr = 0;
                view_ptr->screen_to_fine(in.mouse_x, in.mouse_y, fb, cam, tfc, tfr);
                if (tfc != title_fc || tfr != title_fr) {
                    title_fc = tfc;
                    title_fr = tfr;
                    if (std::string t = world.street_title_text(tfc, tfr); !t.empty())
                        world_strip.state.title = std::move(t);
                }
            }
            // Ctrl+Q on any of the three views raises the dialog too
            // (0x709380 L405, 0x754E30, 0x4EC770 -> 0x738EB0). The platform's
            // twin Esc isn't a key retail sees here.
            if (!clip.open && act.fired(Action::StreetQuitChord, kCtxStreet)) {
                act.consume(Action::StreetQuitChord);
                act.consume(Action::Cancel);
                if (!week_end.active) quit_dialog.raise();
            }
            if (clip.open) quit_dialog.close();
            // The dialog holds every input while it's up (the modal grab,
            // 0x4A5800: 0x62D850 hovers no other window; the clock runs on).
            if (quit_dialog.active()) {
                if (act.fired(Action::Cancel)) {
                    ModalFlags qf;
                    qf.quit_dialog = true;
                    ModalCancel qc;
                    qc.quit_no = [&] { quit_dialog.cancel(); };
                    ModalStack::dispatch_cancel(ModalStack::build(qf).top(), qc);
                } else if (act.fired(Action::Confirm)) {
                    quit_dialog.confirm();
                } else {
                    quit_dialog.pointer(frame, in);
                }
                eat_dialog_input(in);   // The pad too
                act = ActionFrame::route(in);
            }
            if (PickGlide* gl = std::get_if<PickGlide>(&pick)) {
                if (act.fired(Action::GlideAbort)) {
                    std::printf("[rotate] glide aborted at %d,%d\n", gl->cx,
                                gl->cy);
                    pick = PickIdle{};
                }
                eat_glide_input(in);   // The pad too
                act = ActionFrame::route(in);   // the eaten frame's actions
            }
            // The Organizer's Ctrl+Q (widget 420, 0x593080 ->
            // 0x5E4500 L405-430: exit state 4 + the quit latch) leaves for
            // the main menu with no confirm. The platform's Ctrl+Q also
            // raises Esc (the street's overlay); the book eats that one
            // (BookScreen::quit_chord: nothing while the Clipboard's search
            // box has the keyboard).
            if (book_screen.quit_chord(act)) go_to_menu();
            // Cancel (Esc) closes the TOP of the explicit modal
            // stack (game/modal_stack.h; its layer order is the old ladder's
            // front-to-back order).
            if (act.fired(Action::Cancel)) {
                ModalFlags mf;
                mf.pick_armed = pick_armed(pick);
                mf.week_end = week_end.active;
                mf.reader_open = inbox.open;
                mf.book_open = clip.open;
                mf.book_confirm = book_confirm.active;
                mf.book_news = clip.news;
                mf.book_news_auto = clip.news_auto;
                mf.book_saveload = clip.saveload;
                mf.book_targeting = clip.order_pending >= 0;
                // The layer's own verb (each module owns its layer —
                // ModalStack::dispatch_cancel, game/modal_stack.h).
                ModalCancel mc;
                mc.pick_mode = [&] {
                    ui::StreetScreen::cancel_pick(pick);
                    street.order_box_close();   // 0x70DA90(0)
                };
                mc.reader = [&] { msg_reader.cancel(); };
                mc.book = [&](ModalLayer l) { return book_screen.cancel(l); };
                // The street's Esc block also closes the Order
                // Box and empties the selection (0x709380 L449).
                mc.street = [&] {
                    sel.active = false;
                    street.esc_block();
                };
                // A finished game still leaves on Esc ('s Hall of Fame
                // hand-off, 0x65FA00); a live one only deselects.
                mc.session = [&] {
                    if (world.outcome() != core::Outcome::None) {
                        go_to_menu();
                    } else {
                        sel.active = false;
                        street.esc_block();
                    }
                };
                ModalStack::dispatch_cancel(ModalStack::build(mf).top(), mc);
            }
            // RETURN = YES on the book confirm (BookScreen).
            book_screen.confirm_key(act);
            // Management clipboard toggle — QA-ONLY (retail
            // opens the book only from the week-ended interstitial,
            // 0x738AA0; no key reaches this). Close scrolls to the HQ
            // (§1.3).
            if (act.fired(Action::BookToggle) && mgmt_ok) {
                ui_cues.play(ui::UiCue::Click);
                if (clip.open) {
                    close_clipboard_home();
                } else {
                    clip.open = true;
                    week_end.active = false;   // the book serves the beat
                    week_end.ok = false;
                    clip_rebuild_roster();
                    clip.map_dirty = true;
                }
            }
            // The Organizer keys while the book
            // is up (BookScreen::key_input).
            book_screen.key_input(frame, act, in, menu_state.opt_mouse_rev);
            // ---- the street's arm keys, camera input and
            // the rotate glide (game/ui/street_screen) -----------
            // The armed verbs' "current selection" = the roster-selected
            // unit (StreetScreen::selected_unit; SIZE_MAX = none).
            auto armed_sel_unit = [&]() -> std::size_t {
                return street.selected_unit(clip.roster, clip.roster_sel);
            };
            // A right press on a watch window is the window's
            // (its skills panel, its raise); the street's right paths - the
            // disarm, the views' drags, the drag pan - do not see it, nor the
            // hold while the pointer stays on the windows (0x62D850's this[3]).
            if (!clip.open && watch_windows.route_right(frame, in))
                act.consume(Action::Disarm);
            if (!clip.open)
                street.arm_keys(act, pick, armed_sel_unit(), cmd, ui_cues);
            if (!clip.open)
                ui::StreetScreen::camera_input(frame, in, zoom,
                                               menu_state.opt_mouse_rev);
            ui::StreetScreen::glide_step(pick, dt, cam);
            // The street's session keys — clock speed, the LMB+RMB slam, P
            // pause, the outcome R/G restarts, the cheat matcher, the
            // B cut-away (StreetScreen::session_keys).
            street.session_keys(act, in, clip.open, cfg.autoplay,
                                session_restart_pick, view_ptr.get(), cmd);
            // No F5/F9 quick save/load (a recode deviation) —
            // save & load ride the book's Game Options vault (F8, Ctrl+S /
            // Ctrl+L, the 707 tab), as in retail.

            // ---- the drag machine (latch -> registrar -> drop),
            // then the book's click chain, the Game Options track, the
            // gang page's right-click verbs and the right-tap
            // back-out (BookScreen::input, same order and gates).
            // A business popup opened from the book map
            // sits over the book (0x752BD0 makes it on top of the z-list,
            // 0x62CC00 afterSlot -1; the book never raises itself over it,
            // MgmtPanel this[14] = 0), so it takes its presses first.
            if (!clip.open) biz_over_book = false;
            if (clip.open && biz_over_book && in.clicked &&
                biz_popup.hit(frame, in.click_x, in.click_y) >= 0) {
                biz_popup.click(frame, in.click_x, in.click_y);
                in.clicked = false;
            }
            book_screen.input(frame, in, drag_latch, drag);
            // The book map's Rooftop second press asks for the
            // business popup on a cell (0x754420 -> 0x752BD0), as the
            // street's own press opens it.
            if (clip.biz_open_fc >= 0 && world.grid() && econ) {
                const int bfc = clip.biz_open_fc, bfr = clip.biz_open_fr;
                clip.biz_open_fc = clip.biz_open_fr = -1;
                if (auto info = make_cell_info(*world.grid(), *econ, bfc, bfr,
                                               world.economy())) {
                    biz_popup.attach_owner(*info, bfc, bfr);
                    sel.active = true;
                    sel.fc = bfc;
                    sel.fr = bfr;
                    sel.info = *info;
                    sel.location = world.location_text(bfc, bfr);
                    biz.mode = 1;
                    biz.status.clear();
                    biz.confirm_text.clear();
                    biz_over_book = true;
                }
            }

            // Window drags follow the held mouse (original latches the offset;
            // drag x is quantised to 4 px — wnd_drag 0x735F80 semantics).
            if (clip.open) {
                clock.dragging = false;
                if (!biz_over_book) biz.dragging = false;   // Over the book it drags
                inbox.dragging = false;
            }
            // The clock's drag follow + the lug latch release
            // (ClockWindow::follow_drag).
            clock_window.follow_drag(in, fb);
            biz_popup.follow_drag(in);   // The popup's title drag
            // Watch windows: drag/resize follow (front window).
            watch_windows.track(in, frame);
            watch_windows.tick(dt);   // U14: the 0x7368C0 colour cycle
            // Wage-spinner hold repeat (§8.5 widgets 199/200: first step on
            // press, then after 300 ms one step every frame while held over
            // the arrow — the +0x130/+0x134 gate pair; biz_popup).
            biz_popup.spin_repeat(in, dt, frame, clip.open);
            // The reader's title drag follows the held mouse.
            msg_reader.follow_drag(in.lmb_down, in.mouse_x, in.mouse_y);
            // The retail F5-F8 street keys (MsgReader::
            // street_keys).
            if (!clip.open) msg_reader.street_keys(act, in, cam);

            // Click routing, front-to-back (the window stack's
            // one z-order, game/ui/window_stack.h): the week-end interstitial
            // (OK 408 advances, the body swallows), the planning plaque's
            // begin-week hotspot (routed before the world click so it never
            // falls through to cell selection), the watch windows (their own
            // front-to-back walk with click-raise), the telegram reader, the
            // arrival toast, the business popup, the clock. The first window
            // that consumes the press stops the walk; nothing consumed = the
            // press reaches the armed machines / the city below.
            const std::optional<ui::WindowId> window_hit =
                (!clip.open && in.clicked)
                    ? overlays.click(frame, in.click_x, in.click_y)
                    : std::nullopt;
            const bool popup_hit = window_hit.has_value() &&
                                   *window_hit != ui::WindowId::Clock;
            const bool clock_hit = window_hit == ui::WindowId::Clock;

            // ---- the view-swap keys + the Rooftop / City
            // Plan client input (StreetScreen::view_input) --------
            street.view_input(frame, act, in, clip.open,
                              state == AppState::Playing,
                              window_hit.has_value(), dt);
            // UI-ORDERBOX-B: the street window's teardown / re-layout around a
            // Rooftop / City Plan swap (0x707460 / 0x7073D0).
            street.view_swap(frame, in, pick);

            // ---- armed clicks consume the world click ------
            // Retail routes client clicks through the armed machines first
            // (rotate pivot block @0x70A0CB; armed orders 0x708470 ->
            // ArmedOrder_IssueOnTarget 0x70C6D0). Windows/popups/clock keep
            // their own click paths (checked above) - the armed consumption
            // owns only the open-city client, like the retail hit-9 gate.
            bool armed_click = false;
            // The Order Box's buttons answer before the client
            // (0x70BC00 returns 413..418, not hit 9).
            if (!clip.open && in.clicked && !popup_hit && !clock_hit &&
                street.box_press(frame, in, pick, armed_sel_unit(), cmd,
                                 ui_cues))
                armed_click = true;
            if (!armed_click && !clip.open && in.clicked && !popup_hit &&
                !clock_hit && pick_armed(pick)) {
                armed_click = true;
                street.armed_click(frame, in, pick, armed_sel_unit(), zoom,
                                   cmd, ui_cues);
            }
            if (!clip.open && in.clicked && !popup_hit && !clock_hit &&
                !armed_click) {
                street.world_click(frame, in, chip, biz_popup,
                                   !cfg.qa_script.empty());
            }
            // The person labels' deadline, Esc and their other
            // triggers (0x709380; StreetScreen::label_input).
            if (!clip.open)
                street.label_input(frame, act, in,
                                   pick_armed(pick) || gliding(pick), dt);
            // The Order Box's lit mode and hover caption.
            if (!clip.open) street.box_frame(in, pick, dt);

            // Frame driver: the one owner-side sim step, the rollover
            // chain, the sound-event feed and the telegram feed
            // (game/session_tick — same order, same gates).
            const std::uint32_t week_before = session_tick.step(dt, perf_sim);
            session_tick.rollover(week_before, cam, zoom);
            session_tick.sound_feed(cam, fb, dt);
            session_tick.telegram_feed(week_before);
            // Toast + chip timers.
            msg_reader.tick(dt);   // The strip's blink clock
            // UX10-01(c): drain the sim's reveal-flip feed — the newest
            // HUMAN-gang flip becomes (or refreshes) the reveal toast;
            // AI flips are dropped silently. The feed is cleared every
            // frame so headless runs never accumulate it.
            {
                const int human = human_gang_idx(world);
                const auto flips = cmd.take_reveal_flips();
                for (const auto& f : flips) {
                    if (human < 0 || f.gang != human) continue;
                    std::string label;
                    if (econ) {
                        if (auto ci = make_cell_info(*world.grid(), *econ,
                                                     f.fine_col, f.fine_row,
                                                     world.economy())) {
                            label = !ci->kind_name.empty() ? ci->kind_name
                                                           : ci->type_text;
                        }
                    }
                    if (label.empty()) label = "New location";
                    reveal_toast_text = std::move(label);
                    reveal_toast_t = 4.0;
                }
            }
            if (reveal_toast_t > 0.0) reveal_toast_t -= dt;
            if (chip.active) {
                chip.expire -= dt;
                if (chip.expire <= 0.0) chip.active = false;
            }
            // The book map's 4-s press label.
            if (clip.map_label.active) {
                clip.map_label.left -= dt;
                if (clip.map_label.left <= 0.0) clip.map_label.active = false;
            }
            // Popup hover-tooltip arm/decay: the reader and the book
            // take hover priority like their click priority.
            world_strip.track(in.mouse_x, in.mouse_y, in.lmb_down, kWndScale,
                              fb.w, dt);
            {
                biz_popup.arm_hover((!clip.open && !inbox.open)
                                        ? biz_popup.widget_at(sel, in.mouse_x,
                                                              in.mouse_y,
                                                              kWndScale)
                                        : 0,
                                    dt);
                // UX8-05: spine-tab hover (BookScreen).
                book_screen.spine_hover_step(frame, in, dt, spine_hover);
            }
            // Week-end interstitial auto-advance (0x43DE20: the 300-tick
            // counter at 30 ms/tick = 9 s) — opens the book on the paper.
            // Parity/07 row 2.17: interactive play waits for OK/RETURN;
            // only autoplay soaks keep the timed auto-advance.
            if (week_end.active && world.outcome() != core::Outcome::None) {
                week_end.active = false;   // the outcome overlay owns the screen
                week_end.ok = false;
            }
            bool week_end_advance = false;
            if (week_end.active) {
                week_end.t += dt;
                // qa_hold_plaque (lane-T hook): the scripted cursor tour
                // needs the plaque alive to hover its title — see the
                // holdplaque op. OK/RETURN keep working under the hold.
                ui::WeekEndInput wi;
                wi.ok = week_end.ok;
                wi.return_key = act.fired(Action::Confirm);
                wi.attract_due =
                    cfg.autoplay && !qa.hold_plaque() && week_end.t >= 9.0;
                week_end_advance = ui::week_end_advances(wi);
            }
            if (week_end_advance) {
                week_end.active = false;
                week_end.ok = false;
                clip.open = true;
                clip.saveload = false;
                clip.news = true;
                clip.news_tab = 0;
                clip.news_auto = true;
                clip.news_auto_t = 0.0;
                clip.news_week = week_end.week;
                clip_rebuild_roster();
                clip.map_dirty = true;
                ui_cues.play(ui::UiCue::Click);
                std::printf("[news] week %u paper presented\n", week_end.week);
            }
            // Autoplay soaks auto-dismiss the presented paper after a
            // short read beat. The open book otherwise parks every later
            // frame on the clip branch's `continue` — the [perf]/[driving]
            // telemetry tail never runs again from the week-1 rollover and
            // the outcome/HoF block below stays unreachable (the old
            // --shot-after suppression workaround). Interactive play is
            // untouched: the paper still waits for the player's click/fold.
            if (cfg.autoplay && clip.open && clip.news && clip.news_auto) {
                clip.news_auto_t += dt;
                if (clip.news_auto_t >= 3.0) {
                    close_clipboard_home();
                    std::printf("[news] week %u paper auto-dismissed "
                                "(autoplay)\n", clip.news_week);
                }
            }
            // Refresh the open panel so profit/security track the sim.
            if (sel.active && econ) {
                if (auto info = make_cell_info(*world.grid(), *econ, sel.fc, sel.fr,
                                               world.economy())) {
                    biz_popup.attach_owner(*info, sel.fc, sel.fr);
                    sel.info = *info;
                }
            }

            if (clip.open) {
                // Fullscreen management book replaces the world view.
                // In live play the book only opens
                // at the week boundary, so the sim is parked on the
                // week-complete latch (World::phase() == Planning,
                // city+0x16E8) for as long as it is up; only the planning-
                // off QA/autoplay flows tick under it.
                // The pressed faces, the viewport mirror and the
                // pointer (BookScreen::begin_draw).
                book_screen.begin_draw(frame, in);
                book_screen.draw(frame);
                if (biz_over_book) biz_popup.draw(frame);   // Over the book (0x62D850)
                ui::draw_focus_ring(fb, focus_ring, kAccent);
                // The book presents early + continues: the shared tail's
                // present/capture runs here (the book flavour — no [perf]
                // frame accounting, no play_seconds / --shot-after).
                present_and_capture(true);
                ++frames;
                if (cfg.max_frames > 0 && frames >= cfg.max_frames) break;
                continue;
            }

            // The street's world pass (game/ui/street_screen) —
            // the ring + guard feed, the camera clamp, the render and the
            // live person labels.
            street.view = view_ptr.get();
            street.feed_markers(clip.roster, clip.roster_sel);
            street.clamp_camera(frame);
            const auto draw_t0 = std::chrono::steady_clock::now();
            street.draw(frame);
            perf_draw += std::chrono::duration<double>(
                             std::chrono::steady_clock::now() - draw_t0)
                             .count();
            // UX8-02 [pprof] ui term: everything the city frame composes
            // AFTER the world render (clock, popups, toasts,
            // reader, plaques) up to the
            // shared present tail. Env-gated; off = one bool check.
            const bool pp_ui_on = platform::present_prof_enabled();
            const auto pp_ui_t0 = pp_ui_on
                                      ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point{};

            // --- HUD --: retail session init (0x72BA90)
            // creates exactly the full-screen view, the draggable clock and
            // the book slot - nothing else persistent. The recode-only top
            // WEEK/SPEED bar + centre notice banner, the top-right gang
            // scoreboard (it leaked rival treasuries) and the always-on
            // minimap are gone; the clock carries time + speed (0x74DF90
            // face / speed marker) and the planning plaque the halt.
            // The floating windows paint back-to-front through the
            // stack's one z-order: the clock, the floating band (initially
            // the business popup, the watch windows, the telegram toast, the
            // scout-reveal toast, the planning plaque, the reader; a press
            // raises its window), the week-ended interstitial, the tooltips
            // (the chip + the popup captions, front-most).
            overlays.draw(frame);
            // Game over: freeze the sim, roll the outcome cutscene once
            // (sub_72C570 end reels), then show the banner (spec §2/§4).
            if (world.outcome() != core::Outcome::None) {
                cmd.set_paused({true});
                if (!hof_scored) {
                    // observability: prove the game-over block ran
                    // (soaks previously never reached it — the open paper
                    // held the frame loop on the clip branch).
                    std::printf("[outcome] %s (outcome %d) at week %u - "
                                "running HoF pass\n",
                                outcome_label(world.outcome()),
                                static_cast<int>(world.outcome()),
                                world.week());
                    // W19-3: the final scorer pass — same weekly writer,
                    // now with the outcome latched it folds the humBonus /
                    // type-0-loss modifier in; the career-stamp dedupe
                    // replaces the running row with the final one.
                    hof_scored = true;
                    hof_score_write();
                }
                if (!outcome_reel_played) {
                    outcome_reel_played = true;
                    // R-11: the retail outcome sequence fades out at step 5
                    // (GameSession_EndAndPlayOutcome 0x72C570 @0x72C6BE),
                    // queues the outcome .smk (raw palette swaps — no
                    // ramp), and the verdict surface fades back in through
                    // the game.pal step-7 apply (0x405C4A at teardown).
                    // Mapped: fade-out(5) -> reel at black -> fade-in(7+arm)
                    // over the frozen city + verdict overlay.
                    transitions.begin(5, [&] {
                        const char* reel = outcome_video(world.outcome());
                        if (reel[0]) play_video(reel);
                    });
                }
                const bool won = core::outcome_is_win(world.outcome());
                const Rgba oc = won ? kGold : Rgba{220, 70, 70, 255};
                fill_rect_alpha(fb, 0, fb.h / 2 - 46, fb.w, 92, kPanel, 235);
                if (menu_font) {
                    menu_font->draw_centred(fb, fb.w / 2, fb.h / 2 - 34,
                                            outcome_label(world.outcome()), oc, 2);
                } else {
                    draw_text_centred(fb, fb.w / 2, fb.h / 2 - 30, 4, oc,
                                      outcome_label(world.outcome()));
                }
                // W19-5 restart wrappers under the verdict (§1.32: the
                // retail post-game "play same city again" /
                // next-city choices).
                hud_text(fb, ui_font ? &*ui_font : nullptr, fb.w / 2 - 208,
                         fb.h / 2 + 18, 2, kGrey,
                         "R - PLAY THIS CITY AGAIN   G - NEW CITY   "
                         "ESC FOR MENU");
            }
            if (pp_ui_on)
                platform::present_prof_add_ui(
                    std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - pp_ui_t0)
                        .count());
        }

        present_and_capture(false);
        ++frames;
        // Frame telemetry: fps + where the time goes (sim vs city draw).
        // Wall clock even under --fixed-dt: fps stays a real rate.
        perf_accum += wall_dt;
        perf_worst = std::max(perf_worst, wall_dt);
        ++perf_frames;
        if (perf_log && perf_accum >= 5.0 && perf_frames > 0 &&
            state == AppState::Playing) {
            const core::World::TickProfile& tp = world.tick_profile();
            const double n = tp.ticks ? static_cast<double>(tp.ticks) : 1.0;
            std::printf(
                "[perf] %.0f fps (worst %.0f ms) | sim %.1f ms/f, draw %.1f "
                "ms/f @ %dx%d | tick avg ms: civ %.2f ord %.2f mov %.2f trf "
                "%.2f alr %.2f (%llu ticks)\n",
                perf_frames / perf_accum, perf_worst * 1000.0,
                perf_sim * 1000.0 / perf_frames,
                perf_draw * 1000.0 / perf_frames, fb.w, fb.h,
                tp.civilians * 1000.0 / n, tp.orders * 1000.0 / n,
                tp.movement * 1000.0 / n, tp.traffic * 1000.0 / n,
                tp.alerts * 1000.0 / n,
                static_cast<unsigned long long>(tp.ticks));
            // Driver-model assert count: a non-zero driverless figure means
            // a gang car moved with nobody at the wheel (must stay 0; the
            // ambient traffic drives itself, AMBIENT-DRIVERS).
            const core::DrivingSystem& drv = world.driving();
            std::printf(
                "[driving] driverless-moves=%lld (assert 0) | journeys "
                "active %zu, started %d, done %d, aborted %d\n",
                drv.driverless_moves, drv.active_journeys(),
                drv.journeys_started, drv.journeys_completed,
                drv.journeys_aborted);
        }
        if (perf_accum >= 5.0) {
            perf_accum = perf_sim = perf_draw = perf_worst = 0.0;
            perf_frames = 0;
            sim_world.reset_tick_profile();   // frame-driver telemetry
        }
        if (cfg.max_frames > 0 && frames >= cfg.max_frames) break;
    }
    audio.stop_music();
    soundtrack.stop();
    // The mixer's volumes + mutes are written back
    // at shutdown (0x4BB7A0 from 0x72DD90) — never on a click.
    settings.set_int("MIXER_SFX_VOLUME", clip.opt.sfx_vol);
    settings.set_int("MIXER_CD_VOLUME", clip.opt.cd_vol);
    settings.set_int("MIXER_SFX_MUTE", clip.opt.sfx_mute ? 1 : 0);
    settings.set_int("MIXER_CD_MUTE", clip.opt.cd_mute ? 1 : 0);
    if (!cmd_log_path.empty()) {
        const std::vector<std::uint8_t> bytes = serialize(cmd_log);
        std::ofstream lf(cmd_log_path, std::ios::binary);
        lf.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
        std::printf("[cmdlog] %zu command(s) -> %s\n",
                    cmd_log.records().size(), cmd_log_path.c_str());
    }
    // ([app] exited stamp: the ExitStamp scope guard above prints it on
    // every return path — incl. reel-quit closes, round-8 soak obs-2.)
    return 0;
}

}  // namespace goc::game
