#include "neo.h"
#include "api.h"
#include "config.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <strings.h>

// Central palettes. Light is warm paper + saturated accents + one hard ink.
// Dark keeps the same brutalist hierarchy with deep accent cards and warm
// off-white ink, so selected rows, headers and badges stay readable.
static const uint32_t neo_light_palette[NEO_COUNT] = {
	[NEO_BG]       = 0xf4eddeff,
	[NEO_PAPER]    = 0xfffbf1ff,
	[NEO_INK]      = 0x13110eff,
	[NEO_INK_SOFT] = 0x5a5247ff,
	[NEO_YELLOW]   = 0xffd138ff,
	[NEO_ORANGE]   = 0xff5c2bff,
	[NEO_RED]      = 0xff3d36ff,
	[NEO_BLUE]     = 0x476bffff,
	[NEO_GREEN]    = 0xa6f061ff,
	[NEO_LILAC]    = 0xff8cb8ff,
	[NEO_CYAN]     = 0x26ccdbff,
	[NEO_MUTED]    = 0xd5cec1ff,
	[NEO_WHITE]    = 0xffffffff,
	[NEO_BLACK]    = 0x000000ff,
	[NEO_ACCENT_INK] = 0x13110eff,
};

static const uint32_t neo_dark_palette[NEO_COUNT] = {
	[NEO_BG]       = 0x161b23ff,
	[NEO_PAPER]    = 0x202430ff,
	[NEO_INK]      = 0xedede9ff,
	[NEO_INK_SOFT] = 0x9da3b0ff,
	[NEO_YELLOW]   = 0xf1cc63ff,
	[NEO_ORANGE]   = 0xf29d52ff,
	[NEO_RED]      = 0xef6e50ff,
	[NEO_BLUE]     = 0x7c9fd6ff,
	[NEO_GREEN]    = 0xa3c47aff,
	[NEO_LILAC]    = 0xc98ba6ff,
	[NEO_CYAN]     = 0x4fb3a7ff,
	[NEO_MUTED]    = 0x34383fff,
	[NEO_WHITE]    = 0xffffffff,
	[NEO_BLACK]    = 0x000000ff,
	[NEO_ACCENT_INK] = 0x13110eff,
};

static uint32_t neo_accent_ink(void) {
	return NEO_color(NEO_ACCENT_INK);
}

static const uint32_t* neo_palette(void) {
	return CFG_getDarkMode() ? neo_dark_palette : neo_light_palette;
}

uint32_t NEO_color(int role) {
	const uint32_t* palette = neo_palette();
	if (role < 0 || role >= NEO_COUNT) return palette[NEO_INK];
	return palette[role];
}

static uint32_t neo_shadow_color(void) {
	return CFG_getDarkMode() ? NEO_color(NEO_BLACK) : NEO_color(NEO_INK);
}

SDL_Color NEO_sdl_color(int role) {
	uint32_t c = NEO_color(role);
	SDL_Color out = {
		.r = (c >> 24) & 0xff,
		.g = (c >> 16) & 0xff,
		.b = (c >> 8) & 0xff,
		.a = c & 0xff,
	};
	return out;
}

uint32_t NEO_color_mix(uint32_t a, uint32_t b, float t) {
	if (t <= 0.0f) return a;
	if (t >= 1.0f) return b;
	float inv = 1.0f - t;
	uint32_t out = 0;
	for (int shift = 0; shift < 32; shift += 8) {
		int ca = (a >> shift) & 0xff;
		int cb = (b >> shift) & 0xff;
		int c = (int)(ca * inv + cb * t + 0.5f);
		if (c < 0) c = 0;
		else if (c > 255) c = 255;
		out |= ((uint32_t)c) << shift;
	}
	return out;
}

void NEO_fill(SDL_Surface* dst, SDL_Rect r, uint32_t rgba) {
	if (!dst || r.w <= 0 || r.h <= 0) return;
	SDL_Color c = NEO_sdl_color(NEO_INK);
	c.r = (rgba >> 24) & 0xff;
	c.g = (rgba >> 16) & 0xff;
	c.b = (rgba >> 8) & 0xff;
	c.a = rgba & 0xff;
	SDL_FillRect(dst, &r, SDL_MapRGBA(dst->format, c.r, c.g, c.b, c.a));
}

void NEO_fill_alpha(SDL_Surface* dst, SDL_Rect r, uint32_t rgba) {
	if (!dst || r.w <= 0 || r.h <= 0) return;
	SDL_Color c = NEO_sdl_color(NEO_INK);
	c.r = (rgba >> 24) & 0xff;
	c.g = (rgba >> 16) & 0xff;
	c.b = (rgba >> 8) & 0xff;
	c.a = rgba & 0xff;
	if (c.a == 255) {
		SDL_FillRect(dst, &r, SDL_MapRGBA(dst->format, c.r, c.g, c.b, 255));
		return;
	}

	SDL_Surface* tmp = SDL_CreateRGBSurfaceWithFormat(0, r.w, r.h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!tmp) return;
	SDL_FillRect(tmp, NULL, SDL_MapRGBA(tmp->format, c.r, c.g, c.b, c.a));
	SDL_SetSurfaceBlendMode(tmp, SDL_BLENDMODE_BLEND);
	SDL_Rect dst_rect = r;
	SDL_BlitSurface(tmp, NULL, dst, &dst_rect);
	SDL_FreeSurface(tmp);
}

void NEO_outline(SDL_Surface* dst, SDL_Rect r, int thickness, uint32_t rgba) {
	if (thickness <= 0) return;
	NEO_fill(dst, (SDL_Rect){r.x, r.y, r.w, thickness}, rgba);
	NEO_fill(dst, (SDL_Rect){r.x, r.y + r.h - thickness, r.w, thickness}, rgba);
	NEO_fill(dst, (SDL_Rect){r.x, r.y + thickness, thickness, r.h - thickness * 2}, rgba);
	NEO_fill(dst, (SDL_Rect){r.x + r.w - thickness, r.y + thickness, thickness, r.h - thickness * 2}, rgba);
}

void NEO_shadow(SDL_Surface* dst, SDL_Rect r, int dx, int dy, uint32_t rgba) {
	NEO_fill(dst, (SDL_Rect){r.x + dx, r.y + dy, r.w, r.h}, rgba);
}

static int neo_corner_inset(int row, int radius) {
	if (row >= radius) return 0;
	float dy = (float)(radius - row) - 0.5f;
	float dx = sqrtf((float)(radius * radius) - dy * dy);
	int inset = radius - (int)(dx + 0.5f);
	return inset < 0 ? 0 : inset;
}

void NEO_round_fill(SDL_Surface* dst, SDL_Rect r, int radius, uint32_t rgba) {
	if (!dst || r.w <= 0 || r.h <= 0) return;
	int max_radius = MIN(r.w, r.h) / 2;
	if (radius > max_radius) radius = max_radius;
	if (radius <= 0) {
		NEO_fill(dst, r, rgba);
		return;
	}

	NEO_fill(dst, (SDL_Rect){r.x, r.y + radius, r.w, r.h - radius * 2}, rgba);
	for (int i = 0; i < radius; i++) {
		int inset = neo_corner_inset(i, radius);
		NEO_fill(dst, (SDL_Rect){r.x + inset, r.y + i, r.w - inset * 2, 1}, rgba);
		NEO_fill(dst, (SDL_Rect){r.x + inset, r.y + r.h - 1 - i, r.w - inset * 2, 1}, rgba);
	}
}

void NEO_round_shadow(SDL_Surface* dst, SDL_Rect r, int radius, int dx, int dy, uint32_t rgba) {
	NEO_round_fill(dst, (SDL_Rect){r.x + dx, r.y + dy, r.w, r.h}, radius, rgba);
}

void NEO_round_card_flat(SDL_Surface* dst, SDL_Rect r, uint32_t fill, int border, int radius) {
	if (border <= 0) {
		NEO_round_fill(dst, r, radius, fill);
		return;
	}
	NEO_round_fill(dst, r, radius, NEO_color(NEO_INK));
	SDL_Rect inner = {r.x + border, r.y + border, r.w - border * 2, r.h - border * 2};
	int inner_radius = radius - border;
	if (inner_radius < 0) inner_radius = 0;
	NEO_round_fill(dst, inner, inner_radius, fill);
}

void NEO_round_card(SDL_Surface* dst, SDL_Rect r, uint32_t fill, int border, int shadow, int radius) {
	if (shadow > 0) NEO_round_shadow(dst, r, radius, shadow, shadow, neo_shadow_color());
	NEO_round_card_flat(dst, r, fill, border, radius);
}

void NEO_card_flat(SDL_Surface* dst, SDL_Rect r, uint32_t fill, int border) {
	NEO_round_card_flat(dst, r, fill, border, NEO_RADIUS_SM);
}

void NEO_card(SDL_Surface* dst, SDL_Rect r, uint32_t fill, int border, int shadow) {
	NEO_round_card(dst, r, fill, border, shadow, NEO_RADIUS);
}

int NEO_text_width(TTF_Font* font, const char* text) {
	if (!font || !text) return 0;
	int w = 0;
	TTF_SizeUTF8(font, text, &w, NULL);
	return w;
}

void NEO_text(SDL_Surface* dst, TTF_Font* font, const char* text,
	int x, int y, int w, uint32_t rgba, int align) {
	if (!dst || !font || !text || !*text) return;
	SDL_Color c = NEO_sdl_color(NEO_INK);
	c.r = (rgba >> 24) & 0xff;
	c.g = (rgba >> 16) & 0xff;
	c.b = (rgba >> 8) & 0xff;
	c.a = rgba & 0xff;
	SDL_Surface* s = TTF_RenderUTF8_Blended(font, text, c);
	if (!s) return;
	int tx = x;
	if (align == 0) tx = x + (w - s->w) / 2;
	else if (align > 0) tx = x + w - s->w;
	SDL_Rect dr = {tx, y, s->w, s->h};
	SDL_BlitSurface(s, NULL, dst, &dr);
	SDL_FreeSurface(s);
}

void NEO_text_alpha(SDL_Surface* dst, TTF_Font* font, const char* text,
	int x, int y, int w, uint32_t rgba, int align, int alpha) {
	if (alpha >= 255) {
		NEO_text(dst, font, text, x, y, w, rgba, align);
		return;
	}
	if (alpha <= 0 || !dst || !font || !text || !*text) return;
	SDL_Color c = NEO_sdl_color(NEO_INK);
	c.r = (rgba >> 24) & 0xff;
	c.g = (rgba >> 16) & 0xff;
	c.b = (rgba >> 8) & 0xff;
	c.a = 255;
	SDL_Surface* s = TTF_RenderUTF8_Blended(font, text, c);
	if (!s) return;
	SDL_SetSurfaceAlphaMod(s, (Uint8)alpha);
	int tx = x;
	if (align == 0) tx = x + (w - s->w) / 2;
	else if (align > 0) tx = x + w - s->w;
	SDL_BlitSurface(s, NULL, dst, &(SDL_Rect){tx, y, s->w, s->h});
	SDL_FreeSurface(s);
}

void NEO_text_shadow(SDL_Surface* dst, TTF_Font* font, const char* text,
	int x, int y, int w, uint32_t rgba, int align, int shadow) {
	if (shadow <= 0) {
		NEO_text(dst, font, text, x, y, w, rgba, align);
		return;
	}
	NEO_text(dst, font, text, x + shadow, y + shadow, w, NEO_color(NEO_INK), align);
	NEO_text(dst, font, text, x, y, w, rgba, align);
}

void NEO_badge(SDL_Surface* dst, TTF_Font* font, SDL_Rect r,
	const char* label, uint32_t fill, uint32_t text, int border, int shadow) {
	NEO_card(dst, r, fill, border, shadow);
	int ty = r.y + (r.h - TTF_FontHeight(font)) / 2;
	NEO_text(dst, font, label, r.x, ty, r.w, text, 0);
}

void NEO_keycap(SDL_Surface* dst, SDL_Rect r, const char* label,
	int pressed, uint32_t accent, TTF_Font* text_font) {
	if (!dst || !label || r.w <= 0 || r.h <= 0) return;
	int border = NEO_border_width();
	if (pressed) {
		NEO_round_card(dst, r, accent, border, NEO_shadow_offset(), NEO_RADIUS_SM);
	}
	else {
		NEO_round_card_flat(dst, r, NEO_color(NEO_BG), border, NEO_RADIUS_SM);
	}
	TTF_Font* face = text_font ? text_font : font.neoBold;
	char fitted[64];
	NEO_fit_text(face, label, fitted, sizeof(fitted), MAX(1, r.w - SCALE1(4)));
	int th = TTF_FontHeight(face);
	NEO_text(dst, face, fitted, r.x, r.y + (r.h - th) / 2, r.w,
		NEO_color(pressed ? NEO_ACCENT_INK : NEO_INK), 0);
}

void NEO_swatch(SDL_Surface* dst, SDL_Rect r, uint32_t rgba) {
	if (!dst || r.w <= 0 || r.h <= 0) return;
	NEO_round_card_flat(dst, r, rgba, MAX(2, SCALE1(1)), SCALE1(1));
}

void NEO_progress(SDL_Surface* dst, SDL_Rect r, int percent, uint32_t fill) {
	if (!dst || r.w <= 0 || r.h <= 0) return;
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inset = border + SCALE1(2);
	int inner_w = r.w - inset * 2;
	int inner_h = r.h - inset * 2;
	if (inner_w < 0) inner_w = 0;
	if (inner_h <= 0) {
		// Short bars keep a slimmer inset so the fill stays visible.
		inset = border + MAX(1, SCALE1(1) / 2);
		inner_w = MAX(0, r.w - inset * 2);
		inner_h = MAX(0, r.h - inset * 2);
	}
	NEO_card(dst, r, NEO_color(NEO_BG), border, shadow);
	int fill_w = inner_w * percent / 100;
	if (fill_w > 0 && inner_h > 0) {
		int radius = MIN(SCALE1(2), inner_h / 2);
		NEO_round_fill(dst, (SDL_Rect){r.x + inset, r.y + inset, fill_w, inner_h}, radius, fill);
	}
}

float NEO_ease_out_cubic(float t) {
	if (t <= 0) return 0;
	if (t >= 1) return 1;
	float f = 1.0f - t;
	return 1.0f - f * f * f;
}

float NEO_ease_in_out(float t) {
	if (t <= 0) return 0;
	if (t >= 1) return 1;
	return t < 0.5f ? 2.0f * t * t : 1.0f - powf(-2.0f * t + 2.0f, 2.0f) / 2.0f;
}

float NEO_ease_out_back(float t) {
	if (t <= 0) return 0;
	if (t >= 1) return 1;
	const float c1 = 1.70158f;
	const float c3 = c1 + 1.0f;
	float f = t - 1.0f;
	return 1.0f + c3 * f * f * f + c1 * f * f;
}

int NEO_lerp(int a, int b, float t) {
	return a + (int)((b - a) * t);
}

int NEO_list_scroll_start(int selected, int start, int count, int rows) {
	if (rows < 1) rows = 1;
	if (count <= rows) return 0;
	if (selected < 0) selected = 0;
	if (selected >= count) selected = count - 1;
	int first = start;
	if (first < 0) first = 0;
	if (first > count - rows) first = count - rows;
	if (selected < first) first = selected;
	if (selected >= first + rows) first = selected - rows + 1;
	// Keep one row of lookahead visible in both directions, except at the
	// actual top/bottom of the list where there is no further item.
	if (selected > 0 && selected <= first) first = selected - 1;
	if (selected < count - 1 && selected >= first + rows - 1) first = selected - rows + 2;
	if (first < 0) first = 0;
	if (first > count - rows) first = count - rows;
	if (first < 0) first = 0;
	return first;
}

int NEO_list_move_selection(int* selected, int count, int delta, int wrap) {
	if (!selected || count <= 0) return 0;
	int previous = *selected;
	if (*selected >= count) *selected = count - 1;
	if (*selected < 0) *selected = 0;
	if (delta < 0) {
		for (int steps = -delta; steps > 0; steps--) {
			if (*selected > 0) (*selected)--;
			else if (wrap) *selected = count - 1;
			else break;
		}
	}
	else if (delta > 0) {
		for (int steps = delta; steps > 0; steps--) {
			if (*selected < count - 1) (*selected)++;
			else if (wrap) *selected = 0;
			else break;
		}
	}
	return *selected != previous;
}

// ---------------------------------------------------------------------------
// Shared stateful list view

void NEO_List_init(NEO_List* list, int wrap) {
	if (!list) return;
	memset(list, 0, sizeof(*list));
	list->rows = 1;
	list->row_h = NEO_ROW_H;
	list->wrap = wrap;
}

void NEO_List_sync(NEO_List* list) {
	if (!list) return;
	if (list->rows < 1) list->rows = 1;
	if (list->row_h < 1) list->row_h = NEO_ROW_H;
	if (list->count <= 0) {
		list->count = 0;
		list->selected = 0;
		list->start = 0;
		list->end = 0;
		return;
	}
	if (list->selected < 0) list->selected = 0;
	if (list->selected >= list->count) list->selected = list->count - 1;
	list->start = NEO_list_scroll_start(list->selected, list->start,
		list->count, list->rows);
	list->end = MIN(list->count, list->start + list->rows);
}

void NEO_List_set_bounds(NEO_List* list, int count, int rows) {
	if (!list) return;
	list->count = count > 0 ? count : 0;
	if (rows > 0) list->rows = rows;
	NEO_List_sync(list);
}

void NEO_List_set_row_height(NEO_List* list, int row_h) {
	if (!list) return;
	list->row_h = row_h > 0 ? row_h : NEO_ROW_H;
}

void NEO_List_set_selected(NEO_List* list, int selected) {
	if (!list) return;
	list->selected = selected;
	NEO_List_sync(list);
}

void NEO_List_reset(NEO_List* list) {
	if (!list) return;
	list->selected = 0;
	list->start = 0;
	NEO_shake_start(&list->shake, 0, 0);
	NEO_List_sync(list);
}

void NEO_List_shake(NEO_List* list, int dir, int axis) {
	if (!list) return;
	NEO_shake_start_axis(&list->shake, dir, axis, CFG_getMenuAnimations());
}

int NEO_List_move(NEO_List* list, int delta, int wrap, int axis) {
	if (!list) return 0;
	NEO_List_sync(list);
	int previous = list->selected;
	if (!NEO_list_move_selection(&list->selected, list->count, delta, wrap))
		return 0;
	NEO_List_sync(list);
	NEO_List_shake(list, delta < 0 ? -1 : 1, axis);
	return 1;
}

int NEO_List_poll(NEO_List* list, const NEO_ListHooks* hooks) {
	if (!list) return 0;
	NEO_List_sync(list);
	int changed = 0;
	int wrap = list->wrap;
	if (PAD_justRepeated(BTN_UP)) {
		int this_wrap = wrap == NEO_LIST_WRAP_ALWAYS ||
			(wrap == NEO_LIST_WRAP_INITIAL && PAD_justPressed(BTN_UP));
		if (NEO_List_move(list, -1, this_wrap, 1)) changed = 1;
	}
	else if (PAD_justRepeated(BTN_DOWN)) {
		int this_wrap = wrap == NEO_LIST_WRAP_ALWAYS ||
			(wrap == NEO_LIST_WRAP_INITIAL && PAD_justPressed(BTN_DOWN));
		if (NEO_List_move(list, 1, this_wrap, 1)) changed = 1;
	}
	if (!(list->flags & NEO_LIST_FLAG_SUPPRESS_HORIZONTAL) &&
			(PAD_justRepeated(BTN_LEFT) || PAD_justRepeated(BTN_RIGHT))) {
		int dir = PAD_justRepeated(BTN_LEFT) ? -1 : 1;
		int before = list->selected;
		if (hooks && hooks->on_horizontal)
			hooks->on_horizontal(list, dir, hooks->userdata);
		NEO_List_sync(list);
		int moved = (list->selected > before) - (list->selected < before);
		NEO_List_shake(list, moved ? moved : dir, 0);
		changed = 1;
	}
	if (!(list->flags & NEO_LIST_FLAG_SUPPRESS_SHOULDER) &&
			(PAD_justRepeated(BTN_L1) || PAD_justRepeated(BTN_R1))) {
		int dir = PAD_justRepeated(BTN_L1) ? -1 : 1;
		int before = list->selected;
		if (hooks && hooks->on_shoulder)
			hooks->on_shoulder(list, dir, hooks->userdata);
		NEO_List_sync(list);
		int moved = (list->selected > before) - (list->selected < before);
		NEO_List_shake(list, moved ? moved : dir, 0);
		changed = 1;
	}
	return changed;
}

int NEO_List_animating(const NEO_List* list) {
	return list && NEO_shake_active(&list->shake);
}

void NEO_List_offset(NEO_List* list, int* dx, int* dy) {
	if (!list) {
		if (dx) *dx = 0;
		if (dy) *dy = 0;
		return;
	}
	NEO_shake_offset_xy(&list->shake, dx, dy);
}

static void neo_list_draw_row_pass(SDL_Surface* dst, NEO_List* list, SDL_Rect area,
	int pass_selected, int dx, int dy, NEO_ListDrawRowFn draw_row, void* userdata) {
	if (!dst || !draw_row) return;
	int start = list->start;
	int end = list->end;
	for (int index = start; index < end; index++) {
		int selected = index == list->selected;
		if (selected != pass_selected) continue;
		SDL_Rect row = {
			area.x + (selected ? dx : 0),
			area.y + (index - start) * list->row_h + (selected ? dy : 0),
			area.w,
			list->row_h,
		};
		draw_row(dst, row, index, selected, userdata);
	}
}

void NEO_List_draw(SDL_Surface* dst, NEO_List* list, SDL_Rect area,
	NEO_ListDrawRowFn draw_row, void* userdata) {
	if (!dst || !list) return;
	NEO_List_sync(list);
	int dx = 0, dy = 0;
	NEO_List_offset(list, &dx, &dy);
	neo_list_draw_row_pass(dst, list, area, 0, dx, dy, draw_row, userdata);
	neo_list_draw_row_pass(dst, list, area, 1, dx, dy, draw_row, userdata);
}

void NEO_List_draw_data(SDL_Surface* dst, NEO_List* list, SDL_Rect area,
	NEO_ListRowAtFn row_at, void* userdata) {
	if (!dst || !list || !row_at) return;
	NEO_List_sync(list);
	NEO_ListRow rows[64];
	int n = list->end - list->start;
	if (n > 64) n = 64;
	for (int j = 0; j < n; j++) {
		memset(&rows[j], 0, sizeof(rows[j]));
		rows[j].icon_right = -1;
		rows[j].icon_left = -1;
		row_at(list, list->start + j, &rows[j], userdata);
	}
	int dx = 0, dy = 0;
	NEO_List_offset(list, &dx, &dy);
	for (int pass = 0; pass < 2; pass++) {
		for (int j = 0; j < n; j++) {
			int index = list->start + j;
			int selected = index == list->selected;
			if (selected != pass) continue;
			SDL_Rect row = {
				area.x + (selected ? dx : 0),
				area.y + j * list->row_h + (selected ? dy : 0),
				area.w,
				list->row_h,
			};
			int state = selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL;
			NEO_ListRow* info = &rows[j];
			if (info->kind == NEO_LIST_ROW_ICONS)
				NEO_list_row_icons(dst, row, info->title, state,
					info->icon_right, info->icon_left);
			else if (info->kind == NEO_LIST_ROW_COLOR)
				NEO_list_row_color(dst, row, info->title, info->meta,
					info->swatch, state);
			else if (info->kind == NEO_LIST_ROW_THUMB)
				NEO_thumb_row(dst, row, info->thumb, info->title,
					info->meta, info->caption, state);
			else
				NEO_list_row(dst, row, info->title, info->meta, state);
		}
	}
}

SDL_Surface* NEO_make_background(int w, int h) {
	(void)w;
	(void)h;
	// Background dots are disabled for now. Returning NULL lets callers skip
	// the full-screen blit; re-enable the pattern here when it returns.
	return NULL;
}

void NEO_blit_background(SDL_Surface* dst, SDL_Surface* background) {
	if (!dst || !background) return;
	SDL_SetSurfaceBlendMode(background, SDL_BLENDMODE_BLEND);
	SDL_BlitSurface(background, NULL, dst, NULL);
}

void NEO_tint_background(SDL_Surface* surface, uint32_t scrim, int alpha) {
	if (!surface || alpha <= 0) return;
	SDL_Color c = NEO_sdl_color(NEO_INK);
	c.r = (scrim >> 24) & 0xff;
	c.g = (scrim >> 16) & 0xff;
	c.b = (scrim >> 8) & 0xff;
	SDL_Surface* tmp = SDL_CreateRGBSurfaceWithFormat(0, surface->w, surface->h, surface->format->BitsPerPixel, surface->format->format);
	if (!tmp) return;
	SDL_FillRect(tmp, NULL, SDL_MapRGBA(surface->format, c.r, c.g, c.b, alpha));
	SDL_SetSurfaceBlendMode(tmp, SDL_BLENDMODE_BLEND);
	SDL_BlitSurface(tmp, NULL, surface, NULL);
	SDL_FreeSurface(tmp);
}

///////////////////////////////////////
// Shared Neo-brutalist chrome

#include <msettings.h>
#include <string.h>

int NEO_border_width(void) { return MAX(3, SCALE1(1)); }
int NEO_shadow_offset(void) { return MAX(5, SCALE1(2)); }

int NEO_tag_width(TTF_Font* font, const char* label) {
	return NEO_text_width(font, label) + SCALE1(12);
}

int NEO_tag_colored(SDL_Surface* dst, TTF_Font* font, const char* label,
	int x, int y, int h, uint32_t fill, uint32_t text) {
	if (!dst || !font || !label) return 0;
	int w = NEO_tag_width(font, label);
	NEO_round_card_flat(dst, (SDL_Rect){x, y, w, h}, fill,
		NEO_border_width(), NEO_RADIUS_SM);
	NEO_text(dst, font, label, x, y + (h - TTF_FontHeight(font)) / 2,
		w, text, 0);
	return w;
}

int NEO_tag(SDL_Surface* dst, TTF_Font* font, const char* label,
	int x, int y, int h, uint32_t fill) {
	// Accent fills keep dark ink in both themes so tags stay readable.
	return NEO_tag_colored(dst, font, label, x, y, h, fill, NEO_color(NEO_ACCENT_INK));
}

void NEO_clock_format(char* out, size_t size, const struct tm* tm, int use24) {
	if (!out || size == 0) return;
	if (!tm) {
		out[0] = '\0';
		return;
	}
	if (use24) {
		snprintf(out, size, "%02d:%02d", tm->tm_hour, tm->tm_min);
	}
	else {
		int hour = tm->tm_hour % 12;
		if (hour == 0) hour = 12;
		snprintf(out, size, "%d:%02d", hour, tm->tm_min);
	}
}

static TTF_Font* neo_clock_font(int px, int* owned) {
	char path[MAX_PATH];
	snprintf(path, sizeof(path), "%s/font-display.ttf", RES_PATH);
	TTF_Font* f = TTF_OpenFont(path, px);
	*owned = f ? 1 : 0;
	return f ? f : font.display;
}

void NEO_clock_face_init(NEO_ClockFace* face, int preferred_px, int max_w, int max_h) {
	if (!face) return;
	face->font = NULL;
	face->owned = 0;
	if (preferred_px < SCALE1(12)) preferred_px = SCALE1(12);
	if (max_w < 1) max_w = 1;
	if (max_h < 1) max_h = 1;

	face->font = neo_clock_font(preferred_px, &face->owned);
	if (!face->font || !face->owned) return;

	// Archivo Black has a tall line box. Fit both dimensions, shrinking the
	// display face when the clock box is width- or height-constrained.
	int px = preferred_px;
	for (int i = 0; i < 4; i++) {
		int line_h = TTF_FontHeight(face->font);
		int sample_w = NEO_text_width(face->font, "88:88");
		if (line_h <= max_h && sample_w <= max_w) break;
		int by_w = sample_w > max_w ? px * max_w / sample_w : px;
		int by_h = line_h > max_h ? px * max_h / line_h : px;
		int next = MIN(by_w, by_h) - 2;
		if (next < SCALE1(12)) next = SCALE1(12);
		if (next >= px) next = px - 2;
		if (next < SCALE1(10)) break;
		TTF_CloseFont(face->font);
		px = next;
		face->font = neo_clock_font(px, &face->owned);
		if (!face->font || !face->owned) break;
	}
}

void NEO_clock_face_quit(NEO_ClockFace* face) {
	if (!face) return;
	if (face->owned && face->font) TTF_CloseFont(face->font);
	face->font = NULL;
	face->owned = 0;
}

void NEO_clock_face_draw(SDL_Surface* dst, const NEO_ClockFace* face,
	const char* text, SDL_Rect area, uint32_t rgba) {
	if (!dst || !face || !face->font || !text) return;
	int line_h = TTF_FontHeight(face->font);
	int y = area.y + (area.h - line_h) / 2;
	NEO_text(dst, face->font, text, area.x, y, area.w, rgba, 0);
}

static int neo_pad(void) { return SCALE1(8); }
static uint32_t neo_ink(void) { return NEO_color(NEO_INK); }
static uint32_t neo_paper(void) { return NEO_color(NEO_PAPER); }
// A dimmed ink for "present but inactive" indicators such as WiFi without a link.
static uint32_t neo_dim_ink(void) { return (NEO_color(NEO_INK) & 0xffffff00u) | 0x66u; }

static int neo_battery_w(void) { return SCALE1(24); }
static int neo_battery_h(void) { return SCALE1(14); }

static void neo_battery(SDL_Surface* dst, int x, int y) {
	int level = PWR_getBattery();
	if (level < 0) level = 0;
	if (level > 100) level = 100;
	int bw = neo_battery_w();
	int bh = neo_battery_h();
	int b = MAX(2, SCALE1(1));
	NEO_round_card_flat(dst, (SDL_Rect){x, y, bw, bh}, neo_paper(), b, SCALE1(2));
	NEO_round_fill(dst, (SDL_Rect){x + bw + SCALE1(1), y + bh / 3, SCALE1(2), bh / 3}, SCALE1(1), neo_ink());
	SDL_Rect fill = {x + b + SCALE1(1), y + b + SCALE1(1), (bw - (b + SCALE1(1)) * 2) * level / 100, bh - (b + SCALE1(1)) * 2};
	if (fill.w > 0 && fill.h > 0) {
		uint32_t c = PWR_isCharging() ? NEO_color(NEO_CYAN) : (level <= 15 ? NEO_color(NEO_RED) : (level <= 40 ? NEO_color(NEO_YELLOW) : NEO_color(NEO_GREEN)));
		// Follow the inner rounded edge, not the outer body radius.
		NEO_round_fill(dst, fill, SCALE1(1), c);
	}
	if (CFG_getShowBatteryPercent()) {
		char pct[8];
		snprintf(pct, sizeof(pct), "%d", level);
		NEO_text(dst, font.neoSmall, pct, x, y + (bh - TTF_FontHeight(font.neoSmall)) / 2, bw, neo_ink(), 0);
	}
}

static void neo_indicator(SDL_Surface* dst, int show_setting, int x, int y, int w, int h) {
	NEO_card(dst, (SDL_Rect){x, y, w, h}, neo_paper(), NEO_border_width(), NEO_shadow_offset());
	int b = NEO_border_width();
	int pad = SCALE1(7);
	int icon = SCALE1(PILL_SIZE) - pad * 2;
	int value = 0, vmin = 0, vmax = 1;
	int asset = ASSET_BRIGHTNESS;
	uint32_t accent = NEO_color(NEO_YELLOW);
	if (show_setting == 2) {
		value = GetVolume(); vmin = VOLUME_MIN; vmax = VOLUME_MAX;
		asset = (GetMute() || value <= 0) ? ASSET_VOLUME_MUTE : ASSET_VOLUME;
		accent = NEO_color(NEO_BLUE);
	}
	else if (show_setting == 3) {
		value = GetColortemp(); vmin = COLORTEMP_MIN; vmax = COLORTEMP_MAX;
		asset = ASSET_COLORTEMP;
		accent = NEO_color(NEO_ORANGE);
	}
	else {
		value = GetBrightness(); vmin = BRIGHTNESS_MIN; vmax = BRIGHTNESS_MAX;
	}
	int ax = x + b + pad;
	int ay = y + (h - icon) / 2;
	SDL_Rect ar;
	GFX_assetRect(asset, &ar);
	GFX_blitAssetColor(asset, NULL, dst, &(SDL_Rect){ax + (icon - ar.w) / 2, ay + (icon - ar.h) / 2}, neo_ink());
	int bar_x = ax + icon + pad;
	int bar_w = w - (bar_x - x) - b - pad;
	int bar_h = SCALE1(SETTINGS_SIZE) + SCALE1(8);
	int bar_y = y + (h - bar_h) / 2;
	NEO_card_flat(dst, (SDL_Rect){bar_x, bar_y, bar_w, bar_h}, NEO_color(NEO_MUTED), MAX(2, SCALE1(1)));
	int fill_w = 0;
	if (vmax > vmin) fill_w = (bar_w - SCALE1(6)) * (value - vmin) / (vmax - vmin);
	if (fill_w > 0) NEO_round_fill(dst, (SDL_Rect){bar_x + SCALE1(3), bar_y + SCALE1(3), fill_w, bar_h - SCALE1(6)}, SCALE1(1), accent);
}

int NEO_blitHardwareGroupEx(SDL_Surface* dst, int show_setting, int show_clock) {
	int pad = SCALE1(PADDING);
	int h = NEO_HW_H;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();

	if (show_setting) {
		int w = SCALE1(PILL_SIZE + SETTINGS_WIDTH + 10 + 4);
		int x = dst->w - pad - w;
		neo_indicator(dst, show_setting, x, pad, w, h);
		return w;
	}

	ConnectionStrength strength = PLAT_connectionStrength();
	bool wifi_connected = strength >= SIGNAL_STRENGTH_LOW;
	int show_wifi = WIFI_enabled();
	int show_bt = PLAT_btIsConnected();
	int show_audio = GetAudioSink() != AUDIO_SINK_DEFAULT;
	int gap = SCALE1(5);
	int inner = SCALE1(6);
	int battery_w = neo_battery_w();
	int icon_w[4];
	int icons = 0;
	SDL_Rect ir;
	int wifi_asset = ASSET_WIFI;
	if (wifi_connected)
		wifi_asset = strength == SIGNAL_STRENGTH_HIGH ? ASSET_WIFI : strength == SIGNAL_STRENGTH_MED ? ASSET_WIFI_MED : ASSET_WIFI_LOW;
	if (show_bt) { GFX_assetRect(ASSET_BLUETOOTH, &ir); icon_w[icons++] = ir.w; }
	if (show_wifi) { GFX_assetRect(wifi_asset, &ir); icon_w[icons++] = ir.w; }
	if (show_audio) { GFX_assetRect(ASSET_AUDIO, &ir); icon_w[icons++] = ir.w; }
	char clock_text[16] = "";
	int clock_w = 0;
	if (show_clock) {
		time_t t = time(NULL);
		struct tm tm = *localtime(&t);
		strftime(clock_text, sizeof(clock_text), CFG_getClock24H() ? "%R" : "%-I:%M", &tm);
		clock_w = NEO_text_width(font.neoSmall, clock_text);
	}
	int w = inner * 2 + battery_w;
	for (int i = 0; i < icons; i++) w += icon_w[i] + gap;
	if (show_clock) w += clock_w + gap;
	int x = dst->w - pad - w;
	int y = pad;
	NEO_card(dst, (SDL_Rect){x, y, w, h}, neo_paper(), border, shadow);

	int cx = x + inner;
	int cy = y + (h - SCALE1(12)) / 2;
	if (show_bt) {
		SDL_Rect r; GFX_assetRect(ASSET_BLUETOOTH, &r);
		GFX_blitAssetColor(ASSET_BLUETOOTH, NULL, dst, &(SDL_Rect){cx, cy + (SCALE1(12) - r.h) / 2}, neo_ink());
		cx += r.w + gap;
	}
	if (show_wifi) {
		SDL_Rect r; GFX_assetRect(wifi_asset, &r);
		GFX_blitAssetColor(wifi_asset, NULL, dst, &(SDL_Rect){cx, cy + (SCALE1(12) - r.h) / 2}, wifi_connected ? neo_ink() : neo_dim_ink());
		cx += r.w + gap;
	}
	if (show_audio) {
		SDL_Rect r; GFX_assetRect(ASSET_AUDIO, &r);
		GFX_blitAssetColor(ASSET_AUDIO, NULL, dst, &(SDL_Rect){cx, cy + (SCALE1(12) - r.h) / 2}, neo_ink());
		cx += r.w + gap;
	}
	if (show_clock) {
		NEO_text(dst, font.neoSmall, clock_text, cx, y + (h - TTF_FontHeight(font.neoSmall)) / 2, clock_w, neo_ink(), 0);
		cx += clock_w + gap;
	}
	neo_battery(dst, cx, y + (h - neo_battery_h()) / 2);
	return w;
}

int NEO_blitHardwareGroup(SDL_Surface* dst, int show_setting) {
	return NEO_blitHardwareGroupEx(dst, show_setting, CFG_getShowClock());
}

static int neo_badge_width(const char* button, int h) {
	int pad = SCALE1(3);
	int badge_h = h - pad * 2;
	return MAX(badge_h, NEO_text_width(font.neoBold, button) + SCALE1(8));
}

static int neo_chip_width(const char* hint, const char* button, int h) {
	int pad = SCALE1(3);
	int gap = SCALE1(5);
	return pad + neo_badge_width(button, h) + gap + NEO_text_width(font.neoSmall, hint) + gap;
}

static uint32_t neo_hint_accent(const char* button) {
	if (!strcasecmp(button, "A")) return NEO_color(NEO_GREEN);
	if (!strcasecmp(button, "B")) return NEO_color(NEO_RED);
	if (!strcasecmp(button, "X")) return NEO_color(NEO_BLUE);
	if (!strcasecmp(button, "Y")) return NEO_color(NEO_YELLOW);
	if (!strcasecmp(button, "POWER")) return NEO_color(NEO_ORANGE);
	return NEO_color(NEO_YELLOW);
}

static void neo_chip(SDL_Surface* dst, int x, int y, int w, int h, const char* hint, const char* button) {
	int border = NEO_border_width();
	int pad = SCALE1(3);
	int gap = SCALE1(5);
	NEO_card(dst, (SDL_Rect){x, y, w, h}, neo_paper(), border, NEO_shadow_offset());
	int badge_w = neo_badge_width(button, h);
	int badge_h = h - pad * 2;
	int bx = x + pad;
	int by = y + pad;
	uint32_t accent = neo_hint_accent(button);
	NEO_card_flat(dst, (SDL_Rect){bx, by, badge_w, badge_h}, accent, MAX(2, SCALE1(1)));
	NEO_text(dst, font.neoBold, button, bx, by + (badge_h - TTF_FontHeight(font.neoBold)) / 2, badge_w, neo_accent_ink(), 0);
	int tx = bx + badge_w + gap;
	NEO_text(dst, font.neoSmall, hint, tx, y + (h - TTF_FontHeight(font.neoSmall)) / 2, w - (tx - x) - gap, neo_ink(), 0);
}

int NEO_blitButtonGroup(char** pairs, int primary, SDL_Surface* dst, int align_right) {
	int pad = SCALE1(PADDING);
	int gap = SCALE1(6);
	int h = NEO_HINT_H;
	int widths[3] = {0, 0, 0};
	int count = 0;
	int total = 0;
	for (int i = 0; i < 3; i++) {
		if (!pairs[i * 2]) break;
		widths[count] = neo_chip_width(pairs[i * 2 + 1], pairs[i * 2], h);
		total += widths[count];
		if (count) total += gap;
		count++;
	}
	int x = align_right ? dst->w - pad - total : pad;
	int y = dst->h - pad - h;
	for (int i = 0; i < count; i++) {
		neo_chip(dst, x, y, widths[i], h, pairs[i * 2 + 1], pairs[i * 2]);
		x += widths[i] + gap;
	}
	return total;
}

void NEO_blitHardwareHints(SDL_Surface* dst, int show_setting) {
	if (show_setting == 1)
		NEO_blitButtonGroup((char*[]){ BRIGHTNESS_BUTTON_LABEL, "BRIGHTNESS", NULL }, 0, dst, 0);
	else if (show_setting == 3)
		NEO_blitButtonGroup((char*[]){ BRIGHTNESS_BUTTON_LABEL, "COLOR TEMP", NULL }, 0, dst, 0);
	else
		NEO_blitButtonGroup((char*[]){ "MNU", "BRGHT", "SEL", "CLTMP", NULL }, 0, dst, 0);
}

void NEO_header(SDL_Surface* dst, const char* kicker, const char* title, int max_right) {
	int pad = SCALE1(PADDING);
	int h = NEO_HEADER_H;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int x = pad;
	int inner = SCALE1(5);
	int maxw = max_right - x;
	if (maxw < SCALE1(74)) maxw = SCALE1(74);
	int tw = NEO_text_width(font.display, title);
	int kw = NEO_text_width(font.label, kicker);
	int w = (MAX(tw, kw)) + inner * 2 + SCALE1(10);
	if (w < SCALE1(150)) w = SCALE1(150);
	if (w > maxw) w = maxw;
	SDL_Rect card = {x, pad, w, h};
	NEO_card(dst, card, NEO_color(NEO_ROLE_HEADER), border, shadow);
	char short_title[256];
	GFX_truncateText(font.display, title, short_title, w - inner * 2, 0);
	NEO_text(dst, font.label, kicker, x + inner, pad + SCALE1(2), w - inner * 2, neo_accent_ink(), -1);
	NEO_text(dst, font.display, short_title, x + inner, pad + SCALE1(11), w - inner * 2, neo_accent_ink(), -1);

	// A small bordered sticker, not a full-height stripe.
	int tab = SCALE1(7);
	SDL_Rect sticker = {x + w - tab - SCALE1(3), pad + SCALE1(3), tab, tab};
	NEO_round_card_flat(dst, sticker, NEO_color(NEO_ORANGE), MAX(2, SCALE1(1)), tab / 2);
}

void NEO_message(SDL_Surface* dst, const char* msg, SDL_Rect area) {
	if (!dst || !msg) return;
	int pad = SCALE1(9);
	int w = MIN(area.w - pad * 2, MAX(SCALE1(120), NEO_text_width(font.neoBold, msg) + pad * 2));
	int h = TTF_FontHeight(font.neoBold) + SCALE1(8);
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	SDL_Rect card = {area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h};
	NEO_card(dst, card, neo_paper(), NEO_border_width(), NEO_shadow_offset());
	char fitted[256];
	NEO_fit_text(font.neoBold, msg, fitted, sizeof(fitted), w - SCALE1(8));
	NEO_text(dst, font.neoBold, fitted, card.x, card.y + (card.h - TTF_FontHeight(font.neoBold)) / 2, card.w, neo_ink(), 0);
}

void NEO_power_screen(SDL_Surface* dst, const char* msg) {
	if (!dst) return;
	NEO_fill(dst, (SDL_Rect){0, 0, dst->w, dst->h}, NEO_color(NEO_BG));

	SDL_Surface* logo = IMG_Load(RES_PATH "/logo.png");
	if (logo) {
		int logo_h = dst->h / 5;
		int logo_w = logo->h > 0 ? logo->w * logo_h / logo->h : 0;
		int max_w = dst->w * 8 / 10;
		if (logo_w > max_w && logo_w > 0) {
			logo_w = max_w;
			logo_h = logo->h * logo_w / logo->w;
		}
		if (logo_w > 0 && logo_h > 0) {
			SDL_Rect r = {(dst->w - logo_w) / 2, (dst->h - logo_h) / 2, logo_w, logo_h};
			SDL_BlitScaled(logo, NULL, dst, &r);
		}
		SDL_FreeSurface(logo);
	}

	if (!msg || !*msg || !font.neoBold) return;
	char copy[512];
	snprintf(copy, sizeof(copy), "%s", msg);
	char* lines[8];
	int line_count = 0;
	char* p = copy;
	while (line_count < 8) {
		lines[line_count++] = p;
		char* nl = strchr(p, '\n');
		if (!nl) break;
		*nl = '\0';
		p = nl + 1;
	}

	int line_h = TTF_FontHeight(font.neoBold);
	int line_gap = MAX(1, SCALE1(1));
	int block_h = line_count * line_h + (line_count - 1) * line_gap;
	int y = dst->h * 82 / 100 - block_h / 2;
	if (y < 0) y = 0;
	int max_w = dst->w - SCALE1(40);
	if (max_w < 1) max_w = 1;
	for (int i = 0; i < line_count; i++) {
		char fitted[256];
		NEO_fit_text(font.neoBold, lines[i], fitted, sizeof(fitted), max_w);
		NEO_text(dst, font.neoBold, fitted, 0, y, dst->w, NEO_color(NEO_INK), 0);
		y += line_h + line_gap;
	}
}

void NEO_stat_card(SDL_Surface* dst, SDL_Rect r, const NEO_StatCard* card) {
	if (!dst || !card) return;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int pad = SCALE1(4);
	int tag_h = SCALE1(11);
	NEO_card(dst, r, neo_paper(), border, shadow);
	int inner_w = MAX(0, r.w - pad * 2);
	if (card->label && *card->label) {
		NEO_tag(dst, font.label, card->label, r.x + pad, r.y + pad, tag_h,
			card->accent);
	}

	int bottom_h = 0;
	if (card->progress >= 0) bottom_h = SCALE1(10);
	else if (card->caption && *card->caption) bottom_h = TTF_FontHeight(font.label);
	int bottom_y = r.y + r.h - pad - bottom_h;
	int value_top = r.y + pad + tag_h + SCALE1(2);
	int value_bottom = bottom_y - SCALE1(1);
	if (card->value && *card->value) {
		char fitted[128];
		GFX_truncateText(font.display, card->value, fitted, inner_w, 0);
		int vh = TTF_FontHeight(font.display);
		int vy = value_top + (value_bottom - value_top - vh) / 2;
		if (vy < value_top) vy = value_top;
		NEO_text(dst, font.display, fitted, r.x + pad, vy, inner_w, neo_ink(), -1);
	}
	if (card->progress >= 0) {
		NEO_progress(dst, (SDL_Rect){r.x + pad, bottom_y, inner_w, bottom_h}, card->progress, card->progress_fill);
	}
	else if (card->caption && *card->caption) {
		char fitted[128];
		GFX_truncateText(font.label, card->caption, fitted, inner_w, 0);
		NEO_text(dst, font.label, fitted, r.x + pad, bottom_y, inner_w, NEO_color(NEO_INK_SOFT), -1);
	}
}

void NEO_value_card(SDL_Surface* dst, SDL_Rect r, const char* label, const char* value,
	int selected, uint32_t accent, TTF_Font* value_font) {
	if (!dst) return;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int pad = SCALE1(4);
	int tag_h = SCALE1(11);
	uint32_t fill = NEO_color(selected ? NEO_ROLE_SELECT : NEO_ROLE_SURFACE);
	uint32_t ink = NEO_color(selected ? NEO_ACCENT_INK : NEO_ROLE_TEXT);
	NEO_card(dst, r, fill, border, shadow);
	int inner_w = MAX(0, r.w - pad * 2);
	if (label && *label) {
		if (selected) {
			NEO_tag_colored(dst, font.label, label, r.x + pad, r.y + pad, tag_h,
				NEO_color(NEO_ROLE_SURFACE), NEO_color(NEO_ROLE_TEXT));
		}
		else {
			NEO_tag(dst, font.label, label, r.x + pad, r.y + pad, tag_h, accent);
		}
	}
	TTF_Font* face = value_font ? value_font : font.display;
	if (value && *value) {
		char fitted[128];
		GFX_truncateText(face, value, fitted, inner_w, 0);
		int top = r.y + pad + (label && *label ? tag_h : 0);
		int area_h = r.y + r.h - pad - top;
		int vh = TTF_FontHeight(face);
		int vy = top + (area_h - vh) / 2;
		if (vy < top) vy = top;
		NEO_text(dst, face, fitted, r.x, vy, r.w, ink, 0);
	}
}

///////////////////////////////////////
// Shared text fitting/wrapping, list rows and spring animation helpers

static int neo_utf8_step(const char* s, int remaining) {
	if (!s || remaining <= 0) return 0;
	unsigned char c = (unsigned char)s[0];
	int n = 1;
	if ((c & 0xE0) == 0xC0) n = 2;
	else if ((c & 0xF0) == 0xE0) n = 3;
	else if ((c & 0xF8) == 0xF0) n = 4;
	if (n > remaining) return 1;
	for (int i = 1; i < n; i++) {
		if (((unsigned char)s[i] & 0xC0) != 0x80) return 1;
	}
	return n;
}

int NEO_fit_text(TTF_Font* font, const char* in, char* out, size_t out_size, int max_w) {
	if (!out || out_size == 0) return 0;
	out[0] = '\0';
	if (!font || !in) return 0;
	int full_w = 0;
	TTF_SizeUTF8(font, in, &full_w, NULL);
	if (full_w <= max_w) {
		snprintf(out, out_size, "%s", in);
		return full_w;
	}
	int ell_w = NEO_text_width(font, "...");
	int len = (int)strlen(in);
	size_t limit = out_size > 4 ? out_size - 4 : 0;
	size_t used = 0;
	int i = 0;
	while (i < len) {
		int n = neo_utf8_step(in + i, len - i);
		if (n <= 0) break;
		if (used + (size_t)n > limit) break;
		memcpy(out + used, in + i, (size_t)n);
		out[used + n] = '\0';
		int w = NEO_text_width(font, out);
		if (w + ell_w > max_w) {
			out[used] = '\0';
			break;
		}
		used += (size_t)n;
		i += n;
	}
	if (used + 3 < out_size) {
		memcpy(out + used, "...", 3);
		used += 3;
		out[used] = '\0';
	}
	return NEO_text_width(font, out);
}

static void neo_append_slice(char* out, size_t out_size, size_t* len,
		const char* text, size_t n, int* overflow) {
	if (!text || n == 0) return;
	if (*len + n >= out_size) {
		size_t room = out_size > *len + 1 ? out_size - *len - 1 : 0;
		if (room > 0) {
			memcpy(out + *len, text, room);
			*len += room;
			out[*len] = '\0';
		}
		if (overflow) *overflow = 1;
		return;
	}
	memcpy(out + *len, text, n);
	*len += n;
	out[*len] = '\0';
}

int NEO_wrap_text(TTF_Font* font, const char* in, char* out, size_t out_size, int max_w) {
	if (!out || out_size == 0) return 0;
	out[0] = '\0';
	if (!font || !in || !*in) return 0;
	int len = (int)strlen(in);
	char line[1024];
	int line_len = 0;
	size_t olen = 0;
	int lines = 0;
	int overflow = 0;
	int i = 0;
	while (i < len && !overflow) {
		int n = neo_utf8_step(in + i, len - i);
		if (n <= 0) n = 1;
		if (line_len + n >= (int)sizeof(line)) {
			if (lines > 0) neo_append_slice(out, out_size, &olen, "\n", 1, &overflow);
			neo_append_slice(out, out_size, &olen, line, (size_t)line_len, &overflow);
			lines++;
			line_len = 0;
		}
		memcpy(line + line_len, in + i, (size_t)n);
		line_len += n;
		line[line_len] = '\0';
		i += n;
		for (;;) {
			if (line_len <= 0) break;
			int w = 0;
			TTF_SizeUTF8(font, line, &w, NULL);
			if (w <= max_w) break;
			int fit = 0;
			int last_break = 0;
			int pos = 0;
			while (pos < line_len) {
				int cn = neo_utf8_step(line + pos, line_len - pos);
				if (cn <= 0) cn = 1;
				char prefix[1024];
				memcpy(prefix, line, (size_t)(pos + cn));
				prefix[pos + cn] = '\0';
				int pw = 0;
				TTF_SizeUTF8(font, prefix, &pw, NULL);
				if (pw > max_w) break;
				pos += cn;
				fit = pos;
				char c = line[pos - 1];
				if (c == ' ' || c == '-' || c == '_' || c == '/' ||
						c == '.' || c == ',' || c == ';' || c == ':') {
					last_break = pos;
				}
			}
			if (fit <= 0) {
				fit = neo_utf8_step(line, line_len);
				if (fit <= 0) fit = 1;
			}
			int split = (last_break > 0 && last_break <= fit) ? last_break : fit;
			if (split > line_len) split = line_len;
			if (lines > 0) neo_append_slice(out, out_size, &olen, "\n", 1, &overflow);
			neo_append_slice(out, out_size, &olen, line, (size_t)split, &overflow);
			lines++;
			int rest = line_len - split;
			if (rest > 0) memmove(line, line + split, (size_t)rest);
			line_len = rest;
			line[line_len] = '\0';
			if (overflow) break;
		}
	}
	if (line_len > 0 && !overflow) {
		if (lines > 0) neo_append_slice(out, out_size, &olen, "\n", 1, &overflow);
		neo_append_slice(out, out_size, &olen, line, (size_t)line_len, &overflow);
		lines++;
	}
	return lines;
}

int NEO_wrap_text_block(TTF_Font* font, const char* in, char* out, size_t out_size, int max_w) {
	if (!out || out_size == 0) return 0;
	out[0] = '\0';
	if (!font || !in || !*in) return 0;
	size_t olen = 0;
	int lines = 0;
	int have_line = 0;
	int overflow = 0;
	const char* p = in;
	for (;;) {
		const char* nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		if (len > 0 && p[len - 1] == '\r') len--;
		char paragraph[4096];
		if (len > sizeof(paragraph) - 1) len = sizeof(paragraph) - 1;
		memcpy(paragraph, p, len);
		paragraph[len] = '\0';
		if (len == 0) {
			if (overflow) break;
			if (have_line) neo_append_slice(out, out_size, &olen, "\n", 1, &overflow);
			have_line = 1;
			lines++;
		}
		else {
			char wrapped[4200];
			int count = NEO_wrap_text(font, paragraph, wrapped, sizeof(wrapped), max_w);
			if (count > 0) {
				if (overflow) break;
				if (have_line) neo_append_slice(out, out_size, &olen, "\n", 1, &overflow);
				neo_append_slice(out, out_size, &olen, wrapped, strlen(wrapped), &overflow);
				have_line = 1;
				lines += count;
			}
		}
		if (!nl) break;
		p = nl + 1;
	}
	return lines;
}

int NEO_wrapped_text_height(TTF_Font* font, const char* wrapped, int line_gap) {
	if (!font || !wrapped || !*wrapped) return 0;
	int lines = 1;
	for (const char* p = wrapped; *p; p++) {
		if (*p == '\n') lines++;
	}
	return lines * TTF_FontHeight(font) + (lines - 1) * line_gap;
}

int NEO_text_wrapped(SDL_Surface* dst, TTF_Font* font, const char* wrapped,
		int x, int y, int w, uint32_t rgba, int align, int line_gap) {
	if (!dst || !font || !wrapped || !*wrapped) return 0;
	int line_h = TTF_FontHeight(font);
	int start_y = y;
	const char* p = wrapped;
	while (1) {
		const char* nl = strchr(p, '\n');
		size_t n = nl ? (size_t)(nl - p) : strlen(p);
		char line[1024];
		if (n > sizeof(line) - 1) n = sizeof(line) - 1;
		memcpy(line, p, n);
		line[n] = '\0';
		if (n > 0) NEO_text(dst, font, line, x, y, w, rgba, align);
		y += line_h;
		if (!nl) break;
		y += line_gap;
		p = nl + 1;
	}
	return y - start_y;
}

static void neo_row_shell(SDL_Surface* dst, SDL_Rect row, int state) {
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	if (state == NEO_ROW_SELECTED) {
		NEO_card(dst, row, NEO_color(NEO_ROLE_SELECT), border, shadow);
	}
	else if (state == NEO_ROW_INACTIVE) {
		NEO_card_flat(dst, row, NEO_color(NEO_ROLE_SURFACE), border);
	}
}

static uint32_t neo_row_ink(int state) {
	return state == NEO_ROW_SELECTED ? NEO_color(NEO_ACCENT_INK) : NEO_color(NEO_INK);
}

static TTF_Font* neo_row_font(int state) {
	return state == NEO_ROW_SELECTED ? font.neoBold : font.neo;
}

static int neo_row_fit_meta(const char* meta, char* out, size_t out_size, int max_w) {
	if (!meta || !*meta) {
		if (out && out_size) out[0] = '\0';
		return 0;
	}
	NEO_fit_text(font.label, meta, out, out_size, max_w);
	return NEO_text_width(font.label, out);
}

static void neo_row_draw_text(SDL_Surface* dst, SDL_Rect row, const char* text,
	int state, int pad, int trailing_w) {
	int text_w = row.w - pad * 2 - trailing_w;
	if (text_w < 1) text_w = 1;
	char fitted[512];
	NEO_fit_text(neo_row_font(state), text, fitted, sizeof(fitted), text_w);
	TTF_Font* row_font = neo_row_font(state);
	int ty = row.y + (row.h - TTF_FontHeight(row_font)) / 2;
	NEO_text(dst, row_font, fitted, row.x + pad, ty, text_w, neo_row_ink(state), -1);
}

void NEO_list_row(SDL_Surface* dst, SDL_Rect row, const char* text,
		const char* meta, int state) {
	if (!dst || !text) return;
	neo_row_shell(dst, row, state);
	int pad = SCALE1(8);
	char fitted_meta[512];
	int meta_w = 0;
	if (meta && *meta) {
		int max_meta_w = MAX(1, row.w * 55 / 100);
		meta_w = neo_row_fit_meta(meta, fitted_meta, sizeof(fitted_meta), max_meta_w);
	}
	int gap = meta_w ? SCALE1(4) : 0;
	neo_row_draw_text(dst, row, text, state, pad, meta_w ? meta_w + gap : 0);
	if (meta_w > 0) {
		uint32_t meta_color = state == NEO_ROW_SELECTED ?
			NEO_color(NEO_ACCENT_INK) : NEO_color(NEO_INK_SOFT);
		int my = row.y + (row.h - TTF_FontHeight(font.label)) / 2;
		NEO_text(dst, font.label, fitted_meta, row.x + row.w - pad - meta_w, my,
			meta_w, meta_color, 1);
	}
}

void NEO_list_row_icons(SDL_Surface* dst, SDL_Rect row, const char* text,
		int state, int icon_right, int icon_left) {
	if (!dst || !text) return;
	neo_row_shell(dst, row, state);
	int pad = SCALE1(8);
	int gap = SCALE1(5);
	int assets[2] = { icon_right, icon_left };
	SDL_Rect rects[2] = {0};
	int icons = 0;
	int trailing_w = 0;
	for (int i = 0; i < 2; i++) {
		if (assets[i] < 0) continue;
		GFX_assetRect(assets[i], &rects[i]);
		if (rects[i].w <= 0 || rects[i].h <= 0) continue;
		if (icons > 0) trailing_w += gap;
		trailing_w += rects[i].w;
		icons++;
	}
	int right = row.x + row.w - pad;
	uint32_t ink = neo_row_ink(state);
	int x = right;
	for (int i = 0; i < 2; i++) {
		if (assets[i] < 0) continue;
		SDL_Rect r = {0};
		GFX_assetRect(assets[i], &r);
		if (r.w <= 0 || r.h <= 0) continue;
		x -= r.w;
		int iy = row.y + (row.h - r.h) / 2;
		GFX_blitAssetColor(assets[i], NULL, dst, &(SDL_Rect){x, iy}, ink);
		x -= gap;
	}
	int text_trailing = icons ? trailing_w + SCALE1(4) : 0;
	neo_row_draw_text(dst, row, text, state, pad, text_trailing);
}

void NEO_list_row_color(SDL_Surface* dst, SDL_Rect row, const char* text,
		const char* meta, uint32_t swatch, int state) {
	if (!dst || !text) return;
	neo_row_shell(dst, row, state);
	int pad = SCALE1(8);
	int sw = SCALE1(10);
	int gap = SCALE1(4);
	SDL_Rect swatch_rect = {
		row.x + row.w - pad - sw,
		row.y + (row.h - sw) / 2,
		sw, sw
	};
	char fitted_meta[512];
	int meta_w = 0;
	int max_meta_w = MAX(1, row.w * 45 / 100);
	meta_w = neo_row_fit_meta(meta, fitted_meta, sizeof(fitted_meta), max_meta_w);
	int trailing_w = sw + (meta_w > 0 ? meta_w + gap : 0);
	neo_row_draw_text(dst, row, text, state, pad, trailing_w + gap);
	if (meta_w > 0) {
		uint32_t meta_color = state == NEO_ROW_SELECTED ?
			NEO_color(NEO_ACCENT_INK) : NEO_color(NEO_INK_SOFT);
		int my = row.y + (row.h - TTF_FontHeight(font.label)) / 2;
		NEO_text(dst, font.label, fitted_meta, swatch_rect.x - gap - meta_w, my,
			meta_w, meta_color, 1);
	}
	NEO_swatch(dst, swatch_rect, swatch);
}

void NEO_thumb_row(SDL_Surface* dst, SDL_Rect row, SDL_Surface* thumb,
		const char* title, const char* meta, const char* caption, int state) {
	if (!dst || !title) return;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	uint32_t text_color = state == NEO_ROW_SELECTED ?
		NEO_color(NEO_ACCENT_INK) : NEO_color(NEO_INK);
	uint32_t sub_color = state == NEO_ROW_SELECTED ?
		NEO_color(NEO_ACCENT_INK) : NEO_color(NEO_INK_SOFT);
	TTF_Font* title_font = state == NEO_ROW_SELECTED ? font.neoBold : font.neo;
	if (state == NEO_ROW_SELECTED) {
		NEO_card(dst, row, NEO_color(NEO_ROLE_SELECT), border, shadow);
	}
	else if (state == NEO_ROW_INACTIVE) {
		NEO_card_flat(dst, row, NEO_color(NEO_ROLE_SURFACE), border);
	}

	int pad = SCALE1(4);
	int gap = SCALE1(4);
	int thumb_size = row.h - pad * 2;
	if (thumb_size < SCALE1(8)) thumb_size = row.h;
	SDL_Rect thumb_rect = {
		row.x + pad,
		row.y + (row.h - thumb_size) / 2,
		thumb_size,
		thumb_size
	};
	if (thumb) {
		if (thumb->w == thumb_size && thumb->h == thumb_size)
			SDL_BlitSurface(thumb, NULL, dst, &thumb_rect);
		else
			SDL_BlitScaled(thumb, NULL, dst, &thumb_rect);
	}
	else {
		int radius = MIN(SCALE1(4), thumb_size / 2);
		NEO_round_card_flat(dst, thumb_rect, NEO_color(NEO_PAPER), border, radius);
		SDL_Rect icon;
		GFX_assetRect(ASSET_GAMEPAD, &icon);
		int ix = thumb_rect.x + (thumb_rect.w - icon.w) / 2;
		int iy = thumb_rect.y + (thumb_rect.h - icon.h) / 2;
		GFX_blitAssetColor(ASSET_GAMEPAD, NULL, dst, &(SDL_Rect){ix, iy}, NEO_color(NEO_INK));
	}

	int text_x = thumb_rect.x + thumb_rect.w + gap;
	int right = row.x + row.w - pad;
	int meta_w = (meta && *meta) ? NEO_text_width(font.neoBold, meta) : 0;
	int meta_gap = meta_w ? gap : 0;
	int text_w = right - text_x - meta_w - meta_gap;
	if (text_w < 1) text_w = 1;
	int title_h = TTF_FontHeight(title_font);
	int caption_h = (caption && *caption) ? TTF_FontHeight(font.label) : 0;
	int line_gap = caption_h ? SCALE1(1) : 0;
	int block_h = title_h + line_gap + caption_h;
	int block_y = row.y + (row.h - block_h) / 2;
	char fitted[512];
	NEO_fit_text(title_font, title, fitted, sizeof(fitted), text_w);
	NEO_text(dst, title_font, fitted, text_x, block_y, text_w, text_color, -1);
	if (caption_h > 0) {
		NEO_fit_text(font.label, caption, fitted, sizeof(fitted), text_w);
		NEO_text(dst, font.label, fitted, text_x, block_y + title_h + line_gap,
			text_w, sub_color, -1);
	}
	if (meta_w > 0) {
		int meta_h = TTF_FontHeight(font.neoBold);
		int meta_x = right - meta_w;
		int meta_y = row.y + (row.h - meta_h) / 2;
		NEO_text(dst, font.neoBold, meta, meta_x, meta_y, meta_w, text_color, 1);
	}
}

float NEO_spring_ease(float t) {
	if (t <= 0.0f) return 0.0f;
	if (t >= 1.0f) return 1.0f;
	const float c1 = 1.2f;
	const float c3 = c1 + 1.0f;
	float f = t - 1.0f;
	return 1.0f + c3 * f * f * f + c1 * f * f;
}

void NEO_shake_start_axis(NEO_Shake* shake, int dir, int axis, int enabled) {
	if (!shake) return;
	if (!enabled || dir == 0) {
		shake->active = 0;
		shake->dir = 0;
		return;
	}
	shake->start = SDL_GetTicks();
	shake->dir = dir > 0 ? 1 : -1;
	shake->axis = axis == 0 ? 0 : 1;
	shake->active = 1;
}

void NEO_shake_start(NEO_Shake* shake, int dir, int enabled) {
	NEO_shake_start_axis(shake, dir, 1, enabled);
}

int NEO_shake_offset(NEO_Shake* shake) {
	if (!shake || !shake->active) return 0;
	float t = (float)(SDL_GetTicks() - shake->start) / 160.0f;
	if (t >= 1.0f) {
		shake->active = 0;
		return 0;
	}
	if (t < 0.0f) t = 0.0f;
	return shake->dir * (int)(SCALE1(4) * sinf(t * 3.14159265f));
}

void NEO_shake_offset_xy(NEO_Shake* shake, int* dx, int* dy) {
	if (dx) *dx = 0;
	if (dy) *dy = 0;
	int offset = NEO_shake_offset(shake);
	if (offset == 0 || !shake) return;
	if (shake->axis == 0) {
		if (dx) *dx = offset;
	}
	else {
		if (dy) *dy = offset;
	}
}

int NEO_shake_active(const NEO_Shake* shake) {
	return shake && shake->active;
}

float NEO_pop_progress(Uint32 start, int* active, Uint32 now) {
	if (!active || !*active) return 1.0f;
	float progress = now > start ? (float)(now - start) / (float)NEO_POP_MS : 0.0f;
	if (progress >= 1.0f) {
		progress = 1.0f;
		*active = 0;
	}
	return progress;
}

float NEO_pop_fade(float progress) {
	if (progress < 0.0f) progress = 0.0f;
	if (progress > 1.0f) progress = 1.0f;
	float fade_t = progress * 1.8f;
	if (fade_t > 1.0f) fade_t = 1.0f;
	return 0.25f + 0.75f * NEO_ease_out_cubic(fade_t);
}

void NEO_scrim(SDL_Surface* dst) {
	if (!dst) return;
	NEO_fill_alpha(dst, (SDL_Rect){0, 0, dst->w, dst->h}, 0x00000088);
}

void NEO_pop_scrim(SDL_Surface* dst, float progress) {
	if (!dst) return;
	float fade = NEO_pop_fade(progress);
	uint32_t scrim = (uint32_t)(0x88 * fade) & 0xffu;
	NEO_fill_alpha(dst, (SDL_Rect){0, 0, dst->w, dst->h}, scrim);
}

void NEO_pop_blit(SDL_Surface* dst, SDL_Surface* card, SDL_Rect target, float progress) {
	if (!dst || !card) return;
	if (progress < 0.0f) progress = 0.0f;
	if (progress > 1.0f) progress = 1.0f;
	float scale = 0.84f + 0.16f * NEO_ease_out_back(progress);
	float fade_t = progress * 1.8f;
	if (fade_t > 1.0f) fade_t = 1.0f;
	float alpha_f = 0.2f + 0.8f * NEO_ease_out_cubic(fade_t);
	int w = (int)(target.w * scale + 0.5f);
	int h = (int)(target.h * scale + 0.5f);
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	SDL_Rect scaled = {
		target.x + (target.w - w) / 2,
		target.y + (target.h - h) / 2,
		w, h,
	};
	SDL_SetSurfaceBlendMode(card, SDL_BLENDMODE_BLEND);
	SDL_SetSurfaceAlphaMod(card, (Uint8)(255.0f * alpha_f));
	if (w == card->w && h == card->h && progress >= 0.999f) {
		SDL_BlitSurface(card, NULL, dst, &scaled);
	}
	else {
		SDL_BlitScaled(card, NULL, dst, &scaled);
	}
}

SDL_Surface* NEO_toast_create(const char* text, int max_width) {
	if (!text) text = "";
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int pad = SCALE1(8);
	TTF_Font* text_font = font.neoBold;
	int text_w = NEO_text_width(text_font, text);
	int max_text_w = max_width - SCALE1(PADDING) * 2 - shadow - pad * 2;
	if (max_text_w < SCALE1(40)) max_text_w = SCALE1(40);
	if (text_w > max_text_w) text_w = max_text_w;
	int card_w = text_w + pad * 2;
	int card_h = NEO_ROW_H;
	int surf_w = card_w + shadow;
	int surf_h = card_h + shadow;
	SDL_Surface* toast = SDL_CreateRGBSurfaceWithFormat(0, surf_w, surf_h,
		32, SDL_PIXELFORMAT_ARGB8888);
	if (!toast) return NULL;
	SDL_FillRect(toast, NULL, SDL_MapRGBA(toast->format, 0, 0, 0, 0));
	SDL_SetSurfaceBlendMode(toast, SDL_BLENDMODE_BLEND);
	NEO_card(toast, (SDL_Rect){0, 0, card_w, card_h},
		NEO_color(NEO_ROLE_SELECT), border, shadow);
	char fitted[128];
	NEO_fit_text(text_font, text, fitted, sizeof(fitted), text_w);
	int ty = (card_h - TTF_FontHeight(text_font)) / 2;
	NEO_text(toast, text_font, fitted, pad, ty, text_w,
		NEO_color(NEO_ACCENT_INK), 0);
	return toast;
}

SDL_Rect NEO_toast_rect(SDL_Surface* dst, SDL_Surface* toast) {
	if (!dst || !toast) return (SDL_Rect){0};
	int shadow = NEO_shadow_offset();
	int card_w = toast->w - shadow;
	int card_h = toast->h - shadow;
	int card_x = (dst->w - card_w) / 2;
	int card_y = (dst->h * 2) / 3 + (dst->h / 3 - card_h) / 2;
	return (SDL_Rect){card_x, card_y, toast->w, toast->h};
}

void NEO_toast_draw(SDL_Surface* dst, SDL_Surface* base, SDL_Surface* toast,
		SDL_Rect target, float progress) {
	if (!dst || !toast) return;
	if (base) SDL_BlitSurface(base, NULL, dst, NULL);
	if (progress < 0.0f) progress = 0.0f;
	if (progress > 1.0f) progress = 1.0f;
	float e = NEO_spring_ease(progress);
	int slide = dst->h - target.y;
	int y = target.y + (int)((1.0f - e) * slide);
	SDL_Rect dst_rect = {target.x, y, toast->w, toast->h};
	SDL_BlitSurface(toast, NULL, dst, &dst_rect);
}
