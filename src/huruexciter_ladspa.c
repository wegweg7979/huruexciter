/* huruexciter_ladspa.c - LADSPA wrapper around the huruexciter DSP core.
 *
 * One class:
 *   huruexciter_ax (unique id 25001) 2 in / 2 out / 1 control (Bypass)
 *
 * The preset lives in the mmap'd shared file the window writes
 * ($XDG_RUNTIME_DIR/huruexciter-<uid>.shared, $HURUEXCITER_SHARED overrides);
 * the plugin snapshots it at the top of every run() and calls hx_apply_rt()
 * when the sequence changed, so live edits need no PipeWire restart. It
 * publishes per-channel in/out/ax levels and peaks plus the spectrum back
 * into the same file for the window's VU meters and analyzer.
 */
#include "ladspa_min.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "huruexciter_dsp.h"
#include "huruexciter_shared.h"

#define HX_PLUGIN_CHUNK 512
#define HX_UNIQUE_ID 25001u

typedef struct {
    HxState dsp;
    HxSpec spec_in, spec_out;
    HxShared *shared;
    HxPreset preset_buf;
    char *shared_path;
    unsigned long fs;
    int ch;
    int ready;
    int bypassed;
    unsigned last_seq;
    unsigned long long frames;
    LADSPA_Data *port[8];
    float *buf;
    float *mono_in;
    float *mono_out;
    float in_bins[HX_BINS], out_bins[HX_BINS];
    int bins_valid;
    int has_meter;
    float in_level_db[HX_MAX_CH], out_level_db[HX_MAX_CH], ax_level_db[HX_MAX_CH];
    float in_peak_db[HX_MAX_CH], out_peak_db[HX_MAX_CH], ax_peak_db[HX_MAX_CH];
} Plugin;

static char *shared_path_new(void)
{
    char buf[512];
    if (hx_shared_default_path(buf, sizeof(buf)) != 0) return NULL;
    return strdup(buf);
}

static void attach_shared(Plugin *p)
{
    if (!p->shared_path) return;
    p->shared = hx_shared_open(p->shared_path, 1);
    if (p->shared) p->shared->fs = (int)p->fs;
}

static void publish(Plugin *p)
{
    HxShared *sh = p->shared;
    if (!sh) return;
    unsigned s = __atomic_load_n(&sh->pseq, __ATOMIC_RELAXED);
    __atomic_store_n(&sh->pseq, s + 1, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    sh->fs = (int)p->fs;
    sh->running = 1;
    sh->bypassed = p->bypassed;
    sh->frames = p->frames;
    if (p->has_meter) {
        for (int c = 0; c < HX_MAX_CH; ++c) {
            sh->in_level_db[c] = p->in_level_db[c];
            sh->out_level_db[c] = p->out_level_db[c];
            sh->ax_level_db[c] = p->ax_level_db[c];
            sh->in_peak_db[c] = p->in_peak_db[c];
            sh->out_peak_db[c] = p->out_peak_db[c];
            sh->ax_peak_db[c] = p->ax_peak_db[c];
        }
        p->has_meter = 0;
    }
    if (p->bins_valid) {
        memcpy((void *)sh->in_bins_db, p->in_bins, sizeof(p->in_bins));
        memcpy((void *)sh->out_bins_db, p->out_bins, sizeof(p->out_bins));
        p->bins_valid = 0;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&sh->pseq, s + 2, __ATOMIC_RELEASE);
}

static LADSPA_Handle hx_instantiate(const LADSPA_Descriptor *d, unsigned long SampleRate)
{
    (void)d;
    Plugin *p = (Plugin *)calloc(1, sizeof(Plugin));
    if (!p) return NULL;
    p->fs = SampleRate ? SampleRate : 48000;
    p->ch = 2;
    if (hx_init(&p->dsp, (int)p->fs, 2) != 0) { free(p); return NULL; }
    hx_spec_init(&p->spec_in, (int)p->fs);
    hx_spec_init(&p->spec_out, (int)p->fs);
    for (int b = 0; b < HX_BINS; ++b) {
        p->in_bins[b] = -120.0f;
        p->out_bins[b] = -120.0f;
    }
    p->buf = (float *)calloc(HX_PLUGIN_CHUNK * 2, sizeof(float));
    p->mono_in = (float *)calloc(HX_PLUGIN_CHUNK, sizeof(float));
    p->mono_out = (float *)calloc(HX_PLUGIN_CHUNK, sizeof(float));
    if (!p->buf || !p->mono_in || !p->mono_out) {
        free(p->buf); free(p->mono_in); free(p->mono_out); free(p);
        return NULL;
    }
    p->shared_path = shared_path_new();
    attach_shared(p);
    return p;
}

static void hx_connect_port(LADSPA_Handle inst, unsigned long port, LADSPA_Data *data)
{
    Plugin *p = (Plugin *)inst;
    if (p && port < 8) p->port[port] = data;
}

static void hx_activate(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (!p) return;
    if (p->shared) hx_shared_close(p->shared);
    p->shared = NULL;
    attach_shared(p);
    p->last_seq = 0;
    p->ready = 1;
}

static void hx_run(LADSPA_Handle inst, unsigned long SampleCount)
{
    Plugin *p = (Plugin *)inst;
    if (!p || !SampleCount) return;
    LADSPA_Data *inL = p->port[0], *inR = p->port[1];
    LADSPA_Data *outL = p->port[2], *outR = p->port[3];
    if (!inL || !inR || !outL || !outR) return;
    if (!p->shared && p->shared_path) attach_shared(p);

    int byp = p->port[4] && *p->port[4] > 0.5f;
    p->bypassed = byp;

    if (p->shared) {
        unsigned s = __atomic_load_n(&p->shared->seq, __ATOMIC_ACQUIRE);
        if (s != p->last_seq && !(s & 1u)) {
            if (hx_shared_read_params(p->shared, &p->preset_buf)) {
                hx_apply_rt(&p->dsp, &p->preset_buf);
                p->last_seq = s;
            }
        }
    }

    /* hx_process() reports the meters of its own call, and the host block
     * may be split into several plugin chunks: average the per-chunk linear
     * energy (weighted by chunk length) and keep the largest peak so the
     * published levels describe the whole run(), not just its last chunk. */
    double in_ms[HX_MAX_CH] = {0.0}, out_ms[HX_MAX_CH] = {0.0}, ax_ms[HX_MAX_CH] = {0.0};
    float in_pk[HX_MAX_CH], out_pk[HX_MAX_CH], ax_pk[HX_MAX_CH];
    for (int c = 0; c < HX_MAX_CH; ++c) {
        in_pk[c] = out_pk[c] = ax_pk[c] = -1000.0f;
    }
    unsigned long done = 0;
    int fresh = 0;
    while (done < SampleCount) {
        unsigned long n = SampleCount - done;
        if (n > HX_PLUGIN_CHUNK) n = HX_PLUGIN_CHUNK;
        if (byp) {
            /* true bypass: sample-transparent copy of the raw input */
            for (unsigned long i = 0; i < n; ++i) {
                outL[done + i] = inL[done + i];
                outR[done + i] = inR[done + i];
            }
            done += n;
            continue;
        }
        for (unsigned long i = 0; i < n; ++i) {
            float l = inL[done + i], r = inR[done + i];
            if (!isfinite(l)) l = 0.0f;
            if (!isfinite(r)) r = 0.0f;
            p->buf[2 * i] = l;
            p->buf[2 * i + 1] = r;
            p->mono_in[i] = 0.5f * (l + r);
        }
        hx_process(&p->dsp, p->buf, (int)n);
        for (unsigned long i = 0; i < n; ++i) {
            p->mono_out[i] = 0.5f * (p->buf[2 * i] + p->buf[2 * i + 1]);
            outL[done + i] = p->buf[2 * i];
            outR[done + i] = p->buf[2 * i + 1];
        }
        if (hx_spec_push(&p->spec_in, p->mono_in, (int)n, p->in_bins)) fresh = 1;
        if (hx_spec_push(&p->spec_out, p->mono_out, (int)n, p->out_bins)) fresh = 1;
        const double w = (double)n / (double)SampleCount;
        for (int c = 0; c < HX_MAX_CH; ++c) {
            in_ms[c] += pow(10.0, (double)p->dsp.in_level_db[c] / 10.0) * w;
            out_ms[c] += pow(10.0, (double)p->dsp.out_level_db[c] / 10.0) * w;
            ax_ms[c] += pow(10.0, (double)p->dsp.ax_level_db[c] / 10.0) * w;
            if (p->dsp.in_peak_db[c] > in_pk[c]) in_pk[c] = p->dsp.in_peak_db[c];
            if (p->dsp.out_peak_db[c] > out_pk[c]) out_pk[c] = p->dsp.out_peak_db[c];
            if (p->dsp.ax_peak_db[c] > ax_pk[c]) ax_pk[c] = p->dsp.ax_peak_db[c];
        }
        done += n;
    }

    p->frames += SampleCount;
    if (byp) {
        p->bins_valid = 0;
        p->has_meter = 0;
    } else {
        for (int c = 0; c < HX_MAX_CH; ++c) {
            p->in_level_db[c] = (float)(10.0 * log10(in_ms[c] + 1e-24));
            p->out_level_db[c] = (float)(10.0 * log10(out_ms[c] + 1e-24));
            p->ax_level_db[c] = (float)(10.0 * log10(ax_ms[c] + 1e-24));
            p->in_peak_db[c] = in_pk[c];
            p->out_peak_db[c] = out_pk[c];
            p->ax_peak_db[c] = ax_pk[c];
        }
        p->has_meter = 1;
        if (fresh) p->bins_valid = 1;
    }
    publish(p);
}

static void hx_deactivate(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (!p) return;
    if (p->shared) {
        unsigned s = __atomic_load_n(&p->shared->pseq, __ATOMIC_RELAXED);
        __atomic_store_n(&p->shared->pseq, s + 1, __ATOMIC_RELEASE);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        p->shared->running = 0;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        __atomic_store_n(&p->shared->pseq, s + 2, __ATOMIC_RELEASE);
    }
    p->ready = 0;
}

static void hx_cleanup(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (!p) return;
    if (p->shared) hx_shared_close(p->shared);
    free(p->shared_path);
    free(p->buf);
    free(p->mono_in);
    free(p->mono_out);
    free(p);
}

/* ---- descriptor --------------------------------------------------------- */

static const LADSPA_PortDescriptor kPortDesc[5] = {
    LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_OUTPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_OUTPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL,
};

static const char *const kPortNames[5] = {
    "Input L", "Input R", "Output L", "Output R", "Bypass"
};

static const LADSPA_PortRangeHint kPortHints[5] = {
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { LADSPA_HINT_BOUNDED_BELOW | LADSPA_HINT_BOUNDED_ABOVE |
      LADSPA_HINT_INTEGER | LADSPA_HINT_DEFAULT_0, 0.0f, 1.0f },
};

static const LADSPA_Descriptor kDesc = {
    HX_UNIQUE_ID,
    "huruexciter_ax",
    LADSPA_PROPERTY_HARD_RT_CAPABLE,
    "huruexciter Aural Exciter",
    "Huru",
    "MIT",
    5,
    kPortDesc,
    (const char **)kPortNames,
    kPortHints,
    NULL,
    hx_instantiate,
    hx_connect_port,
    hx_activate,
    hx_run,
    NULL,
    NULL,
    hx_deactivate,
    hx_cleanup,
};

const LADSPA_Descriptor *ladspa_descriptor(unsigned long index)
{
    return index == 0 ? &kDesc : NULL;
}
