include(FetchContent)
set(vendor_dir "${CMAKE_BINARY_DIR}/paperdiy-components")

FetchContent_Declare(paperdiy
    URL https://codeload.github.com/m5stack/M5PaperDIY-UserDemo/tar.gz/71748ca831af4c67b18d63822fda45d1a2a1a739
    URL_HASH SHA256=dd1bc3b3c50b4e4b10e67161d8902cc2e7612b010d85b773d8c296d654a291fd
    PATCH_COMMAND git apply --no-index --whitespace=nowarn "${CMAKE_CURRENT_LIST_DIR}/esphub.patch")
FetchContent_GetProperties(paperdiy)
if(NOT paperdiy_POPULATED)
    FetchContent_Populate(paperdiy)
endif()

FetchContent_Declare(m5gfx
    URL https://codeload.github.com/m5stack/M5GFX/tar.gz/02107b828acb3eb782fccd747863638d64c876d7
    URL_HASH SHA256=0ccc52a1a5c5f937ca5ee322d2755bbf997547cbf00b25be43a82230657ddcf7
    SOURCE_DIR "${vendor_dir}/M5GFX")
FetchContent_GetProperties(m5gfx)
if(NOT m5gfx_POPULATED)
    FetchContent_Populate(m5gfx)
endif()

FetchContent_Declare(lgfx_fonts
    URL https://codeload.github.com/tobozo/LGFX_Fonts/tar.gz/253cf549fe0b1aa932be68fe06a13c3077918d61
    URL_HASH SHA256=f7e4ad548485b44ab7dba801a319ac1cdd4ffccda51bfde74d645f0883646182
    SOURCE_DIR "${vendor_dir}/LGFX_Fonts"
    PATCH_COMMAND git apply --no-index --whitespace=nowarn "${paperdiy_SOURCE_DIR}/patches/LGFX_Fonts.patch")
FetchContent_GetProperties(lgfx_fonts)
if(NOT lgfx_fonts_POPULATED)
    FetchContent_Populate(lgfx_fonts)
endif()

FetchContent_Declare(m5unified
    URL https://codeload.github.com/m5stack/M5Unified/tar.gz/2fe93c0c64f12f916e73a0605c86bf1241c06a6b
    URL_HASH SHA256=ce5f50d17815ababef2e72416d497abaffa303c4ee8c53178f40a7238f12dcf3
    SOURCE_DIR "${vendor_dir}/M5Unified"
    PATCH_COMMAND git apply --no-index --whitespace=nowarn "${paperdiy_SOURCE_DIR}/patches/M5Unified.patch")
FetchContent_GetProperties(m5unified)
if(NOT m5unified_POPULATED)
    FetchContent_Populate(m5unified)
endif()

FetchContent_Declare(mooncake
    URL https://codeload.github.com/Forairaaaaa/mooncake/tar.gz/572a7e488641f1c3f22e85d65c27f095ecf27d12
    URL_HASH SHA256=73ab8eaf57f8f72a8f80f61393c9c5d9be39a0ab45f588861e2c55d0891bb8b7
    SOURCE_DIR "${vendor_dir}/mooncake")
FetchContent_GetProperties(mooncake)
if(NOT mooncake_POPULATED)
    FetchContent_Populate(mooncake)
endif()

# Preserve the upstream main component and its relative asset paths under a distinct IDF name.
file(COPY "${paperdiy_SOURCE_DIR}/main/" DESTINATION "${vendor_dir}/paperdiy_app")
list(APPEND EXTRA_COMPONENT_DIRS "${vendor_dir}")
