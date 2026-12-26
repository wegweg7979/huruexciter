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

/* 1 kHz + 4 kHz two-tone (0.10 peak each), identical in both channels. */
static void fill_two(float *buf, int frames)
{
    for (int i = 0; i < frames; ++i) {
        double v = 0.10 * sin(2.0 * M_PI * 1000.0 * i / FS)
                 + 0.10 * sin(2.0 * M_PI * 4000.0 * i / FS);
        buf[2 * i] = buf[2 * i + 1] = (float)v;
    }
}

/* Three-band probe: 1 kHz + 4.2 kHz + 9 kHz (0.07 peak each). */
static void fill_three(float *buf, int frames)
{
    for (int i = 0; i < frames; ++i) {
        double v = 0.07 * sin(2.0 * M_PI * 1000.0 * i / FS)
                 + 0.07 * sin(2.0 * M_PI * 4200.0 * i / FS)
                 + 0.07 * sin(2.0 * M_PI * 9000.0 * i / FS);
        buf[2 * i] = buf[2 * i + 1] = (float)v;
    }
}

/* Left-channel amplitude of an exact-frequency component (the window
 * length must hold an integer number of cycles). */
static double tone_amp_l(const float *buf, int n, double freq)
{
    double sc = 0.0, ss = 0.0;
    for (int i = 0; i < n; ++i) {
        double ph = 2.0 * M_PI * freq * i / FS;
        sc += buf[2 * i] * cos(ph);
        ss += buf[2 * i] * sin(ph);
    }
    return 2.0 * hypot(sc, ss) / (double)n;
}

static int count_nonfinite(const float *buf, int frames)
{
    int bad = 0;
    for (int i = 0; i < 2 * frames; ++i) if (!isfinite(buf[i])) ++bad;
    return bad;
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

    /* live bands/split/hi_mix changes are topology changes (like mode):
     * they apply instantly on the next control block via hx_apply_rt,
     * stay finite, and settle to the new topology's steady state. Probe:
     * 1 kHz + 4 kHz (0.10 each), MIX1, split 2500 Hz, drive 18 dB; the
     * 8 kHz level tracks the high band's wet amount. */
    {
        HxPreset base = p;
        base.ax_mix = 10.0f;
        base.bands = 1;
        base.split_hz = 2500.0f;
        base.hi_mix = 10.0f;
        base.drive_db = 18.0f;
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &base);
        const int stage = 9600, meas = 4800;

        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_two(buf, stage);
        for (int pos = 0; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b8_b1 = tone_amp_l(buf + 2 * (stage - meas), meas, 8000.0);
        int bad = count_nonfinite(buf, stage);
        free(buf);

        HxPreset target = base;
        target.bands = 2;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_two(buf, stage);
        hx_process(&st, buf, 64); /* one control block */
        int instant_bands = (st.cur.bands == 2);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b8_b2 = tone_amp_l(buf + 2 * (stage - meas), meas, 8000.0);
        bad += count_nonfinite(buf, stage);
        CHECK(instant_bands && bad == 0,
              "live bands 1 -> 2 applies instantly (cur %d after one block, "
              "%d non-finite, settled 8 kHz %.4f vs %.4f in bands=1)",
              st.cur.bands, bad, b8_b2, b8_b1);
        free(buf);

        target.hi_mix = 0.0f;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_two(buf, stage);
        hx_process(&st, buf, 64);
        int instant_hi = (st.cur.hi_mix == 0.0f);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b8_hi0 = tone_amp_l(buf + 2 * (stage - meas), meas, 8000.0);
        bad = count_nonfinite(buf, stage);
        double sep = 20.0 * log10((b8_hi0 + 1e-12) / (b8_b2 + 1e-12));
        CHECK(instant_hi && bad == 0 && sep < -20.0,
              "live hi_mix 10 -> 0 applies instantly and kills the high "
              "band (cur %.1f after one block, 8 kHz %+.1f dB settled, "
              "%d non-finite)", (double)st.cur.hi_mix, sep, bad);
        free(buf);

        target.split_hz = 3500.0f;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * 4800);
        fill_two(buf, 4800);
        hx_process(&st, buf, 64);
        int instant_split = (st.cur.split_hz == 3500.0f);
        for (int pos = 64; pos < 4800; pos += 128) {
            int m = 4800 - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        bad = count_nonfinite(buf, 4800);
        CHECK(instant_split && bad == 0,
              "live split 2500 -> 3500 Hz applies instantly (cur %.1f Hz "
              "after one block, %d non-finite)", (double)st.cur.split_hz, bad);
        free(buf);

        target.bands = 1;
        target.split_hz = 2500.0f;
        target.hi_mix = 10.0f;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_two(buf, stage);
        hx_process(&st, buf, 64);
        int instant_back = (st.cur.bands == 1);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b8_back = tone_amp_l(buf + 2 * (stage - meas), meas, 8000.0);
        bad = count_nonfinite(buf, stage);
        double back_db = 20.0 * log10((b8_back + 1e-12) / (b8_b1 + 1e-12));
        CHECK(instant_back && bad == 0 && fabs(back_db) < 3.0,
              "live bands 2 -> 1 applies instantly and resettles (cur %d, "
              "%d non-finite, 8 kHz %+.2f dB vs the bands=1 warm-up)",
              st.cur.bands, bad, back_db);
        free(buf);
    }

    /* a live bands 2 -> 1 switch must not replay stale single-band history:
     * the single-band chain (gate envelope, oversampler, band delay line)
     * is frozen while bands >= 2 runs, so the switch back must reset it.
     * Fill it with loud audio in bands = 1, spend a second in bands = 2 on
     * silence (the output is silent), then switch back to bands = 1 on
     * silence: before the reset the delay line replayed the old loud
     * samples as a burst (peak ~0.19) and the gate opened on its old
     * envelope; the tail must now stay silent. */
    {
        HxPreset c = p;
        c.mode = HX_MODE_MIX1;
        c.ax_mix = 10.0f;
        c.bands = 1;
        c.drive_db = 18.0f;
        c.output_db = 0.0f;
        c.noise = 0.0f;
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &c);
        hx_apply_rt(&st, &c);
        const size_t nf = (size_t)64 * 2;
        float *buf = (float *)malloc(sizeof(float) * nf);
        double ph = 0.0;
        for (int blk = 0; blk < 750; ++blk) { /* 1 s loud 1 kHz, bands = 1 */
            for (int n = 0; n < 64; ++n) {
                float s = 0.5f * (float)sin(ph);
                ph += 2.0 * M_PI * 1000.0 / FS;
                buf[2 * n] = buf[2 * n + 1] = s;
            }
            hx_process(&st, buf, 64);
        }
        HxPreset t = c;
        t.bands = 2;
        hx_apply_rt(&st, &t);
        for (int blk = 0; blk < 750; ++blk) { /* 1 s silence in bands = 2 */
            memset(buf, 0, sizeof(float) * nf);
            hx_process(&st, buf, 64);
        }
        t.bands = 1;
        hx_apply_rt(&st, &t);
        float peak = 0.0f;
        for (int blk = 0; blk < 64; ++blk) {
            memset(buf, 0, sizeof(float) * nf);
            hx_process(&st, buf, 64);
            for (size_t i = 0; i < nf; ++i) {
                float a = fabsf(buf[i]);
                if (a > peak) peak = a;
            }
        }
        CHECK(peak < 1e-4f,
              "live bands 2 -> 1 does not replay stale single-band history "
              "(silence tail peak %.6f)", (double)peak);
        free(buf);
    }

    /* live per-band override changes (hi_drive, lo_thresh) follow
     * drive_db/thresh_db in control_update: topology tunings, so they
     * apply instantly on the next control block (not the ~10 ms blend),
     * stay finite, and settle to the new band tuning. Probe: 1 kHz +
     * 4 kHz (0.10 each), MIX1, bands=2, split 2500 Hz, shared drive
     * 12 dB (hi_drive inherit); the 12 kHz level tracks the high band's
     * drive and the 3 kHz level tracks the low band's gate. */
    {
        HxPreset base = p;
        base.ax_mix = 10.0f;
        base.bands = 2;
        base.split_hz = 2500.0f;
        base.hi_mix = 10.0f;
        base.drive_db = 12.0f;
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &base);
        const int stage = 9600, meas = 4800;

        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_two(buf, stage);
        for (int pos = 0; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b12_before = tone_amp_l(buf + 2 * (stage - meas), meas, 12000.0);
        double a3_before = tone_amp_l(buf + 2 * (stage - meas), meas, 3000.0);
        int bad = count_nonfinite(buf, stage);
        free(buf);

        HxPreset target = base;
        target.hi_drive = 24.0f;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_two(buf, stage);
        hx_process(&st, buf, 64); /* one control block */
        int instant_drive = (st.cur.hi_drive == 24.0f);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b12_after = tone_amp_l(buf + 2 * (stage - meas), meas, 12000.0);
        bad += count_nonfinite(buf, stage);
        double drive_db = 20.0 * log10((b12_after + 1e-12) / (b12_before + 1e-12));
        CHECK(instant_drive && bad == 0 && drive_db > 3.0,
              "live hi_drive inherit(12 dB) -> 24 dB applies instantly "
              "(cur %.1f after one block, %d non-finite, settled 12 kHz "
              "%+.1f dB)", (double)st.cur.hi_drive, bad, drive_db);
        free(buf);

        target.lo_thresh = -6.0f;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_two(buf, stage);
        hx_process(&st, buf, 64);
        int instant_thresh = (st.cur.lo_thresh == -6.0f);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double a3_after = tone_amp_l(buf + 2 * (stage - meas), meas, 3000.0);
        bad = count_nonfinite(buf, stage);
        double thresh_db = 20.0 * log10((a3_after + 1e-12) / (a3_before + 1e-12));
        CHECK(instant_thresh && bad == 0 && thresh_db < -10.0,
              "live lo_thresh inherit(-42 dBFS) -> -6 dBFS applies "
              "instantly (cur %.1f after one block, %d non-finite, "
              "settled 3 kHz %+.1f dB)", (double)st.cur.lo_thresh, bad,
              thresh_db);
        free(buf);

        target.hi_drive = HX_DRIVE_INHERIT;
        target.lo_thresh = HX_THRESH_INHERIT;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_two(buf, stage);
        hx_process(&st, buf, 64);
        int instant_back = (st.cur.hi_drive == HX_DRIVE_INHERIT &&
                            st.cur.lo_thresh == HX_THRESH_INHERIT);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b12_back = tone_amp_l(buf + 2 * (stage - meas), meas, 12000.0);
        bad = count_nonfinite(buf, stage);
        double back_db = 20.0 * log10((b12_back + 1e-12) / (b12_before + 1e-12));
        CHECK(instant_back && bad == 0 && fabs(back_db) < 3.0,
              "live per-band overrides back to inherit apply instantly "
              "and resettle (cur drive %.0f/thresh %.0f sentinel, %d "
              "non-finite, 12 kHz %+.2f dB vs the inherit warm-up)",
              (double)st.cur.hi_drive, (double)st.cur.lo_thresh, bad, back_db);
        free(buf);
    }

    /* live three-band changes (bands 2 -> 3, mid_mix) are topology
     * changes: they apply instantly on the next control block via
     * hx_apply_rt, stay finite, and settle to the new topology. Probe:
     * 1 kHz + 4.2 kHz + 9 kHz (0.07 each), MIX1, split 2500 / split2
     * 6000 Hz, drive 18 dB; the 8.4 kHz level tracks the mid band's wet
     * amount (in bands=2 the 4.2 kHz tone is in the high band). */
    {
        HxPreset base = p;
        base.ax_mix = 10.0f;
        base.bands = 2;
        base.split_hz = 2500.0f;
        base.split2_hz = 6000.0f;
        base.mid_mix = 10.0f;
        base.hi_mix = 10.0f;
        base.drive_db = 18.0f;
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &base);
        const int stage = 9600, meas = 4800;

        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_three(buf, stage);
        for (int pos = 0; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b84_b2 = tone_amp_l(buf + 2 * (stage - meas), meas, 8400.0);
        int bad = count_nonfinite(buf, stage);
        free(buf);

        HxPreset target = base;
        target.bands = 3;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_three(buf, stage);
        hx_process(&st, buf, 64); /* one control block */
        int instant_b3 = (st.cur.bands == 3);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b84_b3 = tone_amp_l(buf + 2 * (stage - meas), meas, 8400.0);
        bad += count_nonfinite(buf, stage);
        CHECK(instant_b3 && bad == 0 && b84_b3 > 0.0005,
              "live bands 2 -> 3 applies instantly (cur %d after one block, "
              "%d non-finite, settled 8.4 kHz %.4f vs %.4f in bands=2)",
              st.cur.bands, bad, b84_b3, b84_b2);
        free(buf);

        target.mid_mix = 0.0f;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_three(buf, stage);
        hx_process(&st, buf, 64);
        int instant_mid = (st.cur.mid_mix == 0.0f);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b84_mid0 = tone_amp_l(buf + 2 * (stage - meas), meas, 8400.0);
        bad = count_nonfinite(buf, stage);
        double sep = 20.0 * log10((b84_mid0 + 1e-12) / (b84_b3 + 1e-12));
        CHECK(instant_mid && bad == 0 && sep < -20.0,
              "live mid_mix 10 -> 0 (bands=3) applies instantly and kills "
              "the mid band (cur %.1f after one block, 8.4 kHz %+.1f dB "
              "settled, %d non-finite)", (double)st.cur.mid_mix, sep, bad);
        free(buf);

        target.mid_mix = 10.0f;
        target.bands = 2;
        hx_apply_rt(&st, &target);
        buf = (float *)malloc(sizeof(float) * 2 * (size_t)stage);
        fill_three(buf, stage);
        hx_process(&st, buf, 64);
        int instant_back = (st.cur.bands == 2);
        for (int pos = 64; pos < stage; pos += 128) {
            int m = stage - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        double b84_back = tone_amp_l(buf + 2 * (stage - meas), meas, 8400.0);
        bad = count_nonfinite(buf, stage);
        double back_db = 20.0 * log10((b84_back + 1e-12) / (b84_b2 + 1e-12));
        CHECK(instant_back && bad == 0 && fabs(back_db) < 3.0,
              "live bands 3 -> 2 applies instantly and resettles (cur %d, "
              "%d non-finite, 8.4 kHz %+.2f dB vs the bands=2 warm-up)",
              st.cur.bands, bad, back_db);
        free(buf);
    }

    /* live linear_phase (off <-> on) switch is a topology change like
     * mode: it applies instantly on the next control block via
     * hx_apply_rt, the dry alignment delay grows by HX_FIR_D, and the
     * output stays finite and settles. The band signal's phase step at
     * the switch is a short transient (measured as the max sample jump
     * in the switch segment vs the steady-state jump); both filter
     * states track the input throughout, so nothing re-fills. */
    {
        HxPreset base = p;
        base.linear_phase = 0;
        HxState st;
        hx_init(&st, FS, 2);
        hx_apply(&st, &base);
        const int warm = 8192, settle = 9600, back = 9600;
        int total = warm + settle + back;
        float *buf = (float *)malloc(sizeof(float) * 2 * (size_t)total);
        fill_two(buf, warm);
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
        target.linear_phase = 1;
        hx_apply_rt(&st, &target);
        fill_two(buf + 2 * warm, settle);
        hx_process(&st, buf + 2 * warm, 64); /* one control block */
        int instant_on = (st.cur.linear_phase == 1);
        int dry_grew = (st.dry_lat_i == 54 + HX_FIR_D);
        for (int pos = warm + 64; pos < warm + settle; pos += 128) {
            int m = warm + settle - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        int bad = 0;
        float maxjump = 0.0f;
        for (int i = warm; i < warm + settle; ++i) {
            if (!isfinite(buf[2 * i]) || !isfinite(buf[2 * i + 1])) ++bad;
            float d = fabsf(buf[2 * i] - buf[2 * i - 2]);
            if (d > maxjump) maxjump = d;
        }
        double on_db = rms_db(buf + 2 * (warm + settle - 4096), 4096);
        CHECK(instant_on && dry_grew && bad == 0,
              "live linear_phase off -> on applies instantly (cur %d after "
              "one block, %d non-finite; max jump %.4f vs %.4f steady -- "
              "the phase-step transient; settled %.2f dBFS vs %.2f warm-up)",
              st.cur.linear_phase, bad, maxjump, steady, on_db, before_db);

        target.linear_phase = 0;
        hx_apply_rt(&st, &target);
        fill_two(buf + 2 * (warm + settle), back);
        hx_process(&st, buf + 2 * (warm + settle), 64);
        int instant_off = (st.cur.linear_phase == 0);
        for (int pos = warm + settle + 64; pos < total; pos += 128) {
            int m = total - pos; if (m > 128) m = 128;
            hx_process(&st, buf + 2 * pos, m);
        }
        bad = 0;
        maxjump = 0.0f;
        for (int i = warm + settle; i < total; ++i) {
            if (!isfinite(buf[2 * i]) || !isfinite(buf[2 * i + 1])) ++bad;
            float d = fabsf(buf[2 * i] - buf[2 * i - 2]);
            if (d > maxjump) maxjump = d;
        }
        double back_db = rms_db(buf + 2 * (total - 4096), 4096);
        CHECK(instant_off && bad == 0 && isfinite(back_db) &&
              fabs(back_db - before_db) < 6.0,
              "live linear_phase on -> off applies instantly and settles "
              "(cur %d, %d non-finite; max jump %.4f; settled %.2f dBFS "
              "vs %.2f dBFS warm-up)",
              st.cur.linear_phase, bad, maxjump, back_db, before_db);
        free(buf);
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
