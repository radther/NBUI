#ifndef TAP_H
#define TAP_H
#include <stdint.h>

enum { TAP_RATE = 44100, TAP_MAX = 3660 };
/* One reusable workspace per producer. No heap, I/O or device dependencies.
   Keep it off a small audio thread stack. PCM is valid until the next call. */
typedef struct {
    int16_t pcm[TAP_MAX];
    double scratch[TAP_MAX];
    uint32_t state;
    double cents;
} Tap;

void tap_init(Tap *s, uint32_t seed);
/* Key 0..11 in row order A1, A2, A3, B1 ... D3. Returns samples, 0 on error.
   variation 0..100. 0 is identical to original take 0.
   base_cents optionally offsets the whole sound, e.g. from list position. */
int tap_play(Tap *s, int key, int variation, double base_cents);
int tap_original(Tap *s, int key, int take); /* exact TAP cycle, take 0..4 */
#endif
