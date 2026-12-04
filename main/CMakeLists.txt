idf_component_register(
    SRCS fw_http.c fw_download.c fw_online.c fw_tls_esp.c fw_esp.c fw_install.c fw_crypto.c fw_peer.c device_update.c update_ui.c main.c board_display.c board_touch.c board_cst_report.c board_motion.c board_restart.c board_diagnostics.c board_journal.c board_power_log.c dice_catalog.c dice_motion.c dice_screen.c dice_roll.c dice_render.c keyboard.c keyboard_ui.c number_picker.c tracker_ui.c section_stack.c play_gesture.c page_slide.c play_markers.c tracker_state.c ui_theme.c ui_palette.c
         counter_inventory.c counter_transfer.c transfer_codec.c device_transfers.c transfer_ui.c
         device_settings.c wifi_sync.c pair_link.c radio_plan.c password_ui.c settings_ui.c theme_catalog.c preference.c tracker_group.c group_radio.c dice_entropy.c
         fonts/mtg_font_16.c fonts/mtg_font_24.c fonts/mtg_font_32.c fonts/mtg_font_40.c fonts/mtg_font_48.c fonts/mtg_font_64.c fonts/mtg_font_80.c fonts/mtg_font_88.c fonts/mtg_font_136.c
    INCLUDE_DIRS .
    EMBED_TXTFILES fw_public.pem
    PRIV_REQUIRES esp-tls http_parser app_update mbedtls esp_wifi esp_event esp_netif esp_driver_gpio esp_hw_support bootloader_support esp_timer nvs_flash esp_partition esp_app_format
                  espressif__esp_lcd_co5300 waveshare__esp_lcd_touch_cst9217)
