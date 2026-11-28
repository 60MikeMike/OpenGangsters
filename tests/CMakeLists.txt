# Test suite. Pure-layer tests (no SDL/display needed).
#
# The codec/section2 tests validate the C++ ports against the ORIGINAL game
# files and against golden SHA-256 values produced by the Python oracle.
# They locate the game install via
# GOC_GAME_ROOT (cache var) and skip gracefully (pass) if it is absent, so CI
# without the game still builds+runs.

set(GOC_GAME_ROOT "C:/Program Files (x86)/GOG.com/Gangsters"
    CACHE PATH "GOG Gangsters install dir (asset source for tests)")

add_executable(goc_tests
    test_main.cpp
    test_codec.cpp
    test_section2.cpp
    test_xtx.cpp
    test_rng.cpp
    test_assets.cpp
    test_sim.cpp
    test_cellinfo.cpp
    test_economy.cpp
    test_p2_scheduler.cpp
    test_p2_scenario.cpp
    test_p2_cellinfo.cpp
    test_section15.cpp
    test_scenario_sections.cpp
    test_combat.cpp
    test_bout.cpp
    test_close_combat.cpp
    test_scenario_flow.cpp
    test_illegal.cpp
    test_movement.cpp
    test_crossing.cpp
    test_orders.cpp
    test_lotchurn.cpp
    test_savestate.cpp
    test_person_stream.cpp
    test_review2026_c.cpp
    test_lane_b3.cpp
    test_lane_b11.cpp
    test_squads.cpp
    test_area_orders.cpp
    test_lane_b6.cpp
    test_lane_b10.cpp
    test_lane_b14.cpp
    test_lane_b18.cpp
    test_lane_rt2.cpp
    test_lane_b19.cpp
    test_lane_b20.cpp
    test_lane_b24.cpp
    test_lane_b25.cpp
    test_lane_s2.cpp
    test_lane_s30.cpp
    test_lane_s31.cpp
    test_lane_s32.cpp
    test_lane_s33.cpp
    test_lane_s35.cpp
    test_lane_g2.cpp
    test_lane_s38.cpp
    test_lane_s36.cpp
    test_lane_s41.cpp
    test_lane_s34.cpp
    test_lane_s39.cpp
    test_lane_m1.cpp
    test_lane_w4.cpp
    test_lane_v2.cpp
    test_lane_s42.cpp
    test_lane_s45.cpp
    test_lane_s3.cpp
    test_lane_s10.cpp
    test_lane_s12.cpp
    test_lane_s13.cpp
    test_lane_s15.cpp
    test_lane_s16.cpp
    test_lane_s17.cpp
    test_lane_s18.cpp
    test_lane_s19.cpp
    test_lane_s21.cpp
    test_lane_s22.cpp
    test_lane_s23.cpp
    test_lane_s24.cpp
    test_lane_s25.cpp
    test_lane_s26.cpp
    test_lane_s27.cpp
    test_lane_s28.cpp
    test_lane_s29.cpp
    test_lane_q1.cpp
    test_lane_r10.cpp
    test_lane_r3.cpp
    test_lane_p5.cpp
    test_lane_n3.cpp
    test_lane_o2.cpp
    test_lane_p8.cpp
    test_lane_p6.cpp
    test_lane_r5.cpp
    test_lane_r5_session.cpp
    test_lane_u3.cpp
    test_lane_u4.cpp
    test_lane_u5.cpp
    test_lane_u6.cpp
    test_lane_u7.cpp
    test_lane_u10.cpp
    test_lane_x1.cpp
    test_lane_x5.cpp
    test_lane_x6.cpp
    test_lane_w3.cpp
    test_lane_u8.cpp
    test_lane_u9.cpp
    test_lane_u11.cpp
    test_lane_t1.cpp
    test_lane_u12.cpp
    test_lane_u13.cpp
    test_lane_u14.cpp
    test_lane_u15.cpp
    test_lane_u16.cpp
    test_lane_s44.cpp
    test_lane_s37.cpp
    test_lane_s40.cpp
    test_lane_s43.cpp
    test_lane_w1.cpp
    test_lane_v3.cpp
    test_lane_y4.cpp
    test_lane_w2.cpp
    test_lane_w6.cpp
    test_lane_u17.cpp
    test_lane_u18.cpp
    test_lane_w5.cpp
    test_lane_v1.cpp
    test_lane_v5.cpp
    test_lane_y1.cpp
    test_lane_z1.cpp
    test_lane_p2.cpp
    test_lane_y3.cpp
    test_lane_z4.cpp
    test_lane_y2.cpp
    test_lane_p3.cpp
    test_lane_m2.cpp
    test_lane_z2.cpp
    test_lane_z3.cpp
    test_lane_n4.cpp
    test_lane_o1.cpp
    test_lane_t1b.cpp
    test_lane_e4.cpp
    test_lane_h2.cpp
    test_lane_k1.cpp
    test_lane_o5.cpp
    test_lane_m4.cpp
    test_lane_m5a.cpp
    test_lane_n1.cpp
    test_lane_o4.cpp
    test_lane_t3.cpp
    test_lane_m3a.cpp
    test_lane_m3b.cpp
    test_lane_n2.cpp
    test_lane_o3.cpp
    test_lane_t2.cpp
    test_lane_t4.cpp
    test_lane_e1.cpp
    test_lane_e2.cpp
    test_lane_e3.cpp
    test_lane_h1.cpp
    test_lane_j1.cpp
    test_lane_j2.cpp
    test_lane_b13.cpp
    test_lane_b17.cpp
    test_lane_b10_route.cpp
    test_ped_road_share.cpp
    test_police_standing.cpp
    test_hirepool.cpp
    test_population.cpp
    test_traffic.cpp
    test_driving.cpp
    test_rail.cpp
    test_gentables.cpp
    test_helpdat.cpp
    test_gangai.cpp
    test_gangdiplo.cpp
    test_telegrams.cpp
    test_saveimport.cpp
    test_retailsave.cpp
    test_premises.cpp
    test_justice.cpp
    test_police_squads.cpp
    test_gangai_deep.cpp
    test_meetings.cpp
    test_weekplan.cpp
    test_group_time.cpp
    test_lane_b7.cpp
    test_violence.cpp
    test_reactive.cpp
    test_fire.cpp
    test_politics.cpp
    test_bizops.cpp
    test_partial_effects.cpp
    test_smk.cpp
    test_commerce.cpp
    test_ownership.cpp
    test_widemap.cpp
    test_isoview_cull.cpp
    test_isoview_order.cpp
    test_isoview_fixes.cpp
    test_fb_blit_simd.cpp
    test_isoview_flip.cpp
    test_transitionfade.cpp
    test_music.cpp
    test_audio_events.cpp
    test_loader_guard.cpp
    test_citygen.cpp
    test_dragpayload.cpp
    test_sg4.cpp
    test_settings.cpp
    test_hof.cpp
    test_sprfont.cpp
    test_managerwage.cpp
    test_poi_icons.cpp
    test_armed_orders.cpp
    test_stallwatchdog.cpp
    test_tutorialpages.cpp
    test_knownness.cpp
    test_target_gate.cpp
    test_verb_picker.cpp
    test_graphs_layout.cpp
    test_menuflow.cpp
    test_camera_clamp.cpp
    test_newsseam.cpp
    test_planning_book.cpp
    test_book_tables.cpp
    test_page_space.cpp
    test_world_queries.cpp
    test_sim_commands.cpp
    test_clock_berth.cpp
    test_app_assets.cpp
    test_media_services.cpp
    test_qa_script.cpp
    test_app_dumps.cpp
    test_session.cpp
    test_widget_list.cpp
    test_overlays.cpp
    test_biz_popup.cpp
    test_window_stack.cpp
    test_quit_dialog.cpp
    test_world_strip.cpp
    test_rooftop_view.cpp
    test_city_plan_view.cpp
    test_news_digest.cpp
    test_newspaper.cpp
    test_book_pages.cpp
    test_page_transitions.cpp
    test_menu_screen.cpp
    test_input_router.cpp
    test_street_screen.cpp
    test_street_labels.cpp
    test_command_log.cpp
    test_ngang_ui.cpp
    test_layout_file.cpp
    test_focus_ring.cpp
    test_rev4_robustness.cpp
    test_rev6_city_rules.cpp
    test_rev3_book.cpp
    test_rev3_shell.cpp
    test_lane_r4.cpp
    test_rev3_r6.cpp
    test_lane_u2.cpp
    test_rev7_r7.cpp
    test_install_paths.cpp
    test_rev5_section15_persons.cpp
    test_rev5_authored_loyalty.cpp
    test_rev5_weekly_reset.cpp
    sha256.cpp)
target_include_directories(goc_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/src")
# goc_platform: test_music decodes the soundtrack via platform/audio (the
# SDL3.dll it links lands in the shared bin/ output dir alongside the tests).
# goc_util: test_fire dumps before/after frame PNGs (write_png_rgba).
target_link_libraries(goc_tests PRIVATE goc_data goc_core goc_assets goc_present goc_game goc_platform goc_util)
target_compile_definitions(goc_tests PRIVATE
    GOC_GAME_ROOT="${GOC_GAME_ROOT}"
    # Committed fixtures (legacy-save headers etc.) — install-free.
    GOC_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

add_test(NAME goc_tests COMMAND goc_tests)
# The scenarios dir is the asset source; a missing install => tests self-skip.

# Regression (resize-small crash): tiny-client dumps drove the (since
# removed) minimap panel origin NEGATIVE; pre-fix its entity-dot plot
# indexed outside the framebuffer (0xC0000005). The legs stay as the tiny-
# client guard for the chrome the dump path still draws like the interactive
# loop — the clock (origin W-200/H-200 goes negative here) and the pinned
# popup. Gated on the install like the asset tests (missing install => skip,
# stays green).
if(EXISTS "${GOC_GAME_ROOT}/Scenarios/Scene1.dat")
    add_test(NAME goc_tiny_fb_280x120 COMMAND OpenGangsters
        --dump-frame tiny_fb_280x120.png --width 280 --height 120 --sim-ticks 30)
    add_test(NAME goc_tiny_fb_144x101 COMMAND OpenGangsters
        --dump-frame tiny_fb_144x101.png --width 144 --height 101 --sim-ticks 30)
    # Book city-map page (T17 skinning): the cached map render + the icon
    # bake + the unit layer, at normal and tiny clients (the rule —
    # every blit clips to the map rect and the framebuffer).
    add_test(NAME goc_bookmap_page COMMAND OpenGangsters
        --dump-clipboard bookmap_1280.png --width 1280 --height 720 --sim-ticks 30)
    add_test(NAME goc_bookmap_tiny COMMAND OpenGangsters
        --dump-clipboard bookmap_280x120.png --width 280 --height 120 --sim-ticks 30)
endif()
