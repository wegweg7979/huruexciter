/* hx_smooth_check.c - live parameter changes through hx_apply_rt must be
 * click-free, settle to the target, and the first apply after init must be
 * instant/CLI-identical. */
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
    for (int i = 0; i < frames; ++i) e += (double)buf[2 * i] * buf[2 * i];
    e /= (double)frames;
    return 10.0 * log10(e + 1e-30);
}

int main(void)
{
    HxPreset p;
    hx_preset_default(&p);
    p.mode = HX_MODE_MIX1;
    p.ax_mix = 6.0f;
    p.input_db = 0.0f;
    p.output_db = 0.0f;

    /* first hx_apply_rt after init is identical to hx_apply (CLI path) */
    {
        HxState a, b;
        hx_init(&a, FS, 2);
        hx_apply(&a, &p);
        hx_init(&b, FS, 2);
        hx_apply_rt(&b, &p); /* first call: instant, like the CLI */
        int n = 4096;
        float *ba = (float *)malloc(sizeof(float) * 2 * (size_t)n);
        float *bb = (float *)malloc(sizeof(float) * 2 * (size_t)n);
        for (int i = 0; i < n; ++i) {
            double v = 0.25 * sin(2.0 * M_PI * 1200.0 * i / FS);
            ba[2 * i] = ba[2 * i + 1] = (float)v;
            bb[2 * i] = bb[2 * i + 1] = (float)v;
        }
        hx_process(&a, ba, n);
        hx_process(&b, bb, n);
        int diff = 0;
        for (int i = 0; i < 2 * n; ++i) if (ba[i] != bb[i]) ++diff;
        CHECK(diff == 0, "first hx_apply_rt after init equals hx_apply (%d differing)", diff);
        free(ba); free(bb);
    }

    /* continuous output-gain change ramps instead of stepping */
    {
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &p);
        const int warm = 8192, n = 9600;
        int total = warm + n;
        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        for (int i = 0; i < total; ++i) {
            double v = 0.2 * sin(2.0 * M_PI * 1000.0 * i / FS);
            buf[2 * i] = buf[2 * i + 1] = (float)v;
        }
        /* warm up with the original preset */
        for (int pos = 0; pos < warm; pos += 128) {
            int m = warm - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        float steady = 0.0f;
        for (int i = warm - 512; i < warm; ++i) {
            float d = fabsf(buf[2 * i] - buf[2 * i - 2]);
            if (d > steady) steady = d;
        }
        double before_db = rms_db(buf + 2 * (warm - 4096), 4096);

        /* live change: output gain -9 dB */
        HxPreset target = p;
        target.output_db = -9.0f;
        hx_apply_rt(&st, &target);
        for (int pos = warm; pos < total; pos += 128) {
            int m = total - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        float maxjump = 0.0f;
        for (int i = warm; i < total; ++i) {
            float d = fabsf(buf[2 * i] - buf[2 * i - 2]);
            if (d > maxjump) maxjump = d;
        }
        double after_db = rms_db(buf + 2 * (total - 4096), 4096);
        CHECK(maxjump < steady * 1.8f + 0.002f,
              "output gain change is smoothed (max sample jump %.4f vs steady %.4f)",
              maxjump, steady);
        CHECK(fabs((after_db - before_db) + 9.0) < 0.1,
              "output gain change settles at -9 dB (%.2f dB)", after_db - before_db);
        free(buf);
    }

    /* live ax_mix change ramps and settles */
    {
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &p);
        int total = 4096 * 4;
        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        for (int i = 0; i < total; ++i) {
            double v = 0.2 * sin(2.0 * M_PI * 3000.0 * i / FS);
            buf[2 * i] = buf[2 * i + 1] = (float)v;
        }
        for (int pos = 0; pos < 4096; pos += 128) hx_process(&st, buf + 2 * pos, 128);
        double before = rms_db(buf + 2 * 2048, 2048);
        HxPreset target = p;
        target.ax_mix = 0.0f;
        hx_apply_rt(&st, &target);
        for (int pos = 4096; pos < total; pos += 128) {
            int m = total - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double after = rms_db(buf + 2 * (total - 2048), 2048);
        CHECK(after < before - 1.0,
              "live AX MIX 6 -> 0 lowers the excited high band (%.2f -> %.2f dB)",
              before, after);
        free(buf);
    }

    /* live Big Bottom change ramps like ax_mix and settles; bb_freq is
     * tuning and re-applies instantly through the topology path */
    {
        HxPreset base = p;
        base.ax_mix = 0.0f;
        base.bb = 0.0f;
        base.bb_freq = 110.0f;
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &base);
        const int warm = 8192, n = 9600;
        int total = warm + n;
        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        for (int i = 0; i < total; ++i) {
            double v = 0.25 * sin(2.0 * M_PI * 50.0 * i / FS);
            buf[2 * i] = buf[2 * i + 1] = (float)v;
        }
        for (int pos = 0; pos < warm; pos += 128) {
            int m = warm - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        float steady = 0.0f;
        for (int i = warm - 512; i < warm; ++i) {
            float d = fabsf(buf[2 * i] - buf[2 * i - 2]);
            if (d > steady) steady = d;
        }
        double before_db = rms_db(buf + 2 * (warm - 4096), 4096);

        HxPreset target = base;
        target.bb = 10.0f;
        hx_apply_rt(&st, &target);
        for (int pos = warm; pos < total; pos += 128) {
            int m = total - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        float maxjump = 0.0f;
        for (int i = warm; i < total; ++i) {
            float d = fabsf(buf[2 * i] - buf[2 * i - 2]);
            if (d > maxjump) maxjump = d;
        }
        double after_db = rms_db(buf + 2 * (total - 4096), 4096);
        CHECK(maxjump < steady * 1.8f + 0.002f,
              "live bb 0 -> 10 ramps without clicks (max jump %.4f vs steady %.4f)",
              maxjump, steady);
        CHECK(after_db - before_db > 2.5,
              "live bb 0 -> 10 settles boosted at 50 Hz (%.2f dB)", after_db - before_db);

        /* bb_freq applies instantly (topology), output stays finite */
        target.bb_freq = 190.0f;
        hx_apply_rt(&st, &target);
        float *buf2 = (float *)malloc(sizeof(float) * 2 * 4096);
        for (int i = 0; i < 4096; ++i) {
            double v = 0.25 * sin(2.0 * M_PI * 50.0 * i / FS);
            buf2[2 * i] = buf2[2 * i + 1] = (float)v;
        }
        hx_process(&st, buf2, 4096);
        int bad = 0;
        for (int i = 0; i < 2 * 4096; ++i) if (!isfinite(buf2[i])) ++bad;
        CHECK(st.cur.bb_freq == 190.0f && bad == 0,
              "live bb_freq 110 -> 190 applies instantly (cur %.1f Hz, %d non-finite)",
              (double)st.cur.bb_freq, bad);
        free(buf); free(buf2);
    }

    /* live stereo (lr <-> ms) switch is a topology change like mode: it
     * applies instantly (not in the ~10 ms blend), the per-channel state
     * carries over and reinterprets as M/S, and the output stays finite
     * and settles again */
    {
        HxPreset base = p;
        base.stereo = HX_STEREO_LR;
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &base);
        const int warm = 8192, settle = 9600, back = 9600;
        int total = warm + settle + back;
        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        for (int i = 0; i < total; ++i) {
            double l = 0.20 * sin(2.0 * M_PI * 1000.0 * i / FS);
            double r = 0.15 * sin(2.0 * M_PI * 4000.0 * i / FS);
            buf[2 * i] = (float)l;
            buf[2 * i + 1] = (float)r;
        }
        for (int pos = 0; pos < warm; pos += 128) {
            int m = warm - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double before_db = rms_db(buf + 2 * (warm - 4096), 4096);

        HxPreset target = base;
        target.stereo = HX_STEREO_MS;
        hx_apply_rt(&st, &target);
        hx_process(&st, buf + 2 * warm, 64); /* one control block */
        int instant = (st.cur.stereo == HX_STEREO_MS);
        for (int pos = warm + 64; pos < warm + settle; pos += 128) {
            int m = warm + settle - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        int bad = 0;
        for (int i = warm; i < warm + settle; ++i)
            if (!isfinite(buf[2 * i]) || !isfinite(buf[2 * i + 1])) ++bad;
        double ms_db = rms_db(buf + 2 * (warm + settle - 4096), 4096);
        CHECK(instant && bad == 0,
              "live stereo lr -> ms applies instantly (cur %d after one block, "
              "%d non-finite)", st.cur.stereo, bad);

        target.stereo = HX_STEREO_LR;
        hx_apply_rt(&st, &target);
        for (int pos = warm + settle; pos < total; pos += 128) {
            int m = total - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        bad = 0;
        for (int i = warm + settle; i < total; ++i)
            if (!isfinite(buf[2 * i]) || !isfinite(buf[2 * i + 1])) ++bad;
        double lr_db = rms_db(buf + 2 * (total - 4096), 4096);
        CHECK(st.cur.stereo == HX_STEREO_LR && bad == 0 &&
              isfinite(ms_db) && isfinite(lr_db) && lr_db > -60.0,
              "live stereo ms -> lr settles finite (cur %d, %d non-finite, "
              "settled %.2f dBFS vs %.2f dBFS in LR warm-up)",
              st.cur.stereo, bad, lr_db, before_db);
        free(buf);
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
