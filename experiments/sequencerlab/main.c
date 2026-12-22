/*
 * Sound Sequencer - experimental sound creator/sequencer PAK for NextUI.
 *
 * Contains all twelve TapLive patches (A1-D3, rendered from the same tap.c
 * synth code, no variation) and lets you assemble a sequence of sounds with
 * per-step gaps. A gap of 0 ms starts the next sound at the same time as the
 * current one; otherwise the gap is the start-to-start spacing.
 */

#define _GNU_SOURCE

#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <msettings.h>

#include "defines.h"
#include "api.h"
#include "utils.h"
#include "config.h"
#include "neo.h"
#include "tap.h"

#define AUDIO_RATE 44100
#define MAX_STEPS 24
#define MAX_VOICES 32
#define DEFAULT_GAP_MS 100
#define GAP_STEP_MS 10
#define GAP_FINE_MS 1
#define GAP_MAX_MS 5000

typedef struct {
	int sound;   // 0..11: A1-D3
	int gap_ms;  // spacing from this sound's start to the next sound/end
} Step;

typedef struct {
	uint32_t frame;
	int key;
} SeqEvent;

typedef struct {
	const int16_t* pcm;
	int len;
	int pos;
} SeqVoice;

// Pre-rendered no-variation takes for all 12 TapLive sounds.
static int16_t sound_pcm[12][TAP_MAX];
static int sound_frames[12];
static Tap render_synth;
static Tap nav_synth;
static int16_t nav_pcm[2][TAP_MAX];
static int nav_toggle = 0;

static SDL_AudioDeviceID audio_device = 0;
static int audio_available = 0;

typedef struct {
	SeqVoice voices[MAX_VOICES];
	SeqEvent events[MAX_STEPS];
	int event_count;
	int next_event;
	uint32_t seq_pos;
	uint32_t seq_end;
	int seq_active;
} SequencerAudioState;

static SequencerAudioState audio_state;

static SDL_Surface* screen;
static Step steps[MAX_STEPS];
static int step_count = 0;
static int selected_row = 0;
static int scroll_row = 0;
static int dirty = 1;
static int show_setting = 0;
static NEO_Shake shake = {0};
static int shake_axis = 1;
static Uint32 play_until_ms = 0;
static int play_active = 0;
static volatile sig_atomic_t signal_quit = 0;

static const char* texture_names[4] = { "Space", "Letter", "Delete", "Wide" };
static const char* pitch_names[3] = { "Low", "Mid", "High" };

static void sigHandler(int sig) {
	if (sig == SIGINT || sig == SIGTERM)
		signal_quit = 1;
}

static int clamp_int(int value, int lo, int hi) {
	if (value < lo) return lo;
	if (value > hi) return hi;
	return value;
}

// ---------------------------------------------------------------------------
// TapLive sound rendering

static void init_sounds(void) {
	tap_init(&render_synth, 1);
	for (int key = 0; key < 12; key++) {
		int n = tap_play(&render_synth, key, 0, 0);
		sound_frames[key] = n;
		memcpy(sound_pcm[key], render_synth.pcm, (size_t)n * sizeof(int16_t));
	}
	tap_init(&nav_synth, 315);
}

static uint32_t sequence_timing(const Step* list, int count, SeqEvent* events,
		uint32_t* end_frames) {
	uint32_t pos = 0;
	uint32_t end = 0;
	for (int i = 0; i < count; i++) {
		int key = clamp_int(list[i].sound, 0, 11);
		if (events) {
			events[i].frame = pos;
			events[i].key = key;
		}
		uint32_t len = (uint32_t)sound_frames[key];
		if (pos + len > end) end = pos + len;
		uint32_t gap_frames = (uint32_t)clamp_int(list[i].gap_ms, 0, GAP_MAX_MS) *
			AUDIO_RATE / 1000;
		uint32_t gap_end = pos + gap_frames;
		if (gap_end > end) end = gap_end;
		pos = gap_end;
	}
	if (end == 0) end = 1;
	if (end_frames) *end_frames = end;
	return (end * 1000 + AUDIO_RATE - 1) / AUDIO_RATE;
}

// ---------------------------------------------------------------------------
// Sequencer audio

static void start_voice_locked(const int16_t* pcm, int len) {
	if (!pcm || len <= 0) return;
	int slot = -1;
	for (int i = 0; i < MAX_VOICES; i++) {
		if (!audio_state.voices[i].pcm) {
			slot = i;
			break;
		}
	}
	if (slot < 0) return;
	audio_state.voices[slot].pcm = pcm;
	audio_state.voices[slot].len = len;
	audio_state.voices[slot].pos = 0;
}

static void clear_voices_locked(void) {
	memset(audio_state.voices, 0, sizeof(audio_state.voices));
}

static void audio_callback(void* userdata, Uint8* stream, int bytes) {
	(void)userdata;
	int16_t* out = (int16_t*)stream;
	int frames = bytes / 4;
	for (int i = 0; i < frames; i++) {
		if (audio_state.seq_active) {
			while (audio_state.next_event < audio_state.event_count &&
					audio_state.events[audio_state.next_event].frame == audio_state.seq_pos) {
				int key = audio_state.events[audio_state.next_event].key;
				start_voice_locked(sound_pcm[key], sound_frames[key]);
				audio_state.next_event++;
			}
		}
		int mix = 0;
		for (int v = 0; v < MAX_VOICES; v++) {
			SeqVoice* voice = &audio_state.voices[v];
			if (!voice->pcm) continue;
			mix += voice->pcm[voice->pos++];
			if (voice->pos >= voice->len)
				voice->pcm = NULL;
		}
		if (mix > 32767) mix = 32767;
		else if (mix < -32768) mix = -32768;
		*out++ = (int16_t)mix;
		*out++ = (int16_t)mix;
		if (audio_state.seq_active) {
			audio_state.seq_pos++;
			if (audio_state.seq_pos >= audio_state.seq_end)
				audio_state.seq_active = 0;
		}
	}
}

static void audio_init(void) {
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
		LOG_warn("SoundSequencer: SDL audio init failed: %s\n", SDL_GetError());
		return;
	}
	SDL_AudioSpec want;
	SDL_AudioSpec got;
	memset(&want, 0, sizeof(want));
	memset(&got, 0, sizeof(got));
	want.freq = AUDIO_RATE;
	want.format = AUDIO_S16SYS;
	want.channels = 2;
	want.callback = audio_callback;
	for (int frames = 256; !audio_device && frames <= 1024; frames *= 2) {
		want.samples = frames;
		audio_device = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0);
	}
	if (!audio_device) {
		LOG_warn("SoundSequencer: SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		return;
	}
	audio_available = 1;
	SDL_PauseAudioDevice(audio_device, 0);
	LOG_info("SoundSequencer: audio %d Hz, %u frames\n", got.freq, got.samples);
}

static void audio_quit(void) {
	if (audio_device) {
		SDL_PauseAudioDevice(audio_device, 1);
		SDL_CloseAudioDevice(audio_device);
		audio_device = 0;
	}
	if (audio_available) {
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		audio_available = 0;
	}
}

static void audio_stop(void) {
	if (!audio_device) return;
	SDL_LockAudioDevice(audio_device);
	clear_voices_locked();
	audio_state.seq_active = 0;
	SDL_UnlockAudioDevice(audio_device);
}

static void audio_preview(int key) {
	if (!audio_device) return;
	SDL_LockAudioDevice(audio_device);
	clear_voices_locked();
	audio_state.seq_active = 0;
	start_voice_locked(sound_pcm[clamp_int(key, 0, 11)],
		sound_frames[clamp_int(key, 0, 11)]);
	SDL_UnlockAudioDevice(audio_device);
}

static void audio_play_sequence(const Step* list, int count) {
	SeqEvent events[MAX_STEPS];
	uint32_t end_frames = 0;
	sequence_timing(list, count, events, &end_frames);
	if (!audio_device) return;
	SDL_LockAudioDevice(audio_device);
	clear_voices_locked();
	memcpy(audio_state.events, events, sizeof(SeqEvent) * (size_t)count);
	audio_state.event_count = count;
	audio_state.next_event = 0;
	audio_state.seq_pos = 0;
	audio_state.seq_end = end_frames;
	audio_state.seq_active = 1;
	SDL_UnlockAudioDevice(audio_device);
}

static void audio_navigation(void) {
	if (!audio_device) return;
	// Same A1, 20% variation navigation voice as the main UI.
	int n = tap_play(&nav_synth, 0, 20, 0);
	nav_toggle ^= 1;
	memcpy(nav_pcm[nav_toggle], nav_synth.pcm, (size_t)n * sizeof(int16_t));
	if (!audio_device) return;
	SDL_LockAudioDevice(audio_device);
	start_voice_locked(nav_pcm[nav_toggle], n);
	SDL_UnlockAudioDevice(audio_device);
}

// ---------------------------------------------------------------------------
// Sequencer UI

static void stop_playback(void) {
	audio_stop();
	play_active = 0;
}

static void reset_defaults(void) {
	step_count = 2;
	steps[0].sound = 0; // A1
	steps[0].gap_ms = DEFAULT_GAP_MS;
	steps[1].sound = 4; // B2
	steps[1].gap_ms = DEFAULT_GAP_MS;
	selected_row = 0;
	scroll_row = 0;
}

static int row_count(void) {
	return step_count * 2 + 1;
}

static int end_row_index(void) {
	return step_count * 2;
}

static void format_sound(int key, char* out, size_t size) {
	snprintf(out, size, "%c%d  %s / %s",
		'A' + key / 3, 1 + key % 3,
		texture_names[key / 3], pitch_names[key % 3]);
}

static void format_ms(uint32_t ms, char* out, size_t size) {
	snprintf(out, size, "%u ms", (unsigned)ms);
}

static uint32_t sound_duration_ms(int key) {
	return (uint32_t)((sound_frames[key] * 1000 + AUDIO_RATE / 2) / AUDIO_RATE);
}

static void row_text(int row, char* label, size_t label_size,
		char* meta, size_t meta_size) {
	int count = row_count();
	if (row >= count - 1) {
		uint32_t end_frames = 0;
		uint32_t total = sequence_timing(steps, step_count, NULL, &end_frames);
		snprintf(label, label_size, "END");
		char total_text[32];
		format_ms(total, total_text, sizeof(total_text));
		snprintf(meta, meta_size, "total %s", total_text);
		return;
	}
	int index = row / 2;
	if ((row & 1) == 0) {
		char sound[64];
		format_sound(steps[index].sound, sound, sizeof(sound));
		snprintf(label, label_size, "%d  %s", index + 1, sound);
		char duration[32];
		format_ms(sound_duration_ms(steps[index].sound), duration, sizeof(duration));
		snprintf(meta, meta_size, "%s", duration);
	}
	else {
		snprintf(label, label_size, "Gap");
		char gap[32];
		format_ms((uint32_t)steps[index].gap_ms, gap, sizeof(gap));
		snprintf(meta, meta_size, "%s", gap);
	}
}

static void shake_begin(int axis, int dir) {
	shake_axis = axis;
	NEO_shake_start(&shake, dir, CFG_getMenuAnimations());
}

static int visible_rows(void) {
	int pad = SCALE1(PADDING);
	int content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int info_h = SCALE1(46);
	int gap = SCALE1(4);
	int rows_bottom = content_bottom - info_h - gap;
	int rows_top = NEO_LIST_TOP;
	int rows = (rows_bottom - rows_top) / NEO_ROW_H;
	if (rows < 1) rows = 1;
	return rows;
}

static void draw_screen(void) {
	int pad = SCALE1(PADDING);
	int content_w = screen->w - pad * 2;
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();

	NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
	int hw = NEO_blitHardwareGroup(screen, show_setting);
	NEO_header(screen, "TOOL", "SOUND SEQUENCER", screen->w - pad - hw - SCALE1(12));

	int rows_top = NEO_LIST_TOP;
	int content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int info_h = SCALE1(46);
	int info_gap = SCALE1(4);
	int rows_bottom = content_bottom - info_h - info_gap;
	int rows = visible_rows();
	int count = row_count();
	if (selected_row < 0) selected_row = 0;
	if (selected_row >= count) selected_row = count - 1;
	scroll_row = NEO_list_scroll_start(selected_row, scroll_row, count, rows);
	int end = scroll_row + rows;
	if (end > count) end = count;
	int shake_offset = NEO_shake_offset(&shake);

	for (int row = scroll_row; row < end; row++) {
		int j = row - scroll_row;
		int state = row == selected_row ? NEO_ROW_SELECTED : NEO_ROW_NORMAL;
		int dx = (row == selected_row && !shake_axis) ? shake_offset : 0;
		int dy = (row == selected_row && shake_axis) ? shake_offset : 0;
		SDL_Rect r = {
			pad + dx,
			rows_top + j * NEO_ROW_H + dy,
			content_w,
			NEO_ROW_H
		};
		char label[96];
		char meta[64];
		row_text(row, label, sizeof(label), meta, sizeof(meta));
		NEO_list_row(screen, r, label, meta, state);
	}

	SDL_Rect card = { pad, rows_bottom + info_gap, content_w, info_h };
	NEO_card(screen, card, NEO_color(NEO_ROLE_SURFACE), border, shadow);
	int inner = border + SCALE1(6);
	int inner_x = card.x + inner;
	int inner_w = card.w - inner * 2;
	int tag_y = card.y + inner;
	int tag_h = SCALE1(12);

	const char* status = "READY";
	uint32_t status_color = NEO_color(NEO_GREEN);
	if (play_active) {
		status = "PLAYING";
		status_color = NEO_color(NEO_YELLOW);
	}
	else if (!audio_available) {
		status = "AUDIO OFF";
		status_color = NEO_color(NEO_BLUE);
	}
	NEO_tag(screen, font.label, status, inner_x, tag_y, tag_h, status_color);

	uint32_t end_frames = 0;
	uint32_t total_ms = sequence_timing(steps, step_count, NULL, &end_frames);
	char stats[64];
	snprintf(stats, sizeof(stats), "%d step%s   total %u ms",
		step_count, step_count == 1 ? "" : "s", (unsigned)total_ms);
	char stats_fit[64];
	NEO_fit_text(font.label, stats, stats_fit, sizeof(stats_fit), inner_w / 2);
	int stats_y = tag_y + (tag_h - TTF_FontHeight(font.label)) / 2;
	NEO_text(screen, font.label, stats_fit, inner_x, stats_y, inner_w,
		NEO_color(NEO_INK_SOFT), 1);

	int line_y = tag_y + tag_h + SCALE1(2);
	const char* info = "A1-D3 TapLive sounds; gap is start-to-start (0 ms overlaps)";
	char info_fit[160];
	NEO_fit_text(font.label, info, info_fit, sizeof(info_fit), inner_w);
	NEO_text(screen, font.label, info_fit, inner_x, line_y, inner_w,
		NEO_color(NEO_INK), -1);

	line_y += TTF_FontHeight(font.label) + SCALE1(1);
	const char* controls = "UP/DOWN row  LEFT/RIGHT gap +/-10 ms  L1/R1 +/-1 ms";
	char controls_fit[160];
	NEO_fit_text(font.label, controls, controls_fit, sizeof(controls_fit), inner_w);
	NEO_text(screen, font.label, controls_fit, inner_x, line_y, inner_w,
		NEO_color(NEO_INK_SOFT), -1);

	if (show_setting) {
		NEO_blitHardwareHints(screen, show_setting);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "A", "PLAY", "X", "ADD", "Y", "DELETE", NULL },
			0, screen, 0);
	}
	NEO_blitButtonGroup((char*[]){ "B", "BACK", NULL }, 1, screen, 1);
}

int main(int argc, char* argv[]) {
	(void)argc;
	(void)argv;

	InitSettings();
	PWR_setCPUSpeed(CPU_SPEED_AUTO);
	init_sounds();
	reset_defaults();

	GFX_UI_NEO = 1;
	screen = GFX_init(MODE_MAIN);
	GFX_setClearColor(0xff000000U | (NEO_color(NEO_BG) >> 8));
	PAD_init();
	PWR_init();
	audio_init();

	signal(SIGINT, sigHandler);
	signal(SIGTERM, sigHandler);

	int quit = 0;
	Uint32 refresh_at = 0;
	while (!quit && !signal_quit) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;

		PWR_update(&dirty, &show_setting, NULL, NULL);

		int count = row_count();
		if (selected_row >= count) selected_row = count - 1;
		int end_row = end_row_index();
		int is_end = selected_row >= end_row;
		int step_index = is_end ? -1 : selected_row / 2;
		int is_gap = !is_end && (selected_row & 1);

		if (PAD_justPressed(BTN_B) || PAD_justPressed(BTN_MENU)) {
			quit = 1;
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			int previous = selected_row;
			NEO_list_move_selection(&selected_row, count, 1, 1);
			if (selected_row != previous) {
				audio_navigation();
				shake_begin(1, 1);
				dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_UP)) {
			int previous = selected_row;
			NEO_list_move_selection(&selected_row, count, -1, 1);
			if (selected_row != previous) {
				audio_navigation();
				shake_begin(1, -1);
				dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_LEFT) || PAD_justRepeated(BTN_RIGHT)) {
			int dir = PAD_justRepeated(BTN_RIGHT) ? 1 : -1;
			if (!is_end && !is_gap) {
				int previous = steps[step_index].sound;
				steps[step_index].sound = (previous + dir + 12) % 12;
				if (steps[step_index].sound != previous) {
					stop_playback();
					audio_preview(steps[step_index].sound);
					shake_begin(0, dir);
					dirty = 1;
				}
			}
			else if (!is_end && is_gap) {
				int previous = steps[step_index].gap_ms;
				steps[step_index].gap_ms = clamp_int(previous + dir * GAP_STEP_MS,
					0, GAP_MAX_MS);
				if (steps[step_index].gap_ms != previous) {
					stop_playback();
					shake_begin(0, dir);
					dirty = 1;
				}
			}
		}
		else if (PAD_justRepeated(BTN_L1) || PAD_justRepeated(BTN_R1)) {
			int dir = PAD_justRepeated(BTN_R1) ? 1 : -1;
			if (!is_end && is_gap) {
				int previous = steps[step_index].gap_ms;
				steps[step_index].gap_ms = clamp_int(previous + dir * GAP_FINE_MS,
					0, GAP_MAX_MS);
				if (steps[step_index].gap_ms != previous) {
					stop_playback();
					shake_begin(0, dir);
					dirty = 1;
				}
			}
		}
		else if (PAD_justPressed(BTN_A)) {
			uint32_t end_frames = 0;
			uint32_t duration_ms = sequence_timing(steps, step_count, NULL, &end_frames);
			audio_play_sequence(steps, step_count);
			play_until_ms = SDL_GetTicks() + duration_ms;
			play_active = 1;
			shake_axis = 0;
			NEO_shake_start(&shake, 0, 0);
			dirty = 1;
		}
		else if (PAD_justPressed(BTN_X)) {
			if (step_count < MAX_STEPS) {
				stop_playback();
				int index = step_count++;
				steps[index].sound = 0;
				steps[index].gap_ms = DEFAULT_GAP_MS;
				selected_row = index * 2;
				audio_preview(steps[index].sound);
				shake_begin(1, 1);
				dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_Y)) {
			if (!is_end && step_count > 1) {
				stop_playback();
				for (int i = step_index; i < step_count - 1; i++)
					steps[i] = steps[i + 1];
				step_count--;
				int new_count = row_count();
				if (selected_row >= new_count) selected_row = new_count - 1;
				shake_begin(1, -1);
				dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_START)) {
			stop_playback();
			reset_defaults();
			dirty = 1;
		}

		count = row_count();
		if (selected_row >= count) selected_row = count - 1;
		int previous_scroll = scroll_row;
		scroll_row = NEO_list_scroll_start(selected_row, scroll_row, count, visible_rows());
		if (scroll_row != previous_scroll) dirty = 1;

		Uint32 now = SDL_GetTicks();
		if (play_active && (int32_t)(now - play_until_ms) >= 0) {
			play_active = 0;
			dirty = 1;
		}
		if (play_active && (int32_t)(now - refresh_at) >= 0) {
			refresh_at = now + 250;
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

	audio_quit();
	QuitSettings();
	PWR_quit();
	PAD_quit();
	GFX_quit();
	return 0;
}
