#include "feedback_audio.h"

#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sdl.h"
#include "config.h"

// Feedback voices are the original TapLive keyboard patches A1-D3, synthesized
// at 44.1 kHz at runtime with no sample files. Variation follows TapLive's
// Random mode: up to +/-200*v cents, +/-11.5*v% level and +/-17*v% envelope
// width, plus a little jitter in the contact noise.

#define FEEDBACK_RATE 44100
#define FEEDBACK_MAX_FRAMES 3660
#define FEEDBACK_MS_TO_FRAMES(ms) ((FEEDBACK_RATE * (ms)) / 1000)
#define FEEDBACK_SEQUENCE_MAX_FRAMES 32768
// Extra silence after a blocking sound so the scheduled look-ahead and output
// buffer drain before the caller mutes or suspends audio.
#define FEEDBACK_PLAY_WAIT_DRAIN_MS 180
// Larger than the look-ahead window so scheduled sounds can sit ahead of the
// current callback write position without colliding.
#define FEEDBACK_RING_FRAMES 32768
#define FEEDBACK_RING_MASK (FEEDBACK_RING_FRAMES - 1)
// Rolling window used to learn the SDL/ALSA write-cursor lead. The Brick ALSA
// dmix device has a 2048-frame / ~43 ms period, so callbacks run in bursts and
// the write cursor jumps ahead by around one period at a time.
#define FEEDBACK_RESIDUAL_BUCKETS 16
#define FEEDBACK_RESIDUAL_BUCKET_MS 100
// Small guard above the learned maximum write-cursor lead.
#define FEEDBACK_SCHEDULE_SAFETY 256

static const double feedback_pi = 3.14159265358979323846;

// Touch 0 seeds for the Space (A), Letter (B), Delete (C) and Wide (D) rows
// from TapLive's seeds.h.
static const uint32_t feedback_row_seeds[4][18] = {
	{
		0xb98fb66cu, 0xffaa02d8u, 0x9f11ca7du, 0x26f4a513u, 0x12d9aa53u, 0x262914b5u,
		0x3a2ee0bau, 0xe3202d87u, 0x6eb8187eu, 0xfa24d294u, 0x594a3cc4u, 0xac5ca053u,
		0xc7a581b8u, 0x89c077a2u, 0x15eb3ddeu, 0xec9603f0u, 0x31354130u, 0x00000033u
	},
	{
		0x0e547a79u, 0x355bffefu, 0x7c8f87f7u, 0xb1311d8eu, 0xc55cc4a8u, 0x54655d87u,
		0x389d20fcu, 0x5a8af8f2u, 0xe2f7b204u, 0x532f78a2u, 0x9701e12au, 0x06b465ccu,
		0x95d05ae5u, 0xfead60e2u, 0x278e5504u, 0x54680d74u, 0x31354230u, 0x00000033u
	},
	{
		0xd89aea69u, 0xfb20bba5u, 0xc8d0c7f3u, 0x419f0980u, 0x5439e912u, 0xa49dfcdbu,
		0x49607a19u, 0x4fe5b97au, 0xc607fc78u, 0x66b543a1u, 0x889b6a9fu, 0x2b8187a2u,
		0x2f355444u, 0xb11b2f2fu, 0xd5ec25b0u, 0x6a89cc5au, 0x31354330u, 0x00000033u
	},
	{
		0xbf69a69bu, 0xc672013fu, 0xef0381f8u, 0x159fcdaau, 0x3bad9afcu, 0x02e6ce3au,
		0x9596d5c0u, 0x5d2e3960u, 0x4cbe8e21u, 0x2f1c662au, 0x83fd9027u, 0x5bbd0caau,
		0x8d71df4du, 0x97cade79u, 0xec78ab43u, 0x105695feu, 0x31354430u, 0x00000033u
	}
};

typedef enum {
	FEEDBACK_KEY_A1 = 0, FEEDBACK_KEY_A2, FEEDBACK_KEY_A3,
	FEEDBACK_KEY_B1, FEEDBACK_KEY_B2, FEEDBACK_KEY_B3,
	FEEDBACK_KEY_C1, FEEDBACK_KEY_C2, FEEDBACK_KEY_C3,
	FEEDBACK_KEY_D1, FEEDBACK_KEY_D2, FEEDBACK_KEY_D3,
} FeedbackKey;

typedef struct {
	int key;
	int offset_ms; // start time from the beginning of the sequence
} FeedbackNote;

static const FeedbackNote feedback_positive_notes[] = {
	{ FEEDBACK_KEY_B1, 0 },
	{ FEEDBACK_KEY_B2, 100 },
};
static const FeedbackNote feedback_negative_notes[] = {
	{ FEEDBACK_KEY_C2, 0 },
	{ FEEDBACK_KEY_C1, 100 },
};
static const FeedbackNote feedback_menu_notes[] = {
	{ FEEDBACK_KEY_D2, 0 },
	{ FEEDBACK_KEY_D3, 50 },
	{ FEEDBACK_KEY_D1, 150 },
};
static const FeedbackNote feedback_boot_notes[] = {
	{ FEEDBACK_KEY_A1, 0 },
	{ FEEDBACK_KEY_B1, 70 },
	{ FEEDBACK_KEY_A2, 170 },
	{ FEEDBACK_KEY_C2, 240 },
	{ FEEDBACK_KEY_A3, 340 },
};
static const FeedbackNote feedback_power_down_notes[] = {
	{ FEEDBACK_KEY_A1, 0 },
	{ FEEDBACK_KEY_B1, 70 },
	{ FEEDBACK_KEY_A2, 170 },
	{ FEEDBACK_KEY_C2, 240 },
	{ FEEDBACK_KEY_D3, 340 },
};
static const FeedbackNote feedback_sleep_notes[] = {
	{ FEEDBACK_KEY_C1, 0 },
	{ FEEDBACK_KEY_C3, 60 },
	{ FEEDBACK_KEY_C1, 120 },
};
static const FeedbackNote feedback_wake_notes[] = {
	{ FEEDBACK_KEY_C1, 0 },
	{ FEEDBACK_KEY_C3, 60 },
	{ FEEDBACK_KEY_C3, 120 },
};

// MT19937 for the faint contact noise of the original patch.
typedef struct {
	uint32_t v[624];
	int pos;
} FeedbackNoise;

static void feedback_init_noise(FeedbackNoise* n, const uint32_t* seed) {
	uint32_t* v = n->v;
	v[0] = 19650218u;
	for (int i = 1; i < 624; ++i)
		v[i] = 1812433253u * (v[i - 1] ^ (v[i - 1] >> 30)) + i;
	int i = 1;
	for (int j = 0; j < 624; ++j) {
		v[i] = (v[i] ^ ((v[i - 1] ^ (v[i - 1] >> 30)) * 1664525u)) + seed[j % 18] + j % 18;
		if (++i == 624) {
			v[0] = v[623];
			i = 1;
		}
	}
	for (int j = 0; j < 623; ++j) {
		v[i] = (v[i] ^ ((v[i - 1] ^ (v[i - 1] >> 30)) * 1566083941u)) - i;
		if (++i == 624) {
			v[0] = v[623];
			i = 1;
		}
	}
	v[0] = 0x80000000u;
	n->pos = 624;
}

static uint32_t feedback_word(FeedbackNoise* n) {
	if (n->pos == 624) {
		for (int j = 0; j < 624; ++j) {
			uint32_t z = (n->v[j] & 0x80000000u) | (n->v[(j + 1) % 624] & 0x7fffffffu);
			n->v[j] = n->v[(j + 397) % 624] ^ (z >> 1) ^ ((z & 1u) ? 0x9908b0dfu : 0u);
		}
		n->pos = 0;
	}
	uint32_t x = n->v[n->pos++];
	x ^= x >> 11;
	x ^= (x << 7) & 0x9d2c5680u;
	x ^= (x << 15) & 0xefc60000u;
	return x ^ (x >> 18);
}

static double feedback_unit(FeedbackNoise* n) {
	uint32_t a = feedback_word(n) >> 5;
	return (a * 67108864.0 + (feedback_word(n) >> 6)) / 9007199254740992.0;
}

typedef struct {
	int16_t pcm[FEEDBACK_MAX_FRAMES];
	double scratch[FEEDBACK_MAX_FRAMES];
	uint32_t state;
	double cents;
} FeedbackSynth;

static double feedback_random_signed(FeedbackSynth* s) {
	uint32_t x = s->state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	s->state = x;
	return x / 2147483648.0 - 1.0;
}

static void feedback_synth_init(FeedbackSynth* s, uint32_t seed) {
	memset(s, 0, sizeof(*s));
	s->state = seed ? seed : 315u;
}

static double feedback_sq(double x) {
	return x * x;
}

static int feedback_render_key(FeedbackSynth* s, int key, double cents, double force,
		double width, double variation) {
	static const int base[] = {1335, 1790, 722, 331};
	static const int frames[] = {882, 309, 706, 3660};
	static const double gain[] = {1, .84, 1.22, 1.56};
	static const double steps[] = {-4, 0, 3};
	int row = key / 3;
	if (row < 0 || row > 3) return 0;
	int key_frames = frames[row];
	double ratio = pow(2, (steps[key % 3] + cents / 100) / 12);
	double phase = 2 * feedback_pi * base[row] / 1000;
	double scale = pow(ratio, .55) / width;
	double* out = s->scratch;
	double low = 0;
	double sum = 0;
	s->cents = cents;

	FeedbackNoise noise;
	feedback_init_noise(&noise, feedback_row_seeds[row]);
	double jitter = -.04 + .08 * feedback_unit(&noise);
	if (variation > 0)
		jitter += .09 * variation * feedback_random_signed(s);

	for (int i = 0; i < key_frames; i++) {
		double ms = 1000. * i / FEEDBACK_RATE;
		double t = ms * scale;
		double p = phase * ms * ratio;
		double x;
		if (row == 0) {
			double edge = (1 - exp(-t / .26)) * exp(-feedback_sq(t / 2.32));
			double core = sin(p + .13 * sin(p) * exp(-t / .9)) + .27 * sin(.71 * p + .44);
			double ring = .063 * sin(.74 * p) + .046 * sin(1.24 * p + .9);
			x = edge * (core + .074 * sin(2.32 * p)) + ring * exp(-t / 6.5);
		}
		else if (row == 1) {
			double env = (1 - exp(-t / .14)) * exp(-t / 1.57);
			x = (sin(p + .18 * (1 - exp(-t / .5))) + .145 * sin(1.27 * p) +
				.06 * sin(.81 * p)) * env;
			x *= fmax(0, fmin(1, (4.52 - t) / 1.6));
		}
		else if (row == 2) {
			double env = exp(-feedback_sq((t - 3.25) / 2.14));
			x = sin(p + .02 * sin(2 * p)) * env + .025 * sin(p * 1.055) * exp(-t / 7);
		}
		else {
			double env = (1 - exp(-t / .65)) * exp(-feedback_sq(t / 5.3));
			double body = sin(p + .38) + .48 * sin(2.05 * p) + .78 * sin(2.95 * p - .43);
			double tail = sin(p) + .27 * sin(3.01 * p + .57);
			x = body * env + .28 * tail * exp(-t / 20);
		}
		low += .26 * (2 * feedback_unit(&noise) - 1 - low);
		x = tanh((1 + jitter) * x + .008 * low * exp(-t / 2));
		out[i] = x * feedback_sq(fmin(1, fmin(ms / .24,
			(key_frames - 1 - i) / (.21 * key_frames))));
		sum += out[i];
	}

	double avg = sum * 2 / (key_frames - 1);
	double peak = 0;
	double energy = 0;
	for (int i = 0; i < key_frames; i++) {
		out[i] -= avg * feedback_sq(sin(feedback_pi * i / (key_frames - 1)));
		peak = fmax(peak, fabs(out[i]));
		energy += feedback_sq(out[i]);
	}
	double volume = force * fmin(.35 / peak, 1.72 * gain[row] / sqrt(energy));
	for (int i = 0; i < key_frames; i++)
		s->pcm[i] = (int16_t)round(out[i] * volume * 32767);
	return key_frames;
}

static int feedback_synth_play_key(FeedbackSynth* s, int key, int variation, double base_cents) {
	if (variation < 0) variation = 0;
	if (variation > 100) variation = 100;
	if (!variation)
		return feedback_render_key(s, key, base_cents, 1, 1, 0);
	double v = variation * .01;
	double cents = base_cents + 200 * v * feedback_random_signed(s);
	double force = 1 + .115 * v * feedback_random_signed(s);
	double width = 1 + .17 * v * feedback_random_signed(s);
	return feedback_render_key(s, key, cents, force, width, v);
}

static int feedback_place_key(FeedbackSynth* s, int key, int variation,
		int16_t* out, int offset, int cap) {
	if (offset < 0) offset = 0;
	if (offset >= cap) return 0;
	int n = feedback_synth_play_key(s, key, variation, 0);
	if (offset + n > cap) n = cap - offset;
	if (n > 0) memcpy(out + offset, s->pcm, (size_t)n * sizeof(int16_t));
	return n;
}

static int feedback_render_notes(FeedbackSynth* s, const FeedbackNote* notes,
		int count, int variation, int16_t* out, int cap) {
	memset(out, 0, (size_t)cap * sizeof(int16_t));
	int end = 0;
	for (int i = 0; i < count; i++) {
		int offset = FEEDBACK_MS_TO_FRAMES(notes[i].offset_ms);
		int n = feedback_place_key(s, notes[i].key, variation, out, offset, cap);
		if (offset + n > end) end = offset + n;
	}
	return end;
}

static int feedback_synth_sound(FeedbackSynth* s, FeedbackSoundId sound,
		int variation, int16_t* out, int cap) {
	if (sound == FEEDBACK_SOUND_LOW_CLICK) {
		int n = feedback_synth_play_key(s, FEEDBACK_KEY_A1, variation, 0);
		if (n > cap) n = cap;
		memcpy(out, s->pcm, (size_t)n * sizeof(int16_t));
		return n;
	}
	if (sound == FEEDBACK_SOUND_HIGH_CLICK) {
		int n = feedback_synth_play_key(s, FEEDBACK_KEY_A3, variation, 0);
		if (n > cap) n = cap;
		memcpy(out, s->pcm, (size_t)n * sizeof(int16_t));
		return n;
	}
	if (sound == FEEDBACK_SOUND_POSITIVE)
		return feedback_render_notes(s, feedback_positive_notes,
			(int)(sizeof(feedback_positive_notes) / sizeof(feedback_positive_notes[0])),
			variation, out, cap);
	if (sound == FEEDBACK_SOUND_NEGATIVE)
		return feedback_render_notes(s, feedback_negative_notes,
			(int)(sizeof(feedback_negative_notes) / sizeof(feedback_negative_notes[0])),
			variation, out, cap);
	if (sound == FEEDBACK_SOUND_MENU_CHIRP)
		return feedback_render_notes(s, feedback_menu_notes,
			(int)(sizeof(feedback_menu_notes) / sizeof(feedback_menu_notes[0])),
			variation, out, cap);
	if (sound == FEEDBACK_SOUND_BOOT_CHIRP)
		return feedback_render_notes(s, feedback_boot_notes,
			(int)(sizeof(feedback_boot_notes) / sizeof(feedback_boot_notes[0])),
			variation, out, cap);
	if (sound == FEEDBACK_SOUND_POWER_DOWN_CHIRP)
		return feedback_render_notes(s, feedback_power_down_notes,
			(int)(sizeof(feedback_power_down_notes) / sizeof(feedback_power_down_notes[0])),
			variation, out, cap);
	if (sound == FEEDBACK_SOUND_SLEEP_CHIRP)
		return feedback_render_notes(s, feedback_sleep_notes,
			(int)(sizeof(feedback_sleep_notes) / sizeof(feedback_sleep_notes[0])),
			variation, out, cap);
	if (sound == FEEDBACK_SOUND_WAKE_CHIRP)
		return feedback_render_notes(s, feedback_wake_notes,
			(int)(sizeof(feedback_wake_notes) / sizeof(feedback_wake_notes[0])),
			variation, out, cap);
	return 0;
}

typedef struct {
	SDL_AudioDeviceID device;
	int initialized;
	int failed;
	int paused;
	int atexit_registered;
	int external;
	unsigned int external_device;
	int rate;
	FeedbackSynth synth;
	int mix[FEEDBACK_RING_FRAMES];
	// Absolute samples produced by the audio callback since the timeline was
	// reset. Ring index is produced & mask.
	uint64_t produced;
	// Max (produced - wall_clock_samples) in recent 100 ms buckets. Shifting a
	// trigger onto this wall-clock timeline removes the callback-burst jitter.
	int64_t residual_bucket_max[FEEDBACK_RESIDUAL_BUCKETS];
	uint64_t residual_bucket_slot[FEEDBACK_RESIDUAL_BUCKETS];
} FeedbackAudioState;

static FeedbackAudioState feedback_engine = { .rate = FEEDBACK_RATE };
static pthread_mutex_t feedback_lock = PTHREAD_MUTEX_INITIALIZER;

// Master switch. Every entry point checks this so no caller can bypass the
// Settings toggle. When disabled, sounds are never synthesized or scheduled,
// and both the private callback and external mixer actively discard pending
// samples instead of emitting them.
static int feedback_output_enabled(void) {
	return CFG_getUIFeedbackSounds() ? 1 : 0;
}

static uint64_t feedback_now_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int64_t feedback_ns_to_samples(uint64_t ns, int rate) {
	return (int64_t)(((__int128)ns * rate) / 1000000000LL);
}

static void feedback_record_residual(int64_t residual, uint64_t now_ns) {
	uint64_t now_ms = now_ns / 1000000ULL;
	uint64_t slot = now_ms / FEEDBACK_RESIDUAL_BUCKET_MS;
	unsigned idx = (unsigned)(slot % FEEDBACK_RESIDUAL_BUCKETS);
	if (feedback_engine.residual_bucket_slot[idx] != slot) {
		feedback_engine.residual_bucket_slot[idx] = slot;
		feedback_engine.residual_bucket_max[idx] = residual;
	}
	else if (residual > feedback_engine.residual_bucket_max[idx]) {
		feedback_engine.residual_bucket_max[idx] = residual;
	}
}

static int64_t feedback_recent_max_residual(uint64_t now_ns) {
	uint64_t now_slot = (now_ns / 1000000ULL) / FEEDBACK_RESIDUAL_BUCKET_MS;
	int64_t best = INT64_MIN;
	for (int i = 0; i < FEEDBACK_RESIDUAL_BUCKETS; i++) {
		uint64_t slot = feedback_engine.residual_bucket_slot[i];
		if (slot == UINT64_MAX) continue;
		if (now_slot < slot || now_slot - slot >= FEEDBACK_RESIDUAL_BUCKETS) continue;
		if (feedback_engine.residual_bucket_max[i] > best)
			best = feedback_engine.residual_bucket_max[i];
	}
	if (best == INT64_MIN)
		best = (int64_t)feedback_engine.produced - feedback_ns_to_samples(now_ns, feedback_engine.rate);
	return best;
}

static void feedback_reset_timeline_locked(void) {
	feedback_engine.produced = 0;
	for (int i = 0; i < FEEDBACK_RESIDUAL_BUCKETS; i++) {
		feedback_engine.residual_bucket_slot[i] = UINT64_MAX;
		feedback_engine.residual_bucket_max[i] = 0;
	}
	uint64_t now_ns = feedback_now_ns();
	int64_t residual = -(int64_t)feedback_ns_to_samples(now_ns, feedback_engine.rate);
	feedback_record_residual(residual, now_ns);
}

static void feedback_callback(void* userdata, Uint8* stream, int bytes) {
	(void)userdata;
	int16_t* out = (int16_t*)stream;
	int frames = bytes / 4;
	int enabled = feedback_output_enabled();
	pthread_mutex_lock(&feedback_lock);
	uint64_t index = feedback_engine.produced;
	for (int i = 0; i < frames; i++) {
		int x = feedback_engine.mix[index & FEEDBACK_RING_MASK];
		feedback_engine.mix[index & FEEDBACK_RING_MASK] = 0;
		index++;
		int16_t sample = 0;
		if (enabled) {
			if (x > 32767) x = 32767;
			else if (x < -32768) x = -32768;
			sample = (int16_t)x;
		}
		*out++ = sample;
		*out++ = sample;
	}
	feedback_engine.produced = index;
	uint64_t now_ns = feedback_now_ns();
	int64_t residual = (int64_t)index - feedback_ns_to_samples(now_ns, feedback_engine.rate);
	feedback_record_residual(residual, now_ns);
	pthread_mutex_unlock(&feedback_lock);
}

static void feedback_atexit(void) {
	FeedbackAudioEngine_quit();
}

void FeedbackAudioEngine_quit(void) {
	if (feedback_engine.device) {
		SDL_PauseAudioDevice(feedback_engine.device, 1);
		SDL_CloseAudioDevice(feedback_engine.device);
		feedback_engine.device = 0;
	}
	if (feedback_engine.initialized)
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
	pthread_mutex_lock(&feedback_lock);
	feedback_engine.initialized = 0;
	feedback_engine.paused = 0;
	feedback_engine.produced = 0;
	memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
	for (int i = 0; i < FEEDBACK_RESIDUAL_BUCKETS; i++)
		feedback_engine.residual_bucket_slot[i] = UINT64_MAX;
	pthread_mutex_unlock(&feedback_lock);
}

void FeedbackAudioEngine_init(void) {
	if (!feedback_output_enabled())
		return;
	pthread_mutex_lock(&feedback_lock);
	int skip = feedback_engine.initialized || feedback_engine.failed || feedback_engine.external;
	pthread_mutex_unlock(&feedback_lock);
	if (skip)
		return;

	if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
		fprintf(stderr, "FeedbackAudioEngine: SDL audio init failed: %s\n", SDL_GetError());
		feedback_engine.failed = 1;
		return;
	}

	SDL_AudioSpec want;
	SDL_AudioSpec got;
	memset(&want, 0, sizeof(want));
	memset(&got, 0, sizeof(got));
	want.freq = FEEDBACK_RATE;
	want.format = AUDIO_S16SYS;
	want.channels = 2;
	want.callback = feedback_callback;

	SDL_AudioDeviceID device = 0;
	for (int frames = 256; !device && frames <= 1024; frames *= 2) {
		want.samples = frames;
		device = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0);
	}
	if (!device) {
		fprintf(stderr, "FeedbackAudioEngine: SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		feedback_engine.failed = 1;
		return;
	}

	pthread_mutex_lock(&feedback_lock);
	feedback_engine.device = device;
	feedback_engine.initialized = 1;
	feedback_engine.paused = 0;
	feedback_engine.rate = FEEDBACK_RATE;
	memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
	feedback_reset_timeline_locked();
	feedback_synth_init(&feedback_engine.synth, (uint32_t)SDL_GetPerformanceCounter());
	if (!feedback_engine.atexit_registered) {
		atexit(feedback_atexit);
		feedback_engine.atexit_registered = 1;
	}
	pthread_mutex_unlock(&feedback_lock);
	SDL_PauseAudioDevice(device, 0);
}

void FeedbackAudioEngine_suspend(void) {
	if (feedback_engine.external) {
		pthread_mutex_lock(&feedback_lock);
		memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
		feedback_reset_timeline_locked();
		feedback_engine.paused = 1;
		pthread_mutex_unlock(&feedback_lock);
		return;
	}
	if (!feedback_engine.initialized || !feedback_engine.device)
		return;
	SDL_PauseAudioDevice(feedback_engine.device, 1);
	pthread_mutex_lock(&feedback_lock);
	memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
	feedback_reset_timeline_locked();
	feedback_engine.paused = 1;
	pthread_mutex_unlock(&feedback_lock);
}

void FeedbackAudioEngine_resume(void) {
	if (feedback_engine.external) {
		pthread_mutex_lock(&feedback_lock);
		memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
		feedback_reset_timeline_locked();
		feedback_engine.paused = 0;
		pthread_mutex_unlock(&feedback_lock);
		return;
	}
	if (!feedback_engine.initialized || !feedback_engine.device)
		return;
	pthread_mutex_lock(&feedback_lock);
	memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
	feedback_reset_timeline_locked();
	feedback_engine.paused = 0;
	pthread_mutex_unlock(&feedback_lock);
	SDL_PauseAudioDevice(feedback_engine.device, 0);
}

void FeedbackAudioEngine_useExternalOutput(int sample_rate, unsigned int device_id) {
	if (sample_rate <= 0) sample_rate = FEEDBACK_RATE;
	// If a private device was already opened, close it before switching.
	int had_private = 0;
	pthread_mutex_lock(&feedback_lock);
	had_private = feedback_engine.initialized || feedback_engine.device;
	pthread_mutex_unlock(&feedback_lock);
	if (had_private)
		FeedbackAudioEngine_quit();

	pthread_mutex_lock(&feedback_lock);
	feedback_engine.external = 1;
	feedback_engine.external_device = device_id;
	feedback_engine.rate = sample_rate;
	feedback_engine.paused = 0;
	feedback_engine.failed = 0;
	memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
	feedback_reset_timeline_locked();
	feedback_synth_init(&feedback_engine.synth, (uint32_t)SDL_GetPerformanceCounter());
	pthread_mutex_unlock(&feedback_lock);
}

void FeedbackAudioEngine_clearExternalOutput(void) {
	pthread_mutex_lock(&feedback_lock);
	if (feedback_engine.external) {
		feedback_engine.external = 0;
		feedback_engine.external_device = 0;
		feedback_engine.rate = FEEDBACK_RATE;
		feedback_engine.paused = 0;
		feedback_engine.produced = 0;
		memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
		for (int i = 0; i < FEEDBACK_RESIDUAL_BUCKETS; i++)
			feedback_engine.residual_bucket_slot[i] = UINT64_MAX;
	}
	pthread_mutex_unlock(&feedback_lock);
}

void FeedbackAudioEngine_mix(int16_t* interleaved_stereo, int frame_count) {
	if (!interleaved_stereo || frame_count <= 0) return;
	int enabled = feedback_output_enabled();
	pthread_mutex_lock(&feedback_lock);
	if (!feedback_engine.external) {
		pthread_mutex_unlock(&feedback_lock);
		return;
	}
	uint64_t index = feedback_engine.produced;
	for (int i = 0; i < frame_count; i++) {
		int x = feedback_engine.mix[index & FEEDBACK_RING_MASK];
		feedback_engine.mix[index & FEEDBACK_RING_MASK] = 0;
		index++;
		if (enabled && x) {
			int left = interleaved_stereo[i * 2] + x;
			int right = interleaved_stereo[i * 2 + 1] + x;
			if (left > 32767) left = 32767;
			else if (left < -32768) left = -32768;
			if (right > 32767) right = 32767;
			else if (right < -32768) right = -32768;
			interleaved_stereo[i * 2] = (int16_t)left;
			interleaved_stereo[i * 2 + 1] = (int16_t)right;
		}
	}
	feedback_engine.produced = index;
	uint64_t now_ns = feedback_now_ns();
	int64_t residual = (int64_t)index - feedback_ns_to_samples(now_ns, feedback_engine.rate);
	feedback_record_residual(residual, now_ns);
	pthread_mutex_unlock(&feedback_lock);
}

static int feedback_resample(const int16_t* in, int in_frames, int out_rate,
		int16_t* out, int out_capacity) {
	if (out_rate == FEEDBACK_RATE) {
		int n = in_frames < out_capacity ? in_frames : out_capacity;
		memcpy(out, in, (size_t)n * sizeof(int16_t));
		return n;
	}
	double step = (double)FEEDBACK_RATE / (double)out_rate;
	int out_frames = 0;
	for (double pos = 0.0; pos < (double)(in_frames - 1) && out_frames < out_capacity; pos += step) {
		int i0 = (int)pos;
		int i1 = i0 + 1 < in_frames ? i0 + 1 : i0;
		double frac = pos - (double)i0;
		double value = (double)in[i0] * (1.0 - frac) + (double)in[i1] * frac;
		out[out_frames++] = (int16_t)llround(value);
	}
	return out_frames;
}

static void feedback_schedule_locked(const int16_t* pcm, int frames, uint64_t now_ns) {
	if (feedback_engine.paused || frames <= 0)
		return;
	int rate = feedback_engine.rate;
	int64_t now_samples = feedback_ns_to_samples(now_ns, rate);
	int64_t max_residual = feedback_recent_max_residual(now_ns);
	int64_t scheduled = now_samples + max_residual + FEEDBACK_SCHEDULE_SAFETY;
	int64_t produced = (int64_t)feedback_engine.produced;
	int64_t delta = scheduled - produced;
	if (delta < 0) delta = 0;
	if (delta + frames >= FEEDBACK_RING_FRAMES)
		delta = FEEDBACK_RING_FRAMES - frames - 1;
	uint64_t start = feedback_engine.produced + (uint64_t)delta;
	for (int i = 0; i < frames; i++) {
		int index = (int)((start + (uint64_t)i) & FEEDBACK_RING_MASK);
		feedback_engine.mix[index] += pcm[i] * 2;
	}
}

static int feedback_play_internal(FeedbackSoundId sound, int variationPercent,
		int* duration_ms) {
	if (duration_ms) *duration_ms = 0;
	if (!feedback_output_enabled())
		return 0;
	if ((int)sound < 0 || sound >= FEEDBACK_SOUND_COUNT)
		return 0;

	// Render outside the audio lock so the callback never stalls on synthesis.
	// The event timestamp is taken before rendering so synthesis time does not
	// become part of the spacing between successive feedback sounds.
	uint64_t now_ns = feedback_now_ns();
	int16_t source[FEEDBACK_SEQUENCE_MAX_FRAMES];
	int frames = feedback_synth_sound(&feedback_engine.synth, sound,
		variationPercent, source, (int)(sizeof(source) / sizeof(source[0])));
	if (frames <= 0)
		return 0;
	int16_t rendered[FEEDBACK_SEQUENCE_MAX_FRAMES];
	int rendered_frames = 0;
	int external = 0;
	int out_rate = FEEDBACK_RATE;
	pthread_mutex_lock(&feedback_lock);
	external = feedback_engine.external;
	out_rate = feedback_engine.rate;
	pthread_mutex_unlock(&feedback_lock);
	if (external) {
		rendered_frames = feedback_resample(source, frames, out_rate,
			rendered, (int)(sizeof(rendered) / sizeof(rendered[0])));
	}
	else {
		FeedbackAudioEngine_init();
		pthread_mutex_lock(&feedback_lock);
		int ready = feedback_engine.initialized && feedback_engine.device;
		pthread_mutex_unlock(&feedback_lock);
		if (!ready)
			return 0;
		rendered_frames = frames;
		memcpy(rendered, source, (size_t)frames * sizeof(int16_t));
	}
	if (rendered_frames <= 0)
		return 0;

	if (duration_ms && out_rate > 0) {
		*duration_ms = (rendered_frames * 1000 + out_rate - 1) / out_rate;
	}

	pthread_mutex_lock(&feedback_lock);
	if (external) {
		if (feedback_engine.external)
			feedback_schedule_locked(rendered, rendered_frames, now_ns);
	}
	else if (feedback_engine.initialized && feedback_engine.device) {
		feedback_schedule_locked(rendered, rendered_frames, now_ns);
	}
	unsigned int external_device = feedback_engine.external_device;
	int is_external = feedback_engine.external;
	pthread_mutex_unlock(&feedback_lock);

	if (is_external && external_device)
		SDL_PauseAudioDevice((SDL_AudioDeviceID)external_device, 0);
	return rendered_frames;
}

void FeedbackAudioEngine_play(FeedbackSoundId sound, int variationPercent) {
	(void)feedback_play_internal(sound, variationPercent, NULL);
}

void FeedbackAudioEngine_playAndWait(FeedbackSoundId sound, int variationPercent) {
	int duration_ms = 0;
	if (feedback_play_internal(sound, variationPercent, &duration_ms) <= 0)
		return;
	SDL_Delay((Uint32)(duration_ms + FEEDBACK_PLAY_WAIT_DRAIN_MS));
}
