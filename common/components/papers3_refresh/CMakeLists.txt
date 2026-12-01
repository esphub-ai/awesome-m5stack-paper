idf_component_register(
    SRCS papers3_refresh.cpp band_scan.c
    INCLUDE_DIRS "include"
    REQUIRES epdiy
    PRIV_REQUIRES esp_driver_gpio esp_system esp_rom
    EMBED_FILES balanced.bin history.bin black_clean.bin
)
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lcd_do_update")

# Apply the PaperS3 porch only to epdiy's LCD scan driver.
idf_component_get_property(epdiy_dir epdiy COMPONENT_DIR)
idf_component_get_property(epdiy_lib epdiy COMPONENT_LIB)
set_property(SOURCE "${epdiy_dir}/src/output_lcd/lcd_driver.c"
    TARGET_DIRECTORY ${epdiy_lib} APPEND PROPERTY COMPILE_OPTIONS
    "-include" "${CMAKE_CURRENT_LIST_DIR}/papers3_lcd_timing.h")
