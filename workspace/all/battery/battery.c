// Battery usage dashboard for NextUI.
//
// Battery activity is recorded by batmon into the shared battery_logs.sqlite
// database. This app keeps the original battery monitor's data (history graph
// with zoom and page scrolling, current level, time since charge, remaining
// estimate while charging, and longest session) in the Neo-brutalist UI.

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <msettings.h>

#include "defines.h"
#include "api.h"
#include "utils.h"
#include "neo.h"

#include <sqlite3.h>
#include <batmondb.h>

#define MAX_ROWS 2000
#define ZOOM_COUNT 3
#define REFRESH_MS 5000
#define MIN_ESTIMATE_SECONDS 300
#define MAX_PLAUSIBLE_ESTIMATE (15 * 3600)

// Zoom 0 shows the most history, zoom 2 the least. Defaults to 8 hours.
static const int view_spans[ZOOM_COUNT] = { 16 * 3600, 8 * 3600, 4 * 3600 };
#define DEFAULT_ZOOM 1

typedef struct {
	int level;
	int duration;
	int charging;
	int start_age;
	int end_age;
} BatteryRow;

static bool quit = false;
static SDL_Surface* screen;
static char* device_model = NULL;

static BatteryRow rows[MAX_ROWS];
static int row_count = 0;
static int history_seconds = 0;
static int best_session_seconds = 0;
static int current_level = -1;
static int current_charging = 0;
static int charging_elapsed = -1;
static int since_charge_seconds = -1;
static int remaining_seconds = -1;

static int current_zoom = DEFAULT_ZOOM;
static int current_page = 0;

static void sigHandler(int sig) {
	if (sig == SIGINT || sig == SIGTERM) quit = true;
}

static void format_duration(int seconds, char* out, size_t size) {
	if (seconds < 0) {
		snprintf(out, size, "--");
		return;
	}
	int hours = seconds / 3600;
	int minutes = (seconds % 3600) / 60;
	snprintf(out, size, "%dh%02d", hours, minutes);
}

static void format_axis_label(int age, char* out, size_t size) {
	if (age <= 0) {
		snprintf(out, size, "NOW");
		return;
	}
	int hours = age / 3600;
	int minutes = (age % 3600) / 60;
	if (minutes == 0) snprintf(out, size, "-%dH", hours);
	else if (hours > 0) snprintf(out, size, "-%dH%02dM", hours, minutes);
	else snprintf(out, size, "-%dM", minutes);
}

static void format_range_title(char* out, size_t size) {
	int hours = view_spans[current_zoom] / 3600;
	if (current_page <= 0) {
		snprintf(out, size, "LAST %d HOURS", hours);
	}
	else {
		int from = current_page * hours;
		int to = from + hours;
		snprintf(out, size, "%d-%d HOURS AGO", from, to);
	}
}

static int max_page_for_zoom(void) {
	int span = view_spans[current_zoom];
	if (history_seconds <= span) return 0;
	return (history_seconds - 1) / span;
}

// Loads rows newest-first from the batmon database and rebuilds the graph
// coverage and summary stats. Returns 1 if anything visible changed.
static int load_battery_data(void) {
	sqlite3* db = open_battery_log_db();
	if (db == NULL) return 0;
	sqlite3_busy_timeout(db, 250);
	int best = get_best_session_time(db, device_model);

	const char* sql = "SELECT bat_level, duration, is_charging FROM bat_activity WHERE device_serial = ? ORDER BY id DESC;";
	sqlite3_stmt* stmt = NULL;
	if (sqlite3_prepare_v2(db, sql, -1, &stmt, 0) != SQLITE_OK) {
		close_battery_log_db(db);
		return 0;
	}

	int old_level = current_level;
	int old_charging = current_charging;
	int old_charging_elapsed = charging_elapsed;
	int old_since = since_charge_seconds;
	int old_remaining = remaining_seconds;
	int old_best = best_session_seconds;
	int old_rows = row_count;
	int old_history = history_seconds;
	int old_newest_duration = row_count > 0 ? rows[0].duration : -1;
	int old_newest_level = row_count > 0 ? rows[0].level : -1;
	int old_newest_charging = row_count > 0 ? rows[0].charging : -1;

	row_count = 0;
	history_seconds = 0;
	best_session_seconds = best;
	current_level = PWR_getBattery();
	if (current_level < 0) current_level = 0;
	if (current_level > 100) current_level = 100;
	current_charging = PWR_isCharging() ? 1 : 0;
	charging_elapsed = -1;
	since_charge_seconds = -1;
	remaining_seconds = -1;

	sqlite3_bind_text(stmt, 1, device_model, -1, SQLITE_STATIC);
	int total = 0;
	while (row_count < MAX_ROWS && sqlite3_step(stmt) == SQLITE_ROW) {
		int level = sqlite3_column_int(stmt, 0);
		int duration = sqlite3_column_int(stmt, 1);
		int charging = sqlite3_column_int(stmt, 2) ? 1 : 0;
		if (level < 0) level = 0;
		else if (level > 100) level = 100;
		if (duration < 0) duration = 0;

		BatteryRow* row = &rows[row_count++];
		row->level = level;
		row->duration = duration;
		row->charging = charging;
		row->start_age = total;
		total += duration;
		row->end_age = total;
	}
	history_seconds = total;
	sqlite3_finalize(stmt);
	close_battery_log_db(db);

	if (row_count > 0) {
		current_level = rows[0].level;
		current_charging = rows[0].charging;

		if (current_charging) {
			int elapsed = 0;
			int i = 0;
			while (i < row_count && rows[i].charging) {
				elapsed += rows[i].duration;
				i++;
			}
			charging_elapsed = elapsed;
			if (elapsed >= MIN_ESTIMATE_SECONDS && rows[0].level < 100) {
				int start_level = rows[i - 1].level;
				int gained = rows[0].level - start_level;
				if (gained > 0) {
					double rate = (double)gained / (double)elapsed;
					int estimate = (int)((100 - rows[0].level) / rate);
					if (estimate > 0 && estimate <= MAX_PLAUSIBLE_ESTIMATE)
						remaining_seconds = estimate;
				}
			}
		}
		else {
			int elapsed = 0;
			int i = 0;
			while (i < row_count && !rows[i].charging) {
				elapsed += rows[i].duration;
				i++;
			}
			since_charge_seconds = elapsed;
		}
	}

	return old_level != current_level ||
		old_charging != current_charging ||
		old_charging_elapsed != charging_elapsed ||
		old_since != since_charge_seconds ||
		old_remaining != remaining_seconds ||
		old_best != best_session_seconds ||
		old_rows != row_count ||
		old_history != history_seconds ||
		old_newest_duration != (row_count > 0 ? rows[0].duration : -1) ||
		old_newest_level != (row_count > 0 ? rows[0].level : -1) ||
		old_newest_charging != (row_count > 0 ? rows[0].charging : -1);
}

static int sample_age(int age, int* level, int* charging) {
	int lo = 0;
	int hi = row_count - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		if (age < rows[mid].start_age) hi = mid - 1;
		else if (age >= rows[mid].end_age) lo = mid + 1;
		else {
			*level = rows[mid].level;
			*charging = rows[mid].charging;
			return 1;
		}
	}
	if (age == 0 && row_count > 0) {
		*level = rows[0].level;
		*charging = rows[0].charging;
		return 1;
	}
	return 0;
}

static uint32_t battery_fill_color(void) {
	if (current_level <= 15) return NEO_color(NEO_RED);
	if (current_level <= 40) return NEO_color(NEO_YELLOW);
	if (current_charging) return NEO_color(NEO_CYAN);
	return NEO_color(NEO_GREEN);
}

static int legend_item_width(const char* label) {
	return SCALE1(6) + SCALE1(2) + NEO_text_width(font.label, label);
}

static void draw_legend_item(SDL_Surface* dst, const char* label, uint32_t color,
	int x, int y, int h) {
	int sw = SCALE1(6);
	int gap = SCALE1(2);
	NEO_round_card_flat(dst, (SDL_Rect){x, y + (h - sw) / 2, sw, sw}, color,
		NEO_border_width(), MAX(2, SCALE1(1)));
	int ty = y + (h - TTF_FontHeight(font.label)) / 2;
	NEO_text(dst, font.label, label, x + sw + gap, ty, 0, NEO_color(NEO_INK_SOFT), -1);
}

static void draw_screen(SDL_Surface* dst, int show_setting) {
	int pad = SCALE1(PADDING);
	int inner = SCALE1(5);

	NEO_fill(dst, (SDL_Rect){0, 0, dst->w, dst->h}, NEO_color(NEO_BG));

	int hw = NEO_blitHardwareGroup(dst, show_setting);
	NEO_header(dst, "TOOL", "BATTERY", dst->w - pad - hw - SCALE1(12));

	// Charge-state tag in the gap between the header and the hardware pill.
	{
		const char* status = current_charging ? "CHARGING" : "ON BATTERY";
		int tag_h = SCALE1(12);
		int tag_w = NEO_tag_width(font.label, status);
		int header_right = pad + SCALE1(150);
		int hardware_left = dst->w - pad - hw;
		int gap = hardware_left - header_right;
		if (gap > tag_w + SCALE1(8)) {
			int tag_x = header_right + (gap - tag_w) / 2;
			int tag_y = pad + (NEO_HEADER_H - tag_h) / 2;
			NEO_tag(dst, font.label, status, tag_x, tag_y, tag_h,
				current_charging ? NEO_color(NEO_GREEN) : NEO_color(NEO_LILAC));
		}
	}

	int content_x = pad;
	int content_w = dst->w - pad * 2;
	int content_top = pad + NEO_HEADER_H + SCALE1(6);
	int content_bottom = dst->h - pad - NEO_HINT_H - SCALE1(6);
	int gap = SCALE1(5);
	int stat_h = SCALE1(50);
	int stat_w = (content_w - gap * 3) / 4;

	SDL_Rect stat_rects[4];
	for (int i = 0; i < 4; i++) {
		stat_rects[i].x = content_x + i * (stat_w + gap);
		stat_rects[i].y = content_top;
		stat_rects[i].w = stat_w;
		stat_rects[i].h = stat_h;
	}
	stat_rects[3].w = content_x + content_w - stat_rects[3].x;

	char value[32];

	// Current charge.
	snprintf(value, sizeof(value), "%d%%", current_level);
	NEO_StatCard current_card = {
		.label = "CURRENT",
		.value = value,
		.caption = NULL,
		.accent = NEO_color(NEO_YELLOW),
		.progress = current_level,
		.progress_fill = battery_fill_color(),
	};
	NEO_stat_card(dst, stat_rects[0], &current_card);

	// Elapsed time in the current charge state.
	if (current_charging) format_duration(charging_elapsed, value, sizeof(value));
	else format_duration(since_charge_seconds, value, sizeof(value));
	NEO_StatCard session_card = {
		.label = current_charging ? "CHARGING FOR" : "SINCE CHARGE",
		.value = value,
		.caption = row_count > 0 ? (current_charging ? "on charger" : "on battery") : "no history",
		.accent = NEO_color(NEO_LILAC),
		.progress = -1,
		.progress_fill = 0,
	};
	NEO_stat_card(dst, stat_rects[1], &session_card);

	// Remaining estimate (only meaningful while charging).
	const char* remaining_caption;
	if (row_count == 0) {
		snprintf(value, sizeof(value), "--");
		remaining_caption = "no history";
	}
	else if (current_charging) {
		if (remaining_seconds >= 0) {
			format_duration(remaining_seconds, value, sizeof(value));
			remaining_caption = "until full";
		}
		else {
			snprintf(value, sizeof(value), "--");
			remaining_caption = current_level >= 100 ? "fully charged" : "estimating";
		}
	}
	else {
		snprintf(value, sizeof(value), "--");
		remaining_caption = "while charging";
	}
	NEO_StatCard remaining_card = {
		.label = "REMAINING",
		.value = value,
		.caption = remaining_caption,
		.accent = NEO_color(NEO_CYAN),
		.progress = -1,
		.progress_fill = 0,
	};
	NEO_stat_card(dst, stat_rects[2], &remaining_card);

	// Longest recorded session between charges.
	format_duration(best_session_seconds, value, sizeof(value));
	NEO_StatCard best_card = {
		.label = "LONGEST",
		.value = value,
		.caption = "best session",
		.accent = NEO_color(NEO_GREEN),
		.progress = -1,
		.progress_fill = 0,
	};
	NEO_stat_card(dst, stat_rects[3], &best_card);

	// Battery usage chart card.
	int chart_y = content_top + stat_h + gap;
	int chart_h = content_bottom - chart_y;
	SDL_Rect chart = {content_x, chart_y, content_w, chart_h};
	NEO_card(dst, chart, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());

	int title_x = chart.x + inner;
	int top_y = chart.y + inner;
	int right_x = chart.x + chart.w - inner;
	int kicker_h = TTF_FontHeight(font.label);
	int title_y = top_y + kicker_h + SCALE1(1);
	int title_h = TTF_FontHeight(font.neoBold);
	int range_bottom = title_y + title_h;

	char range[64];
	format_range_title(range, sizeof(range));
	NEO_text(dst, font.label, "BATTERY USAGE", title_x, top_y, 0, NEO_color(NEO_INK_SOFT), -1);
	NEO_text(dst, font.neoBold, range, title_x, title_y, 0, NEO_color(NEO_INK), -1);

	// Zoom tags, ordered from the tightest to the widest view.
	int zoom_h = SCALE1(12);
	const char* zoom_text[ZOOM_COUNT] = { "4H", "8H", "16H" };
	const int zoom_value[ZOOM_COUNT] = { 2, 1, 0 };
	int zoom_w[ZOOM_COUNT];
	int zoom_total = 0;
	int zgap = SCALE1(2);
	for (int i = 0; i < ZOOM_COUNT; i++) {
		zoom_w[i] = NEO_tag_width(font.label, zoom_text[i]);
		zoom_total += zoom_w[i];
	}
	zoom_total += zgap * (ZOOM_COUNT - 1);
	int zx = right_x - zoom_total;
	for (int i = 0; i < ZOOM_COUNT; i++) {
		if (zoom_value[i] == current_zoom) {
			NEO_tag(dst, font.label, zoom_text[i], zx, top_y, zoom_h,
				NEO_color(NEO_YELLOW));
		}
		else {
			NEO_tag_colored(dst, font.label, zoom_text[i], zx, top_y, zoom_h,
				NEO_color(NEO_BG), NEO_color(NEO_INK));
		}
		zx += zoom_w[i] + zgap;
	}

	// Legend for the chart colors.
	{
		int legend_h = kicker_h;
		int legend_y = title_y + (title_h - legend_h) / 2;
		int w1 = legend_item_width("DISCHARGE");
		int w2 = legend_item_width("CHARGE");
		int lg = SCALE1(5);
		int lx = right_x - (w1 + lg + w2);
		draw_legend_item(dst, "DISCHARGE", NEO_color(NEO_BLUE), lx, legend_y, legend_h);
		draw_legend_item(dst, "CHARGE", NEO_color(NEO_GREEN), lx + w1 + lg, legend_y, legend_h);
	}

	// Plot geometry.
	int axis_h = TTF_FontHeight(font.label);
	int plot_top = range_bottom + SCALE1(4);
	int plot_bottom = chart.y + chart.h - inner - axis_h - SCALE1(2);
	int gutter = NEO_text_width(font.label, "100%") + SCALE1(4);
	int plot_x = title_x + gutter;
	int plot_w = right_x - plot_x;
	int plot_h = plot_bottom - plot_top;
	if (plot_h < SCALE1(20)) plot_h = SCALE1(20);
	if (plot_w < 1) plot_w = 1;

	int span = view_spans[current_zoom];
	int scroll = current_page * span;
	uint32_t paper = NEO_color(NEO_PAPER);
	uint32_t discharge_color = NEO_color(NEO_BLUE);
	uint32_t charge_color = NEO_color(NEO_GREEN);
	int line_thickness = MAX(4, SCALE1(1));

	// Area under the battery curve.
	for (int px = 0; px < plot_w; px++) {
		int age = scroll;
		if (plot_w > 1)
			age += (int)((long long)span * (plot_w - 1 - px) / (plot_w - 1));
		int level, charging;
		if (!sample_age(age, &level, &charging)) continue;
		int gy = plot_bottom - level * plot_h / 100;
		if (gy < plot_top) gy = plot_top;
		if (gy > plot_bottom) gy = plot_bottom;
		uint32_t color = charging ? charge_color : discharge_color;
		uint32_t fill = NEO_color_mix(color, paper, 0.72f);
		if (gy < plot_bottom)
			NEO_fill(dst, (SDL_Rect){plot_x + px, gy, 1, plot_bottom - gy}, fill);
	}

	// Grid and y-axis labels.
	uint32_t grid_rgba = (NEO_color(NEO_INK) & 0xffffff00u) | 0x33u;
	int grid_px = 2;
	for (int i = 1; i < 4; i++) {
		int gx = plot_x + plot_w * i / 4;
		NEO_fill_alpha(dst, (SDL_Rect){gx, plot_top, grid_px, plot_h}, grid_rgba);
	}
	const int y_levels[5] = { 100, 75, 50, 25, 0 };
	for (int i = 0; i < 5; i++) {
		int gy = plot_bottom - y_levels[i] * plot_h / 100;
		NEO_fill_alpha(dst, (SDL_Rect){plot_x, gy, plot_w, grid_px}, grid_rgba);
		char label[8];
		snprintf(label, sizeof(label), "%d%%", y_levels[i]);
		int label_y = gy - axis_h / 2;
		if (label_y < plot_top) label_y = plot_top;
		if (label_y > plot_bottom - axis_h) label_y = plot_bottom - axis_h;
		NEO_text(dst, font.label, label, plot_x - SCALE1(3), label_y, 0, NEO_color(NEO_INK_SOFT), 1);
	}

	// Battery curve on top of the area and grid.
	{
		int prev_valid = 0;
		int prev_y = 0;
		for (int px = 0; px < plot_w; px++) {
			int age = scroll;
			if (plot_w > 1)
				age += (int)((long long)span * (plot_w - 1 - px) / (plot_w - 1));
			int level, charging;
			if (!sample_age(age, &level, &charging)) {
				prev_valid = 0;
				continue;
			}
			int gy = plot_bottom - level * plot_h / 100;
			if (gy < plot_top) gy = plot_top;
			if (gy > plot_bottom) gy = plot_bottom;
			uint32_t color = charging ? charge_color : discharge_color;
			int x = plot_x + px;
			if (prev_valid && gy != prev_y) {
				int y0 = MIN(prev_y, gy);
				int y1 = MAX(prev_y, gy);
				NEO_fill(dst, (SDL_Rect){x - line_thickness / 2, y0, line_thickness, y1 - y0}, color);
			}
			NEO_fill(dst, (SDL_Rect){x, gy - line_thickness / 2, 1, line_thickness}, color);
			prev_y = gy;
			prev_valid = 1;
		}
	}

	if (row_count == 0) {
		int msg_h = TTF_FontHeight(font.neoBold);
		int msg_y = plot_top + (plot_h - msg_h) / 2 - SCALE1(2);
		NEO_text(dst, font.neoBold, "No battery history yet", plot_x, msg_y, plot_w,
			NEO_color(NEO_INK_SOFT), 0);
		NEO_text(dst, font.label, "Usage is recorded automatically.", plot_x,
			msg_y + msg_h + SCALE1(1), plot_w, NEO_color(NEO_INK_SOFT), 0);
	}

	// X-axis labels.
	for (int i = 0; i <= 4; i++) {
		int age = scroll + (int)((long long)span * (4 - i) / 4);
		char label[16];
		format_axis_label(age, label, sizeof(label));
		int lx = plot_x + plot_w * i / 4;
		int ly = plot_bottom + SCALE1(2);
		int align = i == 0 ? -1 : (i == 4 ? 1 : 0);
		NEO_text(dst, font.label, label, lx, ly, 0, NEO_color(NEO_INK_SOFT), align);
	}

	if (show_setting) {
		NEO_blitHardwareHints(dst, show_setting);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "L/R", "SCROLL", "L1/R1", "ZOOM", NULL }, 0, dst, 0);
	}
	NEO_blitButtonGroup((char*[]){ "B", "BACK", NULL }, 1, dst, 1);
}

int main(int argc, char* argv[]) {
	(void)argc;
	(void)argv;
	InitSettings();

	PWR_setCPUSpeed(CPU_SPEED_AUTO);
	device_model = PLAT_getModel();

	GFX_UI_NEO = 1;
	screen = GFX_init(MODE_MAIN);
	GFX_setClearColor(0xff000000U | (NEO_color(NEO_BG) >> 8));
	PAD_init();
	PWR_init();

	signal(SIGINT, sigHandler);
	signal(SIGTERM, sigHandler);

	current_level = PWR_getBattery();
	if (current_level < 0) current_level = 0;
	if (current_level > 100) current_level = 100;
	current_charging = PWR_isCharging() ? 1 : 0;
	load_battery_data();
	if (current_page > max_page_for_zoom()) current_page = max_page_for_zoom();

	int dirty = 1;
	int show_setting = 0;
	int was_online = PWR_isOnline();
	int had_bt = PLAT_btIsConnected();
	uint32_t next_refresh = SDL_GetTicks() + REFRESH_MS;

	while (!quit) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;

		if (!PAD_justPressed(BTN_MENU)) {
			if (PAD_justRepeated(BTN_LEFT)) {
				if (current_page < max_page_for_zoom()) {
					current_page++;
					dirty = 1;
				}
			}
			else if (PAD_justRepeated(BTN_RIGHT)) {
				if (current_page > 0) {
					current_page--;
					dirty = 1;
				}
			}
			else if (PAD_justPressed(BTN_B)) {
				quit = true;
			}
			else if (PAD_justPressed(BTN_L1) || PAD_justPressed(BTN_L2)) {
				// Move the zoom selection left, toward 4H.
				if (current_zoom < ZOOM_COUNT - 1) {
					current_page = 0;
					current_zoom++;
					dirty = 1;
				}
			}
			else if (PAD_justPressed(BTN_R1) || PAD_justPressed(BTN_R2)) {
				// Move the zoom selection right, toward 16H.
				if (current_zoom > 0) {
					current_page = 0;
					current_zoom--;
					dirty = 1;
				}
			}
		}

		PWR_update(&dirty, &show_setting, NULL, NULL);

		int is_online = PWR_isOnline();
		if (was_online != is_online) {
			dirty = 1;
			was_online = is_online;
		}
		int has_bt = PLAT_btIsConnected();
		if (had_bt != has_bt) {
			dirty = 1;
			had_bt = has_bt;
		}

		uint32_t now = SDL_GetTicks();
		if ((int32_t)(now - next_refresh) >= 0) {
			next_refresh = now + REFRESH_MS;
			if (load_battery_data()) dirty = 1;
			int max_page = max_page_for_zoom();
			if (current_page > max_page) {
				current_page = max_page;
				dirty = 1;
			}
		}

		if (dirty) {
			GFX_clear(screen);
			draw_screen(screen, show_setting);
			GFX_flip(screen);
			dirty = 0;
		}
		else {
			GFX_sync();
		}

		if (GFX_hdmiChanged()) quit = true;
	}

	QuitSettings();
	PWR_quit();
	PAD_quit();
	GFX_quit();

	return EXIT_SUCCESS;
}
