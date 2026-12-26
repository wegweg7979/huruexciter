/* huruexciter_dsp.c - aural exciter DSP core.
 *
 * Signal path per channel:
 *   in * input gain
 *     -> HPF (2nd-order Butterworth, hp_hz; with linear_phase
 *        on, a zero-phase FIR of the same magnitude, delay
 *        HX_FIR_D)                                            = band h
 *     -> peak envelope -> threshold gate (12 dB window)
 *     -> asymmetric tanh harmonic creator (drive/bias), oversampled 1/2/4x
 *     -> blend linear h <-> nonlinear f by the gate
 *     -> DC blocker
 *     -> MIX2 allpass at phase_hz (always running)
 *     -> mode blend with dry (aligned to oversampler latency)
 *     -> + Big Bottom sidechain (dry_d -> LP -> resonant/phase stages ->
 *        compressor; added only when bb > 0, so bb = 0 is bit-identical)
 *     -> + modeled hiss / mains hum
 *     -> * output gain
 *
 * With stereo = ms the pair is first transformed to M = (L+R)/2 (channel
 * 0) and S = (L-R)/2 (channel 1); the whole path above (input gain through
 * the mode blend and Big Bottom) runs on M/S and the pair is reconstructed
 * L = M' + S', R = M' - S'. Only the hiss/hum add-ons and the output gain
 * stay in the L/R domain (same per-channel generators as LR).
 *
 * The harmonic creator is normalized to unity small-signal slope so quiet
 * material below the gate threshold passes through the exciter band cleanly.
 *
 * Two-band mode (bands = 2): after the HPF, the exciter band h is split at
 * split_hz by a complementary Linkwitz-Riley 4th-order crossover (two
 * identical 2nd-order Butterworth sections, Q = 0.70710678, cascaded on
 * each side; LP4 + HP4 sum to an allpass, not to h itself). Each sub-band
 * then runs its own peak-envelope gate and its own oversampled harmonic
 * creator with its own halfband/delay state, giving wet_lo and wet_hi by
 * the same per-band formula wet_b = h_b_d + g_b*(f_b - h_b_d). Taking
 * the weights from the mode (the DC blocker runs once, on the weighted
 * sum, before the MIX2 allpass):
 *   MIX1: out = dry_d + (ax_mix/10)*wet_lo + (hi_mix/10)*wet_hi
 *   MIX2: out = dry_d + 0.45*AP[(ax_mix/10)*wet_lo + (hi_mix/10)*wet_hi]
 *   AX:   out = wet_lo + wet_hi            (both mixes ignored)
 *   BP:   unchanged (dry-only coloration path)
 * bands = 1 reduces every formula to the path above exactly.
 *
 * Three-band mode (bands = 3): a two-crossover LR4 tree splits h at
 * split_hz and split2_hz (split2 clamped above split, see
 * hx_preset_clamp): low = LP4(split)(h), mid = LP4(split2)(HP4(split)(h)),
 * high = HP4(split2)(HP4(split)(h)). LP4 + HP4 is an allpass at each
 * crossover, but the nested three-band sum is not flat between the
 * crossovers (measured dip about -1.6 dB for split 2500 / split2
 * 6000 Hz). Each sub-band runs the complete per-band chain above with
 * its own amount:
 *   MIX1: out = dry_d + (ax_mix/10)*wet_lo + (mid_mix/10)*wet_mid
 *                 + (hi_mix/10)*wet_hi
 *   MIX2: out = dry_d + 0.45*AP[same weighted sum]
 *   AX:   out = wet_lo + wet_mid + wet_hi    (all mixes ignored)
 *   BP:   unchanged (dry-only coloration path)
 * The DC blocker still runs once, on the summed wet; latency unchanged.
 *
 * Per-band tuning (bands = 2/3 only): each sub-band's gate threshold and
 * shaper drive can be overridden with lo_thresh/hi_thresh (and mid_thresh
 * for bands = 3) and lo_drive/hi_drive (and mid_drive); the inherit
 * sentinel (the default) falls back to the shared thresh_db / drive_db,
 * so inherit is bit-identical to the path above. Everything else (bias,
 * hp_hz, the mixes, oversampling, phase, modes, Big Bottom, stereo,
 * linear_phase, hiss/hum) stays shared.
 * A live override change follows drive_db/thresh_db in control_update():
 * those are topology tunings there, not part of the ~10 ms blend, so a
 * per-band change also applies instantly on the next control block.
 *
 * Linear-phase mode (linear_phase = on): the HPF is a symmetric FIR
 * (frequency-sampled Butterworth magnitude, Kaiser tapered, N = HX_FIR_N)
 * whose group delay HX_FIR_D replaces the biquad's phase lead with a pure
 * delay; the dry alignment delay grows by HX_FIR_D (the linear band keeps
 * only the oversampler alignment), so dry and wet stay aligned and the
 * total latency grows by HX_FIR_D. Everything downstream of the HPF is
 * unchanged, including the MIX2 allpass design. Off is bit-identical.
 */
#include "huruexciter_dsp.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define HX_CTRL 64
#define HX_MIX2_SCALE 0.45f
#define HX_BP_DEPTH 0.12f
#define HX_NOISE_WHITE 0.00625f
#define HX_NOISE_LP 0.65f
#define HX_GATE_RANGE_DB 12.0f
/* Big Bottom: the sidechain compressor saturates at HX_BB_REF * HX_BB_SCALE
 * (0.07 * 2.4 = 0.168 at bb = 10), its envelope releases over 250 ms, and
 * the resonant (Q = 18) + allpass (Q = 12) stages at bb_freq ring with a
 * ~50 ms decay at 110 Hz - together the longer-bass/sustain behaviour. */
#define HX_BB_REF     0.07f
#define HX_BB_SCALE   0.24f  /* per unit of bb: 2.4 at bb = 10 */
#define HX_BB_RES_Q   18.0
#define HX_BB_AP_Q    12.0

/* ---- halfband oversampler ----------------------------------------------
 * Copied from the hurusat halfband cascade (95-tap long stage next to the
 * base rate, 31-tap outer stages) so the exciter's alias behaviour matches
 * the family. The latency is compensated with a fractional delay on the dry
 * and linear-band paths. */

#define HX_K_SHORT 1
#define HX_K_LONG  0
static float g_E[2][HX_HB_M];
static float g_O[2][HX_HB_M];
static float g_C[2];
static int   g_M[2];
static int   g_mask[2];
static int   g_kernels_ready;

static void build_kernel(int set, int N)
{
    double h[128];
    int c = (N - 1) / 2;
    for (int k = 0; k < N; ++k) {
        double x = (k - c) * 0.5;
        double sg = fabs(x) < 1e-12 ? 1.0 : sin(M_PI * x) / (M_PI * x);
        double w = 0.42 - 0.5 * cos(2.0 * M_PI * k / (N - 1))
                 + 0.08 * cos(4.0 * M_PI * k / (N - 1));
        h[k] = sg * w;
    }
    int M = (N + 1) / 2;
    int mask = 64;
    for (int j = 0; j < M; ++j) g_E[set][j] = (float)h[2 * j];
    for (int j = 0; j < M - 1; ++j) g_O[set][j] = (float)h[2 * j + 1];
    g_O[set][M - 1] = 0.0f;
    g_C[set] = (float)h[c];
    g_M[set] = M;
    g_mask[set] = mask - 1;
}

static void build_kernels(void)
{
    if (g_kernels_ready) return;
    build_kernel(HX_K_LONG, 95);
    build_kernel(HX_K_SHORT, 31);
    g_kernels_ready = 1;
}

static inline void hb_up(HxHb *hb, int set, float x, float *out)
{
    int M = g_M[set], mask = g_mask[set];
    hb->hist[hb->pos & mask] = x;
    hb->pos++;
    int p = hb->pos;
    const float *e = hb->hist;
    float a = 0.0f;
    for (int j = 0; j < M; ++j)
        a += g_E[set][j] * e[(p - 1 - j) & mask];
    int cd = ((M * 2 - 1) / 2 - 1) / 2;
    out[0] = a;
    out[1] = g_C[set] * e[(p - 1 - cd) & mask];
}

static inline float hb_down(HxHb *hb, int set, float u0, float u1)
{
    int M = g_M[set], mask = g_mask[set];
    hb->hist[hb->pos & mask] = u0;
    hb->hist2[hb->pos & mask] = u1;
    hb->pos++;
    int p = hb->pos;
    float y = 0.0f;
    for (int j = 0; j < M; ++j)
        y += g_E[set][j] * hb->hist[(p - 1 - j) & mask];
    for (int j = 0; j < M; ++j)
        y += g_O[set][j] * hb->hist2[(p - 2 - j) & mask];
    return 0.5f * y;
}

/* ---- biquads ------------------------------------------------------------ */

static double clampd(double x, double lo, double hi)
{
    if (!(x == x)) return lo;
    return x < lo ? lo : (x > hi ? hi : x);
}

static void bq_norm(HxBqC *c, double b0, double b1, double b2,
                    double a0, double a1, double a2)
{
    c->b0 = b0 / a0; c->b1 = b1 / a0; c->b2 = b2 / a0;
    c->a1 = a1 / a0; c->a2 = a2 / a0;
}

static void bq_hp(HxBqC *c, double fc, double q, int fs)
{
    double f = clampd(fc, 10.0, 0.45 * fs);
    double w0 = 2.0 * M_PI * f / fs;
    double cs = cos(w0), sn = sin(w0);
    double alpha = sn / (2.0 * q);
    bq_norm(c, (1 + cs) * 0.5, -(1 + cs), (1 + cs) * 0.5,
            1 + alpha, -2 * cs, 1 - alpha);
}

static void bq_lp(HxBqC *c, double fc, double q, int fs)
{
    double f = clampd(fc, 10.0, 0.45 * fs);
    double w0 = 2.0 * M_PI * f / fs;
    double cs = cos(w0), sn = sin(w0);
    double alpha = sn / (2.0 * q);
    bq_norm(c, (1 - cs) * 0.5, 1 - cs, (1 - cs) * 0.5,
            1 + alpha, -2 * cs, 1 - alpha);
}

/* Constant unity peak-gain 2nd-order allpass. */
static void bq_allpass(HxBqC *c, double fc, double q, int fs)
{
    double f = clampd(fc, 10.0, 0.45 * fs);
    double w0 = 2.0 * M_PI * f / fs;
    double cs = cos(w0), sn = sin(w0);
    double alpha = sn / (2.0 * q);
    bq_norm(c, 1 - alpha, -2 * cs, 1 + alpha,
            1 + alpha, -2 * cs, 1 - alpha);
}

static inline float bq_tick(const HxBqC *c, HxBqS *s, float x)
{
    double y = c->b0 * x + s->z1;
    s->z1 = c->b1 * x - c->a1 * y + s->z2;
    s->z2 = c->b2 * x - c->a2 * y;
    return (float)y;
}

/* Delay line matching the oversampler's group delay. Integer latencies take
 * the exact sample; fractional ones (4x = 54.5 frames) use an 8-tap Lanczos
 * interpolator so the dry band is not rolled off in the top octave. */
static inline float delay_tick(HxDelay *d, float x, int lat_i, int lat_span,
                               const float *lat_w)
{
    d->v[d->pos & (HX_DELAY_N - 1)] = x;
    int pos = d->pos;
    d->pos++;
    int base = pos - lat_i;
    if (lat_span == 1) return d->v[base & (HX_DELAY_N - 1)];
    float y = 0.0f;
    for (int k = 0; k < lat_span; ++k)
        y += lat_w[k] * d->v[(base - 4 + k) & (HX_DELAY_N - 1)];
    return y;
}

static double sinc_d(double x)
{
    if (fabs(x) < 1e-12) return 1.0;
    double px = M_PI * x;
    return sin(px) / px;
}

static void prepare_one_latency(double lat, int *lat_i, int *lat_span,
                                float *lat_w)
{
    int i = (int)floor(lat);
    double f = lat - (double)i;
    *lat_i = i;
    if (f < 1e-9) {
        *lat_span = 1;
        lat_w[0] = 1.0f;
        return;
    }
    double w[8], sum = 0.0;
    for (int k = 0; k < 8; ++k) {
        double t = (double)(k - 4) + f; /* -4..3 offset from the integer base */
        w[k] = sinc_d(t) * sinc_d(t / 4.0);
        sum += w[k];
    }
    *lat_span = 8;
    for (int k = 0; k < 8; ++k) lat_w[k] = (float)(w[k] / (sum + 1e-30));
}

static void prepare_delay(HxState *s)
{
    /* the linear band (h_dl/h_dl2) aligns to the oversampler latency only:
     * with linear_phase on the FIR output already carries its HX_FIR_D
     * delay, and the oversampled shaper adds the oversampler latency on
     * top of that. The dry path additionally waits out the FIR delay. */
    prepare_one_latency(s->dry_lat, &s->lat_i, &s->lat_span, s->lat_w);
    double dry = s->dry_lat + (s->cur.linear_phase ? (double)HX_FIR_D : 0.0);
    prepare_one_latency(dry, &s->dry_lat_i, &s->dry_lat_span, s->dry_lat_w);
}

/* Asymmetric waveshaper, derivative at h=0 normalized to 1. */
static inline float shape_norm(float h, float drive, float tanh_bias, float denom)
{
    return (tanhf(drive * h + tanh_bias) - tanh_bias) / denom;
}

/* Run the normalized asymmetric shaper at 1x/2x/4x through the halfband
 * cascade. Returns the base-rate sample delayed by the cascade's latency. */
static float shape_os(HxHb *up, HxHb *dn, float h, int stages, float drive,
                      float tanh_bias, float denom)
{
    float bufA[8], bufB[8];
    float *src = bufA, *dst = bufB;
    int n = 1;
    src[0] = h;
    for (int st = 0; st < stages; ++st) {
        int set = st == 0 ? HX_K_LONG : HX_K_SHORT;
        for (int i = 0; i < n; ++i) hb_up(&up[st], set, src[i], dst + 2 * i);
        float *t = src; src = dst; dst = t;
        n *= 2;
    }
    for (int i = 0; i < n; ++i)
        src[i] = shape_norm(src[i], drive, tanh_bias, denom);
    for (int st = stages - 1; st >= 0; --st) {
        int set = st == 0 ? HX_K_LONG : HX_K_SHORT;
        int np = n / 2;
        for (int i = 0; i < np; ++i)
            dst[i] = hb_down(&dn[st], set, src[2 * i], src[2 * i + 1]);
        float *t = src; src = dst; dst = t;
        n = np;
    }
    return src[0];
}

/* ---- lifecycle ---------------------------------------------------------- */

double hx_os_latency(int os)
{
    int k = 0;
    while ((1 << k) < os) k++;
    double lat = 0.0;
    for (int i = 0; i < k; ++i) {
        double d = i == 0 ? 23.5 : 7.5; /* long stage next to base rate */
        lat += 2.0 * d / (double)(1 << i);
    }
    return lat;
}

double hx_total_latency(int os, int linear_phase)
{
    return hx_os_latency(os) + (linear_phase ? (double)HX_FIR_D : 0.0);
}

/* ---- linear-phase FIR high-pass -------------------------------------------
 * Zero-phase FIR with the 2nd-order Butterworth high-pass magnitude
 * |HP2(f)| = (f/fc)^2 / sqrt(1 + (f/fc)^4) at fc = hp_hz, by frequency
 * sampling: the symmetric coefficients are the inverse DFT of the target
 * magnitude sampled at the HX_FIR_N DFT bins,
 *   g[m] = (1/N) * (H[0] + 2 * sum_{k=1..D} H[k] cos(2*pi*k*m/N)),
 * tapered by a Kaiser window. The taper is deliberately mild (beta 0.5):
 * the target is already a smooth, analytic magnitude whose ideal impulse
 * response decays exponentially, so a conventional beta ~5-9 window mostly
 * smears the corner (at N = 1025 a beta of 5 leaves >10 dB of error at
 * 20 Hz for a 200 Hz corner, against <0.6 dB at beta 0.5; measured in
 * tools/exc_harness.c). Designed into fir_coef at parameter change; the
 * audio path only reads it. */
#define HX_FIR_KAISER_BETA 0.5

static double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0, x24 = x * x * 0.25;
    for (int k = 1; k <= 32; ++k) {
        term *= x24 / ((double)k * (double)k);
        sum += term;
        if (term < 1e-15 * sum) break;
    }
    return sum;
}

static void design_fir_lp(HxState *s, const HxPreset *p)
{
    enum { N = HX_FIR_N, D = HX_FIR_D };
    const double fc = (double)p->hp_hz;
    const double beta = HX_FIR_KAISER_BETA;
    const double i0b = bessel_i0(beta);
    double H[D + 1];
    for (int k = 0; k <= D; ++k) {
        double r = ((double)k * (double)s->fs / (double)N) / fc;
        double r2 = r * r;
        H[k] = r2 / sqrt(1.0 + r2 * r2);
    }
    for (int m = 0; m <= D; ++m) {
        const double th = 2.0 * M_PI * (double)m / (double)N;
        const double cr = cos(th), ci = sin(th);
        double zr = 1.0, zi = 0.0, sum = H[0];
        for (int k = 1; k <= D; ++k) {
            double nzr = zr * cr - zi * ci;
            double nzi = zr * ci + zi * cr;
            zr = nzr;
            zi = nzi;
            if ((k & 63) == 0) { /* re-phase the recurrence periodically */
                zr = cos((double)k * th);
                zi = sin((double)k * th);
            }
            sum += 2.0 * H[k] * zr;
        }
        double r = (double)m / (double)D;
        double w = bessel_i0(beta * sqrt(1.0 - r * r)) / i0b;
        float g = (float)((sum / (double)N) * w);
        s->fir_coef[D + m] = g;
        s->fir_coef[D - m] = g;
    }
}

/* Phase (radians) of a biquad at z = e^{jw}. */
static double bq_phase(const HxBqC *c, double w)
{
    double c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    double nre = c->b0 + c->b1 * c1 + c->b2 * c2;
    double nim = -(c->b1 * s1 + c->b2 * s2);
    double dre = 1.0 + c->a1 * c1 + c->a2 * c2;
    double dim = -(c->a1 * s1 + c->a2 * s2);
    return atan2(nim, nre) - atan2(dim, dre);
}

/* Design the MIX2 allpass so the *whole* wet path (HPF + allpass) lands at
 * 180 degrees at phase_hz, where dry + wet cancels for the famous mid dip.
 * The HPF adds phase lead, so the allpass centre sits below phase_hz. */
static void design_mix2_allpass(HxBqC *ap, const HxBqC *hpf, double target_hz,
                                int fs)
{
    double f = clampd(target_hz, 10.0, 0.45 * fs);
    double w = 2.0 * M_PI * f / (double)fs;
    double ph_hp = bq_phase(hpf, w);
    /* unwrap the HPF phase into (-pi, pi] */
    while (ph_hp > M_PI) ph_hp -= 2.0 * M_PI;
    while (ph_hp <= -M_PI) ph_hp += 2.0 * M_PI;
    double want = -M_PI - ph_hp; /* allpass phase needed at the target */
    if (want < -2.0 * M_PI + 0.05) want = -2.0 * M_PI + 0.05;
    double lo = f * 0.05, hi = f * 4.0;
    double fmax = 0.45 * fs;
    if (hi > fmax) hi = fmax;
    if (lo < 10.0) lo = 10.0;
    HxBqC t;
    for (int i = 0; i < 48; ++i) {
        double mid = sqrt(lo * hi);
        bq_allpass(&t, mid, 0.7071067811865476, fs);
        double ph = bq_phase(&t, w);
        if (ph > want) hi = mid; /* too little lag -> lower centre */
        else lo = mid;
    }
    bq_allpass(ap, sqrt(lo * hi), 0.7071067811865476, fs);
}

static void design_filters(HxState *s, const HxPreset *p)
{
    bq_hp(&s->hpf_tgt, (double)p->hp_hz, 0.7071067811865476, s->fs);
    design_mix2_allpass(&s->ap_tgt, &s->hpf_tgt, (double)p->phase_hz, s->fs);
    bq_lp(&s->bb_lp_tgt, (double)p->bb_freq, 0.7071067811865476, s->fs);
    bq_lp(&s->bb_res_tgt, (double)p->bb_freq, HX_BB_RES_Q, s->fs);
    bq_allpass(&s->bb_ap_tgt, (double)p->bb_freq, HX_BB_AP_Q, s->fs);
    /* LR4 crossover sections at split_hz: identical coefficients for both
     * cascade stages on each side (two state slots each), used only when
     * bands >= 2; the split2 pair is the second crossover of the bands = 3
     * tree, used only when bands = 3 */
    bq_lp(&s->xo_lp_c, (double)p->split_hz, 0.7071067811865476, s->fs);
    bq_hp(&s->xo_hp_c, (double)p->split_hz, 0.7071067811865476, s->fs);
    bq_lp(&s->xo_lp2_c, (double)p->split2_hz, 0.7071067811865476, s->fs);
    bq_hp(&s->xo_hp2_c, (double)p->split2_hz, 0.7071067811865476, s->fs);
    /* the linear-phase FIR coefficients (used only when linear_phase is on;
     * the MIX2 allpass above stays designed against the biquad HPF, exactly
     * as before, so everything downstream of the HPF is unchanged) */
    design_fir_lp(s, p);
}

static void reset_os_state(HxState *s)
{
    for (int c = 0; c < HX_MAX_CH; ++c) {
        memset(s->c[c].up, 0, sizeof(s->c[c].up));
        memset(s->c[c].dn, 0, sizeof(s->c[c].dn));
        memset(s->c[c].up2, 0, sizeof(s->c[c].up2));
        memset(s->c[c].dn2, 0, sizeof(s->c[c].dn2));
    }
}

/* A bands switch (1 <-> 2 <-> 3) starts every per-band chain fresh: their
 * delay lines hold samples of the other topology (or of a long-past stint
 * in the other mode), and the crossover sections re-settle in
 * milliseconds. Per-band slot meanings differ by topology (slot 1 is the
 * high band for bands = 2 and the mid band for bands = 3), so any bands
 * change resets every slot. The single-band chain (gate_env, up/dn,
 * h_dl) is frozen, not advanced, while bands >= 2 runs, so switching back
 * to bands = 1 must reset it too: otherwise the first samples replay the
 * audio it held when the multi-band stint began (a burst of stale sound
 * out of silence) and the gate opens on its old envelope. */
static void reset_split_state(HxState *s)
{
    for (int c = 0; c < HX_MAX_CH; ++c) {
        HxCh *cs = &s->c[c];
        cs->gate_env = 0.0;
        memset(cs->up, 0, sizeof(cs->up));
        memset(cs->dn, 0, sizeof(cs->dn));
        memset(&cs->h_dl, 0, sizeof(cs->h_dl));
        memset(cs->up2, 0, sizeof(cs->up2));
        memset(cs->dn2, 0, sizeof(cs->dn2));
        memset(cs->h_dl2, 0, sizeof(cs->h_dl2));
        memset(cs->gate_env2, 0, sizeof(cs->gate_env2));
        memset(cs->xo_lp, 0, sizeof(cs->xo_lp));
        memset(cs->xo_hp, 0, sizeof(cs->xo_hp));
        memset(cs->xo_lp2, 0, sizeof(cs->xo_lp2));
        memset(cs->xo_hp2, 0, sizeof(cs->xo_hp2));
    }
}

void hx_apply(HxState *s, const HxPreset *in)
{
    HxPreset p = *in;
    hx_preset_clamp(&p);
    int changed_os = s->rt_ready &&
        (p.oversample != s->cur.oversample || p.hp_hz != s->cur.hp_hz ||
         p.phase_hz != s->cur.phase_hz);
    int changed_bands = s->rt_ready && p.bands != s->cur.bands;
    s->cur = p;
    s->tgt = p;
    s->bb_smooth = p.bb;
    int k = 0;
    while ((1 << k) < p.oversample) k++;
    s->os_stages = k;
    s->dry_lat = hx_os_latency(1 << k);
    prepare_delay(s);
    design_filters(s, &p);
    s->hpf_c = s->hpf_tgt;
    s->ap_c = s->ap_tgt;
    s->bb_lp_c = s->bb_lp_tgt;
    s->bb_res_c = s->bb_res_tgt;
    s->bb_ap_c = s->bb_ap_tgt;
    if (changed_os) {
        /* avoid stale halfband history when the rate topology changes */
        reset_os_state(s);
    }
    if (changed_bands) reset_split_state(s);
    s->rt_ready = 1;
    s->rt_active = 0;
}

void hx_apply_rt(HxState *s, const HxPreset *in)
{
    HxPreset p = *in;
    hx_preset_clamp(&p);
    if (!s->rt_ready) { hx_apply(s, &p); return; }
    s->tgt = p;
    s->rt_active = 1;
}

static void blend_preset(HxPreset *d, const HxPreset *t, float a)
{
#define BL(f) d->f = d->f + (t->f - d->f) * a
    BL(input_db);
    BL(ax_mix);
    BL(output_db);
    BL(noise);
    BL(bb);
#undef BL
}

static int preset_converged(const HxPreset *d, const HxPreset *t)
{
    return fabsf(d->input_db - t->input_db) < 1e-4f &&
           fabsf(d->ax_mix - t->ax_mix) < 1e-4f &&
           fabsf(d->output_db - t->output_db) < 1e-4f &&
           fabsf(d->noise - t->noise) < 1e-4f &&
           fabsf(d->bb - t->bb) < 1e-4f;
}

static void control_update(HxState *s)
{
    const HxPreset *t = &s->tgt;
    const HxPreset *c = &s->cur;
    int topo = t->mode != c->mode || t->mains_hz != c->mains_hz ||
               t->oversample != c->oversample || t->stereo != c->stereo ||
               t->linear_phase != c->linear_phase ||
               t->hp_hz != c->hp_hz || t->phase_hz != c->phase_hz ||
               t->bb_freq != c->bb_freq ||
               t->drive_db != c->drive_db || t->bias != c->bias ||
               t->thresh_db != c->thresh_db ||
               t->bands != c->bands || t->split_hz != c->split_hz ||
               t->split2_hz != c->split2_hz ||
               t->hi_mix != c->hi_mix || t->mid_mix != c->mid_mix ||
               /* per-band overrides apply like drive_db/thresh_db above:
                * instantly (topology), not in the ~10 ms blend */
               t->lo_drive != c->lo_drive || t->hi_drive != c->hi_drive ||
               t->mid_drive != c->mid_drive ||
               t->lo_thresh != c->lo_thresh || t->hi_thresh != c->hi_thresh ||
               t->mid_thresh != c->mid_thresh;
    if (topo) { hx_apply(s, t); return; }

    float a = (float)(1.0 - exp(-HX_CTRL / (0.010 * (double)s->fs)));
    blend_preset(&s->cur, &s->tgt, a);
    s->cur.meter = s->tgt.meter;
    if (preset_converged(&s->cur, &s->tgt)) {
        s->cur = s->tgt;
        s->rt_active = 0;
    }
}

int hx_init(HxState *s, int fs, int ch)
{
    if (!s) return -1;
    /* Below ~1 kHz the 20 Hz DC blocker pole (R = 1 - 2*pi*20/fs) turns
     * negative and the envelope/gate time constants collapse; above 768 kHz
     * the biquads and halfband kernels are outside their design range. */
    if (fs < 1000 || fs > 768000) return -1;
    build_kernels();
    memset(s, 0, sizeof(*s));
    s->fs = fs;
    s->ch = ch == 1 ? 1 : 2;
    HxPreset def;
    hx_preset_default(&def);
    hx_apply(s, &def);
    /* distinct deterministic noise seeds per channel */
    s->c[0].rng = 0x9e3779b9u;
    s->c[1].rng = 0x85ebca6bu;
    /* no audio processed yet: silence, not 0 dBFS */
    for (int c = 0; c < HX_MAX_CH; ++c) {
        s->in_level_db[c] = s->out_level_db[c] = s->ax_level_db[c] = -120.0f;
        s->in_peak_db[c] = s->out_peak_db[c] = s->ax_peak_db[c] = -120.0f;
    }
    /* first hx_apply_rt after init applies instantly (CLI-equivalent) */
    s->rt_ready = 0;
    s->rt_active = 0;
    return 0;
}

/* ---- processing --------------------------------------------------------- */

static inline float next_white(HxCh *c)
{
    uint32_t x = c->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    c->rng = x;
    return (float)((int32_t)x) * (1.0f / 2147483648.0f);
}

static inline float dc_block(double *x1, double *y1, float x, float R)
{
    float y = x - (float)*x1 + R * (float)*y1;
    *x1 = x;
    *y1 = y;
    return y;
}

/* One sample of the symmetric linear-phase FIR (direct convolution over
 * the circular input history, exploiting the coefficient symmetry). */
static inline float fir_tick(HxCh *cs, const HxState *s, float x)
{
    cs->fir_hist[cs->fir_pos & (HX_FIR_HIST - 1)] = x;
    int center = cs->fir_pos - HX_FIR_D;
    cs->fir_pos++;
    const float *hist = cs->fir_hist;
    const float *coef = s->fir_coef;
    /* four partial sums (fixed order, so chunk-invariant) to break the
     * single-accumulator dependency chain on the 512 symmetric pairs */
    float a0 = coef[HX_FIR_D] * hist[center & (HX_FIR_HIST - 1)];
    float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    int m = 1;
    for (; m + 3 <= HX_FIR_D; m += 4) {
        a0 += coef[HX_FIR_D - m] *
              (hist[(center - m) & (HX_FIR_HIST - 1)] +
               hist[(center + m) & (HX_FIR_HIST - 1)]);
        a1 += coef[HX_FIR_D - m - 1] *
              (hist[(center - m - 1) & (HX_FIR_HIST - 1)] +
               hist[(center + m + 1) & (HX_FIR_HIST - 1)]);
        a2 += coef[HX_FIR_D - m - 2] *
              (hist[(center - m - 2) & (HX_FIR_HIST - 1)] +
               hist[(center + m + 2) & (HX_FIR_HIST - 1)]);
        a3 += coef[HX_FIR_D - m - 3] *
              (hist[(center - m - 3) & (HX_FIR_HIST - 1)] +
               hist[(center + m + 3) & (HX_FIR_HIST - 1)]);
    }
    for (; m <= HX_FIR_D; ++m) {
        a0 += coef[HX_FIR_D - m] *
              (hist[(center - m) & (HX_FIR_HIST - 1)] +
               hist[(center + m) & (HX_FIR_HIST - 1)]);
    }
    return (a0 + a1) + (a2 + a3);
}

/* The exciter band filter: the 2nd-order Butterworth biquad, or (with
 * linear_phase on) the zero-phase FIR of the same magnitude. Both filter
 * states advance every sample either way (the FIR history is just stored
 * while the biquad runs, the biquad ticked while the FIR runs), so a live
 * linear_phase switch starts from settled state on both sides; the only
 * transient is the band signal's own phase/magnitude step. */
static inline float exciter_band(HxState *s, HxCh *cs, float x)
{
    float h_min = bq_tick(&s->hpf_c, &cs->hpf, x);
    if (s->cur.linear_phase) return fir_tick(cs, s, x);
    cs->fir_hist[cs->fir_pos & (HX_FIR_HIST - 1)] = x;
    cs->fir_pos++;
    return h_min;
}

static void process_chunk(HxState *s, float *buf, int frames,
                          double *in_sq, double *out_sq, double *ax_sq,
                          float *in_pk, float *out_pk, float *ax_pk)
{
    const HxPreset *p = &s->cur;
    const int ch = s->ch;
    const int stages = s->os_stages;
    const float in_gain = powf(10.0f, p->input_db / 20.0f);
    const float out_gain = powf(10.0f, p->output_db / 20.0f);
    const float mix = p->ax_mix * 0.1f;
    const float hi_mix = p->hi_mix * 0.1f;
    const float mid_mix = p->mid_mix * 0.1f;
    const int nbands = p->bands == 3 ? 3 : (p->bands == 2 ? 2 : 1);
    const float noise_amp = (p->noise / 10.0f) * HX_NOISE_WHITE;
    const float drive = powf(10.0f, p->drive_db / 20.0f);
    const float tanh_bias = tanhf(p->bias);
    const float sech2 = 1.0f - tanh_bias * tanh_bias;
    const float denom = drive * sech2 > 1e-6f ? drive * sech2 : 1e-6f;
    const float bp_tanh_bias = tanhf(0.2f);
    const float bp_denom = 1.5f * (1.0f - bp_tanh_bias * bp_tanh_bias);
    const float th_lin = powf(10.0f, p->thresh_db / 20.0f);
    const float hi_lin = th_lin * powf(10.0f, HX_GATE_RANGE_DB / 20.0f);
    const float th_span = hi_lin - th_lin > 1e-12f ? hi_lin - th_lin : 1e-12f;
    /* per-band (bands >= 2) effective drive/threshold, by sub-band slot
     * (bands = 2: 0 = low, 1 = high; bands = 3: 0 = low, 1 = mid, 2 =
     * high): the sub-band override when set, else the shared
     * drive_db/thresh_db. Computed with exactly the formulas above, so
     * inherit is bit-identical to the pre-override path; the bands = 1
     * path below never reads these. */
    float drive_b[3], denom_b[3], th_lin_b[3], th_span_b[3];
    for (int b = 0; b < 3; ++b) {
        float edb = b == 0 ? (p->lo_drive == HX_DRIVE_INHERIT ? p->drive_db : p->lo_drive)
                  : (nbands == 3 && b == 1)
                           ? (p->mid_drive == HX_DRIVE_INHERIT ? p->drive_db : p->mid_drive)
                           : (p->hi_drive == HX_DRIVE_INHERIT ? p->drive_db : p->hi_drive);
        float et = b == 0 ? (p->lo_thresh == HX_THRESH_INHERIT ? p->thresh_db : p->lo_thresh)
                 : (nbands == 3 && b == 1)
                           ? (p->mid_thresh == HX_THRESH_INHERIT ? p->thresh_db : p->mid_thresh)
                           : (p->hi_thresh == HX_THRESH_INHERIT ? p->thresh_db : p->hi_thresh);
        drive_b[b] = powf(10.0f, edb / 20.0f);
        denom_b[b] = drive_b[b] * sech2 > 1e-6f ? drive_b[b] * sech2 : 1e-6f;
        th_lin_b[b] = powf(10.0f, et / 20.0f);
        float hi_b = th_lin_b[b] * powf(10.0f, HX_GATE_RANGE_DB / 20.0f);
        th_span_b[b] = hi_b - th_lin_b[b] > 1e-12f ? hi_b - th_lin_b[b] : 1e-12f;
    }
    const float dc_R = 1.0f - (float)(2.0 * M_PI * 20.0 / (double)s->fs);
    const float env_att = (float)exp(-1.0 / (0.0008 * (double)s->fs));
    const float env_rel = (float)exp(-1.0 / (0.120 * (double)s->fs));
    const float bb_env_att = env_att; /* 0.8 ms, as the exciter gate */
    const float bb_env_rel = (float)exp(-1.0 / (0.250 * (double)s->fs));
    const float bb_smooth_step = (float)(1.0 - exp(-1.0 / (0.002 * (double)s->fs)));
    const double hum_w = p->mains_hz == 50 || p->mains_hz == 60
        ? 2.0 * M_PI * (double)p->mains_hz / (double)s->fs : 0.0;

    const int ms = ch == 2 && p->stereo == HX_STEREO_MS;
    for (int n = 0; n < frames; ++n) {
        /* round the block-blended bb with a per-frame 2 ms one-pole so a
         * live ramp has no 64-frame steps; a no-op for static presets
         * (hx_apply sets bb_smooth = bb exactly) */
        s->bb_smooth += (p->bb - s->bb_smooth) * bb_smooth_step;

        /* input gain in the L/R domain, then (in MS mode) the mid/side
         * transform: internal channel 0 carries M, channel 1 carries S,
         * through exactly the per-channel machinery LR mode uses on L/R.
         * Mono (ch == 1) ignores the stereo setting. */
        float x_lr[HX_MAX_CH] = {0.0f, 0.0f};
        float x_int[HX_MAX_CH] = {0.0f, 0.0f};
        for (int c = 0; c < ch; ++c) {
            float raw = buf[(size_t)n * ch + c];
            if (!isfinite(raw)) raw = 0.0f;
            x_lr[c] = raw * in_gain;
        }
        if (ms) {
            x_int[0] = 0.5f * (x_lr[0] + x_lr[1]);
            x_int[1] = 0.5f * (x_lr[0] - x_lr[1]);
        } else {
            for (int c = 0; c < ch; ++c) x_int[c] = x_lr[c];
        }

        float y_int[HX_MAX_CH] = {0.0f, 0.0f};
        float ax_int[HX_MAX_CH] = {0.0f, 0.0f};
        for (int c = 0; c < ch; ++c) {
            HxCh *cs = &s->c[c];
            float x = x_int[c];

            float wet, wet_ap;
            if (p->bands >= 2) {
                /* multi-band: split the exciter band with LR4 crossovers
                 * (two cascaded Butterworth sections per side), then run a
                 * complete gate/shaper chain per sub-band. bands = 2 is
                 * the single split at split_hz (low = LP4(split)(h), high
                 * = HP4(split)(h), exactly as before). bands = 3 is the
                 * two-crossover tree low = LP4(split)(h), mid =
                 * LP4(split2)(HP4(split)(h)), high =
                 * HP4(split2)(HP4(split)(h)): the HP4(split) intermediate
                 * feeds both split2 sides (each crossover pair sums to an
                 * allpass; the nested sum dips between the crossovers).
                 * The DC blocker runs once, on the mode-weighted
                 * sum, before the MIX2 allpass (BP tracks the unweighted
                 * sum, as the AX path does, so its state stays settled
                 * when the mode flips). */
                float h = exciter_band(s, cs, x);
                float hbnd[3] = {0.0f, 0.0f, 0.0f};
                float hp_split = bq_tick(&s->xo_hp_c, &cs->xo_hp[0], h);
                hp_split = bq_tick(&s->xo_hp_c, &cs->xo_hp[1], hp_split);
                hbnd[0] = bq_tick(&s->xo_lp_c, &cs->xo_lp[0], h);
                hbnd[0] = bq_tick(&s->xo_lp_c, &cs->xo_lp[1], hbnd[0]);
                if (nbands == 3) {
                    hbnd[1] = bq_tick(&s->xo_lp2_c, &cs->xo_lp2[0], hp_split);
                    hbnd[1] = bq_tick(&s->xo_lp2_c, &cs->xo_lp2[1], hbnd[1]);
                    hbnd[2] = bq_tick(&s->xo_hp2_c, &cs->xo_hp2[0], hp_split);
                    hbnd[2] = bq_tick(&s->xo_hp2_c, &cs->xo_hp2[1], hbnd[2]);
                } else {
                    hbnd[1] = hp_split;
                }
                float wet_b[3] = {0.0f, 0.0f, 0.0f};
                for (int b = 0; b < nbands; ++b) {
                    float a = fabsf(hbnd[b]);
                    cs->gate_env2[b] = a > cs->gate_env2[b]
                        ? a + env_att * (cs->gate_env2[b] - a)
                        : a + env_rel * (cs->gate_env2[b] - a);
                    float gb = (float)((cs->gate_env2[b] - th_lin_b[b]) / th_span_b[b]);
                    if (gb < 0.0f) gb = 0.0f; else if (gb > 1.0f) gb = 1.0f;
                    gb = gb * gb * (3.0f - 2.0f * gb);
                    float fb = shape_os(cs->up2[b], cs->dn2[b], hbnd[b],
                                        stages, drive_b[b], tanh_bias, denom_b[b]);
                    float hb_d = delay_tick(&cs->h_dl2[b], hbnd[b],
                                            s->lat_i, s->lat_span, s->lat_w);
                    wet_b[b] = hb_d + gb * (fb - hb_d);
                }
                float wght[3];
                if (p->mode == HX_MODE_MIX1 || p->mode == HX_MODE_MIX2) {
                    wght[0] = mix;
                    wght[1] = nbands == 3 ? mid_mix : hi_mix;
                    wght[2] = hi_mix;
                } else {
                    wght[0] = 1.0f; wght[1] = 1.0f; wght[2] = 1.0f;
                }
                float wet_sum = wght[0] * wet_b[0];
                for (int b = 1; b < nbands; ++b)
                    wet_sum += wght[b] * wet_b[b];
                wet = dc_block(&cs->dc_x1, &cs->dc_y1, wet_sum, dc_R);
                wet_ap = bq_tick(&s->ap_c, &cs->ap, wet);
            } else {
                /* exciter band + envelope/gate */
                float h = exciter_band(s, cs, x);
                float a = fabsf(h);
                cs->gate_env = a > cs->gate_env ? a + env_att * (cs->gate_env - a)
                                                : a + env_rel * (cs->gate_env - a);
                float g = (float)((cs->gate_env - th_lin) / th_span);
                if (g < 0.0f) g = 0.0f; else if (g > 1.0f) g = 1.0f;
                g = g * g * (3.0f - 2.0f * g);

                /* nonlinear harmonic creator (oversampled, latency L) and its
                 * linear band reference delayed by the same L */
                float f = shape_os(cs->up, cs->dn, h, stages, drive, tanh_bias, denom);
                float h_d = delay_tick(&cs->h_dl, h,
                                       s->lat_i, s->lat_span, s->lat_w);
                wet = h_d + g * (f - h_d);
                wet = dc_block(&cs->dc_x1, &cs->dc_y1, wet, dc_R);
                wet_ap = bq_tick(&s->ap_c, &cs->ap, wet);
            }

            /* dry path, aligned to the oversampler (+ FIR delay when
             * linear_phase is on, so dry and wet stay sample-aligned) */
            float dry_d = delay_tick(&cs->dry_dl, x,
                                     s->dry_lat_i, s->dry_lat_span,
                                     s->dry_lat_w);

            /* Big Bottom sidechain: tapped from the delay-aligned dry
             * signal so it sums in phase with the main path. The filter
             * state runs even at bb = 0 (only the mix is skipped below),
             * so a live bb ramp starts from a settled sidechain. The
             * soft compressor gain 1/sqrt(1+(env/ref)^2) boosts quiet
             * lows most and bounds the sidechain at ref*scale. */
            float bb_sig = 0.0f;
            {
                float v = bq_tick(&s->bb_lp_c, &cs->bb_lp, dry_d);
                v = bq_tick(&s->bb_res_c, &cs->bb_res, v);
                v = bq_tick(&s->bb_ap_c, &cs->bb_ap, v);
                float a = fabsf(v);
                cs->bb_env = a > cs->bb_env
                    ? a + bb_env_att * (cs->bb_env - a)
                    : a + bb_env_rel * (cs->bb_env - a);
                float r = (float)(cs->bb_env * (1.0 / HX_BB_REF));
                if (r > 1e4f) r = 1e4f;
                float g = 1.0f / sqrtf(1.0f + r * r);
                bb_sig = v * g * (s->bb_smooth * HX_BB_SCALE);
            }

            float y;
            float ax_sig = 0.0f;
            switch (p->mode) {
            case HX_MODE_BP: {
                /* hardware bypass: lightly coloured amplifier path */
                float col = shape_norm(dry_d, 1.5f, bp_tanh_bias, bp_denom);
                col = dry_d + HX_BP_DEPTH * (col - dry_d);
                col = dc_block(&cs->bp_dc_x1, &cs->bp_dc_y1, col, dc_R);
                y = col;
                break;
            }
            case HX_MODE_MIX2: {
                /* bands>=2: wet_ap already carries the per-band weights */
                float g2 = p->bands >= 2 ? HX_MIX2_SCALE : mix * HX_MIX2_SCALE;
                y = dry_d + g2 * wet_ap;
                ax_sig = g2 * wet_ap;
                break;
            }
            case HX_MODE_AX:
                y = wet;
                ax_sig = wet;
                break;
            case HX_MODE_MIX1:
            default:
                /* bands>=2: wet already is the weighted, DC-blocked sum */
                if (p->bands >= 2) { y = dry_d + wet; ax_sig = wet; }
                else { y = dry_d + mix * wet; ax_sig = mix * wet; }
                break;
            }

            /* Big Bottom mixes back into the main signal (all modes,
             * before the analog add-ons and output gain); skipped
             * entirely at bb = 0 so the output stays bit-identical. */
            if (p->bb > 0.0f) y += bb_sig;

            y_int[c] = y;
            ax_int[c] = ax_sig;
        }

        /* Reconstruct the L/R pair (a pass-through copy in LR/mono mode,
         * which keeps the LR arithmetic below bit-identical to before).
         * The output gain is linear, so applying it after reconstruction
         * here is the M/S-domain output gain of the path above. */
        float y_lr[HX_MAX_CH] = {0.0f, 0.0f};
        float ax_lr[HX_MAX_CH] = {0.0f, 0.0f};
        if (ms) {
            y_lr[0] = y_int[0] + y_int[1];
            y_lr[1] = y_int[0] - y_int[1];
            ax_lr[0] = ax_int[0] + ax_int[1];
            ax_lr[1] = ax_int[0] - ax_int[1];
        } else {
            for (int c = 0; c < ch; ++c) { y_lr[c] = y_int[c]; ax_lr[c] = ax_int[c]; }
        }

        /* The analog add-ons stay in the L/R domain: channel c's noise
         * generator and hum phase are the same ones LR mode uses for
         * channel c, whatever the exciter path just processed, so
         * toggling stereo never changes the hiss/hum sequence. Metering
         * is likewise reported in the L/R domain. */
        for (int c = 0; c < ch; ++c) {
            HxCh *cs = &s->c[c];
            float *px = &buf[(size_t)n * ch + c];
            float x = x_lr[c];
            float ax_sig = ax_lr[c];

            /* modeled analog hiss */
            float nz = 0.0f;
            if (noise_amp > 0.0f) {
                float w = next_white(cs);
                cs->noise_lp += HX_NOISE_LP * (w - cs->noise_lp);
                nz = cs->noise_lp * noise_amp;
            }
            /* modeled power-supply hum */
            float hum = 0.0f;
            if (hum_w > 0.0) {
                double ph = cs->hum_phase + (c ? 0.35 : 0.0);
                hum = (float)(0.00050 * sin(ph) + 0.00018 * sin(2.0 * ph + 0.3)
                              + 0.00008 * sin(3.0 * ph + 1.1));
                cs->hum_phase += hum_w;
                if (cs->hum_phase > 2.0 * M_PI) cs->hum_phase -= 2.0 * M_PI;
            }

            float out = (y_lr[c] + nz + hum) * out_gain;
            if (!isfinite(out)) out = 0.0f;
            *px = out;

            /* metering */
            double xd = (double)x, yd = (double)out, ad = (double)(ax_sig * out_gain);
            in_sq[c] += xd * xd;
            out_sq[c] += yd * yd;
            ax_sq[c] += ad * ad;
            float axa = fabsf((float)ad);
            float ax_in = fabsf(x), ax_out = fabsf(out);
            if (ax_in > in_pk[c]) in_pk[c] = ax_in;
            if (ax_out > out_pk[c]) out_pk[c] = ax_out;
            if (axa > ax_pk[c]) ax_pk[c] = axa;
        }
    }
}

void hx_process(HxState *s, float *buf, int frames)
{
    if (!s || !buf || frames <= 0) return;
    double in_sq[HX_MAX_CH] = {0}, out_sq[HX_MAX_CH] = {0}, ax_sq[HX_MAX_CH] = {0};
    float in_pk[HX_MAX_CH] = {0}, out_pk[HX_MAX_CH] = {0}, ax_pk[HX_MAX_CH] = {0};
    int done = 0;
    while (done < frames) {
        int n = frames - done;
        if (n > HX_CTRL) n = HX_CTRL;
        if (s->rt_active) control_update(s);
        process_chunk(s, buf + (size_t)done * s->ch, n,
                      in_sq, out_sq, ax_sq, in_pk, out_pk, ax_pk);
        done += n;
    }
    for (int c = 0; c < s->ch; ++c) {
        double n = (double)frames;
        s->in_level_db[c] = (float)(10.0 * log10(in_sq[c] / n + 1e-24));
        s->out_level_db[c] = (float)(10.0 * log10(out_sq[c] / n + 1e-24));
        s->ax_level_db[c] = (float)(10.0 * log10(ax_sq[c] / n + 1e-24));
        s->in_peak_db[c] = (float)(20.0 * log10((double)in_pk[c] + 1e-12));
        s->out_peak_db[c] = (float)(20.0 * log10((double)out_pk[c] + 1e-12));
        s->ax_peak_db[c] = (float)(20.0 * log10((double)ax_pk[c] + 1e-12));
    }
}
