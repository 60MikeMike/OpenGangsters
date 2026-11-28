# Engine libraries + the game executable.
#
# Layering:
#   goc_data      : codecs + tables (no deps)         -> data/
#   goc_core      : simulation core (deps: goc_data)  -> core/
#   goc_platform  : SDL backend + vfs (deps: SDL3)    -> platform/
#   OpenGangsters     : the app (deps: all of the above)  -> game/, present/, assets/
#
# The pure layers (goc_data, goc_core) have NO platform/SDL dependency so they
# stay unit-testable and portable.

# ---- goc_util : dependency-free helpers (png, ...) ------------------------
add_library(goc_util STATIC
    util/png.cpp)
target_include_directories(goc_util PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# ---- goc_data : codecs + data tables (pure; no core dependency) -----------
add_library(goc_data STATIC
    data/codec/dat_codec.cpp
    data/xtx/xtx.cpp
    data/xtx/xtx_tables.cpp
    data/xtx/constants.cpp
    data/xtx/combat_tables.cpp
    data/xtx/gen_tables.cpp
    data/names/names_dat.cpp
    data/xtx/scenario_manifest.cpp
    data/xtx/actions_table.cpp
    data/section2/section2.cpp
    data/scenario/econ_state.cpp)
target_include_directories(goc_data PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# ---- goc_assets : original asset loaders (pal/tyl/spr) --------------------
add_library(goc_assets STATIC
    assets/pal/palette.cpp
    assets/tyl/tyl.cpp
    assets/spr/spr.cpp
    assets/locations_dat.cpp
    assets/furniture/furniture.cpp
    assets/damage/damage_dat.cpp
    assets/people/people.cpp
    assets/heads/heads.cpp
    assets/bmp/bmp.cpp
    assets/sound_dat.cpp
    assets/tooltips_dat.cpp)
# heads.cpp uses core/rng/rng.h (header-only Msvc1998Rng) — include path only,
# no link dependency; the layering stays assets-below-core.
target_include_directories(goc_assets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# ---- goc_core : simulation core (+ the data->core scenario bridge) --------
add_library(goc_core STATIC
    core/rng/rng.cpp
    core/map/city_grid.cpp
    core/map/city_gen.cpp
    core/tick/scheduler.cpp
    core/economy/economy.cpp
    core/economy/gang_finance.cpp
    core/economy/lot_churn.cpp
    core/combat/combat.cpp
    core/combat/choreo.cpp
    core/combat/bout.cpp
    core/move/movement.cpp
    core/move/ped_router.cpp
    core/move/civilian_director.cpp
    core/move/reporter_patrol.cpp
    core/move/spy_patrol.cpp
    core/move/traffic.cpp
    core/move/driving.cpp
    core/move/car_planner.cpp
    core/move/rail.cpp
    core/orders/order_system.cpp
    core/orders/order_bout.cpp
    core/orders/group_time.cpp
    core/police/justice.cpp
    core/police/payroll.cpp
    core/police/witness.cpp
    core/police/raid_squad.cpp
    core/fire/fire_system.cpp
    core/fire/appearance_gen.cpp
    core/sim/meetings.cpp
    core/sim/ai_teams.cpp
    core/sim/news_digest.cpp
    core/sim/news_sections.cpp
    core/sim/street_look.cpp
    core/sim/keeper_attitudes.cpp
    core/sim/top_six.cpp
    core/sim/sim_log.cpp
    core/sim/world.cpp
    core/sim/booking.cpp
    core/sim/save_state.cpp
    data/scenario/scenario_load.cpp
    data/scenario/section15.cpp
    data/scenario/retail_save.cpp)
target_include_directories(goc_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(goc_core PUBLIC goc_data)

# ---- goc_present : views + camera (no platform dep) -----------------------
add_library(goc_present STATIC
    present/camera/camera.cpp
    present/fx/transition_fade.cpp
    present/views/iso_view.cpp
    present/views/rooftop_view.cpp
    present/views/city_plan_view.cpp)
target_include_directories(goc_present PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(goc_present PUBLIC goc_core goc_assets)

# ---- goc_platform : window / renderer / vfs / audio (SDL3 backend) --------
add_library(goc_platform STATIC
    platform/vfs/vfs.cpp
    platform/sdl/sdl_platform.cpp
    platform/stall_watchdog.cpp
    platform/audio/audio.cpp)
target_include_directories(goc_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# dr_mp3 (vendored, single header): soundtrack decode in audio.cpp only.
target_include_directories(goc_platform PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dr_mp3")
if(TARGET SDL3::SDL3)
    target_link_libraries(goc_platform PUBLIC SDL3::SDL3)
    target_compile_definitions(goc_platform PUBLIC GOC_HAVE_SDL3=1)
else()
    message(WARNING "SDL3 target not available; goc_platform builds in headless stub mode")
    target_compile_definitions(goc_platform PUBLIC GOC_HAVE_SDL3=0)
endif()

# ---- libsmacker : vendored Smacker (.smk) decoder (LGPL 2.1) ---------------
add_library(libsmacker STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/libsmacker/smacker.c")
target_include_directories(libsmacker PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/libsmacker")
if(MSVC)
    # Vendored code is not held to the project /W4 bar: silence its C4244/
    # C4267 narrowing + C4996 CRT-deprecation chatter (upstream style).
    target_compile_options(libsmacker PRIVATE /wd4244 /wd4267 /wd4996)
    target_compile_definitions(libsmacker PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# ---- goc_game : game-layer glue (cell info panel, menu font, ...) ---------
# The app shell's extracted modules live here too (FND: goc_tests
# links them); the game layer is the one layer that may link platform.
add_library(goc_game STATIC
    game/app_assets.cpp
    game/app_dumps.cpp
    game/cell_info.cpp
    game/display_modes.cpp
    game/menu_catalog.cpp
    game/page_transitions.cpp
    game/pixel_font.cpp
    game/qa_script.cpp
    game/reel_player.cpp
    game/session.cpp
    game/session_tick.cpp
    game/spr_font.cpp
    game/smk_player.cpp
    game/settings.cpp
    game/hof.cpp
    game/install_paths.cpp
    game/input_router.cpp
    game/sound_events.cpp
    game/soundtrack.cpp
    game/world_queries.cpp
    game/setup_cover.cpp
    game/sim_commands.cpp
    game/command_log.cpp
    game/ui/biz_popup.cpp
    game/ui/book/book_faces.cpp
    game/ui/book/book_paint.cpp
    game/ui/book/book_input.cpp
    game/ui/book/book_screen.cpp
    game/ui/book/book_state.cpp
    game/ui/book/drag_verbs.cpp
    game/ui/book/court_page.cpp
    game/ui/book/diplomacy_page.cpp
    game/ui/book/accountant_page.cpp
    game/ui/book/clipboard_panel.cpp
    game/ui/book/setup_picker.cpp
    game/ui/book/gang_page.cpp
    game/ui/book/graphs_page.cpp
    game/ui/book/hire_page.cpp
    game/ui/book/lawyer_page.cpp
    game/ui/book/ledger_page.cpp
    game/ui/book/map_page.cpp
    game/ui/book/news_page.cpp
    game/ui/book/objectives_page.cpp
    game/ui/book/resources_page.cpp
    game/ui/book/saveload_page.cpp
    game/ui/book/spread_chrome.cpp
    game/ui/chrome.cpp
    game/ui/clock_window.cpp
    game/ui/drag_payload.cpp
    game/ui/menu_screen.cpp
    game/ui/msg_reader.cpp
    game/ui/quit_dialog.cpp
    game/ui/newspaper.cpp
    game/ui/street_overlays.cpp
    game/ui/order_box.cpp
    game/ui/street_screen.cpp
    game/ui/layout_file.cpp
    game/ui/focus_ring.cpp
    game/ui/watch_windows.cpp
    game/ui/rooftop_window.cpp
    game/ui/legend_windows.cpp
    game/ui/city_plan_window.cpp
    game/ui/window_stack.cpp
    game/ui/world_strip.cpp)
target_include_directories(goc_game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(goc_game PUBLIC goc_core goc_present goc_platform goc_util libsmacker)
# The title page's version tag reads the project version (one source for the
# game and the OpenGangsters setup).
target_compile_definitions(goc_game PRIVATE GOC_VERSION_STRING="${PROJECT_VERSION}")
# install_paths: SHGetKnownFolderPath (shell32) + CoTaskMemFree (ole32).
if(WIN32)
    target_link_libraries(goc_game PRIVATE shell32 ole32)
endif()

# ---- OpenGangsters : the executable -------------------------------------------
add_executable(OpenGangsters
    game/main.cpp
    game/app.cpp)
target_include_directories(OpenGangsters PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(OpenGangsters PRIVATE goc_core goc_present goc_platform goc_game goc_util)
# No console window (GOC_GUI_SUBSYSTEM): the Windows subsystem, still entered
# through main(); main.cpp borrows the parent terminal's console when there is one.
if(WIN32 AND GOC_GUI_SUBSYSTEM)
    set_target_properties(OpenGangsters PROPERTIES WIN32_EXECUTABLE ON)
    target_compile_definitions(OpenGangsters PRIVATE GOC_GUI_SUBSYSTEM=1)
    if(MSVC)
        target_link_options(OpenGangsters PRIVATE /ENTRY:mainCRTStartup)
    endif()
endif()

# ---- goc_render_scene : headless city->PNG render tool --------------------
add_executable(goc_render_scene game/render_scene_main.cpp)
target_include_directories(goc_render_scene PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(goc_render_scene PRIVATE goc_present goc_platform goc_util goc_core)

# Copy the SDL3 shared lib next to the exe on Windows so it runs from the tree.
if(TARGET SDL3::SDL3 AND WIN32)
    add_custom_command(TARGET OpenGangsters POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SDL3::SDL3> $<TARGET_FILE_DIR:OpenGangsters>
        VERBATIM)
endif()
