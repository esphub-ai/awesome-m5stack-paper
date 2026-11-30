if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(FetchContent)
    FetchContent_Declare(otp_demo
        URL https://codeload.github.com/m5stack/M5PaperMono-OTP-Demo/tar.gz/aecf81dbbea43a8a97e91c1b271f25ed6ff48a65
        URL_HASH SHA256=62910ede03930d3570dfbecf7596473c51551525997bdec5172f07e85798ce5c)
    FetchContent_GetProperties(otp_demo)
    if(NOT otp_demo_POPULATED)
        FetchContent_Populate(otp_demo)
    endif()
    set(driver "${otp_demo_SOURCE_DIR}/components/EDP_OTP_LUT_demo")
    set(sources "${otp_demo_SOURCE_DIR}/main/main.cpp" "${driver}/src/EDP_OTP_LUT_demo.cpp" "${driver}/src/EDP_SPI.cpp")
    set(includes "${driver}/include")
    set_source_files_properties("${otp_demo_SOURCE_DIR}/main/main.cpp" PROPERTIES COMPILE_DEFINITIONS app_main=papermono_demo_main)
endif()

idf_component_register(SRCS ${sources} PRIV_INCLUDE_DIRS ${includes} PRIV_REQUIRES esp_driver_gpio esp_driver_spi esp_timer)
