#ifndef __NEO_H__
#define __NEO_H__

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
void NEO_text_shadow(SDL_Surface* dst, TTF_Font* font, const char* text,
	int x, int y, int w, uint32_t rgba, int align, int shadow);
void NEO_badge(SDL_Surface* dst, TTF_Font* font, SDL_Rect r,
	const char* label, uint32_t fill, uint32_t text, int border, int shadow);

// Optional cached background overlay. Currently disabled and returns NULL;
// callers already skip the blit when there is no background.
SDL_Surface* NEO_make_background(int w, int h);
void NEO_blit_background(SDL_Surface* dst, SDL_Surface* background);

// Animation helpers.
float NEO_ease_out_back(float t);
float NEO_ease_out_cubic(float t);
float NEO_ease_in_out(float t);
int NEO_lerp(int a, int b, float t);

// Bake a cream scrim into a loaded folder/quick-menu background so user art
// still reads but never fights the chrome.
void NEO_tint_background(SDL_Surface* surface, uint32_t scrim, int alpha);

// Shared chrome used by NextUI and the Settings/Tools UI.
int NEO_blitHardwareGroup(SDL_Surface* dst, int show_setting);
void NEO_blitHardwareHints(SDL_Surface* dst, int show_setting);
int NEO_blitButtonGroup(char** pairs, int primary, SDL_Surface* dst, int align_right);
void NEO_header(SDL_Surface* dst, const char* kicker, const char* title, int max_right);
void NEO_message(SDL_Surface* dst, const char* msg, SDL_Rect area);

#endif
