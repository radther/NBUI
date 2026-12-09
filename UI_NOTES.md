# Neo UI notes

The launcher and Settings share one Neo-brutalist design language: cream paper,
near-black ink, flat saturated accents, 3px outlines, hard 6px shadows, and
rounded cards. The goal is a printed-paper feel rather than a generic dark
launcher.

## Source of truth

- Palette, geometry, rounded primitives: `workspace/all/common/neo.h` / `neo.c`
- Shared chrome: `NEO_header`, `NEO_blitHardwareGroup`, `NEO_blitButtonGroup`,
  `NEO_message`
- Main menu composition: `workspace/all/nextui/nextui.c`
- Settings composition: `workspace/all/settings/menu.cpp`,
  `settings.cpp`, `wifimenu.cpp`, `btmenu.cpp`
- Built-in colour preset: `skeleton/SYSTEM/res/palettes/Neo.txt`

## Themes

- Settings > Appearance > **Dark mode** switches the shared Neo palette at
  runtime. `NEO_color` reads `CFG_getDarkMode()`, so NextUI, Settings, the
  in-game pause menus, notifications and screen transitions all follow without
  per-screen theme code.
- Light keeps cream paper, near-black ink and saturated accents. Dark uses a
  dark blue-gray canvas, warm off-white ink and bright accent cards. Selected
  rows, headers and badges switch to a dedicated dark accent ink so yellow,
  green, coral and orange fills stay vivid without losing contrast; card
  shadows switch to black.
- The old per-colour custom palette editor is parked from Appearance while the
  light/dark themes own the look. The palette-file backend remains in place for
  a future advanced editor.

## Type system

- Display / cover titles: **Archivo Black** (`font-display.ttf`, OFL).
- UI body and list rows: **Space Grotesk Medium** (`font-neo.ttf`, OFL).
- Selected rows and emphasis: **Space Grotesk Bold** (`font-neo-bold.ttf`).
- Kickers, labels, hardware clock: **Space Mono Bold** (`font-label.ttf`, OFL).
- The legacy Tools paks keep the user-selectable body font so existing
  hard-coded layouts and non-Latin text continue to work.

The Neo fonts are loaded once in `GFX_loadSystemFont` as `font.neo`,
`font.neoBold`, `font.neoSmall`, `font.label`, `font.poster`, and
`font.display`. They fall back to the active system font if an asset is missing.

## Geometry

- Cards: 12px radius, 3px ink border, 6px hard shadow.
- Chips/badges: 6px radius.
- Header: 90px tall; hardware pill: 72px tall; hints: 72px tall.
- List row: 78px tall; six rows are visible on the Brick. Unselected rows are
  flat text with no separators or floating accent bar; the selected row is the
  only card and has no trailing chevron.
- List screens are full width. There is no right-hand poster/art column and no
  outer screen frame or corner registration marks; the cream paper runs edge
  to edge with no background pattern.

## Floating game media

- The selected game in a system list floats a physical-media object on the
  right: cartridges extrude from the support scan, discs stay thin, and UMDs,
  floppies, cassettes, cards and arcade marquees get their own proportions.
- Folder-based disc games use the support scan inside
  `<game folder>/.media/`, so PlayStation, Dreamcast and similar libraries
  show the real disc once scraped.
- Games without a scan use the shipped blank-media placeholder for their
  system in `skeleton/SYSTEM/res/media/`. Each placeholder is a real
  ScreenScraper support scan with the game-specific label replaced by a blank
  NBUI sticker, so the shell, rim and media proportions match the system.
- Unknown systems still fall back to generated media shapes.
- The object uses the same float, yaw sway, selection pop and live-transition
  offset as the existing floating-media overlay.
- In-game pause screens reuse the same header, hardware pill, list cards and
  prompt cards on the cream canvas: main pause menu, options/submenus, messages,
  achievements, and the save/load preview card. The paused game frame is shown
  dimmed behind the chrome; letterboxed areas stay paper-coloured.
- In-game toasts (save/load, screenshot, achievements) use a compact paper card
  with the same 3px ink border and hard shadow. A bright square badge carries
  the category: green save, blue load, red failure, yellow achievement, lilac
  offline and cyan utility, with dark ink glyphs. Toast text is Space Grotesk
  Bold and truncates to the safe screen width.

`GFX_UI_NEO` opts an app into the cream Neo canvas. NextUI and Settings set it;
legacy Tools keep their original dark canvas so existing hard-coded white text
and graphs stay readable.

## Animations

- Main-menu selection snaps to the new row immediately, then plays a 160ms
  direction-aware spring: down press = dip down/return, up press = dip
  up/return. The list rows themselves stay still; only the card + text shake.
- The list keeps one row of context above and below the cursor when possible.
  When the window shifts under a cursor already at the margin, the rows snap
  instantly and the cursor still does its spring, so the feedback stays on the
  card rather than the whole list.
- Selected title text fades in over 70ms from the new row. The card and text are
  separate ARGB surfaces; `PLAT_drawOnLayer` respects
  `SDL_SetSurfaceAlphaMod` so the text can fade without an opaque background.
- Settings lists: the selected row also snaps instantly and plays the same
  direction-aware 160ms spring. The main loop redraws only while
  `MenuList::animating()`.
- In-game pause lists use the same motion as the home list: instant selection,
  a 160ms direction-aware card shake and a 70ms selected-label fade. Left/right
  value changes shake horizontally; up/down row changes shake vertically.
- Pause options/subscreens use the same camera pan as system navigation:
  opening a submenu enters from the right, backing out enters from the left,
  with the same 170ms/240ms snappy/comfy timing.
- The paused game backdrop and the static pause chrome are baked once per menu
  session and reused. Only the selected row is redrawn during a shake, and idle
  menus sleep in `GFX_delay()` instead of rebuilding the whole screen.
- Save/load previews are decoded once after the first pause frame is visible and
  the decoded image is reused for the rest of the menu session. Passing over
  Save/Load no longer waits on the SD card or image decoder.
- Quick menu selection uses the same 160ms directional shake as the lists:
  horizontal when moving left/right, vertical when moving between the top row
  and the actions row. The selected card and its shadow move together; the rest
  of the grid stays fixed. `neo_qm_anim_start` drives the redraw window and is
  cleared only after the zero-offset final frame is drawn, so the icons always
  return to their exact starting positions.
- Quick menu navigation is vertical: it sits above the game list, so opening
  pans the camera up (the menu drops in from the top) and closing pans down.
  It uses the same spring, direction logic and 170ms/240ms timing as the lists,
  and stays interactive during the pan: moving between cards or actions
  recomposes the incoming page while it slides.
- System navigation is a camera pan across a two-page strip: the old and new
  screens stay adjacent and move together. Forward pans the camera right (the
  new page comes from the right); back pans left. One spring overshoots and
  whips back; there is no stack, fade or cross-dissolve. Snappy is 170ms, comfy
  240ms; frames are paced at 60fps so the spring reads on-device.
- Both transition frames are composed on the GPU as render-target textures and
  panned directly. There is no `glReadPixels` readback or per-pixel alpha pass,
  so the spring starts immediately instead of after a full-frame capture. On
  the Brick this cuts first-frame latency from roughly 170-290ms to 30-60ms.
  The selection pill is baked into the incoming page before composition, so it
  travels with the page instead of sitting at its final screen position.
- Game-switcher art keeps its short slide/fade transition.
- No blur passes, no per-frame scaled surfaces; only opaque rects, rounded
  scanline fills, hard shadows and cached icons.

## Fast visual iteration

`scripts/lima-ui.sh root|gba|quick|switcher` builds the desktop UI inside the
ARM64 Lima VM, runs it under Xvfb and writes `/tmp/neo-ui-<state>.png` in the
VM. Pull it with `limactl shell cartridge -- cat ...` or use the helper output.

This loop is intentionally separate from the device build; a desktop rebuild is
about a second once the VM is warm.

## Device build / deploy

```sh
make setup
make common PLATFORM=tg5040 TOOLCHAIN_FILE=makefile.native-cross
make special package
scripts/install-neo-tg5040.sh
```

Cores are reused from `workspace/tg5040/cores/output`; a UI-only rebuild does
not need `COMPILE_CORES=true`.

`scripts/install-neo-tg5040.sh` reads the expected version from the built
`MinUI.zip`, backs up ROM/save inventories, pushes the zip, reboots, and verifies
that the ROM/save lists and save hashes are unchanged. If the version string is
unchanged (same date/build), the script exits early; push `build/BASE/MinUI.zip`
manually in that case.

## Capturing the Brick framebuffer

`/mnt/SDCARD/fbscreenshot` writes PNGs with red and blue swapped on the Brick.
For true colours:

```sh
convert raw.png -separate -swap 0,2 -combine corrected.png
```

## UpdaterNB

`UpdaterNB` is not a separate UI. The pak runs the Settings binary with
`--updaternb`, which opens `OTA::Menu` from `workspace/all/settings/otamenu.cpp`
directly. It uses the same `MenuList`, Neo header, rows, shadows and button
pills as Settings and the home screen, so changes to the shared menu style show
up in the updater automatically. The original firmware `Updater` pak stays
installed for switching back to upstream NextUI.
