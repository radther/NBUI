#include "feedback_audio.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdl.h"

// The navigation voice is the TapLive A1 ("Space, low") synth patch, ported
// on its own (no sample files, no other patches). It renders 882 frames at
// 44.1 kHz. Variation follows TapLive's Random mode: up to +/-200*v cents,
// +/-11.5*v% level and +/-17*v% envelope width, plus a little jitter in the
// contact noise.

#define FEEDBACK_RATE 44100
#define FEEDBACK_MAX_FRAMES 882
#define FEEDBACK_RING_FRAMES 8192
#define FEEDBACK_RING_MASK (FEEDBACK_RING_FRAMES - 1)

static const double feedback_pi = 3.14159265358979323846;

// Touch 0 seed for A1 from TapLive's seeds.h.
static const uint32_t feedback_a1_seed[18] = {
	0xb98fb66cu, 0xffaa02d8u, 0x9f11ca7du, 0x26f4a513u, 0x12d9aa53u, 0x262914b5u,
	0x3a2ee0bau, 0xe3202d87u, 0x6eb8187eu, 0xfa24d294u, 0x594a3cc4u, 0xac5ca053u,
	0xc7a581b8u, 0x89c077a2u, 0x15eb3ddeu, 0xec9603f0u, 0x31354130u, 0x00000033u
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

static int feedback_render_a1(FeedbackSynth* s, double cents, double force,
		double width, double variation) {
	const int frames = FEEDBACK_MAX_FRAMES;
	const double base = 1335.0;
	const double gain = 1.0;
	const double step = -4.0;
	double ratio = pow(2, (step + cents / 100) / 12);
	double phase = 2 * feedback_pi * base / 1000;
	double scale = pow(ratio, .55) / width;
	double* out = s->scratch;
	double low = 0;
	double sum = 0;
	s->cents = cents;

	FeedbackNoise noise;
	feedback_init_noise(&noise, feedback_a1_seed);
	double jitter = -.04 + .08 * feedback_unit(&noise);
	if (variation > 0)
		jitter += .09 * variation * feedback_random_signed(s);

	for (int i = 0; i < frames; i++) {
		double ms = 1000. * i / FEEDBACK_RATE;
		double t = ms * scale;
		double p = phase * ms * ratio;
		double edge = (1 - exp(-t / .26)) * exp(-feedback_sq(t / 2.32));
		double core = sin(p + .13 * sin(p) * exp(-t / .9)) + .27 * sin(.71 * p + .44);
		double ring = .063 * sin(.74 * p) + .046 * sin(1.24 * p + .9);
		double x = edge * (core + .074 * sin(2.32 * p)) + ring * exp(-t / 6.5);
		low += .26 * (2 * feedback_unit(&noise) - 1 - low);
		x = tanh((1 + jitter) * x + .008 * low * exp(-t / 2));
		out[i] = x * feedback_sq(fmin(1, fmin(ms / .24, (frames - 1 - i) / (.21 * frames))));
		sum += out[i];
	}

	double avg = sum * 2 / (frames - 1);
	double peak = 0;
	double energy = 0;
	for (int i = 0; i < frames; i++) {
		out[i] -= avg * feedback_sq(sin(feedback_pi * i / (frames - 1)));
		peak = fmax(peak, fabs(out[i]));
		energy += feedback_sq(out[i]);
	}
	double volume = force * fmin(.35 / peak, 1.72 * gain / sqrt(energy));
	for (int i = 0; i < frames; i++)
		s->pcm[i] = (int16_t)round(out[i] * volume * 32767);
	return frames;
}

static int feedback_synth_play(FeedbackSynth* s, int variation, double base_cents) {
	if (variation < 0) variation = 0;
	if (variation > 100) variation = 100;
	if (!variation)
		return feedback_render_a1(s, base_cents, 1, 1, 0);
	double v = variation * .01;
	double cents = base_cents + 200 * v * feedback_random_signed(s);
	double force = 1 + .115 * v * feedback_random_signed(s);
	double width = 1 + .17 * v * feedback_random_signed(s);
	return feedback_render_a1(s, cents, force, width, v);
}

typedef struct {
	SDL_AudioDeviceID device;
	int initialized;
	int failed;
	int paused;
	int atexit_registered;
	FeedbackSynth synth;
	int mix[FEEDBACK_RING_FRAMES];
	int head;
} FeedbackAudioState;

static FeedbackAudioState feedback_engine;

static void feedback_callback(void* userdata, Uint8* stream, int bytes) {
	(void)userdata;
	int16_t* out = (int16_t*)stream;
	int frames = bytes / 4;
	for (int i = 0; i < frames; i++) {
		int x = feedback_engine.mix[feedback_engine.head];
		feedback_engine.mix[feedback_engine.head] = 0;
		feedback_engine.head = (feedback_engine.head + 1) & FEEDBACK_RING_MASK;
		int16_t sample = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
		*out++ = sample;
		*out++ = sample;
	}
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
	feedback_engine.initialized = 0;
	feedback_engine.paused = 0;
	feedback_engine.head = 0;
	memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
}

void FeedbackAudioEngine_init(void) {
	if (feedback_engine.initialized || feedback_engine.failed)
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

	feedback_engine.device = device;
	feedback_engine.initialized = 1;
	feedback_engine.paused = 0;
	feedback_engine.head = 0;
	memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
	feedback_synth_init(&feedback_engine.synth, (uint32_t)SDL_GetPerformanceCounter());
	if (!feedback_engine.atexit_registered) {
		atexit(feedback_atexit);
		feedback_engine.atexit_registered = 1;
	}
	SDL_PauseAudioDevice(device, 0);
}

void FeedbackAudioEngine_suspend(void) {
	if (!feedback_engine.initialized || !feedback_engine.device)
		return;
	SDL_LockAudioDevice(feedback_engine.device);
	feedback_engine.head = 0;
	memset(feedback_engine.mix, 0, sizeof(feedback_engine.mix));
	SDL_UnlockAudioDevice(feedback_engine.device);
	SDL_PauseAudioDevice(feedback_engine.device, 1);
	feedback_engine.paused = 1;
}

void FeedbackAudioEngine_resume(void) {
	if (!feedback_engine.initialized || !feedback_engine.device)
		return;
	SDL_PauseAudioDevice(feedback_engine.device, 0);
	feedback_engine.paused = 0;
}

void FeedbackAudioEngine_play(FeedbackSoundId sound, int variationPercent) {
	if (sound != FEEDBACK_SOUND_NAVIGATION)
		return;
	FeedbackAudioEngine_init();
	if (!feedback_engine.initialized || !feedback_engine.device)
		return;

	SDL_LockAudioDevice(feedback_engine.device);
	if (!feedback_engine.paused) {
		int frames = feedback_synth_play(&feedback_engine.synth, variationPercent, 0);
		for (int i = 0; i < frames; i++) {
			int index = (feedback_engine.head + i) & FEEDBACK_RING_MASK;
			feedback_engine.mix[index] += feedback_engine.synth.pcm[i] * 2;
		}
	}
	SDL_UnlockAudioDevice(feedback_engine.device);
}
