// Input - Neo controller tester for NextUI.
//
// Every button is a recessed keycap that fills with its accent color while
// pressed; the analog sticks move a knob inside a circular well and report
// their live axis values. Hardware that lacks a group simply omits it.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <msettings.h>

#include "sdl.h"
#include "defines.h"
#include "api.h"
#include "utils.h"
#include "neo.h"

#define STICK_AXIS_MAX 32767

typedef struct {
	const char* label;
	int btn;
	uint32_t accent_role;
} PadKey;

typedef struct {
	int has_L2, has_R2;
	int has_L3, has_R3;
	int has_L4, has_R4;
	int has_volume;
	int has_menu, has_power;
} PadHardware;

typedef struct {
	int pad;
	int inner;
	int gap;
	int content_x;
	int content_w;
	int content_top;
	int content_bottom;
	int top_h;
	int main_h;
	int stick_h;
	SDL_Rect l_shoulder;
	SDL_Rect r_shoulder;
	SDL_Rect dpad_card;
	SDL_Rect face_card;
	SDL_Rect sys_card;
	SDL_Rect l_stick;
	SDL_Rect r_stick;
} InputLayout;

static InputLayout layout;
static PadHardware hw;

static uint32_t accent(PadKey key) {
	return NEO_color(key.accent_role);
}

static void compute_layout(SDL_Surface* screen) {
	int pad = SCALE1(PADDING);
	layout.pad = pad;
	layout.inner = SCALE1(4);
	layout.gap = SCALE1(4);
	layout.content_x = pad;
	layout.content_w = screen->w - pad * 2;
	layout.content_top = NEO_LIST_TOP;
	layout.content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int content_h = layout.content_bottom - layout.content_top;
	if (content_h < SCALE1(80)) content_h = SCALE1(80);

	int gap = layout.gap;
	int has_sticks = hw.has_L3 || hw.has_R3;
	int top_h = 0;
	int main_h = 0;
	int stick_h = 0;
	if (has_sticks) {
		top_h = content_h * 20 / 100;
		stick_h = content_h * 24 / 100;
		int min_top = SCALE1(22);
		int min_stick = SCALE1(26);
		int min_main = SCALE1(48);
		if (top_h < min_top) top_h = min_top;
		if (stick_h < min_stick) stick_h = min_stick;
		main_h = content_h - top_h - stick_h - gap * 2;
		if (main_h < min_main) {
			main_h = min_main;
			int excess = top_h + stick_h + gap * 2 + main_h - content_h;
			if (excess > 0 && stick_h > min_stick) {
				int take = MIN(excess, stick_h - min_stick);
				stick_h -= take;
				excess -= take;
			}
			if (excess > 0 && top_h > min_top) {
				int take = MIN(excess, top_h - min_top);
				top_h -= take;
			}
		}
	}
	else {
		top_h = content_h * 22 / 100;
		if (top_h < SCALE1(24)) top_h = SCALE1(24);
		main_h = content_h - top_h - gap;
		if (main_h < SCALE1(48)) main_h = SCALE1(48);
	}
	layout.top_h = top_h;
	layout.main_h = main_h;
	layout.stick_h = stick_h;

	int y = layout.content_top;
	int half_w = (layout.content_w - gap) / 2;
	layout.l_shoulder = (SDL_Rect){layout.content_x, y, half_w, top_h};
	layout.r_shoulder = (SDL_Rect){
		layout.content_x + half_w + gap, y,
		layout.content_w - half_w - gap, top_h
	};
	y += top_h + gap;

	int dpad_w = (layout.content_w - gap * 2) * 29 / 100;
	int face_w = dpad_w;
	int sys_w = layout.content_w - gap * 2 - dpad_w - face_w;
	layout.dpad_card = (SDL_Rect){layout.content_x, y, dpad_w, main_h};
	layout.face_card = (SDL_Rect){
		layout.content_x + dpad_w + gap, y, face_w, main_h
	};
	layout.sys_card = (SDL_Rect){
		layout.content_x + dpad_w + face_w + gap * 2, y, sys_w, main_h
	};
	y += main_h + gap;

	if (has_sticks) {
		if (hw.has_L3 && hw.has_R3) {
			layout.l_stick = (SDL_Rect){layout.content_x, y, half_w, stick_h};
			layout.r_stick = (SDL_Rect){
				layout.content_x + half_w + gap, y,
				layout.content_w - half_w - gap, stick_h
			};
		}
		else {
			layout.l_stick = (SDL_Rect){layout.content_x, y, layout.content_w, stick_h};
			layout.r_stick = layout.l_stick;
		}
	}
	else {
		layout.l_stick = (SDL_Rect){0, 0, 0, 0};
		layout.r_stick = (SDL_Rect){0, 0, 0, 0};
	}
}

static void draw_card_tag(SDL_Surface* dst, SDL_Rect card, const char* label,
		uint32_t accent_color) {
	int tag_h = SCALE1(11);
	NEO_tag(dst, font.label, label,
		card.x + layout.inner, card.y + layout.inner, tag_h, accent_color);
}

static void draw_key(SDL_Surface* dst, int x, int y, int w, int h, PadKey key,
		TTF_Font* text_font) {
	SDL_Rect r = {x, y, w, h};
	NEO_keycap(dst, r, key.label, PAD_isPressed(key.btn) != 0,
		accent(key), text_font);
}

static void draw_shoulder_card(SDL_Surface* dst, SDL_Rect card, const char* tag,
		uint32_t tag_accent, PadKey* keys, int count) {
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = layout.inner;
	int gap = SCALE1(4);
	int tag_h = SCALE1(11);
	NEO_card(dst, card, NEO_color(NEO_PAPER), border, shadow);
	int tag_w = NEO_tag(dst, font.label, tag, card.x + inner,
		card.y + (card.h - tag_h) / 2, tag_h, tag_accent);

	int available_h = card.h - inner * 2 - shadow;
	if (available_h < SCALE1(10)) available_h = SCALE1(10);
	int available_w = card.w - inner * 2 - tag_w - gap;
	if (available_w < SCALE1(20)) available_w = SCALE1(20);
	int key = available_h;
	int max_key = SCALE1(24);
	if (key > max_key) key = max_key;
	if (count > 0) {
		int width_limited = (available_w - (count - 1) * gap) / count;
		if (width_limited < key) key = width_limited;
	}
	if (key < SCALE1(10)) key = SCALE1(10);

	int total_w = count * key + (count - 1) * gap;
	int x = card.x + card.w - inner - total_w;
	int y = card.y + (card.h - key - shadow) / 2;
	if (y < card.y + inner) y = card.y + inner;
	for (int i = 0; i < count; i++) {
		draw_key(dst, x + i * (key + gap), y, key, key, keys[i], font.neoBold);
	}
}

static void draw_diamond_card(SDL_Surface* dst, SDL_Rect card, const char* tag,
		uint32_t tag_accent, PadKey top, PadKey left, PadKey right, PadKey bottom) {
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = layout.inner;
	int gap = SCALE1(3);
	NEO_card(dst, card, NEO_color(NEO_PAPER), border, shadow);
	draw_card_tag(dst, card, tag, tag_accent);

	int tag_h = SCALE1(11);
	int region_top = card.y + inner + tag_h + gap;
	int region_bottom = card.y + card.h - inner;
	int region_h = region_bottom - region_top;
	if (region_h < SCALE1(30)) region_h = SCALE1(30);
	int region_w = card.w - inner * 2;
	if (region_w < SCALE1(30)) region_w = SCALE1(30);

	int key_gap = SCALE1(2);
	int key_from_h = (region_h - shadow - key_gap * 2) / 3;
	int key_from_w = (region_w - key_gap * 2) / 3;
	int key = MIN(key_from_h, key_from_w);
	if (key < SCALE1(8)) key = SCALE1(8);
	int total_w = key * 3 + key_gap * 2;
	int total_h = total_w;
	int x0 = card.x + (card.w - total_w) / 2;
	int y0 = region_top + (region_h - total_h - shadow) / 2;
	if (y0 < region_top) y0 = region_top;

	SDL_Rect pivot_cell = {
		x0 + key + key_gap, y0 + key + key_gap, key, key
	};
	int pivot_d = MAX(SCALE1(6), key * 55 / 100);
	SDL_Rect pivot = {
		pivot_cell.x + (key - pivot_d) / 2,
		pivot_cell.y + (key - pivot_d) / 2,
		pivot_d, pivot_d
	};
	NEO_round_card_flat(dst, pivot, NEO_color(NEO_MUTED), border, pivot_d / 2);

	int cx = x0 + key + key_gap;
	int cy = y0 + key + key_gap;
	draw_key(dst, cx, y0, key, key, top, font.neoBold);
	draw_key(dst, x0, cy, key, key, left, font.neoBold);
	draw_key(dst, x0 + (key + key_gap) * 2, cy, key, key, right, font.neoBold);
	draw_key(dst, cx, y0 + (key + key_gap) * 2, key, key, bottom, font.neoBold);
}

static void draw_system_card(SDL_Surface* dst, SDL_Rect card) {
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = layout.inner;
	int gap = SCALE1(3);
	NEO_card(dst, card, NEO_color(NEO_PAPER), border, shadow);
	draw_card_tag(dst, card, "SYSTEM", NEO_color(NEO_GREEN));

	PadKey rows[3][2];
	int counts[3] = {0, 0, 0};
	int row_count = 0;

	if (hw.has_volume) {
		rows[row_count][0] = (PadKey){"VOL-", BTN_MINUS, NEO_BLUE};
		rows[row_count][1] = (PadKey){"VOL+", BTN_PLUS, NEO_CYAN};
		counts[row_count++] = 2;
	}
	if (hw.has_menu || hw.has_power) {
		int c = 0;
		if (hw.has_menu && hw.has_power) {
			rows[row_count][c++] = (PadKey){"MENU", BTN_MENU, NEO_ORANGE};
			rows[row_count][c++] = (PadKey){"POWER", BTN_POWER, NEO_RED};
		}
		else if (hw.has_menu) {
			rows[row_count][c++] = (PadKey){"MENU", BTN_MENU, NEO_ORANGE};
		}
		else {
			rows[row_count][c++] = (PadKey){"POWER", BTN_POWER, NEO_RED};
		}
		counts[row_count++] = c;
	}
	rows[row_count][0] = (PadKey){"SELECT", BTN_SELECT, NEO_LILAC};
	rows[row_count][1] = (PadKey){"START", BTN_START, NEO_GREEN};
	counts[row_count++] = 2;

	int tag_h = SCALE1(11);
	int region_top = card.y + inner + tag_h + gap;
	int region_bottom = card.y + card.h - inner;
	int region_h = region_bottom - region_top;
	if (region_h < SCALE1(30)) region_h = SCALE1(30);
	int region_w = card.w - inner * 2;
	if (region_w < SCALE1(30)) region_w = SCALE1(30);

	int key_gap = SCALE1(2);
	int col_gap = SCALE1(3);
	int key_h = (region_h - shadow - key_gap * (row_count - 1)) / row_count;
	int max_h = SCALE1(26);
	if (key_h > max_h) key_h = max_h;
	if (key_h < SCALE1(12)) key_h = SCALE1(12);
	int total_h = key_h * row_count + key_gap * (row_count - 1);
	int y = region_top + (region_h - total_h - shadow) / 2;
	if (y < region_top) y = region_top;

	int col_w = (region_w - col_gap) / 2;
	if (col_w < SCALE1(24)) col_w = SCALE1(24);
	for (int i = 0; i < row_count; i++) {
		if (counts[i] == 2) {
			draw_key(dst, card.x + inner, y, col_w, key_h, rows[i][0], font.neoBold);
			draw_key(dst, card.x + inner + col_w + col_gap, y, col_w, key_h,
				rows[i][1], font.neoBold);
		}
		else {
			int x = card.x + inner + (region_w - col_w) / 2;
			draw_key(dst, x, y, col_w, key_h, rows[i][0], font.neoBold);
		}
		y += key_h + key_gap;
	}
}

static void draw_stick_card(SDL_Surface* dst, SDL_Rect card, const char* tag,
		uint32_t tag_accent, int btn, PAD_Axis axis) {
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = layout.inner;
	int gap = SCALE1(4);
	int tag_h = SCALE1(11);
	NEO_card(dst, card, NEO_color(NEO_PAPER), border, shadow);
	int tag_w = NEO_tag(dst, font.label, tag, card.x + inner,
		card.y + (card.h - tag_h) / 2, tag_h, tag_accent);

	char xtext[32], ytext[32], sample[32];
	snprintf(xtext, sizeof(xtext), "X %+d", axis.x);
	snprintf(ytext, sizeof(ytext), "Y %+d", axis.y);
	snprintf(sample, sizeof(sample), "X %+d", STICK_AXIS_MAX);
	int coord_w = NEO_text_width(font.label, sample);
	int coord_x = card.x + card.w - inner - coord_w;

	int well_d = card.h - inner * 2;
	if (well_d < SCALE1(18)) well_d = SCALE1(18);
	int area_x = card.x + inner + tag_w + gap;
	int area_right = coord_x - gap;
	int well_x;
	if (area_right - area_x > well_d) {
		well_x = area_x + (area_right - area_x - well_d) / 2;
	}
	else {
		well_x = area_x;
	}
	int well_y = card.y + (card.h - well_d) / 2;
	SDL_Rect well = {well_x, well_y, well_d, well_d};
	NEO_round_card_flat(dst, well, NEO_color(NEO_MUTED), border, well_d / 2);

	int mark = MAX(SCALE1(2), well_d / 20);
	NEO_round_fill(dst,
		(SDL_Rect){well.x + (well_d - mark) / 2, well.y + (well_d - mark) / 2, mark, mark},
		mark / 2, NEO_color(NEO_INK_SOFT));

	int knob_d = well_d * 46 / 100;
	if (knob_d < SCALE1(8)) knob_d = SCALE1(8);
	int travel = (well_d - knob_d) / 2 - border - SCALE1(1);
	if (travel < 0) travel = 0;
	int dx = axis.x * travel / STICK_AXIS_MAX;
	int dy = axis.y * travel / STICK_AXIS_MAX;
	if (dx < -travel) dx = -travel;
	else if (dx > travel) dx = travel;
	if (dy < -travel) dy = -travel;
	else if (dy > travel) dy = travel;
	int pressed = PAD_isPressed(btn) != 0;
	uint32_t fill = pressed ? NEO_color(NEO_YELLOW) : tag_accent;
	SDL_Rect knob = {
		well.x + (well_d - knob_d) / 2 + dx,
		well.y + (well_d - knob_d) / 2 + dy,
		knob_d, knob_d
	};
	NEO_round_card(dst, knob, fill, border, shadow, knob_d / 2);

	int line_h = TTF_FontHeight(font.label);
	int block_h = line_h * 2 + SCALE1(1);
	int cy = card.y + (card.h - block_h) / 2;
	NEO_text(dst, font.label, xtext, coord_x, cy, coord_w,
		NEO_color(NEO_INK_SOFT), 1);
	NEO_text(dst, font.label, ytext, coord_x, cy + line_h + SCALE1(1),
		coord_w, NEO_color(NEO_INK_SOFT), 1);
}

static void draw_live_tag(SDL_Surface* dst, int hardware_w) {
	int pad = SCALE1(PADDING);
	int tag_h = SCALE1(12);
	int tag_w = NEO_tag_width(font.label, "LIVE");
	int hw_left = dst->w - pad - hardware_w;
	int x = hw_left - tag_w - SCALE1(8);
	int y = pad + (NEO_HEADER_H - tag_h) / 2;
	if (x > pad + SCALE1(164)) {
		NEO_tag(dst, font.label, "LIVE", x, y, tag_h, NEO_color(NEO_GREEN));
	}
}

static void draw_main(SDL_Surface* dst, int show_setting) {
	NEO_fill(dst, (SDL_Rect){0, 0, dst->w, dst->h}, NEO_color(NEO_BG));
	int margin = SCALE1(PADDING);
	int hardware_w = NEO_blitHardwareGroup(dst, show_setting);
	NEO_header(dst, "TOOL", "INPUT", dst->w - margin - hardware_w - SCALE1(12));
	draw_live_tag(dst, hardware_w);

	PadKey left_keys[3];
	int left_count = 0;
	left_keys[left_count++] = (PadKey){"L1", BTN_L1, NEO_LILAC};
	if (hw.has_L2) left_keys[left_count++] = (PadKey){"L2", BTN_L2, NEO_LILAC};
	if (hw.has_L4) left_keys[left_count++] = (PadKey){"L4", BTN_L4, NEO_LILAC};
	draw_shoulder_card(dst, layout.l_shoulder, "L SHOULDER", NEO_color(NEO_LILAC),
		left_keys, left_count);

	PadKey right_keys[3];
	int right_count = 0;
	right_keys[right_count++] = (PadKey){"R1", BTN_R1, NEO_CYAN};
	if (hw.has_R2) right_keys[right_count++] = (PadKey){"R2", BTN_R2, NEO_CYAN};
	if (hw.has_R4) right_keys[right_count++] = (PadKey){"R4", BTN_R4, NEO_CYAN};
	draw_shoulder_card(dst, layout.r_shoulder, "R SHOULDER", NEO_color(NEO_CYAN),
		right_keys, right_count);

	PadKey up = {"U", BTN_DPAD_UP, NEO_YELLOW};
	PadKey down = {"D", BTN_DPAD_DOWN, NEO_YELLOW};
	PadKey left = {"L", BTN_DPAD_LEFT, NEO_YELLOW};
	PadKey right = {"R", BTN_DPAD_RIGHT, NEO_YELLOW};
	draw_diamond_card(dst, layout.dpad_card, "D-PAD", NEO_color(NEO_YELLOW),
		up, left, right, down);

	PadKey x = {"X", BTN_X, NEO_BLUE};
	PadKey y = {"Y", BTN_Y, NEO_YELLOW};
	PadKey a = {"A", BTN_A, NEO_GREEN};
	PadKey b = {"B", BTN_B, NEO_RED};
	draw_diamond_card(dst, layout.face_card, "FACE", NEO_color(NEO_ORANGE),
		x, y, a, b);

	draw_system_card(dst, layout.sys_card);

	if (hw.has_L3 && hw.has_R3) {
		draw_stick_card(dst, layout.l_stick, "L STICK", NEO_color(NEO_LILAC),
			BTN_L3, pad.laxis);
		draw_stick_card(dst, layout.r_stick, "R STICK", NEO_color(NEO_CYAN),
			BTN_R3, pad.raxis);
	}
	else if (hw.has_L3) {
		draw_stick_card(dst, layout.l_stick, "L STICK", NEO_color(NEO_LILAC),
			BTN_L3, pad.laxis);
	}
	else if (hw.has_R3) {
		draw_stick_card(dst, layout.l_stick, "R STICK", NEO_color(NEO_CYAN),
			BTN_R3, pad.raxis);
	}

	if (show_setting && !GetHDMI()) NEO_blitHardwareHints(dst, show_setting);
	NEO_blitButtonGroup((char*[]){"SELECT+START", "EXIT", NULL}, 1, dst, 1);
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
	PAD_setUIFeedback(0); // button tester must stay silent while checking inputs
	PWR_init();

	hw.has_L2 = (BUTTON_L2!=BUTTON_NA || CODE_L2!=CODE_NA || JOY_L2!=JOY_NA || AXIS_L2!=AXIS_NA);
	hw.has_R2 = (BUTTON_R2!=BUTTON_NA || CODE_R2!=CODE_NA || JOY_R2!=JOY_NA || AXIS_R2!=AXIS_NA);
	hw.has_L3 = (BUTTON_L3!=BUTTON_NA || CODE_L3!=CODE_NA || JOY_L3!=JOY_NA);
	hw.has_R3 = (BUTTON_R3!=BUTTON_NA || CODE_R3!=CODE_NA || JOY_R3!=JOY_NA);
	hw.has_L4 = (BUTTON_L4!=BUTTON_NA || CODE_L4!=CODE_NA || JOY_L4!=JOY_NA);
	hw.has_R4 = (BUTTON_R4!=BUTTON_NA || CODE_R4!=CODE_NA || JOY_R4!=JOY_NA);
	hw.has_volume = (BUTTON_PLUS!=BUTTON_NA || CODE_PLUS!=CODE_NA || JOY_PLUS!=JOY_NA);
	hw.has_power = HAS_POWER_BUTTON;
	hw.has_menu = HAS_MENU_BUTTON;

	compute_layout(screen);

	int quit = 0;
	int dirty = 1;
	int show_setting = 0;
	PAD_Axis last_laxis = {0, 0};
	PAD_Axis last_raxis = {0, 0};

	while (!quit) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;

		if (PAD_anyPressed() || PAD_anyJustReleased()) dirty = 1;
		if (pad.laxis.x != last_laxis.x || pad.laxis.y != last_laxis.y ||
				pad.raxis.x != last_raxis.x || pad.raxis.y != last_raxis.y) {
			dirty = 1;
			last_laxis = pad.laxis;
			last_raxis = pad.raxis;
		}
		if (PAD_isPressed(BTN_SELECT) && PAD_isPressed(BTN_START)) quit = 1;

		PWR_update(&dirty, &show_setting, NULL, NULL);

		if (dirty) {
			draw_main(screen, show_setting);
			GFX_flip(screen);
			dirty = 0;
		}
		else {
			GFX_sync();
		}
	}

	QuitSettings();
	PWR_quit();
	PAD_quit();
	GFX_quit();

	return EXIT_SUCCESS;
}
