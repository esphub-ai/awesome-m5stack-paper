# PaperS3 waveform test

| Code | Phase 36 extra white pulse | 12-band scan |
| --- | --- | --- |
| A | On | One band starts per scan, 49 scans |
| C | Off | One band starts per scan, 49 scans |
| D | On | Two adjacent bands start together, 43 scans |
| E | Off | Two adjacent bands start together, 43 scans |

The test runs A → C → D → E → E → D → C → A. All strategies use the same 18 MHz clock, images and scan direction. Each round clears the screen, draws the same initial pattern, then performs nine updates without cleaning. The serial log records the driver duration for each update.

## Record the run

1. Fix the camera with the full screen in frame. Use 120 fps or 60 fps and lock exposure, focus and white balance.
2. Start recording at the start screen, tap once and move your hand away.
3. Keep recording until two seconds after COMPLETE. Expect roughly three minutes.
4. Send the original recording. Include approximate ambient temperature if known.

Compare A with C and D with E for the white pulse. Compare A with D and C with E for scan timing. Check the block that just turned white and the previous text strokes for residue, the static grayscale ramp for flicker, and the full active image for onset and settling times.
