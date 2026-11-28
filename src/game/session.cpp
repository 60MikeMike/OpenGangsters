// The session lifecycle (session.h), moved verbatim out of app.cpp's
// run(): inject_tables, rebuild_view, load_scene, generate_scene,
// boot_ai_difficulty, echo_sim_config, reload_session_from_save, the boot
// session and start_scene's pick dispatch (code-only renames; each body's
// comments are its own).
#include "game/session.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

#include "core/map/city_gen.h"
#include "core/sim/sim_log.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "data/scenario/scenario_load.h"
#include "data/xtx/xtx_tables.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_dumps.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/book_tables.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"

namespace goc::game {

// Data-table injection shared by every world-build path (the session
// lifecycle writes the World itself).
void Session::inject_tables() {
    if (assets_.actions) world_.set_actions_table(&*assets_.actions);
    if (assets_.combat) world_.set_combat_tables(&*assets_.combat);
    if (assets_.crime_table) world_.set_crime_table(&*assets_.crime_table);
    if (assets_.game_constants) world_.set_constants(&*assets_.game_constants);
    if (assets_.suspicion_table) world_.set_suspicion_table(&*assets_.suspicion_table);
    if (assets_.cart_table) world_.set_cart_table(&*assets_.cart_table);      // W19-2
    if (assets_.chargen_table) world_.set_chargen_table(&*assets_.chargen_table);
    if (assets_.hoods_table) world_.set_hoods_table(&*assets_.hoods_table);
    if (assets_.names_dat) world_.set_names(&*assets_.names_dat);
    // Police roster formers read the Economics.xtx guard/patrol/post
    // quota columns; without the table they fall back to civic defaults.
    world_.set_economics_table(assets_.econ ? &*assets_.econ : nullptr);
    if (!assets_.anim_shapes.empty()) world_.set_anim_shapes(assets_.anim_shapes);
    // The 0x666CC0 appearance tables — the in-game
    // portrait catalog dword_7C0018 (Interface\640\Heads.dat; the shipped
    // Menu\Heads.dat the app already parses is byte-identical, SHA-256
    // 2A52E161...) and the PeopleSprites pools (map+0x930). Copied in once;
    // runtime civilians / hires / citygen then retire the rand%400 row.
    if (!world_.appearance_tables().ready() && assets_.heads_cat &&
        assets_.people) {
        core::PersonLookTables t;
        for (const auto& cat : assets_.heads_cat->categories())
            t.categories.push_back({cat.male_heads, cat.female_heads});
        for (const auto& h : assets_.heads_cat->heads()) {
            core::PersonLookTables::Head th;
            for (std::size_t k = 0;
                 k < th.feat_count.size() && k < h.feat_count.size(); ++k)
                th.feat_count[k] = h.feat_count[k];
            th.pool = static_cast<std::int16_t>(h.pool);
            t.heads.push_back(th);
        }
        for (const auto& pl : assets_.people->pools())
            t.pools.push_back({pl.a, pl.b});
        world_.set_appearance_tables(std::move(t));
    }
    // 9d: the per-(type, part, facing) phase counts of the
    // Furniture.dat type records (city+0x940 [16*type + 12] byte +2).
    if (!world_.vehicle_aux_table().ready() && assets_.furniture) {
        core::VehicleAuxTable t;
        t.max.resize(assets_.furniture->type_count());
        t.off.resize(t.max.size());
        for (std::size_t ty = 0; ty < t.max.size(); ++ty)
            for (const auto& aux : assets_.furniture->type(ty).aux) {
                std::vector<std::uint8_t> per;
                std::vector<core::VehicleAuxTable::Off> offs;
                for (const auto& sub : aux.subs) {
                    per.push_back(static_cast<std::uint8_t>(
                        sub.parts.size() > 255 ? 255 : sub.parts.size()));
                    offs.push_back({static_cast<std::int8_t>(sub.s0),
                                    static_cast<std::int8_t>(sub.s1)});
                }
                t.max[ty].push_back(std::move(per));
                t.off[ty].push_back(std::move(offs));
            }
        world_.set_vehicle_aux_table(std::move(t));
    }
}

// Post-load view rebuild — shared by the scenario loader and the
// procedural New Game path (both end in the same in-memory World).
void Session::rebuild_view(const std::string& name) {
    // The grid's cell storage is reallocated on load; the view pre-sorts
    // cell pointers, so it must be rebuilt.
    view = std::make_unique<present::IsoView>(*world_.grid(), *assets_.tiles, *assets_.templates);
    if (assets_.furniture) view->set_furniture(&*assets_.furniture);
    if (assets_.people) view->set_people(&*assets_.people);
    if (assets_.gang_flags) view->set_gang_flags(&*assets_.gang_flags);
    if (assets_.shadow) view->set_shadow(&*assets_.shadow);
    if (assets_.damage) view->set_damage(&*assets_.damage);   // R-06 fire decals
    // The session's street window starts with the cut-away master ON
    // (0x72BA90 -> 0x650EE0 sets map+0x2534 = 1 at 0x651AAD; B toggles it,
    // 0x709380 L361-365). Every scene (re)load rebuilds the view, so a load
    // resets it like retail's per-session window construction.
    view->set_cutaway(true);
    view->set_entities(&world_.entities());
    view->set_projectiles(&world_.fire().projectiles());
    // The +3 kerb drop reads the movement system's section-11
    // quadrant masks (same plane 0x606450 consults).
    view->set_walk_quadrants(world_.movement().walk_quad_rows().data());
    view->iso_extent(minx, miny, maxx, maxy);
    // No building icons or vehicle blips on the street view: retail draws
    // them only in its Rooftop view (user reports 2026-11-12; the Rooftop and
    // City Plan windows wire their own). the always-on world
    // minimap and its supersampled ground cache are gone (recode-only;
    // retail's whole-city views are the on-demand type-0 panel / the book
    // City-Maps child).
    // game.pal for the strip's cell-tint layers (Land Value).
    if (assets_.pal) view->set_palette(&*assets_.pal);
    scene_name = name;
    std::printf("[app] %s: %ux%u blocks, %zu cells, %zu gangs, %zu entities%s\n",
                name.c_str(), world_.grid()->width(), world_.grid()->height(),
                world_.grid()->cell_count(), world_.gangs().size(),
                world_.entities().size(),
                world_.economy() ? "" : " (no section-1 economy)");
    for (const core::GangDef& g : world_.gangs())
        std::printf("[app]   gang '%s' HQ %d,%d%s\n", g.name.c_str(),
                    g.hq_col, g.hq_row, g.human ? " (human)" : "");
}

bool Session::load_scene(const std::string& name) {
    // "save:<file>" entries load original savegames; "tutorial:<stem>"
    // entries load Tutorials\<stem>.dat (save-dialect containers,
    // 18_scenario_files §5.4). The dialect is sniffed per stream below,
    // so a mislabeled or re-authored file still routes correctly.
    const bool is_save = name.rfind("save:", 0) == 0;
    const bool is_tutorial = name.rfind("tutorial:", 0) == 0;
    std::optional<std::vector<std::uint8_t>> dat;
    if (is_save)
        dat = vfs_.read("Saved Games/" + name.substr(5));
    else if (is_tutorial)
        dat = vfs_.read("Tutorials/" + name.substr(9) + ".dat");
    else
        dat = vfs_.read("Scenarios/" + name + ".dat");
    if (!dat) { std::fprintf(stderr, "[app] cannot read %s\n", name.c_str()); return false; }
    std::vector<data::Section> secs;
    try {   // decompress/parse throw on corrupt containers (size caps)
        data::Bytes decomp = data::decompress(*dat);
        data::parse_sections(decomp, secs);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "[app] corrupt scenario %s: %s\n",
                     name.c_str(), ex.what());
        return false;
    }
    // Dialect routing: tutorials fingerprint as saves; a path-based
    // default covers containers too damaged to sniff.
    const bool dialect_save =
        data::detect_save_dialect(secs, is_save || is_tutorial);
    if (dialect_save != (is_save || is_tutorial))
        std::printf("[app] %s: dialect sniff says %s-dialect, routing so\n",
                    name.c_str(), dialect_save ? "save" : "scenario");
    inject_tables();
    ++world_builds_;   // The live scene is torn down from here
    if (!world_.load(secs, dialect_save) || !world_.grid()) {
        std::fprintf(stderr, "[app] world load failed for %s\n", name.c_str());
        return false;
    }
    // Retail-save runtime overlay (the "save:"
    // import lane + item 10 for the week-1 tutorials): the
    // filed world-side appliers landed as World::apply_retail_overlay
    // (wave-6 world-state lane) — week counter (s2+42), RNG reseed
    // (s2+0), per-gang weekly ledger rows, the mayor/
    // runsForOffice/convicted/straight-weeks latches, the +1324
    // hostility-event window (all-zero in authentic
    // saves), and the section-18 graphs history.
    if (dialect_save) {
        world_.apply_retail_overlay();
        if (is_save) {
            std::string hg;
            long long cash = 0;
            for (const core::GangDef& g : world_.gangs())
                if (g.human) { hg = g.name; cash = g.cash; break; }
            std::printf(
                "[import] %s: week %u, human gang '%s' $%lld, mayor %d "
                "(retail runtime overlay incl. ledger/history/RNG; "
                "saves forward as GOCS)\n",
                name.c_str(), world_.week(), hg.c_str(), cash,
                world_.politics().mayor_gang);
        }
    }
    rebuild_view(name);
    return true;
}

// Procedural New Game (core/map/city_gen — the 0x5330C0/0x654C50 port):
// generate a city from the Data\*.xtx economics tables + the street-name
// pools and drop into it exactly like a loaded scenario.
// `ai_difficulty` = the opponents byte (city+0x25BD) the GangCommand
// ctor's personality band roll keys on (0x6CAB20 @0x6CB1DD — SG4-04:
// the band used to read the ECONOMY selector, and the --ai/settings
// override only landed AFTER generation, so it could never reach the
// personality rolls).
// `ident` (GOCS v24 generation identity): a save's recorded generation
// inputs — when the regeneration chain (cold menu-load / Continue /
// in-session F9) rebuilds a "New City #<seed>" scene, the FILE's leader
// name + garage stock vector replay instead of the live session's
// settings/leftovers, so the rebuilt store matches the save
// byte-for-byte whatever topology loads it (the wave-13 v0.13.132
// caveat, closed v0.13.134/135). nullptr (fresh starts, pre-v24 files)
// keeps the legacy knobs.
// F4 (GOCS v62): the identity also carries the generator's other
// inputs — the economy band, the opponents AI (0x6CAB20's band byte: it
// rolls the gangs' profiles), the starting cash and the starting crew.
// They came from the menu and the settings store as they stood at LOAD
// time, so a save reloaded under another menu grew another city beneath
// its snapshot. With `ident->has_session` the file's four replace the
// arguments and the settings; an older file keeps the caller's.
bool Session::generate_scene(std::uint32_t seed, int difficulty,
                             int ai_difficulty,
                             const std::string& player_name,
                             const core::SaveGenIdentity* ident) {
    auto data_dir = vfs_.resolve("Data");
    if (!data_dir) {
        std::fprintf(stderr, "[app] new-game: no Data dir\n");
        return false;
    }
    auto econ_tables = data::EconomyTables::load_from_dir(data_dir->string());
    if (!econ_tables) {
        // The original aborts the same way ("Unable to start game as I
        // can't access the economic model").
        std::fprintf(stderr, "[app] new-game: economics tables failed\n");
        return false;
    }
    core::AppearanceTables app_tables;
    app_tables.cat_base = assets_.templates->category_base();
    app_tables.table_d = assets_.templates->table_d();
    app_tables.table_e = assets_.templates->table_e();
    app_tables.defs.reserve(assets_.templates->build_templates().size());
    for (const auto& bt : assets_.templates->build_templates())
        app_tables.defs.push_back({bt.variants, bt.base_tile});
    for (const auto& cg : assets_.templates->choice_groups())
        app_tables.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
    std::vector<std::string> ver_pool, hor_pool;
    core::load_street_pools(data_dir->string(), ver_pool, hor_pool);
    core::CityGenParams params;
    params.width = cfg_.new_game_w;
    params.height = cfg_.new_game_h;
    params.seed = seed ? seed : 1u;
    const bool own_inputs = ident && ident->present && ident->has_session;
    params.difficulty =
        std::clamp(own_inputs ? ident->gen_economy : difficulty, 0, 2);
    params.ai_difficulty =
        std::clamp(own_inputs ? ident->opponents_ai : ai_difficulty, 0, 3);
    params.player_name =
        ident && ident->present && !ident->leader_name.empty()
            ? ident->leader_name
            : player_name;
    // ROSTER-B3 (GOCS v80): a pre-v80 save's city is the merged-roster generator's.
    params.merged_roster_pre_v80 = ident && core::regen_merged_roster(*ident);
    // G2B (W5.4, GOCS v88): a pre-v88 save's city is the pre-v88 generator's; a v88 save
    // replays its own blob identity, a fresh start takes the menu's (set_leader_blob).
    params.generator_pre_v88 = ident && core::regen_pre_v88(*ident);
    // V3 (GEN-ROSTER-B, GOCS v91): a pre-v91 save's city is the pre-v91 generator's. A save's
    // blob carries no face word (the body's v38 tail restores the command's +0x24).
    params.generator_pre_v91 = ident && core::regen_pre_v91(*ident);
    // Y4 (GEN-ROSTER-B (3), GOCS v93): a pre-v93 save's starting cars are on the lane berth.
    params.generator_pre_v93 = ident && core::regen_pre_v93(*ident);
    if (ident && ident->version >= 88) {
        params.leader.first = ident->leader_first;
        params.leader.nick = ident->leader_nick;
        params.leader.last = ident->leader_last;
        params.leader.female = ident->leader_female;
        params.leader.ethnic = ident->leader_ethnic;
    } else if (!ident || ident->version == 0) {
        params.leader = leader_blob_;
    }
    // New Game knobs (F6 sliders / §A.8): DEFAULT_MONEY -> city[2416],
    // DEFAULT_HOODS -> city[2417] (2..50 clamp inside the generator).
    // The store is the single source of truth — the menu persists every
    // slider change before a game can start.
    params.starting_cash =
        std::clamp(settings_.get_int("DEFAULT_MONEY", 6000), 3000, 10000);
    params.starting_crew =
        std::clamp(settings_.get_int("DEFAULT_HOODS", 6), 6, 10);
    if (own_inputs) {   // The writer's own, as its victory block kept them
        params.starting_cash = ident->starting_cash;
        params.starting_crew = ident->starting_hoods;
    }
    // The generator rolls the citizens' looks through 0x666CC0 too.
    inject_tables();
    if (world_.appearance_tables().ready())
        params.person_looks = &world_.appearance_tables();
    auto result = core::generate_city(
        params, *econ_tables, &app_tables,
        assets_.names_dat ? &*assets_.names_dat : nullptr, ver_pool, hor_pool,
        assets_.game_constants ? &*assets_.game_constants : nullptr,
        assets_.chargen_table ? &*assets_.chargen_table : nullptr,
        assets_.crime_table ? &*assets_.crime_table : nullptr,
        assets_.suspicion_table ? &*assets_.suspicion_table : nullptr);
    if (!result) {
        std::fprintf(stderr, "[app] new-game: generation failed\n");
        return false;
    }
    std::printf(
        "[citygen] seed %u: %dx%d, layout %d (river %d rail %d), "
        "aveC {%d,%d,%d,%d} aveR {%d,%d,%d,%d}, centre (%d,%d), "
        "%zu POIs, %d district blocks, %d masters, %zu road vertices\n",
        params.seed, params.width, params.height, result->layout,
        result->has_river ? 1 : 0, result->has_rail ? 1 : 0,
        result->avenue_cols[0], result->avenue_cols[1],
        result->avenue_cols[2], result->avenue_cols[3],
        result->avenue_rows[0], result->avenue_rows[1],
        result->avenue_rows[2], result->avenue_rows[3], result->centre_bx,
        result->centre_by, result->pois.size(), result->district_blocks,
        result->business_masters, result->vertex_slots.size());
    // --dump-citygen: the oracle's block map (game/app_dumps).
    if (!cfg_.dump_citygen.empty())
        write_citygen_dump(cfg_.dump_citygen, params, *result);
    // Short Game victory override (H9 sim consumer): DEFAULT_GAMETYPE
    // 1/2/3 replaces the sandbox victory with the territory/wealth/power
    // targets — World::evaluate_weekly_outcome already scores types 1-3.
    // DEFAULT_TERRITORY ("Businesses") is staged on the victory block for
    // the generator's start-business pass (not consumed yet).
    {
        const int gametype =
            std::clamp(settings_.get_int("DEFAULT_GAMETYPE", 0), 0, 3);
        if (gametype != 0) {
            result->victory.type = gametype;
            result->victory.target_blocks = std::clamp(
                settings_.get_int("DEFAULT_SGTERRITORY", 100), 100, 500);
            result->victory.target_assets = std::clamp(
                settings_.get_int("DEFAULT_SGWEALTH", 100000), 100000,
                500000);
            result->victory.target_weeks = std::clamp(
                settings_.get_int("DEFAULT_SGPOWER", 20), 20, 100);
            std::printf(
                "[citygen] short game type %d (blocks %d / assets %lld / "
                "weeks %d)\n",
                result->victory.type, result->victory.target_blocks,
                static_cast<long long>(result->victory.target_assets),
                result->victory.target_weeks);
        }
        result->victory.starting_blocks =
            std::clamp(settings_.get_int("DEFAULT_TERRITORY", 1), 1, 10);
    }
    inject_tables();
    std::array<int, 4> ident_garage{};
    const std::array<int, 4>* garage_seed = nullptr;
    if (ident && ident->present) {
        for (std::size_t g = 0; g < 4; ++g)
            ident_garage[g] = static_cast<int>(ident->garages[g]);
        garage_seed = &ident_garage;
        std::printf(
            "[app] regen identity (v24): leader '%s', garages "
            "%d/%d/%d/%d\n",
            params.player_name.c_str(), ident_garage[0], ident_garage[1],
            ident_garage[2], ident_garage[3]);
        if (own_inputs)
            std::printf(
                "[app] regen identity (v62): economy band %d, opponents AI "
                "%d, cash %d, crew %d\n",
                params.difficulty, params.ai_difficulty, params.starting_cash,
                params.starting_crew);
    }
    ++world_builds_;   // The live scene is torn down from here
    if (!world_.load_generated(std::move(result->grid),
                              std::move(result->econ),
                              std::move(result->gangs),
                              std::move(result->entities),
                              result->victory, garage_seed) ||
        !world_.grid()) {
        std::fprintf(stderr, "[app] new-game: world install failed\n");
        return false;
    }
    // U1: the generator's street names reach the grid —
    // the 0x60C590 street composer needs them; generated sessions
    // previously fell back to the "Block (c,r)" coordinate form on
    // every location line. (Session lifecycle; World has no non-const
    // grid accessor — the install belongs in World::load_generated,
    // a sim-lane follow-up.)
    const_cast<core::CityGrid*>(world_.grid())
        ->set_street_names(std::move(result->street_ver),
                           std::move(result->street_hor));
    cmd_.set_economy_strength({ui::kEconomyPct[params.difficulty]});
    // The session AI-difficulty byte = the SAME value generation just
    // rolled the personality bands with (SG4-04: the two must agree —
    // the old post-generation settings read let them diverge).
    cmd_.set_opponents_ai({params.ai_difficulty});
    const std::string title =
        "New City #" + std::to_string(params.seed);
    rebuild_view(title);
    return true;
}

// Effective boot-path AI difficulty: the --ai override (QA session
// knob, v0.13.35) wins over the settings default — resolved BEFORE
// generation so the personality band roll sees it (SG4-04).
int Session::boot_ai_difficulty() const {
    if (cfg_.ai_override >= 0) return std::clamp(cfg_.ai_override, 0, 3);
    return std::clamp(settings_.get_int("DEFAULT_OPPONENTS", 1), 0, 3);
}

// One-line "[sim] config" echo of the session difficulty knobs actually
// applied (observability: soak logs previously could not tell a
// Passive-floor run from a Normal one without code forensics).
void Session::echo_sim_config(const char* origin) const {
    core::sim_log("config[%s]: scene '%s' opponents %d (%s) economy %d%%",
                  origin, scene_name.c_str(), world_.opponents_ai(),
                  ui::kOpponentNames[std::clamp(world_.opponents_ai(), 0,
                                                3)],
                  world_.economy_strength());
}

// QA4- in-session GOCS loads (F9 quickload + the book's Save&Load
// LOAD plate) run the BOOT construction, not just the snapshot apply.
// load_world_state alone patches the save's record sets onto the LIVE
// world, so live state outside the serialized image — cells the session
// churned/burned/drifted AFTER the save was written, the justice alert
// queue, fire-pass scratch — survived an in-session load and shifted the
// replay: the round-4 cert measured 50/77 divergent digest lines from a
// one-cell-shifted kill onward, while a FRESH PROCESS loading the same
// file replayed 0/79 (its base state is the freshly-built scene). Rebuild
// the scene from disk exactly like the fresh-boot/menu-load/Continue
// chain (regenerate for "New City #<seed>" titles), then apply the
// snapshot — the v0.13.16 "New Game always reloads" fix is the same
// de-shortcutting one lane over. Session knobs the scene rebuild resets
// (economy %, opponents AI, the human gang colour) are captured and
// re-applied; the snapshot owns everything else. Failure contract: every
// gate that can refuse (missing file, foreign scene, corrupt v14 body)
// runs BEFORE the teardown, so a refused load keeps the live session
// (the old in-place apply could refuse mid-parse and leave a
// half-written world — strictly worse).
bool Session::reload_from_save(const std::string& spath,
                               core::SaveView& sv, bool* rebuilt) {
    if (rebuilt) *rebuilt = false;
    std::string sscene;
    std::uint32_t sweek = 0;
    if (!core::peek_save_state(spath, &sscene, &sweek)) return false;
    if (sscene != scene_name) return false;   // stale cross-scene file
    if (!core::verify_save_state(spath)) return false;
    const int eco = world_.economy_strength();
    const int opp = world_.opponents_ai();
    // "New City #" regeneration must re-run the generator with the
    // ORIGINAL difficulty band (it shapes generation, not just the
    // economy knob); the live victory block still carries it.
    const int gen_diff =
        std::clamp(world_.victory().economy_strength, 0, 2);
    std::string player;
    int colour = -1;
    for (const core::GangDef& g : world_.gangs())
        if (g.human) {
            player = g.name;
            colour = g.colour_index;
            break;
        }
    bool scene_ok;
    // v24: rebuild with the FILE's generation identity (pre-v24 files
    // carry none — the live-session knobs stand). A v62 file
    // also names its own knobs, for either kind of scene.
    core::SaveGenIdentity gi;
    core::peek_generation_identity(spath, &gi);
    if (sscene.rfind("New City #", 0) == 0) {
        const auto seed = static_cast<std::uint32_t>(
            std::strtoul(sscene.c_str() + 10, nullptr, 10));
        // (any generate / load attempt tears the live scene down)
        if (rebuilt) *rebuilt = seed != 0;
        scene_ok =
            seed != 0 && generate_scene(seed, gen_diff, opp, player, &gi);
    } else {
        if (rebuilt) *rebuilt = true;
        scene_ok = load_scene(sscene);
    }
    bool ok =
        scene_ok && core::load_world_state(world_, scene_name, spath, &sv);
    // Merge 36: a "New City" file stamped below v80 whose body holds the v80 roster (a
    // restamped file) refuses the merged regeneration; retry with the v80 generator. A real
    // pre-v80 file loads on the first pass and never reaches this.
    if (!ok && scene_ok && sscene.rfind("New City #", 0) == 0 && core::regen_pre_v93(gi)) {
        const auto seed = static_cast<std::uint32_t>(
            std::strtoul(sscene.c_str() + 10, nullptr, 10));
        core::SaveGenIdentity gi80 = gi;
        gi80.version = core::current_save_version();   // G2B: the current generator
        scene_ok = generate_scene(seed, gen_diff, opp, player, &gi80);
        ok = scene_ok && core::load_world_state(world_, scene_name, spath, &sv);
    }
    if (scene_ok) {
        // Applied even when the snapshot itself refused (exotic: the
        // scenario file changed on disk since the save) so the fallback
        // fresh scene still runs the session difficulty.
        // A v62 snapshot brought the save's own two knobs (the
        // loader applied them); they go through the command surface as
        // they stand. Only an older file takes the live session's.
        const bool own = ok && gi.has_session;
        cmd_.set_economy_strength({own ? world_.economy_strength() : eco});
        cmd_.set_opponents_ai({own ? world_.opponents_ai() : opp});
        if (colour >= 0) cmd_.set_gang_colour({colour});
    }
    return ok;
}

// The boot session: shared by every dump and by autoplay (the menu's
// own starts rebuild through start_pick).
bool Session::boot() {
    if (cfg_.new_game) {
        const std::uint32_t boot_seed =
            cfg_.new_game_seed
                ? cfg_.new_game_seed
                : static_cast<std::uint32_t>(
                      std::chrono::steady_clock::now().time_since_epoch().count() &
                      0x7FFFFFFF);
        if (!generate_scene(boot_seed, 1, boot_ai_difficulty(), "")) return false;
    } else {
        if (!load_scene(cfg_.scene)) return false;
        // (residual): the CLI --scene boot path applies the same
        // session defaults as an interactive scenario start. A retail
        // scenario started from the Scenarios page reads city+0x25BD = 0 with the
        // menu on Normal (live read, and +0x518 takes the /2 arm in all three runs),
        // so a scenario keeps the byte at 0. the "copies the menu record at
        // every start" doesn't hold on this path. generate_scene already covers the
        // --new-game boot branch above.
        cmd_.set_economy_strength({ui::kEconomyPct[std::clamp(
            settings_.get_int("DEFAULT_ECONOMY", 1), 0, 2)]});
        cmd_.set_opponents_ai({0});
    }
    // --ai passive|normal|aggressive (QA): explicit boot-session override
    // on top of the settings default (both boot branches).
    if (cfg_.ai_override >= 0) cmd_.set_opponents_ai({cfg_.ai_override});
    echo_sim_config("boot");
    return true;
}

Session::StartResult Session::start_pick(const std::string& pick,
                                         int economy, int opponents,
                                         const std::string& leader) {
    StartResult res;
    res.restart_pick = pick;
    if (pick.rfind("new:", 0) == 0) {
        // Menu mode 2: generate a fresh random city. Seed from the
        // pick's own suffix ("new:12345" — the W19-5 restart wrapper
        // replays the SAME city like retail's 0x7045F0 re-run), else
        // --seed, else the wall clock (the original has no
        // user-visible map seed either).
        std::uint32_t seed = 0;
        if (pick.size() > 4)
            seed = static_cast<std::uint32_t>(
                std::strtoul(pick.c_str() + 4, nullptr, 10));
        if (!seed) seed = cfg_.new_game_seed;
        if (!seed)
            seed = static_cast<std::uint32_t>(
                std::chrono::steady_clock::now()
                    .time_since_epoch()
                    .count() &
                0x7FFFFFFF);
        res.started = generate_scene(seed, economy, opponents, leader);
        res.restart_pick = "new:" + std::to_string(seed);   // W19-5 replay
    } else if (pick.rfind("gocsave:", 0) == 0) {
        // R9: menu-load a native GOCS save (quicksave / weekly
        // autosave / vault slot): Session::start_save.
        const std::string file = "saves/" + pick.substr(8);
        res = start_save(file, economy, opponents, leader);
        if (!res.started) {
            res.restart_pick = pick;
            std::printf("[menu] LOAD FAILED <- %s%s%s\n", file.c_str(),
                        res.load_fail_detail.empty() ? "" : " | ",
                        res.load_fail_detail.c_str());
        }
    } else {
        // ALWAYS reload from disk. The old `pick ==
        // scene_name` shortcut reused the live world when the
        // picked scenario was already loaded, so "New Game"
        // resumed the previous session (old week/cash/
        // casualties) instead of starting fresh.
        res.started = load_scene(pick);
        res.scenario_start = res.started;
        // A scenario start's knobs, settled here with every other
        // pick's (they were the app's two lines after this call). The
        // economy band is the menu's. DEFAULT_OPPONENTS reaches no
        // scenario, a retail scenario reads the opponents byte
        // 0 whatever the menu's Normal says.
        if (res.started) {
            cmd_.set_economy_strength(
                {ui::kEconomyPct[std::clamp(economy, 0, 2)]});
            cmd_.set_opponents_ai({0});
        }
    }
    return res;
}

// The GOCS file load every topology shares (the menu's "gocsave:" pick and
// the cold Continue). The header names the scene; rebuild it (regenerate
// for "New City #<seed>"), then apply the snapshot.
Session::StartResult Session::start_save(const std::string& file, int economy,
                                         int opponents,
                                         const std::string& leader) {
    StartResult res;
    std::string sscene;
    std::uint32_t sweek = 0;
    std::uint32_t sgw = 0, sgh = 0;
    if (!core::peek_save_state(file, &sscene, &sweek, &sgw, &sgh)) return res;
    // Every gate that needs no world runs BEFORE the scene is
    // rebuilt (magic, version, the v14 body checksum), as reload_from_save's
    // do. The rebuild came first: a file the loader was always going to
    // refuse cost the player the session behind the menu.
    if (!core::verify_save_state(file)) return res;
    // v24: the file's generation identity beats the session's
    // settings-derived name/context. F4 (v62): and its knobs beat
    // the menu's.
    core::SaveGenIdentity gi;
    core::peek_generation_identity(file, &gi);
    const std::uint32_t builds0 = world_builds_;
    const bool generated = sscene.rfind("New City #", 0) == 0;
    bool scene_ok = false;
    if (generated) {
        const auto seed = static_cast<std::uint32_t>(
            std::strtoul(sscene.c_str() + 10, nullptr, 10));
        scene_ok = seed != 0 &&
                   generate_scene(seed, economy, opponents, leader, &gi);
    } else {
        scene_ok = load_scene(sscene);
    }
    bool loaded = scene_ok && core::load_world_state(world_, sscene, file, &res.gsv);
    // Merge 36: as reload_from_save, a sub-v80 stamp on a v80-roster body retries the v80
    // generator once (a restamped file; a real pre-v80 file loads on the first pass).
    if (!loaded && scene_ok && generated && core::regen_pre_v93(gi)) {
        const auto seed = static_cast<std::uint32_t>(
            std::strtoul(sscene.c_str() + 10, nullptr, 10));
        core::SaveGenIdentity gi80 = gi;
        gi80.version = core::current_save_version();   // G2B: the current generator
        scene_ok = generate_scene(seed, economy, opponents, leader, &gi80);
        loaded = scene_ok && core::load_world_state(world_, sscene, file, &res.gsv);
    }
    if (loaded) {
        res.started = true;
        res.gsv_loaded = true;
        // W19-5: "play again" from a loaded session restarts the
        // UNDERLYING city fresh (retail restarts the level, never the
        // snapshot).
        res.restart_pick = generated ? "new:" + sscene.substr(10) : sscene;
        // The session's two knobs. A v62 snapshot carries the
        // save's own and the loader has applied them (they go through the
        // command surface as they stand); an older file has none and takes
        // the menu's current ones, as every load did. Before v62 every load
        // took the menu's: a scenario session (opponents AI 0) came back at
        // the menu's level, and so did a game saved under other settings.
        const bool own = gi.has_session;
        cmd_.set_economy_strength(
            {own ? world_.economy_strength()
                 : ui::kEconomyPct[std::clamp(economy, 0, 2)]});
        cmd_.set_opponents_ai({own ? world_.opponents_ai() : opponents});
        return res;
    }
    // Refused after the rebuild. The world is a fresh scene (or
    // half of one) and the session that was live is gone; the caller is
    // told, so nothing offers to continue it.
    res.rebuilt = world_builds_ != builds0;
    if (scene_ok && world_.grid() && sgw != 0 &&
        (sgw != world_.grid()->width() || sgh != world_.grid()->height())) {
        // F2 (wave-13, formalized deviation of record): retail
        // citygen is FIXED 40x32 (city[178]/[179], —
        // the retail New Game has no map-size input), so the
        // rebuilt scene can never match a save written under
        // the QA-only --map-w/--map-h override. Refuse loudly
        // instead of the bare LOAD FAILED.
        res.load_fail_detail =
            "SAVE IS A " + std::to_string(sgw) + "x" + std::to_string(sgh) +
            " CITY - THIS SESSION " + "GENERATES " +
            std::to_string(world_.grid()->width()) + "x" +
            std::to_string(world_.grid()->height()) +
            " (RELAUNCH WITH --map-w/--map-h TO LOAD)";
    }
    return res;
}

bool Session::load_snapshot(const std::string& scene, const std::string& path,
                            core::SaveView* sv) {
    return core::load_world_state(world_, scene, path, sv);
}

}  // namespace goc::game
