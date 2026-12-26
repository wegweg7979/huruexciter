/* huruexciter_dsp.h - Aphex-style aural exciter DSP core (pure C).
 *
 * Models the Wikipedia "Exciter (effect)" / Aphex Aural Exciter principle:
 * the input is split into a dry path and an exciter path. The exciter path
 * is band-limited by a high-pass filter (the frequency-dependent phase shift
 * of the original circuit), passed through an asymmetric harmonic creator
 * below/above a threshold (low-order odd and even harmonics, dynamically
 * more on louder/transient material) and then blended back:
 *
 *   BP    - hardware bypass: subtle amplifier coloration, no excitement
 *   MIX1  - clean parallel blend      out = dry + mix * wet
 *   MIX2  - phase-shifted blend       out = dry + 0.45*mix * allpass(wet)
 *   AX    - auxiliary send (100% wet, high-passed, AX MIX ignored)
 *
 * The analog panel add-ons are modeled too: hiss noise (off..orig) and
 * power-supply hum (off / 50 / 60 Hz).
 *
 * Big Bottom (bb, later Aphex units) is a per-channel low-frequency
 * sidechain tapped from the delay-aligned dry signal (after the input
 * gain): tuneable low-pass -> resonant sustain / allpass phase shaper ->
 * compressor, mixed back after the mode blend. bb = 0 bypasses it.
 *
 * Two-band mode (`bands = 2`, preset/CLI tuning): the exciter band h is
 * split at split_hz by a complementary Linkwitz-Riley 4th-order crossover
 * (two cascaded 2nd-order Butterworth LP/HP sections). Each sub-band runs
 * its own gate and oversampled harmonic creator and gets its own harmonic
 * amount (the low band uses ax_mix, the high band hi_mix). bands = 1 (the
 * default) is the single-band path above, bit-identical.
 *
 * Three-band mode (`bands = 3`): a two-crossover LR4 tree splits h at
 * split_hz and split2_hz into low = LP4(split)(h), mid =
 * LP4(split2)(HP4(split)(h)) and high = HP4(split2)(HP4(split)(h)). Each
 * crossover pair (LP4 + HP4) sums to an allpass, but the nested
 * three-band sum is not flat between the crossovers (measured dip about
 * -1.6 dB for split 2500 / split2 6000 Hz). Each sub-band runs its own
 * gate/shaper chain with its own amount (ax_mix / mid_mix / hi_mix).
 * bands = 2 is bit-identical to the two-band build above.
 *
 * Per-band tuning (`bands = 2`/`3` only): lo_drive/hi_drive (and mid_drive
 * with bands = 3) and lo_thresh/hi_thresh (and mid_thresh) optionally
 * override drive_db/thresh_db per sub-band. The sentinel values
 * HX_DRIVE_INHERIT / HX_THRESH_INHERIT mean "inherit the shared drive_db /
 * thresh_db", so an absent key (the default) is exactly the pre-override
 * behaviour. With bands = 1 the overrides are unused.
 *
 * Linear-phase mode (`linear_phase = on`, preset/CLI tuning): the 2nd-order
 * Butterworth high-pass is replaced by a zero-phase (linear-phase) FIR with
 * the same magnitude response and a fixed delay of HX_FIR_D samples; the dry
 * path's alignment delay grows by that D so dry and wet stay aligned, and
 * the total latency grows by D. linear_phase = off (the default) is the
 * minimum-phase biquad above, bit-identical.
 *
 * Stereo mode (`stereo`, preset/CLI tuning, not on the hardware face):
 * LR (default) runs the path above per L/R channel. MS transforms each
 * frame to M = (L+R)/2, S = (L-R)/2, runs the whole exciter path
 * (including Big Bottom) on M as channel 0 and S as channel 1, and
 * reconstructs L = M' + S', R = M' - S'. The modeled hiss/hum stay in
 * the L/R domain (same per-channel generators as LR), so toggling the
 * mode never changes the noise model. Mono ignores the setting.
 */
#ifndef HURUEXCITER_DSP_H
#define HURUEXCITER_DSP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HX_MAX_CH 2

typedef enum {
    HX_MODE_BP = 0,   /* hardware bypass (colored, not a true bypass) */
    HX_MODE_MIX1,     /* clean parallel insert blend */
    HX_MODE_MIX2,     /* original mix mode: phase-shifted blend */
    HX_MODE_AX,       /* 100% wet aux send, ax_mix ignored */
    HX_MODE_COUNT
} HxMode;

typedef enum {
    HX_METER_IN = 0,
    HX_METER_OUT,
    HX_METER_AX,
    HX_METER_COUNT
} HxMeter;

typedef enum {
    HX_STEREO_LR = 0, /* per-channel L/R processing (default) */
    HX_STEREO_MS,     /* mid/side: the exciter path runs on M=(L+R)/2 and
                       * S=(L-R)/2, reconstructed at the end; the analog
                       * hiss/hum stay in the L/R domain */
    HX_STEREO_COUNT
} HxStereo;

/* Per-band override sentinels: far outside the valid ranges so ordinary
 * out-of-range values still clamp in (drive < 0 -> 0, thresh > 0 -> 0)
 * while the sentinel itself survives hx_preset_clamp() and reads back as
 * "inherit" in preset text. */
#define HX_DRIVE_INHERIT  (-1000.0f) /* lo_drive/mid_drive/hi_drive: use drive_db */
#define HX_THRESH_INHERIT (1000.0f)  /* lo_thresh/mid_thresh/hi_thresh: use thresh_db */

typedef struct {
    int mode;            /* HxMode */
    float input_db;      /* -18..+18 input gain */
    float ax_mix;        /* 0..10 amount of excitement (MIX1/MIX2 only) */
    float output_db;     /* -18..+18 output gain */
    int meter;           /* HxMeter, window/display state only */
    float noise;         /* 0..10 analog noise level (0 = off, 10 = orig) */
    int mains_hz;        /* 0 = off, 50 or 60 Hz hum */

    /* model tuning (fixed on the hardware; exposed for presets / CLI) */
    float hp_hz;         /* exciter high-pass corner (200..6000 Hz) */
    float drive_db;      /* harmonic-creator drive (0..30 dB) */
    float bias;          /* waveshaper asymmetry (0..0.8) */
    float thresh_db;     /* harmonic gate threshold (-60..0 dBFS) */
    float phase_hz;      /* MIX2 allpass centre (400..4000 Hz) */
    int oversample;      /* harmonic-creator oversampling: 1, 2 or 4 */
    int stereo;          /* HxStereo: LR (0, default) or MS (1) */
    float bb;            /* Big Bottom amount (0..10, 0 = off) */
    float bb_freq;       /* Big Bottom low-pass tune (50..190 Hz) */
    int bands;           /* exciter sub-bands: 1 (default), 2 or 3 */
    float split_hz;      /* low crossover frequency (500..10000 Hz; bands>=2) */
    float split2_hz;     /* mid/high crossover (500..10000 Hz, bands=3 only;
                            clamped above split_hz, see hx_preset_clamp) */
    float hi_mix;        /* high-band harmonic amount (0..10, bands>=2 only) */
    float mid_mix;       /* mid-band harmonic amount (0..10, bands=3 only) */
    int linear_phase;    /* 0 = minimum-phase HPF (default), 1 = zero-phase FIR HPF */
    float lo_drive;      /* low-band drive override (0..30 dB, bands>=2 only;
                            HX_DRIVE_INHERIT = use drive_db, the default) */
    float hi_drive;      /* high-band drive override (same range / sentinel) */
    float mid_drive;     /* mid-band drive override (bands=3 only, same sentinel) */
    float lo_thresh;     /* low-band gate threshold override (-60..0 dBFS,
                            bands>=2 only; HX_THRESH_INHERIT = use thresh_db) */
    float hi_thresh;     /* high-band gate threshold override (same range) */
    float mid_thresh;    /* mid-band gate threshold override (bands=3 only) */
} HxPreset;

/* Linear-phase exciter high-pass: a fixed odd-length symmetric FIR with the
 * 2nd-order Butterworth magnitude at hp_hz (frequency-sampled, Kaiser
 * tapered). Its group delay is HX_FIR_D samples at any sample rate. */
#define HX_FIR_N 1025
#define HX_FIR_D ((HX_FIR_N - 1) / 2)
#define HX_FIR_HIST 2048 /* power of two > HX_FIR_N (circular input history) */

/* ---- biquads ------------------------------------------------------------ */

typedef struct { double b0, b1, b2, a1, a2; } HxBqC;
typedef struct { double z1, z2; } HxBqS;

/* ---- halfband oversampler ---------------------------------------------- */

#define HX_HB_M 64
typedef struct {
    float hist[HX_HB_M], hist2[HX_HB_M];
    int pos;
} HxHb;

/* Delay line for the fractional (Lanczos) alignment delays. Sized to hold
 * the longest alignment: the linear-phase FIR delay HX_FIR_D plus the
 * oversampler latency (the dry path in linear-phase mode). */
#define HX_DELAY_N 1024
typedef struct {
    float v[HX_DELAY_N];
    int pos;
} HxDelay;

/* ---- per-channel state -------------------------------------------------- */

typedef struct {
    HxBqS hpf;
    HxBqS ap;
    HxBqS bb_lp, bb_res, bb_ap; /* Big Bottom sidechain filters */
    double bb_env;              /* Big Bottom compressor envelope */
    double dc_x1, dc_y1;       /* wet DC blocker */
    double bp_dc_x1, bp_dc_y1; /* BP coloration DC blocker */
    double gate_env;           /* peak envelope of the high-passed band */
    HxHb up[3], dn[3];         /* oversampled shaper */
    float fir_hist[HX_FIR_HIST]; /* linear-phase FIR input history */
    int fir_pos;
    HxDelay dry_dl;            /* dry delay line aligned to oversampler (+ FIR) */
    HxDelay h_dl;              /* linear band delay line (oversampler only) */
    /* multi-band (bands >= 2) state: LR4 crossover sections (xo_lp/xo_hp
     * at split_hz, xo_lp2/xo_hp2 at split2_hz for bands = 3) and a complete
     * gate/shaper/delay chain per sub-band position (bands = 2: 0 = low,
     * 1 = high; bands = 3: 0 = low, 1 = mid, 2 = high). This state is not
     * advanced when bands = 1, so the single-band path above is
     * bit-identical to a build without the mode. */
    HxBqS xo_lp[2], xo_hp[2], xo_lp2[2], xo_hp2[2];
    double gate_env2[3];
    HxHb up2[3][3], dn2[3][3];
    HxDelay h_dl2[3];
    uint32_t rng;              /* analog noise PRNG */
    float noise_lp;            /* hiss colouring one-pole */
    double hum_phase;          /* mains phase */
} HxCh;

typedef struct {
    int fs, ch;
    HxPreset cur, tgt;
    int rt_ready, rt_active;
    float bb_smooth; /* per-frame smoothing of cur.bb (rounds the 64-frame
                      * control steps for a click-free live bb ramp) */

    HxBqC hpf_c, ap_c;
    HxBqC hpf_tgt, ap_tgt;
    HxBqC bb_lp_c, bb_res_c, bb_ap_c;
    HxBqC bb_lp_tgt, bb_res_tgt, bb_ap_tgt;
    HxBqC xo_lp_c, xo_hp_c; /* LR4 crossover at split_hz (bands >= 2) */
    HxBqC xo_lp2_c, xo_hp2_c; /* LR4 crossover at split2_hz (bands = 3 only) */
    float fir_coef[HX_FIR_N]; /* linear-phase FIR coefficients (hp_hz) */
    int os_stages;
    double dry_lat; /* oversampler latency only (the linear band alignment) */
    /* delay-line alignment: integer samples + fractional weights. lat_* is
     * the oversampler latency (bands h_dl/h_dl2); dry_* is lat_* plus the
     * linear-phase FIR delay when linear_phase is on (the dry path). */
    int lat_i, lat_span;
    float lat_w[8];
    int dry_lat_i, dry_lat_span;
    float dry_lat_w[8];

    HxCh c[HX_MAX_CH];

    /* last hx_process() call's metering (raw input after input gain, output,
     * and the exciter signal added to the mix) – all dBFS per channel */
    float in_level_db[HX_MAX_CH], out_level_db[HX_MAX_CH], ax_level_db[HX_MAX_CH];
    float in_peak_db[HX_MAX_CH], out_peak_db[HX_MAX_CH], ax_peak_db[HX_MAX_CH];
} HxState;

/* ---- lifecycle ---------------------------------------------------------- */

int  hx_init(HxState *s, int fs, int ch);
void hx_apply(HxState *s, const HxPreset *p);
/* Live change: continuous controls blend over ~10 ms, topology/model tuning
 * applies instantly. The first apply after init matches hx_apply(). */
void hx_apply_rt(HxState *s, const HxPreset *p);
/* Process `frames` interleaved frames in place. */
void hx_process(HxState *s, float *buf, int frames);

/* Latency in base-rate frames the harmonic-creator oversampler adds. */
double hx_os_latency(int os);
/* Total output latency in base-rate frames: the oversampler latency plus
 * HX_FIR_D when linear_phase is on (the FIR runs in the wet path before the
 * gate, so its delay is always present in that mode). */
double hx_total_latency(int os, int linear_phase);

/* ---- presets ------------------------------------------------------------ */

void hx_preset_default(HxPreset *p);
void hx_preset_clamp(HxPreset *p);
const char *hx_mode_name(int mode);
int  hx_mode_from_name(const char *name);
const char *hx_meter_name(int meter);
int  hx_meter_from_name(const char *name);
const char *hx_stereo_name(int stereo);
int  hx_stereo_from_name(const char *name);
const char *hx_linear_phase_name(int linear_phase);
int  hx_linear_phase_from_name(const char *name);
/* Parse a key = value preset file. Returns 0, or -1 with err filled. */
int  hx_preset_parse_file(const char *path, HxPreset *p, char *err, size_t errn);
/* Look up ./presets/NAME.exc then $XDG_CONFIG_HOME/huruexciter/presets/NAME.exc */
int  hx_preset_path(const char *name, char *buf, size_t n);
int  hx_preset_save_file(const char *path, const HxPreset *p);
void hx_preset_print(const HxPreset *p, void (*out)(const char *line, void *ud), void *ud);

#ifdef __cplusplus
}
#endif
#endif
