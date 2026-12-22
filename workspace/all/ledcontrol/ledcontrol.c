// LedControl - Neo RGB lighting editor for NextUI.
//
// The top card shows the selected light, its position and a live colour
// swatch. The settings below use the shared Neo rows with the same bounce
// animation as the rest of the UI, and a paper hint card explains the
// selected setting.

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <msettings.h>

#include "sdl.h"
#include "defines.h"
#include "api.h"
#include "utils.h"
#include "config.h"
#include "neo.h"
#include "feedback_audio.h"

#define NUM_MAIN_OPTIONS 5
#define NROF_TRIGGERS 14

const char* lightnames[5];
const char* triggernames[] = {
	"B", "A", "Y", "X", "L", "R", "FN1", "FN2",
	"MENU", "SELECT", "START", "ALL", "LR", "DPAD"
};
const char* effect_names[] = {
	"Linear", "Breathe", "Interval Breathe", "Static",
	"Blink 1", "Blink 2", "Blink 3", "Rainbow", "Twinkle",
	"Fire", "Glitter", "NeonGlow", "Firefly", "Aurora", "Reactive"
};
const char* topbar_effect_names[] = {
	"Linear", "Breathe", "Interval Breathe", "Static",
	"Blink 1", "Blink 2", "Blink 3", "Rainbow", "Twinkle",
	"Fire", "Glitter", "NeonGlow", "Firefly", "Aurora", "Reactive",
	"Topbar Rainbow", "Topbar night"
};
const char* lr_effect_names[] = {
	"Linear", "Breathe", "Interval Breathe", "Static",
	"Blink 1", "Blink 2", "Blink 3", "Rainbow", "Twinkle",
	"Fire", "Glitter", "NeonGlow", "Firefly", "Aurora", "Reactive",
	"LR Rainbow", "LR Reactive"
};

typedef struct {
	int pad;
	int content_x;
	int content_w;
	int content_top;
	int content_bottom;
	int light_h;
	int gap;
	int hint_h;
	int row_h;
	SDL_Rect light_card;
	SDL_Rect rows[NUM_MAIN_OPTIONS];
	SDL_Rect hint_card;
} LedLayout;

static LedLayout layout;
static int combined_brightness = 0;
static int num_lights = 0;
static int selected_light = 0;
static int selected_setting = 0;
static int show_setting = 0;
static NEO_Shake row_shake = {0};
static int row_shake_axis = 1;
static NEO_Shake light_shake = {0};

// Resolves an effect id to the index the platform's effect list holds it at,
// so left/right walk the list the hardware actually supports. Falls back to the
// first entry for ids that aren't offered here (a settings file carried over
// from another device, or one of the profile-only ids).
static int effect_index_of(int effect_id) {
	int count = PLAT_getLedEffectCount();
	for (int i = 0; i < count; ++i) {
		if (PLAT_getLedEffectId(i) == effect_id) return i;
	}
	return 0;
}

// Platforms that don't name their own effects keep the historical tables below.
static const char* effect_name_for(int light_index, int effect_id) {
	const char* name = PLAT_getLedEffectName(effect_id);
	if (name) return name;

	const char** table = effect_names;
	int count = sizeof(effect_names) / sizeof(effect_names[0]);
	if (light_index == 3) {
		table = lr_effect_names;
		count = sizeof(lr_effect_names) / sizeof(lr_effect_names[0]);
	}
	else if (light_index == 2) {
		table = topbar_effect_names;
		count = sizeof(topbar_effect_names) / sizeof(topbar_effect_names[0]);
	}
	// effect comes from a user-editable ini, so it can be anything
	if (effect_id < 1 || effect_id > count) return "Unknown";
	return table[effect_id - 1];
}

static void save_settings(void) {
	LOG_debug("saving settings plat\n");
	char diskfilename[256];
	int maxlights = LEDS_getCount();
	snprintf(diskfilename, sizeof(diskfilename), SHARED_USERDATA_PATH "/%s",
		PLAT_getLedSettingsFile());

	FILE* file = fopen(diskfilename, "w");
	if (file == NULL) {
		perror("Unable to open settings file for writing");
	}
	else {
		LOG_debug("saving leds!\n");
		for (int i = 0; i < maxlights; ++i) {
			fprintf(file, "[%s]\n", lightsDefault[i].name);
			fprintf(file, "effect=%d\n", lightsDefault[i].effect);
			fprintf(file, "color1=0x%06X\n", lightsDefault[i].color1);
			fprintf(file, "color2=0x%06X\n", lightsDefault[i].color2);
			fprintf(file, "speed=%d\n", lightsDefault[i].speed);
			fprintf(file, "brightness=%d\n", lightsDefault[i].brightness);
			fprintf(file, "trigger=%d\n", lightsDefault[i].trigger);
			fprintf(file, "filename=%s\n", lightsDefault[i].filename);
			fprintf(file, "inbrightness=%i\n", lightsDefault[i].inbrightness);
			fprintf(file, "\n");
		}
		fclose(file);
	}
}

static int handle_light_input(LightSettings* light, int setting) {
	static const uint32_t bright_colors[] = {
		// Blues
		0x000011, 0x000022, 0x000033, 0x000044, 0x000055, 0x000066,
		0x000077, 0x000088, 0x000099, 0x0000AA, 0x0000BB, 0x0000CC,
		0x3366FF, 0x4D7AFF, 0x6699FF, 0x80B3FF, 0x99CCFF, 0xB3D9FF, 0x0000FF,
		// Cyan
		0x001111, 0x002222, 0x003333, 0x004444, 0x005555, 0x006666,
		0x007777, 0x008888, 0x009999, 0x00AAAA, 0x00BBBB, 0x00CCCC,
		0x33FFFF, 0x4DFFFF, 0x66FFFF, 0x80FFFF, 0x99FFFF, 0xB3FFFF, 0x00FFFF,
		// Green
		0x001100, 0x002200, 0x003300, 0x004400, 0x005500, 0x006600,
		0x007700, 0x008800, 0x009900, 0x00AA00, 0x00BB00, 0x00CC00,
		0x33FF33, 0x4DFF4D, 0x66FF66, 0x80FF80, 0x99FF99, 0xB3FFB3, 0x00FF00,
		// Magenta
		0x110011, 0x220022, 0x330033, 0x440044, 0x550055, 0x660066,
		0x770077, 0x880088, 0x990099, 0xAA00AA, 0xBB00BB, 0xCC00CC,
		0xFF33FF, 0xFF4DFF, 0xFF66FF, 0xFF80FF, 0xFF99FF, 0xFFB3FF, 0xFF00FF,
		// Purple
		0x220044, 0x330066, 0x440088, 0x5500AA, 0x6600CC, 0x7700DD,
		0x8800EE, 0x9900FF, 0xAA00FF, 0xBB00FF, 0xCC00FF, 0x8833FF,
		0x994DFF, 0xAA66FF, 0xBB80FF, 0xCC99FF, 0xDDB3FF,
		// Red
		0x220000, 0x440000, 0x660000, 0x880000, 0xAA0000, 0xCC0000,
		0xFF3333, 0xFF4D4D, 0xFF6666, 0xFF8080, 0xFF9999, 0xFFB3B3, 0xFF0000,
		// Yellow
		0x222200, 0x444400, 0x666600, 0x888800, 0xAAAA00, 0xCCCC00,
		0xFFFF33, 0xFFFF4D, 0xFFFF66, 0xFFFF80, 0xFFFF99, 0xFFFFB3, 0xFFFF00,
		// Orange
		0x331100, 0x662200, 0x993300, 0xCC4400, 0xFF5500, 0xFF6600,
		0xFF7711, 0xFF8822, 0xFF9933, 0xFFAA44, 0xFFBB55, 0xFFCC66,
		0xFFDD77, 0xFFEE88,
		// White to Black Gradient
		0x000000, 0x111111, 0x222222, 0x333333, 0x444444, 0x555555,
		0x666666, 0x777777, 0x888888, 0x999999, 0xAAAAAA, 0xBBBBBB,
		0xCCCCCC, 0xDDDDDD, 0xFFFFFF
	};
	const int num_bright_colors = sizeof(bright_colors) / sizeof(bright_colors[0]);
	int old_effect = light->effect;
	int old_color1 = light->color1;
	int old_speed = light->speed;
	int old_brightness = light->brightness;
	int old_inbrightness = light->inbrightness;
	int old_trigger = light->trigger;

	switch (setting) {
	case 0: { // Effect
		int effect_count = PLAT_getLedEffectCount();
		if (effect_count > 0 && PAD_justPressed(BTN_RIGHT)) {
			int index = (effect_index_of(light->effect) + 1) % effect_count;
			light->effect = PLAT_getLedEffectId(index);
		}
		else if (effect_count > 0 && PAD_justPressed(BTN_LEFT)) {
			int index = (effect_index_of(light->effect) - 1 + effect_count) % effect_count;
			light->effect = PLAT_getLedEffectId(index);
		}
		break;
	}
	case 1: // Color
		if (PAD_justPressed(BTN_RIGHT) || PAD_justPressed(BTN_LEFT)) {
			int current_index = -1;
			for (int i = 0; i < num_bright_colors; i++) {
				if (bright_colors[i] == light->color1) {
					current_index = i;
					break;
				}
			}
			if (current_index < 0) {
				light->color1 = bright_colors[PAD_justPressed(BTN_RIGHT) ? 0 : num_bright_colors - 1];
			}
			else if (PAD_justPressed(BTN_RIGHT)) {
				light->color1 = bright_colors[(current_index + 1) % num_bright_colors];
			}
			else {
				light->color1 = bright_colors[(current_index - 1 + num_bright_colors) % num_bright_colors];
			}
		}
		break;
	case 2: // Speed / duration
		if (PAD_justPressed(BTN_RIGHT)) {
			light->speed = (light->speed + 100) % 5000;
		}
		else if (PAD_justPressed(BTN_LEFT)) {
			light->speed = (light->speed - 100 + 5000) % 5000;
		}
		break;
	case 3: // Brightness
		if (PAD_justPressed(BTN_RIGHT)) {
			light->brightness = (light->brightness + 5) % 105;
		}
		else if (PAD_justPressed(BTN_LEFT)) {
			light->brightness = (light->brightness - 5 + 105) % 105;
		}
		break;
	case 4: // Info brightness
		if (PAD_justPressed(BTN_RIGHT)) {
			light->inbrightness = (light->inbrightness + 5) % 105;
		}
		else if (PAD_justPressed(BTN_LEFT)) {
			light->inbrightness = (light->inbrightness - 5 + 105) % 105;
		}
		break;
	case 5: // Trigger (kept for settings files that use it)
		if (PAD_justPressed(BTN_RIGHT)) {
			light->trigger = (light->trigger % NROF_TRIGGERS) + 1;
		}
		else if (PAD_justPressed(BTN_LEFT)) {
			light->trigger = (light->trigger - 2 + NROF_TRIGGERS) % NROF_TRIGGERS + 1;
		}
		break;
	}

	int changed = old_effect != light->effect ||
		old_color1 != light->color1 ||
		old_speed != light->speed ||
		old_brightness != light->brightness ||
		old_inbrightness != light->inbrightness ||
		old_trigger != light->trigger;
	if (changed) {
		LEDS_setProfile(LIGHT_PROFILE_DEFAULT);
		LEDS_updateLeds(false);
		save_settings();
	}
	return changed;
}

static void compute_layout(SDL_Surface* screen) {
	int pad = SCALE1(PADDING);
	layout.pad = pad;
	layout.content_x = pad;
	layout.content_w = screen->w - pad * 2;
	layout.content_top = NEO_LIST_TOP;
	layout.content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int available = layout.content_bottom - layout.content_top;
	if (available < SCALE1(80)) available = SCALE1(80);

	int gap = SCALE1(3);
	int light_h = SCALE1(30);
	int border = NEO_border_width();
	int line_h = TTF_FontHeight(font.label);
	int hint_h = line_h * 2 + border * 2;
	if (hint_h < SCALE1(14)) hint_h = SCALE1(14);

	int row_h = (available - light_h - hint_h - gap * 2) / NUM_MAIN_OPTIONS;
	int max_row_h = SCALE1(30);
	if (row_h > max_row_h) row_h = max_row_h;
	if (row_h < SCALE1(16)) row_h = SCALE1(16);

	int stack_h = light_h + gap + row_h * NUM_MAIN_OPTIONS + gap + hint_h;
	int y = layout.content_top;
	if (stack_h < available) y += (available - stack_h) / 2;

	layout.light_h = light_h;
	layout.gap = gap;
	layout.hint_h = hint_h;
	layout.row_h = row_h;
	layout.light_card = (SDL_Rect){layout.content_x, y, layout.content_w, light_h};
	y += light_h + gap;
	for (int i = 0; i < NUM_MAIN_OPTIONS; i++) {
		layout.rows[i] = (SDL_Rect){
			layout.content_x, y + i * row_h, layout.content_w, row_h
		};
	}
	y += row_h * NUM_MAIN_OPTIONS + gap;
	layout.hint_card = (SDL_Rect){layout.content_x, y, layout.content_w, hint_h};
}

static uint32_t color_rgba(uint32_t rgb) {
	return ((rgb & 0xFFFFFF) << 8) | 0xFF;
}

static void format_color_hex(uint32_t rgb, char* out, size_t size) {
	snprintf(out, size, "#%06X", rgb & 0xFFFFFF);
}

static const char* setting_label(int index) {
	switch (index) {
	case 0: return "Effect";
	case 1: return "Color";
	case 2: return "Speed";
	case 3: return combined_brightness ? "Brightness (All)" : "Brightness";
	case 4: return combined_brightness ? "Info brightness (All)" : "Info brightness";
	default: return "";
	}
}

static const char* setting_hint(int index) {
	switch (index) {
	case 0: return "Left/right cycles the effects supported by this light.";
	case 1: return "Left/right steps through the RGB color wheel.";
	case 2: return "Left/right changes the effect duration in 100 ms steps.";
	case 3: return "Left/right adjusts output brightness.";
	case 4: return "Left/right adjusts indicator brightness.";
	default: return "";
	}
}

static void draw_light_card(SDL_Surface* dst, const char* name, uint32_t color) {
	SDL_Rect card = layout.light_card;
	card.x += NEO_shake_offset(&light_shake);
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = SCALE1(4);
	int tag_h = SCALE1(11);
	NEO_card(dst, card, NEO_color(NEO_PAPER), border, shadow);

	char tag[32];
	snprintf(tag, sizeof(tag), "LIGHT %d/%d", selected_light + 1, num_lights);
	int tag_w = NEO_tag(dst, font.label, tag, card.x + inner,
		card.y + (card.h - tag_h) / 2, tag_h, NEO_color(NEO_ORANGE));

	int swatch_size = SCALE1(14);
	SDL_Rect swatch = {
		card.x + card.w - inner - swatch_size,
		card.y + (card.h - swatch_size) / 2,
		swatch_size, swatch_size
	};
	NEO_swatch(dst, swatch, color_rgba(color));

	char hex[16];
	format_color_hex(color, hex, sizeof(hex));
	int hex_w = NEO_text_width(font.label, hex);
	int hex_x = swatch.x - SCALE1(4) - hex_w;
	NEO_text(dst, font.label, hex, hex_x,
		card.y + (card.h - TTF_FontHeight(font.label)) / 2,
		hex_w, NEO_color(NEO_INK_SOFT), 1);

	int name_x = card.x + inner + tag_w + SCALE1(5);
	int name_w = hex_x - SCALE1(5) - name_x;
	if (name_w < SCALE1(16)) name_w = SCALE1(16);
	char fitted[256];
	NEO_fit_text(font.neoBold, name && name[0] ? name : "LED",
		fitted, sizeof(fitted), name_w);
	NEO_text(dst, font.neoBold, fitted, name_x,
		card.y + (card.h - TTF_FontHeight(font.neoBold)) / 2,
		name_w, NEO_color(NEO_INK), -1);
}

static void draw_settings(SDL_Surface* dst, LightSettings* light) {
	int shake = NEO_shake_offset(&row_shake);
	int shake_x = row_shake_axis == 0 ? shake : 0;
	int shake_y = row_shake_axis == 1 ? shake : 0;

	for (int i = 0; i < NUM_MAIN_OPTIONS; i++) {
		SDL_Rect row = layout.rows[i];
		if (i == selected_setting) {
			row.x += shake_x;
			row.y += shake_y;
		}
		int state = i == selected_setting ? NEO_ROW_SELECTED : NEO_ROW_NORMAL;
		char value[128];
		switch (i) {
		case 0:
			NEO_list_row(dst, row, setting_label(i),
				effect_name_for(selected_light, light->effect), state);
			break;
		case 1: {
			char hex[16];
			format_color_hex(light->color1, hex, sizeof(hex));
			NEO_list_row_color(dst, row, setting_label(i), hex,
				color_rgba(light->color1), state);
			break;
		}
		case 2:
			snprintf(value, sizeof(value), "%d ms", light->speed);
			NEO_list_row(dst, row, setting_label(i), value, state);
			break;
		case 3:
			snprintf(value, sizeof(value), "%d%%", light->brightness);
			NEO_list_row(dst, row, setting_label(i), value, state);
			break;
		case 4:
			snprintf(value, sizeof(value), "%d%%", light->inbrightness);
			NEO_list_row(dst, row, setting_label(i), value, state);
			break;
		}
	}
}

static void draw_hint_card(SDL_Surface* dst) {
	SDL_Rect box = layout.hint_card;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	NEO_card(dst, box, NEO_color(NEO_PAPER), border, shadow);
	int pad_x = border + SCALE1(6);
	int inner_w = box.w - pad_x * 2;
	if (inner_w < 1) inner_w = 1;
	char wrapped[512];
	NEO_wrap_text_block(font.label, setting_hint(selected_setting),
		wrapped, sizeof(wrapped), inner_w);
	int inner_h = box.h - border * 2;
	int text_h = NEO_wrapped_text_height(font.label, wrapped, 0);
	int ty = box.y + border + MAX(0, (inner_h - text_h) / 2);
	NEO_text_wrapped(dst, font.label, wrapped, box.x + pad_x, ty,
		inner_w, NEO_color(NEO_ROLE_SUBTEXT), -1, 0);
}

static void draw_main(SDL_Surface* dst) {
	NEO_fill(dst, (SDL_Rect){0, 0, dst->w, dst->h}, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	int hw = NEO_blitHardwareGroup(dst, show_setting);
	NEO_header(dst, "TOOL", "LED CONTROL", dst->w - pad - hw - SCALE1(12));

	LightSettings* light = &lightsDefault[selected_light];
	draw_light_card(dst, lightnames[selected_light], light->color1);
	draw_settings(dst, light);
	draw_hint_card(dst);

	if (show_setting && !GetHDMI()) {
		NEO_blitHardwareHints(dst, show_setting);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "L/R", "LIGHT", NULL }, 0, dst, 0);
	}
	NEO_blitButtonGroup((char*[]){ "B", "BACK", NULL }, 1, dst, 1);
}

static void draw_no_lights(SDL_Surface* dst) {
	NEO_fill(dst, (SDL_Rect){0, 0, dst->w, dst->h}, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	int hw = NEO_blitHardwareGroup(dst, 0);
	NEO_header(dst, "TOOL", "LED CONTROL", dst->w - pad - hw - SCALE1(12));

	int content_top = NEO_LIST_TOP;
	int content_bottom = dst->h - pad - NEO_HINT_H - SCALE1(6);
	int area_h = content_bottom - content_top;
	if (area_h < SCALE1(60)) area_h = SCALE1(60);
	int card_w = MIN(dst->w - pad * 2, SCALE1(240));
	int inner = SCALE1(5);
	int tag_h = SCALE1(11);
	int bulb = SCALE1(14);
	int msg_h = TTF_FontHeight(font.neoBold);
	int sub_h = TTF_FontHeight(font.label);
	int card_h = inner * 2 + tag_h + SCALE1(6) + bulb + SCALE1(5) +
		msg_h + SCALE1(2) + sub_h;
	if (card_h > area_h) card_h = area_h;
	SDL_Rect card = {
		(dst->w - card_w) / 2,
		content_top + (area_h - card_h) / 2,
		card_w, card_h
	};
	NEO_card(dst, card, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());

	NEO_tag(dst, font.label, "LED CONTROL", card.x + inner, card.y + inner,
		tag_h, NEO_color(NEO_ORANGE));

	int bulb_gap = SCALE1(7);
	int total = bulb * 3 + bulb_gap * 2;
	int bx = card.x + (card.w - total) / 2;
	int by = card.y + inner + tag_h + SCALE1(6);
	for (int i = 0; i < 3; i++) {
		SDL_Rect bulb_rect = {bx + i * (bulb + bulb_gap), by, bulb, bulb};
		NEO_round_card_flat(dst, bulb_rect, NEO_color(NEO_MUTED),
			NEO_border_width(), bulb / 2);
	}

	int msg_y = by + bulb + SCALE1(5);
	int inner_w = card.w - inner * 2;
	if (inner_w < 1) inner_w = 1;
	char fitted[256];
	NEO_fit_text(font.neoBold, "This device has no RGB lights.",
		fitted, sizeof(fitted), inner_w);
	NEO_text(dst, font.neoBold, fitted, card.x + inner, msg_y, inner_w,
		NEO_color(NEO_INK), 0);
	int sub_y = msg_y + msg_h + SCALE1(2);
	if (sub_y + sub_h <= card.y + card.h - inner) {
		NEO_text(dst, font.label, "LED controls are unavailable.",
			card.x + inner, sub_y, inner_w, NEO_color(NEO_INK_SOFT), 0);
	}

	NEO_blitButtonGroup((char*[]){ "B", "BACK", NULL }, 1, dst, 1);
}

int main(int argc, char* argv[]) {
	char* device = getenv("DEVICE");
	(void)argc;
	(void)argv;

	InitSettings();
	PWR_setCPUSpeed(CPU_SPEED_AUTO);

	GFX_UI_NEO = 1;
	SDL_Surface* screen = GFX_init(MODE_MAIN);
	GFX_setClearColor(NEO_color(NEO_BG));
	PAD_init();
	PWR_init();
	FeedbackAudioEngine_init();

	// GFX_init() is what gets the platform far enough along to answer this
	// (the trimui platforms only learn their model in PLAT_initPlatform)
	num_lights = LEDS_getCount();

	if (num_lights == 0) {
		int quit_msg = 0;
		int msg_dirty = 1;
		while (!quit_msg) {
			GFX_startFrame();
			PAD_poll();
			if (PAD_shouldQuit()) break;
			if (PAD_justPressed(BTN_B)) quit_msg = 1;

			if (msg_dirty) {
				draw_no_lights(screen);
				GFX_flip(screen);
				msg_dirty = 0;
			}
			else {
				GFX_sync();
			}
		}
		QuitSettings();
		PWR_quit();
		PAD_quit();
		FeedbackAudioEngine_quit();
		GFX_quit();
		return 0;
	}

	// brightness is a single global control unless the hardware exposes one
	// per light (the Brick family does, via its per-zone max_scale nodes)
	combined_brightness = 1;
	const char* default_names[5] = {
		"Joystick L", "Joystick R", "Logo", "LED 4", "LED 5"
	};
	for (int i = 0; i < 5; i++) lightnames[i] = default_names[i];
	if (exactMatch("brick", device)) {
		const char* names[5] = {"F1 key", "F2 key", "Top bar", "L&R triggers", "LED 5"};
		for (int i = 0; i < 5; i++) lightnames[i] = names[i];
		combined_brightness = 0;
	}
	else if (exactMatch("brickpro", device)) {
		const char* names[5] = {"F1 key", "F2 key", "Top bar", "Joysticks", "Triggers"};
		for (int i = 0; i < 5; i++) lightnames[i] = names[i];
		combined_brightness = 0;
	}
	// platforms that name their own lights win over the tables above
	for (int i = 0; i < num_lights && i < 5; ++i) {
		const char* name = PLAT_getLedLabel(i);
		if (name && name[0]) lightnames[i] = name;
	}

	compute_layout(screen);

	int quit = 0;
	int dirty = 1;
	int was_online = PWR_isOnline();
	int had_bt = PLAT_btIsConnected();

	while (!quit) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;

		PWR_update(&dirty, &show_setting, NULL, NULL);

		int is_online = PWR_isOnline();
		if (was_online != is_online) dirty = 1;
		was_online = is_online;

		int has_bt = PLAT_btIsConnected();
		if (had_bt != has_bt) dirty = 1;
		had_bt = has_bt;

		if (PAD_justPressed(BTN_B)) {
			quit = 1;
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			int previous = selected_setting;
			NEO_list_move_selection(&selected_setting, NUM_MAIN_OPTIONS, 1,
				PAD_justPressed(BTN_DOWN));
			if (selected_setting != previous) {
				row_shake_axis = 1;
				NEO_shake_start(&row_shake, 1, CFG_getMenuAnimations());
				dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_UP)) {
			int previous = selected_setting;
			NEO_list_move_selection(&selected_setting, NUM_MAIN_OPTIONS, -1,
				PAD_justPressed(BTN_UP));
			if (selected_setting != previous) {
				row_shake_axis = 1;
				NEO_shake_start(&row_shake, -1, CFG_getMenuAnimations());
				dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_L1)) {
			int previous = selected_light;
			NEO_list_move_selection(&selected_light, num_lights, -1, 1);
			if (selected_light != previous) {
				NEO_shake_start(&light_shake, -1, CFG_getMenuAnimations());
				dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_R1)) {
			int previous = selected_light;
			NEO_list_move_selection(&selected_light, num_lights, 1, 1);
			if (selected_light != previous) {
				NEO_shake_start(&light_shake, 1, CFG_getMenuAnimations());
				dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_LEFT) || PAD_justPressed(BTN_RIGHT)) {
			int dir = PAD_justPressed(BTN_RIGHT) ? 1 : -1;
			if (handle_light_input(&lightsDefault[selected_light], selected_setting)) {
				row_shake_axis = 0;
				NEO_shake_start(&row_shake, dir, CFG_getMenuAnimations());
				dirty = 1;
			}
		}

		if (dirty || NEO_shake_active(&row_shake) || NEO_shake_active(&light_shake)) {
			draw_main(screen);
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
	FeedbackAudioEngine_quit();
	GFX_quit();
	return 0;
}
