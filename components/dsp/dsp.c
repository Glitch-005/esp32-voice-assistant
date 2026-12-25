// SPDX-License-Identifier: MIT
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif
#include "dsp.h"

// ---------------------------------------------------------------- resampler

void dsp_resampler_reset(dsp_resampler_t *r)
{
    memset(r, 0, sizeof(*r));
}

size_t dsp_resample_24_16(dsp_resampler_t *r, const int16_t *in, size_t n, int16_t *out)
{
    size_t o = 0;
    float pos = r->pos;
    // Raw sample i, reaching back into the previous block's history for i < 0.
    #define RAW(i) ((i) >= 0 ? in[(i)] : r->hist[2 + (i)])
    // 3-tap low-pass (1,2,1)/4 so the 8-12 kHz band doesn't alias into speech.
    #define LP(i)  ((RAW((i) - 1) + 2 * RAW(i) + ((i) + 1 < (long)n ? RAW((i) + 1) : RAW(i))) / 4)
    while (pos + 1 < (float)n) {
        long i = (long)floorf(pos);                  // pos can start slightly negative
        float frac = pos - (float)i;
        float a = (float)LP(i), b = (float)LP(i + 1);
        out[o++] = (int16_t)(a + (b - a) * frac);
        pos += 1.5f;
    }
    #undef LP
    #undef RAW
    r->pos = pos - (float)n;
    if (n >= 2) {
        r->hist[0] = in[n - 2];
        r->hist[1] = in[n - 1];
    } else if (n == 1) {
        r->hist[0] = r->hist[1];
        r->hist[1] = in[0];
    }
    return o;
}

// ---------------------------------------------------------------- µ-law

uint8_t dsp_ulaw_encode(int16_t pcm)
{
    const int BIAS = 0x84, CLIP = 32635;
    int sign = (pcm >> 8) & 0x80, v = pcm;
    if (sign) v = -v;
    if (v > CLIP) v = CLIP;
    v += BIAS;
    int exp = 7;
    for (int mask = 0x4000; (v & mask) == 0 && exp > 0; mask >>= 1) exp--;
    int mant = (v >> (exp + 3)) & 0x0F;
    return (uint8_t)~(sign | (exp << 4) | mant);
}

int16_t dsp_ulaw_decode(uint8_t u)
{
    u = ~u;
    int sign = u & 0x80, exp = (u >> 4) & 0x07, mant = u & 0x0F;
    int v = ((mant << 3) + 0x84) << exp;
    v -= 0x84;
    return (int16_t)(sign ? -v : v);
}

// ---------------------------------------------------------------- any rate -> 16 kHz

#define DSP_PI 3.14159265358979323846
#define DSP_ANY_PHASES 64

// Coefficients are shared by the single media player task. Precomputing the
// polyphase filter avoids dozens of sin/cos calls for every output sample.
// Keep the 4 KiB polyphase table in PSRAM; internal DRAM is reserved for live voice.
EXT_RAM_BSS_ATTR static float s_any_coeff[DSP_ANY_PHASES][DSP_ANY_TAPS];
static int s_any_coeff_rate;

static float sinc_tap(double x, double fc)
{
    // Windowed (Blackman) sinc low-pass; x in input samples, fc = cutoff / input rate.
    if (fabs(x) >= DSP_ANY_TAPS / 2) return 0;
    double w = 0.42 + 0.5 * cos(DSP_PI * x / (DSP_ANY_TAPS / 2)) + 0.08 * cos(2 * DSP_PI * x / (DSP_ANY_TAPS / 2));
    double s = x == 0 ? 2 * fc : sin(2 * DSP_PI * fc * x) / (DSP_PI * x);
    return (float)(s * w);
}

void dsp_any_reset(dsp_any_resampler_t *r, int in_rate)
{
    memset(r, 0, sizeof(*r));
    r->in_rate = in_rate > 0 ? in_rate : 16000;

    // The media player has one active stream/resampler. Build a 64-phase
    // approximation once per source rate, not once per audio sample.
    if (s_any_coeff_rate != r->in_rate) {
        const double fc = 7200.0 / r->in_rate;
        for (int phase = 0; phase < DSP_ANY_PHASES; ++phase) {
            double frac = (double)phase / DSP_ANY_PHASES;
            for (int tap = 0; tap < DSP_ANY_TAPS; ++tap) {
                int t = tap - (DSP_ANY_TAPS / 2) + 1;
                s_any_coeff[phase][tap] = sinc_tap(t - frac, fc);
            }
        }
        s_any_coeff_rate = r->in_rate;
    }
}

size_t dsp_any_to_16k(dsp_any_resampler_t *r, const int16_t *in, size_t n, int16_t *out)
{
    const double step = r->in_rate / 16000.0;
    const int half = DSP_ANY_TAPS / 2;
    // Work on [history | input] without copying: sample k of the joined signal.
    #define AT(k) ((k) < r->have ? r->hist[DSP_ANY_TAPS - r->have + (k)] : in[(k) - r->have])
    long total = r->have + (long)n;
    size_t o = 0;
    // r->pos is relative to the start of the joined signal.
    while (r->pos + half < total) {
        long c = (long)floor(r->pos);
        double frac = r->pos - c;
        int phase = (int)(frac * DSP_ANY_PHASES);
        if (phase >= DSP_ANY_PHASES) phase = DSP_ANY_PHASES - 1;
        double acc = 0, norm = 0;
        for (int tap = 0; tap < DSP_ANY_TAPS; ++tap) {
            int t = tap - half + 1;
            long k = c + t;
            if (k < 0) continue;
            float w = s_any_coeff[phase][tap];
            acc += w * AT(k);
            norm += w;
        }
        double v = norm > 0 ? acc / norm : 0;        // unity gain at DC
        out[o++] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        r->pos += step;
    }
    // Keep the last DSP_ANY_TAPS samples for the next block; shift pos accordingly.
    int16_t keep[DSP_ANY_TAPS];
    int nk = total < DSP_ANY_TAPS ? (int)total : DSP_ANY_TAPS;
    for (int k = 0; k < nk; k++) keep[k] = AT(total - nk + k);
    #undef AT
    memcpy(r->hist + DSP_ANY_TAPS - nk, keep, nk * sizeof(int16_t));
    r->pos -= (double)(total - nk);
    r->have = nk;
    return o;
}

// ---------------------------------------------------------------- voice features (light ring)

void dsp_voice_features(const int16_t *pcm, size_t n, float *loudness, float *pitch)
{
    *loudness = 0;
    *pitch = 0;
    if (!n) return;
    double sum = 0;
    size_t crossings = 0;
    for (size_t i = 0; i < n; i++) {
        sum += (double)pcm[i] * pcm[i];
        if (i && ((pcm[i] >= 0) != (pcm[i - 1] >= 0))) crossings++;
    }
    double rms = sqrt(sum / n) / 32768.0;
    float db = rms > 1e-6 ? 20.0f * log10f((float)rms) : -120.0f;
    float l = (db + 45.0f) / 33.0f;                       // -45 dB -> 0, -12 dB -> 1
    *loudness = l < 0 ? 0 : l > 1 ? 1 : l;
    float zcr = (float)crossings / n;                     // 16 kHz: voiced speech ~0.01..0.12
    float p = (zcr - 0.015f) / 0.10f;
    *pitch = *loudness > 0 ? (p < 0 ? 0 : p > 1 ? 1 : p) : 0;
}

// ---------------------------------------------------------------- IMA ADPCM

static const int16_t ADPCM_STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
    73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
    449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
static const int8_t ADPCM_INDEX[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

void dsp_adpcm_reset(dsp_adpcm_t *s) { s->predictor = 0; s->index = 0; }

/** Apply one 4-bit code to the state; returns the new sample. Shared by both directions. */
static int16_t adpcm_step(dsp_adpcm_t *s, uint8_t code)
{
    int step = ADPCM_STEP[s->index];
    int32_t delta = step >> 3;
    if (code & 4) delta += step;
    if (code & 2) delta += step >> 1;
    if (code & 1) delta += step >> 2;
    s->predictor += (code & 8) ? -delta : delta;
    if (s->predictor > 32767) s->predictor = 32767;
    if (s->predictor < -32768) s->predictor = -32768;
    s->index += ADPCM_INDEX[code & 7];
    if (s->index < 0) s->index = 0;
    if (s->index > 88) s->index = 88;
    return (int16_t)s->predictor;
}

static uint8_t adpcm_code(dsp_adpcm_t *s, int16_t sample)
{
    int32_t diff = sample - s->predictor;
    uint8_t code = 0;
    if (diff < 0) { code = 8; diff = -diff; }
    int step = ADPCM_STEP[s->index];
    if (diff >= step) { code |= 4; diff -= step; }
    if (diff >= step >> 1) { code |= 2; diff -= step >> 1; }
    if (diff >= step >> 2) { code |= 1; }
    adpcm_step(s, code);
    return code;
}

size_t dsp_adpcm_encode(dsp_adpcm_t *s, const int16_t *pcm, size_t n, uint8_t *out)
{
    size_t bytes = 0;
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint8_t lo = adpcm_code(s, pcm[i]);
        uint8_t hi = adpcm_code(s, pcm[i + 1]);
        out[bytes++] = (uint8_t)(lo | (hi << 4));
    }
    return bytes;
}

size_t dsp_adpcm_decode(dsp_adpcm_t *s, const uint8_t *in, size_t bytes, int16_t *out)
{
    for (size_t i = 0; i < bytes; i++) {
        out[2 * i] = adpcm_step(s, in[i] & 0x0F);
        out[2 * i + 1] = adpcm_step(s, in[i] >> 4);
    }
    return 2 * bytes;
}

// ---------------------------------------------------------------- speaker processing

typedef struct { float b0, b1, b2, a1, a2, x1, x2, y1, y2; } biquad_t;

static float biquad(biquad_t *f, float x)
{
    float y = f->b0 * x + f->b1 * f->x1 + f->b2 * f->x2 - f->a1 * f->y1 - f->a2 * f->y2;
    f->x2 = f->x1; f->x1 = x;
    f->y2 = f->y1; f->y1 = y;
    return y;
}

static void filters(biquad_t *hp, biquad_t *pk)
{
    const float fs = DSP_RATE, pi = 3.14159265f;
    // 2nd-order Butterworth high-pass at 150 Hz (RBJ, Q = 0.7071)
    float w0 = 2 * pi * 150 / fs, al = sinf(w0) / (2 * 0.7071f), c = cosf(w0), a0 = 1 + al;
    *hp = (biquad_t){ .b0 = (1 + c) / 2 / a0, .b1 = -(1 + c) / a0, .b2 = (1 + c) / 2 / a0,
                      .a1 = -2 * c / a0, .a2 = (1 - al) / a0 };
    // +3 dB peaking EQ at 3 kHz, Q = 1
    float A = powf(10, 3.0f / 40), w1 = 2 * pi * 3000 / fs, al1 = sinf(w1) / 2, c1 = cosf(w1), d0 = 1 + al1 / A;
    *pk = (biquad_t){ .b0 = (1 + al1 * A) / d0, .b1 = -2 * c1 / d0, .b2 = (1 - al1 * A) / d0,
                      .a1 = -2 * c1 / d0, .a2 = (1 - al1 / A) / d0 };
}

void dsp_speakerize(int16_t *pcm, size_t n)
{
    // Pass 1: filtered loudness of the speech (ignoring pauses).
    biquad_t hp, pk;
    filters(&hp, &pk);
    double sum = 0;
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        float f = biquad(&pk, biquad(&hp, pcm[i] / 32768.0f));
        if (fabsf(f) > 0.02f) { sum += (double)f * f; cnt++; }
    }
    float rms = cnt ? sqrtf((float)(sum / cnt)) : 1e-3f;
    float gain = powf(10, -13.0f / 20) / fmaxf(rms, 1e-6f);
    // Pass 2: filter again (same result), apply gain and the soft limiter.
    filters(&hp, &pk);
    const float knee = 0.6f;
    for (size_t i = 0; i < n; i++) {
        float v = biquad(&pk, biquad(&hp, pcm[i] / 32768.0f)) * gain, m = fabsf(v);
        if (m > knee) v = copysignf(knee + 0.35f * tanhf((m - knee) / 0.35f), v);
        pcm[i] = (int16_t)(v * 32767);
    }
}

size_t dsp_tidy(int16_t *pcm, size_t n)
{
    const int thresh = 600;
    size_t start = 0, end = n;
    while (start < n && abs(pcm[start]) < thresh) start++;
    while (end > start && abs(pcm[end - 1]) < thresh) end--;
    if (end <= start) return 0;
    start = start > DSP_RATE / 50 ? start - DSP_RATE / 50 : 0;     // keep 20 ms lead-in
    end = end + DSP_RATE / 20 < n ? end + DSP_RATE / 20 : n;       // and 50 ms tail
    n = end - start;
    memmove(pcm, pcm + start, n * sizeof(int16_t));

    dsp_speakerize(pcm, n);
    size_t fade = DSP_RATE / 100;
    for (size_t i = 0; i < fade && i < n; i++) {
        pcm[i] = (int16_t)(pcm[i] * (float)i / fade);
        pcm[n - 1 - i] = (int16_t)(pcm[n - 1 - i] * (float)i / fade);
    }
    return n;
}

bool dsp_take_plausible(const char *text, float seconds)
{
    float expect = 0.35f + strlen(text) * 0.065f;
    return seconds > 0.25f && seconds < fmaxf(expect * 2.5f, expect + 2.5f);
}
