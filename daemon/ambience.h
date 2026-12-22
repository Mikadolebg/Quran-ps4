#ifndef QURAN_AMBIENCE_H
#define QURAN_AMBIENCE_H

#include <stddef.h>
#include <stdint.h>

/* The sounds that play instead of the recitation while a jump is held
   (enum qr_scrub_sound, daemon/player.c): made here from noise at the
   output's rate (OUTPUT_RATE), so that nothing is fetched or shipped,
   from dark noise rather than the hiss of white noise: a stream is low
   bubbles over the rush of water; a gentle wind, a soft band of air that
   rises with each gust; waves, a slow swell with foam at its crest. Each
   starts with a short fade, and stays below the recitation's level. */

#define AMBIENCE_BUBBLES 24

struct ambience_bubble
{
    float phase, freq, glide, amp, decay, pan;
};

struct ambience
{
    int sound;          /* enum qr_scrub_sound */
    uint32_t rng;
    uint32_t frames;    /* made since the start */
    float lp[6];        /* filter states */
    float c[4];         /* filter coefficients (enum in ambience.c) */
    float band;         /* the wind's band-pass coefficient */
    float brown, brown_r; /* dark noise, left and right */
    float swell_phase, swell_rate; /* the waves' envelope: where in the swell, how fast */
    struct ambience_bubble bubbles[AMBIENCE_BUBBLES];
};

/* Starts sound (enum qr_scrub_sound); seed varies it. */
void ambience_start(struct ambience* a, int sound, uint32_t seed);

/* frames interleaved stereo frames into lr, times gain, within -1 to 1;
   zeros for silence. */
void ambience_fill(struct ambience* a, float* lr, size_t frames, float gain);

#endif
