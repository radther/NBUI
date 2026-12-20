#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <sys/stat.h>
#include <pthread.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <rcheevos/rc_client.h>
#include <msettings.h>
#include "defines.h"
#include "api.h"
#include "utils.h"
#include "notification.h"
#include "ra_integration.h"
#include "ra_badges.h"
#include "ma_internal.h"
#include "ma_cheats.h"
#include "ma_saves.h"
#include "ma_game.h"
#include "ma_config.h"
#include "ma_video.h"
#include "ma_frontend_opts.h"
#include "ma_menu.h"
#include "neo.h"

///////////////////////////////

// TODO: this is a dumb API
SDL_Surface* digits;
#define DIGIT_WIDTH 9
#define DIGIT_HEIGHT 8
#define DIGIT_TRACKING -2
enum {
	DIGIT_SLASH = 10,
	DIGIT_DOT,
	DIGIT_PERCENT,
	DIGIT_X,
	DIGIT_OP, // (
	DIGIT_CP, // )
	DIGIT_COUNT,
};
#define DIGIT_SPACE DIGIT_COUNT
void MSG_init(void) {
	digits = SDL_CreateRGBSurface(SDL_SWSURFACE,SCALE2(DIGIT_WIDTH*DIGIT_COUNT,DIGIT_HEIGHT),FIXED_DEPTH, 0,0,0,0);
	SDL_FillRect(digits, NULL, RGB_BLACK);
	
	SDL_Surface* digit;
	char* chars[] = { "0","1","2","3","4","5","6","7","8","9","/",".","%","x","(",")", NULL };
	char* c;
	int i = 0;
	while ((c = chars[i])) {
		digit = TTF_RenderUTF8_Blended(font.tiny, c, COLOR_WHITE);
		SDL_BlitSurface(digit, NULL, digits, &(SDL_Rect){ (i * SCALE1(DIGIT_WIDTH)) + (SCALE1(DIGIT_WIDTH) - digit->w)/2, (SCALE1(DIGIT_HEIGHT) - digit->h)/2});
		SDL_FreeSurface(digit);
		i += 1;
	}
}
static int MSG_blitChar(int n, int x, int y) {
	if (n!=DIGIT_SPACE) SDL_BlitSurface(digits, &(SDL_Rect){n*SCALE1(DIGIT_WIDTH),0,SCALE2(DIGIT_WIDTH,DIGIT_HEIGHT)}, screen, &(SDL_Rect){x,y});
	return x + SCALE1(DIGIT_WIDTH + DIGIT_TRACKING);
}
static int MSG_blitInt(int num, int x, int y) {
	int i = num;
	int n;
	
	if (i > 999) {
		n = i / 1000;
		i -= n * 1000;
		x = MSG_blitChar(n,x,y);
	}
	if (i > 99) {
		n = i / 100;
		i -= n * 100;
		x = MSG_blitChar(n,x,y);
	}
	else if (num>99) {
		x = MSG_blitChar(0,x,y);
	}
	if (i > 9) {
		n = i / 10;
		i -= n * 10;
		x = MSG_blitChar(n,x,y);
	}
	else if (num>9) {
		x = MSG_blitChar(0,x,y);
	}
	
	n = i;
	x = MSG_blitChar(n,x,y);
	
	return x;
}
static int MSG_blitDouble(double num, int x, int y) {
	int i = num;
	int r = (num-i) * 10;
	int n;
	
	x = MSG_blitInt(i, x,y);

	n = DIGIT_DOT;
	x = MSG_blitChar(n,x,y);
	
	n = r;
	x = MSG_blitChar(n,x,y);
	return x;
}
void MSG_quit(void) {
	SDL_FreeSurface(digits);
}

///////////////////////////////


///////////////////////////////////////

#define MENU_ITEM_COUNT 5
#define MENU_SLOT_COUNT 8

enum {
	ITEM_CONT,
	ITEM_SAVE,
	ITEM_LOAD,
	ITEM_OPTS,
	ITEM_QUIT,
};

enum {
	STATUS_CONT =  0,
	STATUS_SAVE =  1,
	STATUS_LOAD = 11,
	STATUS_OPTS = 23,
	STATUS_DISC = 24,
	STATUS_QUIT = 30,
	STATUS_RESET= 31,
};

// TODO: I don't love how overloaded this has become
static struct {
	SDL_Surface* bitmap;
	SDL_Surface* overlay;
	char* items[MENU_ITEM_COUNT];
	char* disc_paths[9]; // up to 9 paths, Arc the Lad Collection is 7 discs
	char minui_dir[256];
	char slot_path[256];
	char base_path[256];
	char bmp_path[256];
	char txt_path[256];
	int disc;
	int total_discs;
	int slot;
	int save_exists;
	int preview_exists;
	SDL_Rect game_rect;
} menu = {
	.bitmap = NULL,
	.disc = -1,
	.total_discs = 0,
	.save_exists = 0,
	.preview_exists = 0,
	
	.items = {
		[ITEM_CONT] = "Continue",
		[ITEM_SAVE] = "Save",
		[ITEM_LOAD] = "Load",
		[ITEM_OPTS] = "Options",
		[ITEM_QUIT] = "Quit",
	}
};

// The paused game frame never changes while the menu is open, so bake the
// cream + ghosted game backdrop once and reuse it for every redraw.
static SDL_Surface* menu_backdrop = NULL;
static int menu_backdrop_w = 0;
static int menu_backdrop_h = 0;
static Uint32 menu_backdrop_format = 0;

// Selection motion, matched to the home list: instant selection, a short
// directional card shake, and a 70ms fade-in for the selected label.
#define MENU_SHAKE_MS 160
#define MENU_FADE_MS 70
static uint32_t menu_shake_start = 0;
static uint32_t menu_fade_start = 0;
static int menu_shake_x = 0;
static int menu_shake_y = 0;
static int menu_shake_active = 0;
static int menu_fade_active = 0;

// +1 opens a submenu (new screen enters from the right), -1 closes one.
static int menu_pending_transition = 0;

// Save/load previews are decoded screenshots, which are much more expensive
// to read than to draw. Keep one decoded image per slot for the current menu
// session and load the preview after a frame has already been presented.
typedef struct {
	int loaded;
	Uint32 format;
	SDL_Surface* image;
} MenuPreview;

static MenuPreview menu_previews[MENU_SLOT_COUNT];
static int menu_preview_request = -1;
static int menu_preview_preloaded = 0;

void Menu_init(void) {
	menu.overlay = SDL_CreateRGBSurfaceWithFormat(SDL_SWSURFACE,
		DEVICE_WIDTH,DEVICE_HEIGHT,
		screen->format->BitsPerPixel,screen->format->format);
	SDL_SetSurfaceBlendMode(menu.overlay, SDL_BLENDMODE_BLEND);
	Uint32 color = SDL_MapRGBA(menu.overlay->format, 0, 0, 0, 0);
	SDL_FillRect(screen, NULL, color);
	
	char emu_name[256];
	getEmuName(game.path, emu_name);
	sprintf(menu.minui_dir, SHARED_USERDATA_PATH "/.minui/%s", emu_name);
	mkdir(menu.minui_dir, 0755);

	// always sanitized/outer name, to keep main UI from having to inspect archives
	sprintf(menu.slot_path, "%s/%s.txt", menu.minui_dir, game.name);
	
	if (simple_mode) menu.items[ITEM_OPTS] = "Reset";
	
	if (game.m3u_path[0]) {
		char* tmp;
		strcpy(menu.base_path, game.m3u_path);
		tmp = strrchr(menu.base_path, '/') + 1;
		tmp[0] = '\0';
		
		//read m3u file
		FILE* file = fopen(game.m3u_path, "r");
		if (file) {
			char line[256];
			while (fgets(line,256,file)!=NULL) {
				normalizeNewline(line);
				trimTrailingNewlines(line);
				if (strlen(line)==0) continue; // skip empty lines
		
				char disc_path[256];
				strcpy(disc_path, menu.base_path);
				tmp = disc_path + strlen(disc_path);
				strcpy(tmp, line);
				
				// found a valid disc path
				if (exists(disc_path)) {
					menu.disc_paths[menu.total_discs] = strdup(disc_path);
					// matched our current disc
					if (exactMatch(disc_path, game.path)) {
						menu.disc = menu.total_discs;
					}
					menu.total_discs += 1;
				}
			}
			fclose(file);
		}
	}
}
void Menu_quit(void) {
	SDL_FreeSurface(menu.overlay);
}
void Menu_beforeSleep() {
	SRAM_write();
	RTC_write();
	State_autosave();
	putFile(AUTO_RESUME_PATH, game.path + strlen(SDCARD_PATH));
}
void Menu_afterSleep() {
	unlink(AUTO_RESUME_PATH);
	setOverclock(overclock);
}

///////////////////////////////////////
// Neo chrome helpers for the in-game menus

static void Menu_freeBackdrop(void) {
	if (menu_backdrop) SDL_FreeSurface(menu_backdrop);
	menu_backdrop = NULL;
	menu_backdrop_w = 0;
	menu_backdrop_h = 0;
	menu_backdrop_format = 0;
}

static SDL_Surface* Menu_backdropSurface(SDL_Surface* dst) {
	if (menu_backdrop
		&& menu_backdrop_w == dst->w
		&& menu_backdrop_h == dst->h
		&& menu_backdrop_format == dst->format->format) {
		return menu_backdrop;
	}

	Menu_freeBackdrop();
	menu_backdrop = SDL_CreateRGBSurfaceWithFormat(0, dst->w, dst->h,
		dst->format->BitsPerPixel, dst->format->format);
	if (!menu_backdrop) return NULL;
	menu_backdrop_w = dst->w;
	menu_backdrop_h = dst->h;
	menu_backdrop_format = dst->format->format;

	NEO_fill(menu_backdrop, (SDL_Rect){0, 0, dst->w, dst->h}, NEO_color(NEO_BG));
	if (menu.bitmap && menu.game_rect.w > 0 && menu.game_rect.h > 0) {
		// Cream base with the paused game ghosted only where the game was
		// actually drawn, so letterboxed areas stay paper-coloured.
		SDL_Rect src = menu.game_rect;
		SDL_Rect scaled = {
			src.x * dst->w / menu.bitmap->w,
			src.y * dst->h / menu.bitmap->h,
			src.w * dst->w / menu.bitmap->w,
			src.h * dst->h / menu.bitmap->h
		};
		SDL_SetSurfaceColorMod(menu.bitmap, 102, 102, 102);
		SDL_SetSurfaceAlphaMod(menu.bitmap, 64);
		SDL_BlitScaled(menu.bitmap, &src, menu_backdrop, &scaled);
		SDL_SetSurfaceAlphaMod(menu.bitmap, 255);
		SDL_SetSurfaceColorMod(menu.bitmap, 255, 255, 255);
	}
	return menu_backdrop;
}

void Menu_drawBackdrop(SDL_Surface* dst) {
	SDL_Surface* backdrop = Menu_backdropSurface(dst);
	if (backdrop) {
		SDL_BlitSurface(backdrop, NULL, dst, NULL);
		return;
	}
	NEO_fill(dst, (SDL_Rect){0, 0, dst->w, dst->h}, NEO_color(NEO_BG));
}

static void Menu_motion_reset(void) {
	menu_shake_active = 0;
	menu_fade_active = 0;
	menu_shake_x = 0;
	menu_shake_y = 0;
}

static void Menu_motion_begin(int dx, int dy) {
	if (!CFG_getMenuAnimations() || (dx == 0 && dy == 0)) {
		Menu_motion_reset();
		return;
	}
	uint32_t now = SDL_GetTicks();
	menu_shake_start = now;
	menu_fade_start = now;
	menu_shake_x = dx;
	menu_shake_y = dy;
	menu_shake_active = 1;
	menu_fade_active = 1;
}

static void Menu_motion_offset(int* dx, int* dy) {
	*dx = 0;
	*dy = 0;
	if (!menu_shake_active) return;

	float t = (float)(SDL_GetTicks() - menu_shake_start) / (float)MENU_SHAKE_MS;
	if (t >= 1.0f) {
		menu_shake_active = 0;
		return;
	}
	float e = sinf(t * 3.14159265f);
	*dx = menu_shake_x * (int)(SCALE1(4) * e);
	*dy = menu_shake_y * (int)(SCALE1(4) * e);
}

static float Menu_motion_text_mix(void) {
	if (!menu_fade_active) return 1.0f;

	float t = (float)(SDL_GetTicks() - menu_fade_start) / (float)MENU_FADE_MS;
	if (t >= 1.0f) {
		menu_fade_active = 0;
		return 1.0f;
	}
	if (t < 0.0f) t = 0.0f;
	return NEO_ease_out_cubic(t);
}

static int Menu_motion_active(void) {
	return menu_shake_active || menu_fade_active;
}

static void Menu_present(SDL_Surface* dst) {
	if (menu_pending_transition) {
		int dir = menu_pending_transition;
		menu_pending_transition = 0;
		GFX_prepareSpringTransition();
		int duration = CFG_getMenuTransitionDuration();
		GFX_animateSpringTransition(dir, 0, duration, LAYER_THUMBNAIL, NEO_color(NEO_BG));
	}
	else {
		GFX_flip(dst);
	}
}

static SDL_Surface* Menu_create_surface(SDL_Surface* like) {
	if (!like) return NULL;
	return SDL_CreateRGBSurfaceWithFormat(0, like->w, like->h,
		like->format->BitsPerPixel, like->format->format);
}

static int Menu_surface_matches(SDL_Surface* surface, SDL_Surface* like) {
	return surface && like
		&& surface->w == like->w
		&& surface->h == like->h
		&& surface->format->format == like->format->format;
}

static void Neo_text_alpha(SDL_Surface* dst, TTF_Font* f, const char* text,
	int x, int y, int w, uint32_t rgba, int align, int alpha) {
	if (alpha >= 255) {
		NEO_text(dst, f, text, x, y, w, rgba, align);
		return;
	}
	if (alpha <= 0 || !dst || !f || !text || !*text) return;

	SDL_Color c = NEO_sdl_color(NEO_ROLE_TEXT);
	c.r = (rgba >> 24) & 0xff;
	c.g = (rgba >> 16) & 0xff;
	c.b = (rgba >> 8) & 0xff;
	c.a = 255;
	SDL_Surface* s = TTF_RenderUTF8_Blended(f, text, c);
	if (!s) return;
	SDL_SetSurfaceAlphaMod(s, (Uint8)alpha);
	int tx = x;
	if (align == 0) tx = x + (w - s->w) / 2;
	else if (align > 0) tx = x + w - s->w;
	SDL_BlitSurface(s, NULL, dst, &(SDL_Rect){tx, y, s->w, s->h});
	SDL_FreeSurface(s);
}

static void Neo_menu_fill(SDL_Surface* dst) {
	Menu_drawBackdrop(dst);
}

static int Neo_status_header(SDL_Surface* dst, const char* kicker, const char* title, int show_setting) {
	int ow = NEO_blitHardwareGroup(dst, show_setting);
	NEO_header(dst, kicker, title, dst->w - SCALE1(PADDING) - ow - SCALE1(12));
	return ow;
}

static void Neo_menu_row(SDL_Surface* dst, SDL_Rect r, const char* label, const char* value, bool selected, int text_alpha) {
	int border = MAX(3, SCALE1(1));
	int shadow = MAX(5, SCALE1(2));
	int pad = SCALE1(12);
	if (selected) NEO_card(dst, r, NEO_color(NEO_ROLE_SELECT), border, shadow);

	TTF_Font* label_font = selected ? font.neoBold : font.neo;
	int value_w = 0;
	char value_fit[256];
	value_fit[0] = '\0';
	if (value && value[0]) {
		int max_value_w = r.w - pad * 2 - SCALE1(80);
		if (max_value_w < SCALE1(40)) max_value_w = SCALE1(40);
		value_w = MIN(NEO_text_width(font.neoSmall, value) + SCALE1(6), max_value_w);
		GFX_truncateText(font.neoSmall, value, value_fit, value_w, 0);
	}
	int label_w = r.w - pad * 2 - value_w;
	if (label_w < SCALE1(40)) label_w = SCALE1(40);

	char fitted[256];
	GFX_truncateText(label_font, label, fitted, label_w, 0);
	uint32_t label_color = NEO_color(selected ? NEO_ACCENT_INK : NEO_INK);
	uint32_t value_color = NEO_color(selected ? NEO_ACCENT_INK : NEO_INK_SOFT);
	Neo_text_alpha(dst, label_font, fitted, r.x + pad,
		r.y + (r.h - TTF_FontHeight(label_font)) / 2, label_w, label_color, -1, text_alpha);

	if (value_w) {
		Neo_text_alpha(dst, font.neoSmall, value_fit,
			r.x + r.w - pad - value_w,
			r.y + (r.h - TTF_FontHeight(font.neoSmall)) / 2,
			value_w, value_color, 1, text_alpha);
	}
}

static void Neo_center_text(SDL_Surface* dst, TTF_Font* f, const char* text, int y, uint32_t color) {
	int w = NEO_text_width(f, text);
	NEO_text(dst, f, text, (dst->w - w) / 2, y, w, color, 0);
}

static void Menu_previews_free(void) {
	for (int i = 0; i < MENU_SLOT_COUNT; i++) {
		if (menu_previews[i].image) SDL_FreeSurface(menu_previews[i].image);
		menu_previews[i].image = NULL;
		menu_previews[i].loaded = 0;
		menu_previews[i].format = 0;
	}
	menu_preview_request = -1;
	menu_preview_preloaded = 0;
}

static void Menu_preview_path(int slot, char* path, size_t size) {
	snprintf(path, size, "%s/%s.%d.bmp", menu.minui_dir, game.name, slot);
}

static SDL_Surface* Menu_preview_cached(int slot, Uint32 format) {
	if (slot < 0 || slot >= MENU_SLOT_COUNT) return NULL;
	MenuPreview* preview = &menu_previews[slot];
	if (!preview->loaded || preview->format != format) return NULL;
	return preview->image;
}

static int Menu_preview_load(int slot, Uint32 format) {
	if (slot < 0 || slot >= MENU_SLOT_COUNT) return 0;
	MenuPreview* preview = &menu_previews[slot];
	if (preview->loaded && preview->format == format) {
		return preview->image != NULL;
	}

	if (preview->image) SDL_FreeSurface(preview->image);
	preview->image = NULL;
	preview->loaded = 1;
	preview->format = format;

	char path[256];
	Menu_preview_path(slot, path, sizeof(path));
	SDL_Surface* bmp = IMG_Load(path);
	if (!bmp) return 0;

	SDL_Surface* converted = SDL_ConvertSurfaceFormat(bmp, format, 0);
	if (converted) {
		SDL_FreeSurface(bmp);
		bmp = converted;
	}
	preview->image = bmp;
	return 1;
}

static int Menu_preview_service(void) {
	if (menu_preview_request < 0) return 0;
	int slot = menu_preview_request;
	menu_preview_request = -1;
	return Menu_preview_load(slot, screen->format->format);
}

static void Neo_slot_preview(SDL_Surface* dst, SDL_Rect card) {
	int border = MAX(3, SCALE1(1));
	int shadow = MAX(5, SCALE1(2));
	int inset = border + SCALE1(2);
	int pagination_h = SCALE1(9);
	NEO_card(dst, card, NEO_color(NEO_PAPER), border, shadow);

	SDL_Rect image = {card.x + inset, card.y + inset,
		card.w - inset * 2, card.h - inset * 2 - pagination_h};
	if (menu.preview_exists) {
		SDL_Surface* bmp = Menu_preview_cached(menu.slot, dst->format->format);
		if (bmp) {
			SDL_BlitScaled(bmp, NULL, dst, &image);
		}
		else {
			// Decode after this frame is presented so picking Save/Load never
			// waits on the SD card or PNG/BMP decoder.
			menu_preview_request = menu.slot;
			NEO_fill(dst, image, NEO_color(NEO_BG));
		}
	}
	else {
		NEO_fill(dst, image, NEO_color(NEO_BG));
		const char* label = menu.save_exists ? "NO PREVIEW" : "EMPTY SLOT";
		NEO_text(dst, font.neoBold, label, image.x,
			image.y + (image.h - TTF_FontHeight(font.neoBold)) / 2,
			image.w, NEO_color(NEO_INK), 0);
	}

	int dot = SCALE1(4);
	int gap = SCALE1(4);
	int total = MENU_SLOT_COUNT * dot + (MENU_SLOT_COUNT - 1) * gap;
	int x = card.x + (card.w - total) / 2;
	int y = card.y + card.h - pagination_h / 2 - dot / 2;
	for (int i = 0; i < MENU_SLOT_COUNT; i++) {
		uint32_t color = (i == menu.slot) ? NEO_color(NEO_ORANGE) : NEO_color(NEO_MUTED);
		NEO_round_fill(dst, (SDL_Rect){x + i * (dot + gap), y, dot, dot}, dot / 2, color);
	}
}


// Achievement menu state (stored so on_confirm handler can access achievement data)
static const rc_client_achievement_list_t* ach_menu_list = NULL;
static const rc_client_achievement_t** ach_menu_achievements = NULL; // Flattened array for index lookup
static int ach_menu_count = 0;
static bool ach_filter_locked_only = false;  // Y button toggle: show all or locked only

// Achievement sorting comparison function
static int ach_compare_unlocked_first(const void* a, const void* b) {
	const rc_client_achievement_t* achA = *(const rc_client_achievement_t**)a;
	const rc_client_achievement_t* achB = *(const rc_client_achievement_t**)b;
	// Unlocked achievements come first
	if (achA->unlocked != achB->unlocked) return achB->unlocked - achA->unlocked;
	return 0;
}

static int ach_compare_display_first(const void* a, const void* b) {
	const rc_client_achievement_t* achA = *(const rc_client_achievement_t**)a;
	const rc_client_achievement_t* achB = *(const rc_client_achievement_t**)b;
	// Lower display order first
	return (int)achA->id - (int)achB->id;  // ID is a reasonable proxy for display order
}

static int ach_compare_display_last(const void* a, const void* b) {
	return -ach_compare_display_first(a, b);
}

static int ach_compare_won_by_most(const void* a, const void* b) {
	const rc_client_achievement_t* achA = *(const rc_client_achievement_t**)a;
	const rc_client_achievement_t* achB = *(const rc_client_achievement_t**)b;
	// Higher rarity (more common) first
	if (achA->rarity != achB->rarity) return (achB->rarity - achA->rarity) > 0 ? 1 : -1;
	return 0;
}

static int ach_compare_won_by_least(const void* a, const void* b) {
	return -ach_compare_won_by_most(a, b);
}

static int ach_compare_points_most(const void* a, const void* b) {
	const rc_client_achievement_t* achA = *(const rc_client_achievement_t**)a;
	const rc_client_achievement_t* achB = *(const rc_client_achievement_t**)b;
	return (int)achB->points - (int)achA->points;
}

static int ach_compare_points_least(const void* a, const void* b) {
	return -ach_compare_points_most(a, b);
}

static int ach_compare_title_az(const void* a, const void* b) {
	const rc_client_achievement_t* achA = *(const rc_client_achievement_t**)a;
	const rc_client_achievement_t* achB = *(const rc_client_achievement_t**)b;
	return strcmp(achA->title, achB->title);
}

static int ach_compare_title_za(const void* a, const void* b) {
	return -ach_compare_title_az(a, b);
}

static int ach_compare_type_asc(const void* a, const void* b) {
	const rc_client_achievement_t* achA = *(const rc_client_achievement_t**)a;
	const rc_client_achievement_t* achB = *(const rc_client_achievement_t**)b;
	return (int)achA->type - (int)achB->type;
}

static int ach_compare_type_desc(const void* a, const void* b) {
	return -ach_compare_type_asc(a, b);
}

static void ach_sort_achievements(const rc_client_achievement_t** achievements, int count) {
	int sort_order = CFG_getRAAchievementSortOrder();
	int (*compare)(const void*, const void*) = NULL;
	
	switch (sort_order) {
		case RA_SORT_UNLOCKED_FIRST: compare = ach_compare_unlocked_first; break;
		case RA_SORT_DISPLAY_ORDER_FIRST: compare = ach_compare_display_first; break;
		case RA_SORT_DISPLAY_ORDER_LAST: compare = ach_compare_display_last; break;
		case RA_SORT_WON_BY_MOST: compare = ach_compare_won_by_most; break;
		case RA_SORT_WON_BY_LEAST: compare = ach_compare_won_by_least; break;
		case RA_SORT_POINTS_MOST: compare = ach_compare_points_most; break;
		case RA_SORT_POINTS_LEAST: compare = ach_compare_points_least; break;
		case RA_SORT_TITLE_AZ: compare = ach_compare_title_az; break;
		case RA_SORT_TITLE_ZA: compare = ach_compare_title_za; break;
		case RA_SORT_TYPE_ASC: compare = ach_compare_type_asc; break;
		case RA_SORT_TYPE_DESC: compare = ach_compare_type_desc; break;
		default: compare = ach_compare_unlocked_first; break;
	}
	
	if (compare && count > 1) {
		qsort((void*)achievements, count, sizeof(rc_client_achievement_t*), compare);
	}
}

static void Neo_achievement_row(SDL_Surface* dst, SDL_Rect r,
	const rc_client_achievement_t* ach, bool selected, int text_alpha) {
	bool is_muted = RA_isAchievementMuted(ach->id);
	bool is_offline_pending = RA_isAchievementOfflinePending(ach->id);
	bool is_challenge = ach->bucket == RC_CLIENT_ACHIEVEMENT_BUCKET_ACTIVE_CHALLENGE;
	int pad = SCALE1(10);
	int badge_size = SCALE1(14);
	int icon_gap = SCALE1(5);

	if (selected) {
		NEO_card(dst, r, NEO_color(NEO_ROLE_SELECT),
			MAX(3, SCALE1(1)), MAX(5, SCALE1(2)));
	}

	uint32_t icon_color = NEO_color(selected ? NEO_ACCENT_INK : NEO_INK_SOFT);
	int x = r.x + pad;
	SDL_Surface* badge = RA_Badges_get(ach->badge_name, !ach->unlocked);
	if (badge) {
		SDL_Rect src = {0, 0, badge->w, badge->h};
		SDL_Rect badge_dst = {x, r.y + (r.h - badge_size) / 2, badge_size, badge_size};
		SDL_BlitScaled(badge, &src, dst, &badge_dst);
		x += badge_size + SCALE1(6);
	}

	if (is_muted) {
		SDL_Rect ir; GFX_assetRect(ASSET_VOLUME_MUTE, &ir);
		GFX_blitAssetColor(ASSET_VOLUME_MUTE, NULL, dst,
			&(SDL_Rect){x, r.y + (r.h - ir.h) / 2}, icon_color);
		x += ir.w + icon_gap;
	}
	if (is_offline_pending) {
		SDL_Rect ir; GFX_assetRect(ASSET_WIFI_OFF, &ir);
		GFX_blitAssetColor(ASSET_WIFI_OFF, NULL, dst,
			&(SDL_Rect){x, r.y + (r.h - ir.h) / 2}, icon_color);
		x += ir.w + icon_gap;
	}
	if (is_challenge) {
		SDL_Rect ir; GFX_assetRect(ASSET_TROPHY, &ir);
		GFX_blitAssetColor(ASSET_TROPHY, NULL, dst,
			&(SDL_Rect){x, r.y + (r.h - ir.h) / 2}, icon_color);
		x += ir.w + icon_gap;
	}

	const char* arrow = ">";
	int arrow_w = NEO_text_width(font.neoBold, arrow);
	int title_w = r.x + r.w - pad - arrow_w - SCALE1(10) - x;
	if (title_w < SCALE1(30)) title_w = SCALE1(30);
	char fitted[256];
	GFX_truncateText(font.neo, ach->title, fitted, title_w, 0);
	Neo_text_alpha(dst, selected ? font.neoBold : font.neo, fitted,
		x, r.y + (r.h - TTF_FontHeight(font.neo)) / 2, title_w,
		NEO_color(selected ? NEO_ACCENT_INK : NEO_INK), -1, text_alpha);
	Neo_text_alpha(dst, font.neoBold, arrow,
		r.x + r.w - pad - arrow_w,
		r.y + (r.h - TTF_FontHeight(font.neoBold)) / 2,
		arrow_w, NEO_color(selected ? NEO_ACCENT_INK : NEO_INK_SOFT), 1, text_alpha);
}

static int OptionAchievements_showDetail(MenuList* list, int i) {
	if (!ach_menu_achievements || i < 0 || i >= ach_menu_count) {
		return MENU_CALLBACK_NOP;
	}
	
	const rc_client_achievement_t* ach = ach_menu_achievements[i];
	if (!ach || !ach->title) {
		return MENU_CALLBACK_NOP;
	}
	
	GFX_setMode(MODE_MAIN);
	int dirty = 1;
	int show_detail = 1;
	
	while (show_detail) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) {
			quit = 1;
			break;
		}
		
		// Check for input
		if (PAD_justPressed(BTN_B)) {
			show_detail = 0;
		} else if (PAD_justPressed(BTN_X)) {
			// Toggle mute for this achievement
			RA_toggleAchievementMute(ach->id);
			dirty = 1;
		} else if (PAD_justPressed(BTN_LEFT) || PAD_justRepeated(BTN_LEFT)) {
			// Navigate to previous achievement (with wrap-around)
			i = (i - 1 + ach_menu_count) % ach_menu_count;
			ach = ach_menu_achievements[i];
			dirty = 1;
		} else if (PAD_justPressed(BTN_RIGHT) || PAD_justRepeated(BTN_RIGHT)) {
			// Navigate to next achievement (with wrap-around)
			i = (i + 1) % ach_menu_count;
			ach = ach_menu_achievements[i];
			dirty = 1;
		}
		
		PWR_update(&dirty, NULL, Menu_beforeSleep, Menu_afterSleep);
		
		if (dirty) {
			bool is_muted = RA_isAchievementMuted(ach->id);
			bool is_offline_pending = RA_isAchievementOfflinePending(ach->id);

			GFX_clear(screen);
			Neo_menu_fill(screen);
			Neo_status_header(screen, "PAUSED", "ACHIEVEMENT", 0);

			int card_x = SCALE1(PADDING);
			int card_y = NEO_LIST_TOP;
			int card_w = screen->w - SCALE1(PADDING * 2);
			int card_h = screen->h - card_y - NEO_HINT_H - SCALE1(PADDING * 2);
			int pad = SCALE1(14);
			NEO_card(screen, (SDL_Rect){card_x, card_y, card_w, card_h},
				NEO_color(NEO_PAPER), MAX(3, SCALE1(1)), MAX(5, SCALE1(2)));

			int y = card_y + pad;
			int badge_size = SCALE1(22);
			SDL_Surface* badge = RA_Badges_get(ach->badge_name, !ach->unlocked);
			if (badge) {
				SDL_Rect src = {0, 0, badge->w, badge->h};
				SDL_Rect dst = {(screen->w - badge_size) / 2, y, badge_size, badge_size};
				SDL_BlitScaled(badge, &src, screen, &dst);
				y += badge_size + SCALE1(8);
			}

			y = GFX_blitWrappedText(font.neoBold, ach->title, card_w - pad * 2, 2,
				NEO_sdl_color(NEO_INK), screen, y);
			y += SCALE1(4);
			y = GFX_blitWrappedText(font.neoSmall, ach->description, card_w - pad * 2, 4,
				NEO_sdl_color(NEO_INK_SOFT), screen, y);
			y += SCALE1(8);

			char meta[128];
			snprintf(meta, sizeof(meta), "%u %s", ach->points, ach->points == 1 ? "point" : "points");
			Neo_center_text(screen, font.label, meta, y, NEO_color(NEO_INK_SOFT));
			y += TTF_FontHeight(font.label) + SCALE1(2);

			if (ach->unlocked && ach->unlock_time > 0) {
				struct tm* tm_info = localtime(&ach->unlock_time);
				char time_buf[64];
				strftime(time_buf, sizeof(time_buf), "Unlocked %B %d %Y, %I:%M%p", tm_info);
				Neo_center_text(screen, font.label, time_buf, y, NEO_color(NEO_INK_SOFT));
				y += TTF_FontHeight(font.label) + SCALE1(2);
			}
			else if (ach->measured_progress[0]) {
				snprintf(meta, sizeof(meta), "Progress: %s", ach->measured_progress);
				Neo_center_text(screen, font.label, meta, y, NEO_color(NEO_INK_SOFT));
				y += TTF_FontHeight(font.label) + SCALE1(2);
			}

			if (ach->rarity > 0) {
				snprintf(meta, sizeof(meta), "%.2f%% unlock rate", ach->rarity);
				Neo_center_text(screen, font.label, meta, y, NEO_color(NEO_INK_SOFT));
				y += TTF_FontHeight(font.label) + SCALE1(2);
			}

			const char* type_str = NULL;
			switch (ach->type) {
				case RC_CLIENT_ACHIEVEMENT_TYPE_MISSABLE: type_str = "Missable"; break;
				case RC_CLIENT_ACHIEVEMENT_TYPE_PROGRESSION: type_str = "Progression"; break;
				case RC_CLIENT_ACHIEVEMENT_TYPE_WIN: type_str = "Win Condition"; break;
				default: break;
			}
			if (type_str) {
				Neo_center_text(screen, font.label, type_str, y, NEO_color(NEO_INK_SOFT));
				y += TTF_FontHeight(font.label) + SCALE1(2);
			}

			if (is_offline_pending) {
				Neo_center_text(screen, font.label, "Unlocked offline - pending sync", y, NEO_color(NEO_INK_SOFT));
				y += TTF_FontHeight(font.label) + SCALE1(2);
			}
			if (is_muted) {
				Neo_center_text(screen, font.label, "Muted - progress notifications silenced", y, NEO_color(NEO_INK_SOFT));
			}

			char* hints[] = {"X", is_muted ? "UNMUTE" : "MUTE", "B", "BACK", NULL};
			NEO_blitButtonGroup(hints, 0, screen, 1);
			GFX_flip(screen);
			dirty = 0;
		}

		hdmimon();
	}
	
	GFX_setMode(MODE_MENU);
	// Return the current index so caller can update selection
	return i;
}

static int OptionAchievements_openMenu(MenuList* list, int i) {
	if (!RA_isGameLoaded()) {
		Menu_message("No achievements found for this game.\n\nThis ROM may need a compatibility patch\nor may not be a supported version.\n\nVisit retroachievements.org to check\nsupported game files.", (char*[]){"B","BACK", NULL});
		return MENU_CALLBACK_NOP;
	}

	uint32_t unlocked, total;
	RA_getAchievementSummary(&unlocked, &total);

	if (total == 0) {
		Menu_message("No achievements available for this game.\n\nThis game may not have achievements yet.\n\nVisit retroachievements.org for details.", (char*[]){"B","BACK", NULL});
		return MENU_CALLBACK_NOP;
	}

	// Clean up any previous achievement list
	if (ach_menu_list) {
		RA_destroyAchievementList(ach_menu_list);
		ach_menu_list = NULL;
	}
	if (ach_menu_achievements) {
		free(ach_menu_achievements);
		ach_menu_achievements = NULL;
	}
	ach_menu_count = 0;

	// Group by progress so rcheevos surfaces a separate ACTIVE_CHALLENGE bucket
	// (achievements whose trigger is currently primed). We pin those to the top.
	ach_menu_list = (const rc_client_achievement_list_t*)RA_createAchievementList(
		RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_PROGRESS);

	if (!ach_menu_list) {
		Menu_message("Failed to load achievements", (char*[]){"B","BACK", NULL});
		return MENU_CALLBACK_NOP;
	}

	// Count total achievements across all buckets and build flattened array
	int total_achievements = 0;
	for (uint32_t b = 0; b < ach_menu_list->num_buckets; b++) {
		total_achievements += ach_menu_list->buckets[b].num_achievements;
	}

	if (total_achievements == 0) {
		RA_destroyAchievementList(ach_menu_list);
		ach_menu_list = NULL;
		// This can happen with unsupported game versions where pseudo-achievements
		// are counted in the summary but not available in the achievement list
		Menu_message("Achievement list not available", (char*[]){"B","BACK", NULL});
		return MENU_CALLBACK_NOP;
	}

	// Create flattened array of all achievement pointers.
	// Two passes so active challenges stay pinned at the top:
	//   1. ACTIVE_CHALLENGE bucket entries, in rcheevos' natural order (no sort)
	//   2. everything else
	// Only the second pass is sorted by the user's chosen order, so the pinned
	// challenges remain at the top regardless of sort.
	const rc_client_achievement_t** all_achievements = calloc(total_achievements, sizeof(rc_client_achievement_t*));
	int idx = 0;

	// Pass 1: pinned active challenges
	for (uint32_t b = 0; b < ach_menu_list->num_buckets && idx < total_achievements; b++) {
		const rc_client_achievement_bucket_t* bucket = &ach_menu_list->buckets[b];
		if (bucket->bucket_type != RC_CLIENT_ACHIEVEMENT_BUCKET_ACTIVE_CHALLENGE) continue;
		for (uint32_t a = 0; a < bucket->num_achievements && idx < total_achievements; a++) {
			all_achievements[idx++] = bucket->achievements[a];
		}
	}
	int challenge_pin_count = idx;

	// Pass 2: all other buckets
	for (uint32_t b = 0; b < ach_menu_list->num_buckets && idx < total_achievements; b++) {
		const rc_client_achievement_bucket_t* bucket = &ach_menu_list->buckets[b];
		if (bucket->bucket_type == RC_CLIENT_ACHIEVEMENT_BUCKET_ACTIVE_CHALLENGE) continue;
		for (uint32_t a = 0; a < bucket->num_achievements && idx < total_achievements; a++) {
			all_achievements[idx++] = bucket->achievements[a];
		}
	}

	// Sort only the non-pinned tail according to settings
	ach_sort_achievements(all_achievements + challenge_pin_count,
	                      total_achievements - challenge_pin_count);

	// Custom menu loop with X (mute) and Y (filter) support
	int dirty = 1;
	int redraw = 1;
	int filter_dirty = 1;  // Rebuild filtered list when this is set
	int show_menu = 1;
	int selected = 0;
	int start = 0;
	SDL_Surface* chrome = NULL;
	Menu_motion_reset();
	int max_visible = (screen->h - NEO_LIST_TOP - NEO_HINT_H - SCALE1(PADDING) - SCALE1(24)) / NEO_ROW_H;
	if (max_visible < 3) max_visible = 3;
	
	// Allocate filtered array once (max size = all achievements)
	const rc_client_achievement_t** filtered = calloc(total_achievements, sizeof(rc_client_achievement_t*));
	int filtered_count = 0;
	
	// Hide "Unknown Emulator" warning (ID 101000001) when hardcore mode is disabled.
	// Show it when enabled so users understand why they only get softcore unlocks.
	// Note: We intentionally show "Unsupported Game Version" so users know to find a supported ROM.
	bool hide_unknown_emulator = !CFG_getRAHardcoreMode();

	while (show_menu) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) {
			quit = 1;
			break;
		}

		// Rebuild filtered list only when filter changes
		if (filter_dirty) {
			filtered_count = 0;
			for (int j = 0; j < total_achievements; j++) {
				// Skip "Unknown Emulator" warning when hardcore mode is disabled
				if (hide_unknown_emulator && all_achievements[j]->id == 101000001) {
					continue;
				}
				if (!ach_filter_locked_only || !all_achievements[j]->unlocked) {
					filtered[filtered_count++] = all_achievements[j];
				}
			}

			if (filtered_count == 0) {
				if (ach_filter_locked_only) {
					// No locked achievements when filter is on - revert filter
					ach_filter_locked_only = false;
					continue;  // Will rebuild with filter off
				}
				// No achievements at all after filtering - exit menu
				if (chrome) SDL_FreeSurface(chrome);
				free(all_achievements);
				free(filtered);
				RA_destroyAchievementList(ach_menu_list);
				ach_menu_list = NULL;
				ach_menu_achievements = NULL;
				ach_menu_count = 0;
				Menu_message("No achievements found", (char*[]){"B","BACK", NULL});
				return MENU_CALLBACK_NOP;
			}

			// Store for detail view
			ach_menu_achievements = filtered;
			ach_menu_count = filtered_count;

			// Reset scroll position when filter changes
			if (selected >= filtered_count) selected = filtered_count - 1;
			if (selected < 0) selected = 0;
			start = 0;

			filter_dirty = 0;
			dirty = 1;
		}

		int end = MIN(start + max_visible, filtered_count);

		if (PAD_justRepeated(BTN_UP)) {
			selected--;
			if (selected < 0)
				selected = filtered_count - 1;
			Menu_motion_begin(0, -1);
			dirty = 1;
		} else if (PAD_justRepeated(BTN_DOWN)) {
			selected++;
			if (selected >= filtered_count)
				selected = 0;
			Menu_motion_begin(0, 1);
			dirty = 1;
		} else if (PAD_justRepeated(BTN_LEFT)) {
			// Page up (move up by max_visible items)
			selected -= max_visible;
			if (selected < 0)
				selected = 0;
			Menu_motion_begin(0, -1);
			dirty = 1;
		} else if (PAD_justRepeated(BTN_RIGHT)) {
			// Page down (move down by max_visible items)
			selected += max_visible;
			if (selected >= filtered_count)
				selected = filtered_count - 1;
			Menu_motion_begin(0, 1);
			dirty = 1;
		} else if (PAD_justPressed(BTN_B)) {
			show_menu = 0;
		} else if (PAD_justPressed(BTN_A)) {
			// Show detail view (returns updated index after navigation)
			selected = OptionAchievements_showDetail(NULL, selected);
			dirty = 1;
		} else if (PAD_justPressed(BTN_X)) {
			// Toggle mute for selected achievement
			if (filtered_count > 0) {
				const rc_client_achievement_t* ach = filtered[selected];
				RA_toggleAchievementMute(ach->id);
				dirty = 1;
			}
		} else if (PAD_justPressed(BTN_Y)) {
			// Toggle filter: All <-> Locked Only
			ach_filter_locked_only = !ach_filter_locked_only;
			selected = 0;
			start = 0;
			filter_dirty = 1;
		}

		if (filtered_count > 0) {
			if (selected < 0) selected = 0;
			if (selected >= filtered_count) selected = filtered_count - 1;
			start = NEO_list_scroll_start(selected, start, filtered_count, max_visible);
			end = MIN(start + max_visible, filtered_count);
		} else {
			selected = 0;
			start = 0;
			end = 0;
		}

		int list_x = SCALE1(PADDING);
		int list_w = screen->w - SCALE1(PADDING * 2);
		int row_h = NEO_ROW_H;
		int selected_row = selected - start;

		if (dirty || redraw || !Menu_surface_matches(chrome, screen)) {
			if (dirty || !Menu_surface_matches(chrome, screen)) {
				end = MIN(start + max_visible, filtered_count);
				if (chrome && !Menu_surface_matches(chrome, screen)) {
					SDL_FreeSurface(chrome);
					chrome = NULL;
				}
				if (!chrome) chrome = Menu_create_surface(screen);
				SDL_Surface* target = chrome ? chrome : screen;

				Neo_menu_fill(target);
				char kicker[64];
				snprintf(kicker, sizeof(kicker), "%u/%u UNLOCKED", unlocked, total);
				Neo_status_header(target, kicker, "ACHIEVEMENTS", 0);

				for (int j = start, row = 0; j < end && j < filtered_count; j++, row++) {
					if (row == selected_row) continue;
					Neo_achievement_row(target,
						(SDL_Rect){list_x, NEO_LIST_TOP + row * row_h, list_w, row_h},
						filtered[j], false, 255);
				}

				int selected_muted = (filtered_count > 0) ? RA_isAchievementMuted(filtered[selected]->id) : 0;
				NEO_blitButtonGroup((char*[]){"Y", ach_filter_locked_only ? "SHOW ALL" : "SHOW LOCKED", NULL}, 0, target, 0);
				NEO_blitButtonGroup((char*[]){"X", selected_muted ? "UNMUTE" : "MUTE", "B", "BACK", NULL}, 1, target, 1);
				dirty = 0;
			}

			if (chrome) SDL_BlitSurface(chrome, NULL, screen, NULL);

			int dx = 0, dy = 0;
			Menu_motion_offset(&dx, &dy);
			int alpha = (int)(Menu_motion_text_mix() * 255.0f + 0.5f);
			Neo_achievement_row(screen,
				(SDL_Rect){list_x + dx, NEO_LIST_TOP + selected_row * row_h + dy, list_w, row_h},
				filtered[selected], true, alpha);

			Menu_present(screen);
			redraw = Menu_motion_active();
		} else {
			redraw = 0;
			GFX_delay();
		}
	}

	// Cleanup
	if (chrome) SDL_FreeSurface(chrome);
	free(all_achievements);
	free(filtered);  // This was assigned to ach_menu_achievements
	ach_menu_achievements = NULL;
	ach_menu_count = 0;
	if (ach_menu_list) {
		RA_destroyAchievementList(ach_menu_list);
		ach_menu_list = NULL;
	}

	return MENU_CALLBACK_NOP;
}

static MenuList options_menu = {
	.type = MENU_LIST,
	.items = (MenuItem[]) {
		{"Frontend", "NextUI (" BUILD_DATE " " BUILD_HASH ")",.on_confirm=OptionFrontend_openMenu},
		{"Emulator",.on_confirm=OptionEmulator_openMenu},
		{"Shaders",.on_confirm=OptionShaders_openMenu},
		{"Cheats",.on_confirm=OptionCheats_openMenu},
		{"Controls",.on_confirm=OptionControls_openMenu},
		{"Shortcuts",.on_confirm=OptionShortcuts_openMenu},
		{"Achievements",.on_confirm=OptionAchievements_openMenu},
		{"Save Changes",.on_confirm=OptionSaveChanges_openMenu},
		{NULL},
		{NULL},
	}
};

// Track the index of Save Changes menu item (changes based on RA visibility)
static int save_changes_index = 7;

// Update options menu visibility based on RA enable state
static void Options_updateVisibility(void) {
	if (CFG_getRAEnable()) {
		// RA enabled: show Achievements at index 6, Save Changes at index 7
		options_menu.items[6].name = "Achievements";
		options_menu.items[6].on_confirm = OptionAchievements_openMenu;
		options_menu.items[7].name = "Save Changes";
		options_menu.items[7].on_confirm = OptionSaveChanges_openMenu;
		save_changes_index = 7;
	} else {
		// RA disabled: hide Achievements, move Save Changes to index 6
		options_menu.items[6].name = "Save Changes";
		options_menu.items[6].desc = NULL;
		options_menu.items[6].on_confirm = OptionSaveChanges_openMenu;
		options_menu.items[7].name = NULL;
		options_menu.items[7].on_confirm = NULL;
		save_changes_index = 6;
	}
}

void OptionSaveChanges_updateDesc(void) {
	options_menu.items[save_changes_index].desc = getSaveDesc();
}

// Update the Achievements menu item to show count (only when RA enabled)
static char ach_desc_buffer[64] = {0};
void OptionAchievements_updateDesc(void) {
	if (!CFG_getRAEnable()) return;
	
	if (RA_isGameLoaded()) {
		uint32_t unlocked, total;
		RA_getAchievementSummary(&unlocked, &total);
		if (total > 0) {
			snprintf(ach_desc_buffer, sizeof(ach_desc_buffer), "%u / %u unlocked", unlocked, total);
			options_menu.items[6].desc = ach_desc_buffer;
			return;
		}
	}
	options_menu.items[6].desc = NULL;
}

#define OPTION_PADDING 8
bool getAlias(char* path, char* alias) {
	bool is_alias = false;
	// LOG_info("alias path: %s\n", path);
	char* tmp;
	char map_path[256];
	strcpy(map_path, path);
	tmp = strrchr(map_path, '/');
	if (tmp) {
		tmp += 1;
		strcpy(tmp, "map.txt");
		// LOG_info("map_path: %s\n", map_path);
	}
	char* file_name = strrchr(path,'/');
	if (file_name) file_name += 1;
	// LOG_info("file_name: %s\n", file_name);
	
	if (exists(map_path)) {
		FILE* file = fopen(map_path, "r");
		if (file) {
			char line[256];
			while (fgets(line,256,file)!=NULL) {
				normalizeNewline(line);
				trimTrailingNewlines(line);
				if (strlen(line)==0) continue; // skip empty lines
			
				tmp = strchr(line,'\t');
				if (tmp) {
					tmp[0] = '\0';
					char* key = line;
					char* value = tmp+1;
					if (exactMatch(file_name,key)) {
						strcpy(alias, value);
						is_alias = true;
						break;
					}
				}
			}
			fclose(file);
		}
	}
	return is_alias;
}

static const char* Menu_option_value(MenuItem* item, bool selected, int await_input) {
	if (await_input && selected) return "PRESS BUTTON";
	if (item->values && item->value >= 0) {
		int value_count = 0;
		while (item->values[value_count]) value_count++;
		if (item->value < value_count) return item->values[item->value];
	}
	else if (item->submenu || item->on_confirm) {
		return ">";
	}
	return NULL;
}

int Menu_options(MenuList* list) {
	MenuItem* items = list->items;
	int type = list->type;

	int dirty = 1;
	int redraw = 1;
	int show_options = 1;
	int show_settings = 0;
	int await_input = 0;
	SDL_Surface* chrome = NULL;
	Menu_motion_reset();

	// dependent on option list offset top and bottom, eg. the gray triangles
	int max_visible_options = (screen->h - NEO_LIST_TOP - NEO_HINT_H - SCALE1(PADDING) - SCALE1(24)) / NEO_ROW_H;
	if (max_visible_options < 3) max_visible_options = 3;
	
	int count;
	for (count=0; items[count].name; count++);
	int selected = 0;
	int start = 0;
	int end = MIN(count,max_visible_options);
	
	OptionSaveChanges_updateDesc();
	OptionAchievements_updateDesc();
	
	int defer_menu = false;
	while (show_options) {
		if (await_input) {
			defer_menu = true;
			list->on_confirm(list, selected);
			
			selected += 1;
			if (selected>=count)
				selected = 0;
			Menu_motion_begin(0, 1);
			dirty = 1;
			await_input = false;
		}
		
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) {
			quit = 1;
			break;
		}
		if (PAD_justRepeated(BTN_UP)) {
			selected -= 1;
			if (selected<0)
				selected = count - 1;
			Menu_motion_begin(0, -1);
			dirty = 1;
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			selected += 1;
			if (selected>=count)
				selected = 0;
			Menu_motion_begin(0, 1);
			dirty = 1;
		}
		else {
			MenuItem* item = &items[selected];
			if (item->values && item->values!=button_labels) { // not an input binding
				if (PAD_justRepeated(BTN_LEFT)) {
					if (item->value>0) item->value -= 1;
					else {
						int j;
						for (j=0; item->values[j]; j++);
						item->value = j - 1;
					}
				
					if (item->on_change) item->on_change(list, selected);
					else if (list->on_change) list->on_change(list, selected);
				
					Menu_motion_begin(-1, 0);
					dirty = 1;
				}
				else if (PAD_justRepeated(BTN_RIGHT)) {
					// first check if its not out of bounds already
					int i = 0;
					while (item->values[i]) i++; 
					if (item->value >= i) item->value = 0;
				
					if (item->values[item->value+1]) item->value += 1;
					else item->value = 0;
				
					if (item->on_change) item->on_change(list, selected);
					else if (list->on_change) list->on_change(list, selected);
				
					Menu_motion_begin(1, 0);
					dirty = 1;
				}
			}
		}
		
		// uint32_t now = SDL_GetTicks();
		if (PAD_justPressed(BTN_B)) { // || PAD_tappedMenu(now)
			show_options = 0;
		}
		else if (PAD_justPressed(BTN_A)) {
			MenuItem* item = &items[selected];
			int result = MENU_CALLBACK_NOP;
			if (item->on_confirm) result = item->on_confirm(list, selected); // item-specific action, eg. Save for all games
			else if (item->submenu) { // drill down, eg. main options menu
				if (CFG_getMenuTransitions()) {
					GFX_beginSpringTransition();
					menu_pending_transition = 1;
				}
				result = Menu_options(item->submenu);
				if (CFG_getMenuTransitions()) {
					GFX_beginSpringTransition();
					menu_pending_transition = -1;
				}
			}
			// TODO: is there a way to defer on_confirm for MENU_INPUT so we can clear the currently set value to indicate it is awaiting input? 
			// eg. set a flag to call on_confirm at the beginning of the next frame?
			else if (list->on_confirm) {
				if (item->values==button_labels) await_input = 1; // button binding
				else result = list->on_confirm(list, selected); // list-specific action, eg. show item detail view or input binding
			}
			if (result==MENU_CALLBACK_EXIT) show_options = 0;
			else {
				if (result==MENU_CALLBACK_NEXT_ITEM) {
					// copied from PAD_justRepeated(BTN_DOWN) above
					selected += 1;
					if (selected>=count)
						selected = 0;
					Menu_motion_begin(0, 1);
				}
				dirty = 1;
			}
		}
		else if (type==MENU_INPUT) {
			if (PAD_justPressed(BTN_X)) {
				MenuItem* item = &items[selected];
				item->value = 0;
				
				if (item->on_change) item->on_change(list, selected);
				else if (list->on_change) list->on_change(list, selected);
				
				// copied from PAD_justRepeated(BTN_DOWN) above
				selected += 1;
				if (selected>=count)
					selected = 0;
				Menu_motion_begin(0, 1);
				dirty = 1;
			}
		}
		
		if (count > 0) {
			if (selected < 0) selected = 0;
			if (selected >= count) selected = count - 1;
			start = NEO_list_scroll_start(selected, start, count, max_visible_options);
			end = MIN(count, start + max_visible_options);
		}
		
		if (!defer_menu) PWR_update(&dirty, &show_settings, Menu_beforeSleep, Menu_afterSleep);
		
		if (defer_menu && PAD_justReleased(BTN_MENU)) defer_menu = false;
		
		int list_x = SCALE1(PADDING);
		int list_w = screen->w - SCALE1(PADDING * 2);
		int row_h = NEO_ROW_H;
		int selected_row = selected - start;

		if (dirty || redraw || !Menu_surface_matches(chrome, screen)) {
			if (dirty || !Menu_surface_matches(chrome, screen)) {
				if (chrome && !Menu_surface_matches(chrome, screen)) {
					SDL_FreeSurface(chrome);
					chrome = NULL;
				}
				if (!chrome) chrome = Menu_create_surface(screen);
				SDL_Surface* target = chrome ? chrome : screen;

				Neo_menu_fill(target);
				const char* menu_title = (list->category && list->category[0]) ? list->category : "OPTIONS";
				Neo_status_header(target, "PAUSED", menu_title, show_settings);

				if (show_settings && !GetHDMI()) NEO_blitHardwareHints(target, show_settings);
				else NEO_blitButtonGroup((char*[]){ BTN_SLEEP==BTN_POWER?"POWER":"MENU","SLEEP", NULL }, 0, target, 0);
				NEO_blitButtonGroup((char*[]){ "B","BACK", "A","SELECT", NULL }, 1, target, 1);

				char* desc = NULL;
				for (int i = start, j = 0; i < end; i++, j++) {
					MenuItem* item = &items[i];
					bool is_selected = (j == selected_row);
					if (is_selected) {
						if (item->desc) desc = item->desc;
						continue;
					}
					Neo_menu_row(target,
						(SDL_Rect){list_x, NEO_LIST_TOP + j * row_h, list_w, row_h},
						item->name, Menu_option_value(item, false, await_input), false, 255);
				}

				if (!desc && list->desc) desc = list->desc;
				if (desc) {
					int desc_y = target->h - SCALE1(PADDING) - NEO_HINT_H - TTF_FontHeight(font.neoSmall) - SCALE1(8);
					GFX_blitWrappedText(font.neoSmall, desc, target->w - SCALE1(PADDING * 2), 1,
						NEO_sdl_color(NEO_INK_SOFT), target, desc_y);
				}
				dirty = 0;
			}

			if (chrome) SDL_BlitSurface(chrome, NULL, screen, NULL);

			int dx = 0, dy = 0;
			Menu_motion_offset(&dx, &dy);
			int alpha = (int)(Menu_motion_text_mix() * 255.0f + 0.5f);
			MenuItem* selected_item = &items[selected];
			Neo_menu_row(screen,
				(SDL_Rect){list_x + dx, NEO_LIST_TOP + selected_row * row_h + dy, list_w, row_h},
				selected_item->name, Menu_option_value(selected_item, true, await_input), true, alpha);

			Menu_present(screen);
			redraw = Menu_motion_active();
		} else {
			redraw = 0;
			GFX_delay();
		}
		
		hdmimon();
	}
	
	// GFX_clearAll();
	// GFX_flip(screen);
	
	if (chrome) SDL_FreeSurface(chrome);
	return 0;
}

static void Menu_scale(SDL_Surface* src, SDL_Surface* dst) {
	// LOG_info("Menu_scale src: %ix%i dst: %ix%i\n", src->w,src->h,dst->w,dst->h);
	
	uint16_t* s = src->pixels;
	uint16_t* d = dst->pixels;
	
	int sw = src->w;
	int sh = src->h;
	int sp = src->pitch / FIXED_BPP;
	
	int dw = dst->w;
	int dh = dst->h;
	int dp = dst->pitch / FIXED_BPP;
	
	int rx = 0;
	int ry = 0;
	int rw = dw;
	int rh = dh;
	
	int scaling = screen_scaling;
	if (scaling==SCALE_CROPPED && DEVICE_WIDTH==HDMI_WIDTH) {
		scaling = SCALE_NATIVE;
	}
	if (scaling==SCALE_NATIVE) {
		// LOG_info("native\n");
		
		rx = renderer.dst_x;
		ry = renderer.dst_y;
		rw = renderer.src_w;
		rh = renderer.src_h;
		if (renderer.scale) {
			// LOG_info("scale: %i\n", renderer.scale);
			rw *= renderer.scale;
			rh *= renderer.scale;
		}
		else {
			// LOG_info("forced crop\n"); // eg. fc on nano, vb on smart
			rw -= renderer.src_x * 2;
			rh -= renderer.src_y * 2;
			sw = rw;
			sh = rh;
		}
		
		if (dw==DEVICE_WIDTH/2) {
			// LOG_info("halve\n");
			rx /= 2;
			ry /= 2;
			rw /= 2;
			rh /= 2;
		}
	}
	else if (scaling==SCALE_CROPPED) {
		// LOG_info("cropped\n");
		sw -= renderer.src_x * 2;
		sh -= renderer.src_y * 2;

		rx = renderer.dst_x;
		ry = renderer.dst_y;
		rw = sw * renderer.scale;
		rh = sh * renderer.scale;
		
		if (dw==DEVICE_WIDTH/2) {
			// LOG_info("halve\n");
			rx /= 2;
			ry /= 2;
			rw /= 2;
			rh /= 2;
		}
	}
	
	if (scaling==SCALE_ASPECT || rw>dw || rh>dh) {
		// LOG_info("aspect\n");
		double fixed_aspect_ratio = ((double)DEVICE_WIDTH) / DEVICE_HEIGHT;
		int core_aspect = core.aspect_ratio * 1000;
		int fixed_aspect = fixed_aspect_ratio * 1000;
		
		if (core_aspect>fixed_aspect) {
			// LOG_info("letterbox\n");
			rw = dw;
			rh = rw / core.aspect_ratio;
			rh += rh%2;
		}
		else if (core_aspect<fixed_aspect) {
			// LOG_info("pillarbox\n");
			rh = dh;
			rw = rh * core.aspect_ratio;
			rw += rw%2;
			rw = (rw/8)*8; // probably necessary here since we're not scaling by an integer
		}
		else {
			// LOG_info("perfect match\n");
			rw = dw;
			rh = dh;
		}
		
		rx = (dw - rw) / 2;
		ry = (dh - rh) / 2;
	}
	
	// LOG_info("Menu_scale (r): %i,%i %ix%i\n",rx,ry,rw,rh);
	// LOG_info("offset: %i,%i\n", renderer.src_x, renderer.src_y);

	// dumb nearest neighbor scaling
	int mx = (sw << 16) / rw;
	int my = (sh << 16) / rh;
	int ox = (renderer.src_x << 16);
	int sx = ox;
	int sy = (renderer.src_y << 16);
	int lr = -1;
	int sr = 0;
	int dr = ry * dp;
	int cp = dp * FIXED_BPP;
	
	// LOG_info("Menu_scale (s): %i,%i %ix%i\n",sx,sy,sw,sh);
	// LOG_info("mx:%i my:%i sx>>16:%i sy>>16:%i\n",mx,my,((sx+mx) >> 16),((sy+my) >> 16));

	for (int dy=0; dy<rh; dy++) {
		sx = ox;
		sr = (sy >> 16) * sp;
		if (sr==lr) {
			memcpy(d+dr,d+dr-dp,cp);
		}
		else {
	        for (int dx=0; dx<rw; dx++) {
	            d[dr + rx + dx] = s[sr + (sx >> 16)];
				sx += mx;
	        }
		}
		lr = sr;
		sy += my;
		dr += dp;
    }
	
	// LOG_info("successful\n");
}

void Menu_initState(void) {
	if (exists(menu.slot_path)) menu.slot = getInt(menu.slot_path);
	if (menu.slot==8) menu.slot = 0;
	
	menu.save_exists = 0;
	menu.preview_exists = 0;
}
static void Menu_updateState(void) {
	// LOG_info("Menu_updateState\n");

	int last_slot = state_slot;
	state_slot = menu.slot;

	char save_path[256];
	State_getPath(save_path);

	state_slot = last_slot;

	// always sanitized/outer name, to keep main UI from having to inspect archives
	sprintf(menu.bmp_path, "%s/%s.%d.bmp", menu.minui_dir, game.name, menu.slot);
	sprintf(menu.txt_path, "%s/%s.%d.txt", menu.minui_dir, game.name, menu.slot);
	
	menu.save_exists = exists(save_path);
	menu.preview_exists = menu.save_exists && exists(menu.bmp_path);

	// LOG_info("save_path: %s (%i)\n", save_path, menu.save_exists);
	// LOG_info("bmp_path: %s txt_path: %s (%i)\n", menu.bmp_path, menu.txt_path, menu.preview_exists);
}

typedef struct {
    char* pixels;
    char* path;
	int w;
	int h;
} SaveImageArgs;

int save_screenshot_thread(void* data) {

    SaveImageArgs* args = (SaveImageArgs*)data;
	SDL_Surface* rawSurface = SDL_CreateRGBSurfaceWithFormatFrom(
		args->pixels, args->w, args->h, 32, args->w * 4, SDL_PIXELFORMAT_ABGR8888
	);
	SDL_Surface* converted = SDL_ConvertSurfaceFormat(rawSurface, SDL_PIXELFORMAT_ARGB8888, 0);
	SDL_FreeSurface(rawSurface);

    SDL_RWops* rw = SDL_RWFromFile(args->path, "wb");
    if (!rw) {
        SDL_Log("Failed to open file for writing: %s", SDL_GetError());
    } else {
        if (IMG_SavePNG_RW(converted, rw, 1) != 0) {
            SDL_Log("Failed to save PNG: %s", SDL_GetError());
        }
    }
	LOG_info("saved screenshot\n");
	SDL_FreeSurface(converted);
    free(args->path);
    free(args->pixels);
    free(args);
    return 0;
}
SDL_Thread* screenshotsavethread;
void Menu_screenshot(void) {
	LOG_info("Menu_screenshot\n");

	char rom_name[256];
	getDisplayName(game.alt_name, rom_name);
	getAlias(game.path, rom_name);

	time_t now = time(NULL);
	struct tm *t = localtime(&now);
	char buffer[100];
	strftime(buffer, sizeof(buffer), "%Y-%m-%d-%H-%M-%S", t);

	// make sure this actually exists
	mkdir(SDCARD_PATH "/Screenshots", 0755);

	char png_path[256];
	sprintf(png_path, SDCARD_PATH "/Screenshots/%s.%s.png", rom_name, buffer);
	int cw, ch;
	unsigned char* pixels = GFX_GL_screenCapture(&cw, &ch);
	SaveImageArgs* args = malloc(sizeof(SaveImageArgs));
	args->pixels = pixels;
	args->w = cw;
	args->h = ch;
	args->path = SDL_strdup(png_path);
	SDL_WaitThread(screenshotsavethread, NULL);
	screenshotsavethread = SDL_CreateThread(save_screenshot_thread, "SaveScreenshotThread", args);
	
	// Show notification if enabled
	if (CFG_getNotifyScreenshot()) {
		Notification_push(NOTIFICATION_SETTING, "Screenshot saved", NULL);
	}
}
void Menu_saveState(void) {
	// LOG_info("Menu_saveState\n");
	Menu_updateState();
	
	if (menu.total_discs) {
		char* disc_path = menu.disc_paths[menu.disc];
		putFile(menu.txt_path, disc_path + strlen(menu.base_path));
	}
	
	// if already in menu use menu.bitmap instead for saving screenshots otherwise create new one on the fly
	if (newScreenshot) {
		int cw, ch;
		unsigned char* pixels = GFX_GL_screenCapture(&cw, &ch);
		SaveImageArgs* args = malloc(sizeof(SaveImageArgs));
		args->pixels = pixels;
		args->w = cw;
		args->h = ch;
		args->path = SDL_strdup(menu.bmp_path); 
		SDL_WaitThread(screenshotsavethread, NULL);
		screenshotsavethread = SDL_CreateThread(save_screenshot_thread, "SaveScreenshotThread", args);
		newScreenshot = 0;
	} else {
		SDL_RWops* rw = SDL_RWFromFile(menu.bmp_path, "wb");
		IMG_SavePNG_RW(menu.bitmap, rw,1);
		LOG_info("saved screenshot\n");
	}
	
	state_slot = menu.slot;
	putInt(menu.slot_path, menu.slot);
	int success = State_write();
	
	// Show notification if enabled
	if (CFG_getNotifyManualSave()) {
		char msg[NOTIFICATION_MAX_MESSAGE];
		// User-facing slots are 1-8 (internal 0-7)
		snprintf(msg, sizeof(msg), success ? "State Saved - Slot %d" : "Save Failed - Slot %d", menu.slot + 1);
		Notification_push(NOTIFICATION_SAVE_STATE, msg, NULL);
	}
}
void Menu_loadState(void) {
	Menu_updateState();

	if (menu.save_exists) {
		if (menu.total_discs) {
			char slot_disc_name[256];
			getFile(menu.txt_path, slot_disc_name, 256);

			char slot_disc_path[256];
			if (slot_disc_name[0]=='/') strcpy(slot_disc_path, slot_disc_name);
			else sprintf(slot_disc_path, "%s%s", menu.base_path, slot_disc_name);

			char* disc_path = menu.disc_paths[menu.disc];
			if (!exactMatch(slot_disc_path, disc_path)) {
				Game_changeDisc(slot_disc_path);
			}
		}

		state_slot = menu.slot;
		putInt(menu.slot_path, menu.slot);
		int success = State_read();
		Rewind_on_state_change();
		
		// Show notification if enabled
		if (CFG_getNotifyLoad()) {
			char msg[NOTIFICATION_MAX_MESSAGE];
			// User-facing slots are 1-8 (internal 0-7)
			snprintf(msg, sizeof(msg), success ? "State Loaded - Slot %d" : "Load Failed - Slot %d", menu.slot + 1);
			Notification_push(NOTIFICATION_LOAD_STATE, msg, NULL);
		}
	}
}

static SDL_Rect Menu_findGameRect(SDL_Surface* surface) {
	SDL_Rect rect = {0, 0, 0, 0};
	if (!surface) return rect;

	if (SDL_LockSurface(surface) != 0) return rect;
	int min_x = surface->w;
	int min_y = surface->h;
	int max_x = -1;
	int max_y = -1;
	int step = 2;
	for (int y = 0; y < surface->h; y += step) {
		Uint32* row = (Uint32*)((Uint8*)surface->pixels + y * surface->pitch);
		for (int x = 0; x < surface->w; x += step) {
			Uint8 r, g, b;
			SDL_GetRGB(row[x], surface->format, &r, &g, &b);
			if (r > 4 || g > 4 || b > 4) {
				if (x < min_x) min_x = x;
				if (x > max_x) max_x = x;
				if (y < min_y) min_y = y;
				if (y > max_y) max_y = y;
			}
		}
	}
	SDL_UnlockSurface(surface);
	if (max_x >= min_x && max_y >= min_y) {
		rect = (SDL_Rect){min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
	}
	return rect;
}

void Menu_loop(void) {

	int cw, ch;
	unsigned char* pixels = GFX_GL_screenCapture(&cw, &ch);
	
	renderer.dst = pixels;
	SDL_Surface* rawSurface = SDL_CreateRGBSurfaceWithFormatFrom(
		pixels, cw, ch, 32, cw * 4, SDL_PIXELFORMAT_ABGR8888
	);
	SDL_Surface* converted = SDL_ConvertSurfaceFormat(rawSurface, SDL_PIXELFORMAT_ARGB8888, 0);
	SDL_FreeSurface(rawSurface);
	free(pixels); 

	menu.bitmap = converted;
	menu.game_rect = Menu_findGameRect(menu.bitmap);
	Menu_freeBackdrop();
	Menu_previews_free();
	Menu_motion_reset();
	menu_pending_transition = 0;
	SDL_Surface* backing = SDL_CreateRGBSurfaceWithFormat(0,DEVICE_WIDTH,DEVICE_HEIGHT,32,SDL_PIXELFORMAT_ARGB8888); 
	

	SDL_Rect dst = {
		0,
		0,
		screen->w,
		screen->h
	};
	SDL_BlitScaled(menu.bitmap, NULL, backing, &dst);
	
	int restore_w = screen->w;
	int restore_h = screen->h;
	int restore_p = screen->pitch;
	if (restore_w!=DEVICE_WIDTH || restore_h!=DEVICE_HEIGHT) {
		screen = GFX_resize(DEVICE_WIDTH,DEVICE_HEIGHT,DEVICE_PITCH);
	}

	SRAM_write();
	RTC_write();
	if (!HAS_POWER_BUTTON) PWR_enableSleep();

	GFX_setEffect(EFFECT_NONE);
	
	int rumble_strength = VIB_getStrength();
	VIB_setStrength(0);
	
	PWR_enableAutosleep();
	PAD_reset();
	
	// path and string things
	char* tmp;
	char rom_name[256]; // without extension or cruft
	getDisplayName(game.name, rom_name);
	getAlias(game.path, rom_name);
	
	int rom_disc = -1;
	char disc_name[16];
	if (menu.total_discs) {
		rom_disc = menu.disc;
		sprintf(disc_name, "Disc %i", menu.disc+1);
	}
		
	int selected = 0; // resets every launch
	Menu_initState();
	
	int status = STATUS_CONT; // TODO: no longer used?
	int show_setting = 0;
	int dirty = 1;
	int redraw = 1;
	int ignore_menu = 0;
	int menu_start = 0;
	SDL_Surface* chrome = NULL;

	//set vid.blit to null for menu drawing no need for blitrender drawing
	GFX_clearShaders();
	while (show_menu) {

		GFX_startFrame();
		uint32_t now = SDL_GetTicks();

		PAD_poll();
		if (PAD_shouldQuit()) {
			quit = 1;
			show_menu = 0;
			break;
		}
		
		if (PAD_justRepeated(BTN_UP)) {
			selected -= 1;
			if (selected<0) selected += MENU_ITEM_COUNT;
			Menu_motion_begin(0, -1);
			dirty = 1;
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			selected += 1;
			if (selected>=MENU_ITEM_COUNT) selected -= MENU_ITEM_COUNT;
			Menu_motion_begin(0, 1);
			dirty = 1;
		}
		else if (PAD_justRepeated(BTN_LEFT)) {
			if (menu.total_discs>1 && selected==ITEM_CONT) {
				menu.disc -= 1;
				if (menu.disc<0) menu.disc += menu.total_discs;
				Menu_motion_begin(-1, 0);
				dirty = 1;
				sprintf(disc_name, "Disc %i", menu.disc+1);
			}
			else if (selected==ITEM_SAVE || selected==ITEM_LOAD) {
				menu.slot -= 1;
				if (menu.slot<0) menu.slot += MENU_SLOT_COUNT;
				Menu_motion_begin(-1, 0);
				dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_RIGHT)) {
			if (menu.total_discs>1 && selected==ITEM_CONT) {
				menu.disc += 1;
				if (menu.disc==menu.total_discs) menu.disc -= menu.total_discs;
				Menu_motion_begin(1, 0);
				dirty = 1;
				sprintf(disc_name, "Disc %i", menu.disc+1);
			}
			else if (selected==ITEM_SAVE || selected==ITEM_LOAD) {
				menu.slot += 1;
				if (menu.slot>=MENU_SLOT_COUNT) menu.slot -= MENU_SLOT_COUNT;
				Menu_motion_begin(1, 0);
				dirty = 1;
			}
		}
		
		if (dirty && (selected==ITEM_SAVE || selected==ITEM_LOAD)) {
			Menu_updateState();
		}
		
		if (PAD_justPressed(BTN_B) || (BTN_WAKE!=BTN_MENU && PAD_tappedMenu(now))) {
			status = STATUS_CONT;
			show_menu = 0;
		}
		else if (PAD_justPressed(BTN_A)) {
			switch(selected) {
				case ITEM_CONT:
				if (menu.total_discs && rom_disc!=menu.disc) {
						status = STATUS_DISC;
						char* disc_path = menu.disc_paths[menu.disc];
						Game_changeDisc(disc_path);
					}
					else {
						status = STATUS_CONT;
					}
					show_menu = 0;
				break;
				
				case ITEM_SAVE: {
					Menu_saveState();
					status = STATUS_SAVE;
					show_menu = 0;
				}
				break;
				case ITEM_LOAD: {
					Menu_loadState();
					status = STATUS_LOAD;
					show_menu = 0;
				}
				break;
				case ITEM_OPTS: {
					if (simple_mode) {
						core.reset();
						status = STATUS_RESET;
						show_menu = 0;
					}
					else {
						int old_scaling = screen_scaling;
						Options_updateVisibility();
						if (CFG_getMenuTransitions()) {
							GFX_beginSpringTransition();
							menu_pending_transition = 1;
						}
						Menu_options(&options_menu);
						if (CFG_getMenuTransitions()) {
							GFX_beginSpringTransition();
							menu_pending_transition = -1;
						}
						if (screen_scaling!=old_scaling) {
							selectScaler(renderer.true_w,renderer.true_h,renderer.src_p);
						
							restore_w = screen->w;
							restore_h = screen->h;
							restore_p = screen->pitch;
							screen = GFX_resize(DEVICE_WIDTH,DEVICE_HEIGHT,DEVICE_PITCH);
							SDL_Rect dst = {0, 0, DEVICE_WIDTH, DEVICE_HEIGHT};
							SDL_BlitScaled(menu.bitmap,NULL,backing,&dst);
						}
						dirty = 1;
					}
				}
				break;
				case ITEM_QUIT:
					status = STATUS_QUIT;
					show_menu = 0;
					quit = 1; // TODO: tmp?
				break;
			}
			if (!show_menu) break;
		}

		PWR_update(&dirty, &show_setting, Menu_beforeSleep, Menu_afterSleep);

		int list_x = SCALE1(PADDING);
		int list_w = screen->w - SCALE1(PADDING * 2);
		int row_h = NEO_ROW_H;
		bool show_preview = (selected == ITEM_SAVE || selected == ITEM_LOAD);

		int preview_w = SCALE1(140);
		int preview_h = preview_w * 3 / 4;
		int preview_card_h = preview_h + SCALE1(9);
		int preview_x = screen->w - SCALE1(PADDING) - preview_w;
		int preview_y = NEO_LIST_TOP;
		if (show_preview) {
			list_w = preview_x - list_x - SCALE1(12);
		}

		if (dirty || redraw || !Menu_surface_matches(chrome, screen)) {
			if (dirty || !Menu_surface_matches(chrome, screen)) {
				if (chrome && !Menu_surface_matches(chrome, screen)) {
					SDL_FreeSurface(chrome);
					chrome = NULL;
				}
				if (!chrome) chrome = Menu_create_surface(screen);
				SDL_Surface* target = chrome ? chrome : screen;

				Neo_menu_fill(target);
				Neo_status_header(target, "PAUSED", rom_name, show_setting);

				if (show_setting && !GetHDMI()) NEO_blitHardwareHints(target, show_setting);
				else NEO_blitButtonGroup((char*[]){ BTN_SLEEP==BTN_POWER?"POWER":"MENU","SLEEP", NULL }, 0, target, 0);
				NEO_blitButtonGroup((char*[]){ "B","BACK", "A","OKAY", NULL }, 1, target, 1);

				if (show_preview) {
					Neo_slot_preview(target, (SDL_Rect){preview_x, preview_y, preview_w, preview_card_h});
				}

				for (int i = 0; i < MENU_ITEM_COUNT; i++) {
					if (i == selected) continue;
					const char* value = NULL;
					Neo_menu_row(target,
						(SDL_Rect){list_x, NEO_LIST_TOP + i * row_h, list_w, row_h},
						menu.items[i], value, false, 255);
				}
				dirty = 0;
			}

			if (chrome) SDL_BlitSurface(chrome, NULL, screen, NULL);

			int dx = 0, dy = 0;
			Menu_motion_offset(&dx, &dy);
			int alpha = (int)(Menu_motion_text_mix() * 255.0f + 0.5f);
			const char* value = NULL;
			if (selected == ITEM_CONT && menu.total_discs > 1) value = disc_name;
			Neo_menu_row(screen,
				(SDL_Rect){list_x + dx, NEO_LIST_TOP + selected * row_h + dy, list_w, row_h},
				menu.items[selected], value, true, alpha);

			Menu_present(screen);

			// Warm the preview after the first frame is visible. Moving to
			// Save/Load then only has to blit an already-decoded image.
			if (!menu_preview_preloaded) {
				menu_preview_preloaded = 1;
				Menu_preview_load(menu.slot, screen->format->format);
			}
			if (Menu_preview_service()) dirty = 1;

			redraw = Menu_motion_active();
		} else {
			// please dont flip cause it will cause current_fps dip and audio is weird first seconds
			redraw = 0;
			GFX_delay();
		}
		hdmimon();
	}
	
	if (chrome) SDL_FreeSurface(chrome);
	Menu_previews_free();
	Menu_freeBackdrop();
	PAD_reset();

	// Keep the pause menu itself as the outgoing gameplay frame when quitting.
	// Saving the menu frame avoids repainting gameplay over it (and the
	// teardown clear that used to flash the menu/game layers).
	int preserve_return = quit && getenv("NEXTUI_LAUNCHED") &&
		CFG_getMenuTransitions() != TRANSITION_OFF;
	if (preserve_return && screen) {
		if (!GFX_showExitToastSurface(screen)) {
			if (PLAT_saveFrameFile("/tmp/nextui_return.raw", screen))
				GFX_markQuitFrameSaved();
		}
	}
	else {
		GFX_clearAll();
	}
	if (menu.bitmap) SDL_FreeSurface(menu.bitmap);
	menu.bitmap = NULL;
	
	int count = 0;
	char** overlayList = config.frontend.options[FE_OPT_OVERLAY].values;
	while ( overlayList && overlayList[count]) count++;
	if (overlay >= 0 && overlay < count) {
		GFX_setOverlay(overlayList[overlay],core.tag);
	}

	GFX_setOffsetX(cfg_screenx);
	GFX_setOffsetY(cfg_screeny);
	if (!quit) {
		if (restore_w!=DEVICE_WIDTH || restore_h!=DEVICE_HEIGHT) {
			screen = GFX_resize(restore_w,restore_h,restore_p);
		}
		GFX_setEffect(screen_effect);

		GFX_clear(screen);

		setOverclock(overclock); // restore overclock value
		if (rumble_strength) VIB_setStrength(rumble_strength);
		
		if (!HAS_POWER_BUTTON) PWR_disableSleep();
	}
	else if (exists(NOUI_PATH)) PWR_powerOff(0); // TODO: won't work with threaded core, only check this once per launch
	

	SDL_FreeSurface(backing);
	PWR_disableAutosleep();
}

void Menu_setCoreVersionDesc(const char* version) {
	options_menu.items[1].desc = (char*)version;
}

void Menu_waitScreenshot(void) {
	SDL_WaitThread(screenshotsavethread, NULL);
}
