# awesome-m5stack-paper

EspHub projects and firmware examples for the **M5Stack Paper** series (`m5stack/paper-color`, `m5stack/paper-diy`, `m5stack/paper-v11`, `m5stack/papermono`, `m5stack/papermono-lite`, `m5stack/papers3`).

## Supported Boards

| Board ID | Model | SoC | Flash | PSRAM | `m5_board_id` |
|---|---|---|---|---|---|
| `m5stack/paper-color` | M5Stack Paper Color | `esp32s3` | 16 MB (Quad) | Octal | `28` |
| `m5stack/paper-diy` | M5Stack PaperDIY | `esp32s3` | 16 MB (Quad) | Octal | `34` |
| `m5stack/paper-v11` | M5Stack Paper v1.1 | `esp32` | 16 MB (Quad) | Quad | `7` |
| `m5stack/papermono` | M5Stack PaperMono | `esp32s3` | 16 MB (Quad) | Octal | `29` |
| `m5stack/papermono-lite` | M5Stack PaperMono-Lite | `esp32s3` | 16 MB (Quad) | Octal | `29` |
| `m5stack/papers3` | M5Stack PaperS3 | `esp32s3` | 16 MB (Quad) | Octal | `19` |

## Projects

| Slug | Name | Boards | EspHub Project ID |
|---|---|---|---|
| `bar-graph` | Paper Bar Graph | `m5stack/paper-v11`, `m5stack/papermono`, `m5stack/papermono-lite`, `m5stack/papers3` | `c8f80666-f109-4649-93f6-ba6b4728d9af` |
| `basic-display` | Paper Color Basic Display | `m5stack/paper-color` | `0cf1d865-04dc-4cb9-88c1-eee9588abc3e` |
| `battery-status` | Paper Color Battery Status | `m5stack/paper-color` | `8bf8567e-0edb-43aa-977c-f1be4d6ac51f` |
| `button` | Paper Color Button | `m5stack/paper-color` | `9db71540-536f-47e0-a04e-b7485a56d96e` |
| `color-bands` | Paper Color Bands | `m5stack/paper-color` | `4689577f-56cd-4aa7-9260-11c1ee3f85fb` |
| `easy-tag` | Paper Color Easy Tag | `m5stack/paper-color` | `4d7f3892-eb08-4669-ab28-ab22e3d2f3fc` |
| `factory-demo` | Paper Color Factory Demo | `m5stack/paper-color` | `d5e23373-33ae-4e17-b029-3d3476ffa7a8` |
| `ir-nec` | Paper Color IR NEC | `m5stack/paper-color` | `f36b374b-32da-49ab-8c98-5619d863cbe5` |
| `m5pm1-wakeup` | Paper Color M5PM1 Wakeup | `m5stack/paper-color` | `4a097de1-72c9-497f-b708-cb43b3eae23b` |
| `mic-record` | Paper Color Mic Record | `m5stack/paper-color` | `e7505ebd-a36b-471f-8dd8-78a8165337ad` |
| `microsd-png` | Paper Color MicroSD PNG | `m5stack/paper-color` | `9a251476-52e2-40ef-a326-32954399e307` |
| `rgb-led` | Paper Color RGB LED | `m5stack/paper-color` | `1ad8bff6-1445-44af-b772-85cbb7efe799` |
| `rtc-local` | Paper Color RTC Local | `m5stack/paper-color` | `d667b518-0e2d-4cf9-8f14-5b183b4ce9e3` |
| `rtc-pm1-wake` | Paper Color RTC PM1 Wake | `m5stack/paper-color` | `2a8f4c52-dad9-4d09-ba87-494634d820b3` |
| `rtc-wakeup` | Paper Color RTC Wakeup | `m5stack/paper-color` | `62afa6bf-e82a-4019-a91c-7bd4618d97b6` |
| `scroll-text` | PaperDIY Scroll Text | `m5stack/paper-diy` | `3ba591cb-73f9-4ec7-8cf4-05f8c685e9ee` |
| `sd-image-viewer` | Paper Color SD Image Viewer | `m5stack/paper-color` | `6e99bcb1-521d-43d1-ad42-794a43eb5df5` |
| `sht40` | Paper Color SHT40 | `m5stack/paper-color` | `ce04f8f6-1434-4c2a-aef9-932d35b09957` |
| `speaker-tone` | Paper Color Speaker Tone | `m5stack/paper-color` | `ae5851dc-6579-4854-bb02-662f6342f3ec` |
| `touch-drag` | PaperS3 Touch Drag | `m5stack/papers3` | `2075dc2b-43b4-4321-bb9e-2f868be8f2b4` |
| `uiflow-sht4x` | Paper Color UiFlow SHT4X | `m5stack/paper-color` | `cf0ab89e-ffdb-4e57-af9a-714638a3953b` |

## Local Validation & Build

```bash
npm run validate
npm test
python3 scripts/build.py --all --out dist
```
