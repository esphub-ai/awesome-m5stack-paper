# PaperDIY display simulation

The capture runs the firmware's battery, Wi-Fi and TF-card apps against its original background, M5GFX rasterizer and bundled fonts. The host injects button presses, a battery reading, three access points and an SD benchmark fixture. Figures on screen are simulated inputs.

Use the pinned source trees in the parent `upstream.cmake`, with the same patches applied. Build with CMake, SDL2 and a C++17 compiler.

```sh
cmake -S . -B build -DPAPERDIY=/path/to/patched/demo -DM5GFX=/path/to/M5GFX -DLGFX_FONTS=/path/to/LGFX_Fonts
cmake --build build
./build/capture /path/to/patched/demo/main/assets/img_bg.png
```

Each PGM is a lossless dump of the portrait framebuffer. The gallery uses lossless PNG conversion.
