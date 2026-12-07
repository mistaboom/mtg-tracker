include("${CMAKE_CURRENT_LIST_DIR}/fonts/font_sources.cmake")
idf_component_register(
    SRCS fw_http.c fw_download.c fw_online.c fw_tls_esp.c fw_esp.c fw_install.c fw_crypto.c fw_peer.c fw_manual.c device_update.c update_ui.c startup_ui.c update_page.c main.c board_display.c board_touch.c board_cst_report.c board_motion.c board_restart.c board_diagnostics.c board_journal.c board_power_log.c preference_clock.c board_preference_clock.c dice_catalog.c dice_motion.c dice_screen.c dice_roll.c dice_render.c keyboard.c keyboard_ui.c number_picker.c tracker_ui.c section_stack.c section_flags.c play_gesture.c page_slide.c play_markers.c tracker_state.c ui_theme.c ui_palette.c
         power_page.c device_power.c screen_timeout.c shutdown_key.c shutdown_ui.c
         battery.c battery_ui.c board_battery.c board_power_bus.c
         counter_inventory.c counter_transfer.c transfer_codec.c device_transfers.c transfer_ui.c quick_history.c tracker_quick.c
         device_settings.c wifi_sync.c pair_link.c radio_plan.c password_ui.c settings_ui.c theme_catalog.c preference.c tracker_group.c group_shutdown.c group_radio.c dice_entropy.c
         ${MTG_FONT_SOURCES}
    INCLUDE_DIRS .
    EMBED_TXTFILES fw_public.pem
    PRIV_REQUIRES esp-tls http_parser app_update mbedtls esp_wifi esp_event esp_netif esp_driver_gpio esp_hw_support bootloader_support esp_timer nvs_flash esp_partition esp_app_format
                  espressif__esp_lcd_co5300 waveshare__esp_lcd_touch_cst9217)

if(MTG_RELEASE_BUILD)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MTG_RELEASE_BUILD=1)
endif()
