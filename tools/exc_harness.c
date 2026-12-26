/* exc_harness.c - numeric verification for the huruexciter DSP core.
 *
 * Measures what the model claims: high-pass band limiting, AX 100% wet /
 * ignored AX MIX, MIX1 parallel HF boost, MIX2 mid dip + treble boost,
 * BP subtle coloration, even+odd harmonic generation above threshold and
 * clean below it, noise/hum levels and spectra, gain accuracy, oversampler
 * latency/aliasing, bounded extreme settings, and the Big Bottom sidechain
 * (bb = 0 identity, low boost/selectivity, level dependence, bounded peaks,
 * sustain tail, per-channel isolation, rate scaling, preset keys), and
 * the mid/side stereo mode (linear commutation, the M/S decomposition
 * recombining to the LR result, a nonlinear discriminator, exact
 * mono/pure-side symmetry, hiss/hum kept in the L/R domain, mono-channel
 * passthrough, and the stereo preset key), and the two-band mode (LR4
 * split at 2500 Hz on a 1 kHz + 4 kHz two-tone probe: per-band harmonic
 * separation in dB, linear hi_mix scaling, per-band gating, AX ignoring
 * both mixes, extreme-setting bounds, chunk invariance, preset keys), the
 * per-band tuning overrides (lo/hi drive and threshold: drive/threshold
 * separation on the same probe, inherit == a number equal to the shared
 * value, bands=1 ignoring the overrides, clamps and the sentinel, preset
 * round-trip, extreme coexistence), the three-band split (two-crossover
 * LR4 tree on a 1 kHz + 4.2 kHz + 9 kHz three-tone probe: per-band amount
 * isolation, mid drive/threshold separation, inherit == shared numbers,
 * AX summing all bands, MIX2's 0.45*AP form reconstructed sample-by-
 * sample, the nested-sum dip between crossovers, clamps incl. the split2
 * ordering rule, preset round-trip, extreme/chunk coexistence), and
 * the linear-phase FIR high-pass (magnitude vs the Butterworth target over
 * 20 Hz..18 kHz by engine tone probes and the coefficient DTFT, zero group
 * delay vs the minimum-phase biquad, the +HX_FIR_D dry-delay/latency growth,
 * dry/wet alignment, bands/stereo/chunk/extreme coexistence, preset keys).
 */
#include "huruexciter_dsp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FS 48000
static int failures = 0, checks = 0;

#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } \
    else { printf("ok  "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double rms_db(const float *buf, int frames)
{
    double e = 0.0;
    for (int i = 0; i < frames; ++i) {
        double l = buf[2 * i], r = buf[2 * i + 1];
        e += 0.5 * (l * l + r * r);
    }
    e /= (double)frames;
    return 10.0 * log10(e + 1e-30);
}

static void fill_sine(float *buf, int frames, double freq, double amp, double phase0)
{
    for (int i = 0; i < frames; ++i) {
        double v = amp * sin(2.0 * M_PI * freq * i / FS + phase0);
        buf[2 * i] = (float)v;
        buf[2 * i + 1] = (float)v;
    }
}

static void fill_silence(float *buf, int frames)
{
    memset(buf, 0, sizeof(float) * 2 * (size_t)frames);
}

/* Amplitude of an exact-frequency component via quadrature over n samples
 * (requires n*freq/FS to be an integer). */
static double tone_amp(const float *buf, int n, double freq)
{
    double sc = 0.0, ss = 0.0;
    for (int i = 0; i < n; ++i) {
        double ph = 2.0 * M_PI * freq * i / FS;
        double l = buf[2 * i];
        sc += l * cos(ph);
        ss += l * sin(ph);
    }
    return 2.0 * hypot(sc, ss) / (double)n;
}

static double measure_gain_db(const HxPreset *p, double freq, double amp,
                              double settle_s, double measure_s)
{
    HxState st;
    hx_init(&st, FS, 2);
    hx_apply(&st, p);
    int settle = (int)(settle_s * FS), n = (int)(measure_s * FS);
    int total = settle + n;
    float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
    fill_sine(buf, total, freq, amp, 0.0);
    for (int pos = 0; pos < total; pos += 512) {
        int m = total - pos; if (m > 512) m = 512;
        hx_process(&st, buf + 2 * pos, m);
    }
    double a = tone_amp(buf + 2 * settle, n, freq);
    free(buf);
    return 20.0 * log10(a / (amp + 1e-30));
}

static double measure_thd(const HxPreset *p, double freq, double amp,
                          double settle_s, double measure_s,
                          double *h2, double *h3)
{
    HxState st;
    hx_init(&st, FS, 2);
    hx_apply(&st, p);
    int settle = (int)(settle_s * FS), n = (int)(measure_s * FS);
    int total = settle + n;
    float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
    fill_sine(buf, total, freq, amp, 0.0);
    for (int pos = 0; pos < total; pos += 512) {
        int m = total - pos; if (m > 512) m = 512;
        hx_process(&st, buf + 2 * pos, m);
    }
    const float *seg = buf + 2 * settle;
    double a1 = tone_amp(seg, n, freq);
    double sq = 0.0;
    double hh[8] = {0};
    for (int m = 2; m <= 6; ++m) {
        double f = freq * m;
        if (f >= FS * 0.5) break;
        hh[m] = tone_amp(seg, n, f);
        sq += hh[m] * hh[m];
    }
    if (h2) *h2 = hh[2];
    if (h3) *h3 = hh[3];
    double thd = sqrt(sq) / (a1 + 1e-30) * 100.0;
    free(buf);
    return thd;
}

static double measure_hum_amp(const HxPreset *p, double freq, double other_freq)
{
    HxState st;
    hx_init(&st, FS, 2);
    hx_apply(&st, p);
    int settle = FS, n = FS; /* 1 s, both exact integers */
    int total = settle + n;
    float *buf = (float *)calloc((size_t)total * 2, sizeof(float));
    for (int pos = 0; pos < total; pos += 512) {
        int m = total - pos; if (m > 512) m = 512;
        hx_process(&st, buf + 2 * pos, m);
    }
    const float *seg = buf + 2 * settle;
    double a = tone_amp(seg, n, freq);
    double b = tone_amp(seg, n, other_freq);
    free(buf);
    (void)b;
    return a;
}

/* RMS level (dBFS) of the settled tail of a sine at an arbitrary rate. */
static double measure_rms_db_fs(const HxPreset *p, double freq, double amp, int fs)
{
    HxState st;
    hx_init(&st, fs, 2);
    hx_apply(&st, p);
    int settle = fs / 2, n = (int)(0.4 * fs), total = settle + n;
    float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
    for (int i = 0; i < total; ++i) {
        double v = amp * sin(2.0 * M_PI * freq * i / fs);
        buf[2 * i] = buf[2 * i + 1] = (float)v;
    }
    for (int pos = 0; pos < total; pos += 512) {
        int m = total - pos; if (m > 512) m = 512;
        hx_process(&st, buf + 2 * pos, m);
    }
    double db = rms_db(buf + 2 * settle, n);
    free(buf);
    return db;
}

/* Render a 1 kHz (ampA) + 4 kHz (ampB) two-tone, identical in both
 * channels, optionally in `chunk`-frame hx_process calls (chunk <= 0
 * means one call). Returns a malloc'd interleaved stereo buffer. */
static float *render_two(const HxPreset *p, double ampA, double ampB,
                         int total, int chunk)
{
    HxState st;
    hx_init(&st, FS, 2);
    hx_apply(&st, p);
    float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
    for (int i = 0; i < total; ++i) {
        double v = ampA * sin(2.0 * M_PI * 1000.0 * i / FS)
                 + ampB * sin(2.0 * M_PI * 4000.0 * i / FS);
        buf[2 * i] = buf[2 * i + 1] = (float)v;
    }
    if (chunk <= 0) chunk = total;
    for (int pos = 0; pos < total; pos += chunk) {
        int m = total - pos; if (m > chunk) m = chunk;
        hx_process(&st, buf + 2 * pos, m);
    }
    return buf;
}

/* Two-tone harmonic amplitude in the settled second half of the
 * 1 s / 48000-frame renders below (all probe frequencies complete an
 * integer number of cycles in the 24000-frame window). */
static double two_amp(const float *buf, double freq)
{
    return tone_amp(buf + 2 * 24000, 24000, freq);
}

/* Render the three-band probe: A 1000 Hz (low), B 4200 Hz (mid) and
 * C 9000 Hz (high; its 2nd harmonic at 18 kHz is in band), identical in
 * both channels, optionally in `chunk`-frame calls (chunk <= 0 = one
 * call). Returns a malloc'd interleaved stereo buffer. Settled-second-half
 * amplitudes come from two_amp() above: 3 kHz (A3), 8.4/12.6 kHz
 * (B harmonics) and 18 kHz (C2) all complete integer cycles in the window. */
static float *render_three(const HxPreset *p, double ampA, double ampB,
                           double ampC, int total, int chunk)
{
    HxState st;
    hx_init(&st, FS, 2);
    hx_apply(&st, p);
    float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
    for (int i = 0; i < total; ++i) {
        double v = ampA * sin(2.0 * M_PI * 1000.0 * i / FS)
                 + ampB * sin(2.0 * M_PI * 4200.0 * i / FS)
                 + ampC * sin(2.0 * M_PI * 9000.0 * i / FS);
        buf[2 * i] = buf[2 * i + 1] = (float)v;
    }
    if (chunk <= 0) chunk = total;
    for (int pos = 0; pos < total; pos += chunk) {
        int m = total - pos; if (m > chunk) m = chunk;
        hx_process(&st, buf + 2 * pos, m);
    }
    return buf;
}

static char g_print_buf[2048];
static size_t g_print_len;
static void collect_line(const char *line, void *ud)
{
    (void)ud;
    g_print_len += (size_t)snprintf(g_print_buf + g_print_len,
                                    sizeof(g_print_buf) - g_print_len, "%s\n", line);
}

/* ---- linear-phase FIR helpers ---- */

/* 2nd-order Butterworth high-pass magnitude (analog form, as designed). */
static double lp_target_mag(double f, double fc)
{
    double r = f / fc;
    return r * r / sqrt(1.0 + r * r * r * r);
}

/* The wet DC blocker (in the AX probe path after the FIR) at FS. */
static double dc_block_mag(double f)
{
    double R = 1.0 - 2.0 * M_PI * 20.0 / FS;
    double w = 2.0 * M_PI * f / FS;
    return 2.0 * fabs(sin(w / 2.0)) / sqrt(1.0 + R * R - 2.0 * R * cos(w));
}

static double dc_block_phase(double f)
{
    double R = 1.0 - 2.0 * M_PI * 20.0 / FS;
    double w = 2.0 * M_PI * f / FS;
    double nre = 1.0 - cos(w), nim = sin(w);
    double dre = 1.0 - R * cos(w), dim = R * sin(w);
    return atan2(nim, nre) - atan2(dim, dre);
}

static double wrap_pi(double a)
{
    while (a > M_PI) a -= 2.0 * M_PI;
    while (a <= -M_PI) a += 2.0 * M_PI;
    return a;
}

/* Magnitude of the designed FIR (state coefficients) at f. */
static double fir_mag(const HxState *st, double f)
{
    double w = 2.0 * M_PI * f / FS;
    double re = 0.0, im = 0.0;
    for (int m = -HX_FIR_D; m <= HX_FIR_D; ++m) {
        double c = st->fir_coef[HX_FIR_D + m];
        re += c * cos(w * m);
        im -= c * sin(w * m);
    }
    return hypot(re, im);
}

/* Group delay of the designed FIR relative to its centre (HX_FIR_D):
 * -d(arg Hc)/dw for the centred response Hc(w) = sum c[m] e^{-jwm}. */
static double fir_group_delay_centered(const HxState *st, double f)
{
    double w = 2.0 * M_PI * f / FS;
    double re = 0.0, im = 0.0, dre = 0.0, dim = 0.0;
    for (int m = -HX_FIR_D; m <= HX_FIR_D; ++m) {
        double c = st->fir_coef[HX_FIR_D + m];
        double co = cos(w * m), si = sin(w * m);
        re += c * co;
        im -= c * si;
        dre += c * (-(double)m * si);
        dim += c * (-(double)m * co);
    }
    double phiprime = (dim * re - dre * im) / (re * re + im * im + 1e-30);
    return -phiprime;
}

/* Phase of a biquad (from its coefficients) at f. */
static double bq_phase_at(const HxBqC *c, double f)
{
    double w = 2.0 * M_PI * f / FS;
    double c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    double nre = c->b0 + c->b1 * c1 + c->b2 * c2;
    double nim = -(c->b1 * s1 + c->b2 * s2);
    double dre = 1.0 + c->a1 * c1 + c->a2 * c2;
    double dim = -(c->a1 * s1 + c->a2 * s2);
    return atan2(nim, nre) - atan2(dim, dre);
}

/* Total phase lag of a settled sine through the engine (AX probe), from a
 * quadrature measurement against the global input phase. */
static double lp_tone_phase(const HxPreset *p, double freq, double amp)
{
    HxState st;
    hx_init(&st, FS, 2);
    hx_apply(&st, p);
    int settle = 24000, n = 48000, total = settle + n;
    float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
    fill_sine(buf, total, freq, amp, 0.0);
    for (int pos = 0; pos < total; pos += 512) {
        int m = total - pos; if (m > 512) m = 512;
        hx_process(&st, buf + 2 * pos, m);
    }
    double sc = 0.0, ss = 0.0;
    for (int i = 0; i < n; ++i) {
        double ph = 2.0 * M_PI * freq * (double)(settle + i) / FS;
        sc += buf[2 * (settle + i)] * cos(ph);
        ss += buf[2 * (settle + i)] * sin(ph);
    }
    free(buf);
    return atan2(sc, ss); /* A sin(ph + Phi): sc ~ sin Phi, ss ~ cos Phi */
}

int main(void)
{
    HxPreset base;
    hx_preset_default(&base);
    base.output_db = 0.0f;
    base.meter = HX_METER_OUT;

    /* ---- AX: high-pass band limiting, 100% wet, AX MIX ignored ---- */
    {
        HxPreset p = base;
        p.mode = HX_MODE_AX;
        double g100 = measure_gain_db(&p, 100.0, 0.002, 0.5, 0.5);
        double g4k = measure_gain_db(&p, 4000.0, 0.002, 0.3, 0.5);
        double g12k = measure_gain_db(&p, 12000.0, 0.002, 0.3, 0.5);
        CHECK(g100 < -30.0, "AX rejects 100 Hz (%.2f dB)", g100);
        CHECK(fabs(g4k) < 1.0 && fabs(g12k) < 1.0,
              "AX passes 4 k (%.2f dB) and 12 k (%.2f dB) near unity", g4k, g12k);

        HxPreset p0 = p, p10 = p;
        p0.ax_mix = 0.0f; p10.ax_mix = 10.0f;
        HxState a, b;
        hx_init(&a, FS, 2); hx_apply(&a, &p0);
        hx_init(&b, FS, 2); hx_apply(&b, &p10);
        int total = 4800;
        float *ba = (float *)malloc(sizeof(float) * 2 * total);
        float *bb = (float *)malloc(sizeof(float) * 2 * total);
        fill_sine(ba, total, 3000.0, 0.25, 0.0);
        fill_sine(bb, total, 3000.0, 0.25, 0.0);
        hx_process(&a, ba, total);
        hx_process(&b, bb, total);
        int diff = 0;
        for (int i = 0; i < 2 * total; ++i) if (ba[i] != bb[i]) ++diff;
        CHECK(diff == 0, "AX ignores AX MIX (0 vs 10 identical: %d differing samples)", diff);
        free(ba); free(bb);
    }

    /* ---- MIX1: HF boost, low end untouched, mix 0 = dry gain ---- */
    {
        HxPreset p = base;
        p.mode = HX_MODE_MIX1;
        p.ax_mix = 10.0f;
        double g100 = measure_gain_db(&p, 100.0, 0.002, 0.5, 0.5);
        double g1k = measure_gain_db(&p, 1000.0, 0.05, 0.3, 0.5);
        double g4k = measure_gain_db(&p, 4000.0, 0.05, 0.3, 0.5);
        double g8k = measure_gain_db(&p, 8000.0, 0.05, 0.3, 0.5);
        CHECK(fabs(g100) < 1.0, "MIX1 leaves 100 Hz nearly untouched (%.2f dB)", g100);
        CHECK(g4k > 1.5 && g8k > 1.5 && g8k > g1k,
              "MIX1 boosts highs (1k %.2f dB, 4k %.2f dB, 8k %.2f dB)", g1k, g4k, g8k);
        p.ax_mix = 0.0f;
        double g0 = measure_gain_db(&p, 4000.0, 0.05, 0.3, 0.5);
        CHECK(fabs(g0) < 0.2, "MIX1 at AX MIX 0 is gain-identical to dry (%.3f dB)", g0);
    }

    /* ---- MIX2: phase-shifted blend -> mid dip + treble boost ---- */
    {
        HxPreset p = base;
        p.mode = HX_MODE_MIX2;
        p.ax_mix = 10.0f;
        double g500 = measure_gain_db(&p, 500.0, 0.002, 0.5, 0.5);
        double g1250 = measure_gain_db(&p, 1250.0, 0.002, 0.3, 0.5);
        double g2500 = measure_gain_db(&p, 2500.0, 0.002, 0.3, 0.5);
        double g4k = measure_gain_db(&p, 4000.0, 0.002, 0.3, 0.5);
        double g8k = measure_gain_db(&p, 8000.0, 0.002, 0.3, 0.5);
        CHECK(g1250 < -1.0, "MIX2 has a mid dip at phase_hz (1250 Hz %.2f dB)", g1250);
        CHECK(g2500 > g1250 + 2.0 && g8k > g1250 + 2.0,
              "MIX2 recovers / boosts above the dip (2.5k %.2f, 4k %.2f, 8k %.2f dB)",
              g2500, g4k, g8k);
        CHECK(fabs(g500) < 2.0, "MIX2 below the band is nearly dry (500 Hz %.2f dB)", g500);
        HxPreset low = p;
        low.ax_mix = 2.0f;
        double dip_lo = measure_gain_db(&low, 1250.0, 0.002, 0.3, 0.5);
        CHECK(dip_lo > g1250 + 1.0,
              "MIX2 dip deepens with AX MIX (mix 2: %.2f dB vs mix 10: %.2f dB)", dip_lo, g1250);
    }

    /* ---- BP: subtle coloration, not identity, no big boost ---- */
    {
        HxPreset p = base;
        p.mode = HX_MODE_BP;
        double g4k = measure_gain_db(&p, 4000.0, 0.25, 0.3, 0.5);
        double thd = measure_thd(&p, 4000.0, 0.25, 0.3, 0.5, NULL, NULL);
        CHECK(fabs(g4k) < 0.3, "BP level is nearly transparent (4 kHz %.3f dB)", g4k);
        CHECK(thd > 0.0005 && thd < 1.0,
              "BP is subtly colored, not a bit-exact bypass (THD %.4f %%)", thd);
    }

    /* ---- harmonic creator: above threshold even+odd, below threshold clean ---- */
    {
        HxPreset p = base;
        p.mode = HX_MODE_AX;
        double h2 = 0, h3 = 0;
        double thd_hi = measure_thd(&p, 4000.0, 0.30, 0.5, 0.5, &h2, &h3);
        double a1 = 0.30; /* input amplitude; use relative measures from THD helper */
        (void)a1;
        CHECK(thd_hi > 2.0 && thd_hi < 85.0,
              "loud 4 kHz tone gets harmonic excitement (THD %.2f %%)", thd_hi);
        CHECK(h2 > 0.002 && h3 > 0.002,
              "low-order even and odd harmonics both present (H2 %.4f, H3 %.4f)",
              h2, h3);

        double thd_lo = measure_thd(&p, 4000.0, 0.002, 0.5, 0.5, NULL, NULL);
        CHECK(thd_lo < 0.5, "quiet tone below threshold stays clean (THD %.4f %%)", thd_lo);
        CHECK(thd_hi > thd_lo * 10.0,
              "harmonic gate opens above threshold (%.2f %% vs %.4f %%)", thd_hi, thd_lo);

        HxPreset pm = base;
        pm.mode = HX_MODE_MIX1;
        pm.ax_mix = 8.0f;
        double h2m = 0, h3m = 0;
        double thd_mix = measure_thd(&pm, 4000.0, 0.30, 0.5, 0.5, &h2m, &h3m);
        CHECK(h2m > 0.001 && h3m > 0.001 && thd_mix > 0.5,
              "MIX1 adds harmonics to the mix (THD %.2f %%, H2 %.4f, H3 %.4f)",
              thd_mix, h2m, h3m);
    }

    /* ---- gains and oversampler latency / alias behaviour ---- */
    {
        HxPreset p = base;
        p.mode = HX_MODE_MIX1;
        p.ax_mix = 0.0f;
        p.output_db = -9.0f;
        double g = measure_gain_db(&p, 4000.0, 0.05, 0.3, 0.5);
        CHECK(fabs(g + 9.0) < 0.05, "output gain applies (-9 dB -> %.3f dB)", g);
        p.output_db = 0.0f;
        p.input_db = 6.0f;
        g = measure_gain_db(&p, 4000.0, 0.02, 0.3, 0.5);
        CHECK(fabs(g - 6.0) < 0.05, "input gain applies (+6 dB -> %.3f dB)", g);

        int os[3] = {1, 2, 4};
        for (int k = 0; k < 3; ++k) {
            HxPreset q = base;
            q.mode = HX_MODE_MIX1;
            q.ax_mix = 0.0f;
            q.oversample = os[k];
            HxState st;
            hx_init(&st, FS, 2); hx_apply(&st, &q);
            int total = 512;
            float *buf = (float *)calloc((size_t)total * 2, sizeof(float));
            buf[0] = buf[1] = 1.0f;
            hx_process(&st, buf, total);
            double e = 0, moment = 0;
            double pk = -1;
            for (int i = 0; i < total; ++i) {
                double v = buf[2 * i];
                e += v * v; moment += v * v * i;
                if (fabs(v) > pk) pk = fabs(v);
            }
            double centroid = e > 0 ? moment / e : -1;
            double want = hx_os_latency(os[k]);
            CHECK(fabs(centroid - want) < 0.6,
                  "os %d latency: energy centroid %.2f, expected %.2f", os[k], centroid, want);
            free(buf);
        }

        /* alias suppression: 9 kHz tone at drive 30, compare 1x vs 4x.
         * The 3rd harmonic (27 kHz) folds to 21 kHz at 48 kHz. */
        double alias[2];
        int oss[2] = {1, 4};
        for (int k = 0; k < 2; ++k) {
            HxPreset q = base;
            q.mode = HX_MODE_AX;
            q.drive_db = 30.0f;
            q.thresh_db = -60.0f;
            q.oversample = oss[k];
            HxState st;
            hx_init(&st, FS, 2); hx_apply(&st, &q);
            int settle = 12000, n = 24000, total = settle + n;
            float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
            fill_sine(buf, total, 9000.0, 0.25, 0.0);
            for (int pos = 0; pos < total; pos += 512) {
                int m = total - pos; if (m > 512) m = 512;
                hx_process(&st, buf + 2 * pos, m);
            }
            const float *seg = buf + 2 * settle;
            /* 9k * 24000/48000 = 4500 cycles integer; 21k = 10500 cycles */
            double fund = tone_amp(seg, n, 9000.0);
            double fold = tone_amp(seg, n, 21000.0);
            double fund3 = tone_amp(seg, n, 3000.0); /* 3*9k = 27k folds to 21k not 3k */
            (void)fund3;
            alias[k] = 20.0 * log10((fold + 1e-12) / (fund + 1e-12));
            free(buf);
        }
        CHECK(alias[1] < alias[0] - 20.0,
              "4x oversampling suppresses 9 kHz aliasing (1x %.1f dB, 4x %.1f dB relative)",
              alias[0], alias[1]);
    }

    /* ---- analog noise and mains hum ---- */
    {
        HxPreset p = base;
        p.mode = HX_MODE_MIX1;
        p.ax_mix = 0.0f;
        p.noise = 0.0f;
        p.mains_hz = 0;
        {
            HxState st;
            hx_init(&st, FS, 2); hx_apply(&st, &p);
            int n = 24000;
            float *buf = (float *)malloc(sizeof(float) * 2 * n);
            fill_silence(buf, n);
            hx_process(&st, buf, n);
            double db = rms_db(buf, n);
            CHECK(db < -150.0, "noise off + hum off on silence is silent (%.1f dBFS)", db);
            free(buf);
        }
        {
            p.noise = 10.0f;
            HxState a, b;
            hx_init(&a, FS, 2); hx_apply(&a, &p);
            hx_init(&b, FS, 2); hx_apply(&b, &p);
            int n = 48000;
            float *ba = (float *)malloc(sizeof(float) * 2 * n);
            float *bb = (float *)malloc(sizeof(float) * 2 * n);
            fill_silence(ba, n); fill_silence(bb, n);
            hx_process(&a, ba, n); hx_process(&b, bb, n);
            double db = rms_db(ba, n);
            CHECK(db > -56.0 && db < -47.0,
                  "noise at ORIG is a quiet analog hiss (%.2f dBFS RMS)", db);
            CHECK(ba[0] != ba[1], "noise is decorrelated across L/R");
            int same = memcmp(ba, bb, sizeof(float) * 2 * (size_t)n) == 0;
            CHECK(same, "noise is deterministic (same seed)");
            free(ba); free(bb);
        }
        {
            HxPreset q = base;
            q.mode = HX_MODE_BP;
            q.noise = 0.0f;
            q.mains_hz = 50;
            double amp50 = measure_hum_amp(&q, 50.0, 47.0);
            double nearby = measure_hum_amp(&q, 47.0, 50.0);
            CHECK(amp50 > 0.0003 && amp50 < 0.002,
                  "50 Hz mains hum present (fundamental amp %.5f)", amp50);
            CHECK(amp50 > nearby * 3.0,
                  "50 Hz hum is a line, not broadband (%.5f vs %.5f)", amp50, nearby);
            q.mains_hz = 60;
            double amp60 = measure_hum_amp(&q, 60.0, 57.0);
            double n60 = measure_hum_amp(&q, 57.0, 60.0);
            CHECK(amp60 > 0.0003 && amp60 > n60 * 3.0,
                  "60 Hz mains hum present at 60 Hz (%.5f vs %.5f)", amp60, n60);
            q.mains_hz = 0;
            double off = measure_hum_amp(&q, 50.0, 47.0);
            CHECK(off < 1e-6, "mains off removes hum (%.2e)", off);
        }
    }

    /* ---- extreme settings stay finite and bounded ---- */
    {
        HxPreset p = base;
        p.mode = HX_MODE_MIX2;
        p.ax_mix = 10.0f;
        p.input_db = 18.0f;
        p.output_db = 18.0f;
        p.noise = 10.0f;
        p.mains_hz = 60;
        p.drive_db = 30.0f;
        p.bias = 0.8f;
        HxState st;
        hx_init(&st, FS, 2); hx_apply(&st, &p);
        int n = 48000 * 2;
        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)n);
        unsigned rng = 0xdeadbeef;
        for (int i = 0; i < 2 * n; ++i) {
            rng = rng * 1664525u + 1013904223u;
            buf[i] = (float)(((rng >> 8) * (1.0 / 16777216.0)) * 2.0 - 1.0) * 3.0f;
        }
        for (int pos = 0; pos < n; pos += 512) {
            int m = n - pos; if (m > 512) m = 512;
            hx_process(&st, buf + 2 * pos, m);
        }
        int bad = 0; double peak = 0.0;
        for (int i = 0; i < 2 * n; ++i) {
            if (!isfinite(buf[i])) ++bad;
            if (fabs(buf[i]) > peak) peak = fabs(buf[i]);
        }
        CHECK(bad == 0 && peak < 1e4,
              "extreme settings stay finite and bounded (bad %d, peak %.1f)", bad, peak);
        free(buf);
    }

    /* ---- Big Bottom (bb = 0 identity, boost, selectivity, dynamics) ----
     * Clean baseline for every figure below: MIX1, AX MIX 0 (dry only, so
     * the exciter wet path cannot mask the sidechain), input/output 0 dB,
     * noise/hum off, default tuning otherwise, bb_freq 110 Hz, 48 kHz. */
    {
        HxPreset bb0 = base;
        bb0.mode = HX_MODE_MIX1;
        bb0.ax_mix = 0.0f;
        bb0.bb = 0.0f;
        bb0.bb_freq = 110.0f;
        HxPreset bb10 = bb0;
        bb10.bb = 10.0f;
        const double amp_q = pow(10.0, -30.0 / 20.0); /* -30 dBFS */
        const double amp_l = pow(10.0, -6.0 / 20.0);  /*  -6 dBFS */

        /* bb = 0 identity: a preset file without the bb keys parses to
         * the defaults and renders bit-identically to bb = 0 explicit. */
        {
            const char *pa = "exc_harness_bb_a.exc", *pb = "exc_harness_bb_b.exc";
            const char *head =
                "mode = mix1\nmeter = out\ninput = 0.00\nax_mix = 5.00\n"
                "output = 0.00\nnoise = 0.00\nmains = off\nhp = 800.0\n"
                "drive = 12.00\nbias = 0.350\nthresh = -42.0\nphase = 1250.0\n"
                "oversample = 4\n";
            FILE *fa = fopen(pa, "w"), *fb = fopen(pb, "w");
            CHECK(fa && fb, "bb identity: preset files written");
            if (fa && fb) {
                fputs(head, fa);
                fputs(head, fb);
                fputs("bb = 0.00\nbb_freq = 110.0\n", fb);
            }
            if (fa) fclose(fa);
            if (fb) fclose(fb);
            HxPreset qa, qb;
            char err[256] = "";
            CHECK(hx_preset_parse_file(pa, &qa, err, sizeof(err)) == 0 &&
                  hx_preset_parse_file(pb, &qb, err, sizeof(err)) == 0,
                  "bb identity: both preset files parse (%s)", err);
            HxState sa, sb;
            hx_init(&sa, FS, 2); hx_apply(&sa, &qa);
            hx_init(&sb, FS, 2); hx_apply(&sb, &qb);
            int total = 4800;
            float *ba = (float *)malloc(sizeof(float) * 2 * (size_t)total);
            float *bu = (float *)malloc(sizeof(float) * 2 * (size_t)total);
            fill_sine(ba, total, 90.0, 0.2, 0.0);
            fill_sine(bu, total, 90.0, 0.2, 0.0);
            hx_process(&sa, ba, total);
            hx_process(&sb, bu, total);
            int diff = 0;
            for (int i = 0; i < 2 * total; ++i) if (ba[i] != bu[i]) ++diff;
            CHECK(qa.bb == 0.0f && qa.bb_freq == 110.0f && diff == 0,
                  "Big Bottom: preset without bb keys = bb 0 explicit "
                  "(defaults %.1f/%.1f Hz, %d differing samples)",
                  (double)qa.bb, (double)qa.bb_freq, diff);
            free(ba); free(bu);
            remove(pa); remove(pb);
        }

        /* the pre-Big-Bottom reference numbers did not move at bb = 0 */
        {
            HxPreset p = base;
            p.mode = HX_MODE_MIX1;
            p.ax_mix = 10.0f;
            double g = measure_gain_db(&p, 4000.0, 0.05, 0.3, 0.5);
            CHECK(fabs(g - 5.94) < 0.15,
                  "Big Bottom off: MIX1 4 kHz reference unchanged (%.2f dB)", g);
        }

        double d50q = measure_gain_db(&bb10, 50.0, amp_q, 0.5, 0.5)
                    - measure_gain_db(&bb0, 50.0, amp_q, 0.5, 0.5);
        CHECK(d50q > 6.0,
              "Big Bottom boosts quiet 50 Hz at -30 dBFS (%.2f dB vs bb 0)", d50q);
        double d1k = measure_gain_db(&bb10, 1000.0, amp_q, 0.5, 0.5)
                   - measure_gain_db(&bb0, 1000.0, amp_q, 0.5, 0.5);
        CHECK(fabs(d1k) <= 1.0,
              "Big Bottom leaves 1 kHz at -30 dBFS alone (%.3f dB vs bb 0)", d1k);
        double d50l = measure_gain_db(&bb10, 50.0, amp_l, 0.5, 0.5)
                    - measure_gain_db(&bb0, 50.0, amp_l, 0.5, 0.5);
        CHECK(d50q - d50l > 4.0,
              "Big Bottom boosts quiet lows more (50 Hz: -30 dBFS %.2f dB vs "
              "-6 dBFS %.2f dB, diff %.2f dB)", d50q, d50l, d50q - d50l);

        /* 0 dBFS 50 Hz at bb = 10: bounded, finite, incl. the onset */
        {
            HxState st;
            hx_init(&st, FS, 2); hx_apply(&st, &bb10);
            int total = (int)(0.9 * FS);
            float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
            fill_sine(buf, total, 50.0, 1.0, 0.0);
            hx_process(&st, buf, total);
            int bad = 0; double peak = 0.0;
            for (int i = 0; i < 2 * total; ++i) {
                if (!isfinite(buf[i])) ++bad;
                if (fabs(buf[i]) > peak) peak = fabs(buf[i]);
            }
            CHECK(bad == 0 && peak <= 1.5,
                  "Big Bottom at 50 Hz 0 dBFS bb 10 stays bounded (peak %.3f, bad %d)",
                  peak, bad);
            free(buf);
        }

        /* sustain: 100 ms 60 Hz burst at -12 dBFS, then silence; the
         * 100-300 ms tail window carries the sidechain ringing. */
        {
            double tail_db[2];
            for (int k = 0; k < 2; ++k) {
                HxPreset *p = k ? &bb10 : &bb0;
                HxState st;
                hx_init(&st, FS, 2); hx_apply(&st, p);
                int burst = FS / 10, total = (int)(0.6 * FS);
                float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
                fill_silence(buf, total);
                fill_sine(buf, burst, 60.0, pow(10.0, -12.0 / 20.0), 0.0);
                hx_process(&st, buf, total);
                tail_db[k] = rms_db(buf + 2 * (burst + FS / 10), FS / 5);
                free(buf);
            }
            CHECK(tail_db[1] > -50.0 && tail_db[1] > tail_db[0] + 20.0,
                  "Big Bottom sustains the tail (100-300 ms after a 60 Hz burst: "
                  "%.2f dBFS vs %.2f dBFS at bb 0)", tail_db[1], tail_db[0]);
        }

        /* stereo isolation: a left-only 50 Hz tone must not leak into R */
        {
            int total = 4800;
            float *ba = (float *)malloc(sizeof(float) * 2 * (size_t)total);
            float *bu = (float *)malloc(sizeof(float) * 2 * (size_t)total);
            for (int i = 0; i < total; ++i) {
                double v = amp_q * sin(2.0 * M_PI * 50.0 * i / FS);
                ba[2 * i] = bu[2 * i] = (float)v;
                ba[2 * i + 1] = bu[2 * i + 1] = 0.0f;
            }
            HxState sa, sb;
            hx_init(&sa, FS, 2); hx_apply(&sa, &bb0);
            hx_init(&sb, FS, 2); hx_apply(&sb, &bb10);
            hx_process(&sa, ba, total);
            hx_process(&sb, bu, total);
            int rdiff = 0, ldiff = 0;
            for (int i = 0; i < total; ++i) {
                if (ba[2 * i + 1] != bu[2 * i + 1]) ++rdiff;
                if (ba[2 * i] != bu[2 * i]) ++ldiff;
            }
            CHECK(rdiff == 0 && ldiff > 0,
                  "Big Bottom is per-channel (left-only tone: %d right diffs, "
                  "%d left diffs)", rdiff, ldiff);
            free(ba); free(bu);
        }

        /* the boost works at 44.1 / 48 / 96 kHz */
        {
            int rates[3] = {44100, 48000, 96000};
            for (int k = 0; k < 3; ++k) {
                double d = measure_rms_db_fs(&bb10, 50.0, amp_q, rates[k])
                         - measure_rms_db_fs(&bb0, 50.0, amp_q, rates[k]);
                CHECK(d > 6.0 && isfinite(d),
                      "Big Bottom boosts 50 Hz -30 dBFS at %d Hz (%.2f dB)",
                      rates[k], d);
            }
        }

        /* preset clamp + save/parse/print round-trip of the new keys */
        {
            HxPreset c = bb10;
            c.bb = 99.0f; c.bb_freq = 999.0f;
            hx_preset_clamp(&c);
            double hi_bb = c.bb, hi_f = c.bb_freq;
            c.bb = -3.0f; c.bb_freq = 2.0f;
            hx_preset_clamp(&c);
            CHECK(hi_bb == 10.0 && hi_f == 190.0 && c.bb == 0.0f && c.bb_freq == 50.0f,
                  "Big Bottom preset clamp (99/999 -> %.1f/%.1f, -3/2 -> %.1f/%.1f)",
                  hi_bb, hi_f, (double)c.bb, (double)c.bb_freq);

            HxPreset p = bb0;
            p.bb = 7.5f; p.bb_freq = 140.0f;
            const char *path = "exc_harness_bb_rt.exc";
            CHECK(hx_preset_save_file(path, &p) == 0, "Big Bottom preset saves");
            HxPreset got;
            char err[256] = "";
            int rc = hx_preset_parse_file(path, &got, err, sizeof(err));
            CHECK(rc == 0 && fabsf(got.bb - 7.5f) < 0.01f &&
                  fabsf(got.bb_freq - 140.0f) < 0.06f,
                  "Big Bottom preset round-trip (bb %.2f, bb_freq %.1f Hz)",
                  (double)got.bb, (double)got.bb_freq);
            remove(path);

            g_print_buf[0] = 0; g_print_len = 0;
            hx_preset_print(&p, collect_line, NULL);
            CHECK(strstr(g_print_buf, "bb = 7.50\n") &&
                  strstr(g_print_buf, "bb_freq = 140.0\n"),
                  "Big Bottom keys print (bb = 7.50, bb_freq = 140.0)");
        }
    }

    /* ---- mid/side stereo (stereo = ms) ----
     * Probe signal: A (1 kHz, 0.20) and B (4 kHz, 0.15) combined as a true
     * stereo input L = A + B, R = A - B, so M = A and S = B exactly. Clean
     * baseline unless a check says otherwise: MIX1, input/output 0 dB,
     * noise/hum off, bb 0, 48 kHz. */
    {
        const int total = 48000; /* 1 s */
        float *in_st = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        float *in_ab = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        float *ba = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        float *bu = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        float *bc = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        for (int i = 0; i < total; ++i) {
            double a = 0.20 * sin(2.0 * M_PI * 1000.0 * i / FS);
            double b = 0.15 * sin(2.0 * M_PI * 4000.0 * i / FS);
            in_st[2 * i] = (float)(a + b);
            in_st[2 * i + 1] = (float)(a - b);
            in_ab[2 * i] = (float)a;
            in_ab[2 * i + 1] = (float)b;
        }

        /* linear chain: MIX1 at AX MIX 0 is the (delayed) dry signal, and
         * a linear path commutes with the M/S transform, so MS = LR. */
        {
            HxPreset plr = base, pms = base;
            plr.mode = pms.mode = HX_MODE_MIX1;
            plr.ax_mix = pms.ax_mix = 0.0f;
            plr.bb = pms.bb = 0.0f;
            plr.stereo = HX_STEREO_LR; pms.stereo = HX_STEREO_MS;
            HxState sa, sb;
            hx_init(&sa, FS, 2); hx_apply(&sa, &plr);
            hx_init(&sb, FS, 2); hx_apply(&sb, &pms);
            memcpy(ba, in_st, sizeof(float) * 2 * (size_t)total);
            memcpy(bu, in_st, sizeof(float) * 2 * (size_t)total);
            hx_process(&sa, ba, total);
            hx_process(&sb, bu, total);
            double mx = 0.0, ed = 0.0;
            for (int i = 0; i < 2 * total; ++i) {
                double d = fabs((double)ba[i] - (double)bu[i]);
                if (d > mx) mx = d;
                ed += d * d;
            }
            double rmsd = sqrt(ed / (2.0 * total));
            CHECK(mx < 1e-6,
                  "mid/side linear (MIX1 AX MIX 0): MS matches LR (max diff %.2e, "
                  "rms diff %.2e)", mx, rmsd);
        }

        /* strong decomposition: MS on (A+B, A-B) must equal the LR engine
         * fed (A, B) recombined a'+b' / a'-b' - the per-channel machinery
         * (HPF, gate, oversampled shaper, DC blocker, allpass, mode blend)
         * runs on M/S unchanged. Nonlinear setting so the paths can differ. */
        HxPreset dec = base;
        dec.mode = HX_MODE_MIX1;
        dec.ax_mix = 7.0f;
        dec.drive_db = 14.0f;
        dec.bb = 0.0f;
        {
            HxPreset pms = dec, plr = dec;
            pms.stereo = HX_STEREO_MS; plr.stereo = HX_STEREO_LR;
            HxState sa, sb, sc;
            hx_init(&sa, FS, 2); hx_apply(&sa, &plr);
            hx_init(&sb, FS, 2); hx_apply(&sb, &pms);
            hx_init(&sc, FS, 2); hx_apply(&sc, &plr);
            memcpy(ba, in_ab, sizeof(float) * 2 * (size_t)total);
            memcpy(bu, in_st, sizeof(float) * 2 * (size_t)total);
            memcpy(bc, in_st, sizeof(float) * 2 * (size_t)total);
            hx_process(&sa, ba, total); /* LR on (A, B) */
            hx_process(&sb, bu, total); /* MS on (A+B, A-B) */
            hx_process(&sc, bc, total); /* fresh LR on (A+B, A-B): discriminator */
            double mx = 0.0, ed = 0.0, er = 0.0;
            for (int i = 0; i < total; ++i) {
                double rl = (double)ba[2 * i] + ba[2 * i + 1];
                double rr = (double)ba[2 * i] - ba[2 * i + 1];
                double d1 = fabs((double)bu[2 * i] - rl);
                double d2 = fabs((double)bu[2 * i + 1] - rr);
                double m = d1 > d2 ? d1 : d2;
                if (m > mx) mx = m;
                ed += d1 * d1 + d2 * d2;
                er += rl * rl + rr * rr;
            }
            double rel_db = 10.0 * log10(ed / (er + 1e-30));
            CHECK(mx < 1e-5,
                  "mid/side decomposition (MIX1 ax 7, drive 14 dB): MS (A+B,A-B) = "
                  "LR (A,B) recombined (max diff %.2e, rms diff %+.1f dB rel)",
                  mx, rel_db);

            /* nonlinear discriminator: the same engine in LR mode on the
             * same stereo input lands far away - the shaper/gate are
             * per-channel, so order (M/S vs L/R) matters once nonlinear. */
            double edd = 0.0, err = 0.0;
            for (int i = 0; i < 2 * total; ++i) {
                double d = (double)bc[i] - (double)bu[i];
                edd += d * d;
                err += (double)bu[i] * (double)bu[i];
            }
            double rms_disc = sqrt(edd / (2.0 * total));
            double rel_disc = 10.0 * log10(edd / (err + 1e-30));
            CHECK(rms_disc > 0.005 && rel_disc < -10.0,
                  "mid/side discriminator (same nonlinear setting): LR vs MS rms "
                  "diff %.4f (%+.2f dB rel)", rms_disc, rel_disc);
        }

        /* the decomposition also holds with Big Bottom on: its sidechain
         * runs on M/S too. Probe: 50 Hz A (in the bb band) + 4 kHz B. */
        {
            for (int i = 0; i < total; ++i) {
                double a = 0.20 * sin(2.0 * M_PI * 50.0 * i / FS);
                double b = 0.15 * sin(2.0 * M_PI * 4000.0 * i / FS);
                in_st[2 * i] = (float)(a + b);
                in_st[2 * i + 1] = (float)(a - b);
                in_ab[2 * i] = (float)a;
                in_ab[2 * i + 1] = (float)b;
            }
            HxPreset pms = dec, plr = dec;
            pms.stereo = HX_STEREO_MS; plr.stereo = HX_STEREO_LR;
            pms.bb = plr.bb = 7.5f; pms.bb_freq = plr.bb_freq = 110.0f;
            HxState sa, sb;
            hx_init(&sa, FS, 2); hx_apply(&sa, &plr);
            hx_init(&sb, FS, 2); hx_apply(&sb, &pms);
            memcpy(ba, in_ab, sizeof(float) * 2 * (size_t)total);
            memcpy(bu, in_st, sizeof(float) * 2 * (size_t)total);
            hx_process(&sa, ba, total);
            hx_process(&sb, bu, total);
            double mx = 0.0;
            for (int i = 0; i < total; ++i) {
                double rl = (double)ba[2 * i] + ba[2 * i + 1];
                double rr = (double)ba[2 * i] - ba[2 * i + 1];
                double d1 = fabs((double)bu[2 * i] - rl);
                double d2 = fabs((double)bu[2 * i + 1] - rr);
                double m = d1 > d2 ? d1 : d2;
                if (m > mx) mx = m;
            }
            CHECK(mx < 1e-5,
                  "mid/side decomposition with Big Bottom (bb 7.5 @ 110 Hz on M/S): "
                  "max diff %.2e", mx);
        }

        /* mono and pure-side symmetry, exact: a zero M (or S) channel stays
         * exactly zero through the zero-preserving MIX1 path, noise/hum off
         * (BP's shaper has a zero-input offset, so it is not used here). */
        {
            HxPreset pms = dec;
            pms.stereo = HX_STEREO_MS;
            HxState st;
            hx_init(&st, FS, 2); hx_apply(&st, &pms);
            for (int i = 0; i < total; ++i) {
                double v = 0.25 * sin(2.0 * M_PI * 1000.0 * i / FS);
                ba[2 * i] = ba[2 * i + 1] = (float)v;
            }
            hx_process(&st, ba, total);
            int neq = 0;
            for (int i = 0; i < total; ++i) if (ba[2 * i] != ba[2 * i + 1]) ++neq;
            CHECK(neq == 0,
                  "mid/side mono input keeps L == R exactly (MIX1, %d differing)", neq);

            hx_init(&st, FS, 2); hx_apply(&st, &pms);
            for (int i = 0; i < total; ++i) {
                double v = (float)(0.15 * sin(2.0 * M_PI * 4000.0 * i / FS));
                ba[2 * i] = (float)v;
                ba[2 * i + 1] = (float)-v;
            }
            hx_process(&st, ba, total);
            neq = 0;
            for (int i = 0; i < total; ++i) if (ba[2 * i] != -ba[2 * i + 1]) ++neq;
            CHECK(neq == 0,
                  "mid/side pure-side input keeps L == -R exactly (MIX1, %d differing)",
                  neq);
        }

        /* hiss/hum stay in the L/R domain: on silence, toggling lr <-> ms
         * must not change the per-channel noise/hum sequence at all. */
        {
            HxPreset plr = dec, pms = dec;
            plr.stereo = HX_STEREO_LR; pms.stereo = HX_STEREO_MS;
            plr.noise = pms.noise = 10.0f;
            plr.mains_hz = pms.mains_hz = 50;
            HxState sa, sb;
            hx_init(&sa, FS, 2); hx_apply(&sa, &plr);
            hx_init(&sb, FS, 2); hx_apply(&sb, &pms);
            fill_silence(ba, total);
            fill_silence(bu, total);
            hx_process(&sa, ba, total);
            hx_process(&sb, bu, total);
            int diff = 0;
            for (int i = 0; i < 2 * total; ++i) if (ba[i] != bu[i]) ++diff;
            CHECK(diff == 0,
                  "mid/side hiss+hum on silence is bit-identical to LR (%d differing)",
                  diff);
        }

        /* mono channel count: stereo mode is ignored (ch == 1) */
        {
            const int n = 4800;
            float *ma = (float *)malloc(sizeof(float) * (size_t)n);
            float *mb = (float *)malloc(sizeof(float) * (size_t)n);
            for (int i = 0; i < n; ++i) {
                float v = (float)(0.25 * sin(2.0 * M_PI * 1000.0 * i / FS));
                ma[i] = mb[i] = v;
            }
            HxPreset plr = dec, pms = dec;
            plr.stereo = HX_STEREO_LR; pms.stereo = HX_STEREO_MS;
            HxState sa, sb;
            hx_init(&sa, FS, 1); hx_apply(&sa, &plr);
            hx_init(&sb, FS, 1); hx_apply(&sb, &pms);
            hx_process(&sa, ma, n);
            hx_process(&sb, mb, n);
            int diff = 0;
            for (int i = 0; i < n; ++i) if (ma[i] != mb[i]) ++diff;
            CHECK(diff == 0,
                  "mid/side ignored for mono (ch==1): lr == ms (%d differing)", diff);
            free(ma); free(mb);
        }

        /* preset clamp + old-file default + unknown value + save/parse/print */
        {
            HxPreset c = dec;
            c.stereo = 99; hx_preset_clamp(&c);
            int hi = c.stereo;
            c.stereo = -3; hx_preset_clamp(&c);
            CHECK(hi == HX_STEREO_LR && c.stereo == HX_STEREO_LR,
                  "mid/side preset clamp (99 -> %d, -3 -> %d, both lr)", hi, c.stereo);

            HxPreset p = dec;
            p.stereo = HX_STEREO_MS;
            const char *path = "exc_harness_ms_rt.exc";
            CHECK(hx_preset_save_file(path, &p) == 0, "mid/side preset saves");
            HxPreset got;
            char err[256] = "";
            int rc = hx_preset_parse_file(path, &got, err, sizeof(err));
            CHECK(rc == 0 && got.stereo == HX_STEREO_MS,
                  "mid/side preset round-trip (stereo %d, %s)", got.stereo, err);
            remove(path);

            g_print_buf[0] = 0; g_print_len = 0;
            hx_preset_print(&p, collect_line, NULL);
            CHECK(strstr(g_print_buf, "stereo = ms\n") != NULL,
                  "mid/side key prints (stereo = ms)");

            /* a file without the key, and a file with an unknown value,
             * both load as lr */
            const char *pa = "exc_harness_ms_old.exc", *pb = "exc_harness_ms_bad.exc";
            const char *head =
                "mode = mix1\nmeter = out\ninput = 0.00\nax_mix = 7.00\n"
                "output = 0.00\nnoise = 0.00\nmains = off\nhp = 800.0\n"
                "drive = 14.00\nbias = 0.350\nthresh = -42.0\nphase = 1250.0\n"
                "oversample = 4\n";
            FILE *fa = fopen(pa, "w"), *fb = fopen(pb, "w");
            CHECK(fa && fb, "mid/side old/bad preset files written");
            if (fa && fb) {
                fputs(head, fa);
                fputs(head, fb);
                fputs("stereo = bogus\n", fb);
            }
            if (fa) fclose(fa);
            if (fb) fclose(fb);
            HxPreset qa, qb;
            err[0] = 0;
            int ra = hx_preset_parse_file(pa, &qa, err, sizeof(err));
            int rb = hx_preset_parse_file(pb, &qb, err, sizeof(err));
            CHECK(ra == 0 && rb == 0 && qa.stereo == HX_STEREO_LR &&
                  qb.stereo == HX_STEREO_LR,
                  "mid/side old preset = lr and unknown value clamps to lr (%d/%d)",
                  qa.stereo, qb.stereo);
            remove(pa); remove(pb);
        }
        free(in_st); free(in_ab); free(ba); free(bu); free(bc);
    }

    /* ---- two-band (bands = 2) split exciter ----
     * Probe: tone A 1000 Hz and tone B 4000 Hz, each 0.10 peak
     * (-20 dBFS), split 2500 Hz, MIX1, input/output 0 dB, noise/hum off,
     * drive 18 dB (both per-band gates fully open at the default
     * thresh -42 dB), oversampling 4x, 48 kHz, 1 s renders measured over
     * the settled second half. A's harmonics: 2/3 kHz; B's: 8/12 kHz.
     * In the single-band engine the shaper also makes intermodulation
     * products (e.g. B-A = 3 kHz), which the split largely removes. */
    {
        HxPreset tb = base;
        tb.mode = HX_MODE_MIX1;
        tb.ax_mix = 10.0f;
        tb.bands = 2;
        tb.split_hz = 2500.0f;
        tb.hi_mix = 10.0f;
        tb.input_db = 0.0f;
        tb.output_db = 0.0f;
        tb.noise = 0.0f;
        tb.mains_hz = 0;
        tb.drive_db = 18.0f;
        tb.bb = 0.0f;
        tb.stereo = HX_STEREO_LR;
        const int total = 48000;

        HxPreset p_b1 = tb;  p_b1.bands = 1;
        HxPreset p_lo = tb;  p_lo.hi_mix = 0.0f;
        HxPreset p_hi = tb;  p_hi.ax_mix = 0.0f;
        HxPreset p_hi5 = tb; p_hi5.hi_mix = 5.0f;

        float *r_b1 = render_two(&p_b1, 0.10, 0.10, total, 0);
        float *r_both = render_two(&tb, 0.10, 0.10, total, 0);
        float *r_lo = render_two(&p_lo, 0.10, 0.10, total, 0);
        float *r_hi = render_two(&p_hi, 0.10, 0.10, total, 0);
        float *r_hi5 = render_two(&p_hi5, 0.10, 0.10, total, 0);

        double a2_1 = two_amp(r_b1, 2000.0), a3_1 = two_amp(r_b1, 3000.0);
        double a2_b = two_amp(r_both, 2000.0), a3_b = two_amp(r_both, 3000.0);
        double b8_1 = two_amp(r_b1, 8000.0), b12_1 = two_amp(r_b1, 12000.0);
        double b8_b = two_amp(r_both, 8000.0), b12_b = two_amp(r_both, 12000.0);
        double a2_lo = two_amp(r_lo, 2000.0), a3_lo = two_amp(r_lo, 3000.0);
        double b8_lo = two_amp(r_lo, 8000.0), b12_lo = two_amp(r_lo, 12000.0);
        double a2_hi = two_amp(r_hi, 2000.0), a3_hi = two_amp(r_hi, 3000.0);
        double b8_hi = two_amp(r_hi, 8000.0), b12_hi = two_amp(r_hi, 12000.0);
        (void)a2_1; (void)b12_1;

        int diff = 0;
        for (int i = 0; i < 2 * total; ++i) if (r_b1[i] != r_both[i]) ++diff;
        CHECK(diff > 0 && a3_b < a3_1 * 0.5 && b8_b > b8_1 * 1.2,
              "two-band differs from single-band (A3 %.4f vs %.4f, B8 %.4f vs "
              "%.4f single-band, %d differing samples)",
              a3_b, a3_1, b8_b, b8_1, diff);

        double sep_b8_lo = 20.0 * log10((b8_lo + 1e-12) / (b8_b + 1e-12));
        double sep_b12_lo = 20.0 * log10((b12_lo + 1e-12) / (b12_b + 1e-12));
        CHECK(sep_b8_lo < -20.0 && sep_b12_lo < -20.0,
              "two-band hi_mix=0 kills B harmonics (8 kHz %+.1f dB, 12 kHz "
              "%+.1f dB vs both=10)", sep_b8_lo, sep_b12_lo);
        double keep_a3_lo = 20.0 * log10((a3_lo + 1e-12) / (a3_b + 1e-12));
        double keep_a2_lo = 20.0 * log10((a2_lo + 1e-12) / (a2_b + 1e-12));
        CHECK(keep_a3_lo > -3.0 && keep_a2_lo > -3.0,
              "two-band hi_mix=0 keeps A harmonics (3 kHz %+.2f dB, 2 kHz "
              "%+.2f dB vs both=10)", keep_a3_lo, keep_a2_lo);

        double sep_a3_hi = 20.0 * log10((a3_hi + 1e-12) / (a3_b + 1e-12));
        double sep_a2_hi = 20.0 * log10((a2_hi + 1e-12) / (a2_b + 1e-12));
        CHECK(sep_a3_hi < -20.0 && sep_a2_hi < -20.0,
              "two-band ax_mix=0 kills A harmonics (3 kHz %+.1f dB, 2 kHz "
              "%+.1f dB vs both=10)", sep_a3_hi, sep_a2_hi);
        double keep_b8_hi = 20.0 * log10((b8_hi + 1e-12) / (b8_b + 1e-12));
        double keep_b12_hi = 20.0 * log10((b12_hi + 1e-12) / (b12_b + 1e-12));
        CHECK(keep_b8_hi > -3.0 && keep_b12_hi > -3.0,
              "two-band ax_mix=0 keeps B harmonics (8 kHz %+.2f dB, 12 kHz "
              "%+.2f dB vs both=10)", keep_b8_hi, keep_b12_hi);
        CHECK(a3_b > 0.002 && b8_b > 0.002 && a2_b > 0.002 && b12_b > 0.001,
              "two-band ax_mix=hi_mix=10 excites both bands at once "
              "(A2 %.4f, A3 %.4f, B8 %.4f, B12 %.4f)",
              a2_b, a3_b, b8_b, b12_b);

        /* hi-band wet amplitude is linear in hi_mix: isolate it by
         * subtracting the hi_mix=0 render (same dry + low wet), then
         * hi_mix=5 must be exactly half of hi_mix=10. */
        {
            float *d10 = (float *)malloc(sizeof(float) * 2 * (size_t)total);
            float *d5 = (float *)malloc(sizeof(float) * 2 * (size_t)total);
            for (int i = 0; i < 2 * total; ++i) {
                d10[i] = r_both[i] - r_lo[i];
                d5[i] = r_hi5[i] - r_lo[i];
            }
            double r8 = two_amp(d5, 8000.0) / (two_amp(d10, 8000.0) + 1e-12);
            double r12 = two_amp(d5, 12000.0) / (two_amp(d10, 12000.0) + 1e-12);
            CHECK(fabs(r8 - 0.5) < 0.05 && fabs(r12 - 0.5) < 0.05,
                  "hi_mix is linear in the wet amount (isolated hi wet, "
                  "hi_mix=5 vs 10: 8 kHz ratio %.3f, 12 kHz %.3f)", r8, r12);
            free(d10); free(d5);
        }

        /* per-band gate: A loud (-20 dBFS) opens only the low gate while
         * B is quiet (-54 dBFS peak, its band envelope below the default
         * -42 dBFS threshold), so B gets no harmonics from its own band
         * while A's harmonics are present - and vice versa. */
        {
            float *g1 = render_two(&tb, 0.10, 0.002, total, 0);
            double ga3 = two_amp(g1, 3000.0), gb8 = two_amp(g1, 8000.0);
            CHECK(ga3 > 0.001 && gb8 < ga3 * 0.01,
                  "two-band per-band gate (loud A 0.10 / quiet B 0.002): "
                  "A3 %.4f present, B8 %.2e absent", ga3, gb8);
            free(g1);
            float *g2 = render_two(&tb, 0.002, 0.10, total, 0);
            double ra3 = two_amp(g2, 3000.0), rb8 = two_amp(g2, 8000.0);
            CHECK(rb8 > 0.001 && ra3 < rb8 * 0.01,
                  "two-band per-band gate (quiet A 0.002 / loud B 0.10): "
                  "B8 %.4f present, A3 %.2e absent", rb8, ra3);
            free(g2);
        }

        /* AX with bands=2 sums both bands unweighted: identical for
         * ax_mix=hi_mix=0 and =10, with both bands' harmonics present.
         * Linearly (small signal, gates closed) the LR4 sum is an
         * allpass, so the AX magnitudes match single-band exactly. */
        {
            HxPreset ax0 = tb, ax10 = tb;
            ax0.mode = ax10.mode = HX_MODE_AX;
            ax0.ax_mix = 0.0f; ax0.hi_mix = 0.0f;
            ax10.ax_mix = 10.0f; ax10.hi_mix = 10.0f;
            float *xa = render_two(&ax0, 0.10, 0.10, total, 0);
            float *xb = render_two(&ax10, 0.10, 0.10, total, 0);
            int xdiff = 0;
            for (int i = 0; i < 2 * total; ++i) if (xa[i] != xb[i]) ++xdiff;
            double xa3 = two_amp(xa, 3000.0), xb8 = two_amp(xa, 8000.0);
            CHECK(xdiff == 0 && xa3 > 0.001 && xb8 > 0.001,
                  "two-band AX ignores ax_mix and hi_mix and sums both "
                  "bands (%d differing samples, A3 %.4f, B8 %.4f)",
                  xdiff, xa3, xb8);
            free(xa); free(xb);

            HxPreset lin1 = tb, lin2 = tb;
            lin1.mode = lin2.mode = HX_MODE_AX;
            lin1.bands = 1; lin2.bands = 2;
            double lg1 = measure_gain_db(&lin1, 4000.0, 0.002, 0.3, 0.5);
            double lg2 = measure_gain_db(&lin2, 4000.0, 0.002, 0.3, 0.5);
            double lg1k = measure_gain_db(&lin2, 1000.0, 0.002, 0.5, 0.5);
            CHECK(fabs(lg2 - lg1) < 0.05 && fabs(lg1k) < 2.0 && fabs(lg2) < 1.0,
                  "two-band LR4 sum is an allpass (linear AX 4 kHz gain: "
                  "bands=2 %.2f dB vs bands=1 %.2f dB; 1 kHz %+.2f dB)",
                  lg2, lg1, lg1k);
        }

        /* extreme settings, bands=2, every mode, stereo=ms: finite and
         * bounded (drive_db 36 clamps to the 30 dB preset maximum) */
        {
            int bad = 0;
            double peak = 0.0;
            int modes[4] = {HX_MODE_BP, HX_MODE_MIX1, HX_MODE_MIX2, HX_MODE_AX};
            for (int k = 0; k < 4; ++k) {
                HxPreset ex = tb;
                ex.mode = modes[k];
                ex.stereo = HX_STEREO_MS;
                ex.drive_db = 36.0f;
                ex.bias = 0.8f;
                ex.input_db = 18.0f;
                ex.output_db = 18.0f;
                ex.noise = 10.0f;
                ex.mains_hz = 60;
                ex.bb = 10.0f;
                float *eb = render_two(&ex, 0.10, 0.10, total, 0);
                for (int i = 0; i < 2 * total; ++i) {
                    if (!isfinite(eb[i])) ++bad;
                    if (fabs(eb[i]) > peak) peak = fabs(eb[i]);
                }
                free(eb);
            }
            CHECK(bad == 0 && peak < 100.0,
                  "two-band extreme (drive 36->30 dB clamped, in/out +18 dB, "
                  "MS, all modes) stays finite and bounded (peak %.1f, bad %d)",
                  peak, bad);
        }

        /* chunk size does not change the render */
        {
            float *ref = render_two(&tb, 0.10, 0.10, total, 0);
            float *c512 = render_two(&tb, 0.10, 0.10, total, 512);
            float *c7 = render_two(&tb, 0.10, 0.10, total, 7);
            int d512 = 0, d7 = 0;
            for (int i = 0; i < 2 * total; ++i) {
                if (ref[i] != c512[i]) ++d512;
                if (ref[i] != c7[i]) ++d7;
            }
            CHECK(d512 == 0 && d7 == 0,
                  "two-band chunk-size invariance (512/7-frame chunks vs "
                  "whole buffer: %d/%d differing samples)", d512, d7);
            free(ref); free(c512); free(c7);
        }

        /* preset keys: clamps, round-trip incl. print, split_hz alias,
         * and an old file without the keys reducing exactly to the
         * single-band render */
        {
            HxPreset c = tb;
            c.bands = 99; c.split_hz = 100.0f; c.hi_mix = -1.0f;
            hx_preset_clamp(&c);
            int b99 = c.bands; double s_lo = c.split_hz, h_lo = c.hi_mix;
            c.bands = 0; c.split_hz = 99999.0f; c.hi_mix = 99.0f;
            hx_preset_clamp(&c);
            CHECK(b99 == 1 && c.bands == 1 && s_lo == 500.0 && c.split_hz == 10000.0 &&
                  h_lo == 0.0 && c.hi_mix == 10.0,
                  "two-band preset clamp (bands 99/0 -> %d/%d, split -> "
                  "%.0f/%.0f Hz, hi_mix -> %.1f/%.1f)",
                  b99, c.bands, s_lo, (double)c.split_hz, h_lo, (double)c.hi_mix);

            HxPreset p = tb;
            p.split_hz = 3000.0f; p.hi_mix = 7.5f;
            const char *path = "exc_harness_2b_rt.exc";
            CHECK(hx_preset_save_file(path, &p) == 0, "two-band preset saves");
            HxPreset got;
            char err[256] = "";
            int rc = hx_preset_parse_file(path, &got, err, sizeof(err));
            CHECK(rc == 0 && got.bands == 2 && fabsf(got.split_hz - 3000.0f) < 0.06f &&
                  fabsf(got.hi_mix - 7.5f) < 0.01f,
                  "two-band preset round-trip (bands %d, split %.1f Hz, "
                  "hi_mix %.2f)", got.bands, (double)got.split_hz,
                  (double)got.hi_mix);
            remove(path);

            g_print_buf[0] = 0; g_print_len = 0;
            hx_preset_print(&p, collect_line, NULL);
            CHECK(strstr(g_print_buf, "bands = 2\n") &&
                  strstr(g_print_buf, "split = 3000.0\n") &&
                  strstr(g_print_buf, "hi_mix = 7.50\n"),
                  "two-band keys print (bands = 2, split = 3000.0, hi_mix = 7.50)");

            const char *pa = "exc_harness_2b_old.exc", *pb = "exc_harness_2b_alias.exc";
            const char *head =
                "mode = mix1\nmeter = out\ninput = 0.00\nax_mix = 10.00\n"
                "output = 0.00\nnoise = 0.00\nmains = off\nhp = 800.0\n"
                "drive = 18.00\nbias = 0.350\nthresh = -42.0\nphase = 1250.0\n"
                "oversample = 4\n";
            FILE *fa = fopen(pa, "w"), *fb = fopen(pb, "w");
            CHECK(fa && fb, "two-band old/alias preset files written");
            if (fa && fb) {
                fputs(head, fa);
                fputs(head, fb);
                fputs("bands = 2\nsplit_hz = 3200.0\nhi_mix = 2.50\n", fb);
            }
            if (fa) fclose(fa);
            if (fb) fclose(fb);
            HxPreset qa, qb;
            err[0] = 0;
            int ra = hx_preset_parse_file(pa, &qa, err, sizeof(err));
            int rb = hx_preset_parse_file(pb, &qb, err, sizeof(err));
            CHECK(ra == 0 && qa.bands == 1 && qa.split_hz == 2500.0f &&
                  qa.hi_mix == 5.0f && rb == 0 && qb.bands == 2 &&
                  fabsf(qb.split_hz - 3200.0f) < 0.06f && fabsf(qb.hi_mix - 2.5f) < 0.01f,
                  "two-band old preset loads bands=1/split 2500/hi_mix 5 and "
                  "split_hz alias parses (bands %d/%d)", qa.bands, qb.bands);
            float *ro = render_two(&qa, 0.10, 0.10, total, 0);
            float *r1 = render_two(&p_b1, 0.10, 0.10, total, 0);
            int odiff = 0;
            for (int i = 0; i < 2 * total; ++i) if (ro[i] != r1[i]) ++odiff;
            CHECK(odiff == 0,
                  "two-band old preset renders exactly as bands=1 "
                  "(%d differing samples)", odiff);
            free(ro); free(r1);
            remove(pa); remove(pb);
        }
        free(r_b1); free(r_both); free(r_lo); free(r_hi); free(r_hi5);
    }

    /* ---- per-band tuning (lo/hi drive + threshold overrides) ----
     * Same two-tone probe and baseline as the two-band block above
     * (MIX1, ax_mix = hi_mix = 10, split 2500 Hz, shared drive 18 dB,
     * shared thresh -42 dB, 0.10 + 0.10 tones, settled second half).
     * The defaults (all four overrides inherit) are the reference. */
    {
        HxPreset pb = base;
        pb.mode = HX_MODE_MIX1;
        pb.ax_mix = 10.0f;
        pb.bands = 2;
        pb.split_hz = 2500.0f;
        pb.hi_mix = 10.0f;
        pb.input_db = 0.0f;
        pb.output_db = 0.0f;
        pb.noise = 0.0f;
        pb.mains_hz = 0;
        pb.drive_db = 18.0f;
        pb.thresh_db = -42.0f;
        pb.bb = 0.0f;
        pb.stereo = HX_STEREO_LR;
        const int total = 48000;

        float *r_inh = render_two(&pb, 0.10, 0.10, total, 0);
        double inh_a3 = two_amp(r_inh, 3000.0), inh_b8 = two_amp(r_inh, 8000.0);
        double inh_b12 = two_amp(r_inh, 12000.0);

        /* drive separation: lo 30 / hi 0 against the shared 18 dB. The low
         * band gets more drive (its 3 kHz rises) while the high band is
         * driven at unity (its 8/12 kHz harmonics collapse). */
        HxPreset pd = pb;
        pd.lo_drive = 30.0f; pd.hi_drive = 0.0f;
        float *r_pd = render_two(&pd, 0.10, 0.10, total, 0);
        double d_a3 = 20.0 * log10((two_amp(r_pd, 3000.0) + 1e-12) / (inh_a3 + 1e-12));
        double d_b8 = 20.0 * log10((two_amp(r_pd, 8000.0) + 1e-12) / (inh_b8 + 1e-12));
        double d_b12 = 20.0 * log10((two_amp(r_pd, 12000.0) + 1e-12) / (inh_b12 + 1e-12));
        CHECK(d_b8 < -20.0 && d_b12 < -20.0 && d_a3 > 3.0,
              "per-band drive lo=30/hi=0 (shared 18 dB): B harmonics collapse "
              "(8 kHz %+.1f dB, 12 kHz %+.1f dB) while A 3 kHz rises %+.1f dB",
              d_b8, d_b12, d_a3);
        free(r_pd);

        /* the swap: lo at unity kills A's harmonics, hi at 30 dB drives
         * B's 12 kHz far up (the 8 kHz line moves less at this level --
         * the normalized tanh saturates) */
        pd.lo_drive = 0.0f; pd.hi_drive = 30.0f;
        float *r_ps = render_two(&pd, 0.10, 0.10, total, 0);
        double s_a3 = 20.0 * log10((two_amp(r_ps, 3000.0) + 1e-12) / (inh_a3 + 1e-12));
        double s_b8 = 20.0 * log10((two_amp(r_ps, 8000.0) + 1e-12) / (inh_b8 + 1e-12));
        double s_b12 = 20.0 * log10((two_amp(r_ps, 12000.0) + 1e-12) / (inh_b12 + 1e-12));
        CHECK(s_a3 < -10.0 && s_b12 > 6.0,
              "per-band drive lo=0/hi=30 (swap): A 3 kHz collapses %+.1f dB "
              "while B 12 kHz rises %+.1f dB (8 kHz %+.1f dB)", s_a3, s_b12, s_b8);
        free(r_ps);

        /* inherit semantics: a number equal to the shared value renders
         * bit-identically to inherit, and lo=hi=D renders bit-identically
         * to a preset using the shared drive=D */
        {
            HxPreset pe = pb;
            pe.lo_drive = 18.0f; pe.hi_drive = 18.0f;
            pe.lo_thresh = -42.0f; pe.hi_thresh = -42.0f;
            float *r_pe = render_two(&pe, 0.10, 0.10, total, 0);
            int diff = 0;
            for (int i = 0; i < 2 * total; ++i) if (r_pe[i] != r_inh[i]) ++diff;
            CHECK(diff == 0,
                  "per-band inherit == explicit numbers equal to drive/thresh "
                  "(lo=hi=18 dB, thresh -42 dB: %d differing samples)", diff);
            free(r_pe);

            HxPreset p24a = pb, p24b = pb;
            p24a.drive_db = 24.0f;
            p24b.lo_drive = 24.0f; p24b.hi_drive = 24.0f;
            float *r_24a = render_two(&p24a, 0.10, 0.10, total, 0);
            float *r_24b = render_two(&p24b, 0.10, 0.10, total, 0);
            diff = 0;
            for (int i = 0; i < 2 * total; ++i) if (r_24a[i] != r_24b[i]) ++diff;
            CHECK(diff == 0,
                  "per-band lo=hi=24 dB == shared drive=24 dB (%d differing "
                  "samples)", diff);
            free(r_24a); free(r_24b);
        }

        /* threshold separation: with both tones at 0.10 (-20 dBFS band
         * peaks after the crossover), a -45 dBFS threshold leaves that
         * band's gate fully open while -6 dBFS keeps the other shut. */
        {
            HxPreset pt = pb;
            pt.lo_thresh = -45.0f; pt.hi_thresh = -6.0f;
            float *r_pt = render_two(&pt, 0.10, 0.10, total, 0);
            double t_a3 = 20.0 * log10((two_amp(r_pt, 3000.0) + 1e-12) / (inh_a3 + 1e-12));
            double t_b8 = 20.0 * log10((two_amp(r_pt, 8000.0) + 1e-12) / (inh_b8 + 1e-12));
            double t_b12 = 20.0 * log10((two_amp(r_pt, 12000.0) + 1e-12) / (inh_b12 + 1e-12));
            CHECK(t_a3 > -3.0 && t_b8 < -20.0 && t_b12 < -20.0,
                  "per-band thresh lo=-45/hi=-6 dBFS: only the low band "
                  "excites (A 3 kHz %+.2f dB, B 8 kHz %+.1f dB, 12 kHz "
                  "%+.1f dB vs inherit)", t_a3, t_b8, t_b12);
            free(r_pt);

            pt.lo_thresh = -6.0f; pt.hi_thresh = -45.0f;
            r_pt = render_two(&pt, 0.10, 0.10, total, 0);
            double u_a2 = 20.0 * log10((two_amp(r_pt, 2000.0) + 1e-12) /
                                       (two_amp(r_inh, 2000.0) + 1e-12));
            double u_a3 = 20.0 * log10((two_amp(r_pt, 3000.0) + 1e-12) / (inh_a3 + 1e-12));
            double u_b8 = 20.0 * log10((two_amp(r_pt, 8000.0) + 1e-12) / (inh_b8 + 1e-12));
            CHECK(u_b8 > -3.0 && u_a3 < -10.0 && u_a2 < -20.0,
                  "per-band thresh lo=-6/hi=-45 dBFS (swap): only the high "
                  "band excites (B 8 kHz %+.2f dB, A 3 kHz %+.1f dB, "
                  "2 kHz %+.1f dB vs inherit)", u_b8, u_a3, u_a2);
            free(r_pt);
        }

        /* bands = 1: the overrides are unused, single band keeps the
         * shared drive/thresh exactly */
        {
            HxPreset p1a = pb, p1b = pb;
            p1a.bands = 1;
            p1b.bands = 1;
            p1b.lo_drive = 30.0f; p1b.hi_drive = 0.0f;
            p1b.lo_thresh = 0.0f; p1b.hi_thresh = -60.0f;
            float *r_1a = render_two(&p1a, 0.10, 0.10, total, 0);
            float *r_1b = render_two(&p1b, 0.10, 0.10, total, 0);
            int diff = 0;
            for (int i = 0; i < 2 * total; ++i) if (r_1a[i] != r_1b[i]) ++diff;
            CHECK(diff == 0,
                  "per-band overrides are unused with bands=1 (%d differing "
                  "samples)", diff);
            free(r_1a); free(r_1b);
        }

        /* clamps and the sentinel: ordinary out-of-range values clamp like
         * drive/thresh; the sentinel survives and is the default */
        {
            HxPreset c = pb;
            c.lo_drive = 99.0f; c.hi_drive = -5.0f;
            c.lo_thresh = 10.0f; c.hi_thresh = -90.0f;
            hx_preset_clamp(&c);
            double ld_hi = c.lo_drive, hd_lo = c.hi_drive;
            double lt_hi = c.lo_thresh, ht_lo = c.hi_thresh;
            c.lo_drive = HX_DRIVE_INHERIT; c.hi_drive = HX_DRIVE_INHERIT;
            c.lo_thresh = HX_THRESH_INHERIT; c.hi_thresh = HX_THRESH_INHERIT;
            hx_preset_clamp(&c);
            HxPreset def;
            hx_preset_default(&def);
            CHECK(ld_hi == 30.0 && hd_lo == 0.0 && lt_hi == 0.0 && ht_lo == -60.0 &&
                  c.lo_drive == HX_DRIVE_INHERIT && c.hi_drive == HX_DRIVE_INHERIT &&
                  c.lo_thresh == HX_THRESH_INHERIT &&
                  c.hi_thresh == HX_THRESH_INHERIT &&
                  def.lo_drive == HX_DRIVE_INHERIT &&
                  def.hi_drive == HX_DRIVE_INHERIT &&
                  def.lo_thresh == HX_THRESH_INHERIT &&
                  def.hi_thresh == HX_THRESH_INHERIT,
                  "per-band clamp (drive 99/-5 -> %.1f/%.1f dB, thresh "
                  "10/-90 -> %.1f/%.1f dB) and sentinel preserved/default",
                  ld_hi, hd_lo, lt_hi, ht_lo);
        }

        /* preset round-trip (number and inherit) + print, and an old file
         * without the keys loading inherit and rendering as inherit */
        {
            HxPreset p = pb;
            p.lo_drive = 24.5f; p.hi_drive = HX_DRIVE_INHERIT;
            p.lo_thresh = -30.0f; p.hi_thresh = -12.0f;
            const char *path = "exc_harness_pb_rt.exc";
            CHECK(hx_preset_save_file(path, &p) == 0, "per-band preset saves");
            HxPreset got;
            char err[256] = "";
            int rc = hx_preset_parse_file(path, &got, err, sizeof(err));
            CHECK(rc == 0 && fabsf(got.lo_drive - 24.5f) < 0.01f &&
                  got.hi_drive == HX_DRIVE_INHERIT &&
                  fabsf(got.lo_thresh + 30.0f) < 0.06f &&
                  fabsf(got.hi_thresh + 12.0f) < 0.06f,
                  "per-band preset round-trip (lo_drive %.2f, hi_drive "
                  "inherit, lo_thresh %.1f, hi_thresh %.1f dB)",
                  (double)got.lo_drive, (double)got.lo_thresh,
                  (double)got.hi_thresh);
            remove(path);

            g_print_buf[0] = 0; g_print_len = 0;
            hx_preset_print(&p, collect_line, NULL);
            CHECK(strstr(g_print_buf, "lo_drive = 24.50\n") &&
                  strstr(g_print_buf, "hi_drive = inherit\n") &&
                  strstr(g_print_buf, "lo_thresh = -30.0\n") &&
                  strstr(g_print_buf, "hi_thresh = -12.0\n"),
                  "per-band keys print (numbers and inherit)");

            const char *pa = "exc_harness_pb_old.exc";
            const char *head =
                "mode = mix1\nmeter = out\ninput = 0.00\nax_mix = 10.00\n"
                "output = 0.00\nnoise = 0.00\nmains = off\nhp = 800.0\n"
                "drive = 18.00\nbias = 0.350\nthresh = -42.0\nphase = 1250.0\n"
                "oversample = 4\nbands = 2\nsplit = 2500.0\nhi_mix = 10.00\n";
            FILE *fa = fopen(pa, "w");
            CHECK(fa != NULL, "per-band old preset file written");
            if (fa) { fputs(head, fa); fclose(fa); }
            HxPreset qa;
            err[0] = 0;
            int ra = hx_preset_parse_file(pa, &qa, err, sizeof(err));
            float *ro = ra == 0 ? render_two(&qa, 0.10, 0.10, total, 0) : NULL;
            int odiff = -1;
            if (ro) {
                odiff = 0;
                for (int i = 0; i < 2 * total; ++i) if (ro[i] != r_inh[i]) ++odiff;
                free(ro);
            }
            CHECK(ra == 0 && qa.lo_drive == HX_DRIVE_INHERIT &&
                  qa.hi_drive == HX_DRIVE_INHERIT &&
                  qa.lo_thresh == HX_THRESH_INHERIT &&
                  qa.hi_thresh == HX_THRESH_INHERIT && odiff == 0,
                  "per-band old preset loads inherit and renders exactly "
                  "as inherit (%d differing samples)", odiff);
            remove(pa);
        }

        /* coexistence: stereo=ms + linear_phase + bands=2 with extreme
         * per-band values, every mode finite and bounded */
        {
            int bad = 0;
            double peak = 0.0;
            int modes[4] = {HX_MODE_BP, HX_MODE_MIX1, HX_MODE_MIX2, HX_MODE_AX};
            for (int k = 0; k < 4; ++k) {
                HxPreset ex = pb;
                ex.mode = modes[k];
                ex.stereo = HX_STEREO_MS;
                ex.linear_phase = 1;
                ex.drive_db = 36.0f;
                ex.lo_drive = 30.0f; ex.hi_drive = 0.0f;
                ex.lo_thresh = -60.0f; ex.hi_thresh = 0.0f;
                ex.bias = 0.8f;
                ex.input_db = 18.0f;
                ex.output_db = 18.0f;
                ex.noise = 10.0f;
                ex.mains_hz = 60;
                ex.bb = 10.0f;
                float *eb = render_two(&ex, 0.10, 0.10, total, 0);
                for (int i = 0; i < 2 * total; ++i) {
                    if (!isfinite(eb[i])) ++bad;
                    if (fabs(eb[i]) > peak) peak = fabs(eb[i]);
                }
                free(eb);
            }
            CHECK(bad == 0 && peak < 100.0,
                  "per-band extreme (MS + linear_phase + bands=2, lo/hi "
                  "drive 30/0 dB, thresh -60/0 dBFS, all modes) stays "
                  "finite and bounded (peak %.1f, bad %d)", peak, bad);
        }

        /* chunk size does not change the render with overrides set */
        {
            HxPreset pc = pb;
            pc.lo_drive = 30.0f; pc.hi_drive = 6.0f;
            pc.lo_thresh = -30.0f; pc.hi_thresh = -50.0f;
            float *ref = render_two(&pc, 0.10, 0.10, total, 0);
            float *c512 = render_two(&pc, 0.10, 0.10, total, 512);
            int diff = 0;
            for (int i = 0; i < 2 * total; ++i) if (ref[i] != c512[i]) ++diff;
            CHECK(diff == 0,
                  "per-band chunk-size invariance (512-frame chunks vs "
                  "whole buffer: %d differing samples)", diff);
            free(ref); free(c512);
        }
        free(r_inh);
    }

    /* ---- three-band (bands = 3) split exciter ----
     * Probe: A 1000 Hz, B 4200 Hz, C 9000 Hz, each 0.07 peak, split
     * 2500 Hz, split2 6000 Hz, MIX1, input/output 0 dB, noise/hum off,
     * drive 18 dB (all three per-band gates fully open at the default
     * thresh -42 dB), oversampling 4x, 48 kHz, 1 s renders measured over
     * the settled second half. Harmonics: A3 3 kHz, B 8.4/12.6 kHz,
     * C2 18 kHz. The bands = 3 tree is low = LP4(split), mid =
     * LP4(split2)(HP4(split)), high = HP4(split2)(HP4(split)). */
    {
        HxPreset tb3 = base;
        tb3.mode = HX_MODE_MIX1;
        tb3.ax_mix = 10.0f;
        tb3.mid_mix = 10.0f;
        tb3.hi_mix = 10.0f;
        tb3.bands = 3;
        tb3.split_hz = 2500.0f;
        tb3.split2_hz = 6000.0f;
        tb3.input_db = 0.0f;
        tb3.output_db = 0.0f;
        tb3.noise = 0.0f;
        tb3.mains_hz = 0;
        tb3.drive_db = 18.0f;
        tb3.thresh_db = -42.0f;
        tb3.bb = 0.0f;
        tb3.stereo = HX_STEREO_LR;
        tb3.linear_phase = 0;
        const int total = 48000;

        HxPreset p_b1 = tb3; p_b1.bands = 1;
        HxPreset p_b2 = tb3; p_b2.bands = 2;
        float *r_b1 = render_three(&p_b1, 0.07, 0.07, 0.07, total, 0);
        float *r_b2 = render_three(&p_b2, 0.07, 0.07, 0.07, total, 0);
        float *r_b3 = render_three(&tb3, 0.07, 0.07, 0.07, total, 0);
        double a3_1 = two_amp(r_b1, 3000.0), a3_2 = two_amp(r_b2, 3000.0);
        double a3_3 = two_amp(r_b3, 3000.0);
        double b84_1 = two_amp(r_b1, 8400.0), b84_2 = two_amp(r_b2, 8400.0);
        double b84_3 = two_amp(r_b3, 8400.0);
        double b126_3 = two_amp(r_b3, 12600.0);
        double c18_1 = two_amp(r_b1, 18000.0), c18_2 = two_amp(r_b2, 18000.0);
        double c18_3 = two_amp(r_b3, 18000.0);
        int d31 = 0, d32 = 0, d21 = 0;
        for (int i = 0; i < 2 * total; ++i) {
            if (r_b3[i] != r_b1[i]) ++d31;
            if (r_b3[i] != r_b2[i]) ++d32;
            if (r_b2[i] != r_b1[i]) ++d21;
        }
        CHECK(d31 > 0 && d32 > 0 && d21 > 0 &&
              b84_3 > b84_2 * 1.05 && c18_3 > c18_2 * 1.05,
              "three-band differs from bands=2 and bands=1 (diffs %d/%d/%d "
              "samples; A3 %.5f vs %.5f/%.5f, B8.4k %.5f vs %.5f/%.5f, "
              "C18k %.5f vs %.5f/%.5f for bands 3/2/1)",
              d31, d32, d21, a3_3, a3_2, a3_1, b84_3, b84_2, b84_1,
              c18_3, c18_2, c18_1);
        CHECK(a3_3 > 0.0005 && b84_3 > 0.002 && b126_3 > 0.0004 && c18_3 > 0.002,
              "three-band ax=mid=hi=10 excites all three bands at once "
              "(A3 %.5f, B8.4k %.5f, B12.6k %.5f, C18k %.5f)",
              a3_3, b84_3, b126_3, c18_3);

        /* amount isolation: zeroing one band's mix suppresses only that
         * band's harmonics (the other bands' lines stay within 3 dB) */
        {
            HxPreset q = tb3; q.hi_mix = 0.0f;
            float *r = render_three(&q, 0.07, 0.07, 0.07, total, 0);
            double dc = 20.0 * log10((two_amp(r, 18000.0) + 1e-12) / (c18_3 + 1e-12));
            double db8 = 20.0 * log10((two_amp(r, 8400.0) + 1e-12) / (b84_3 + 1e-12));
            double da3 = 20.0 * log10((two_amp(r, 3000.0) + 1e-12) / (a3_3 + 1e-12));
            CHECK(dc < -20.0 && db8 > -3.0 && da3 > -3.0,
                  "three-band hi_mix=0 suppresses C harmonics (18 kHz %+.1f dB "
                  "vs all=10) while A/B stay (A3 %+.2f dB, B8.4k %+.2f dB)",
                  dc, da3, db8);
            free(r);
        }
        {
            HxPreset q = tb3; q.mid_mix = 0.0f;
            float *r = render_three(&q, 0.07, 0.07, 0.07, total, 0);
            double db8 = 20.0 * log10((two_amp(r, 8400.0) + 1e-12) / (b84_3 + 1e-12));
            double db12 = 20.0 * log10((two_amp(r, 12600.0) + 1e-12) / (b126_3 + 1e-12));
            double da3 = 20.0 * log10((two_amp(r, 3000.0) + 1e-12) / (a3_3 + 1e-12));
            double dc = 20.0 * log10((two_amp(r, 18000.0) + 1e-12) / (c18_3 + 1e-12));
            CHECK(db8 < -20.0 && db12 < -20.0 && da3 > -3.0 && dc > -3.0,
                  "three-band mid_mix=0 suppresses B harmonics (8.4 kHz %+.1f dB, "
                  "12.6 kHz %+.1f dB vs all=10) while A/C stay (A3 %+.2f dB, "
                  "C18k %+.2f dB)", db8, db12, da3, dc);
            free(r);
        }
        {
            HxPreset q = tb3; q.ax_mix = 0.0f;
            float *r = render_three(&q, 0.07, 0.07, 0.07, total, 0);
            double da3 = 20.0 * log10((two_amp(r, 3000.0) + 1e-12) / (a3_3 + 1e-12));
            double da2 = 20.0 * log10((two_amp(r, 2000.0) + 1e-12) /
                                       (two_amp(r_b3, 2000.0) + 1e-12));
            double db8 = 20.0 * log10((two_amp(r, 8400.0) + 1e-12) / (b84_3 + 1e-12));
            double dc = 20.0 * log10((two_amp(r, 18000.0) + 1e-12) / (c18_3 + 1e-12));
            CHECK(da3 < -20.0 && da2 < -20.0 && db8 > -3.0 && dc > -3.0,
                  "three-band ax_mix=0 suppresses A harmonics (3 kHz %+.1f dB, "
                  "2 kHz %+.1f dB vs all=10) while B/C stay (B8.4k %+.2f dB, "
                  "C18k %+.2f dB)", da3, da2, db8, dc);
            free(r);
        }

        /* per-band drive: mid_drive 30 vs 0 (shared drive 18 dB) moves
         * only the mid band's harmonics */
        {
            HxPreset q30 = tb3; q30.mid_drive = 30.0f;
            HxPreset q0 = tb3; q0.mid_drive = 0.0f;
            float *r30 = render_three(&q30, 0.07, 0.07, 0.07, total, 0);
            float *r0 = render_three(&q0, 0.07, 0.07, 0.07, total, 0);
            double db84 = 20.0 * log10((two_amp(r30, 8400.0) + 1e-12) /
                                       (two_amp(r0, 8400.0) + 1e-12));
            double db126 = 20.0 * log10((two_amp(r30, 12600.0) + 1e-12) /
                                        (two_amp(r0, 12600.0) + 1e-12));
            double da3 = 20.0 * log10((two_amp(r30, 3000.0) + 1e-12) /
                                      (two_amp(r0, 3000.0) + 1e-12));
            double dc18 = 20.0 * log10((two_amp(r30, 18000.0) + 1e-12) /
                                       (two_amp(r0, 18000.0) + 1e-12));
            CHECK(db84 > 10.0 && db126 > 20.0 && fabs(da3) < 3.0 && fabs(dc18) < 3.0,
                  "three-band mid_drive 30 vs 0: B harmonics move strongly "
                  "(8.4 kHz %+.1f dB, 12.6 kHz %+.1f dB) while A/C do not "
                  "(A3 %+.2f dB, C18k %+.2f dB)", db84, db126, da3, dc18);
            free(r30); free(r0);
        }

        /* per-band threshold: -6 dBFS on a band keeps its gate shut at
         * these levels while -45 dBFS opens it; only the selected band
         * excites, and swapping the open band swaps the excitation */
        {
            HxPreset q = tb3;
            q.lo_thresh = -6.0f; q.hi_thresh = -6.0f; q.mid_thresh = -45.0f;
            float *r = render_three(&q, 0.07, 0.07, 0.07, total, 0);
            double db8 = 20.0 * log10((two_amp(r, 8400.0) + 1e-12) / (b84_3 + 1e-12));
            double da3 = 20.0 * log10((two_amp(r, 3000.0) + 1e-12) / (a3_3 + 1e-12));
            double dc = 20.0 * log10((two_amp(r, 18000.0) + 1e-12) / (c18_3 + 1e-12));
            CHECK(db8 > -3.0 && da3 < -20.0 && dc < -20.0,
                  "three-band thresh mid-only (lo/hi -6, mid -45 dBFS): only "
                  "the mid band excites (B8.4k %+.2f dB, A3 %+.1f dB, C18k "
                  "%+.1f dB vs all-inherit)", db8, da3, dc);
            free(r);

            q.lo_thresh = -45.0f; q.hi_thresh = -6.0f; q.mid_thresh = -6.0f;
            r = render_three(&q, 0.07, 0.07, 0.07, total, 0);
            double la3 = 20.0 * log10((two_amp(r, 3000.0) + 1e-12) / (a3_3 + 1e-12));
            double lb8 = 20.0 * log10((two_amp(r, 8400.0) + 1e-12) / (b84_3 + 1e-12));
            double lc = 20.0 * log10((two_amp(r, 18000.0) + 1e-12) / (c18_3 + 1e-12));
            CHECK(la3 > -3.0 && lb8 < -20.0 && lc < -20.0,
                  "three-band thresh low-only (swap): only the low band "
                  "excites (A3 %+.2f dB, B8.4k %+.1f dB, C18k %+.1f dB vs "
                  "all-inherit)", la3, lb8, lc);
            free(r);

            q.lo_thresh = -6.0f; q.hi_thresh = -45.0f; q.mid_thresh = -6.0f;
            r = render_three(&q, 0.07, 0.07, 0.07, total, 0);
            double ha3 = 20.0 * log10((two_amp(r, 3000.0) + 1e-12) / (a3_3 + 1e-12));
            double hb8 = 20.0 * log10((two_amp(r, 8400.0) + 1e-12) / (b84_3 + 1e-12));
            double hc = 20.0 * log10((two_amp(r, 18000.0) + 1e-12) / (c18_3 + 1e-12));
            CHECK(hc > -3.0 && ha3 < -20.0 && hb8 < -10.0,
                  "three-band thresh high-only (swap): only the high band "
                  "excites (C18k %+.2f dB, A3 %+.1f dB, B8.4k %+.1f dB vs "
                  "all-inherit)", hc, ha3, hb8);
            free(r);
        }

        /* inherit: mid numbers equal to the shared drive/thresh render
         * bit-identically to inherit, and lo=mid=hi=24 dB renders
         * bit-identically to shared drive=24 dB */
        {
            HxPreset q = tb3;
            q.mid_drive = 18.0f; q.mid_thresh = -42.0f;
            float *r = render_three(&q, 0.07, 0.07, 0.07, total, 0);
            int diff = 0;
            for (int i = 0; i < 2 * total; ++i) if (r[i] != r_b3[i]) ++diff;
            CHECK(diff == 0,
                  "three-band mid inherit == mid_drive/thresh numbers equal "
                  "to drive/thresh (18 dB/-42 dB: %d differing samples)", diff);
            free(r);

            HxPreset qa = tb3, qb = tb3;
            qa.drive_db = 24.0f;
            qb.lo_drive = 24.0f; qb.mid_drive = 24.0f; qb.hi_drive = 24.0f;
            float *ra = render_three(&qa, 0.07, 0.07, 0.07, total, 0);
            float *rb2 = render_three(&qb, 0.07, 0.07, 0.07, total, 0);
            diff = 0;
            for (int i = 0; i < 2 * total; ++i) if (ra[i] != rb2[i]) ++diff;
            CHECK(diff == 0,
                  "three-band lo=mid=hi=24 dB == shared drive=24 dB "
                  "(%d differing samples)", diff);
            free(ra); free(rb2);
        }

        /* AX sums all three bands unweighted (mixes ignored bit-for-bit);
         * BP is the unchanged dry-only path (identical to bands=1) */
        {
            HxPreset ax0 = tb3, ax10 = tb3;
            ax0.mode = ax10.mode = HX_MODE_AX;
            ax0.ax_mix = ax0.mid_mix = ax0.hi_mix = 0.0f;
            ax10.ax_mix = ax10.mid_mix = ax10.hi_mix = 10.0f;
            float *xa = render_three(&ax0, 0.07, 0.07, 0.07, total, 0);
            float *xb = render_three(&ax10, 0.07, 0.07, 0.07, total, 0);
            int xdiff = 0;
            for (int i = 0; i < 2 * total; ++i) if (xa[i] != xb[i]) ++xdiff;
            CHECK(xdiff == 0 && two_amp(xa, 3000.0) > 0.0005 &&
                  two_amp(xa, 8400.0) > 0.002 && two_amp(xa, 18000.0) > 0.002,
                  "three-band AX ignores ax/mid/hi mixes and sums all bands "
                  "(%d differing samples, A3 %.5f, B8.4k %.5f, C18k %.5f)",
                  xdiff, two_amp(xa, 3000.0), two_amp(xa, 8400.0),
                  two_amp(xa, 18000.0));
            free(xa); free(xb);

            HxPreset bp1 = tb3, bp3 = tb3;
            bp1.mode = bp3.mode = HX_MODE_BP;
            bp1.bands = 1; bp3.bands = 3;
            float *r1 = render_three(&bp1, 0.07, 0.07, 0.07, total, 0);
            float *r3 = render_three(&bp3, 0.07, 0.07, 0.07, total, 0);
            int bdiff = 0;
            for (int i = 0; i < 2 * total; ++i) if (r1[i] != r3[i]) ++bdiff;
            CHECK(bdiff == 0,
                  "three-band BP is unchanged (dry-only, identical to "
                  "bands=1: %d differing samples)", bdiff);
            free(r1); free(r3);
        }

        /* MIX2 form, reconstructed sample-by-sample: with all mixes at 10
         * the AX render is exactly the wet the MIX2 allpass sees, the
         * all-zero-mix MIX1 render is exactly dry_d, so MIX2 must equal
         * dry_d + 0.45*AP[wet] with the engine's own allpass coefficients */
        {
            HxPreset pm2 = tb3; pm2.mode = HX_MODE_MIX2;
            HxPreset pdry = tb3; pdry.ax_mix = pdry.mid_mix = pdry.hi_mix = 0.0f;
            HxPreset pax = tb3; pax.mode = HX_MODE_AX;
            float *rm2 = render_three(&pm2, 0.07, 0.07, 0.07, total, 0);
            float *rd = render_three(&pdry, 0.07, 0.07, 0.07, total, 0);
            float *rw = render_three(&pax, 0.07, 0.07, 0.07, total, 0);
            HxState sap;
            hx_init(&sap, FS, 2);
            hx_apply(&sap, &pm2);
            HxBqC apc = sap.ap_c;
            double z1 = 0.0, z2 = 0.0, mx = 0.0;
            for (int i = 0; i < total; ++i) {
                double x = (double)rw[2 * i];
                double y = apc.b0 * x + z1;
                z1 = apc.b1 * x - apc.a1 * y + z2;
                z2 = apc.b2 * x - apc.a2 * y;
                float pred = rd[2 * i] + 0.45f * (float)y;
                double d = fabs((double)pred - (double)rm2[2 * i]);
                if (d > mx) mx = d;
            }
            CHECK(mx < 1e-5,
                  "three-band MIX2 is dry + 0.45*AP[weighted wet] (reconstructed "
                  "from the AX wet and the all-zero-mix dry: max diff %.2e)", mx);
            free(rm2); free(rd); free(rw);
        }

        /* linear nested sum: each crossover pair is an allpass, but the
         * three-band sum is not flat between the crossovers (small-signal
         * AX, gates shut): at 4 kHz it dips about 1.6 dB below the
         * single-band magnitude, at 1 kHz it matches */
        {
            HxPreset lin1 = tb3, lin3 = tb3;
            lin1.mode = lin3.mode = HX_MODE_AX;
            lin1.bands = 1; lin3.bands = 3;
            double g1_4k = measure_gain_db(&lin1, 4000.0, 0.002, 0.3, 0.5);
            double g3_4k = measure_gain_db(&lin3, 4000.0, 0.002, 0.3, 0.5);
            double g1_1k = measure_gain_db(&lin1, 1000.0, 0.002, 0.5, 0.5);
            double g3_1k = measure_gain_db(&lin3, 1000.0, 0.002, 0.5, 0.5);
            CHECK(fabs((g3_4k - g1_4k) + 1.63) < 0.3 && fabs(g3_1k - g1_1k) < 0.1,
                  "three-band linear sum dips between crossovers, not an "
                  "allpass (AX 4 kHz: bands=3 %+.2f dB vs bands=1 %+.2f dB; "
                  "1 kHz: %+.2f vs %+.2f dB)", g3_4k, g1_4k, g3_1k, g1_1k);
        }

        /* clamps: bands outside 1..3 -> 1; split2 500..10000 with the
         * ordering rule split2 <= split -> min(10000, 2*split); mid_mix
         * 0..10; mid_drive/mid_thresh like drive/thresh, sentinel kept */
        {
            HxPreset c = tb3;
            c.bands = 0; hx_preset_clamp(&c); int b0 = c.bands;
            c.bands = 4; hx_preset_clamp(&c); int b4 = c.bands;
            c.bands = 3; hx_preset_clamp(&c); int b3ok = c.bands;
            c.split_hz = 2500.0f; c.split2_hz = 100.0f; hx_preset_clamp(&c);
            double s2_lo = c.split2_hz;
            c.split2_hz = 99999.0f; hx_preset_clamp(&c);
            double s2_hi = c.split2_hz;
            c.split2_hz = 2000.0f; hx_preset_clamp(&c);
            double s2_ord = c.split2_hz;
            c.split_hz = 6000.0f; c.split2_hz = 6000.0f; hx_preset_clamp(&c);
            double s2_eq = c.split2_hz;
            c.split_hz = 2500.0f; c.split2_hz = 6000.0f; hx_preset_clamp(&c);
            double s2_ok = c.split2_hz;
            CHECK(b0 == 1 && b4 == 1 && b3ok == 3 && s2_lo == 5000.0 &&
                  s2_hi == 10000.0 && s2_ord == 5000.0 && s2_eq == 10000.0 &&
                  s2_ok == 6000.0,
                  "three-band clamp (bands 0/4 -> %d/%d, 3 -> %d; split2 "
                  "100 -> %.0f Hz via the ordering rule, 99999 -> %.0f, "
                  "2000 -> %.0f, split=split2=6000 -> %.0f, 6000 kept %.0f)",
                  b0, b4, b3ok, s2_lo, s2_hi, s2_ord, s2_eq, s2_ok);

            c.mid_mix = 99.0f; c.mid_drive = 99.0f; c.mid_thresh = 10.0f;
            hx_preset_clamp(&c);
            double mm_hi = c.mid_mix, md_hi = c.mid_drive, mt_hi = c.mid_thresh;
            c.mid_mix = -1.0f; c.mid_drive = -5.0f; c.mid_thresh = -90.0f;
            hx_preset_clamp(&c);
            double mm_lo = c.mid_mix, md_lo = c.mid_drive, mt_lo = c.mid_thresh;
            c.mid_drive = HX_DRIVE_INHERIT; c.mid_thresh = HX_THRESH_INHERIT;
            hx_preset_clamp(&c);
            HxPreset def;
            hx_preset_default(&def);
            CHECK(mm_hi == 10.0 && mm_lo == 0.0 && md_hi == 30.0 && md_lo == 0.0 &&
                  mt_hi == 0.0 && mt_lo == -60.0 &&
                  c.mid_drive == HX_DRIVE_INHERIT &&
                  c.mid_thresh == HX_THRESH_INHERIT &&
                  def.bands == 1 && def.split2_hz == 6000.0f && def.mid_mix == 5.0f &&
                  def.mid_drive == HX_DRIVE_INHERIT &&
                  def.mid_thresh == HX_THRESH_INHERIT,
                  "three-band mid clamp (mid_mix 99/-1 -> %.1f/%.1f, mid_drive "
                  "99/-5 -> %.1f/%.1f dB, mid_thresh 10/-90 -> %.1f/%.1f dB), "
                  "sentinel preserved, defaults split2 %.0f/mid_mix %.1f/inherit",
                  mm_hi, mm_lo, md_hi, md_lo, mt_hi, mt_lo,
                  (double)def.split2_hz, (double)def.mid_mix);
        }

        /* preset round-trip incl. print, the split_hi alias, and old
         * files without the new keys (bands=1 defaults, and a bands=2
         * file rendering exactly as the bands=2 reference) */
        {
            HxPreset p = tb3;
            p.split2_hz = 6500.0f; p.mid_mix = 7.5f;
            p.mid_drive = 24.5f; p.mid_thresh = -30.0f;
            const char *path = "exc_harness_3b_rt.exc";
            CHECK(hx_preset_save_file(path, &p) == 0, "three-band preset saves");
            HxPreset got;
            char err[256] = "";
            int rc = hx_preset_parse_file(path, &got, err, sizeof(err));
            CHECK(rc == 0 && got.bands == 3 && fabsf(got.split2_hz - 6500.0f) < 0.06f &&
                  fabsf(got.mid_mix - 7.5f) < 0.01f &&
                  fabsf(got.mid_drive - 24.5f) < 0.01f &&
                  fabsf(got.mid_thresh + 30.0f) < 0.06f,
                  "three-band preset round-trip (bands %d, split2 %.1f Hz, "
                  "mid_mix %.2f, mid_drive %.2f, mid_thresh %.1f dB)",
                  got.bands, (double)got.split2_hz, (double)got.mid_mix,
                  (double)got.mid_drive, (double)got.mid_thresh);
            remove(path);

            g_print_buf[0] = 0; g_print_len = 0;
            hx_preset_print(&p, collect_line, NULL);
            CHECK(strstr(g_print_buf, "bands = 3\n") &&
                  strstr(g_print_buf, "split2 = 6500.0\n") &&
                  strstr(g_print_buf, "mid_mix = 7.50\n") &&
                  strstr(g_print_buf, "mid_drive = 24.50\n") &&
                  strstr(g_print_buf, "mid_thresh = -30.0\n"),
                  "three-band keys print (bands/split2/mid_mix/mid_drive/mid_thresh)");

            const char *pa = "exc_harness_3b_old.exc", *pb = "exc_harness_3b_alias.exc",
                       *pc = "exc_harness_3b_old2.exc";
            const char *head =
                "mode = mix1\nmeter = out\ninput = 0.00\nax_mix = 10.00\n"
                "output = 0.00\nnoise = 0.00\nmains = off\nhp = 800.0\n"
                "drive = 18.00\nbias = 0.350\nthresh = -42.0\nphase = 1250.0\n"
                "oversample = 4\n";
            FILE *fa = fopen(pa, "w"), *fb = fopen(pb, "w"), *fc = fopen(pc, "w");
            CHECK(fa && fb && fc, "three-band old/alias preset files written");
            if (fa && fb && fc) {
                fputs(head, fa);
                fputs(head, fb);
                fputs("bands = 3\nsplit = 2500.0\nsplit_hi = 7000.0\n", fb);
                fputs(head, fc);
                fputs("bands = 2\nsplit = 2500.0\nhi_mix = 10.00\n", fc);
            }
            if (fa) fclose(fa);
            if (fb) fclose(fb);
            if (fc) fclose(fc);
            HxPreset qa, qb, qc;
            err[0] = 0;
            int ra = hx_preset_parse_file(pa, &qa, err, sizeof(err));
            int rb = hx_preset_parse_file(pb, &qb, err, sizeof(err));
            int rcc = hx_preset_parse_file(pc, &qc, err, sizeof(err));
            CHECK(ra == 0 && qa.bands == 1 && qa.split2_hz == 6000.0f &&
                  qa.mid_mix == 5.0f && qa.mid_drive == HX_DRIVE_INHERIT &&
                  qa.mid_thresh == HX_THRESH_INHERIT &&
                  rb == 0 && qb.bands == 3 && fabsf(qb.split2_hz - 7000.0f) < 0.06f &&
                  rcc == 0 && qc.bands == 2 && qc.split2_hz == 6000.0f,
                  "three-band old preset loads bands=1 + new-key defaults and "
                  "split_hi alias parses (bands %d/%d/%d)", qa.bands, qb.bands,
                  qc.bands);
            float *ro = render_three(&qa, 0.07, 0.07, 0.07, total, 0);
            int odiff = 0;
            for (int i = 0; i < 2 * total; ++i) if (ro[i] != r_b1[i]) ++odiff;
            CHECK(odiff == 0,
                  "three-band old preset renders exactly as bands=1 "
                  "(%d differing samples)", odiff);
            free(ro);
            float *ro2 = render_three(&qc, 0.07, 0.07, 0.07, total, 0);
            odiff = 0;
            for (int i = 0; i < 2 * total; ++i) if (ro2[i] != r_b2[i]) ++odiff;
            CHECK(odiff == 0,
                  "old bands=2 preset (no new keys) renders exactly as the "
                  "bands=2 reference (%d differing samples)", odiff);
            free(ro2);
            remove(pa); remove(pb); remove(pc);
        }

        /* coexistence/extreme: stereo=ms + linear_phase + noise/hum/bb
         * with bands=3 at maximum drive, every mode finite and bounded */
        {
            int bad = 0;
            double peak = 0.0;
            int modes[4] = {HX_MODE_BP, HX_MODE_MIX1, HX_MODE_MIX2, HX_MODE_AX};
            for (int k = 0; k < 4; ++k) {
                HxPreset ex = tb3;
                ex.mode = modes[k];
                ex.stereo = HX_STEREO_MS;
                ex.linear_phase = 1;
                ex.drive_db = 36.0f; /* clamps to the 30 dB preset maximum */
                ex.mid_drive = 30.0f;
                ex.lo_drive = 0.0f; ex.hi_drive = 30.0f;
                ex.lo_thresh = -60.0f; ex.mid_thresh = -60.0f; ex.hi_thresh = 0.0f;
                ex.bias = 0.8f;
                ex.input_db = 18.0f;
                ex.output_db = 18.0f;
                ex.noise = 10.0f;
                ex.mains_hz = 60;
                ex.bb = 10.0f;
                float *eb = render_three(&ex, 0.07, 0.07, 0.07, total, 0);
                for (int i = 0; i < 2 * total; ++i) {
                    if (!isfinite(eb[i])) ++bad;
                    if (fabs(eb[i]) > peak) peak = fabs(eb[i]);
                }
                free(eb);
            }
            CHECK(bad == 0 && peak < 100.0,
                  "three-band extreme (drive 36->30 dB clamped, in/out +18 dB, "
                  "MS + linear_phase + noise/hum + bb, mid_drive 30 dB, all "
                  "modes) stays finite and bounded (peak %.1f, bad %d)",
                  peak, bad);
        }

        /* chunk size does not change the render */
        {
            float *c512 = render_three(&tb3, 0.07, 0.07, 0.07, total, 512);
            float *c7 = render_three(&tb3, 0.07, 0.07, 0.07, total, 7);
            int d512 = 0, d7 = 0;
            for (int i = 0; i < 2 * total; ++i) {
                if (r_b3[i] != c512[i]) ++d512;
                if (r_b3[i] != c7[i]) ++d7;
            }
            CHECK(d512 == 0 && d7 == 0,
                  "three-band chunk-size invariance (512/7-frame chunks vs "
                  "whole buffer: %d/%d differing samples)", d512, d7);
            free(c512); free(c7);
        }
        free(r_b1); free(r_b2); free(r_b3);
    }

    /* ---- linear-phase (zero-phase FIR) exciter high-pass ----
     * Probe: AX mode, oversample 1x, thresh 0 dBFS with a 0.002-peak input
     * (the gate stays shut, g = 0), so the wet path is just the FIR band
     * delay plus the DC blocker (whose magnitude/phase are divided out
     * analytically below). Magnitude is checked two ways: engine sine
     * probes at 0.1/0.5/1/2/4 x fc, and the designed coefficients' DTFT
     * densely over 20 Hz..18 kHz (the coefficient DTFT avoids the float32
     * cancellation that measuring a -99 dB component at 20 Hz for a 6 kHz
     * corner through an impulse would hit). Phase/group delay come from
     * the coefficient DTFT plus an engine tone-phase measurement. */
    {
        HxPreset lpbase = base;
        lpbase.mode = HX_MODE_AX;
        lpbase.linear_phase = 1;
        lpbase.thresh_db = 0.0f;
        lpbase.oversample = 1;
        lpbase.noise = 0.0f;
        lpbase.mains_hz = 0;
        lpbase.bb = 0.0f;
        lpbase.input_db = 0.0f;
        lpbase.output_db = 0.0f;
        lpbase.stereo = HX_STEREO_LR;
        lpbase.bands = 1;

        const double fcs[3] = {200.0, 1000.0, 6000.0};
        const double gmult[5] = {0.1, 0.5, 1.0, 2.0, 4.0};
        for (int ci = 0; ci < 3; ++ci) {
            const double fc = fcs[ci];
            HxPreset p = lpbase;
            p.hp_hz = (float)fc;
            HxState st;
            hx_init(&st, FS, 2);
            hx_apply(&st, &p);

            double maxerr = 0.0, ferr = 0.0;
            for (int i = 0; i < 800; ++i) {
                double f = 20.0 * pow(18000.0 / 20.0, (double)i / 799.0);
                double e = fabs(20.0 * log10(fir_mag(&st, f) /
                                              lp_target_mag(f, fc)));
                if (e > maxerr) { maxerr = e; ferr = f; }
            }
            CHECK(maxerr <= 1.0,
                  "linear-phase magnitude matches |HP2| (fc %.0f: max "
                  "%.3f dB @ %.0f Hz over 20 Hz..18 kHz, coefficient DTFT)",
                  fc, maxerr, ferr);

            double atfc_db = 20.0 * log10(fir_mag(&st, fc) /
                                          lp_target_mag(fc, fc));
            CHECK(fabs(atfc_db) < 0.1,
                  "linear-phase -3 dB corner at fc %.0f (%.3f dB from the "
                  "Butterworth -3.01 dB, mag %.3f dB)",
                  fc, atfc_db, 20.0 * log10(fir_mag(&st, fc)));

            double sym = 0.0;
            for (int m = 0; m <= HX_FIR_D; ++m) {
                double d = fabs(st.fir_coef[HX_FIR_D - m] -
                                st.fir_coef[HX_FIR_D + m]);
                if (d > sym) sym = d;
            }
            CHECK(sym < 1e-12,
                  "linear-phase impulse response is symmetric around D=%d "
                  "(fc %.0f: max |c[D-m]-c[D+m]| %.2e)",
                  HX_FIR_D, fc, sym);

            double tmin = 1e18, tmax = -1e18;
            int nt = 0;
            const double dmult[8] = {0.1, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 10.0};
            for (int j = 0; j < 8; ++j) {
                double f = fc * dmult[j];
                if (f >= 18000.0) continue;
                double tau = fir_group_delay_centered(&st, f);
                if (tau < tmin) tmin = tau;
                if (tau > tmax) tmax = tau;
                nt++;
            }
            CHECK(nt >= 3 && (tmax - tmin) <= 1.0,
                  "linear-phase group delay is constant (fc %.0f: centred "
                  "variation %.2e samples over %d probes 0.1fc..10fc)",
                  fc, tmax - tmin, nt);

            /* engine sine probes through the AX linear path */
            double terr = 0.0;
            for (int j = 0; j < 5; ++j) {
                double f = fc * gmult[j];
                if (f >= 18000.0) continue;
                double got = measure_gain_db(&p, f, 0.002, f < 100.0 ? 1.0 : 0.3,
                                             f < 100.0 ? 1.0 : 0.5);
                double want = 20.0 * log10(lp_target_mag(f, fc) *
                                           dc_block_mag(f));
                double e = fabs(got - want);
                if (e > terr) terr = e;
            }
            CHECK(terr <= 1.0,
                  "linear-phase AX tone probes match |HP2| (fc %.0f: max "
                  "%.3f dB vs target incl. DC blocker at 0.1..4 x fc)", fc, terr);
        }

        /* contrast: the minimum-phase biquad's group delay varies, and the
         * engine tone phase at 2*fc (fc = 1000) is zero-phase (after the
         * FIR delay and DC-blocker phase) on vs a clear lead off */
        {
            HxPreset off = lpbase;
            off.linear_phase = 0;
            off.hp_hz = 1000.0f;
            HxState st;
            hx_init(&st, FS, 2);
            hx_apply(&st, &off);
            double tmin = 1e18, tmax = -1e18;
            const double dmult[8] = {0.1, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 10.0};
            for (int j = 0; j < 8; ++j) {
                double f = 1000.0 * dmult[j];
                double dphi = wrap_pi(bq_phase_at(&st.hpf_c, f + 0.5) -
                                      bq_phase_at(&st.hpf_c, f - 0.5));
                double tau = -dphi / (2.0 * M_PI * 1.0 / FS);
                if (tau < tmin) tmin = tau;
                if (tau > tmax) tmax = tau;
            }
            double ph2k = wrap_pi(bq_phase_at(&st.hpf_c, 2000.0));

            HxPreset pon = off, poff = off;
            pon.linear_phase = 1;
            double f = 2000.0;
            double w = 2.0 * M_PI * f / FS;
            double oncorr = wrap_pi(lp_tone_phase(&pon, f, 0.002) +
                                    w * HX_FIR_D - dc_block_phase(f));
            double offcorr = wrap_pi(lp_tone_phase(&poff, f, 0.002) -
                                     dc_block_phase(f));
            CHECK((tmax - tmin) > 5.0 && fabs(oncorr) < 0.05 && offcorr > 0.3,
                  "linear-phase zero phase vs min-phase (biquad group-delay "
                  "variation %.2f samples at fc 1000; tone phase at 2 kHz: "
                  "on %+.4f rad, off %+.4f rad -- the biquad lead at 2fc is "
                  "%.4f rad / %.1f deg, on-off diff %+.4f rad)",
                  tmax - tmin, oncorr, offcorr, ph2k, ph2k * 180.0 / M_PI,
                  wrap_pi(oncorr - offcorr));
        }

        /* latency: the dry alignment delay grows by exactly HX_FIR_D, the
         * band alignment does not, and the impulse centroid through the
         * dry path lands at oversampler + D */
        {
            HxPreset po = lpbase, pn = lpbase;
            po.mode = pn.mode = HX_MODE_MIX1;
            po.ax_mix = pn.ax_mix = 0.0f;
            po.oversample = pn.oversample = 4;
            pn.linear_phase = 1; po.linear_phase = 0;
            HxState so, sn;
            hx_init(&so, FS, 2); hx_apply(&so, &po);
            hx_init(&sn, FS, 2); hx_apply(&sn, &pn);
            int grow = sn.dry_lat_i - so.dry_lat_i;
            CHECK(grow == HX_FIR_D && sn.lat_i == so.lat_i &&
                  fabs(hx_total_latency(4, 1) - hx_total_latency(4, 0) -
                       (double)HX_FIR_D) < 1e-9,
                  "linear-phase latency growth is exactly D=%d (dry delay "
                  "%d -> %d samples, band delay %d unchanged, total %.1f -> "
                  "%.1f frames at 4x)",
                  HX_FIR_D, so.dry_lat_i, sn.dry_lat_i, so.lat_i,
                  hx_total_latency(4, 0), hx_total_latency(4, 1));

            int total = 4096;
            float *buf = (float *)calloc((size_t)total * 2, sizeof(float));
            buf[0] = buf[1] = 1.0f;
            hx_process(&sn, buf, total);
            double e = 0.0, moment = 0.0;
            for (int i = 0; i < total; ++i) {
                double v = buf[2 * i];
                e += v * v;
                moment += v * v * i;
            }
            double centroid = e > 0 ? moment / e : -1;
            CHECK(fabs(centroid - hx_total_latency(4, 1)) < 0.6,
                  "linear-phase dry-path latency centroid %.2f, expected "
                  "%.2f (54.5 oversampler + %d FIR)",
                  centroid, hx_total_latency(4, 1), HX_FIR_D);
            free(buf);

            int rates[3] = {44100, 48000, 96000};
            int ok = 1;
            double ms[3];
            for (int i = 0; i < 3; ++i) {
                HxState sr;
                hx_init(&sr, rates[i], 2);
                hx_apply(&sr, &pn);
                ms[i] = hx_total_latency(4, 1) * 1000.0 / rates[i];
                if (sr.dry_lat_i != HX_FIR_D + 54) ok = 0;
            }
            CHECK(ok,
                  "linear-phase total latency 566.5 frames at 4x = %.2f ms "
                  "@44.1k / %.2f ms @48k / %.2f ms @96k (dry delay grows "
                  "by %d at every rate)",
                  ms[0], ms[1], ms[2], HX_FIR_D);
        }

        /* dry/wet alignment: MIX1 at AX MIX 10, gate shut, 4 kHz -- dry and
         * wet in phase sum to ~+6 dB; a D-sample misalignment would comb */
        {
            HxPreset p = lpbase;
            p.mode = HX_MODE_MIX1;
            p.ax_mix = 10.0f;
            p.hp_hz = 800.0f;
            double got = measure_gain_db(&p, 4000.0, 0.002, 0.3, 0.5);
            double want = 20.0 * log10(1.0 + lp_target_mag(4000.0, 800.0) *
                                       dc_block_mag(4000.0));
            CHECK(fabs(got - want) < 0.25,
                  "linear-phase dry/wet alignment (MIX1 AX MIX 10, 4 kHz: "
                  "%+.2f dB vs %+.2f dB expected for in-phase dry+wet)",
                  got, want);
        }

        /* coexistence: two-band split of the linear-phase band, mid/side,
         * silence hiss/hum, extreme settings, chunk invariance */
        {
            HxPreset tb = lpbase;
            tb.mode = HX_MODE_MIX1;
            tb.ax_mix = 10.0f;
            tb.bands = 2;
            tb.split_hz = 2500.0f;
            tb.hi_mix = 10.0f;
            tb.drive_db = 18.0f;
            tb.thresh_db = -42.0f;
            tb.oversample = 4;
            const int total = 48000;
            float *rb = render_two(&tb, 0.10, 0.10, total, 0);
            double a3 = two_amp(rb, 3000.0), b8 = two_amp(rb, 8000.0);
            CHECK(a3 > 0.002 && b8 > 0.002,
                  "linear-phase two-band split excites both bands (A3 %.4f, "
                  "B8 %.4f with bands=2, drive 18 dB)", a3, b8);
            free(rb);

            HxPreset l1 = lpbase, l2 = lpbase;
            l2.bands = 2;
            l2.split_hz = 2500.0f;
            double lg1 = measure_gain_db(&l1, 4000.0, 0.002, 0.3, 0.5);
            double lg2 = measure_gain_db(&l2, 4000.0, 0.002, 0.3, 0.5);
            double lg1k = measure_gain_db(&l2, 1000.0, 0.002, 0.5, 0.5);
            double want4 = 20.0 * log10(lp_target_mag(4000.0, 800.0) *
                                        dc_block_mag(4000.0));
            CHECK(fabs(lg2 - lg1) < 0.25 && fabs(lg2 - want4) < 1.0 &&
                  fabs(lg1k) < 3.0,
                  "linear-phase two-band LR4 sum is an allpass on the FIR "
                  "band (AX 4 kHz: bands=2 %+.2f dB vs bands=1 %+.2f dB, "
                  "target %+.2f dB; 1 kHz %+.2f dB)", lg2, lg1, want4, lg1k);

            HxPreset pms = tb;
            pms.ax_mix = 7.0f;
            pms.drive_db = 14.0f;
            pms.stereo = HX_STEREO_MS;
            float *rm = render_two(&pms, 0.10, 0.10, total, 0);
            int mdiff = 0;
            for (int i = 0; i < total; ++i) if (rm[2 * i] != rm[2 * i + 1]) ++mdiff;
            CHECK(mdiff == 0,
                  "linear-phase mid/side keeps a mono input exactly mono "
                  "(%d differing L/R samples)", mdiff);
            free(rm);

            HxPreset ph = lpbase;
            ph.mode = HX_MODE_MIX1;
            ph.noise = 10.0f;
            ph.mains_hz = 50;
            HxPreset phoff = ph;
            phoff.linear_phase = 0;
            float *sa = (float *)calloc((size_t)4800 * 2, sizeof(float));
            float *sb = (float *)calloc((size_t)4800 * 2, sizeof(float));
            HxState ha, hb;
            hx_init(&ha, FS, 2); hx_apply(&ha, &ph);
            hx_init(&hb, FS, 2); hx_apply(&hb, &phoff);
            hx_process(&ha, sa, 4800);
            hx_process(&hb, sb, 4800);
            CHECK(memcmp(sa, sb, sizeof(float) * 2 * 4800) == 0,
                  "linear-phase leaves silence hiss+hum bit-identical");
            free(sa); free(sb);

            int bad = 0;
            double peak = 0.0;
            int modes[4] = {HX_MODE_BP, HX_MODE_MIX1, HX_MODE_MIX2, HX_MODE_AX};
            for (int k = 0; k < 4; ++k) {
                HxPreset ex = tb;
                ex.mode = modes[k];
                ex.stereo = HX_STEREO_MS;
                ex.drive_db = 36.0f;
                ex.bias = 0.8f;
                ex.input_db = 18.0f;
                ex.output_db = 18.0f;
                ex.noise = 10.0f;
                ex.mains_hz = 60;
                ex.bb = 10.0f;
                float *eb = render_two(&ex, 0.10, 0.10, total, 0);
                for (int i = 0; i < 2 * total; ++i) {
                    if (!isfinite(eb[i])) ++bad;
                    if (fabs(eb[i]) > peak) peak = fabs(eb[i]);
                }
                free(eb);
            }
            CHECK(bad == 0 && peak < 100.0,
                  "linear-phase extreme (drive 36->30 dB clamped, in/out "
                  "+18 dB, MS, bands=2, all modes) stays finite and "
                  "bounded (peak %.1f, bad %d)", peak, bad);

            HxPreset pc = lpbase;
            pc.mode = HX_MODE_MIX1;
            pc.ax_mix = 10.0f;
            pc.thresh_db = -42.0f;
            pc.oversample = 4;
            float *ref = render_two(&pc, 0.10, 0.10, total, 0);
            float *c512 = render_two(&pc, 0.10, 0.10, total, 512);
            float *c7 = render_two(&pc, 0.10, 0.10, total, 7);
            int d512 = 0, d7 = 0;
            for (int i = 0; i < 2 * total; ++i) {
                if (ref[i] != c512[i]) ++d512;
                if (ref[i] != c7[i]) ++d7;
            }
            CHECK(d512 == 0 && d7 == 0,
                  "linear-phase chunk-size invariance (512/7-frame chunks "
                  "vs whole buffer: %d/%d differing samples)", d512, d7);
            free(ref); free(c512); free(c7);
        }

        /* realtime factor of the full engine with the FIR on (4x, the
         * default oversampling): 2 s of audio timed with clock() */
        {
            HxPreset p = lpbase;
            p.mode = HX_MODE_MIX1;
            p.ax_mix = 10.0f;
            p.thresh_db = -42.0f;
            p.oversample = 4;
            p.hp_hz = 800.0f;
            HxState st;
            hx_init(&st, FS, 2);
            hx_apply(&st, &p);
            const int n = FS * 2;
            float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)n);
            for (int i = 0; i < n; ++i) {
                double v = 0.10 * sin(2.0 * M_PI * 1000.0 * i / FS) +
                           0.10 * sin(2.0 * M_PI * 4000.0 * i / FS);
                buf[2 * i] = buf[2 * i + 1] = (float)v;
            }
            clock_t t0 = clock();
            for (int pos = 0; pos < n; pos += 512) {
                int m = n - pos; if (m > 512) m = 512;
                hx_process(&st, buf + 2 * pos, m);
            }
            double cpu = (double)(clock() - t0) / (double)CLOCKS_PER_SEC;
            double rtf = 2.0 / (cpu + 1e-30);
            CHECK(rtf > 10.0,
                  "linear-phase realtime factor %.1fx (2 s of audio in "
                  "%.3f s CPU, MIX1 4x with the 1025-tap FIR per channel)",
                  rtf, cpu);
            free(buf);
        }

        /* preset keys: clamps, round-trip incl. print, old/unknown files */
        {
            HxPreset c = lpbase;
            c.linear_phase = 99;
            hx_preset_clamp(&c);
            int v99 = c.linear_phase;
            c.linear_phase = 1;
            hx_preset_clamp(&c);
            int v1 = c.linear_phase;
            c.linear_phase = -1;
            hx_preset_clamp(&c);
            CHECK(v99 == 0 && v1 == 1 && c.linear_phase == 0,
                  "linear-phase preset clamp (99 -> %d, 1 -> %d, -1 -> %d)",
                  v99, v1, c.linear_phase);

            const char *path = "exc_harness_lp_rt.exc";
            CHECK(hx_preset_save_file(path, &lpbase) == 0,
                  "linear-phase preset saves");
            HxPreset got;
            char err[256] = "";
            int rc = hx_preset_parse_file(path, &got, err, sizeof(err));
            CHECK(rc == 0 && got.linear_phase == 1,
                  "linear-phase preset round-trip (linear_phase %d)",
                  got.linear_phase);
            remove(path);

            g_print_buf[0] = 0; g_print_len = 0;
            hx_preset_print(&lpbase, collect_line, NULL);
            CHECK(strstr(g_print_buf, "linear_phase = on\n") != NULL,
                  "linear_phase key prints (linear_phase = on)");

            const char *pa = "exc_harness_lp_old.exc", *pb = "exc_harness_lp_bad.exc";
            const char *head =
                "mode = mix1\nmeter = out\ninput = 0.00\nax_mix = 10.00\n"
                "output = 0.00\nnoise = 0.00\nmains = off\nhp = 800.0\n"
                "drive = 18.00\nbias = 0.350\nthresh = -42.0\nphase = 1250.0\n"
                "oversample = 4\n";
            FILE *fa = fopen(pa, "w"), *fb = fopen(pb, "w");
            CHECK(fa && fb, "linear-phase old/unknown preset files written");
            if (fa && fb) {
                fputs(head, fa);
                fputs(head, fb);
                fputs("linear_phase = banana\n", fb);
            }
            if (fa) fclose(fa);
            if (fb) fclose(fb);
            HxPreset qa, qb;
            err[0] = 0;
            int ra = hx_preset_parse_file(pa, &qa, err, sizeof(err));
            int rb = hx_preset_parse_file(pb, &qb, err, sizeof(err));
            CHECK(ra == 0 && qa.linear_phase == 0 && rb == 0 &&
                  qb.linear_phase == 0,
                  "linear-phase old preset loads off and an unknown value "
                  "clamps to off (%d/%d)", qa.linear_phase, qb.linear_phase);
            float *ro = render_two(&qa, 0.10, 0.10, 48000, 0);
            HxPreset p1;
            hx_preset_default(&p1);
            p1.mode = HX_MODE_MIX1;
            p1.ax_mix = 10.0f;
            p1.output_db = 0.0f;
            p1.drive_db = 18.0f;
            p1.oversample = 4;
            float *r1 = render_two(&p1, 0.10, 0.10, 48000, 0);
            int odiff = 0;
            for (int i = 0; i < 2 * 48000; ++i) if (ro[i] != r1[i]) ++odiff;
            CHECK(odiff == 0,
                  "linear-phase old preset renders exactly as off "
                  "(%d differing samples)", odiff);
            free(ro); free(r1);
            remove(pa); remove(pb);
        }
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
