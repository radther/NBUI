#ifndef __FEEDBACK_AUDIO_H__
#define __FEEDBACK_AUDIO_H__

// FeedbackAudioEngine plays short, deterministic synth voices for UI feedback.
// It owns its own SDL audio device and is safe to call from the main UI thread.
// Callers name the feedback sound they want; the engine handles synthesis,
// variation and playback.

typedef enum {
	FEEDBACK_SOUND_NAVIGATION = 0,
	FEEDBACK_SOUND_COUNT
} FeedbackSoundId;

// TapLive A1 ("Space, low") with 20% variation for list navigation.
#define FEEDBACK_NAVIGATION_VARIATION 20

// Open the audio device ahead of the first sound (optional; play lazily opens
// it too). Safe to call repeatedly.
void FeedbackAudioEngine_init(void);

// Close the audio device and clear pending sounds. Safe to call repeatedly.
void FeedbackAudioEngine_quit(void);

// Pause/resume output around system sleep so the device stays quiet while the
// screen is off.
void FeedbackAudioEngine_suspend(void);
void FeedbackAudioEngine_resume(void);

// Play a named feedback sound. variationPercent is 0..100 and controls how much
// this trigger may drift in pitch, level, envelope and contact noise (clamped).
void FeedbackAudioEngine_play(FeedbackSoundId sound, int variationPercent);

#endif
