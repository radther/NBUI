# GPU-native screen transitions

## Summary

The pause before a screen transition was not caused by loading ROMs or rebuilding
the list. It was caused by the transition code synchronously reading the entire
framebuffer back to the CPU twice, then converting every pixel before the first
animation frame could be shown.

This change keeps both transition frames on the GPU as composed render-target
textures and animates those textures directly. On a TrimUI Brick (1024x768) the
delay before the first moving frame dropped from roughly **170-290 ms** to
**28-63 ms**. The spring, duration, direction and final motion are unchanged.

## Where it lives

- `workspace/all/common/api.h` — `GFX_*` macros and `PLAT_*` declarations.
- `workspace/all/common/generic_video.c` — texture composition, lifecycle and
  the spring animation loop.
- `workspace/all/nextui/nextui.c` — transition call site (begin / render /
  prepare / animate).

The `generic_video.c` implementation is shared by the GL/GLES platforms
(`tg5040`, `tg5050`, `h700`, `desktop`).

## The original path

For every navigation transition:

1. Capture the old screen with `GFX_captureRendererToSurface()`.
2. Render the new screen.
3. Call `GFX_flipHidden()` to compose the new screen and layers.
4. Capture the new screen with `GFX_captureRendererToSurface()`.
5. Call `GFX_animateSpringSurface()`, which uploads both CPU surfaces to new
   textures and pans those textures.

Both captures are expensive because `PLAT_captureRendererToSurface()` does:

- `SDL_RenderReadPixels()` over the full 1024x768 framebuffer.
- A `SDL_FillRect()`.
- A per-pixel alpha-fix loop over 786,432 pixels using `SDL_GetRGBA()` and
  `SDL_MapRGBA()`.

Neither capture is visible work: the display keeps showing the old frame until
the animation starts, so the entire capture time is perceived as a freeze.

### Measured cost on the Brick

`GFX_captureRendererToSurface()` was split into create / read / alpha phases:

| Clock state | Create | GL readback | Alpha loop | Total per capture |
|---|---:|---:|---:|---:|
| Warm / high clock | ~4 ms | ~24 ms | ~42 ms | **~70 ms** |
| After idle / low clock | ~12 ms | ~51 ms | ~100 ms | **~165 ms** |

The first capture is usually the worst because it happens immediately after an
idle period and runs while the CPU/GPU clocks are still ramping up. The second
capture benefits from the clocks already being awake, but still costs ~70-85 ms.

Other parts of the transition were not the problem:

| Step | Cost |
|---|---:|
| Open/close directory | 1-4 ms forward, <0.1 ms back |
| Render the new list | 10-16 ms warm, ~30 ms at low clock |
| Compose the frame (`flipHidden`) | 5-7 ms |

Total time before the first moving frame was **170-290 ms**, while the spring
itself was already fine at roughly 190 ms.

A minor related bug: the old capture ran whenever `animationdirection` was set,
even if menu transitions were disabled, so users with animations off still paid
for one full framebuffer capture per navigation.

## The fix

Use two persistent `SDL_TEXTUREACCESS_TARGET` textures:

- `spring_old_tex` — the outgoing composed frame.
- `spring_new_tex` — the incoming composed frame.

No framebuffer readback, no per-pixel loop, no CPU surface, and no texture
upload of full-screen frames during the transition.

### Three-phase API

`api.h`:

```c
#define GFX_beginSpringTransition   PLAT_beginSpringTransition
#define GFX_prepareSpringTransition PLAT_prepareSpringTransition
#define GFX_animateSpringTransition PLAT_animateSpringTransition

void PLAT_beginSpringTransition(void);
void PLAT_prepareSpringTransition(void);
void PLAT_animateSpringTransition(int dx, int dy, int duration_ms,
                                  int layer, uint32_t bg);
```

- `begin` — compose the current/outgoing frame into `spring_old_tex`. This must
  happen **before** `screen` or any layer is cleared for the next screen.
- `prepare` — upload the freshly rendered `vid.screen` to `vid.stream_layer1`
  and compose the incoming frame into `spring_new_tex`.
- `animate` — play the spring with the two prepared textures.

`dx` / `dy` select the camera direction: `+1` pans right/down, `-1` pans
left/up. Exactly one is normally non-zero. Both frames use the same eased
offset, so they remain exactly one screen apart.

### Call-site pattern

The important ordering is:

```c
bool spring = moving && CFG_getMenuTransitions();

if (spring) {
    GFX_beginSpringTransition();
}

// ... clear/rebuild the UI, render the incoming screen and any overlays
// that should be baked into the incoming frame ...

if (spring) {
    GFX_prepareSpringTransition();

    // Any overlay layer that was composed into the incoming frame must now
    // be cleared. Otherwise it stays above the animation layer and appears
    // fixed at its final screen position while the page moves.
    GFX_clearLayers(LAYER_SCROLLTEXT);
    GFX_clearLayers(LAYER_THUMBNAIL);

    int dx = 0, dy = 0;
    if (direction == SLIDE_LEFT)  dx = 1;
    if (direction == SLIDE_RIGHT) dx = -1;
    if (direction == SLIDE_UP)    dy = -1;
    if (direction == SLIDE_DOWN)  dy = 1;

    int duration = (transitions == TRANSITION_COMFY) ? 240 : 170;
    GFX_animateSpringTransition(dx, dy, duration, LAYER_THUMBNAIL, bg);
}
```

In this repository the call site is in `workspace/all/nextui/nextui.c`:

- `GFX_beginSpringTransition()` before the dirty/render pass clears `screen`.
- `GFX_prepareSpringTransition()` after the incoming screen and overlays are
  rendered, followed by the layer clears and `GFX_animateSpringTransition()`.
  This remains the blocking path for non-live transitions; the live path uses
  the layer-direct functions below.

The old `GFX_flipHidden()` / `GFX_captureRendererToSurface()` pair is **not**
called on this path. `prepare` replaces both for transition purposes.

### Composition

`render_composition_to()` mirrors the existing `PLAT_flipHidden()` layer order:

```c
SDL_SetRenderTarget(renderer, target);
SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
SDL_RenderClear(renderer);
SDL_RenderCopy(renderer, vid.target_layer1, NULL, NULL);
SDL_RenderCopy(renderer, vid.target_layer2, NULL, NULL);
SDL_RenderCopy(renderer, vid.stream_layer1, NULL, NULL);
SDL_RenderCopy(renderer, vid.target_layer3, NULL, NULL);
SDL_RenderCopy(renderer, vid.target_layer4, NULL, NULL);
SDL_RenderCopy(renderer, vid.target_layer5, NULL, NULL);
SDL_SetRenderTarget(renderer, NULL);
```

The outgoing frame uses the existing `stream_layer1` and layers, which represent
the last presented frame. The incoming frame first gets:

```c
resizeVideo(device_width, device_height, FIXED_PITCH);
SDL_UpdateTexture(vid.stream_layer1, NULL,
                  vid.screen->pixels, vid.screen->pitch);
```

and is then composed the same way.

The textures are opaque full-screen frames, so they use
`SDL_BLENDMODE_NONE`. The animation target is cleared and filled with the
transition background every frame.

### Animation loop

The existing spring math and frame pacing are retained:

```c
for (int frame = 0; frame <= total_frames; frame++) {
    float t = (float)frame / (float)total_frames;
    float e = spring_ease(t);

    // target layer
    SDL_SetRenderTarget(renderer, target);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
    SDL_RenderClear(renderer);
    render_color(renderer, bg);
    SDL_RenderFillRect(renderer, NULL);

    int ox = (int)(-dx * e * w);
    int oy = (int)(-dy * e * h);

    SDL_Rect oldDst = {ox, oy, w, h};
    SDL_RenderCopy(renderer, spring_old_tex, NULL, &oldDst);

    SDL_Rect newDst = {ox + dx * w, oy + dy * h, w, h};
    SDL_RenderCopy(renderer, spring_new_tex, NULL, &newDst);

    SDL_SetRenderTarget(renderer, NULL);
    PLAT_GPU_Flip();

    Uint32 elapsed = SDL_GetTicks() - frame_start;
    if (elapsed < frame_delay) SDL_Delay(frame_delay - elapsed);
}
```

At the end the target layer is cleared and `spring_new_ready` is reset.

## Lifecycle and details

- Textures are created once in `PLAT_initVideo()`, after the renderer and
  `vid.screen` exist, so the first transition does not pay allocation cost.
- They are destroyed in `PLAT_quitVideo()` while the GL context is current.
- `ensure_spring_textures()` re-creates them if the screen dimensions change.
- `spring_new_ready` prevents `animate` from running without a prepared incoming
  frame.
- Memory cost: two 1024x768 ARGB textures, about **6 MB of VRAM**.
- All current targets already rely heavily on `SDL_TEXTUREACCESS_TARGET`
  (`target_layer1..5`), so this does not add a new platform requirement.

### Porting notes

- This repository had exactly one caller of `PLAT_animateSpringSurface()`, so
  the old CPU-surface animation function was replaced. If another tree has more
  callers, keep the old function alongside the new API or migrate them.
- If a target cannot create render-target textures, keep the old CPU path as a
  fallback. `begin`/`prepare` can fail without corrupting the frame; `animate`
  simply returns and the caller can present the new screen without motion.
- If the layer order used by `PLAT_flipHidden()` differs in your tree, mirror
  that order in `render_composition_to()`. The transition must compose exactly
  what the normal flip would have shown.
- `begin` must run before any code clears `screen` or the layers, because it
  reads the currently presented composition.
- Clear any overlay layers that were baked into the incoming frame **after**
  `prepare` and **before** `animate`. This is the one non-obvious ordering
  requirement: `prepare` needs those layers to compose the incoming frame, but
  keeping them alive during the pan leaves a duplicate overlay at its final
  screen position.

## Why not a smaller fix?

Removing only the per-pixel alpha loop helps, but is not enough:

| Change | Time before first frame |
|---|---:|
| Original | 170-290 ms |
| Remove alpha loop only | 86-157 ms |
| GPU-native composition | **28-63 ms** |

The remaining two full GL readbacks still dominate. Preloading or caching the
ROM list is not relevant either: directory scanning is 1-4 ms and list rendering
is 10-16 ms. Keeping the CPU at performance clocks reduces the low-clock spike,
but does not remove the readback cost.

## Validation

Recommended checks when porting:

1. Time from `PLAT_beginSpringTransition()` to the first `PLAT_GPU_Flip()` inside
   `PLAT_animateSpringTransition()`. On a Brick it should be roughly 30-60 ms.
2. Confirm the transition path no longer calls `GFX_captureRendererToSurface()`
   or `GFX_flipHidden()`.
3. Check both directions: forward and back must show the old and new screens
   adjacent, with no snap at the start or end.
4. Check any overlays that are part of the incoming frame: they must travel with
   the page, not remain fixed at their final position. Clear baked layers after
   `prepare`.
5. Test with transitions disabled: the path should skip composition entirely.
6. Check logs for “Failed to create spring transition textures”.
7. Confirm the settled screen is pixel-identical to the pre-transition screen
   (apart from deliberate UI state changes).

The animation timing and spring curve were intentionally left unchanged. The
only behavioral difference is that the first frame appears much sooner.

## Live incoming page (interactive transitions)

The spring no longer has to run as a blocking loop. `PLAT_drawSpringTransition`
draws one frame at a caller-supplied progress and presents it; the main loop can
therefore keep polling input while the two prepared frames pan.

Additional API:

```c
void PLAT_prepareSpringTransitionLiveBase(void);
void PLAT_drawSpringTransition(float progress, int dx, int dy,
                               int layer, uint32_t bg);
void PLAT_endSpringTransition(int layer);
void PLAT_springTransitionOffset(float progress, int dx, int dy,
                                 int* out_x, int* out_y);
```

- `prepareLiveBase` — upload the freshly rendered screen and compose the
  incoming base page (background + screen) into `spring_new_tex`.
- `draw` — draw and present one frame of the old/new strip. It does not sleep
  or prepare textures.
- `end` — clear the transition target and mark the incoming composition
  unready.
- `springTransitionOffset` — return the incoming page offset so live overlays
  (pill, floating media) stay registered with the moving page.

`nextui.c` keeps the live transition state (`neo_transition_*`) and clears
`animationdirection` as soon as the pan starts. While the state is active:

1. Input is handled normally for the incoming directory. List-window moves
   ask for one full UI render; selection-only moves update the pill and
   floating-media overlays without repainting the screen.
2. A dirty render uploads the new `screen` surface and composes the incoming
   base page (background + screen) into `spring_new_tex`. Idle frames reuse
   that composition.
3. `GFX_drawSpringTransition()` draws the frozen outgoing page and the new
   base page at the pan offset, copies the live pill layer at the incoming
   offset, and presents the strip directly. A scroll frame therefore pays the
   normal UI render plus one upload and one two-layer composition, instead of
   rebuilding the whole strip from scratch.

Ordering details:

- The animation target layer (currently `LAYER_THUMBNAIL`) contains the last
  presented transition frame. The strip draw overwrites it each frame.
- Draw the selection pill onto `LAYER_SCROLLTEXT` before the strip draw;
  `PLAT_drawSpringTransition()` copies that layer at the incoming page offset
  so it slides with the page instead of staying fixed at its final position.
  The layer persists between frames and is only redrawn when the selection or
  the pill bump/text fade changes, not on every scroll frame.
- The first live frame prepares the incoming composition but does not present;
  the previous frame is already the outgoing page at t=0. The spring clock is
  reset after that preparation so the first visible frame starts cleanly.
- Cartridge/disc PNG decoding runs on a worker thread. Cached art swaps on the
  same frame; uncached art decodes in the background and the previous media
  stays visible only until the result arrives.
- When the pan finishes, queue one normal dirty render so the pill/thumbnail
  layers are present for the following idle frames.
- Live screens are listed in `Neo_transition_live_screen()`: the game list and
  the quick menu. Both draw their content into the base screen, so a selection
  change during the pan can recompose the incoming page without touching the
  frozen outgoing page. These are the only NextUI screens that use
  `animationdirection`; the blocking `PLAT_animateSpringTransition()` helper is
  still used by the minarch pause menu.
- The quick menu keeps its own 160 ms selection shake while the page slides.
  Moving between cards, moving down to the actions row, or opening an item
  immediately updates the incoming page; opening an item or closing the menu
  mid-pan lands the current frame and starts the next pan from it.

### Fully live overlays

The incoming composition intentionally excludes the selection pill and the
floating physical media. They remain live:

- `Neo_transition_draw()` redraws the pill layer while the bump/text-fade is
  active (or after a selection change). `PLAT_drawSpringTransition()` copies
  that layer at the incoming page offset before presenting the strip.
- The floating media stays on the overlay callback, with the incoming page
  offset added in `Neo_cart_overlay_draw()`. `Neo_cart_tick()` runs every
  transition frame, so the float, yaw sway and selection pop keep animating
  while the page slides. When a game has no support scan, the same path loads
  the shipped system placeholder from `RES_PATH/media`.
- `PLAT_springTransitionOffset()` exposes the exact incoming-page offset used
  by the composition so overlays stay registered with the page.

This keeps the full animations live without re-rendering the whole UI every
frame. To avoid a hitch when the cursor moves during the early part of the pan,
the game list now draws every row label into the base screen (the selected row
label sits underneath the opaque pill). Moving the selection inside the visible
window then only updates the pill and media overlays; the expensive screen
repaint/composition is deferred until the window scrolls, another UI state
changes, or the transition settles.
