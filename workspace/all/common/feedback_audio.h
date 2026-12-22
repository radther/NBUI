#ifndef __FEEDBACK_AUDIO_H__
#define __FEEDBACK_AUDIO_H__

#include <stdint.h>

// FeedbackAudioEngine plays short, deterministic synth voices for UI feedback.
// It normally owns its own SDL audio device; apps that already have an audio
// output callback (eg. minarch gaming audio) can attach that instead. Callers
// name the feedback sound they want; the engine handles synthesis, variation
// and playback. Call play from the main UI thread.

typedef enum {
	FEEDBACK_SOUND_LOW_CLICK = 0,   // TapLive A1 (list, X/Y, triggers)
	FEEDBACK_SOUND_HIGH_CLICK = 1,  // TapLive A3 (volume/brightness, Start/Select)
	FEEDBACK_SOUND_POSITIVE = 2,    // TapLive B1 -> B2, 100 ms apart (A/forward)
	FEEDBACK_SOUND_NEGATIVE = 3,    // TapLive C2 -> C1, 100 ms apart (B/back)
	FEEDBACK_SOUND_CHIRP = 4,       // TapLive D2 -> D3 -> D1 (Menu)
	FEEDBACK_SOUND_COUNT
} FeedbackSoundId;

#define FEEDBACK_LOW_CLICK_VARIATION 20
#define FEEDBACK_HIGH_CLICK_VARIATION 20
#define FEEDBACK_POSITIVE_VARIATION 10
#define FEEDBACK_NEGATIVE_VARIATION 10
#define FEEDBACK_CHIRP_VARIATION 0

// Open the audio device ahead of the first sound (optional; play lazily opens
// it too). Safe to call repeatedly.
void FeedbackAudioEngine_init(void);

// Close the audio device and clear pending sounds. Safe to call repeatedly.
void FeedbackAudioEngine_quit(void);

// Pause/resume output around system sleep so the device stays quiet while the
// screen is off.
void FeedbackAudioEngine_suspend(void);
void FeedbackAudioEngine_resume(void);

// Route feedback sounds into an existing SDL audio callback instead of opening
// a private device. sample_rate is the callback's output rate; device_id is
// unpaused on demand so menu sounds are audible even if game audio stopped.
void FeedbackAudioEngine_useExternalOutput(int sample_rate, unsigned int device_id);

// Detach from the external output callback (eg. before closing its device).
void FeedbackAudioEngine_clearExternalOutput(void);

// Mix pending feedback samples into an interleaved stereo S16 buffer. Call
// once per external output callback with the same frame count as the device.
void FeedbackAudioEngine_mix(int16_t* interleaved_stereo, int frame_count);

// Play a named feedback sound. variationPercent is 0..100 and controls how much
// this trigger may drift in pitch, level, envelope and contact noise (clamped).
// Positive/negative are two-note sequences 100 ms apart; chirp is the
// three-note D2 ->50 ms-> D3 ->100 ms-> D1 Menu sequence.
void FeedbackAudioEngine_play(FeedbackSoundId sound, int variationPercent);

#endif
