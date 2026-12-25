/* exc_harness.c - numeric verification for the huruexciter DSP core.
 *
 * Measures what the model claims: high-pass band limiting, AX 100% wet /
 * ignored AX MIX, MIX1 parallel HF boost, MIX2 mid dip + treble boost,
 * BP subtle coloration, even+odd harmonic generation above threshold and
 * clean below it, noise/hum levels and spectra, gain accuracy, oversampler
 * latency/aliasing, bounded extreme settings, and the Big Bottom sidechain
 * (bb = 0 identity, low boost/selectivity, level dependence, bounded peaks,
 * sustain tail, per-channel isolation, rate scaling, preset keys).
 */
#include "huruexciter_dsp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static char g_print_buf[2048];
static size_t g_print_len;
static void collect_line(const char *line, void *ud)
{
    (void)ud;
    g_print_len += (size_t)snprintf(g_print_buf + g_print_len,
                                    sizeof(g_print_buf) - g_print_len, "%s\n", line);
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

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
