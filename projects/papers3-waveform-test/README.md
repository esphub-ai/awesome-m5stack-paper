# PaperS3 waveform test

A runs the reader's Balanced waveform. B runs LilyGO's 27–30 °C GL16 table, selected at a fixed lookup temperature of 28 °C. This value selects the table and does not measure panel temperature.

Both arms use the same PaperS3, 18 MHz pixel clock, 12 bands, scan direction, input frames, and cleanup waveform. Each round cleans to white, cleans into step 00 and holds, then makes nine updates without cleaning. The order is A → B → B → A so both variants run early and late. The upper blocks alternate black and white in opposite directions. Fine strokes and text show residual outlines. The static and changing ramps show whether unchanged gray areas flash and whether changing gray areas settle evenly. The serial log records the driver duration for each update.

## Record the run

1. Install the private test project on a PaperS3. Let the panel reach a stable room temperature.
2. Mount the camera and keep the panel fully in frame. Use 120 fps if available, or 60 fps. Lock exposure, focus and white balance. Keep the light steady and out of the panel's reflections.
3. Start an original video recording at the test's start screen. Tap once and take your hand out of frame. Let all four rounds run until COMPLETE. Keep recording for two more seconds.
4. Share the original video, with its frame rate and approximate ambient temperature if known. If the screen says DISPLAY ERROR, keep that recording and run again.

For each matching step, count from the first visible change to the last visible change. Compare transient brightness in the static gray ramp and settled brightness in the blocks. Use the white block that just lost its black fill, the shifted strokes, and the text lines to compare ghosting at the same time after each refresh. Exclude the clean transitions between rounds.
