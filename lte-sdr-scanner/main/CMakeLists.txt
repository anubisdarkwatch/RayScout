set(repo ${CMAKE_CURRENT_LIST_DIR}/..)

idf_component_register(
    SRCS "app_main.c" "scan.c" "pss.c" "sss.c" "synth.c" "sib1.c"
         "rs_config.c" "rs_display.c" "rs_wifi_portal.c"
    INCLUDE_DIRS "."
    REQUIRES esp_sdr sdr_os lte_phy board_xtal esp_timer nvs_flash app_update
             esp_wifi esp_netif esp_event esp_http_server esp_http_client
             esp_driver_gpio esp_driver_i2c esp_driver_spi)

target_include_directories(${COMPONENT_LIB} PRIVATE ${repo}/components/lte_phy)
set_source_files_properties(pss.c sss.c synth.c PROPERTIES COMPILE_OPTIONS "-O2;-ffast-math")
target_compile_definitions(${COMPONENT_LIB} PRIVATE LTE_BUILD_STAMP="rayscout-v1.4.0-nomodem")
