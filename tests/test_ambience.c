/* The scrub sounds (daemon/ambience.c): silence is silent; the others are
   finite, within full scale, as loud as each other, a little below a
   recitation, stereo, start with a fade, follow the gain, and come out
   the same from the same seed.

   usage: test_ambience */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ambience.h"
#include "check.h"
#include "output.h"
#include "protocol.h"

#define SECONDS 4

/* frames of sound, grain by grain as the player asks, into buf. */
static void make(int sound, uint32_t seed, float gain, float* buf, size_t frames)
{
    struct ambience a;
    ambience_start(&a, sound, seed);
    for(size_t at = 0; at < frames; at += OUTPUT_GRAIN)
        ambience_fill(&a, buf + 2 * at, frames - at < OUTPUT_GRAIN ? frames - at : OUTPUT_GRAIN, gain);
}

static double rms(const float* lr, size_t frames)
{
    double sum = 0;
    for(size_t i = 0; i < 2 * frames; i++)
        sum += (double)lr[i] * lr[i];
    return frames ? sqrt(sum / (double)(2 * frames)) : 0;
}

static void each_sound(void)
{
    size_t frames = (size_t)OUTPUT_RATE * SECONDS;
    float* buf = malloc(sizeof(float) * 2 * frames);
    CHECK(buf != NULL);
    if(!buf)
        return;
    for(int s = 0; s < QR_SCRUB_COUNT; s++)
    {
        make(s, 7, 0.6f, buf, frames);
        int finite = 1, within = 1, apart = 0;
        for(size_t i = 0; i < 2 * frames; i++)
        {
            finite &= isfinite(buf[i]) != 0;
            within &= buf[i] >= -1.0f && buf[i] <= 1.0f;
        }
        for(size_t i = 0; i < frames; i++)
            apart |= buf[2 * i] != buf[2 * i + 1];
        CHECK(finite);
        CHECK(within);
        double loud = rms(buf + 2 * (size_t)OUTPUT_RATE, frames - (size_t)OUTPUT_RATE);
        if(s == QR_SCRUB_SILENCE)
        {
            CHECK(loud == 0);
            continue;
        }
        /* About 0.057 each (measured); a recitation is two to three times
           louder at the same gain. */
        CHECK(loud > 0.04 && loud < 0.08);
        CHECK(apart);
        /* The fade: the first 20 ms are much softer than what follows. */
        CHECK(rms(buf, (size_t)OUTPUT_RATE / 50) < loud / 3);
    }
    free(buf);
}

static void seed_and_gain(void)
{
    size_t frames = (size_t)OUTPUT_RATE;
    float* a = malloc(sizeof(float) * 2 * frames);
    float* b = malloc(sizeof(float) * 2 * frames);
    CHECK(a && b);
    if(a && b)
    {
        make(QR_SCRUB_STREAM, 3, 0.6f, a, frames);
        make(QR_SCRUB_STREAM, 3, 0.6f, b, frames);
        CHECK(memcmp(a, b, sizeof(float) * 2 * frames) == 0);
        make(QR_SCRUB_STREAM, 4, 0.6f, b, frames);
        CHECK(memcmp(a, b, sizeof(float) * 2 * frames) != 0);
        make(QR_SCRUB_WAVES, 3, 0.3f, b, frames);
        make(QR_SCRUB_WAVES, 3, 0.6f, a, frames);
        double half = rms(b, frames), full = rms(a, frames);
        CHECK(full > 0 && fabs(half / full - 0.5) < 0.01);
        make(QR_SCRUB_WIND, 3, 0, a, frames);
        CHECK(rms(a, frames) == 0);
    }
    free(a);
    free(b);
}

int main(void)
{
    each_sound();
    seed_and_gain();
    return check_report("test_ambience");
}
