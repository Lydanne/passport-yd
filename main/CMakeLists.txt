idf_component_register(
    SRCS "movement_app.c" "movement_backup.c" "movement_backup_store.c" "movement_clock.c" "movement_dns.c" "movement_heart.c"
         "movement_idle.c" "movement_log.c" "movement_monitor_store.c" "movement_settings.c" "movement_sound.c"
         "movement_store.c" "movement_transfer.c" "movement_ui.c"
         "../assets/fonts/movement_font_16.c" "../assets/fonts/movement_font_24.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "movement_transfer.html"
    PRIV_REQUIRES bsp esp_event esp_http_server esp_hw_support esp_netif esp_partition esp_pm esp_timer
                  esp_wifi lwip nvs_flash
)
string(TIMESTAMP movement_build_date "%Y-%m-%d")
target_compile_definitions(${COMPONENT_LIB} PRIVATE MOVEMENT_BUILD_DATE="${movement_build_date}")
