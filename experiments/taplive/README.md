# TAP Live for TrimUI Brick / NextUI

This experimental PAK lives under Tools/tg5040/.debug/TapLive.pak/ on the SD
card (copy the built elf, launch.sh, pak.json, font.bmp and FONT-LICENSE.txt
there). It is hidden from Tools unless **Settings → Appearance → Show debug
tools** is enabled. Start at a low device volume. No internet, Python, custom
fonts installed on the device or separate samples are required.

The PAK writes a small taplive.log inside its own folder each launch. If the
tool returns to NextUI immediately, check that file. Settings are in memory
and reset on exit. Removing the TapLive.pak folder uninstalls the tool.

## Controls

- Up and Down select Sound, Variation, Interval or Mode.
- Left and Right adjust the selected value. Hold to repeat. Changing Sound
  plays one tap when stopped.
- L and R change texture, variation by 10 points, interval by 50 ms, or mode.
- A plays once. Hold A to wait 300 ms after the first tap and then repeat
  at the selected interval. Release to stop. A replaces an active X repeat.
- X toggles immediate continuous repeat at the chosen interval.
- Y switches between Random and Original 5. Editing variation selects Random.
- Start resets the tap and synthesis counters. CPU sampling continues. B or Menu exits.

All twelve TAP Live pitches are included. A is Space, B is Letter, C is
Delete, D is Wide. Columns 1, 2, 3 are low, middle and high. Original 5
cycles through the five original treatments per sound. Random at 0% always
uses the first treatment. At 100% the offsets are up to two semitones, 11.5%
strength and 17% envelope time, with slight saturation variation.

## Performance check

Start with A2, 20% variation, 100 ms. Toggle X and press Start to measure a
steady run. Try D2 at 40 ms for the heaviest case. Wide lasts 83 ms so its
tail overlaps at high speeds. Check for audible artifacts and watch Late.
Changing settings resets the counters. The display refreshes approximately
four times per second while repeating. When adjusting a sound, a tap due
within 35 ms may keep its old settings to avoid missing its deadline.

App CPU measures the whole TAP Live process including the UI and audio.
Device CPU includes TAP Live and other system work. Both refresh once per
second, even when stopped. 100% means all online cores are busy. One fully
occupied core on a four-core device accounts for 25%. Compare stopped and
repeating after letting each run for at least two seconds.

CPU sampling uses process user and system time from getrusage and total
CPU time from /proc/stat. Idle and I/O wait count as idle time. The first
reading needs a full sample interval. CPU unavailable means the OS counters
could not be read.

Synth avg and Max time only the C render call using elapsed milliseconds.
Taps counts mixed attacks. Late counts repeat deadlines with no tap ready.
One tap is prepared ahead, so the render count may differ from Taps. These
measurements exclude speaker latency and do not detect device buffer underruns.
The SDL callback mixes signed 16-bit stereo at 44.1 kHz. SDL may convert for
hardware. The requested buffer size is 256 frames, with 512 and 1024 fallbacks.

## Build

Use the NextUI tg5040 cross toolchain environment from the repo, then:

```sh
cd experiments/taplive
make PLATFORM=tg5040
```

Copy `build/tg5040/taplive.elf`, `launch.sh`, `pak.json`, `font.bmp` and
`FONT-LICENSE.txt` into `Tools/tg5040/.debug/TapLive.pak/` on the SD card.
`main.c` is the controls, renderer, timing and audio scheduling; `font.bmp` is
a raster of DejaVu Sans Mono at 38 px with its license in this directory.
`font.py` optionally rebuilds it using Pillow; `seeds.py` regenerates
seeds.h. Run `make check` (host compiler) or `./check <wav-dir>` to verify the
synth voices.
