cmake_minimum_required(VERSION 3.12.4)
project(mtg_ui_smoke C CXX)
set(LV_CONF_SKIP ON CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
set(LV_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
set(LV_FETCH_DEPENDENCIES OFF CACHE BOOL "" FORCE)
add_subdirectory(../../managed_components/lvgl__lvgl lvgl)
# Match sdkconfig.defaults and let native sanitizers track LVGL allocations.
target_compile_definitions(lvgl PUBLIC LV_USE_STDLIB_MALLOC=LV_STDLIB_CLIB)
set(MAIN ../../main)
include(${MAIN}/fonts/font_sources.cmake)
add_library(mtg_fonts STATIC ${MTG_FONT_SOURCES})
target_include_directories(mtg_fonts PUBLIC ${MAIN})
target_link_libraries(mtg_fonts PUBLIC lvgl)
add_executable(mtg_font_test test_font_faces.c)
target_link_libraries(mtg_font_test PRIVATE mtg_fonts lvgl m)
set(TRANSFER ${MAIN}/counter_inventory.c ${MAIN}/counter_transfer.c ${MAIN}/transfer_codec.c
    ${MAIN}/keyboard.c ${MAIN}/tracker_state.c)
add_executable(mtg_ui_smoke ui_smoke.c settings_backend.c ${MAIN}/battery.c ${MAIN}/battery_ui.c ${TRANSFER} ${MAIN}/device_transfers.c ${MAIN}/transfer_ui.c ${MAIN}/quick_history.c ${MAIN}/tracker_quick.c
    ${MAIN}/power_page.c ${MAIN}/device_power.c ${MAIN}/screen_timeout.c ${MAIN}/shutdown_key.c ${MAIN}/shutdown_ui.c
    ${MAIN}/update_ui.c ${MAIN}/startup_ui.c ${MAIN}/update_page.c
    ${MAIN}/preference.c ${MAIN}/tracker_group.c ${MAIN}/group_shutdown.c ${MAIN}/dice_entropy.c
    ${MAIN}/device_settings.c ${MAIN}/settings_ui.c ${MAIN}/theme_catalog.c
    ${MAIN}/keyboard_ui.c ${MAIN}/tracker_ui.c ${MAIN}/section_stack.c ${MAIN}/section_flags.c ${MAIN}/play_gesture.c ${MAIN}/page_slide.c ${MAIN}/play_markers.c
    ${MAIN}/ui_theme.c ${MAIN}/ui_palette.c ${MAIN}/number_picker.c
    ${MAIN}/dice_screen.c ${MAIN}/dice_catalog.c ${MAIN}/dice_roll.c ${MAIN}/dice_render.c ${MAIN}/dice_motion.c)
target_include_directories(mtg_ui_smoke PRIVATE stubs ${MAIN})
target_link_libraries(mtg_ui_smoke PRIVATE mtg_fonts lvgl m)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(mtg_ui_smoke PRIVATE ui_alloc_faults.c)
    target_compile_definitions(mtg_ui_smoke PRIVATE MTG_UI_ALLOC_FAULTS MTG_TEST_THEME_SEEDS)
    foreach(operation lv_canvas_create lv_draw_buf_create lv_obj_create lv_obj_add_event_cb mtg_theme_colors)
        target_link_options(mtg_ui_smoke PRIVATE "-Wl,--wrap=${operation}")
    endforeach()
endif()

add_executable(mtg_display_test test_display.c ${MAIN}/board_display.c)
target_include_directories(mtg_display_test PRIVATE stubs ${MAIN})
target_link_libraries(mtg_display_test PRIVATE lvgl)

add_executable(mtg_touch_test test_board_touch.c ${MAIN}/board_touch.c ${MAIN}/play_gesture.c)
target_include_directories(mtg_touch_test PRIVATE stubs ${MAIN} ../../managed_components/waveshare__esp_lcd_touch_cst9217/include)
target_link_libraries(mtg_touch_test PRIVATE lvgl)

add_executable(mtg_cst_report_test test_cst_report.c)
target_include_directories(mtg_cst_report_test PRIVATE stubs)
target_link_libraries(mtg_cst_report_test PRIVATE lvgl)

add_executable(mtg_state_test ../test_tracker_state.c ${MAIN}/tracker_state.c)
add_executable(mtg_keyboard_test ../test_keyboard.c ${MAIN}/keyboard.c)
add_executable(mtg_motion_test ../test_dice_motion.c ${MAIN}/dice_motion.c
    ${MAIN}/dice_roll.c ${MAIN}/dice_catalog.c)
target_link_libraries(mtg_motion_test PRIVATE m)

set(QMI ../../managed_components/waveshare__qmi8658)
add_executable(mtg_motion_worker_test test_board_motion.c ${MAIN}/board_motion.c ${MAIN}/board_power_bus.c ${QMI}/qmi8658.c)
target_include_directories(mtg_motion_worker_test PRIVATE stubs ${QMI}/include)
target_link_libraries(mtg_motion_worker_test PRIVATE m)

add_executable(mtg_clock_test test_preference_clock.c ${MAIN}/preference_clock.c)
add_executable(mtg_restart_test test_board_restart.c)
target_include_directories(mtg_restart_test PRIVATE stubs)

add_executable(mtg_journal_test test_board_journal.c ${MAIN}/board_journal.c)
target_include_directories(mtg_journal_test PRIVATE stubs)
add_executable(mtg_battery_test test_battery.c ${MAIN}/battery.c ${MAIN}/board_battery.c ${MAIN}/board_power_bus.c)
target_include_directories(mtg_battery_test PRIVATE stubs)
add_executable(mtg_power_log_test test_board_power_log.c ${MAIN}/board_power_log.c ${MAIN}/board_power_bus.c)
target_include_directories(mtg_power_log_test PRIVATE stubs)

add_executable(mtg_inventory_test test_inventory.c ${MAIN}/counter_inventory.c ${MAIN}/tracker_state.c ${MAIN}/keyboard.c)
add_executable(mtg_transfer_test test_transfers.c group_sim.c ${TRANSFER} ${MAIN}/tracker_group.c ${MAIN}/group_shutdown.c
    ${MAIN}/preference.c ${MAIN}/theme_catalog.c)
add_executable(mtg_group_test test_groups.c ${TRANSFER} group_sim.c ${MAIN}/tracker_group.c ${MAIN}/group_shutdown.c
    ${MAIN}/preference.c ${MAIN}/theme_catalog.c)
add_executable(mtg_group_radio_test test_group_radio.c ${MAIN}/radio_plan.c ${MAIN}/dice_entropy.c)
target_include_directories(mtg_group_radio_test PRIVATE stubs)
add_executable(mtg_schema_test test_group_schema.c ${TRANSFER} group_sim.c ${MAIN}/tracker_group.c ${MAIN}/group_shutdown.c
    ${MAIN}/preference.c ${MAIN}/theme_catalog.c)
target_include_directories(mtg_schema_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(mtg_schema_test PRIVATE PREFERENCE_DEFINITIONS="schema_preferences.def")
add_executable(mtg_entropy_test test_dice_entropy.c ${MAIN}/dice_entropy.c)
target_include_directories(mtg_entropy_test PRIVATE stubs)

enable_testing()
foreach(suite mtg_inventory_test mtg_transfer_test mtg_schema_test mtg_group_radio_test mtg_group_test mtg_entropy_test mtg_state_test mtg_keyboard_test mtg_motion_test mtg_motion_worker_test mtg_clock_test mtg_restart_test mtg_journal_test mtg_battery_test mtg_power_log_test mtg_display_test mtg_touch_test mtg_cst_report_test mtg_ui_smoke mtg_font_test)
    target_include_directories(${suite} PRIVATE ${MAIN})
    # These test programs use C assertions, including in optimized builds.
    if(MSVC)
        target_compile_options(${suite} PRIVATE /UNDEBUG)
    else()
        target_compile_options(${suite} PRIVATE -UNDEBUG)
    endif()
    add_test(NAME ${suite} COMMAND ${suite})
    set_tests_properties(${suite} PROPERTIES TIMEOUT 180)
endforeach()

# Exercise the same ownership, damage and fault-recovery checks under PSRAM pressure.
add_test(NAME mtg_display_low_memory COMMAND mtg_display_test --no-page-buffer)
set_tests_properties(mtg_display_low_memory PROPERTIES TIMEOUT 180)
add_test(NAME mtg_display_fallback COMMAND mtg_display_test --fallback)
set_tests_properties(mtg_display_fallback PROPERTIES TIMEOUT 180)

add_test(NAME mtg_ui_soak COMMAND mtg_ui_smoke --soak 1459 1200)
set_tests_properties(mtg_ui_soak PROPERTIES TIMEOUT 180)

# The normal smoke test writes reference screenshots. Decode the panel byte
# order and compare every displayed pixel on the same journeys.
set_tests_properties(mtg_ui_smoke PROPERTIES FIXTURES_SETUP mtg_reference_frames)
add_test(NAME mtg_ui_swapped COMMAND mtg_ui_smoke --compare-swapped)
set_tests_properties(mtg_ui_swapped PROPERTIES FIXTURES_REQUIRED mtg_reference_frames TIMEOUT 180)

foreach(matrix radio power timeout battery quick play settings groups wifi transfers updates updates-swapped manual dice dice-swapped rapid graphics graphics-swapped)
    add_test(NAME mtg_ui_matrix_${matrix} COMMAND mtg_ui_smoke --matrix-${matrix})
    set_tests_properties(mtg_ui_matrix_${matrix} PROPERTIES TIMEOUT 900)
endforeach()
set_tests_properties(mtg_ui_matrix_updates PROPERTIES FIXTURES_SETUP mtg_update_frames)
set_tests_properties(mtg_ui_matrix_updates-swapped PROPERTIES FIXTURES_REQUIRED mtg_update_frames)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME mtg_ui_matrix_theme COMMAND mtg_ui_smoke --matrix-theme)
    add_test(NAME mtg_ui_matrix_alloc COMMAND mtg_ui_smoke --matrix-alloc)
    set_tests_properties(mtg_ui_matrix_alloc PROPERTIES TIMEOUT 180)
endif()

include(fw.cmake)

set(WIFI ${MAIN}/wifi_sync.c ${MAIN}/pair_link.c)
target_sources(mtg_ui_smoke PRIVATE ${WIFI} ${MAIN}/password_ui.c)
target_link_libraries(mtg_ui_smoke PRIVATE mbedtls)
add_executable(mtg_quick_sync_test test_quick_sync.c group_sim.c ${TRANSFER} ${WIFI}
    ${MAIN}/quick_history.c ${MAIN}/tracker_group.c ${MAIN}/group_shutdown.c
    ${MAIN}/preference.c ${MAIN}/theme_catalog.c)
target_include_directories(mtg_quick_sync_test PRIVATE stubs)
add_executable(mtg_pair_test test_pair_link.c ${MAIN}/pair_link.c)
add_executable(mtg_wifi_test test_wifi.c ${MAIN}/preference_clock.c group_sim.c ${TRANSFER} ${WIFI}
    ${MAIN}/radio_plan.c ${MAIN}/tracker_group.c ${MAIN}/group_shutdown.c ${MAIN}/preference.c ${MAIN}/theme_catalog.c)
foreach(suite mtg_pair_test mtg_wifi_test mtg_quick_sync_test)
    target_include_directories(${suite} PRIVATE ${MAIN})
    target_compile_options(${suite} PRIVATE -UNDEBUG)
    target_link_libraries(${suite} PRIVATE mbedtls)
    add_test(NAME ${suite} COMMAND ${suite})
endforeach()
