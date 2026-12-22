# Sound Sequencer

Experimental standalone PAK for NextUI. It embeds all twelve TapLive patches
(A1-D3, rendered with the original `tap.c` synth at no variation) and lets you
build a short sequence with per-step gaps.

The list alternates Sound and Gap rows for each step, followed by `END`. A gap
is the spacing from the start of one sound to the start of the next; `0 ms`
starts them simultaneously (overlaps). The final step's gap also acts as the
wait before the sequence ends.

## Controls

- Up/Down: select a row (scrolls when the list grows)
- Left/Right on Sound: cycle A1-D3 and preview the sound
- Left/Right on Gap: +/- 10 ms (minimum 0, maximum 5000)
- L1/R1 on Gap: +/- 1 ms
- A: play the sequence
- X: add a new sound before END (A1, gap 100 ms)
- Y: delete the selected step (sound + gap)
- Start: reset to the default A1 / 100 ms / B2 example
- B/Menu: exit

## Build

```sh
cd experiments/sequencerlab
make PLATFORM=tg5040
```

Copy `build/tg5040/sequencerlab.elf`, `launch.sh`, and `pak.json` into
`Tools/tg5040/.debug/Sound Sequencer.pak/` on the SD card. The pak is hidden from the Tools list unless **Settings → Appearance → Show debug tools** is enabled.
