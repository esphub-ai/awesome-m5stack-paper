# awesome-m5stack-paper

EspHub projects and firmware examples for the **M5Stack Paper** series (`m5stack/paper-color`, `m5stack/paper-diy`, `m5stack/paper-v11`, `m5stack/papermono`, `m5stack/papermono-lite`, `m5stack/papers3`).

## Supported Boards

| Board ID | Model | SoC | Flash | PSRAM | `m5_board_id` |
|---|---|---|---|---|---|
| `m5stack/coreink` | M5Stack CoreInk | `esp32` | 4 MB (Quad) | — | `6` |
| `m5stack/paper-color` | M5Stack Paper Color | `esp32s3` | 16 MB (Quad) | Octal | `28` |
| `m5stack/paper-diy` | M5Stack PaperDIY | `esp32s3` | 16 MB (Quad) | Octal | `34` |
| `m5stack/paper-v11` | M5Stack Paper v1.1 | `esp32` | 16 MB (Quad) | Quad | `7` |
| `m5stack/papermono` | M5Stack PaperMono | `esp32s3` | 16 MB (Quad) | Octal | `29` |
| `m5stack/papermono-lite` | M5Stack PaperMono-Lite | `esp32s3` | 16 MB (Quad) | Octal | `29` |
| `m5stack/papers3` | M5Stack PaperS3 | `esp32s3` | 16 MB (Quad) | Octal | `19` |

CoreInk belongs in this series because its primary display is an e-paper panel.

## Projects

| Slug | Name | Boards | EspHub Project ID |
|---|---|---|---|
| `factory-demo` | Paper Color Factory Demo | `m5stack/paper-color` | `d5e23373-33ae-4e17-b029-3d3476ffa7a8` |
| `github-trending` | Paper Color GitHub Trending | `m5stack/paper-color` | `5e14d42a-6c9c-4e0f-8cbf-280c558da1a4` |
| `hacker-news` | PaperS3 Hacker News | `m5stack/papers3` | `956ea203-c0aa-4fc8-a2bd-741a1e85c2d1` |
| `paperdiy-factory` | PaperDIY Factory Demo | `m5stack/paper-diy` | `35e6f262-6b48-4c80-8994-fb1b74223594` |
| `papermono-refresh` | PaperMono E-Paper Refresh Lab | `m5stack/papermono`, `m5stack/papermono-lite` | `7926c18c-5bdb-4c3b-8960-1daf5ae7acd7` |
| `papers3-factory-demo` | PaperS3 Factory Demo | `m5stack/papers3` | `531d3aad-280c-4ad2-923d-17808650cedc` |
| `sdcard-reader` | sdcard-reader | `m5stack/papers3` | `455a7be8-fe8e-4707-8e9f-d1ab69cf8ff8` |
| `x-trends` | PaperS3 X Trends | `m5stack/papers3` | `9e7317f0-f2a1-452e-8d62-32310dd105d7` |

## Local Validation & Build

```bash
npm run validate
npm test
python3 scripts/build.py --all --out dist
```

## Return to EspHub Bootloader

Hold the listed button while powering on the board. Keep it pressed until the application samples it at startup.

| Board | Button |
|---|---|
| `m5stack/coreink` | BtnB (press the dial, GPIO 38) |
| `m5stack/paper-color` | BtnB |

For an in-app **Return to EspHub Bootloader** action, include `eh_agent.h` and call `eh_enter_bootloader()` after `eh_agent_start()` succeeds. The device restarts on success. If the call returns an error, report it in the application.
