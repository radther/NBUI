#include "neo.h"
#include "config.h"
#include <math.h>
#include <time.h>
#include <strings.h>

// Central palettes. Light is warm paper + saturated accents + one hard ink.
// Dark keeps the same brutalist hierarchy with deep accent cards and warm
// off-white ink, so selected rows, headers and badges stay readable.
static const uint32_t neo_light_palette[NEO_COUNT] = {
	[NEO_BG]       = 0xf2ebddff,
	[NEO_PAPER]    = 0xfff9eeff,
	[NEO_INK]      = 0x141414ff,
	[NEO_INK_SOFT] = 0x2b2b2bff,
	[NEO_YELLOW]   = 0xffc93cff,
	[NEO_ORANGE]   = 0xff7a1aff,
	[NEO_RED]      = 0xff4b4bff,
	[NEO_BLUE]     = 0x4d6bffff,
	[NEO_GREEN]    = 0x36d07aff,
	[NEO_LILAC]    = 0xc9a8ffff,
	[NEO_CYAN]     = 0x4de0d0ff,
	[NEO_MUTED]    = 0xd8cfc0ff,
	[NEO_WHITE]    = 0xffffffff,
	[NEO_BLACK]    = 0x000000ff,
	[NEO_ACCENT_INK] = 0x141414ff,
};

static const uint32_t neo_dark_palette[NEO_COUNT] = {
	[NEO_BG]       = 0x181a21ff,
	[NEO_PAPER]    = 0x232630ff,
	[NEO_INK]      = 0xeceef2ff,
	[NEO_INK_SOFT] = 0xa9aeb8ff,
	[NEO_YELLOW]   = 0xf2d05aff,
	[NEO_ORANGE]   = 0xf08a4bff,
	[NEO_RED]      = 0xff5c5cff,
	[NEO_BLUE]     = 0x6e8bffff,
	[NEO_GREEN]    = 0xa8e06aff,
	[NEO_LILAC]    = 0xc3a6ffff,
	[NEO_CYAN]     = 0x67e0d0ff,
	[NEO_MUTED]    = 0x454a57ff,
	[NEO_WHITE]    = 0xffffffff,
	[NEO_BLACK]    = 0x000000ff,
	[NEO_ACCENT_INK] = 0x15161aff,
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

#include "api.h"
#include <msettings.h>
#include <string.h>

static int neo_border(void) { return MAX(3, SCALE1(1)); }
static int neo_shadow(void) { return MAX(5, SCALE1(2)); }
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
		uint32_t c = PWR_isOnline() ? NEO_color(NEO_CYAN) : (level <= 15 ? NEO_color(NEO_RED) : (level <= 40 ? NEO_color(NEO_YELLOW) : NEO_color(NEO_GREEN)));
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
	NEO_card(dst, (SDL_Rect){x, y, w, h}, neo_paper(), neo_border(), neo_shadow());
	int b = neo_border();
	int pad = SCALE1(7);
	int icon = SCALE1(PILL_SIZE) - pad * 2;
	int value = 0, vmin = 0, vmax = 1;
	int asset = ASSET_BRIGHTNESS;
	uint32_t accent = NEO_color(NEO_YELLOW);
	if (show_setting == 2) {
		value = GetVolume(); vmin = VOLUME_MIN; vmax = VOLUME_MAX;
		asset = value > 0 ? ASSET_VOLUME : ASSET_VOLUME_MUTE;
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
	if (GetMute()) {
		int lx = bar_x + (bar_w - SCALE1(8)) / 2;
		int ly = bar_y + (bar_h - SCALE1(10)) / 2;
		NEO_fill(dst, (SDL_Rect){lx, ly, SCALE1(8), SCALE1(10)}, neo_ink());
	}
}

int NEO_blitHardwareGroup(SDL_Surface* dst, int show_setting) {
	int pad = SCALE1(PADDING);
	int h = NEO_HW_H;
	int border = neo_border();
	int shadow = neo_shadow();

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
	int show_clock = CFG_getShowClock();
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

static void neo_chip(SDL_Surface* dst, int x, int y, int w, int h, const char* hint, const char* button) {
	int border = neo_border();
	int pad = SCALE1(3);
	int gap = SCALE1(5);
	NEO_card(dst, (SDL_Rect){x, y, w, h}, neo_paper(), border, neo_shadow());
	int badge_w = neo_badge_width(button, h);
	int badge_h = h - pad * 2;
	int bx = x + pad;
	int by = y + pad;
	uint32_t accent = NEO_color(NEO_YELLOW);
	if (!strcasecmp(button, "A")) accent = NEO_color(NEO_GREEN);
	else if (!strcasecmp(button, "B")) accent = NEO_color(NEO_RED);
	else if (!strcasecmp(button, "X")) accent = NEO_color(NEO_BLUE);
	else if (!strcasecmp(button, "Y")) accent = NEO_color(NEO_YELLOW);
	else if (!strcasecmp(button, "POWER")) accent = NEO_color(NEO_ORANGE);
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
	int border = neo_border();
	int shadow = neo_shadow();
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
	int w = MIN(area.w - SCALE1(80), SCALE1(520));
	int h = SCALE1(40);
	SDL_Rect card = {area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h};
	NEO_card(dst, card, neo_paper(), neo_border(), neo_shadow());
	NEO_text(dst, font.large, msg, card.x, card.y + (card.h - TTF_FontHeight(font.large)) / 2, card.w, neo_ink(), 0);
}
