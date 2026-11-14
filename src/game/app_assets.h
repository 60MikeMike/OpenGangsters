// The app's scene-independent asset set — every art bank,
// font, data table and UI sound app.cpp's run() used to load inline in its
// prologue, owned by ONE object. Loaded once at boot from the install
// (read-only VFS); nothing here depends on the loaded scene. Absent optional
// files leave their member empty (each consumer has a documented fallback);
// only the core art set (game.pal + locations.tyl/.dat) is fatal.
//
// The per-bank spec anchors live at the load sites (app_assets.cpp).
#pragma once

#include <optional>
#include <string>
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
#include "assets/tyl/tyl.h"
#include "core/move/movement.h"
#include "data/names/names_dat.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"
#include "game/spr_font.h"
#include "platform/audio/audio.h"

namespace goc::platform {
class Vfs;
}

namespace goc::game {

struct AppAssets {
    // ---- the world view's art (fatal set first) ----------------------------
    std::optional<assets::Palette> pal;              // Graphics/game.pal
    std::optional<assets::TileBank> tiles;           // locations.tyl
    std::optional<assets::LocationsDat> templates;   // locations.dat
    std::optional<assets::FurnitureBank> furniture;
    std::optional<assets::PeopleBank> people;
    std::optional<assets::SpriteBank> gang_flags, shadow;   // 6id / shadow
    std::optional<assets::DamageBank> damage;

    // ---- data tables the World is injected with ----------------------------
    std::optional<data::HitDamageTables> combat;
    std::optional<data::CrimeTable> crime_table;
    std::optional<data::GameConstants> game_constants;
    std::optional<data::IntTable> suspicion_table;   // Business Suspicion
    std::optional<data::CartTable> cart_table;
    std::optional<data::CharGenTable> chargen_table;
    std::optional<data::HoodsTable> hoods_table;
    std::optional<data::NamesDat> names_dat;
    std::optional<data::ActionsTable> actions;
    std::optional<data::EconomicsTable> econ;        // Economics.xtx
    core::AnimBankShape anim_shapes;                 // from the people bank

    // ---- fonts + help text --------------------------------------------------
    // ui_font = TextFont.spr with the Interface\800 Font.spr hi-res twin;
    // menu_font = the 800 Font.spr (letterform-repaired); tip_font =
    // TooltipFont.spr; sp_* = the newspaper's three SP fonts.
    std::optional<SprFont> ui_font, menu_font, tip_font;
    std::optional<SprFont> sp_headline, sp_title, sp_leader;
    std::vector<std::string> tooltips;      // Help\Tooltips.{idx,dat}
    std::vector<std::string> help_topics;   // Help\Help.{idx,dat}
    // Data\LastWeekReport's 13 boss-report lines (0x437A50 ->
    // the event log +0x3F4), the 0x439B30 report-page templates.
    std::vector<std::string> last_week_report;

    // ---- front-end menu pages ----------------------------------------------
    std::optional<assets::Bmp8> menu_bmp, page_scen_bmp, page_load_bmp,
        page_hof_bmp, page_hof2_bmp, page_new_bmp, page_details_bmp,
        page_options_bmp, page_short_bmp, page_adv_bmp, page_tut_bmp;
    std::optional<assets::SpriteBank> menu_buttons;
    std::optional<assets::SpriteBank> menu_flags;   // the gang-flag pairs

    // ---- window chrome, portraits, floating windows ------------------------
    std::optional<assets::SpriteBank> ui_chrome;     // Sprites.spr (+cursors)
    std::optional<assets::HeadsCatalog> heads_cat;
    std::optional<assets::HeadsCatalog> heads_cat_hi;   // Interface\800
    std::optional<assets::SpriteBank> clock_bank, clock_btns;
    std::optional<assets::SpriteBank> dots_bank, hq_bank, medmap_bank;
    // Graphics\Arrows.spr, the list boxes' scroll arrows (0x6FE510).
    std::optional<assets::SpriteBank> arrows_bank;
    std::optional<assets::TileBank> roof_tiles, med_borders;   // Rooftop
    // 102: the City Plan's banks (map+0x52C / +0x648 / +0x764).
    std::optional<assets::TileBank> plan_tiles, eco_tiles, low_borders;
    // The factory message box's button art (MsgBoxWindow_LoadButtonsSpr
    // 0x4A5630 loads Graphics\\Buttons.spr; the button-set codes of
    // MsgBoxWindow_Build 0x4A5830 index it: 6/8 thumbs up/down = the YES/NO
    // pair, 10 thumbs up = OK, 4 thumbs down; +1 = the red-ringed face).
    std::optional<assets::SpriteBank> msgbox_buttons;
    std::optional<assets::SpriteBank> bizwin_bank, winicons_bank;
    // 106: the type-8 tagged list's two tabs (0x68DD00).
    std::optional<assets::SpriteBank> tag_buttons;
    // Graphics\MessageButtons.spr (the reader bar, 0x69AB90).
    std::optional<assets::SpriteBank> msg_buttons;

    // ---- the management book: the 640 set (mg_*) and its 800 twins (mh_*) --
    std::optional<assets::SpriteBank> mg_ll, mg_ll1, mg_lr, mg_lr1, mg_lwr1,
        mg_cb1, mg_lwl, mg_lwl1, mg_lwr, mg_map, mg_spres, mg_cb, mg_cc, mg_os, mg_os1, mg_ar, mg_dp, mg_dp1,
        mg_gs, mg_gs1, mg_spres1;
    // The accountant LEFT page banks (AccountantLeftScreen /
    // AccountantLeftScreen1 — the 0x4747C0 AcctLeft / AcctLeft1 records).
    std::optional<assets::SpriteBank> mg_al, mg_al1, mh_al, mh_al1;
    std::optional<assets::SpriteBank> mh_ll, mh_ll1, mh_lr, mh_lr1, mh_lwr1,
        mh_cb1, mh_lwl, mh_lwl1, mh_lwr, mh_map, mh_spres, mh_cb, mh_cc, mh_os, mh_os1, mh_ar, mh_dp, mh_dp1,
        mh_gs, mh_gs1, mh_spres1;
    std::optional<assets::Bmp8> desk1024_bmp;        // the 1024 desk surround
    std::optional<assets::SpriteBank> mh_pagebottom;   // the paper's 1024 cap
    // The book is drawable at all (the 640 core banks loaded) / the 800 rung
    // has its core twins.
    bool mgmt_ok = false;
    bool hi_ok = false;

    // ---- newspaper + save vault --------------------------------------------
    std::optional<assets::Bmp8> news_bmp, news8_bmp;
    std::optional<assets::SpriteBank> news_bank, news1_bank, sav_bank,
        sav1_bank;
    std::optional<assets::SpriteBank> mh_news, mh_news1, mh_sav, mh_sav1;

    // ---- sounds --------------------------------------------------------------
    platform::SoundBuffer snd_click, snd_invalid, snd_message;   // UI .raw
    std::optional<assets::SoundDat> sound_dat;   // the event clip archive

    // Load everything from the install (stdout/stderr report each bank like
    // the inline loads did). false = the fatal art set is missing or
    // undecodable — the app exits 1.
    bool load(const platform::Vfs& vfs);
};

}  // namespace goc::game
