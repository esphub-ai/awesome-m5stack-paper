if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(FetchContent)
    FetchContent_Declare(papers3_user_demo
        URL https://codeload.github.com/m5stack/M5PaperS3-UserDemo/tar.gz/39d020e90f7a141c4cc56da0d340691cca21da04
        URL_HASH SHA256=13bac2c8a842f32d093f8024204ed1c17ddfc1779fd784ffcd6ac1d8a8584766
        PATCH_COMMAND git apply --no-index --whitespace=nowarn "${CMAKE_CURRENT_LIST_DIR}/esphub.patch")
    FetchContent_Declare(mooncake_lib
        URL https://codeload.github.com/Forairaaaaa/mooncake/tar.gz/refs/tags/v2.1.0
        URL_HASH SHA256=706182da9f44ffd86f7a29776f8ceebe67c0813744599542b730699f4ada40de)
    FetchContent_Declare(mooncake_log_lib
        URL https://codeload.github.com/Forairaaaaa/mooncake_log/tar.gz/refs/tags/v1.3.0
        URL_HASH SHA256=9e36de7ac2a425d0254db803eac9a02a8f6507d8016da3ce215aa3f11b5cc0cd)

    FetchContent_GetProperties(papers3_user_demo)
    if(NOT papers3_user_demo_POPULATED)
        FetchContent_Populate(papers3_user_demo)
    endif()
    FetchContent_GetProperties(mooncake_lib)
    if(NOT mooncake_lib_POPULATED)
        FetchContent_Populate(mooncake_lib)
    endif()
    FetchContent_GetProperties(mooncake_log_lib)
    if(NOT mooncake_log_lib_POPULATED)
        FetchContent_Populate(mooncake_log_lib)
    endif()

    set(demo "${papers3_user_demo_SOURCE_DIR}/main")
    file(GLOB_RECURSE demo_sources "${demo}/apps/*.cpp" "${demo}/hal/*.cpp" "${demo}/hal/*.c")
    file(GLOB_RECURSE mooncake_sources
        "${mooncake_lib_SOURCE_DIR}/src/*.c"
        "${mooncake_lib_SOURCE_DIR}/src/*.cc"
        "${mooncake_lib_SOURCE_DIR}/src/*.cpp")
    file(GLOB_RECURSE mooncake_log_sources
        "${mooncake_log_lib_SOURCE_DIR}/src/*.c"
        "${mooncake_log_lib_SOURCE_DIR}/src/*.cc"
        "${mooncake_log_lib_SOURCE_DIR}/src/*.cpp")
    set(sources "${demo}/main.cpp" ${demo_sources} ${mooncake_sources} ${mooncake_log_sources})
    set_source_files_properties("${demo}/main.cpp" PROPERTIES COMPILE_DEFINITIONS "app_main=papers3_factory_main")
    set(include_dirs
        "${demo}"
        "${demo}/assets"
        "${demo}/hal"
        "${demo}/apps"
        "${mooncake_lib_SOURCE_DIR}/src"
        "${mooncake_log_lib_SOURCE_DIR}/src")
endif()

idf_component_register(SRCS ${sources} PRIV_INCLUDE_DIRS ${include_dirs}
    PRIV_REQUIRES eh_agent driver esp_wifi esp_netif esp_event esp_timer fatfs sdmmc nvs_flash)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BOARD_ID=${EH_M5_BOARD_ID})
    target_compile_options(${COMPONENT_LIB} PRIVATE
        -Wno-error=format-truncation
        -Wno-error=deprecated-declarations
        -Wno-error=unused-variable
        -Wno-error=unused-but-set-variable
        -Wno-error=missing-field-initializers
        -Wno-error=sign-compare
        -Wno-error=switch)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/font_montserrat_medium_18.vlw" BINARY)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/font_montserrat_medium_24.vlw" BINARY)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/font_montserrat_medium_36.vlw" BINARY)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/img_bg.png" BINARY)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/img_icon_chg.png" BINARY)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/img_icon_mute_off.png" BINARY)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/img_icon_mute_on.png" BINARY)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/img_icon_wifi_scan.png" BINARY)
    target_add_binary_data(${COMPONENT_LIB} "${demo}/assets/img_logo.png" BINARY)
endif()
