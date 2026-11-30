cmake_minimum_required(VERSION 3.16)
project(paperdiy_display_sim)
find_package(SDL2 REQUIRED)
set(gfx "${M5GFX}/src")
set(fonts "${LGFX_FONTS}/src")
set(apps "${PAPERDIY}/main/apps")
file(GLOB gfx_sources "${gfx}/*.cpp" "${gfx}/lgfx/v1/*.cpp" "${gfx}/lgfx/v1/misc/*.cpp"
    "${gfx}/lgfx/v1/panel/*.cpp" "${gfx}/lgfx/v1/platforms/sdl/*.cpp" "${gfx}/lgfx/v1/touch/*.cpp"
    "${gfx}/lgfx/utility/*.c" "${gfx}/lgfx/Fonts/efont/*.c" "${gfx}/lgfx/Fonts/IPA/*.c")
file(GLOB font_sources "${fonts}/utility/lvgl/*.cpp" "${fonts}/utility/lvgl/*.c" "${fonts}/Fonts/lvgl/*.c")
add_executable(capture capture.cpp ${gfx_sources} ${font_sources}
    "${apps}/app_battery/app_battery.cpp" "${apps}/app_tf_card/app_tf_card.cpp" "${apps}/app_wifi_scan/app_wifi_scan.cpp")
target_include_directories(capture PRIVATE stubs "${gfx}" "${fonts}" "${apps}/app_battery" "${apps}/app_tf_card" "${apps}/app_wifi_scan" ${SDL2_INCLUDE_DIRS})
target_compile_features(capture PRIVATE cxx_std_17)
target_link_libraries(capture PRIVATE SDL2::SDL2)
