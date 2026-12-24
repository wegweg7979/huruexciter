/* huruexciter_shared.c - mmap state file wrappers around glue_shared. */
#include "huruexciter_shared.h"
#include "glue_shared.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void shared_reset(HxShared *sh)
{
    memset(sh, 0, sizeof(*sh));
    sh->magic = HX_SHARED_MAGIC;
    sh->schema = HX_SCHEMA;
    sh->seq = 0;
    sh->pseq = 0;
    sh->running = 0;
    sh->bypassed = 0;
    hx_preset_default(&sh->preset);
    hx_preset_clamp(&sh->preset);
    for (int c = 0; c < HX_MAX_CH; ++c) {
        sh->in_level_db[c] = sh->out_level_db[c] = sh->ax_level_db[c] = -120.0f;
        sh->in_peak_db[c] = sh->out_peak_db[c] = sh->ax_peak_db[c] = -120.0f;
    }
    for (int b = 0; b < HX_BINS; ++b) {
        sh->in_bins_db[b] = -120.0f;
        sh->out_bins_db[b] = -120.0f;
    }
}

static void glue_reset_cb(GlueShared *g, void *user)
{
    (void)user;
    shared_reset((HxShared *)g->base);
}

static GlueShared shared_desc(const HxShared *sh)
{
    GlueShared g;
    glue_shared_desc(&g, (void *)sh, HX_SHARED_SIZE,
        HX_SHARED_MAGIC, HX_SCHEMA,
        offsetof(HxShared, preset), sizeof(HxPreset),
        offsetof(HxShared, magic), offsetof(HxShared, schema),
        offsetof(HxShared, seq), offsetof(HxShared, pseq));
    return g;
}

int hx_shared_default_path(char *buf, size_t n)
{
    const char *explicit_path = getenv("HURUEXCITER_SHARED");
    if (explicit_path && *explicit_path)
        return snprintf(buf, n, "%s", explicit_path) < (int)n ? 0 : -1;
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) return -1;
    return snprintf(buf, n, "%s/huruexciter-%ld.shared", runtime, (long)getuid()) < (int)n ? 0 : -1;
}

HxShared *hx_shared_open(const char *path, int create)
{
    if (!path || !*path) return NULL;
    GlueShared g;
    return glue_shared_open(&g, path, create,
        HX_SHARED_MAGIC, HX_SCHEMA, HX_SHARED_SIZE,
        offsetof(HxShared, preset), sizeof(HxPreset),
        offsetof(HxShared, magic), offsetof(HxShared, schema),
        offsetof(HxShared, seq), offsetof(HxShared, pseq),
        0, 0, glue_reset_cb, NULL, NULL, NULL);
}

void hx_shared_close(HxShared *sh)
{
    if (sh) { GlueShared g = shared_desc(sh); glue_shared_close(&g); }
}

int hx_shared_initialised(const HxShared *sh)
{
    GlueShared g = shared_desc(sh);
    return glue_shared_initialised(&g);
}

int hx_shared_read_params(const HxShared *sh, HxPreset *out)
{
    GlueShared g = shared_desc(sh);
    return glue_shared_read_params(&g, out);
}

void hx_shared_write_params(HxShared *sh, const HxPreset *p)
{
    if (!sh || !p) return;
    HxPreset tmp = *p;
    hx_preset_clamp(&tmp);
    GlueShared g = shared_desc(sh);
    glue_shared_write_params(&g, &tmp);
}
