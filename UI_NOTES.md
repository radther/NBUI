# Neo UI notes

The launcher and Settings share one Neo-brutalist design language: cream paper,
near-black ink, flat saturated accents, 3px outlines, hard 6px shadows, and
rounded cards. The goal is a printed-paper feel rather than a generic dark
launcher.

## Source of truth

- Palette, geometry, rounded primitives: `workspace/all/common/neo.h` / `neo.c`
- Shared chrome: `NEO_header`, `NEO_blitHardwareGroup`, `NEO_blitButtonGroup`,
  `NEO_message`. Converted tool paks use a single `TOOL` kicker above their own
  title so the header top line never repeats the tool name.
- Shared components: `NEO_tag` / `NEO_tag_colored`, `NEO_clock_face_*`,
  `NEO_border_width`, `NEO_shadow_offset`, `NEO_progress` (rounded progress
  bar with hard shadow, used by the updater overlay, Battery and Scraper),
  `NEO_stat_card` (accent tag + large value + caption/progress bar, used by
  Battery and Scraper), `NEO_value_card` (selectable editor tile with tag +
  big value, used by Clock), `NEO_fit_text` / `NEO_wrap_text` /
  `NEO_wrap_text_block` / `NEO_text_wrapped` (safe UTF-8 truncation and full
  multi-line wrapping, used by Files and Pak Store), `NEO_list_row` /
  `NEO_list_row_icons` / `NEO_list_row_color` (home-style selectable row with
  normal, yellow selected and flat inactive states, plus optional value meta,
  trailing system icons or colour swatch; used by Files, Pak Store, Settings,
  Led Control and its network/Bluetooth lists), `NEO_swatch` (shared outlined
  colour chip used by colour rows and the Led Control light card),
  `NEO_keycap` (recessed idle keycap that becomes an accent card with hard
  shadow while pressed, used by the Input tester), `NEO_thumb_row`
  (thumbnail/box-art row with title, right-aligned time/score meta and
  caption, used by Game Tracker), `NEO_toast_create` / `NEO_toast_rect` /
  `NEO_toast_draw` (shared `BOOTING...` / `EXITING...` bottom status toast),
  `NEO_text_alpha` (alpha-faded text used by the in-game pause menus),
  `NEO_list_move_selection` (clamped/wrapping cursor step), `NEO_List`
  (the one shared stateful list view: owns count, cursor, lookahead scroll
  window, direction-aware shake, directional input polling and two-pass row
  rendering; screens supply row data/callbacks plus hooks for special
  navigation/value actions), `NEO_ListRow` / `NEO_List_draw_data` (declarative
  text/icons/colour/thumb rows), `NEO_spring_ease` / `NEO_shake` /
  `NEO_Shake` (horizontal/vertical axis support) / `NEO_pop_blit` /
  `NEO_pop_progress` / `NEO_pop_fade` / `NEO_scrim` / `NEO_pop_scrim`
  (main-UI pan spring, 160ms selection bounce, overshooting pop-in overlay
  and its timed scrim/fade),
  `NEO_list_scroll_start` (lookahead window math used inside `NEO_List`), and
  `NEO_color_mix`. The shared list view is used by the NextUI home screen,
  Settings (via C++ `MenuList`), Files, Pak Store, Scraper, Game Tracker,
  Led Control and the in-game pause/options menus.
- Main menu composition: `workspace/all/nextui/nextui.c`
- Settings composition: `workspace/all/settings/menu.cpp`,
  `settings.cpp`, `wifimenu.cpp`, `btmenu.cpp`, `keyboardprompt.cpp`,
  `colorpickermenu.cpp`. List screens draw through the shared row components
  and lookahead scrolling, `NEO_message`, a paper description box above the
  standard `NEO_blitButtonGroup` footer hints; the on-screen keyboard and
  colour picker use shared cards, text and button groups.
- Battery composition: `workspace/all/battery/battery.c`
- Game Tracker composition: `workspace/all/gametime/gametime.c`
- Block clock composition: `workspace/all/block/block.c`
- Clock editor composition: `workspace/all/clock/clock.c`
- Input tester composition: `workspace/all/minput/minput.c`
- Led Control composition: `workspace/all/ledcontrol/ledcontrol.c`
- Scraper composition: `workspace/all/scraperui/scraperui.c`
- Files composition: `workspace/all/files/files.c`
- Pak Store composition: `workspace/all/pakstore/pakstore.c`
- Built-in colour preset: `skeleton/SYSTEM/res/palettes/Neo.txt`

## Themes

- Settings > Appearance > **Dark mode** switches the shared Neo palette at
  runtime. `NEO_color` reads `CFG_getDarkMode()`, so NextUI, Settings, Block,
  Battery, Clock, Scraper, Files, the in-game pause menus, notifications and
  screen transitions all follow without per-screen theme code.
- Light keeps cream paper, near-black ink and saturated accents. Dark uses a
  dark blue-gray canvas, warm off-white ink and bright accent cards. Selected
  rows, headers and badges switch to a dedicated dark accent ink so yellow,
  green, coral and orange fills stay vivid without losing contrast; card
  shadows switch to black.
- The old per-colour custom palette editor is parked from Appearance while the
  light/dark themes own the look. The palette-file backend remains in place for
  a future advanced editor.

## Boot and install branding

- Boot and install/update screens stay dark regardless of the Light/Dark
  setting. The core NBUI logo uses the dark-mode Neo roles: `NBUI` on one line
  in Space Grotesk Bold (`#13110E`) inside a rounded yellow selected-row card
  (`#F1CC63`) with an off-white ink border (`#EDEDE9`) and an offset black hard
  shadow, on transparent or `#161B23` backgrounds.
- Shipped as the 440x192 transparent `skeleton/SYSTEM/res/logo.png` (and the
  platform `install/logo.png` copies used by `show2`), the updated
  `Bootlogo.pak` NextUI presets (`bootlogo.bmp` / `bootlogo_minui_next.bmp` /
  `MinUI Next.bmp`) at full screen resolution (`1024x768` Brick, `1280x720`
  Smart Pro, H700 panel resolution) on `#161B23`, and the H700 boot-shim
  `fbsplash` rendering.
- The tg5040/tg5050 installer refreshes `/mnt/boot/bootlogo.bmp` from the
  updated default preset during updates only when it still contains the old
  shipped NextUI logo, so user-selected custom boot logos are preserved.
- `show2` uses the embedded Space Grotesk Bold font and always-dark Neo palette
  (`#161B23` background, `#EDEDE9` text). Its indeterminate install/update bar
  matches the shared `NEO_progress` card style and uses ease-out cubic
  sweeps that start fast and slow into each side. Install/update FIFO messages
  report the current stage (`Preparing files...`, `Extracting NBUI files...`,
  `Finalizing ...`, `Starting NBUI...`).
- Power off/reboot uses the shared `NEO_power_screen` (`NEO_BG` canvas, NBUI
  logo, Space Grotesk Bold `NEO_INK` message) instead of the legacy font and
  colour palette.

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
- Flat accent tags use `NEO_tag`: 6px radius, shared border, accent-ink label.
  Neutral tags such as unselected zoom controls use `NEO_tag_colored`.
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

- All list views are driven by the shared `NEO_List` component. It handles
  Up/Down cursor movement (with configurable wrap), lookahead scrolling,
  Left/Right and L1/R1 hooks, and the 160ms directional shake. Screens pass row
  callbacks/data and optional hooks only for special cases (home page jumps,
  Settings value/toggle changes, Files pane actions, etc.).
- All lists: Up/Down shake vertically. Left/Right and L1/R1 shake the current
  row horizontally even when the cursor does not move (for example Settings
  value/toggle rows); when a hook moves the cursor instead, the shake follows
  the actual move. The list rows themselves stay still; only the selected card
  and floating cart follow the shake offset.
- The list keeps one row of context above and below the cursor when possible.
  When the window shifts under a cursor already at the margin, the rows snap
  instantly and the cursor still does its spring, so the feedback stays on the
  card rather than the whole list.
- Selected title text fades in over 70ms from the new row. The card and text are
  separate ARGB surfaces; `PLAT_drawOnLayer` respects
  `SDL_SetSurfaceAlphaMod` so the text can fade without an opaque background.
- Settings lists inherit the shared `NEO_List` through the C++ `MenuList` base
  (and the custom color picker uses the same engine directly), so every
  Settings screen and submenu gets the same directional shake. Settings uses
  the standard `TOOL` header kicker with the page title beside it.
- In-game pause/options and achievement lists also use `NEO_List` for cursor,
  scroll, input and direction-aware shake while keeping their custom row
  drawing and paused-game chrome caching.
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
- Launching a game or tool stays on the current screen and slides a compact
  bottom toast up from below the screen edge with the shared spring, without
  dimming the page. The toast is a selected-list-item card (yellow fill, ink
  border, hard shadow, bold accent ink, at the selected row's height and font
  size) reading `BOOTING...`, centred in the lower third above everything. The
  snapshot includes the current page, selection pill and floating 3D cart, and
  stays on screen while the app initialises.
- On return, the launched app/emulator shows the same selected-row toast with
  `EXITING...` over its current frame before tearing down. The shared `GFX_quit`
  path does this automatically for tools; minarch does it for the pause menu
  (keeping the menu frame visible instead of flashing gameplay) and for its
  other quit paths from the captured GL frame. The settled toast frame is
  presented and saved to `/tmp/nextui_return.raw`, covering the exit/relaunch
  pause, and the wrapper exports `NEXTUI_LAUNCHED` around the launch command.
  NextUI then pans its fresh home page in from the left over that saved frame
  instead of fading through black; if an app cannot save a frame, the saved
  launch toast frame is used as the fallback. `Menu transitions` controls both
  directions; with transitions off launches keep the original direct handoff
  and no exit toast is shown.
- On the Linux fbdev EGL targets (tg5040, tg5050 and H700), creating an SDL
  window can make the display driver zero its freshly allocated display
  buffers, which are the panel's live framebuffer pages. While a saved
  launch/return frame is waiting, the shared framebuffer clear guard skips
  exactly that zeroing so the panel keeps the outgoing frame instead of
  flashing black. Once the renderer is ready, the shared video layer presents
  the saved frame through the renderer as a complete, vsynced swap instead of
  copying it into a scanning front buffer, so there is no tear. The frame
  remains visible while the renderer, GL context and app state initialise,
  until the app presents its first real frame.
- When the launched app presents its first real frame, the shared video layer
  plays the forward half of the same spring pan: the current screen with its
  `BOOTING...` toast slides out to the left while the app's first frame enters
  from the right. SDL apps compose their first frame from the normal layers;
  Minarch renders its first GL output into an offscreen framebuffer so the
  reveal transition owns the first visible frame instead of flashing the game
  frame (or a black clear) first. The same `Menu transitions` duration applies;
  with transitions off no toast or reveal is used.
- Tools remember where they were launched from and return there instead of
  falling back to the systems list: a tool launched from the Tools list
  restores that list and its selected pak, whether Tools was entered from
  Home or from Quick Menu. If Tools came from Quick Menu, that origin and
  the list underneath are preserved across the tool launch, so Back from
  Tools still returns to Quick Menu. Tools launched directly from Quick Menu
  actions restore Quick Menu with its row/column and the list underneath.
  Back from a directory opened from Quick Menu (including Tools) returns to
  Quick Menu; Back from Tools opened from Home returns Home.
- Game-switcher art keeps its short slide/fade transition.
- No blur passes, no per-frame scaled surfaces; only opaque rects, rounded
  scanline fills, hard shadows and cached icons.

## Fast visual iteration

`scripts/lima-ui.sh root|gba|quick|switcher` builds the desktop UI inside the
ARM64 Lima VM, runs it under Xvfb and writes `/tmp/neo-ui-<state>.png` in the
VM. Pull it with `limactl shell cartridge -- cat ...` or use the helper output.

This loop is intentionally separate from the device build; a desktop rebuild is
about a second once the VM is warm.

## Desktop simulator / demo recording

The desktop target renders the same 1024x768 Brick layout at scale 3 and is
configured as a Brick simulator for screenshots and demo capture:

- The fixture lives at `/var/tmp/nextui/sdcard` inside the Lima VM (symlink to
  the ignored `.ui-sd` directory on the host). It contains the Brick's `Roms`
  (including `.media` art), `Saves`, `Bios`, `Cheats`, `Collections`,
  `Overlays`, `Shaders`, `.media` backgrounds and `.userdata/shared` data
  pulled over ADB. Device ScreenScraper credentials are intentionally not
  copied over the local fixture.
- Desktop platform capability stubs expose the same gates as the Brick:
  Wi-Fi state follows config, Bluetooth is supported with config-backed
  enabled/connected state and diagnostics, and deep sleep is supported so the
  Sleep action appears. Desktop builds set `DEVICE=brick`, and its 4-slot
  Quick Switcher shrinks cards just enough to fit all four top tiles on the
  1024px canvas. The fixture config enables Recents, Collections and Tools,
  plus the `Favorites` and `RPGs` demo collections, so the full Quick Menu
  (Recents, Collections, Games, Tools and all seven actions) is visible.
- `.ui-sd/Tools/desktop` contains the desktop-built tool paks (Battery, Block,
  Clock, Files, Game Tracker, Input, LedControl, Pak Store, Scraper, Settings)
  with their binaries and launch scripts. Desktop emulator paks mirror the
  Brick's installed emulator names so system lists and Recents stay complete;
  emulators without desktop cores use placeholder launchers.
- `.ui-sd/.system/desktop/paks/MinUI.pak/launch.sh` runs the device-style
  launcher loop, re-launching NextUI after tools/emulators return so tool
  navigation can be recorded in the simulator. `scripts/ui-shot-vm.sh` exports
  `DEVICE=brick`; its `gba` state accounts for the populated root list.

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

## Battery

`Battery.pak` is the Neo redesign of the battery monitor. It keeps the original
functionality (history graph, zoom, page scrolling, current level, time since
charge, remaining charge estimate and longest session) and lays it out as a
dashboard:

- Header with the shared `TOOL` kicker, `BATTERY` title card, hardware pill and a
  charge-state `NEO_tag` (`CHARGING` in green or `ON BATTERY` in lilac).
- Four `NEO_stat_card` tiles: Current (with a `NEO_progress` level bar colored
  by threshold/charging state), Since Charge / Charging For, Remaining
  (estimate while charging, shown only with enough charging history), and
  Longest.
- A full-width usage card with the range title, `4H` / `8H` / `16H` zoom tags,
  a Discharge (blue) / Charge (green) legend, y-axis percentages, relative
  x-axis labels, and the logged curve with tinted area fill. The graph is
  read from `batmon`'s `battery_logs.sqlite` and refreshes while open.
- `L/R` pages back through older history, `L1/R1` moves the zoom tag left
  toward 4H / right toward 16H, and `B` exits. Empty history shows an
  in-chart message instead of a blank plot. Brightness/volume hints use
  `NEO_blitHardwareHints` while a hardware setting is being adjusted.

## Game Tracker

`Game Tracker.pak` is the Neo playtime dashboard built in
`workspace/all/gametime` and launched as `gametime.elf`. It keeps the original
play activity data (per-game total time, average session length, play count,
ordered by total time) and the original `UP`/`DOWN`/`B` navigation, without
the old scroll hint chip.

- Header with the shared `TOOL` kicker and `GAME TRACKER` title card plus
  hardware pill.
- Four `NEO_stat_card` tiles: Playtime (yellow, with `total time` caption),
  Games (lilac), Sessions (cyan) and Avg Play (green, per-session average).
- The ranked list uses `NEO_thumb_row`: the scraper's `support-2D`
  cartridge/disc scans (whichever disc file exists first), falling back to the
  bundled `res/media/<system>.png` blank-media placeholder and then the gamepad
  placeholder. Artwork keeps its transparent background and is center-fit
  without rounded-corner clipping, matching the main UI's 3D media art. Game
  title, per-game total time as the bold right-hand score, and
  `AVG ... · N PLAYS` as the caption complete each row. The selected row is
  the yellow Neo card with the shared 160ms bump; lookahead scrolling keeps a
  row visible above and below the selection when the list continues.
- An empty database shows the four zeroed cards plus a `No play time yet`
  message card.

## Clock

`Clock.pak` is the Neo date/time editor (separate from the quiet `Block` clock
display). It keeps the original field editing and validation: `LEFT/RIGHT`
moves across fields within the current row; `UP/DOWN` moves between the DATE
and TIME rows, keeping the column where possible; `L1/R1` (or `L2/R2`) adjusts
the selected value; `SELECT` toggles 12H/24H and persists
`USERDATA_PATH/show_24hour`; `A` sets the system clock and exits; `B` cancels.

The layout is two tall rows of selectable `NEO_value_card` tiles: three DATE
cards (lilac tags) and three or four TIME cards (cyan tags, orange AM/PM),
with the selected field using the yellow selector card and a paper label
sticker. The header hardware pill omits the clock and the gap carries a
`12H` / `24H` mode tag. Values use the larger `NEO_ClockFace` display font
from the shared library.

## Input

`Input.pak` is the Neo controller diagnostic screen (`minput.elf`). The header
has the shared `TOOL` kicker, `INPUT` title, hardware pill and a green `LIVE`
tag in the gap. The layout adapts to the detected hardware:

- Two shoulder cards on top (lilac `L SHOULDER`, cyan `R SHOULDER`) show L1
  with optional L2/L4 and R1 with optional R2/R4. Each button is a
  `NEO_keycap`: recessed `NEO_BG` tile with ink outline when idle, accent card
  with hard shadow and accent-ink label while pressed.
- The middle row has `D-PAD` (yellow), `FACE` (orange) and `SYSTEM` (green)
  cards. The D-pad and face buttons form 3x3 diamonds around a muted pivot
  disc; face buttons use the shared button-hint accents (A green, B red,
  X blue, Y yellow). The SYSTEM card lays out `VOL-`/`VOL+`, `MENU`/`POWER`
  and `SELECT`/`START` keycaps in up to three rows, omitting unavailable
  hardware groups.
- When L3/R3 are present, a bottom row adds `L STICK` (lilac) and `R STICK`
  (cyan) cards. Each has a circular muted well with an accent knob that tracks
  the live joystick axes, turns yellow while the stick is clicked, and shows
  live `X`/`Y` values.
- `SELECT + START` exits; standard `NEO_blitButtonGroup` footer hints and
  hardware brightness/volume hints are used. The screen redraws on any button
  or axis change.

## Led Control

`LedControl.pak` is the Neo RGB lighting editor (`ledcontrol.elf`). The
header uses the shared `TOOL` / `LED CONTROL` chrome and hardware pill
(omitting the clock, matching the other tools).

- A full-width paper light card shows the selected light as an orange
  `LIGHT 1/4` tag, the light name, a `#RRGGBB` readout and a shared
  `NEO_swatch` colour chip. `L1/R1` switches lights and plays a horizontal
  bounce on the card.
- Five shared rows (`NEO_list_row` / `NEO_list_row_color`) edit Effect, Color,
  Speed, Brightness and Info brightness. `UP/DOWN` moves the yellow selection
  with the shared vertical 160ms bounce; `LEFT/RIGHT` changes the value with
  the shared horizontal bounce. Color rows show the live hex value and swatch;
  Speed shows `ms`, and brightness values show percentages.
- A paper hint card above the standard `NEO_blitButtonGroup` footer hints
  describes the selected setting. `L/R` selects a light and `B` exits.
- Devices without addressable RGB lights get a centered paper card with three
  unlit LED discs and a short explanation instead of the editor.

## Scraper

`Scraper.pak` uses the shared Neo chrome and components throughout. The main
screen shows Wi-Fi and credential status as `NEO_tag`s above the system list.

While scraping, the screen becomes a game list at main-menu text size
(`font.neo` rows, `NEO_ROW_H`): the active game is the yellow selected card,
finished games above it are plain ink, upcoming games below are dimmed with
`NEO_color_mix`, and the list scrolls to keep the active game centered except
near the start or end. Under the list, a paper progress card holds two
`NEO_progress` bars: the current game's progress/percentage and the overall
`x of y done` count. The finished screen uses four `NEO_stat_card` tiles
(Matched, Not Found, Skipped, Errors) and a summary card with the target name
and overall bar.

`scraper.elf --events` emits the plan and progress lines consumed by the UI:
`@@plan`, `@@item`, `@@progress` (including streamed download bytes through
`SC_download`), `@@done`, `@@summary` and `@@error`. The HTML/human CLI output
is unchanged.

Press **X** on the main screen for **Clear cache**, which opens a confirmation
card and then removes every `.media` folder under `Roms` (metadata and support
artwork) without touching ROMs or credentials. The finished screen uses only
**A OK**, which returns to the main screen instead of closing the app.

## Files

`Files.pak` is the Neo two-pane file manager built in `workspace/all/files`
and launched as `files.elf`; it replaces the old NextCommander pak, which is
no longer cloned or packaged.

- Two panes each use 2/3 of the screen width. The focused pane is fully in
  view with the other pane peeking in by one third; the remaining third of
  the strip is off-screen. `L1/R1` (or `LEFT/RIGHT`) switch panes with the
  main-UI spring pan, `L2/R2` switch panes and also copy the source pane's
  current directory/selection into the destination pane. `L2` targets the
  left pane and `R2` targets the right pane.
- The home-style rows use the shared `NEO_list_row`: the active row is the
  yellow selected card with bold accent-ink text, the inactive pane keeps a
  flat paper cursor card, and selection changes use the 160ms `NEO_shake`
  bump. Directory names and sizes are right-aligned in `font.label`. Each
  pane has a paper path bar with a lilac `LEFT` or cyan `RIGHT` tag.
- `A` enters folders or opens image files in the Neo image viewer, `B` goes
  up to the parent (highlighting the folder just left), `X` opens the item
  menu, and the TrimUI/MENU button opens the system menu (`NEW FOLDER`,
  `FULL CONTROLS`, `CLOSE FILES`, with `NEW FOLDER` selected first). At
  filesystem root `/`, `B` stays put.
- Browse hints show `MENU MORE` left of `X ACTIONS` on the left and `B UP` /
  `A OPEN` on the right; the `L/R` pane switch hint is only described in the
  `FULL CONTROLS` page. That page lists `L1/R1` pane switching, `L2/R2`
  switch + folder sync, `X` actions, the `MENU` Files menu, `A/B` open/up
  and `D-PAD` navigation in paper cards, with `B BACK` returning to Files.
- The image viewer shows the selected image fit to a paper card under a
  header with the shared `TOOL` kicker and the image filename as title.
  `L1/R1` (or `LEFT/RIGHT`) steps through the
  other images in the same folder, updating the pane selection, and `B`
  closes the viewer.
- The `X` item menu is an overlay card with the shared pop spring
  (`NEO_pop_blit`), showing the item's full name wrapped onto as many lines as
  needed (`NEO_wrap_text`), a `FILE` or `FOLDER` tag, and yellow card options:
  `COPY TO OTHER PANE`, `MOVE TO OTHER PANE`, `RENAME`, `DELETE`. Delete asks
  for confirmation first.
- Copy, move, delete and rename use native recursive POSIX file operations,
  refuse to copy/move a folder inside itself, refuse collisions instead of
  overwriting, and refresh both panes afterwards. Rename and New Folder open
  the Neo on-screen keyboard (lowercase/uppercase/symbol layouts, `SHIFT`,
  `SYM`, `SPACE`, `DEL`, `OK`; `A` type, `B` delete, `X` save, `Y` cancel,
  `SELECT` cycles layouts).

## Pak Store

`Pak Store.pak` is the built-in Neo community store, built in
`workspace/all/pakstore` and launched as `pakstore.elf`; it replaces the
vendored upstream `Pak Store.pakz` download. It keeps the original storefront
feed, `installed_paks` SQLite schema, `config.json` fields, `.pakz`/normal zip
destination rules, `update_ignore` patterns, discovery of existing installs,
the startup `L1+R1+START` experimental-pak chord and self-update restart flow.
Successful storefront fetches are cached under `.userdata/<platform>/nextui-pak-store/`
so the last storefront remains browsable for offline viewing if a later fetch
fails. Storefront downloads run as cancellable `curl` subprocesses that are
reaped on cancel and quit, so leaving the loading screen returns promptly.

- The main screen shows three shared `NEO_stat_card` tiles (Available,
  Installed, Updates) above `NEO_list_row` menu items for Available Updates,
  Browse and Manage Installed. Selection uses the shared 160ms `NEO_shake`
  bump; `X` opens Settings, `B` exits and `A` opens.
- Browse lists storefront categories with counts in the shared row style;
  Pak lists show version, `INSTALLED` or `UPDATE` metadata. Update lists add an
  `Update All` row when more than one update is available, and Manage Installed
  uses the uninstallable SQLite records matched back to the storefront.
- The detail screen uses the Neo header, status tags (`UPDATE AVAILABLE`,
  `INSTALLED`, `NOT INSTALLED`, `TOOL`/`EMU`, `EXPERIMENTAL`, `LARGE`), the
  version on the right and a paper card with a scrollable text panel built
  from `NEO_wrap_text_block` (`ABOUT`, `WHAT'S NEW IN`, `CHANGELOG`,
  `REPOSITORY`). Screenshots are fetched in the background with `curl`, shown
  in a letterboxed stage and cycled with `L/R` or `LEFT/RIGHT`; `UP/DOWN`
  scrolls and `L2/R2` pages.
- `A` installs, updates or asks for confirmation before uninstalling. The
  progress screen is shared by single installs/updates/removals and Update All:
  the pak list keeps completed items in plain ink, the active item as the
  yellow selected card and pending items dimmed, while the bottom paper card
  shows the current stage and live byte count above side-by-side Current Pak
  and Overall `NEO_progress` bars. Result cards report
  installed/updated/removed/failed outcomes, and Update All reports partial or
  cancelled batches. Uninstall, Experimental Paks and Update All confirmations
  use the shared `NEO_pop_blit` overlay, dim the full screen and replace the
  footer hints while open.
- Settings exposes Platform Filter, Experimental Paks (with warning
  confirmation, session-only), Discover Existing Installs and Info. Info and
  the detail card share the same wrapped-panel pattern.

## UpdaterNB

`UpdaterNB` is not a separate UI. The pak runs the Settings binary with
`--updaternb`, which opens `OTA::Menu` from `workspace/all/settings/otamenu.cpp`
directly. It uses the same `MenuList`, Neo header, rows, shadows and button
pills as Settings and the home screen, so changes to the shared menu style show
up in the updater automatically. The original firmware `Updater` pak stays
installed for switching back to upstream NextUI.

## UI feedback audio

`workspace/all/common/feedback_audio.h` / `feedback_audio.c` provide the shared
`FeedbackAudioEngine`. Callers name a feedback sound and an amount of variation;
the engine synthesizes it at runtime, schedules it against a wall-clock audio
timeline to keep repeat spacing steady despite SDL/ALSA callback bursts, mixes
through its own SDL audio device, and handles suspend/resume around system
sleep. When an app already owns an SDL audio callback (minarch's game audio),
`FeedbackAudioEngine_useExternalOutput` / `FeedbackAudioEngine_mix` layer the
feedback into that stream instead of opening a second device.

Voices are original TapLive patches synthesized at runtime:

- `FEEDBACK_SOUND_LOW_CLICK`: A1 "Space, low" with 20% variation. Used by
  Up/Down, X, Y and the triggers.
- `FEEDBACK_SOUND_HIGH_CLICK`: A3 "Space, high" with 20% variation. Used by
  Left/Right, Start/Select, and volume/brightness changes.
- `FEEDBACK_SOUND_POSITIVE`: B1 → 100 ms → B2 with 10% variation. Used for
  forward/select (A).
- `FEEDBACK_SOUND_NEGATIVE`: C2 → 100 ms → C1 with 10% variation. Used for
  back (B).
- `FEEDBACK_SOUND_MENU_CHIRP`: D2 → 50 ms → D3 → 100 ms → D1 (no variation),
  used for the Menu button.
- `FEEDBACK_SOUND_BOOT_CHIRP`: A1 → 70 ms → B1 → 100 ms → A2 → 70 ms → C2 →
  100 ms → A3 (no variation). Played once after boot when NextUI's home UI is
  ready; a `/tmp` marker keeps it from replaying when NextUI relaunches after
  an app exits.
- `FEEDBACK_SOUND_POWER_DOWN_CHIRP`: A1 → 70 ms → B1 → 100 ms → A2 → 70 ms →
  C2 → 100 ms → D3 (no variation). Played by `PWR_powerOff` for power off and
  reboot.
- `FEEDBACK_SOUND_SLEEP_CHIRP`: C1 → 60 ms → C3 → 60 ms → C1 (no variation).
  Played by `PWR_sleep` and allowed to finish before audio is paused/muted and
  output is suspended.
- `FEEDBACK_SOUND_WAKE_CHIRP`: C1 → 60 ms → C3 → 60 ms → C3 (no variation).
  Played after wake once audio and volume are restored.

All chirps (menu, boot, power down, sleep, wake) are fixed sequences with 0%
variation. Their times are start-to-start spacing, matching the sequencer's
gap model.

`Settings → System → UI feedback sounds` (default On, persisted as
`uiFeedbackSounds` in `minuisettings.txt`) is the single master switch. The
engine checks `CFG_getUIFeedbackSounds()` at its root: when off, `play` and
`playAndWait` return before synthesis or device work, private audio init is
skipped, and both the private callback and external mixer output silence while
discarding pending samples. Boot, power, sleep, wake and button feedback all go
through the same gate, so no caller can bypass the setting.

`PAD_applyUIFeedback` runs at the end of `PAD_poll`. Volume/brightness changes
always play the high click. The Menu button chirp also plays while gameplay UI
button feedback is disabled. When UI feedback is enabled (default for UI apps
and minarch's pause/options menus), Up/Down play the low click, Left/Right and
Start/Select play the high click, A/B play positive/negative, and X/Y/triggers
play the low click. Directional feedback uses `just_repeated` (which includes
the initial press), so held list scrolling clicks on every repeat without any
per-screen helper calls; `NEO_list_move_selection` is purely selection logic.
Minarch disables button feedback during core gameplay and re-enables it in
menus.

## Debug tools

Experimental PAKs live in `experiments/` in the repo: `taplive/` (TapLive),
`hapticlab/` (Haptic Lab) and `sequencerlab/` (Sound Sequencer). On the SD card
they belong under `Tools/<platform>/.debug/<Name>.pak/`. Because the directory
starts with `.`, NextUI's normal Tools listing skips it. Enabling
`Settings → Appearance → Show debug tools` (`showDebugTools`, default Off,
persisted in `minuisettings.txt`) flattens the paks from `.debug` into the
Tools list. The setting does not require a key combo; disabling it hides them
again. Files still shows dot-folders directly.
