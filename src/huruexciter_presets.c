/* huruexciter_presets.c - preset defaults, key = value text parser, lookup. */
#include "huruexciter_dsp.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static float clampf(float x, float lo, float hi)
{
    if (!(x == x)) return lo; /* NaN */
    return x < lo ? lo : (x > hi ? hi : x);
}

const char *hx_mode_name(int mode)
{
    switch (mode) {
    case HX_MODE_BP:   return "bp";
    case HX_MODE_MIX1: return "mix1";
    case HX_MODE_MIX2: return "mix2";
    case HX_MODE_AX:   return "ax";
    default:           return "mix1";
    }
}

int hx_mode_from_name(const char *name)
{
    if (!name) return -1;
    if (!strcmp(name, "bp")) return HX_MODE_BP;
    if (!strcmp(name, "mix1")) return HX_MODE_MIX1;
    if (!strcmp(name, "mix2")) return HX_MODE_MIX2;
    if (!strcmp(name, "ax")) return HX_MODE_AX;
    return -1;
}

const char *hx_meter_name(int meter)
{
    switch (meter) {
    case HX_METER_IN:  return "in";
    case HX_METER_OUT: return "out";
    case HX_METER_AX:  return "ax";
    default:           return "out";
    }
}

int hx_meter_from_name(const char *name)
{
    if (!name) return -1;
    if (!strcmp(name, "in")) return HX_METER_IN;
    if (!strcmp(name, "out")) return HX_METER_OUT;
    if (!strcmp(name, "ax")) return HX_METER_AX;
    return -1;
}

const char *hx_stereo_name(int stereo)
{
    switch (stereo) {
    case HX_STEREO_MS: return "ms";
    default:           return "lr";
    }
}

int hx_stereo_from_name(const char *name)
{
    if (!name) return -1;
    if (!strcmp(name, "lr")) return HX_STEREO_LR;
    if (!strcmp(name, "ms")) return HX_STEREO_MS;
    return -1;
}

const char *hx_linear_phase_name(int linear_phase)
{
    return linear_phase ? "on" : "off";
}

int hx_linear_phase_from_name(const char *name)
{
    if (!name) return -1;
    if (!strcmp(name, "on")) return 1;
    if (!strcmp(name, "off")) return 0;
    return -1;
}

void hx_preset_default(HxPreset *p)
{
    memset(p, 0, sizeof(*p));
    p->mode = HX_MODE_MIX1;
    p->input_db = 0.0f;
    p->ax_mix = 7.87f;
    p->output_db = -2.5f;
    p->meter = HX_METER_OUT;
    p->noise = 0.0f;
    p->mains_hz = 0;
    p->hp_hz = 800.0f;
    p->drive_db = 12.0f;
    p->bias = 0.35f;
    p->thresh_db = -42.0f;
    p->phase_hz = 1250.0f;
    p->oversample = 4;
    p->stereo = HX_STEREO_LR;
    p->bb = 0.0f;
    p->bb_freq = 110.0f;
    p->bands = 1;
    p->split_hz = 2500.0f;
    p->split2_hz = 6000.0f;
    p->hi_mix = 5.0f;
    p->mid_mix = 5.0f;
    p->linear_phase = 0;
    /* per-band overrides default to inherit (the shared drive/thresh), so
     * a preset without the keys is exactly the pre-override behaviour */
    p->lo_drive = HX_DRIVE_INHERIT;
    p->hi_drive = HX_DRIVE_INHERIT;
    p->mid_drive = HX_DRIVE_INHERIT;
    p->lo_thresh = HX_THRESH_INHERIT;
    p->hi_thresh = HX_THRESH_INHERIT;
    p->mid_thresh = HX_THRESH_INHERIT;
}

void hx_preset_clamp(HxPreset *p)
{
    if (p->mode < 0 || p->mode >= HX_MODE_COUNT) p->mode = HX_MODE_MIX1;
    if (p->meter < 0 || p->meter >= HX_METER_COUNT) p->meter = HX_METER_OUT;
    p->input_db = clampf(p->input_db, -18.0f, 18.0f);
    p->ax_mix = clampf(p->ax_mix, 0.0f, 10.0f);
    p->output_db = clampf(p->output_db, -18.0f, 18.0f);
    p->noise = clampf(p->noise, 0.0f, 10.0f);
    if (p->mains_hz != 0 && p->mains_hz != 50 && p->mains_hz != 60)
        p->mains_hz = 0;
    p->hp_hz = clampf(p->hp_hz, 200.0f, 6000.0f);
    p->drive_db = clampf(p->drive_db, 0.0f, 30.0f);
    p->bias = clampf(p->bias, 0.0f, 0.8f);
    p->thresh_db = clampf(p->thresh_db, -60.0f, 0.0f);
    p->phase_hz = clampf(p->phase_hz, 400.0f, 4000.0f);
    if (p->oversample != 1 && p->oversample != 2 && p->oversample != 4)
        p->oversample = 4;
    if (p->stereo != HX_STEREO_LR && p->stereo != HX_STEREO_MS)
        p->stereo = HX_STEREO_LR;
    p->bb = clampf(p->bb, 0.0f, 10.0f);
    p->bb_freq = clampf(p->bb_freq, 50.0f, 190.0f);
    if (p->bands != 1 && p->bands != 2 && p->bands != 3) p->bands = 1;
    p->split_hz = clampf(p->split_hz, 500.0f, 10000.0f);
    p->split2_hz = clampf(p->split2_hz, 500.0f, 10000.0f);
    /* three-band ordering rule: the mid/high crossover must sit above the
     * low/mid one, so if split2 <= split the mid/high crossover is moved
     * up to split2 = min(10000, 2*split) (an octave above split, capped
     * at the 10000 Hz maximum; at split = 10000 the cap leaves the two
     * crossovers coincident). Applied unconditionally, so a preset that
     * later switches to bands = 3 is already ordered. */
    if (p->split2_hz <= p->split_hz) {
        float up = p->split_hz * 2.0f;
        p->split2_hz = up > 10000.0f ? 10000.0f : up;
    }
    p->hi_mix = clampf(p->hi_mix, 0.0f, 10.0f);
    p->mid_mix = clampf(p->mid_mix, 0.0f, 10.0f);
    if (p->linear_phase != 0 && p->linear_phase != 1) p->linear_phase = 0;
    /* per-band overrides clamp like drive/thresh, except that the inherit
     * sentinel itself is preserved */
    if (p->lo_drive != HX_DRIVE_INHERIT) p->lo_drive = clampf(p->lo_drive, 0.0f, 30.0f);
    if (p->hi_drive != HX_DRIVE_INHERIT) p->hi_drive = clampf(p->hi_drive, 0.0f, 30.0f);
    if (p->mid_drive != HX_DRIVE_INHERIT) p->mid_drive = clampf(p->mid_drive, 0.0f, 30.0f);
    if (p->lo_thresh != HX_THRESH_INHERIT) p->lo_thresh = clampf(p->lo_thresh, -60.0f, 0.0f);
    if (p->hi_thresh != HX_THRESH_INHERIT) p->hi_thresh = clampf(p->hi_thresh, -60.0f, 0.0f);
    if (p->mid_thresh != HX_THRESH_INHERIT) p->mid_thresh = clampf(p->mid_thresh, -60.0f, 0.0f);
}

static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

int hx_preset_parse_file(const char *path, HxPreset *p, char *err, size_t errn)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        if (err) snprintf(err, errn, "cannot open %s", path);
        return -1;
    }
    hx_preset_default(p);
    char line[512];
    int lineno = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        char *s = trim(line);
        if (!*s) continue;
        char *eq = strchr(s, '=');
        if (!eq) {
            if (err) snprintf(err, errn, "%s:%d: expected key = value", path, lineno);
            fclose(f);
            return -1;
        }
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);
        if (!strcmp(key, "mode")) {
            int m = hx_mode_from_name(val);
            if (m < 0) {
                if (err) snprintf(err, errn, "%s:%d: unknown mode '%s'", path, lineno, val);
                fclose(f);
                return -1;
            }
            p->mode = m;
        } else if (!strcmp(key, "meter")) {
            int m = hx_meter_from_name(val);
            if (m < 0) {
                if (err) snprintf(err, errn, "%s:%d: unknown meter '%s'", path, lineno, val);
                fclose(f);
                return -1;
            }
            p->meter = m;
        } else if (!strcmp(key, "mains")) {
            if (!strcmp(val, "off") || !strcmp(val, "0")) p->mains_hz = 0;
            else if (!strcmp(val, "50")) p->mains_hz = 50;
            else if (!strcmp(val, "60")) p->mains_hz = 60;
            else {
                if (err) snprintf(err, errn, "%s:%d: mains must be off, 50 or 60", path, lineno);
                fclose(f);
                return -1;
            }
        } else if (!strcmp(key, "input") || !strcmp(key, "input_db")) {
            p->input_db = (float)atof(val);
        } else if (!strcmp(key, "ax_mix")) {
            p->ax_mix = (float)atof(val);
        } else if (!strcmp(key, "output") || !strcmp(key, "output_db")) {
            p->output_db = (float)atof(val);
        } else if (!strcmp(key, "noise")) {
            p->noise = (float)atof(val);
        } else if (!strcmp(key, "hp") || !strcmp(key, "hp_hz")) {
            p->hp_hz = (float)atof(val);
        } else if (!strcmp(key, "drive") || !strcmp(key, "drive_db")) {
            p->drive_db = (float)atof(val);
        } else if (!strcmp(key, "bias")) {
            p->bias = (float)atof(val);
        } else if (!strcmp(key, "thresh") || !strcmp(key, "thresh_db")) {
            p->thresh_db = (float)atof(val);
        } else if (!strcmp(key, "phase") || !strcmp(key, "phase_hz")) {
            p->phase_hz = (float)atof(val);
        } else if (!strcmp(key, "oversample")) {
            p->oversample = atoi(val);
        } else if (!strcmp(key, "stereo")) {
            /* like oversample, an unknown value clamps to lr */
            int st = hx_stereo_from_name(val);
            p->stereo = (st == HX_STEREO_MS) ? HX_STEREO_MS : HX_STEREO_LR;
        } else if (!strcmp(key, "bb")) {
            p->bb = (float)atof(val);
        } else if (!strcmp(key, "bb_freq")) {
            p->bb_freq = (float)atof(val);
        } else if (!strcmp(key, "bands")) {
            p->bands = atoi(val);
        } else if (!strcmp(key, "split") || !strcmp(key, "split_hz")) {
            p->split_hz = (float)atof(val);
        } else if (!strcmp(key, "split2") || !strcmp(key, "split2_hz") ||
                   !strcmp(key, "split_hi")) {
            p->split2_hz = (float)atof(val);
        } else if (!strcmp(key, "hi_mix")) {
            p->hi_mix = (float)atof(val);
        } else if (!strcmp(key, "mid_mix")) {
            p->mid_mix = (float)atof(val);
        } else if (!strcmp(key, "linear_phase")) {
            /* like stereo, anything that is not "on" clamps to off */
            p->linear_phase = !strcmp(val, "on") ? 1 : 0;
        } else if (!strcmp(key, "lo_drive")) {
            p->lo_drive = !strcmp(val, "inherit") ? HX_DRIVE_INHERIT : (float)atof(val);
        } else if (!strcmp(key, "hi_drive")) {
            p->hi_drive = !strcmp(val, "inherit") ? HX_DRIVE_INHERIT : (float)atof(val);
        } else if (!strcmp(key, "mid_drive")) {
            p->mid_drive = !strcmp(val, "inherit") ? HX_DRIVE_INHERIT : (float)atof(val);
        } else if (!strcmp(key, "lo_thresh")) {
            p->lo_thresh = !strcmp(val, "inherit") ? HX_THRESH_INHERIT : (float)atof(val);
        } else if (!strcmp(key, "hi_thresh")) {
            p->hi_thresh = !strcmp(val, "inherit") ? HX_THRESH_INHERIT : (float)atof(val);
        } else if (!strcmp(key, "mid_thresh")) {
            p->mid_thresh = !strcmp(val, "inherit") ? HX_THRESH_INHERIT : (float)atof(val);
        } else {
            if (err) snprintf(err, errn, "%s:%d: unknown key '%s'", path, lineno, key);
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    hx_preset_clamp(p);
    return 0;
}

int hx_preset_path(const char *name, char *buf, size_t n)
{
    if (!name || !buf || n == 0 || !*name) return -1;
    if (strchr(name, '/')) {
        if (snprintf(buf, n, "%s", name) >= (int)n) return -1;
        return 0;
    }
    if (snprintf(buf, n, "presets/%s.exc", name) >= (int)n) return -1;
    FILE *f = fopen(buf, "r");
    if (f) { fclose(f); return 0; }
    const char *xdg = getenv("XDG_CONFIG_HOME");
    int w;
    if (xdg && *xdg)
        w = snprintf(buf, n, "%s/huruexciter/presets/%s.exc", xdg, name);
    else
        w = snprintf(buf, n, "%s/.config/huruexciter/presets/%s.exc",
                     getenv("HOME") ? getenv("HOME") : ".", name);
    if (w < 0 || w >= (int)n) return -1;
    f = fopen(buf, "r");
    if (f) { fclose(f); return 0; }
    return -1;
}

int hx_preset_save_file(const char *path, const HxPreset *p)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "# huruexciter preset\n");
    fprintf(f, "mode = %s\n", hx_mode_name(p->mode));
    fprintf(f, "meter = %s\n", hx_meter_name(p->meter));
    fprintf(f, "input = %.2f\n", (double)p->input_db);
    fprintf(f, "ax_mix = %.2f\n", (double)p->ax_mix);
    fprintf(f, "output = %.2f\n", (double)p->output_db);
    fprintf(f, "noise = %.2f\n", (double)p->noise);
    fprintf(f, "mains = %s\n", p->mains_hz == 50 ? "50" : (p->mains_hz == 60 ? "60" : "off"));
    fprintf(f, "hp = %.1f\n", (double)p->hp_hz);
    fprintf(f, "drive = %.2f\n", (double)p->drive_db);
    fprintf(f, "bias = %.3f\n", (double)p->bias);
    fprintf(f, "thresh = %.1f\n", (double)p->thresh_db);
    fprintf(f, "phase = %.1f\n", (double)p->phase_hz);
    fprintf(f, "oversample = %d\n", p->oversample);
    fprintf(f, "stereo = %s\n", hx_stereo_name(p->stereo));
    fprintf(f, "bb = %.2f\n", (double)p->bb);
    fprintf(f, "bb_freq = %.1f\n", (double)p->bb_freq);
    fprintf(f, "bands = %d\n", p->bands);
    fprintf(f, "split = %.1f\n", (double)p->split_hz);
    fprintf(f, "split2 = %.1f\n", (double)p->split2_hz);
    fprintf(f, "hi_mix = %.2f\n", (double)p->hi_mix);
    fprintf(f, "mid_mix = %.2f\n", (double)p->mid_mix);
    if (p->lo_drive == HX_DRIVE_INHERIT) fprintf(f, "lo_drive = inherit\n");
    else fprintf(f, "lo_drive = %.2f\n", (double)p->lo_drive);
    if (p->hi_drive == HX_DRIVE_INHERIT) fprintf(f, "hi_drive = inherit\n");
    else fprintf(f, "hi_drive = %.2f\n", (double)p->hi_drive);
    if (p->mid_drive == HX_DRIVE_INHERIT) fprintf(f, "mid_drive = inherit\n");
    else fprintf(f, "mid_drive = %.2f\n", (double)p->mid_drive);
    if (p->lo_thresh == HX_THRESH_INHERIT) fprintf(f, "lo_thresh = inherit\n");
    else fprintf(f, "lo_thresh = %.1f\n", (double)p->lo_thresh);
    if (p->hi_thresh == HX_THRESH_INHERIT) fprintf(f, "hi_thresh = inherit\n");
    else fprintf(f, "hi_thresh = %.1f\n", (double)p->hi_thresh);
    if (p->mid_thresh == HX_THRESH_INHERIT) fprintf(f, "mid_thresh = inherit\n");
    else fprintf(f, "mid_thresh = %.1f\n", (double)p->mid_thresh);
    fprintf(f, "linear_phase = %s\n", hx_linear_phase_name(p->linear_phase));
    return fclose(f) == 0 ? 0 : -1;
}

void hx_preset_print(const HxPreset *p, void (*out)(const char *line, void *ud), void *ud)
{
    char line[160];
    snprintf(line, sizeof(line), "mode = %s", hx_mode_name(p->mode));
    out(line, ud);
    snprintf(line, sizeof(line), "meter = %s", hx_meter_name(p->meter));
    out(line, ud);
    snprintf(line, sizeof(line), "input = %.2f", (double)p->input_db);
    out(line, ud);
    snprintf(line, sizeof(line), "ax_mix = %.2f", (double)p->ax_mix);
    out(line, ud);
    snprintf(line, sizeof(line), "output = %.2f", (double)p->output_db);
    out(line, ud);
    snprintf(line, sizeof(line), "noise = %.2f", (double)p->noise);
    out(line, ud);
    snprintf(line, sizeof(line), "mains = %s",
             p->mains_hz == 50 ? "50" : (p->mains_hz == 60 ? "60" : "off"));
    out(line, ud);
    snprintf(line, sizeof(line), "hp = %.1f", (double)p->hp_hz);
    out(line, ud);
    snprintf(line, sizeof(line), "drive = %.2f", (double)p->drive_db);
    out(line, ud);
    snprintf(line, sizeof(line), "bias = %.3f", (double)p->bias);
    out(line, ud);
    snprintf(line, sizeof(line), "thresh = %.1f", (double)p->thresh_db);
    out(line, ud);
    snprintf(line, sizeof(line), "phase = %.1f", (double)p->phase_hz);
    out(line, ud);
    snprintf(line, sizeof(line), "oversample = %d", p->oversample);
    out(line, ud);
    snprintf(line, sizeof(line), "stereo = %s", hx_stereo_name(p->stereo));
    out(line, ud);
    snprintf(line, sizeof(line), "bb = %.2f", (double)p->bb);
    out(line, ud);
    snprintf(line, sizeof(line), "bb_freq = %.1f", (double)p->bb_freq);
    out(line, ud);
    snprintf(line, sizeof(line), "bands = %d", p->bands);
    out(line, ud);
    snprintf(line, sizeof(line), "split = %.1f", (double)p->split_hz);
    out(line, ud);
    snprintf(line, sizeof(line), "split2 = %.1f", (double)p->split2_hz);
    out(line, ud);
    snprintf(line, sizeof(line), "hi_mix = %.2f", (double)p->hi_mix);
    out(line, ud);
    snprintf(line, sizeof(line), "mid_mix = %.2f", (double)p->mid_mix);
    out(line, ud);
    if (p->lo_drive == HX_DRIVE_INHERIT) snprintf(line, sizeof(line), "lo_drive = inherit");
    else snprintf(line, sizeof(line), "lo_drive = %.2f", (double)p->lo_drive);
    out(line, ud);
    if (p->hi_drive == HX_DRIVE_INHERIT) snprintf(line, sizeof(line), "hi_drive = inherit");
    else snprintf(line, sizeof(line), "hi_drive = %.2f", (double)p->hi_drive);
    out(line, ud);
    if (p->mid_drive == HX_DRIVE_INHERIT) snprintf(line, sizeof(line), "mid_drive = inherit");
    else snprintf(line, sizeof(line), "mid_drive = %.2f", (double)p->mid_drive);
    out(line, ud);
    if (p->lo_thresh == HX_THRESH_INHERIT) snprintf(line, sizeof(line), "lo_thresh = inherit");
    else snprintf(line, sizeof(line), "lo_thresh = %.1f", (double)p->lo_thresh);
    out(line, ud);
    if (p->hi_thresh == HX_THRESH_INHERIT) snprintf(line, sizeof(line), "hi_thresh = inherit");
    else snprintf(line, sizeof(line), "hi_thresh = %.1f", (double)p->hi_thresh);
    out(line, ud);
    if (p->mid_thresh == HX_THRESH_INHERIT) snprintf(line, sizeof(line), "mid_thresh = inherit");
    else snprintf(line, sizeof(line), "mid_thresh = %.1f", (double)p->mid_thresh);
    out(line, ud);
    snprintf(line, sizeof(line), "linear_phase = %s",
             hx_linear_phase_name(p->linear_phase));
    out(line, ud);
}
