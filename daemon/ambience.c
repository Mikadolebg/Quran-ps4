#include "ambience.h"

#include <math.h>
#include <string.h>

#include "output.h"
#include "protocol.h"

#define TWO_PI   6.28318530718f
#define FADE_S   0.12f /* the fade at the start */

static uint32_t next(struct ambience* a)
{
    uint32_t x = a->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return a->rng = x;
}

/* 0 to 1. */
static float frand(struct ambience* a)
{
    return (float)(next(a) >> 8) * (1.0f / 16777216.0f);
}

/* -1 to 1. */
static float noise(struct ambience* a)
{
    return frand(a) * 2.0f - 1.0f;
}

/* The cut-offs of the filters, as indices of struct ambience's c. */
enum
{
    CUT_6,   /* the stream's ripple */
    CUT_500, /* the waves' body */
    CUT_700, /* the stream's body */
    CUT_1500 /* below the waves' foam */
};

/* The coefficient of a one-pole low-pass at hz. */
static float pole(float hz)
{
    return 1.0f - expf(-TWO_PI * hz / (float)OUTPUT_RATE);
}

static float low(float* state, float x, float c)
{
    *state += c * (x - *state);
    return *state;
}

/* Dark noise: white noise summed and let leak, for the low rush of water
   or air without the hiss of white noise. */
static float dark(struct ambience* a, float* state, float leak, float step)
{
    *state = *state * leak + noise(a) * step;
    return *state;
}

/* A bubble in a free slot, if any: a tone at hz that glides up by
   glide_per_s (a factor a second) and dies away in about tau seconds. */
static void spawn(struct ambience* a, float hz, float glide_per_s, float amp, float tau)
{
    for(int i = 0; i < AMBIENCE_BUBBLES; i++)
    {
        struct ambience_bubble* b = &a->bubbles[i];
        if(b->amp > 1e-4f)
            continue;
        b->phase = 0;
        b->freq = hz;
        b->glide = powf(glide_per_s, 1.0f / (float)OUTPUT_RATE);
        b->amp = amp;
        b->decay = expf(-1.0f / ((float)OUTPUT_RATE * tau));
        b->pan = 0.2f + 0.6f * frand(a);
        return;
    }
}

/* The bubbles' sound for one frame, added to l and r. */
static void bubbles(struct ambience* a, float* l, float* r)
{
    for(int i = 0; i < AMBIENCE_BUBBLES; i++)
    {
        struct ambience_bubble* b = &a->bubbles[i];
        if(b->amp <= 1e-4f)
            continue;
        float s = sinf(b->phase) * b->amp;
        *l += s * (1.0f - b->pan);
        *r += s * b->pan;
        b->phase += TWO_PI * b->freq / (float)OUTPUT_RATE;
        if(b->phase > TWO_PI)
            b->phase -= TWO_PI;
        b->freq *= b->glide;
        b->amp *= b->decay;
    }
}

/* Smooth from 0 to 1 as x goes from 0 to 1. */
static float smooth(float x)
{
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    return x * x * (3.0f - 2.0f * x);
}

/* The swell of the waves and the gusts of the wind: 0.25 to 1, rising
   over rise of each period, falling over the rest; a new period of
   min_s to min_s + spread_s seconds each time. */
static float swell(struct ambience* a, float rise, float min_s, float spread_s)
{
    a->swell_phase += a->swell_rate;
    if(a->swell_phase >= 1.0f)
    {
        a->swell_phase -= 1.0f;
        a->swell_rate = 1.0f / ((min_s + spread_s * frand(a)) * (float)OUTPUT_RATE);
    }
    float ph = a->swell_phase;
    return 0.25f + 0.75f * (ph < rise ? smooth(ph / rise) : smooth((1.0f - ph) / (1.0f - rise)));
}

/* A stream: the low rush of water rippling, and bubbles gurgling over
   stones, low and soft. */
static void stream_frame(struct ambience* a, float* l, float* r)
{
    float bl = low(&a->lp[0], dark(a, &a->brown, 0.996f, 0.05f), a->c[CUT_700]);
    float br = low(&a->lp[1], dark(a, &a->brown_r, 0.996f, 0.05f), a->c[CUT_700]);
    float ripple = low(&a->lp[2], noise(a), a->c[CUT_6]) * 30.0f;
    float flow = 0.75f + 0.25f * (ripple > 1.0f ? 1.0f : ripple < -1.0f ? -1.0f : ripple);
    *l = bl * flow * 0.25f;
    *r = br * flow * 0.25f;
    if(frand(a) < 70.0f / (float)OUTPUT_RATE)
    {
        float hz = 260.0f * powf(2.0f, frand(a) * 2.0f);
        float amp = 0.04f + 0.10f * frand(a) * frand(a);
        spawn(a, hz, 2.0f + 6.0f * frand(a), amp, 0.012f + 0.028f * frand(a));
    }
    bubbles(a, l, r);
}

/* A gentle wind: dark noise through a soft band that rises with each
   gust and falls back. */
static void wind_frame(struct ambience* a, float* l, float* r)
{
    float env = swell(a, 0.4f, 4.0f, 3.0f);
    /* The band's centre, 220 to 620 Hz with the gust, set now and then. */
    if((a->frames & 255) == 0)
        a->band = 2.0f * sinf(3.14159265f * (220.0f + 400.0f * env) / (float)OUTPUT_RATE);
    float in[2] = {dark(a, &a->brown, 0.997f, 0.04f), dark(a, &a->brown_r, 0.997f, 0.04f)};
    float out[2];
    for(int ch = 0; ch < 2; ch++)
    {
        /* A state-variable band-pass: lp[2 ch] its low output, lp[2 ch + 1] its band. */
        float* lowp = &a->lp[2 * ch];
        float* band = &a->lp[2 * ch + 1];
        *lowp += a->band * *band;
        float high = in[ch] - *lowp - 1.2f * *band;
        *band += a->band * high;
        out[ch] = low(&a->lp[4 + ch], *band, a->c[CUT_700]);
    }
    *l = out[0] * env;
    *r = out[1] * env;
}

/* Waves: low noise that swells and draws back, with foam at the crest. */
static void waves_frame(struct ambience* a, float* l, float* r)
{
    float env = swell(a, 0.35f, 7.0f, 3.0f);
    float body = low(&a->lp[0], dark(a, &a->brown, 0.997f, 0.06f), a->c[CUT_500]);
    float fl = noise(a), fr = noise(a);
    fl -= low(&a->lp[1], fl, a->c[CUT_1500]);
    fr -= low(&a->lp[2], fr, a->c[CUT_1500]);
    float foam = env * env * env * 0.07f;
    *l = body * env * 0.9f + fl * foam;
    *r = body * env * 0.9f + fr * foam;
}

void ambience_start(struct ambience* a, int sound, uint32_t seed)
{
    memset(a, 0, sizeof(*a));
    a->sound = sound;
    a->rng = seed ? seed : 0x9e3779b9u;
    a->swell_phase = 0.15f;
    a->swell_rate = 1.0f / (8.0f * (float)OUTPUT_RATE);
    static const float kCuts[] = {[CUT_6] = 6, [CUT_500] = 500, [CUT_700] = 700, [CUT_1500] = 1500};
    for(size_t i = 0; i < sizeof(kCuts) / sizeof(kCuts[0]); i++)
        a->c[i] = pole(kCuts[i]);
}

/* By enum qr_scrub_sound: brings each to the same loudness, about a third
   of a recitation's at the same volume (measured: 0.06 RMS at gain 0.6). */
static const float kLevel[QR_SCRUB_COUNT] = {0, 1.48f, 2.9f, 0.33f};

void ambience_fill(struct ambience* a, float* lr, size_t frames, float gain)
{
    const float fade = FADE_S * (float)OUTPUT_RATE;
    for(size_t i = 0; i < frames; i++)
    {
        float l = 0, r = 0;
        switch(a->sound)
        {
        case QR_SCRUB_STREAM:
            stream_frame(a, &l, &r);
            break;
        case QR_SCRUB_WIND:
            wind_frame(a, &l, &r);
            break;
        case QR_SCRUB_WAVES:
            waves_frame(a, &l, &r);
            break;
        default:
            break;
        }
        float g = gain * kLevel[a->sound];
        if((float)a->frames < fade)
            g *= (float)a->frames / fade;
        a->frames++;
        l *= g;
        r *= g;
        lr[2 * i] = l > 1.0f ? 1.0f : l < -1.0f ? -1.0f : l;
        lr[2 * i + 1] = r > 1.0f ? 1.0f : r < -1.0f ? -1.0f : r;
    }
}
