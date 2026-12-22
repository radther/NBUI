#ifndef __NEO_H__
#define __NEO_H__

#include <stddef.h>
#include <time.h>

#include "sdl.h"
#include "defines.h"

// Neo-brutalist palette. Colours are 0xRRGGBBAA so they can be used both
// directly with SDL and by the RGB565 device surface mapper.
enum {
	NEO_BG,
	NEO_PAPER,
	NEO_INK,
	NEO_INK_SOFT,
	NEO_YELLOW,
	NEO_ORANGE,
	NEO_RED,
	NEO_BLUE,
	NEO_GREEN,
	NEO_LILAC,
	NEO_CYAN,
	NEO_MUTED,
	NEO_WHITE,
	NEO_BLACK,
	NEO_ACCENT_INK,
	NEO_COUNT
};

// Roles used by the shared chrome. Keep these in one place so every screen
// speaks the same visual language.
#define NEO_ROLE_HEADER      NEO_YELLOW
#define NEO_ROLE_HEADER_ALT  NEO_LILAC
#define NEO_ROLE_SELECT      NEO_YELLOW
#define NEO_ROLE_ACTION      NEO_RED
#define NEO_ROLE_CONFIRM     NEO_GREEN
#define NEO_ROLE_INFO        NEO_BLUE
#define NEO_ROLE_SURFACE     NEO_PAPER
#define NEO_ROLE_TEXT        NEO_INK
#define NEO_ROLE_SUBTEXT     NEO_INK_SOFT

// Shared geometry. 12px cards, 6px chips at 1x.
#define NEO_RADIUS    SCALE1(4)
#define NEO_RADIUS_SM SCALE1(2)
#define NEO_HEADER_H  SCALE1(30)
#define NEO_HW_H      SCALE1(24)
#define NEO_ROW_H     SCALE1(26)
#define NEO_HINT_H    SCALE1(24)
#define NEO_LIST_TOP  (SCALE1(PADDING) + NEO_HEADER_H + SCALE1(6))

uint32_t NEO_color(int role);
SDL_Color NEO_sdl_color(int role);
uint32_t NEO_color_mix(uint32_t a, uint32_t b, float t);

// Shared card/tag geometry so callers don't repeat the Neo border/shadow
// measurements.
int NEO_border_width(void);
int NEO_shadow_offset(void);

// Opaque primitive. Safe on RGB565 and ARGB8888 surfaces.
void NEO_fill(SDL_Surface* dst, SDL_Rect r, uint32_t rgba);
void NEO_fill_alpha(SDL_Surface* dst, SDL_Rect r, uint32_t rgba);
void NEO_outline(SDL_Surface* dst, SDL_Rect r, int thickness, uint32_t rgba);
void NEO_shadow(SDL_Surface* dst, SDL_Rect r, int dx, int dy, uint32_t rgba);
void NEO_round_fill(SDL_Surface* dst, SDL_Rect r, int radius, uint32_t rgba);
void NEO_round_shadow(SDL_Surface* dst, SDL_Rect r, int radius, int dx, int dy, uint32_t rgba);
void NEO_round_card(SDL_Surface* dst, SDL_Rect r, uint32_t fill, int border, int shadow, int radius);
void NEO_round_card_flat(SDL_Surface* dst, SDL_Rect r, uint32_t fill, int border, int radius);
void NEO_card(SDL_Surface* dst, SDL_Rect r, uint32_t fill, int border, int shadow);
void NEO_card_flat(SDL_Surface* dst, SDL_Rect r, uint32_t fill, int border);

// Text helpers. TTF_RenderUTF8_Blended is used so glyphs stay crisp on the
// paper backgrounds. align: -1 left, 0 centre, 1 right.
int NEO_text_width(TTF_Font* font, const char* text);
void NEO_text(SDL_Surface* dst, TTF_Font* font, const char* text,
	int x, int y, int w, uint32_t rgba, int align);
void NEO_text_alpha(SDL_Surface* dst, TTF_Font* font, const char* text,
	int x, int y, int w, uint32_t rgba, int align, int alpha);
void NEO_text_shadow(SDL_Surface* dst, TTF_Font* font, const char* text,
	int x, int y, int w, uint32_t rgba, int align, int shadow);
void NEO_badge(SDL_Surface* dst, TTF_Font* font, SDL_Rect r,
	const char* label, uint32_t fill, uint32_t text, int border, int shadow);
// Pressable keycap tile: recessed BG fill when idle, accent card with hard
// shadow when pressed. Used by the Input tester and interactive control maps.
void NEO_keycap(SDL_Surface* dst, SDL_Rect r, const char* label,
	int pressed, uint32_t accent, TTF_Font* text_font);
// Small outlined colour swatch used by list rows and colour previews.
void NEO_swatch(SDL_Surface* dst, SDL_Rect r, uint32_t rgba);

// Safe UTF-8 text fitting and wrapping. NEO_fit_text appends "..." when the
// text is wider than max_w. NEO_wrap_text never drops characters: it inserts
// newlines and returns the line count. NEO_text_wrapped draws the wrapped
// block and returns its pixel height.
int NEO_fit_text(TTF_Font* font, const char* in, char* out, size_t out_size, int max_w);
int NEO_wrap_text(TTF_Font* font, const char* in, char* out, size_t out_size, int max_w);
int NEO_wrap_text_block(TTF_Font* font, const char* in, char* out, size_t out_size, int max_w);
int NEO_wrapped_text_height(TTF_Font* font, const char* wrapped, int line_gap);
int NEO_text_wrapped(SDL_Surface* dst, TTF_Font* font, const char* wrapped,
	int x, int y, int w, uint32_t rgba, int align, int line_gap);

// Home-screen style selectable list row. Normal rows are plain ink text;
// selected rows use the yellow Neo card, hard shadow and bold accent ink.
// Inactive selected rows keep a flat paper card so both panes can show a cursor.
enum {
	NEO_ROW_NORMAL,
	NEO_ROW_SELECTED,
	NEO_ROW_INACTIVE,
};
void NEO_list_row(SDL_Surface* dst, SDL_Rect row, const char* text,
	const char* meta, int state);

// List row with trailing system icons (up to two). Icons are tinted to the row
// text colour; the first icon sits at the right edge and the second to its left.
// Pass -1 to omit an icon.
void NEO_list_row_icons(SDL_Surface* dst, SDL_Rect row, const char* text,
	int state, int icon_right, int icon_left);

// List row with a right-aligned colour swatch after the meta text.
void NEO_list_row_color(SDL_Surface* dst, SDL_Rect row, const char* text,
	const char* meta, uint32_t swatch, int state);
// Thumbnail list row: leading square box art/placeholder, title, optional
// right-aligned score/time meta, and a smaller caption below the title.
void NEO_thumb_row(SDL_Surface* dst, SDL_Rect row, SDL_Surface* thumb,
	const char* title, const char* meta, const char* caption, int state);

// Progress bar: rounded track with a Neo border/shadow and an inset fill.
// percent is clamped to 0..100; fill is a palette/RGBA colour.
void NEO_progress(SDL_Surface* dst, SDL_Rect r, int percent, uint32_t fill);

// Compact flat accent tag: 6px radius, shared border, accent-ink label.
// Returns the drawn width so callers can stack or align tags.
int NEO_tag_width(TTF_Font* font, const char* label);
int NEO_tag(SDL_Surface* dst, TTF_Font* font, const char* label,
	int x, int y, int h, uint32_t fill);
// Same tag with an explicit label colour (e.g. neutral/unselected tags).
int NEO_tag_colored(SDL_Surface* dst, TTF_Font* font, const char* label,
	int x, int y, int h, uint32_t fill, uint32_t text);

// Paper stat card with an accent tag, a large value and either a caption or
// a progress bar (progress -1 = caption, 0..100 = bar).
typedef struct {
	const char* label;
	const char* value;
	const char* caption;
	uint32_t accent;
	int progress;
	uint32_t progress_fill;
} NEO_StatCard;
void NEO_stat_card(SDL_Surface* dst, SDL_Rect r, const NEO_StatCard* card);

// Selectable editor field tile: paper card with an accent label tag and a big
// centered value. selected uses the yellow selector card and accent ink; the
// label tag switches to a paper sticker so it stays readable on yellow.
void NEO_value_card(SDL_Surface* dst, SDL_Rect r, const char* label, const char* value,
	int selected, uint32_t accent, TTF_Font* value_font);

// Large clock face using the system display font. The face fits itself to the
// supplied box and owns its custom-sized font until NEO_clock_face_quit.
typedef struct {
	TTF_Font* font;
	int owned;
} NEO_ClockFace;

void NEO_clock_format(char* out, size_t size, const struct tm* tm, int use24);
void NEO_clock_face_init(NEO_ClockFace* face, int preferred_px, int max_w, int max_h);
void NEO_clock_face_quit(NEO_ClockFace* face);
void NEO_clock_face_draw(SDL_Surface* dst, const NEO_ClockFace* face,
	const char* text, SDL_Rect area, uint32_t rgba);

// Optional cached background overlay. Currently disabled and returns NULL;
// callers already skip the blit when there is no background.
SDL_Surface* NEO_make_background(int w, int h);
void NEO_blit_background(SDL_Surface* dst, SDL_Surface* background);

// Animation helpers.
float NEO_ease_out_back(float t);
float NEO_ease_out_cubic(float t);
float NEO_ease_in_out(float t);
int NEO_lerp(int a, int b, float t);

// Lookahead list scroll window: keep one item visible above and below the
// selection whenever the list continues past the viewport edge.
int NEO_list_scroll_start(int selected, int start, int count, int rows);
// Shared list selection step: clamp, then move by delta. Wraps at the ends
// when wrap is true; returns non-zero if the selection changed.
int NEO_list_move_selection(int* selected, int count, int delta, int wrap);

// Spring easing shared with the main UI's pan transition (c1 = 1.2), plus
// the 160ms selection bump used by the home and Settings lists.
float NEO_spring_ease(float t);
typedef struct {
	Uint32 start;
	int dir;
	int active;
	int axis; // 0=horizontal, 1=vertical
} NEO_Shake;
// Start a vertical shake (kept for existing vertical lists).
void NEO_shake_start(NEO_Shake* shake, int dir, int enabled);
// Start a shake along the given axis: 0=horizontal, 1=vertical.
void NEO_shake_start_axis(NEO_Shake* shake, int dir, int axis, int enabled);
int NEO_shake_offset(NEO_Shake* shake);
// Read the offset split along the active axis.
void NEO_shake_offset_xy(NEO_Shake* shake, int* dx, int* dy);
int NEO_shake_active(const NEO_Shake* shake);

// Shared stateful list view. It owns the cursor, lookahead scroll window,
// direction-aware 160ms shake, and standard row rendering. Screens supply row
// content and optional special navigation actions; they never reimplement
// selection, scrolling or shake behavior.
enum {
	NEO_LIST_WRAP_NONE = 0,    // stop at ends
	NEO_LIST_WRAP_ALWAYS = 1,  // wrap on every step/repeat
	NEO_LIST_WRAP_INITIAL = 2, // wrap on the initial press, stop on repeats
};

enum {
	NEO_LIST_FLAG_SUPPRESS_HORIZONTAL = 1 << 0,
	NEO_LIST_FLAG_SUPPRESS_SHOULDER = 1 << 1,
};

typedef struct {
	int count;
	int selected;
	int start;
	int end; // exclusive first index after the visible window
	int rows; // visible rows
	int row_h;
	int wrap;
	int flags;
	NEO_Shake shake;
} NEO_List;

// Called for Left/Right (dir = -1/+1) or L1/R1 (same conventions) to apply
// screen-specific row actions or jumps. Use NEO_List_move() for selection
// jumps. Return non-zero when the action changed row content.
typedef int (*NEO_ListActionFn)(NEO_List* list, int dir, void* userdata);

typedef struct {
	NEO_ListActionFn on_horizontal;
	NEO_ListActionFn on_shoulder;
	void* userdata;
} NEO_ListHooks;

// Draw one visible row. row already includes the shake offset for the selected
// row; selected is non-zero for the cursor row.
typedef void (*NEO_ListDrawRowFn)(SDL_Surface* dst, SDL_Rect row, int index,
	int selected, void* userdata);

// Standard declarative row description used by NEO_List_draw_data().
enum {
	NEO_LIST_ROW_TEXT = 0,
	NEO_LIST_ROW_ICONS,
	NEO_LIST_ROW_COLOR,
	NEO_LIST_ROW_THUMB,
};
typedef struct {
	int kind;
	const char* title;
	const char* meta;
	const char* caption;
	SDL_Surface* thumb;
	uint32_t swatch;
	int icon_right;
	int icon_left;
} NEO_ListRow;
typedef void (*NEO_ListRowAtFn)(NEO_List* list, int index, NEO_ListRow* row,
	void* userdata);

void NEO_List_init(NEO_List* list, int wrap);
// Update row count / visible rows (and optional row height; 0 keeps NEO_ROW_H).
void NEO_List_set_bounds(NEO_List* list, int count, int rows);
void NEO_List_set_row_height(NEO_List* list, int row_h);
void NEO_List_set_selected(NEO_List* list, int selected);
void NEO_List_reset(NEO_List* list);
void NEO_List_sync(NEO_List* list);
// Move the cursor by delta. wrap controls end behavior; axis is 0 horizontal /
// 1 vertical. Starts the shake when the cursor actually moves.
int NEO_List_move(NEO_List* list, int delta, int wrap, int axis);
void NEO_List_shake(NEO_List* list, int dir, int axis);
// Poll Up/Down (selection + vertical shake), Left/Right (horizontal callback +
// horizontal shake), and L1/R1 (shoulder callback + horizontal shake).
// Returns non-zero when the screen needs a redraw.
int NEO_List_poll(NEO_List* list, const NEO_ListHooks* hooks);
int NEO_List_animating(const NEO_List* list);
void NEO_List_offset(NEO_List* list, int* dx, int* dy);
// Render visible rows with a custom row callback or declarative row data.
void NEO_List_draw(SDL_Surface* dst, NEO_List* list, SDL_Rect area,
	NEO_ListDrawRowFn draw_row, void* userdata);
void NEO_List_draw_data(SDL_Surface* dst, NEO_List* list, SDL_Rect area,
	NEO_ListRowAtFn row_at, void* userdata);

// Shared modal/overlay pop timeline (220ms) and scrim fade.
#define NEO_POP_MS 220
float NEO_pop_progress(Uint32 start, int* active, Uint32 now);
float NEO_pop_fade(float progress);
void NEO_scrim(SDL_Surface* dst);
void NEO_pop_scrim(SDL_Surface* dst, float progress);

// Pop an ARGB card surface above dst: scale with overshoot and fade in.
// progress is 0..1; pass 1 for the settled card.
void NEO_pop_blit(SDL_Surface* dst, SDL_Surface* card, SDL_Rect target, float progress);

// Shared bottom status toast (launch/exit), styled like a selected list row.
// Caller owns the returned ARGB surface. NEO_toast_rect gives its final
// lower-third placement in dst; NEO_toast_draw composites base + toast for a
// spring progress 0..1 so the toast slides up from below the screen edge.
SDL_Surface* NEO_toast_create(const char* text, int max_width);
SDL_Rect NEO_toast_rect(SDL_Surface* dst, SDL_Surface* toast);
void NEO_toast_draw(SDL_Surface* dst, SDL_Surface* base, SDL_Surface* toast,
	SDL_Rect target, float progress);

// Bake a cream scrim into a loaded folder/quick-menu background so user art
// still reads but never fights the chrome.
void NEO_tint_background(SDL_Surface* surface, uint32_t scrim, int alpha);

// Shared chrome used by NextUI and the Settings/Tools UI.
// The Ex variant lets clock-like tools omit the status-pill clock so the
// screen doesn't repeat the time.
int NEO_blitHardwareGroupEx(SDL_Surface* dst, int show_setting, int show_clock);
int NEO_blitHardwareGroup(SDL_Surface* dst, int show_setting);
void NEO_blitHardwareHints(SDL_Surface* dst, int show_setting);
int NEO_blitButtonGroup(char** pairs, int primary, SDL_Surface* dst, int align_right);
void NEO_header(SDL_Surface* dst, const char* kicker, const char* title, int max_right);
void NEO_message(SDL_Surface* dst, const char* msg, SDL_Rect area);
void NEO_power_screen(SDL_Surface* dst, const char* msg);

#endif
