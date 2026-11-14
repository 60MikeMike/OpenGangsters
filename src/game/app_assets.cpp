// The scene-independent asset loads, moved verbatim out
// of app.cpp's run() prologue. The comments below are the load sites' own
// (spec anchors per bank); see app_assets.h for the member map.
#include "game/app_assets.h"

#include <cstdio>
#include <string>
#include <utility>

#include "assets/tooltips_dat.h"
#include "data/xtx/xtx.h"
#include "platform/vfs/vfs.h"

namespace goc::game {

bool AppAssets::load(const platform::Vfs& vfs) {
    auto palPath = vfs.resolve("Graphics/game.pal");
    auto tylPath = vfs.resolve("Graphics/Map Graphics/locations.tyl");
    auto datPath = vfs.resolve("Graphics/Map Graphics/locations.dat");
    if (!palPath || !tylPath || !datPath) { std::fprintf(stderr, "[app] missing art\n"); return false; }
    pal = assets::Palette::load_jasc(palPath->string());
    tiles = pal ? assets::TileBank::load_locations(tylPath->string(), *pal) : std::nullopt;
    templates = assets::LocationsDat::load(datPath->string());
    if (!tiles || !templates) { std::fprintf(stderr, "[app] art decode failed\n"); return false; }

    // Street furniture (optional; trees/lamps/hydrants over the ground pass).
    if (auto fPath = vfs.resolve("Graphics/VehicleAndStreetFurnitureSprites.dat"))
        furniture = assets::FurnitureBank::load(fPath->string(), *pal);
    if (!furniture)
        std::fprintf(stderr, "[app] furniture bank missing/unparsed - props skipped\n");

    // Person sprites (optional; police/civilians as paper-doll sprites).
    if (auto pPath = vfs.resolve("Graphics/PeopleSprites.dat"))
        people = assets::PeopleBank::load(pPath->string(), *pal);
    if (!people)
        std::fprintf(stderr, "[app] people bank missing/unparsed - marker fallback\n");

    // Gang-id diamonds over gang members (6id.spr; person overlay drawer) and
    // the person shadow blob (shadow.spr).
    if (auto p = vfs.resolve("Graphics/6id.spr"))
        gang_flags = assets::SpriteBank::load(p->string(), *pal);
    if (auto p = vfs.resolve("Graphics/shadow.spr"))
        shadow = assets::SpriteBank::load(p->string(), *pal);

    // Fire/damage decal bank (R-06): burning cells draw the Damage.dat
    // flame/scorch overlay once the view is wired in rebuild_view.
    if (auto p = vfs.resolve("Graphics/Damage.dat"))
        damage = assets::DamageBank::load(p->string(), *pal);
    if (!damage)
        std::fprintf(stderr,
                     "[app] Damage.dat missing/unparsed - fire decals off\n");

    // Combat tables (Hit/Damage) for the kill executors + the Crime table
    // for the justice pipeline + the Constants service (population targets,
    // election gates/costs, bribe quotes — loader 0x72AED0's 138 globals).
    if (auto dPath = vfs.resolve("Data")) {
        combat = data::HitDamageTables::load_from_dir(dPath->string());
        crime_table = data::CrimeTable::load_from_dir(dPath->string());
        game_constants = data::GameConstants::load_from_dir(dPath->string());
    }
    if (game_constants)
        std::printf("[app] Constants.txt: %zu values\n", game_constants->size());
    else
        std::fprintf(stderr, "[app] Constants.txt missing - stock values\n");
    // LastWeekReport.txt, 13 lines (0x437A50 reads 13 tokens
    // with 0x406483 and strdups them into +0x3F4..; city setup 0x654C50).
    if (auto raw = vfs.read("Data/LastWeekReport.xtx")) {
        const data::Bytes dec = data::xtx_decode(*raw);
        std::string line;
        for (const std::uint8_t b : dec) {
            if (b == '\n') {
                last_week_report.push_back(line);
                line.clear();
            } else if (b != '\r') {
                line.push_back(static_cast<char>(b));
            }
        }
        if (!line.empty()) last_week_report.push_back(line);
        if (last_week_report.size() > 13) last_week_report.resize(13);
    }
    // Business Suspicion.txt: 150 legal kinds x 15 illegal types cover matrix
    // (city ctor load @0x651936) — premises suspicion = cover x crime weight.
    if (auto raw = vfs.read("Data/Business Suspicion.xtx")) {
        data::Bytes dec = data::xtx_decode(*raw);
        suspicion_table =
            data::IntTable::parse(std::string(dec.begin(), dec.end()), 15);
    }
    if (suspicion_table)
        std::printf("[app] Business Suspicion: %zux%zu\n",
                    suspicion_table->rows(), suspicion_table->cols());
    else
        std::fprintf(stderr,
                     "[app] Business Suspicion.xtx missing - x4 default\n");
    // W19-2 generation/combat tables (§9): Cart.xtx melee
    // reactions (loader 0x464A80), Character Generation.xtx archetype
    // rolls (0x4F27D0), Hoods.xtx predefined named hoods (0x650EE0).
    if (auto p = vfs.resolve("Data/Cart.xtx"))
        cart_table = data::CartTable::load(p->string());
    if (auto p = vfs.resolve("Data/Character Generation.xtx"))
        chargen_table = data::CharGenTable::load(p->string());
    if (auto p = vfs.resolve("Data/Hoods.xtx"))
        hoods_table = data::HoodsTable::load(p->string());
    if (cart_table && chargen_table && hoods_table)
        std::printf("[app] gen tables: Cart %zu types, CharGen %zu "
                    "archetypes (w=%d), Hoods %zu\n",
                    cart_table->size(), chargen_table->size(),
                    chargen_table->total_weight(), hoods_table->size());
    else
        std::fprintf(stderr,
                     "[app] Cart/CharGen/Hoods.xtx missing - generation "
                     "fallbacks active\n");
    // Names.dat pools (loader 0x58DB50; the one Huffman+RLE Data file):
    // civilian owner names for the ownership display.
    if (auto p = vfs.resolve("Data/Names/Names.dat"))
        names_dat = data::NamesDat::load(p->string());
    if (names_dat)
        std::printf("[app] Names.dat: %zu groups, %zu nicknames\n",
                    names_dat->groups().size(), names_dat->nicknames().size());
    else
        std::fprintf(stderr, "[app] Names.dat missing - fallback name pool\n");

    // Actions.xtx: (animSet, action) -> animId remap driving the movement layer.
    if (auto aPath = vfs.resolve("Graphics/Actions.xtx"))
        actions = data::ActionsTable::load(aPath->string());
    if (!actions)
        std::fprintf(stderr, "[app] Actions.xtx missing - anim transitions default\n");

    // Original UI art: TextFont.spr is the default
    // panel/HUD text bank (byte-identical to Interface\640\Font.spr); the
    // LARGER Interface\800\Font.spr is the same face redrawn for 800/1024 —
    // installed as ui_font's hi-res twin so fractional page scales >~1.15x
    // render from the big master instead of upscaling 9px glyphs (the
    // "blocky menu text" report). TooltipFont.spr (13px LH) loads for the
    // small-overlay contexts the original used it in.
    if (auto p = vfs.resolve("Graphics/TextFont.spr")) {
        if (auto b = assets::SpriteBank::load(p->string(), *pal))
            ui_font = SprFont::from_bank(std::move(*b));
    }
    if (auto p = vfs.resolve("Graphics/Interface/800/Font.spr")) {
        if (auto b = assets::SpriteBank::load(p->string(), *pal))
            menu_font = SprFont::from_bank(std::move(*b));
    }
    // R12: the 800 set's degenerate 'V'/'v' letterforms (parallel stems,
    // 2-row taper) misread as 'U'/'u' anywhere off 1:1 — repair the banner
    // font here; the twin copy below is repaired inside set_hires_twin.
    if (menu_font) menu_font->apply_letterform_repairs();
    if (ui_font && menu_font) {
        // The twin is a COPY into ui_font (menu_font keeps serving the
        // outcome banner at integer scales).
        if (auto p = vfs.resolve("Graphics/Interface/800/Font.spr")) {
            if (auto b = assets::SpriteBank::load(p->string(), *pal))
                if (auto tw = SprFont::from_bank(std::move(*b)))
                    ui_font->set_hires_twin(std::move(*tw));
        }
    }
    if (auto p = vfs.resolve("Graphics/TooltipFont.spr")) {
        if (auto b = assets::SpriteBank::load(p->string(), *pal))
            tip_font = SprFont::from_bank(std::move(*b));
    }
    // Help\Tooltips.{idx,dat} hover captions (3). Index format
    // (verified against the shipped asset): u16 count, u32 0x0000CDCD pad,
    // then count x {u16 offset, u16 length} into the packed .dat blob.
    // Consumers: the building-panel strip + triplet (W19-5: reconciled to
    // the authored per-action rows — see draw_biz_tooltip) and the
    // verb-picker caption runs. Parse lives in assets/tooltips_dat (sweep:
    // bounded like the sibling loaders); a corrupt table refuses
    // and the fallback literals in the verb tables carry the captions.
    if (auto ip = vfs.resolve("Help/Tooltips.idx")) {
        if (auto dp = vfs.resolve("Help/Tooltips.dat")) {
            if (auto t = assets::load_tooltips(ip->string(), dp->string()))
                tooltips = std::move(*t);
        }
    }
    if (!tooltips.empty())
        std::printf("[app] Tooltips.dat: %zu captions\n", tooltips.size());
    // W19-5: Help\Help.{idx,dat} — the HELP topic pages (0x589EA0/0x589F90;
    // '~' -> newline applied at load). Reader surface: --dump-help N prints
    // a topic (QA/tooling); the retail help WINDOW chrome (0x7368C0/
    // 0x738F00) stays a register-B surface.
    if (auto ip = vfs.resolve("Help/Help.idx")) {
        if (auto dp = vfs.resolve("Help/Help.dat")) {
            if (auto t = assets::load_help(ip->string(), dp->string()))
                help_topics = std::move(*t);
        }
    }
    if (!help_topics.empty())
        std::printf("[app] Help.dat: %zu topics\n", help_topics.size());
    if (auto p = vfs.resolve("Graphics/Menu/Main Menu.bmp"))
        menu_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/Scenarios.bmp"))
        page_scen_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/Load Game.bmp"))
        page_load_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/Hall Of Fame1.bmp"))
        page_hof_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/Hall Of Fame2.bmp"))
        page_hof2_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/New Game Menu.bmp"))
        page_new_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/Change Details.bmp"))
        page_details_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/Game Options.bmp"))
        page_options_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/Short Game.bmp"))
        page_short_bmp = assets::load_bmp8(p->string());
    if (auto p = vfs.resolve("Graphics/Menu/Advanced Options.bmp"))
        page_adv_bmp = assets::load_bmp8(p->string());
    // Tutorials page 11 backdrop (builder 0x639D00).
    if (auto p = vfs.resolve("Graphics/Menu/Tutorial.bmp"))
        page_tut_bmp = assets::load_bmp8(p->string());
    if (menu_bmp) {
        // All 13 page BMPs ship near-identical ramps; the Main Menu palette
        // decodes the shared button faces.
        const assets::Palette mpal = assets::Palette::from_entries(menu_bmp->palette);
        if (auto p = vfs.resolve("Graphics/Menu/Menu Buttons.spr"))
            menu_buttons = assets::SpriteBank::load(p->string(), mpal);
        if (auto p = vfs.resolve("Graphics/Menu/Flags.spr"))
            menu_flags = assets::SpriteBank::load(p->string(), mpal);
    }
    if (!ui_font)
        std::fprintf(stderr, "[app] TextFont.spr missing - pixel font fallback\n");

    // Sprites.spr: window chrome + the in-game cursor set (§2.2/§5.2 — arrow
    // fr 8, pocket-watch busy fr 25-36).
    if (auto p = vfs.resolve("Graphics/Sprites.spr"))
        ui_chrome = assets::SpriteBank::load(p->string(), *pal);

    // Portrait catalog (Heads.dat + Faces\*.spr).
    // Two authoring palettes: head banks (skin ramps) follow the menu page BMP
    // palette; outfit banks (suits/hats/shirts in the assembly file table)
    // follow game.pal. Validated visually via --dump-portraits (natural skin,
    // dark suits, coloured shirts/ties across all 62 heads).
    {
        assets::Palette hp = *pal;
        if (page_details_bmp || menu_bmp) {
            const auto& src = page_details_bmp ? *page_details_bmp : *menu_bmp;
            hp = assets::Palette::from_entries(src.palette);
        }
        auto hd = vfs.resolve("Graphics/Menu/Heads.dat");
        auto fd = vfs.resolve("Graphics/Menu/Faces");
        // Fallback dir: head 60's lucky.spr ships only under Interface\640.
        auto fb = vfs.resolve("Graphics/Interface/640/Faces");
        if (hd && fd)
            heads_cat = assets::HeadsCatalog::load(
                hd->string(), fd->string(), hp, *pal,
                fb ? fb->string() : std::string());
        // The book's portraits on the 800 rung compose from the 800 art
        // at its own 80-px cell (Interface\800\Faces; 72x74 vs 56x59 frames),
        // not the 640-size Menu faces blown up 1.25x.
        auto hd8 = vfs.resolve("Graphics/Interface/800/Heads.dat");
        auto fd8 = vfs.resolve("Graphics/Interface/800/Faces");
        if (hd8 && fd8)
            heads_cat_hi = assets::HeadsCatalog::load(
                hd8->string(), fd8->string(), *pal, *pal, std::string());
        if (heads_cat)
            std::printf("[app] Heads.dat: %zu heads, %zu categories\n",
                        heads_cat->heads().size(), heads_cat->categories().size());
        else
            std::fprintf(stderr, "[app] Heads.dat missing/unparsed - no portraits\n");
    }

    // Clock window banks (CLOCK.spr 50 fr +
    // ClockButtons.spr 10 fr, decoded against game.pal).
    if (auto p = vfs.resolve("Graphics/CLOCK.spr"))
        clock_bank = assets::SpriteBank::load(p->string(), *pal);
    if (auto p = vfs.resolve("Graphics/ClockButtons.spr"))
        clock_btns = assets::SpriteBank::load(p->string(), *pal);

    // T17 medium-map POI banks (RA2-05/R-15 art half): Dots.spr
    // faction rings for the book map's unit layer, Headquarters.spr HQ/POI
    // icons for the book map + the ≤0.5-zoom overview band (the world
    // minimap that also drew them went with), and
    // MEDMAP_VEHICLES.spr (the spec's part c, adjudicated implementable —
    // the two retail mobile passes agree on the full frame table) for the
    // overview band's vehicle blips. Frame semantics in
    // present/views/poi_icons.h (probe: Dots 23 fr, Headquarters 39 fr,
    // MEDMAP_VEHICLES 120 fr).
    if (auto p = vfs.resolve("Graphics/Buttons.spr"))   // (0x4A5630)
        msgbox_buttons = assets::SpriteBank::load(p->string(), *pal);
    if (auto p = vfs.resolve("Graphics/Arrows.spr"))   // (0x6FE510)
        arrows_bank = assets::SpriteBank::load(p->string(), *pal);
    if (auto p = vfs.resolve("Graphics/Dots.spr"))
        dots_bank = assets::SpriteBank::load(p->string(), *pal);
    if (auto p = vfs.resolve("Graphics/Headquarters.spr"))
        hq_bank = assets::SpriteBank::load(p->string(), *pal);
    if (auto p = vfs.resolve("Graphics/MEDMAP_VEHICLES.spr"))
        medmap_bank = assets::SpriteBank::load(p->string(), *pal);
    // The Rooftop view's tile banks: mediumroofs.tyl
    // = 89 pairs x (A, B) 20x20, no header (map[500]/[501]); medborders.tyl
    // = a 4-byte count (13) + 13 x 20x20 (map+0x784, fr 0-7 read).
    if (auto p = vfs.resolve("Graphics/Map Graphics/mediumroofs.tyl"))
        roof_tiles = assets::TileBank::load_fixed(p->string(), 20, 20, *pal);
    if (auto raw = vfs.read("Graphics/Map Graphics/medborders.tyl"))
        if (raw->size() > 4) {
            raw->erase(raw->begin(), raw->begin() + 4);
            med_borders = assets::TileBank::decode_fixed(*raw, 20, 20, *pal);
        }
    // 102: the City Plan's banks: maptiles.tyl /
    // EcoOverlay.tyl = 80 x 32x32, no header (EcoOverlay read from offset 0,
    // @005C24FB; its all-zero pages 71-79 are the null pages the draw
    // skips); lowborders.tyl = a 4-byte count (8) + 8 x 32x32 (map+0x764).
    if (auto p = vfs.resolve("Graphics/Map Graphics/maptiles.tyl"))
        plan_tiles = assets::TileBank::load_fixed(p->string(), 32, 32, *pal);
    if (auto p = vfs.resolve("Graphics/Map Graphics/EcoOverlay.tyl"))
        eco_tiles = assets::TileBank::load_fixed(p->string(), 32, 32, *pal);
    if (auto raw = vfs.read("Graphics/Map Graphics/lowborders.tyl"))
        if (raw->size() > 4) {
            raw->erase(raw->begin(), raw->begin() + 4);
            low_borders = assets::TileBank::decode_fixed(*raw, 32, 32, *pal);
        }
    if (!dots_bank || !hq_bank)
        std::fprintf(stderr,
                     "[app] Dots.spr/Headquarters.spr missing - book-map "
                     "POI art falls back to flat dots\n");

    // Business popup furniture (BuildingWindow.spr: 26x25 buttons, photo
    // placeholder fr 9, stars fr 10/11).
    if (auto p = vfs.resolve("Graphics/BuildingWindow.spr"))
        bizwin_bank = assets::SpriteBank::load(p->string(), *pal);
    // WindowIcons.spr: the icon-strip art. The
    // business popup uses strip style 7 = fr 6 (four 24px action slots) +
    // fr 8 filler tile + per-slot overlays fr 64-67 (latched) / 68-71
    // (disabled plates).
    if (auto p = vfs.resolve("Graphics/WindowIcons.spr"))
        winicons_bank = assets::SpriteBank::load(p->string(), *pal);
    // 106: Graphics\TagButtons.spr (0x68DD00, string @007BAB64).
    if (auto p = vfs.resolve("Graphics/TagButtons.spr"))
        tag_buttons = assets::SpriteBank::load(p->string(), *pal);
    // (.2): the message reader's button bar (factory
    // case 21 layout 0x69AB90 loads Graphics\MessageButtons.spr: fr0 eye +
    // bin plate, fr1 nav plate, fr2-7 pressed, fr8-13 disabled).
    if (auto p = vfs.resolve("Graphics/MessageButtons.spr"))
        msg_buttons = assets::SpriteBank::load(p->string(), *pal);

    // Management clipboard piece banks (640 set,
    // decoded against game.pal — the in-game display palette).
    auto load_ibank = [&](const char* name) -> std::optional<assets::SpriteBank> {
        if (auto p = vfs.resolve(std::string("Graphics/Interface/640/") + name))
            return assets::SpriteBank::load(p->string(), *pal);
        return std::nullopt;
    };
    // W-D: the 800 art set — the presentation ladder's hi rung ([MSS]
    // §1.1/§1.4: retail >= 800x600 loads Interface\800; 1024 adds the
    // desk surround). Same record/frame model; the few re-authored frame
    // indices (badge fr66->67 etc.) are handled at their draw sites.
    auto load_ibank8 = [&](const char* name) -> std::optional<assets::SpriteBank> {
        if (auto p = vfs.resolve(std::string("Graphics/Interface/800/") + name))
            return assets::SpriteBank::load(p->string(), *pal);
        return std::nullopt;
    };
    mg_ll = load_ibank("LieutenantsLeftScreen.spr");
    mg_ll1 = load_ibank("LieutenantsLeftScreen1.spr");
    mg_lr = load_ibank("LieutenantsRightScreen.spr");
    mg_lr1 = load_ibank("LieutenantsRightScreen1.spr");
    mg_lwr1 = load_ibank("LawyerRightScreen1.spr");
    // W19-5: ClipboardScreen1.spr — the ledger page-marker art (fr 6/7,
    // the 5.34 17-px row markers at (276,290+17i)).
    mg_cb1 = load_ibank("ClipboardScreen1.spr");
    mg_lwl = load_ibank("LawyerLeftScreen.spr");
    mg_lwl1 = load_ibank("LawyerLeftScreen1.spr");
    mg_lwr = load_ibank("LawyerRightScreen.spr");
    mg_map = load_ibank("MapScreen.spr");
    mg_spres = load_ibank("sp_resources.spr");
    // SP_RESOURCES1 = the Resources plates + count digits (SP_Res1).
    mg_spres1 = load_ibank("SP_RESOURCES1.spr");
    // (.3): the job card's two plates.
    mg_os = load_ibank("OrderScreen.spr");   // The job card furniture
    mg_os1 = load_ibank("OrderScreen1.spr");
    // Orders-block strips: ClipboardB carries the
    // category tray (fr0 base + fr1..8 active tabs) and the 17 per-category
    // item runs; ClipboardC one 6-item run. Icon->kind assignment stays
    // provisional pending the live hover pass (§9 Q2).
    mg_cb = load_ibank("ClipboardB.spr");
    mg_cc = load_ibank("ClipboardC.spr");
    // Graphs-page banks (W-C): GraphScreen carries the 11 authored 32x32
    // button triples {normal, lit red-ring, cover} of the retail control
    // row (0x7A9DA8); GraphScreen1 fr0 is the 555x422 full-spread plate
    // (framed parchment canvas + scroll header + the four gang legend
    // plaques) — the row-3 "never loaded" fix.
    mg_gs = load_ibank("GraphScreen.spr");
    mg_gs1 = load_ibank("GraphScreen1.spr");
    mg_al = load_ibank("AccountantLeftScreen.spr");
    mg_ar = load_ibank("AccountantRightScreen.spr");
    mg_dp = load_ibank("DiplomacyScreen.spr");
    mg_dp1 = load_ibank("DiplomacyScreen1.spr");
    mg_al1 = load_ibank("AccountantLeftScreen1.spr");
    mgmt_ok = mg_ll && mg_ll1 && mg_lr && mg_lr1 && mg_lwr1;
    if (!mgmt_ok)
        std::fprintf(stderr, "[app] Interface/640 banks missing - clipboard off\n");
    // The hi-rung twins (mh_*). Absent files leave nullopt — the twin
    // resolver falls back to the 640 bank (never a hole).
    mh_ll = load_ibank8("LieutenantsLeftScreen.spr");
    mh_ll1 = load_ibank8("LieutenantsLeftScreen1.spr");
    mh_lr = load_ibank8("LieutenantsRightScreen.spr");
    mh_lr1 = load_ibank8("LieutenantsRightScreen1.spr");
    mh_lwr1 = load_ibank8("LawyerRightScreen1.spr");
    mh_cb1 = load_ibank8("ClipboardScreen1.spr");
    mh_lwl = load_ibank8("LawyerLeftScreen.spr");
    mh_lwl1 = load_ibank8("LawyerLeftScreen1.spr");
    mh_lwr = load_ibank8("LawyerRightScreen.spr");
    mh_map = load_ibank8("MapScreen.spr");
    mh_spres = load_ibank8("sp_resources.spr");
    mh_spres1 = load_ibank8("SP_RESOURCES1.spr");
    mh_cb = load_ibank8("ClipboardB.spr");
    mh_os = load_ibank8("OrderScreen.spr");
    mh_os1 = load_ibank8("OrderScreen1.spr");
    mh_cc = load_ibank8("ClipboardC.spr");
    mh_gs = load_ibank8("GraphScreen.spr");
    mh_gs1 = load_ibank8("GraphScreen1.spr");
    mh_al = load_ibank8("AccountantLeftScreen.spr");
    mh_ar = load_ibank8("AccountantRightScreen.spr");
    mh_dp = load_ibank8("DiplomacyScreen.spr");
    mh_dp1 = load_ibank8("DiplomacyScreen1.spr");
    mh_al1 = load_ibank8("AccountantLeftScreen1.spr");
    // The 1024 desk surround (newspaper1024.bmp: the authored desk with
    // the red book cover — [MSS] §1.1's 1024 composition; PAGEBOTTOM.spr
    // fr0 = the strip that patches the book's bottom edge with the
    // watch/strap band).
    if (auto p = vfs.resolve("Graphics/Interface/800/newspaper1024.bmp"))
        desk1024_bmp = assets::load_bmp8(p->string());
    mh_pagebottom = load_ibank8("PAGEBOTTOM.spr");
    hi_ok = mh_ll && mh_ll1 && mh_lr && mh_lr1 && mh_lwr1;
    if (!hi_ok)
        std::fprintf(stderr,
                     "[app] Interface/800 banks missing - 640 art at every "
                     "size\n");

    // Newspaper page assets: full-page BMP +
    // NewsScreen piece banks + the three SP fonts (50/40/29 px).
    if (auto p = vfs.resolve("Graphics/Interface/640/NEWSPAPER.bmp"))
        news_bmp = assets::load_bmp8(p->string());
    news_bank = load_ibank("NewsScreen.spr");
    news1_bank = load_ibank("NewsScreen1.spr");
    sav_bank = load_ibank("SaveAndLoad.spr");
    sav1_bank = load_ibank("SaveAndLoad1.spr");
    // W-D hi twins for the news/save spreads (the 800 newspaper.bmp is
    // the same layout re-authored at 800x600).
    if (auto p = vfs.resolve("Graphics/Interface/800/newspaper.bmp"))
        news8_bmp = assets::load_bmp8(p->string());
    mh_news = load_ibank8("NewsScreen.spr");
    mh_news1 = load_ibank8("NewsScreen1.spr");
    mh_sav = load_ibank8("SaveAndLoad.spr");
    mh_sav1 = load_ibank8("SaveAndLoad1.spr");
    if (auto b = load_ibank("SP_HEADLINE_FONT.spr"))
        sp_headline = SprFont::from_bank(std::move(*b));
    if (auto b = load_ibank("SP_TITLE_FONT.spr"))
        sp_title = SprFont::from_bank(std::move(*b));
    if (auto b = load_ibank("SP_LEADER_FONT.spr"))
        sp_leader = SprFont::from_bank(std::move(*b));
    // (1): mgmt_load_newspaper_fonts 0x5FEDF0 zeroes each SP font's
    // inter-glyph spacing (sub_40297D(0) after every load) — the newsprint
    // glyphs set solid. Measured on the retail paper (sweep7_week1_paper_
    // front.png): the 31-char headline inks 531 px, the 1-px default
    // spacing measured it 564 and wrapped "TOWN!" off its 534-px block.
    for (auto* f : {&sp_headline, &sp_title, &sp_leader})
        if (*f) (*f)->set_spacing(0);

    // UI sounds (Sound.dat loader preloads Click/NotValid/
    // IncommingMessage as static .raw buffers).
    if (auto p = vfs.resolve("Sound/Click.raw"))
        snd_click = platform::load_raw_sound(p->string());
    if (auto p = vfs.resolve("Sound/NotValid.raw"))
        snd_invalid = platform::load_raw_sound(p->string());
    if (auto p = vfs.resolve("Sound/IncommingMessage.raw"))
        snd_message = platform::load_raw_sound(p->string());

    // ---- authentic sound events ----
    // The packed Sound.dat archive (played by def INDEX through the authentic
    // event->clip tables in game/sound_events) + the Log.dat pan curve.
    if (auto p = vfs.resolve("Sound/Sound.dat"))
        sound_dat = assets::SoundDat::load(p->string());
    if (sound_dat)
        std::printf("[app] Sound.dat: %zu clips @ %d Hz\n", sound_dat->size(),
                    sound_dat->sample_rate());

    // Anim shapes for the movement core (frame counts + stride bytes per facing).
    if (people) {
        anim_shapes.resize(people->anim_count());
        for (std::size_t a = 0; a < people->anim_count(); ++a) {
            const assets::PeopleAnim& anim = people->anim(a);
            anim_shapes[a].resize(anim.size());
            for (std::size_t f = 0; f < anim.size(); ++f) {
                core::AnimFacingShape sh;
                sh.n_frames = static_cast<std::uint8_t>(anim[f].frames.size());
                sh.strides.assign(anim[f].rates.begin(), anim[f].rates.end());
                anim_shapes[a][f] = std::move(sh);
            }
        }
    }

    // Business names for the info panel (the weekly economy itself runs on the
    // scenario's own section-1 state inside the World).
    if (auto raw = vfs.read("Data/Economics.xtx")) {
        data::Bytes dec = data::xtx_decode(*raw);
        econ = data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
    }
    return true;
}

}  // namespace goc::game
