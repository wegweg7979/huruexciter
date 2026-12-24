/* huruexciter_shared.h - the one definition of the GUI <-> engine state.
 *
 * Both sides map $XDG_RUNTIME_DIR/huruexciter-<uid>.shared:
 *   - the GUI writes the full preset under a seqlock (`seq`);
 *   - the engine (window audio thread or LADSPA plugin) reads it per block
 *     and publishes levels/peaks/spectrum under `pseq`.
 */
#ifndef HURUEXCITER_SHARED_H
#define HURUEXCITER_SHARED_H

#include <stddef.h>
#include <stdint.h>

#include "glue_spectrum.h"
#include "huruexciter_dsp.h"

#define HX_BINS        GLUE_BINS
#define HX_FFT_N       GLUE_FFT_N
#define HX_SHARED_MAGIC 0x48584531u /* "HXE1" */
#define HX_SCHEMA       1u
#define HX_SHARED_SIZE  (1u * 1024u * 1024u)

typedef struct {
    unsigned int magic;
    int fs;
    uint32_t schema;

    /* ---- parameters, written by the GUI under `seq` ---- */
    volatile unsigned int seq;
    HxPreset preset;

    /* ---- what the engine is doing, written under `pseq` ---- */
    volatile unsigned int pseq;
    int running;
    int bypassed;
    unsigned long long frames;
    float in_level_db[HX_MAX_CH], out_level_db[HX_MAX_CH], ax_level_db[HX_MAX_CH];
    float in_peak_db[HX_MAX_CH], out_peak_db[HX_MAX_CH], ax_peak_db[HX_MAX_CH];
    float in_bins_db[HX_BINS];
    float out_bins_db[HX_BINS];
} HxShared;

#ifdef __cplusplus
extern "C" {
#endif

int hx_shared_default_path(char *buf, size_t n);
HxShared *hx_shared_open(const char *path, int create);
void hx_shared_close(HxShared *sh);
int hx_shared_initialised(const HxShared *sh);
int hx_shared_read_params(const HxShared *sh, HxPreset *out);
void hx_shared_write_params(HxShared *sh, const HxPreset *p);

/* Log-spaced spectrum engine (shared analyzer glue). */
typedef GlueSpec HxSpec;

static inline void hx_spec_init(HxSpec *sp, int fs) { glue_spec_init(sp, fs, GLUE_FFT_N, GLUE_BINS); }
static inline void hx_spec_reset(HxSpec *sp) { glue_spec_reset(sp); }
static inline int hx_spec_push(HxSpec *sp, const float *mono, int frames, float *bins_db)
{ return glue_spec_push(sp, mono, frames, bins_db); }
static inline double hx_bin_freq(int b) { return glue_bin_freq(b); }

#ifdef __cplusplus
}
#endif
#endif
