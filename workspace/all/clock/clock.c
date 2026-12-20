// Clock - Neo date & time editor for NextUI.
// Loosely based on https://github.com/gameblabla/clock_sdl_app

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <msettings.h>

#include "defines.h"
#include "api.h"
#include "utils.h"
#include "neo.h"

enum {
	CURSOR_YEAR,
	CURSOR_MONTH,
	CURSOR_DAY,
	CURSOR_HOUR,
	CURSOR_MINUTE,
	CURSOR_SECOND,
	CURSOR_AMPM,
};

typedef struct {
	int content_x;
	int content_w;
	int date_tag_y;
	int date_row_y;
	int time_tag_y;
	int time_row_y;
	int row_h;
} ClockLayout;

static ClockLayout layout;
static NEO_ClockFace value_face;

static uint32_t year_value;
static int month_value;
static int day_value;
static int hour_value;
static int minute_value;
static int second_value;

static int is_leap_year(uint32_t year) {
	return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int days_in_month(uint32_t year, int month) {
	static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if (month < 1) month = 1;
	else if (month > 12) month = 12;
	if (month == 2) return is_leap_year(year) ? 29 : 28;
	return days[month - 1];
}

static void clamp_day(void) {
	int max_day = days_in_month(year_value, month_value);
	if (day_value < 1) day_value = 1;
	else if (day_value > max_day) day_value = max_day;
}

static void adjust_field(int cursor, int delta) {
	switch (cursor) {
	case CURSOR_YEAR:
		if (delta > 0) {
			if (year_value < 2100) year_value++;
		}
		else {
			if (year_value > 1970) year_value--;
		}
		clamp_day();
		break;
	case CURSOR_MONTH:
		month_value += delta;
		if (month_value > 12) month_value = 1;
		else if (month_value < 1) month_value = 12;
		clamp_day();
		break;
	case CURSOR_DAY: {
		int max_day = days_in_month(year_value, month_value);
		day_value += delta;
		if (day_value > max_day) day_value = 1;
		else if (day_value < 1) day_value = max_day;
		break;
	}
	case CURSOR_HOUR:
		hour_value += delta;
		if (hour_value > 23) hour_value = 0;
		else if (hour_value < 0) hour_value = 23;
		break;
	case CURSOR_MINUTE:
		minute_value += delta;
		if (minute_value > 59) minute_value = 0;
		else if (minute_value < 0) minute_value = 59;
		break;
	case CURSOR_SECOND:
		second_value += delta;
		if (second_value > 59) second_value = 0;
		else if (second_value < 0) second_value = 59;
		break;
	case CURSOR_AMPM:
		hour_value = (hour_value + 12) % 24;
		break;
	default:
		break;
	}
}

static void move_cursor_horizontal(int* cursor, int direction, int show_24hour) {
	if (*cursor <= CURSOR_DAY) {
		int col = (*cursor + direction + 3) % 3;
		*cursor = col;
		return;
	}
	int count = show_24hour ? 3 : 4;
	int col = *cursor - CURSOR_HOUR;
	col = (col + direction + count) % count;
	*cursor = CURSOR_HOUR + col;
}

static void move_cursor_vertical(int* cursor, int down) {
	if (*cursor <= CURSOR_DAY) {
		if (!down) return;
		*cursor = CURSOR_HOUR + *cursor;
		return;
	}
	if (down) return;
	int col = *cursor - CURSOR_HOUR;
	if (col > 2) col = 2;
	*cursor = col;
}

static void set_show_24hour_file(int show_24hour) {
	const char* path = USERDATA_PATH "/show_24hour";
	if (show_24hour) {
		FILE* file = fopen(path, "w");
		if (file) fclose(file);
	}
	else {
		unlink(path);
	}
}

static void layout_screen(int w, int h) {
	int pad = SCALE1(PADDING);
	layout.content_x = pad;
	layout.content_w = w - pad * 2;

	int content_top = pad + NEO_HEADER_H + SCALE1(6);
	int content_bottom = h - pad - NEO_HINT_H - SCALE1(6);
	int tag_h = SCALE1(12);
	int tag_gap = SCALE1(3);
	int section_gap = SCALE1(8);
	int top_y = content_top + SCALE1(6);
	int fixed = 2 * tag_h + 2 * tag_gap + section_gap;
	int rows_h = content_bottom - top_y - fixed;
	if (rows_h < SCALE1(40)) rows_h = SCALE1(40);

	layout.row_h = rows_h / 2;
	layout.date_tag_y = top_y;
	layout.date_row_y = layout.date_tag_y + tag_h + tag_gap;
	layout.time_tag_y = layout.date_row_y + layout.row_h + section_gap;
	layout.time_row_y = layout.time_tag_y + tag_h + tag_gap;

	int inner_pad = SCALE1(4);
	int value_h = layout.row_h - inner_pad * 2 - SCALE1(11);
	if (value_h < SCALE1(20)) value_h = SCALE1(20);
	NEO_clock_face_init(&value_face, SCALE1(22), SCALE1(100), value_h);
}

static void draw_section_tag(SDL_Surface* screen, int y, const char* label, uint32_t fill) {
	NEO_tag(screen, font.label, label, layout.content_x, y, SCALE1(12), fill);
}

static void draw_fields(SDL_Surface* screen, int cursor, int show_24hour) {
	int gap = SCALE1(5);
	int date_w = (layout.content_w - gap * 2) / 3;
	char value[16];
	static const char* date_labels[] = { "YEAR", "MONTH", "DAY" };

	for (int i = 0; i < 3; i++) {
		SDL_Rect r = { layout.content_x + i * (date_w + gap), layout.date_row_y, date_w, layout.row_h };
		if (i == 2) r.w = layout.content_x + layout.content_w - r.x;
		if (i == 0) snprintf(value, sizeof(value), "%04u", year_value);
		else if (i == 1) snprintf(value, sizeof(value), "%02d", month_value);
		else snprintf(value, sizeof(value), "%02d", day_value);
		NEO_value_card(screen, r, date_labels[i], value, cursor == i,
			NEO_color(NEO_LILAC), value_face.font);
	}

	int time_count = show_24hour ? 3 : 4;
	int time_w = (layout.content_w - gap * (time_count - 1)) / time_count;
	int display_hour = hour_value;
	if (!show_24hour) {
		display_hour = hour_value % 12;
		if (display_hour == 0) display_hour = 12;
	}

	for (int i = 0; i < time_count; i++) {
		SDL_Rect r = { layout.content_x + i * (time_w + gap), layout.time_row_y, time_w, layout.row_h };
		if (i == time_count - 1) r.w = layout.content_x + layout.content_w - r.x;
		const char* label;
		const char* text;
		uint32_t accent = NEO_color(NEO_CYAN);
		if (i == 0) {
			label = "HOUR";
			snprintf(value, sizeof(value), "%02d", display_hour);
			text = value;
		}
		else if (i == 1) {
			label = "MINUTE";
			snprintf(value, sizeof(value), "%02d", minute_value);
			text = value;
		}
		else if (i == 2) {
			label = "SECOND";
			snprintf(value, sizeof(value), "%02d", second_value);
			text = value;
		}
		else {
			label = "AM/PM";
			text = hour_value < 12 ? "AM" : "PM";
			accent = NEO_color(NEO_ORANGE);
		}
		NEO_value_card(screen, r, label, text, cursor == CURSOR_HOUR + i,
			accent, value_face.font);
	}
}

static void draw_mode_tag(SDL_Surface* screen, int hardware_w, int show_24hour) {
	int pad = SCALE1(PADDING);
	int tag_h = SCALE1(12);
	const char* text = show_24hour ? "24H" : "12H";
	int tag_w = NEO_tag_width(font.label, text);
	int header_right = pad + SCALE1(150);
	int hardware_left = screen->w - pad - hardware_w;
	int gap = hardware_left - header_right;
	if (gap > tag_w + SCALE1(8)) {
		int x = header_right + (gap - tag_w) / 2;
		int y = pad + (NEO_HEADER_H - tag_h) / 2;
		NEO_tag(screen, font.label, text, x, y, tag_h, NEO_color(NEO_ORANGE));
	}
}

int main(int argc, char* argv[]) {
	(void)argc;
	(void)argv;
	PWR_setCPUSpeed(CPU_SPEED_AUTO);
	InitSettings();

	GFX_UI_NEO = 1;
	SDL_Surface* screen = GFX_init(MODE_MAIN);
	GFX_setClearColor(NEO_color(NEO_BG));
	PAD_init();
	PWR_init();

	int quit = 0;
	int save_changes = 0;
	int show_24hour = exists(USERDATA_PATH "/show_24hour");
	int cursor = CURSOR_YEAR;
	int option_count = (show_24hour ? CURSOR_SECOND : CURSOR_AMPM) + 1;

	time_t now = time(NULL);
	struct tm tm = *localtime(&now);
	year_value = (uint32_t)(tm.tm_year + 1900);
	if (year_value > 2100) year_value = 2100;
	else if (year_value < 1970) year_value = 1970;
	month_value = tm.tm_mon + 1;
	if (month_value < 1 || month_value > 12) month_value = 1;
	day_value = tm.tm_mday;
	hour_value = tm.tm_hour;
	minute_value = tm.tm_min;
	second_value = tm.tm_sec;
	clamp_day();

	layout_screen(screen->w, screen->h);

	int dirty = 1;
	int show_setting = 0;
	int was_online = PWR_isOnline();
	int had_bt = PLAT_btIsConnected();
	int had_charging = PWR_isCharging();
	int had_battery = PWR_getBattery();
	int had_audio = GetAudioSink();
	ConnectionStrength had_strength = PLAT_connectionStrength();
	uint32_t next_status_check = 0;

	while (!quit) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;

		if (PAD_justRepeated(BTN_L1) || PAD_justRepeated(BTN_L2)) {
			adjust_field(cursor, -1);
			dirty = 1;
		}
		else if (PAD_justRepeated(BTN_R1) || PAD_justRepeated(BTN_R2)) {
			adjust_field(cursor, 1);
			dirty = 1;
		}
		else if (PAD_justRepeated(BTN_LEFT)) {
			move_cursor_horizontal(&cursor, -1, show_24hour);
			dirty = 1;
		}
		else if (PAD_justRepeated(BTN_RIGHT)) {
			move_cursor_horizontal(&cursor, 1, show_24hour);
			dirty = 1;
		}
		else if (PAD_justRepeated(BTN_UP)) {
			move_cursor_vertical(&cursor, 0);
			dirty = 1;
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			move_cursor_vertical(&cursor, 1);
			dirty = 1;
		}
		else if (PAD_justPressed(BTN_A)) {
			save_changes = 1;
			quit = 1;
		}
		else if (PAD_justPressed(BTN_B)) {
			quit = 1;
		}
		else if (PAD_justPressed(BTN_SELECT)) {
			show_24hour = !show_24hour;
			option_count = (show_24hour ? CURSOR_SECOND : CURSOR_AMPM) + 1;
			if (cursor >= option_count) cursor = option_count - 1;
			set_show_24hour_file(show_24hour);
			dirty = 1;
		}

		PWR_update(&dirty, &show_setting, NULL, NULL);

		uint32_t tick = SDL_GetTicks();
		if (tick >= next_status_check) {
			next_status_check = tick + 1000;
			int online = PWR_isOnline();
			int charging = PWR_isCharging();
			int battery = PWR_getBattery();
			int bt = PLAT_btIsConnected();
			int audio = GetAudioSink();
			ConnectionStrength strength = PLAT_connectionStrength();
			if (online != was_online || charging != had_charging ||
					battery != had_battery || bt != had_bt ||
					audio != had_audio || strength != had_strength) {
				was_online = online;
				had_charging = charging;
				had_battery = battery;
				had_bt = bt;
				had_audio = audio;
				had_strength = strength;
				dirty = 1;
			}
		}

		if (GFX_hdmiChanged()) quit = 1;

		if (dirty) {
			GFX_clear(screen);
			NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));

			int hardware_w = NEO_blitHardwareGroupEx(screen, show_setting, 0);
			NEO_header(screen, "TOOL", "CLOCK",
				screen->w - SCALE1(PADDING) - hardware_w - SCALE1(12));
			draw_mode_tag(screen, hardware_w, show_24hour);

			draw_section_tag(screen, layout.date_tag_y, "DATE", NEO_color(NEO_LILAC));
			draw_section_tag(screen, layout.time_tag_y, "TIME", NEO_color(NEO_CYAN));
			draw_fields(screen, cursor, show_24hour);

			if (show_setting && !GetHDMI()) {
				NEO_blitHardwareHints(screen, show_setting);
			}
			else {
				NEO_blitButtonGroup((char*[]){ "L1/R1", "ADJUST", "SELECT", "12/24H", NULL }, 0, screen, 0);
			}
			NEO_blitButtonGroup((char*[]){ "B", "CANCEL", "A", "SET", NULL }, 1, screen, 1);

			GFX_flip(screen);
			dirty = 0;
		}
		else {
			GFX_sync();
		}
	}

	NEO_clock_face_quit(&value_face);
	QuitSettings();
	PWR_quit();
	PAD_quit();
	GFX_quit();

	if (save_changes) {
		PLAT_setDateTime((int)year_value, month_value, day_value,
			hour_value, minute_value, second_value);
	}

	return EXIT_SUCCESS;
}
