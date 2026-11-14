// Headless city-render tool: loads a stock scenario, builds the CityGrid, composites
// the isometric view with the real maptiles bank, and writes a PNG. Proves the whole
// P1 data->render path without a display. Usage:
//   goc_render_scene <game_root> <SceneN> <out.png>
//       [--focus C R] [--zoom Z] [--size W H] [--ticks N] [--cutaway]
//       [--territory] [--flip] [--legacy-walk] [--remove-buildings]
// --remove-buildings flattens the cut-away (street strip 109, map+0x984 = 0;
// implies --cutaway: retail gates it on the master, 0x5C7430 L285).
// --flip renders the R7 flipped (180-degree rotated) map view about the
// same focus (Camera::set_flipped; golden pairs normal-vs-flipped).
// --legacy-walk reverts pedestrian walkability to the pre-v0.13.24 rule
// (before/after evidence for the walk-through-fences fix).
// --focus/--zoom/--size switch from the whole-map fit to a windowed view;
// --ticks runs N sim ticks AND feeds the view animation timebase (train/tram
// followers, signal phases) so movement evidence renders headlessly.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "assets/damage/damage_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "platform/vfs/vfs.h"
#include "util/png.h"

using namespace goc;

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <game_root> <SceneN> <out.png>\n", argv[0]);
        return 2;
    }
    const std::string root = argv[1];
    const std::string scene = argv[2];
    const std::string out = argv[3];
    int focus_col = -1, focus_row = -1, ticks = 0;
    int win_w = 0, win_h = 0;
    int ignite_col = -1, ignite_row = -1;
    float zoom = 1.0f;
    bool cutaway = false;
    bool remove_buildings = false;
    bool territory = false;
    bool flip = false;
    bool legacy_walk = false;
    bool dump_mobiles = false;
    int dump_cells_c = -1, dump_cells_r = -1, dump_cells_rad = 0;
    for (int i = 4; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--focus") && i + 2 < argc) {
            focus_col = std::atoi(argv[++i]);
            focus_row = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--zoom") && i + 1 < argc) {
            zoom = static_cast<float>(std::atof(argv[++i]));
        } else if (!std::strcmp(argv[i], "--size") && i + 2 < argc) {
            win_w = std::atoi(argv[++i]);
            win_h = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc) {
            ticks = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--ignite") && i + 2 < argc) {
            ignite_col = std::atoi(argv[++i]);
            ignite_row = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--cutaway")) {
            cutaway = true;
        } else if (!std::strcmp(argv[i], "--remove-buildings")) {
            remove_buildings = true;
            cutaway = true;
        } else if (!std::strcmp(argv[i], "--territory")) {
            territory = true;
        } else if (!std::strcmp(argv[i], "--flip")) {
            flip = true;
        } else if (!std::strcmp(argv[i], "--legacy-walk")) {
            legacy_walk = true;
        } else if (!std::strcmp(argv[i], "--dump-mobiles")) {
            dump_mobiles = true;   // print person/vehicle positions post-tick
        } else if (!std::strcmp(argv[i], "--dump-cells") && i + 3 < argc) {
            dump_cells_c = std::atoi(argv[++i]);
            dump_cells_r = std::atoi(argv[++i]);
            dump_cells_rad = std::atoi(argv[++i]);
        }
    }

    platform::Vfs vfs(root);
    auto dat = vfs.read("Scenarios/" + scene + ".dat");
    if (!dat) { std::fprintf(stderr, "cannot read scenario %s\n", scene.c_str()); return 1; }

    data::Bytes decomp = data::decompress(*dat);
    std::vector<data::Section> secs;
    data::parse_sections(decomp, secs);
    const data::Section* s2 = nullptr;
    for (const auto& s : secs) if (s.id == 2) s2 = &s;
    if (!s2) { std::fprintf(stderr, "no section 2\n"); return 1; }

    core::World world;
    if (!world.load(secs)) { std::fprintf(stderr, "world load failed (desync)\n"); return 1; }
    const core::CityGrid* grid = world.grid();
    std::printf("%s: %ux%u blocks, %zu cells, %zu gangs, %zu entities (%zu buildings)\n",
                scene.c_str(), grid->width(), grid->height(), grid->cell_count(),
                world.gangs().size(), world.entities().size(),
                world.entities().count(core::EntityKind::Building));

    auto palPath = vfs.resolve("Graphics/game.pal");
    if (!palPath) { std::fprintf(stderr, "no game.pal\n"); return 1; }
    auto pal = assets::Palette::load_jasc(palPath->string());
    if (!pal) { std::fprintf(stderr, "palette parse failed\n"); return 1; }

    auto tylPath = vfs.resolve("Graphics/Map Graphics/locations.tyl");
    if (!tylPath) { std::fprintf(stderr, "no locations.tyl\n"); return 1; }
    auto tiles = assets::TileBank::load_locations(tylPath->string(), *pal);
    if (!tiles) { std::fprintf(stderr, "locations.tyl decode failed\n"); return 1; }
    auto datPath = vfs.resolve("Graphics/Map Graphics/locations.dat");
    if (!datPath) { std::fprintf(stderr, "no locations.dat\n"); return 1; }
    auto templates = assets::LocationsDat::load(datPath->string());
    if (!templates) { std::fprintf(stderr, "locations.dat parse failed\n"); return 1; }
    std::printf("locations.tyl: %zu tiles, locations.dat: %zu templates\n",
                tiles->size(), templates->size());

    // Street furniture (optional layer; high-mem bank = Sprites.dat).
    std::optional<assets::FurnitureBank> furniture;
    if (auto fPath = vfs.resolve("Graphics/VehicleAndStreetFurnitureSprites.dat")) {
        furniture = assets::FurnitureBank::load(fPath->string(), *pal);
        if (furniture)
            std::printf("furniture bank: %zu types, %zu sprites\n",
                        furniture->type_count(), furniture->sprite_count());
        else
            std::fprintf(stderr, "warning: furniture bank parse failed (props skipped)\n");
    }

    // Person sprites (optional layer).
    std::optional<assets::PeopleBank> people;
    if (auto pPath = vfs.resolve("Graphics/PeopleSprites.dat")) {
        people = assets::PeopleBank::load(pPath->string(), *pal);
        if (people)
            std::printf("people bank: %zu types, %zu anims, %zu sprites\n",
                        people->type_count(), people->anim_count(), people->sprite_count());
    }

    // Fire/damage decal bank (optional layer).
    std::optional<assets::DamageBank> damage;
    if (auto dPath = vfs.resolve("Graphics/Damage.dat")) {
        damage = assets::DamageBank::load(dPath->string(), *pal);
        if (damage)
            std::printf("damage bank: %zu state recs, %zu framesets (%zu frames)\n",
                        damage->states().size(), damage->framesets().size(),
                        damage->frames() ? damage->frames()->size() : 0);
    }


    // Debug ignition (decal evidence): stamp the fire state onto one cell.
    if (ignite_col >= 0 && ignite_row >= 0) {
        // The tool owns this world; poking the grid is the whole point here.
        auto* g = const_cast<core::CityGrid*>(world.grid());
        if (core::Cell* c = g->at_mutable(static_cast<std::uint32_t>(ignite_col),
                                          static_cast<std::uint32_t>(ignite_row))) {
            c->fire_flags = 0x04;   // molotov bit
            c->works_state = 2;     // on fire
            c->works_weeks = 2;
            std::printf("ignited cell (%d,%d) type=%d levels=%zu\n", ignite_col,
                        ignite_row, c->type, c->levels.size());
        }
    }

    if (legacy_walk) {
        world.movement().set_legacy_walkability(true);
        std::printf("legacy walkability ON (pre-v0.13.24 rule)\n");
    }
    if (ticks > 0) {
        world.debug_run_ticks(ticks);
        std::printf("ran %d sim ticks\n", ticks);
    }

    // Cell-window dump (RA2-01 diagnostics): type/shape/levels of the cells
    // around a point, so painter questions have the static side too.
    if (dump_cells_c >= 0 && dump_cells_r >= 0) {
        for (int r = dump_cells_r - dump_cells_rad;
             r <= dump_cells_r + dump_cells_rad; ++r) {
            for (int c = dump_cells_c - dump_cells_rad;
                 c <= dump_cells_c + dump_cells_rad; ++c) {
                if (c < 0 || r < 0) continue;
                const core::Cell* cl =
                    grid->at(static_cast<std::uint32_t>(c),
                             static_cast<std::uint32_t>(r));
                if (!cl) continue;
                std::printf(
                    "cell (%d,%d) type=%d shape=%u overlay=%u levels=%zu "
                    "s=%d d=%d master=(%d,%d) lv0=%d top=%d def_lo=%d def_hi=%d "
                    "skip=%u nocut=%u\n",
                    c, r, cl->type, cl->shape, cl->ground_overlay,
                    cl->levels.size(), c + r, r - c,
                    cl->master_col == 0xFFFF ? -1 : cl->master_col,
                    cl->master_col == 0xFFFF ? -1 : cl->master_row,
                    cl->levels.empty() ? -1 : cl->levels.front(),
                    cl->levels.empty() ? -1 : cl->levels.back(),
                    cl->def_tile_lo == 0xFFFF ? -1 : cl->def_tile_lo,
                    cl->def_tile_hi == 0xFFFF ? -1 : cl->def_tile_hi,
                    cl->tile_skip_mask, cl->block_no_cut);
            }
        }
    }

    // Mobile-position dump (RA2-01 diagnostics): every on-map person/vehicle
    // with its paint keys (s = fc+fr diagonal, d = fr-fc depth) so painter/
    // cull questions are answerable without a debugger.
    if (dump_mobiles) {
        for (const core::Entity& e : world.entities().all()) {
            if (e.kind != core::EntityKind::Person &&
                e.kind != core::EntityKind::Vehicle)
                continue;
            if (!e.on_map()) continue;
            std::printf(
                "mobile id=%08X kind=%d tag=%u cell=(%u,%u) sub=(%d,%d) "
                "s=%d d=%d spr=%u face=%u gang=%d\n",
                e.id, static_cast<int>(e.kind), e.raw_tag, e.fine_col,
                e.fine_row, e.sub_x, e.sub_y, e.fine_col + e.fine_row,
                static_cast<int>(e.fine_row) - static_cast<int>(e.fine_col),
                e.sprite_row, e.facing, e.gang);
        }
    }

    present::IsoView view(*grid, *tiles, *templates);
    if (furniture) view.set_furniture(&*furniture);
    if (people) view.set_people(&*people);
    if (damage) view.set_damage(&*damage);
    view.set_entities(&world.entities());
    view.set_cutaway(cutaway);
    view.set_buildings_removed(remove_buildings);
    view.set_territory_overlay(territory);
    // debug_run_ticks does not advance the scheduler clock; the requested
    // tick count IS the animation time for this snapshot.
    view.set_anim_time(static_cast<std::uint64_t>(ticks) + world.sim_ticks());
    int minx, miny, maxx, maxy;
    view.iso_extent(minx, miny, maxx, maxy);
    present::Framebuffer fb;
    present::Camera cam;
    if (focus_col >= 0 && focus_row >= 0) {
        fb.w = win_w > 0 ? win_w : 1280;
        fb.h = win_h > 0 ? win_h : 720;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     assets::Rgba{10, 12, 18, 255});
        cam.set_zoom(zoom);
        // The cell's diamond centre.
        float vx = 0.0f, vy = 0.0f;
        present::IsoView::cell_centre_view(focus_col, focus_row, vx, vy);
        cam.set_focus(vx, vy);
    } else {
        fb.w = (maxx - minx) + 64;
        fb.h = (maxy - miny) + 64;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     assets::Rgba{10, 12, 18, 255});
        // Centre the camera so the whole map fits (world = iso pixel space).
        cam.set_zoom(1.0f);
        cam.set_focus((minx + maxx) * 0.5f, (miny + maxy) * 0.5f);
    }
    cam.set_flipped(flip);

    view.render(fb, cam);
    view.render_entities(fb, cam, world.entities());

    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(fb.w) * fb.h * 4);
    for (std::size_t i = 0; i < fb.px.size(); ++i) {
        rgba[i * 4 + 0] = fb.px[i].r;
        rgba[i * 4 + 1] = fb.px[i].g;
        rgba[i * 4 + 2] = fb.px[i].b;
        rgba[i * 4 + 3] = fb.px[i].a;
    }
    if (!util::write_png_rgba(out, fb.w, fb.h, rgba)) {
        std::fprintf(stderr, "png write failed\n");
        return 1;
    }
    std::printf("wrote %s (%dx%d)\n", out.c_str(), fb.w, fb.h);
    return 0;
}
