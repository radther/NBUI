/*
 * Haptic Lab - experimental vibration test PAK for NextUI.
 *
 * Drives the Brick's vibration motor directly through the same sysfs nodes the
 * firmware uses:
 *   /sys/class/motor/voltage      analog motor supply (microvolts)
 *   /sys/class/gpio/gpio227/value motor enable (1 = on, 0 = off)
 *
 * This is a standalone PAK. It does not change the firmware or its VIB code.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <msettings.h>

#include "defines.h"
#include "api.h"
#include "utils.h"
#include "config.h"
#include "neo.h"

#define MOTOR_VOLTAGE_PATH "/sys/class/motor/voltage"
#define MOTOR_GPIO_PATH "/sys/class/gpio/gpio227/value"
#define MIN_VOLTAGE 500000
#define BRICK_MAX_VOLTAGE 3300000
#define BRICKPRO_MAX_VOLTAGE 2500000

enum {
	ROW_POWER,
	ROW_LENGTH,
	ROW_PULSES,
	ROW_GAP,
	ROW_REPEAT,
	ROW_COUNT
};

#define DEFAULT_POWER 10
#define DEFAULT_LENGTH_IDX 9 // 20 ms
#define DEFAULT_PULSES 1
#define DEFAULT_GAP_IDX 9 // 20 ms
#define MAX_PULSES 10

// Length/gap presets in tenths of a millisecond. The first entry is 0.2 ms.
static const int preset_x10[] = {
	2, 5, 10, 20, 30, 50, 80, 100, 150, 200, 250, 300,
	400, 500, 750, 1000, 1500, 2000, 3000, 5000, 7500, 10000
};
#define PRESET_COUNT ((int)(sizeof(preset_x10) / sizeof(preset_x10[0])))

typedef struct {
	int power_pct;
	int length_idx;
	int pulses;
	int gap_idx;
	int repeat;
} HapticSettings;

typedef struct {
	int voltage;
	int length_x10;
	int gap_x10;
	int pulses;
} HapticPattern;

typedef struct {
	int busy;
	int active;
	int repeat;
	int hw;
	unsigned fired;
	double last_span_ms;
} HapticStatus;

static SDL_Surface* screen;
static HapticSettings settings;
static int selected = ROW_POWER;
static int show_setting = 0;
static int dirty = 1;
static NEO_Shake shake = {0};
static int shake_axis = 0;
static volatile sig_atomic_t signal_quit = 0;

static void sigHandler(int sig) {
	if (sig == SIGINT || sig == SIGTERM)
		signal_quit = 1;
}

static int clamp_int(int value, int lo, int hi) {
	if (value < lo) return lo;
	if (value > hi) return hi;
	return value;
}

static int max_motor_voltage(void) {
	const char* device = getenv("DEVICE");
	if (device && strcmp(device, "brickpro") == 0)
		return BRICKPRO_MAX_VOLTAGE;
	return BRICK_MAX_VOLTAGE;
}

static int voltage_for_power(int power_pct) {
	int spread = max_motor_voltage() - MIN_VOLTAGE;
	return MIN_VOLTAGE + (int)((long long)power_pct * spread / 100);
}

static HapticPattern current_pattern(void) {
	HapticPattern p;
	p.voltage = voltage_for_power(settings.power_pct);
	p.length_x10 = preset_x10[settings.length_idx];
	p.gap_x10 = preset_x10[settings.gap_idx];
	p.pulses = settings.pulses;
	return p;
}

// ---------------------------------------------------------------------------
// Motor driver

static pthread_mutex_t engine_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t engine_cond;
static pthread_t engine_thread;
static int engine_started = 0;
static int engine_quit = 0;
static unsigned engine_seq = 0;
static int engine_active = 0;
static int engine_repeat = 0;
static HapticPattern engine_pattern;
static int engine_busy = 0;
static unsigned engine_fired = 0;
static double engine_last_span_ms = -1.0;
static int engine_fd_voltage = -1;
static int engine_fd_gpio = -1;
static int engine_hw = 0;
static int engine_max_voltage = BRICK_MAX_VOLTAGE;

static double timespec_diff_ms(const struct timespec* start, const struct timespec* end) {
	return (end->tv_sec - start->tv_sec) * 1000.0 +
		(end->tv_nsec - start->tv_nsec) / 1000000.0;
}

static void timespec_add_ms(struct timespec* t, double ms) {
	long long ns = (long long)(ms * 1000000.0 + 0.5);
	t->tv_sec += ns / 1000000000LL;
	t->tv_nsec += ns % 1000000000LL;
	if (t->tv_nsec >= 1000000000L) {
		t->tv_sec++;
		t->tv_nsec -= 1000000000L;
	}
}

static int timespec_before(const struct timespec* a, const struct timespec* b) {
	return a->tv_sec < b->tv_sec ||
		(a->tv_sec == b->tv_sec && a->tv_nsec < b->tv_nsec);
}

static void attr_write(int fd, const char* text) {
	if (fd < 0) return;
	if (lseek(fd, 0, SEEK_SET) < 0) {
		// Keep going; some sysfs attributes ignore position.
	}
	ssize_t ignored = write(fd, text, strlen(text));
	(void)ignored;
}

static void motor_gpio(int on) {
	if (engine_fd_gpio < 0) return;
	char buf[8];
	snprintf(buf, sizeof(buf), "%d\n", on ? 1 : 0);
	attr_write(engine_fd_gpio, buf);
}

static void motor_voltage(int microvolts) {
	if (engine_fd_voltage < 0) return;
	char buf[24];
	snprintf(buf, sizeof(buf), "%d\n", microvolts);
	attr_write(engine_fd_voltage, buf);
}

static void motor_off(void) {
	motor_gpio(0);
	motor_voltage(engine_max_voltage);
}

static void motor_force_off_paths(void) {
	int gpio = open(MOTOR_GPIO_PATH, O_WRONLY);
	if (gpio >= 0) {
		ssize_t ignored = write(gpio, "0\n", 2);
		(void)ignored;
		close(gpio);
	}
	int voltage = open(MOTOR_VOLTAGE_PATH, O_WRONLY);
	if (voltage >= 0) {
		char buf[24];
		snprintf(buf, sizeof(buf), "%d\n", engine_max_voltage);
		ssize_t ignored = write(voltage, buf, strlen(buf));
		(void)ignored;
		close(voltage);
	}
}

static int engine_still_current(unsigned seq) {
	pthread_mutex_lock(&engine_lock);
	int ok = !engine_quit && engine_seq == seq && engine_active;
	pthread_mutex_unlock(&engine_lock);
	return ok;
}

// Wait for ms while staying interruptible by a new command/stop. Short pulses
// spin so sub-millisecond lengths are not rounded up by the scheduler.
static int engine_wait_ms(unsigned seq, double ms) {
	if (ms <= 0.0)
		return engine_still_current(seq);

	struct timespec deadline;
	clock_gettime(CLOCK_MONOTONIC, &deadline);
	timespec_add_ms(&deadline, ms);

	if (ms < 1.5) {
		struct timespec now;
		do {
			clock_gettime(CLOCK_MONOTONIC, &now);
		} while (timespec_before(&now, &deadline));
		return engine_still_current(seq);
	}

	pthread_mutex_lock(&engine_lock);
	int current = 1;
	while (1) {
		if (engine_quit || engine_seq != seq || !engine_active) {
			current = 0;
			break;
		}
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (!timespec_before(&now, &deadline))
			break;
		int rc = pthread_cond_timedwait(&engine_cond, &engine_lock, &deadline);
		if (rc == ETIMEDOUT)
			break;
	}
	if (engine_quit || engine_seq != seq || !engine_active)
		current = 0;
	pthread_mutex_unlock(&engine_lock);
	if (!current)
		return 0;

	// Small spin tail keeps the motor stop edge close to the deadline.
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	while (timespec_before(&now, &deadline))
		clock_gettime(CLOCK_MONOTONIC, &now);
	return engine_still_current(seq);
}

static void engine_set_busy(int busy) {
	pthread_mutex_lock(&engine_lock);
	engine_busy = busy;
	pthread_cond_broadcast(&engine_cond);
	pthread_mutex_unlock(&engine_lock);
}

static void* haptic_worker(void* arg) {
	(void)arg;
	unsigned seen = 0;

	while (1) {
		pthread_mutex_lock(&engine_lock);
		while (!engine_quit && engine_seq == seen)
			pthread_cond_wait(&engine_cond, &engine_lock);
		if (engine_quit) {
			pthread_mutex_unlock(&engine_lock);
			break;
		}
		seen = engine_seq;
		int active = engine_active;
		int repeat = engine_repeat;
		HapticPattern pattern = engine_pattern;
		pthread_mutex_unlock(&engine_lock);

		if (!active) {
			motor_off();
			engine_set_busy(0);
			continue;
		}

		engine_set_busy(1);
		int running = 1;
		while (running) {
			for (int i = 0; i < pattern.pulses && running; i++) {
				if (!engine_still_current(seen)) {
					running = 0;
					break;
				}
				motor_voltage(pattern.voltage);
				struct timespec on_start;
				struct timespec on_end;
				clock_gettime(CLOCK_MONOTONIC, &on_start);
				motor_gpio(1);
				int current = engine_wait_ms(seen, pattern.length_x10 / 10.0);
				motor_gpio(0);
				clock_gettime(CLOCK_MONOTONIC, &on_end);
				motor_voltage(engine_max_voltage);

				pthread_mutex_lock(&engine_lock);
				engine_fired++;
				if (engine_hw)
					engine_last_span_ms = timespec_diff_ms(&on_start, &on_end);
				pthread_mutex_unlock(&engine_lock);

				if (!current) {
					running = 0;
					break;
				}
				int more = (i + 1 < pattern.pulses) || repeat;
				if (more && !engine_wait_ms(seen, pattern.gap_x10 / 10.0)) {
					running = 0;
					break;
				}
			}
			if (!repeat)
				running = 0;
		}
		motor_off();
		engine_set_busy(0);
	}

	motor_off();
	return NULL;
}

static void engine_trigger(const HapticPattern* pattern, int repeat) {
	if (!engine_started) return;
	pthread_mutex_lock(&engine_lock);
	engine_seq++;
	engine_active = 1;
	engine_repeat = repeat ? 1 : 0;
	engine_pattern = *pattern;
	pthread_cond_broadcast(&engine_cond);
	pthread_mutex_unlock(&engine_lock);
}

static void engine_stop(void) {
	if (!engine_started) return;
	pthread_mutex_lock(&engine_lock);
	engine_seq++;
	engine_active = 0;
	engine_repeat = 0;
	pthread_cond_broadcast(&engine_cond);
	pthread_mutex_unlock(&engine_lock);
}

static void engine_wait_idle(double timeout_ms) {
	struct timespec deadline;
	clock_gettime(CLOCK_MONOTONIC, &deadline);
	timespec_add_ms(&deadline, timeout_ms);
	pthread_mutex_lock(&engine_lock);
	while (engine_busy && !engine_quit) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (!timespec_before(&now, &deadline))
			break;
		pthread_cond_timedwait(&engine_cond, &engine_lock, &deadline);
	}
	pthread_mutex_unlock(&engine_lock);
}

static HapticStatus engine_get_status(void) {
	HapticStatus status;
	memset(&status, 0, sizeof(status));
	pthread_mutex_lock(&engine_lock);
	status.busy = engine_busy;
	status.active = engine_active && engine_started && !engine_quit;
	status.repeat = engine_repeat;
	status.fired = engine_fired;
	status.last_span_ms = engine_last_span_ms;
	pthread_mutex_unlock(&engine_lock);
	status.hw = engine_hw;
	return status;
}

static void engine_init(void) {
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&engine_cond, &attr);
	pthread_condattr_destroy(&attr);

	engine_max_voltage = max_motor_voltage();
	engine_fd_voltage = open(MOTOR_VOLTAGE_PATH, O_WRONLY);
	engine_fd_gpio = open(MOTOR_GPIO_PATH, O_WRONLY);
	engine_hw = engine_fd_voltage >= 0 && engine_fd_gpio >= 0;
	if (!engine_hw) {
		if (engine_fd_voltage >= 0) close(engine_fd_voltage);
		if (engine_fd_gpio >= 0) close(engine_fd_gpio);
		engine_fd_voltage = -1;
		engine_fd_gpio = -1;
	}
	else {
		motor_off();
	}

	atexit(motor_force_off_paths);
	if (pthread_create(&engine_thread, NULL, haptic_worker, NULL) == 0) {
		engine_started = 1;
	}
	else {
		LOG_warn("HapticLab: failed to start motor thread\n");
	}
	LOG_info("HapticLab: motor %s, max voltage %d uV (voltage fd %d, gpio fd %d)\n",
		engine_hw ? "ready" : "simulated (sysfs unavailable)",
		engine_max_voltage, engine_fd_voltage, engine_fd_gpio);
}

static void engine_shutdown(void) {
	if (engine_started) {
		pthread_mutex_lock(&engine_lock);
		engine_quit = 1;
		engine_seq++;
		engine_active = 0;
		engine_repeat = 0;
		pthread_cond_broadcast(&engine_cond);
		pthread_mutex_unlock(&engine_lock);
		pthread_join(engine_thread, NULL);
		engine_started = 0;
	}
	if (engine_fd_gpio >= 0) {
		attr_write(engine_fd_gpio, "0\n");
		close(engine_fd_gpio);
		engine_fd_gpio = -1;
	}
	if (engine_fd_voltage >= 0) {
		char buf[24];
		snprintf(buf, sizeof(buf), "%d\n", engine_max_voltage);
		attr_write(engine_fd_voltage, buf);
		close(engine_fd_voltage);
		engine_fd_voltage = -1;
	}
	motor_force_off_paths();
}

static void stop_before_sleep(void) {
	settings.repeat = 0;
	engine_stop();
	engine_wait_idle(120.0);
}

static void after_sleep_hook(void) {
	dirty = 1;
}

// ---------------------------------------------------------------------------
// UI

static void reset_defaults(void) {
	settings.power_pct = DEFAULT_POWER;
	settings.length_idx = DEFAULT_LENGTH_IDX;
	settings.pulses = DEFAULT_PULSES;
	settings.gap_idx = DEFAULT_GAP_IDX;
	settings.repeat = 0;
}

static void format_preset(int value_x10, char* out, size_t size) {
	if (value_x10 % 10 == 0)
		snprintf(out, size, "%d ms", value_x10 / 10);
	else
		snprintf(out, size, "%.1f ms", value_x10 / 10.0);
}

static void row_label_and_meta(int row, char* label, size_t label_size,
		char* meta, size_t meta_size) {
	switch (row) {
	case ROW_POWER:
		snprintf(label, label_size, "Power");
		snprintf(meta, meta_size, "%d%%  (%.2f V)", settings.power_pct,
			voltage_for_power(settings.power_pct) / 1000000.0);
		break;
	case ROW_LENGTH:
		snprintf(label, label_size, "Length");
		format_preset(preset_x10[settings.length_idx], meta, meta_size);
		break;
	case ROW_PULSES:
		snprintf(label, label_size, "Pulses");
		snprintf(meta, meta_size, "%d", settings.pulses);
		break;
	case ROW_GAP:
		snprintf(label, label_size, "Off gap");
		format_preset(preset_x10[settings.gap_idx], meta, meta_size);
		break;
	case ROW_REPEAT:
		snprintf(label, label_size, "Repeat");
		snprintf(meta, meta_size, "%s", settings.repeat ? "On" : "Off");
		break;
	default:
		label[0] = '\0';
		meta[0] = '\0';
		break;
	}
}

static int big_step_for_row(int row) {
	switch (row) {
	case ROW_POWER: return 10;
	case ROW_LENGTH: return 5;
	case ROW_PULSES: return 1;
	case ROW_GAP: return 5;
	case ROW_REPEAT: return 1;
	default: return 1;
	}
}

static int adjust_setting(int row, int delta) {
	if (delta == 0) return 0;
	int old_power = settings.power_pct;
	int old_length = settings.length_idx;
	int old_pulses = settings.pulses;
	int old_gap = settings.gap_idx;
	int old_repeat = settings.repeat;

	switch (row) {
	case ROW_POWER:
		settings.power_pct = clamp_int(settings.power_pct + delta, 1, 100);
		break;
	case ROW_LENGTH:
		settings.length_idx = clamp_int(settings.length_idx + delta, 0, PRESET_COUNT - 1);
		break;
	case ROW_PULSES:
		settings.pulses = clamp_int(settings.pulses + delta, 1, MAX_PULSES);
		break;
	case ROW_GAP:
		settings.gap_idx = clamp_int(settings.gap_idx + delta, 0, PRESET_COUNT - 1);
		break;
	case ROW_REPEAT:
		settings.repeat = delta > 0 ? 1 : 0;
		break;
	}

	int changed = old_power != settings.power_pct ||
		old_length != settings.length_idx ||
		old_pulses != settings.pulses ||
		old_gap != settings.gap_idx ||
		old_repeat != settings.repeat;
	if (!changed) return 0;

	if (row == ROW_REPEAT) {
		if (settings.repeat) {
			HapticPattern p = current_pattern();
			engine_trigger(&p, 1);
		}
		else {
			engine_stop();
		}
	}
	else if (settings.repeat) {
		HapticPattern p = current_pattern();
		engine_trigger(&p, 1);
	}
	return 1;
}

static void fire_once(void) {
	if (settings.repeat) {
		settings.repeat = 0;
	}
	HapticPattern p = current_pattern();
	engine_trigger(&p, 0);
	LOG_info("HapticLab: fire power=%d%% voltage=%d uV length=%.1f ms pulses=%d gap=%.1f ms\n",
		settings.power_pct, p.voltage, p.length_x10 / 10.0,
		p.pulses, p.gap_x10 / 10.0);
}

static void toggle_repeat(void) {
	adjust_setting(ROW_REPEAT, settings.repeat ? -1 : 1);
}

static void draw_screen(void) {
	int pad = SCALE1(PADDING);
	int content_w = screen->w - pad * 2;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();

	NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
	int hw = NEO_blitHardwareGroup(screen, show_setting);
	NEO_header(screen, "TOOL", "HAPTIC LAB", screen->w - pad - hw - SCALE1(12));

	int rows_top = NEO_LIST_TOP;
	int shake_offset = NEO_shake_offset(&shake);
	for (int i = 0; i < ROW_COUNT; i++) {
		int state = i == selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL;
		char label[32];
		char meta[48];
		row_label_and_meta(i, label, sizeof(label), meta, sizeof(meta));
		int dx = (i == selected && !shake_axis) ? shake_offset : 0;
		int dy = (i == selected && shake_axis) ? shake_offset : 0;
		SDL_Rect row = {
			pad + dx,
			rows_top + i * NEO_ROW_H + dy,
			content_w,
			NEO_ROW_H
		};
		NEO_list_row(screen, row, label, meta, state);
	}

	int rows_bottom = rows_top + ROW_COUNT * NEO_ROW_H;
	int content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int card_y = rows_bottom + SCALE1(4);
	int card_h = content_bottom - card_y;
	if (card_h < SCALE1(34)) card_h = SCALE1(34);
	SDL_Rect card = {pad, card_y, content_w, card_h};
	NEO_card(screen, card, NEO_color(NEO_ROLE_SURFACE), border, shadow);

	HapticStatus status = engine_get_status();
	const char* status_label = "READY";
	uint32_t status_color = NEO_color(NEO_GREEN);
	if (!status.hw) {
		status_label = "SIMULATED";
		status_color = NEO_color(NEO_BLUE);
	}
	else if (status.busy && status.repeat) {
		status_label = "REPEATING";
		status_color = NEO_color(NEO_GREEN);
	}
	else if (status.busy) {
		status_label = "PULSING";
		status_color = NEO_color(NEO_YELLOW);
	}

	int inner = border + SCALE1(6);
	int inner_x = card.x + inner;
	int inner_w = card.w - inner * 2;
	int tag_y = card.y + inner;
	int tag_h = SCALE1(12);
	NEO_tag(screen, font.label, status_label, inner_x, tag_y, tag_h, status_color);

	char stats[96];
	if (status.last_span_ms >= 0.0) {
		snprintf(stats, sizeof(stats), "Fires %u   Last %.2f ms",
			status.fired, status.last_span_ms);
	}
	else {
		snprintf(stats, sizeof(stats), "Fires %u   Last --", status.fired);
	}
	char stats_fit[96];
	NEO_fit_text(font.label, stats, stats_fit, sizeof(stats_fit), inner_w / 2);
	int stats_y = tag_y + (tag_h - TTF_FontHeight(font.label)) / 2;
	NEO_text(screen, font.label, stats_fit, inner_x, stats_y, inner_w,
		NEO_color(NEO_INK_SOFT), 1);

	int line_y = tag_y + tag_h + SCALE1(2);
	char hw_line[160];
	snprintf(hw_line, sizeof(hw_line),
		"Motor: GPIO 227 on/off + %.1f-%.1f V rail; no PWM or frequency",
		MIN_VOLTAGE / 1000000.0, engine_max_voltage / 1000000.0);
	char hw_fit[160];
	NEO_fit_text(font.label, hw_line, hw_fit, sizeof(hw_fit), inner_w);
	NEO_text(screen, font.label, hw_fit, inner_x, line_y, inner_w,
		NEO_color(NEO_INK), -1);

	line_y += TTF_FontHeight(font.label) + SCALE1(1);
	const char* controls = "UP/DOWN row   LEFT/RIGHT change   L/R big step";
	char controls_fit[128];
	NEO_fit_text(font.label, controls, controls_fit, sizeof(controls_fit), inner_w);
	NEO_text(screen, font.label, controls_fit, inner_x, line_y, inner_w,
		NEO_color(NEO_INK_SOFT), -1);

	if (show_setting) {
		NEO_blitHardwareHints(screen, show_setting);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "A", "VIBRATE", "X", "REPEAT", "START", "DEFAULTS", NULL },
			0, screen, 0);
	}
	NEO_blitButtonGroup((char*[]){ "B", "BACK", NULL }, 1, screen, 1);
}

int main(int argc, char* argv[]) {
	(void)argc;
	(void)argv;

	InitSettings();
	PWR_setCPUSpeed(CPU_SPEED_AUTO);
	reset_defaults();

	GFX_UI_NEO = 1;
	screen = GFX_init(MODE_MAIN);
	GFX_setClearColor(0xff000000U | (NEO_color(NEO_BG) >> 8));
	PAD_init();
	PWR_init();

	signal(SIGINT, sigHandler);
	signal(SIGTERM, sigHandler);

	engine_init();

	int quit = 0;
	uint32_t refresh_at = 0;
	while (!quit && !signal_quit) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;

		PWR_update(&dirty, &show_setting, stop_before_sleep, after_sleep_hook);

		if (PAD_justPressed(BTN_B) || PAD_justPressed(BTN_MENU)) {
			quit = 1;
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			int previous = selected;
			NEO_list_move_selection(&selected, ROW_COUNT, 1, PAD_justPressed(BTN_DOWN));
			if (selected != previous) {
				shake_axis = 1;
				NEO_shake_start(&shake, 1, CFG_getMenuAnimations());
				dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_UP)) {
			int previous = selected;
			NEO_list_move_selection(&selected, ROW_COUNT, -1, PAD_justPressed(BTN_UP));
			if (selected != previous) {
				shake_axis = 1;
				NEO_shake_start(&shake, -1, CFG_getMenuAnimations());
				dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_LEFT) || PAD_justRepeated(BTN_RIGHT)) {
			int dir = PAD_justPressed(BTN_RIGHT) || PAD_justRepeated(BTN_RIGHT) ? 1 : -1;
			// If both fire on the same frame prefer the just-pressed edge.
			if (PAD_justPressed(BTN_LEFT)) dir = -1;
			if (PAD_justPressed(BTN_RIGHT)) dir = 1;
			if (adjust_setting(selected, dir)) {
				shake_axis = 0;
				NEO_shake_start(&shake, dir, CFG_getMenuAnimations());
				dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_L1) || PAD_justRepeated(BTN_R1)) {
			int dir = PAD_justRepeated(BTN_R1) ? 1 : -1;
			if (adjust_setting(selected, dir * big_step_for_row(selected))) {
				shake_axis = 0;
				NEO_shake_start(&shake, dir, CFG_getMenuAnimations());
				dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_A)) {
			fire_once();
			shake_axis = 0;
			NEO_shake_start(&shake, 0, 0);
			dirty = 1;
		}
		else if (PAD_justPressed(BTN_X)) {
			toggle_repeat();
			dirty = 1;
		}
		else if (PAD_justPressed(BTN_START)) {
			engine_stop();
			reset_defaults();
			dirty = 1;
		}

		HapticStatus status = engine_get_status();
		uint32_t now = SDL_GetTicks();
		if (status.busy && now >= refresh_at) {
			refresh_at = now + 250;
			dirty = 1;
		}
		if (!status.busy && refresh_at && now >= refresh_at) {
			refresh_at = 0;
			dirty = 1;
		}

		if (dirty || NEO_shake_active(&shake)) {
			draw_screen();
			GFX_flip(screen);
			dirty = 0;
		}
		else {
			GFX_sync();
		}

		if (GFX_hdmiChanged())
			quit = 1;
	}

	stop_before_sleep();
	engine_shutdown();
	QuitSettings();
	PWR_quit();
	PAD_quit();
	GFX_quit();
	return 0;
}
