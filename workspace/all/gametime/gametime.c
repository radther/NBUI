// Game Tracker - Neo playtime dashboard.
// Data and interactions are based on the Onion play activity UI by way of the
// original NextUI Game Tracker.
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <msettings.h>
#include <sqlite3.h>
#include <gametimedb.h>

#include "defines.h"
#include "api.h"
#include "utils.h"
#include "config.h"
#include "neo.h"

typedef struct {
	int pad;
	int content_top;
	int content_bottom;
	int stat_h;
	int gap;
	int list_top;
	int row_h;
	int visible_rows;
	int thumb_size;
	int row_w;
	int scroll_w;
} Layout;

static Layout layout;
static bool quit = false;
static SDL_Surface* screen = NULL;
static SDL_Surface** rom_images = NULL;
static PlayActivities* play_activities = NULL;
static NEO_Shake list_shake = {0};
static int selected = 0;
static int scroll = 0;
static int total_sessions = 0;
static int average_session = 0;

static void sigHandler(int sig) {
	if (sig == SIGINT || sig == SIGTERM) quit = true;
}

static void format_playtime(int seconds, char* out, size_t size) {
	if (seconds < 0) seconds = 0;
	int hours = seconds / 3600;
	int minutes = (seconds % 3600) / 60;
	int secs = seconds % 60;
	if (hours > 0) {
		if (minutes > 0) snprintf(out, size, "%dh %dm", hours, minutes);
		else snprintf(out, size, "%dh", hours);
	}
	else if (minutes > 0) {
		if (secs > 0) snprintf(out, size, "%dm %ds", minutes, secs);
		else snprintf(out, size, "%dm", minutes);
	}
	else {
		snprintf(out, size, "%ds", secs);
	}
}

static SDL_Surface* loadRomImage(const char* image_path) {
	if (!image_path || !image_path[0] || access(image_path, F_OK) != 0) return NULL;
	SDL_Surface* img = IMG_Load(image_path);
	if (!img) return NULL;
	if (img->format->format != SDL_PIXELFORMAT_RGBA32) {
		SDL_Surface* optimized = SDL_ConvertSurfaceFormat(img, SDL_PIXELFORMAT_RGBA32, 0);
		SDL_FreeSurface(img);
		img = optimized;
		if (!img) return NULL;
	}

	int size = layout.thumb_size;
	SDL_Surface* dst = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_RGBA32);
	if (!dst) {
		SDL_FreeSurface(img);
		return NULL;
	}
	// Keep the transparent background and center-fit the scan without
	// clipping it to a rounded frame, matching the main UI's 3D media art.
	SDL_Rect imgRect = GFX_blitScaled(GFX_SCALE_FIT, img, dst);
	(void)imgRect;
	SDL_SetSurfaceBlendMode(dst, SDL_BLENDMODE_BLEND);
	SDL_FreeSurface(img);
	return dst;
}

static SDL_Surface* loadEntryImage(ROM* rom) {
	if (!rom) return NULL;
	char placeholder[MAX_PATH];
	if (rom->image_path && rom->image_path[0] && access(rom->image_path, F_OK) == 0)
		return loadRomImage(rom->image_path);
	if (rom->file_path && getEmuPlaceholderPath(rom->file_path, placeholder, sizeof(placeholder)))
		return loadRomImage(placeholder);
	return NULL;
}

static void preloadRomImages(void) {
	if (play_activities == NULL || play_activities->count <= 0) return;
	rom_images = calloc((size_t)play_activities->count, sizeof(SDL_Surface*));
	if (!rom_images) return;
	for (int i = 0; i < play_activities->count; i++) {
		PlayActivity* entry = play_activities->play_activity[i];
		rom_images[i] = entry ? loadEntryImage(entry->rom) : NULL;
	}
}

static void freeRomImages(void) {
	if (!rom_images) return;
	for (int i = 0; i < play_activities->count; i++) {
		if (rom_images[i]) SDL_FreeSurface(rom_images[i]);
	}
	free(rom_images);
	rom_images = NULL;
}

static void initLayout(void) {
	int pad = SCALE1(PADDING);
	layout.pad = pad;
	layout.content_top = NEO_LIST_TOP;
	layout.content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	layout.stat_h = SCALE1(46);
	layout.gap = SCALE1(4);
	layout.list_top = layout.content_top + layout.stat_h + SCALE1(5);

	int available_h = layout.content_bottom - layout.list_top;
	int base_row_h = SCALE1(32);
	int visible = available_h / base_row_h;
	if (visible < 1) visible = 1;
	layout.visible_rows = visible;
	layout.row_h = available_h / visible;
	if (layout.row_h < SCALE1(24)) layout.row_h = base_row_h;
	layout.thumb_size = layout.row_h - SCALE1(8);
	if (layout.thumb_size < SCALE1(12)) layout.thumb_size = layout.row_h;

	layout.scroll_w = SCALE1(3);
	layout.row_w = screen->w - pad * 2 - layout.scroll_w - SCALE1(4) - NEO_shadow_offset();
	if (layout.row_w < SCALE1(60)) layout.row_w = SCALE1(60);
}

static void computeSummary(void) {
	total_sessions = 0;
	if (!play_activities) {
		average_session = 0;
		return;
	}
	for (int i = 0; i < play_activities->count; i++) {
		PlayActivity* entry = play_activities->play_activity[i];
		if (entry) total_sessions += entry->play_count;
	}
	average_session = total_sessions > 0 ?
		play_activities->play_time_total / total_sessions : 0;
}

static void start_list_shake(int dir) {
	NEO_shake_start(&list_shake, dir, CFG_getMenuAnimations());
}

static int move_selection(int* sel, int count, int delta, int just_pressed) {
	if (!sel || count <= 0) return 0;
	int previous = *sel;
	if (*sel >= count) *sel = count - 1;
	if (*sel < 0) *sel = 0;
	if (delta < 0) {
		if (*sel > 0) (*sel)--;
		else if (just_pressed) *sel = count - 1;
	}
	else if (delta > 0) {
		if (*sel < count - 1) (*sel)++;
		else if (just_pressed) *sel = 0;
	}
	return *sel != previous;
}

static void clamp_scroll(int sel, int* start, int count, int rows) {
	if (!start) return;
	if (rows < 1) rows = 1;
	if (count <= rows) {
		*start = 0;
		return;
	}
	int first = *start;
	if (sel < first) first = sel;
	if (sel >= first + rows) first = sel - rows + 1;
	// Keep one row of lookahead visible in both directions, except at the
	// actual top/bottom of the list where there is no further item.
	if (sel > 0 && sel <= first) first = sel - 1;
	if (sel < count - 1 && sel >= first + rows - 1) first = sel - rows + 2;
	if (first < 0) first = 0;
	if (first > count - rows) first = count - rows;
	if (first < 0) first = 0;
	*start = first;
}

static void draw_header(int show_setting) {
	int pad = layout.pad;
	int hardware_w = NEO_blitHardwareGroup(screen, show_setting);
	NEO_header(screen, "TOOL", "GAME TRACKER",
		screen->w - pad - hardware_w - SCALE1(12));
}

static void draw_stats(void) {
	int pad = layout.pad;
	int gap = layout.gap;
	int content_w = screen->w - pad * 2;
	int stat_w = (content_w - gap * 3) / 4;
	SDL_Rect cards[4];
	for (int i = 0; i < 4; i++) {
		cards[i].x = pad + i * (stat_w + gap);
		cards[i].y = layout.content_top;
		cards[i].w = stat_w;
		cards[i].h = layout.stat_h;
	}
	cards[3].w = screen->w - pad - cards[3].x;

	int game_count = play_activities ? play_activities->count : 0;
	int play_time_total = play_activities ? play_activities->play_time_total : 0;
	char value[32];

	format_playtime(play_time_total, value, sizeof(value));
	NEO_StatCard total_card = {
		.label = "PLAYTIME", .value = value, .caption = "total time",
		.accent = NEO_color(NEO_YELLOW), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[0], &total_card);

	snprintf(value, sizeof(value), "%d", game_count);
	NEO_StatCard games_card = {
		.label = "GAMES", .value = value, .caption = "played",
		.accent = NEO_color(NEO_LILAC), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[1], &games_card);

	snprintf(value, sizeof(value), "%d", total_sessions);
	NEO_StatCard sessions_card = {
		.label = "SESSIONS", .value = value, .caption = "logged",
		.accent = NEO_color(NEO_CYAN), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[2], &sessions_card);

	if (total_sessions > 0) format_playtime(average_session, value, sizeof(value));
	else snprintf(value, sizeof(value), "--");
	NEO_StatCard average_card = {
		.label = "AVG PLAY", .value = value, .caption = "per session",
		.accent = NEO_color(NEO_GREEN), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[3], &average_card);
}

static void draw_game_row(int index, int state, int shake) {
	PlayActivity* entry = play_activities->play_activity[index];
	ROM* rom = entry ? entry->rom : NULL;
	char raw_name[256];
	char title[256];
	snprintf(raw_name, sizeof(raw_name), "%s", (rom && rom->name) ? rom->name : "Unknown");
	cleanName(title, raw_name);

	char total[32];
	char average[32];
	char caption[128];
	format_playtime(entry ? entry->play_time_total : 0, total, sizeof(total));
	format_playtime(entry ? entry->play_time_average : 0, average, sizeof(average));
	int plays = entry ? entry->play_count : 0;
	snprintf(caption, sizeof(caption), "AVG %s  ·  %d PLAY%s",
		average, plays, plays == 1 ? "" : "S");

	SDL_Rect row = {
		layout.pad,
		layout.list_top + (index - scroll) * layout.row_h + shake,
		layout.row_w,
		layout.row_h
	};
	SDL_Surface* thumb = rom_images ? rom_images[index] : NULL;
	NEO_thumb_row(screen, row, thumb, title, total, caption, state);
}

static void draw_list(void) {
	int count = play_activities ? play_activities->count : 0;
	if (count <= 0) {
		SDL_Rect area = {
			layout.pad,
			layout.list_top,
			screen->w - layout.pad * 2,
			layout.content_bottom - layout.list_top
		};
		NEO_message(screen, "No play time yet", area);
		return;
	}

	if (selected >= count) selected = count - 1;
	if (selected < 0) selected = 0;
	clamp_scroll(selected, &scroll, count, layout.visible_rows);

	int end = MIN(count, scroll + layout.visible_rows);
	int shake = NEO_shake_offset(&list_shake);

	for (int index = scroll; index < end; index++) {
		if (index == selected) continue;
		draw_game_row(index, NEO_ROW_NORMAL, 0);
	}
	if (selected >= scroll && selected < end) {
		draw_game_row(selected, NEO_ROW_SELECTED, shake);
	}

	SDL_Rect sb = {
		screen->w - layout.pad - layout.scroll_w,
		layout.list_top,
		layout.scroll_w,
		layout.visible_rows * layout.row_h
	};
	NEO_scrollbar(screen, sb, scroll, layout.visible_rows, count);
}

static void draw_screen(int show_setting) {
	NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
	draw_header(show_setting);
	draw_stats();
	draw_list();

	if (show_setting) NEO_blitHardwareHints(screen, show_setting);
	NEO_blitButtonGroup((char*[]){"B", "BACK", NULL}, 1, screen, 1);
}

int main(int argc, char* argv[]) {
	(void)argc;
	(void)argv;
	InitSettings();
	PWR_setCPUSpeed(CPU_SPEED_AUTO);

	GFX_UI_NEO = 1;
	screen = GFX_init(MODE_MAIN);
	GFX_setClearColor(NEO_color(NEO_BG));
	PAD_init();
	PWR_init();

	signal(SIGINT, sigHandler);
	signal(SIGTERM, sigHandler);

	play_activities = play_activity_find_all();
	LOG_debug("found %d roms\n", play_activities ? play_activities->count : 0);

	initLayout();
	computeSummary();
	preloadRomImages();

	int dirty = 1;
	int show_setting = 0;
	while (!quit) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;

		if (PAD_justPressed(BTN_MENU)) {
			// Reserve MENU combos for the system/launcher.
		}
		else if (play_activities && play_activities->count > 0 &&
				PAD_justRepeated(BTN_UP)) {
			if (move_selection(&selected, play_activities->count, -1, PAD_justPressed(BTN_UP))) {
				start_list_shake(-1);
				dirty = 1;
			}
		}
		else if (play_activities && play_activities->count > 0 &&
				PAD_justRepeated(BTN_DOWN)) {
			if (move_selection(&selected, play_activities->count, 1, PAD_justPressed(BTN_DOWN))) {
				start_list_shake(1);
				dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_B)) {
			quit = true;
		}

		PWR_update(&dirty, &show_setting, NULL, NULL);

		if (dirty || NEO_shake_active(&list_shake)) {
			draw_screen(show_setting);
			GFX_flip(screen);
			dirty = 0;
		}
		else {
			GFX_sync();
		}
	}

	freeRomImages();
	if (play_activities) free_play_activities(play_activities);

	QuitSettings();
	PWR_quit();
	PAD_quit();
	GFX_quit();
	return EXIT_SUCCESS;
}
