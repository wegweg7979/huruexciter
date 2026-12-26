/* huruexciter_cli.c - offline renderer / config emitter for the aural exciter.
 *
 *   huruexciter [options] IN OUT        render a file through ffmpeg
 *   huruexciter --raw [options]         f32le stereo stdin -> stdout
 *   huruexciter --emit-conf [--plugin PATH] [--target NAME] [--input NAME]
 *   huruexciter --print-config [opts]   show the effective preset
 *   huruexciter --list-presets | --list-modes
 */
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "huruexciter_dsp.h"

static void usage(FILE *out)
{
    fprintf(out,
        "Usage: huruexciter [options] IN OUT | --raw [options] | --print-config [options]\n"
        "  --preset NAME       preset (./presets/NAME.exc or ~/.config/huruexciter/presets)\n"
        "  --config FILE       preset file path\n"
        "  --mode NAME         bp | mix1 | mix2 | ax\n"
        "  --meter NAME        in | out | ax (VU meter source)\n"
        "  --input-db DB       input gain (-18..+18 dB)\n"
        "  --ax-mix N          excitement amount (0..10)\n"
        "  --output-db DB      output gain (-18..+18 dB)\n"
        "  --noise N           analog noise (0 = off .. 10 = orig)\n"
        "  --mains off|50|60   power-supply hum\n"
        "  --hp HZ             exciter high-pass corner (200..6000, default 800)\n"
        "  --drive DB          harmonic-creator drive (0..30, default 12)\n"
        "  --bias X            waveshaper asymmetry even/odd balance (0..0.8)\n"
        "  --thresh DB         harmonic gate threshold (-60..0 dBFS)\n"
        "  --phase HZ          MIX2 allpass centre (400..4000, default 1250)\n"
        "  --oversample N      harmonic creator oversampling: 1, 2 or 4\n"
        "  --stereo NAME       stereo processing: lr | ms (mid/side, default lr)\n"
        "  --bb N              Big Bottom amount (0 = off .. 10, default 0)\n"
        "  --bb-freq HZ        Big Bottom low-pass tune (50..190, default 110)\n"
        "  --bands N           exciter sub-bands: 1 (default), 2 or 3 (band-split)\n"
        "  --split HZ          low/mid crossover frequency, bands>=2 (500..10000, default 2500)\n"
        "  --split2 HZ         mid/high crossover frequency, bands=3 (500..10000, default 6000;\n"
        "                      --split-hi is an alias; if split2 <= split it is raised to\n"
        "                      min(10000, 2*split))\n"
        "  --hi-mix N          high-band harmonic amount, bands>=2 (0..10, default 5)\n"
        "  --mid-mix N         mid-band harmonic amount, bands=3 (0..10, default 5)\n"
        "  --lo-drive DB|inherit  low-band drive, bands>=2 (0..30, default inherit)\n"
        "  --hi-drive DB|inherit  high-band drive, bands>=2 (0..30, default inherit)\n"
        "  --mid-drive DB|inherit  mid-band drive, bands=3 (0..30, default inherit)\n"
        "  --lo-thresh DB|inherit  low-band gate threshold, bands>=2 (-60..0, default inherit)\n"
        "  --hi-thresh DB|inherit  high-band gate threshold, bands>=2 (-60..0, default inherit)\n"
        "  --mid-thresh DB|inherit  mid-band gate threshold, bands=3 (-60..0, default inherit)\n"
        "  --linear-phase on|off  zero-phase FIR exciter HPF (default off)\n"
        "  --rate HZ           sample rate for --raw / decode (1000..768000, default 48000)\n"
        "  --raw               raw f32le stereo on stdin -> stdout\n"
        "  --emit-conf         print the PipeWire filter-chain config block\n"
        "  --plugin PATH       plugin path written into the emitted config\n"
        "  --target NAME       hardware sink to attach the chain playback to\n"
        "  --input NAME        tap that Pulse source (\"system\" presents the chain node;\n"
        "                      a SINK.monitor name becomes the native sink tap)\n"
        "  --print-config      print the effective preset and exit\n"
        "  --list-modes        list operating modes\n"
        "  --list-presets      list preset names\n");
}

static int cmp_names(const void *a, const void *b)
{
    const char * const *sa = (const char * const *)a;
    const char * const *sb = (const char * const *)b;
    return strcmp(*sa, *sb);
}

static void collect_presets(const char *dir, char ***names, size_t *n, size_t *cap)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const size_t len = strlen(e->d_name);
        if (len <= 4 || strcmp(e->d_name + len - 4, ".exc") != 0) continue;
        if (*n == *cap) {
            size_t nc = *cap ? *cap * 2 : 16;
            char **grown = (char **)realloc(*names, nc * sizeof(*grown));
            if (!grown) break;
            *names = grown;
            *cap = nc;
        }
        char *name = (char *)malloc(len - 3);
        if (!name) break;
        memcpy(name, e->d_name, len - 4);
        name[len - 4] = '\0';
        (*names)[(*n)++] = name;
    }
    closedir(d);
}

static void list_presets(void)
{
    char dir[512];
    const char *xdg = getenv("XDG_CONFIG_HOME");
    int dn;
    if (xdg && *xdg) dn = snprintf(dir, sizeof(dir), "%s/huruexciter/presets", xdg);
    else dn = snprintf(dir, sizeof(dir), "%s/.config/huruexciter/presets",
                       getenv("HOME") ? getenv("HOME") : ".");
    char **names = NULL;
    size_t n = 0, cap = 0;
    collect_presets("presets", &names, &n, &cap);
    if (dn > 0 && dn < (int)sizeof(dir))
        collect_presets(dir, &names, &n, &cap);
    if (n > 1) qsort(names, n, sizeof(*names), cmp_names);
    for (size_t i = 0; i < n; ++i) {
        if (i == 0 || strcmp(names[i], names[i - 1]) != 0) printf("%s\n", names[i]);
    }
    /* free only after the dedupe pass: freeing inside the loop above made
     * the next iteration strcmp() against freed memory (glibc's tcache
     * rewrites the chunk, so identical names compared unequal and every
     * preset present in both dirs was listed twice) */
    for (size_t i = 0; i < n; ++i) free(names[i]);
    free(names);
}

static void print_line(const char *line, void *ud)
{
    (void)ud;
    puts(line);
}

static int latency_frames(const char *envname)
{
    const char *e = getenv(envname);
    if (e && *e) {
        char *end = NULL;
        long v = strtol(e, &end, 10);
        if (end && !*end) {
            if (v == 0) return 0;
            if (v >= 32 && v <= 8192) return (int)v;
        }
    }
    return 256;
}

static void print_conf_string_n(const char *s, size_t n)
{
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)(s ? s : "");
         n-- > 0 && *p; ++p) {
        if (*p == '"' || *p == '\\') { putchar('\\'); putchar(*p); }
        else if (*p < 0x20 || *p == 0x7f) putchar(' ');
        else putchar(*p);
    }
    putchar('"');
}

static void print_conf_string(const char *s)
{
    print_conf_string_n(s, s ? strlen(s) : 0);
}

static int ends_with_monitor(const char *s)
{
    size_t n = s ? strlen(s) : 0;
    return n > 8 && strcmp(s + n - 8, ".monitor") == 0;
}

static void emit_conf(const char *plugin, const char *target, const char *input)
{
    const char *pl = (plugin && *plugin) ? plugin : "";
    const int lat = latency_frames("HURUEXCITER_LATENCY");
    const int source_mode = input && *input && strcmp(input, "system") != 0;
    const int monitor_tap = source_mode && ends_with_monitor(input);
    printf("# huruexciter - PipeWire filter chain\n");
    if (lat > 0) printf("# node latency request: %d/48000 frames (~%.1f ms; $HURUEXCITER_LATENCY)\n", lat, lat * 1000.0 / 48000);
    if (source_mode) { printf("# input: source "); print_conf_string(input); printf(" (capture target; no virtual sink)\n"); }
    printf("# generated by huruexciter --emit-conf\n\n");
    printf("context.modules = [\n");
    printf("    {   name = libpipewire-module-filter-chain\n");
    printf("        flags = [ nofail ]\n");
    printf("        args = {\n");
    printf("            node.description = \"huruexciter aural exciter\"\n");
    printf("            media.name       = \"huruexciter aural exciter\"\n");
    printf("            filter.graph = {\n");
    printf("                nodes = [\n");
    printf("                    {\n");
    printf("                        type   = ladspa\n");
    printf("                        name   = exc\n");
    printf("                        plugin = ");
    print_conf_string(pl);
    printf("\n");
    printf("                        label  = huruexciter_ax\n");
    printf("                        control = {\n");
    printf("                            0 = 0\n"); /* Bypass = off */
    printf("                        }\n");
    printf("                    }\n");
    printf("                ]\n");
    printf("                inputs  = [ \"exc:Input L\" \"exc:Input R\" ]\n");
    printf("                outputs = [ \"exc:Output L\" \"exc:Output R\" ]\n");
    printf("            }\n");
    printf("            capture.props = {\n");
    if (source_mode) {
        printf("                node.name        = \"huruexciter.capture\"\n");
        printf("                node.description = \"huruexciter aural exciter\"\n");
        printf("                audio.channels   = 2\n");
        printf("                audio.position   = [ FL FR ]\n");
        if (lat > 0) printf("                node.latency     = \"%d/48000\"\n", lat);
        printf("                node.passive     = true\n");
        if (monitor_tap) printf("                stream.capture.sink = true\n");
        printf("                target.object    = ");
        if (monitor_tap) print_conf_string_n(input, strlen(input) - 8);
        else print_conf_string(input);
        printf("\n");
    } else {
        printf("                node.name        = \"huruexciter.sink\"\n");
        printf("                node.description = \"huruexciter aural exciter\"\n");
        printf("                media.class      = \"Audio/Sink\"\n");
        printf("                audio.channels   = 2\n");
        printf("                audio.position   = [ FL FR ]\n");
        if (lat > 0) printf("                node.latency     = \"%d/48000\"\n", lat);
        printf("                node.passive     = true\n");
    }
    printf("            }\n");
    printf("            playback.props = {\n");
    printf("                node.name    = \"huruexciter.playback\"\n");
    if (lat > 0) printf("                node.latency = \"%d/48000\"\n", lat);
    printf("                node.passive = true\n");
    if (target && *target) {
        printf("                node.target  = ");
        print_conf_string(target);
        printf("\n");
    }
    printf("            }\n");
    printf("        }\n");
    printf("    }\n");
    printf("]\n");
}

static int process_raw(HxState *st, FILE *in, FILE *out, int ch)
{
    float buf[512 * 2];
    for (;;) {
        size_t got = fread(buf, sizeof(float), 512 * (size_t)ch, in);
        if (got == 0) break;
        int frames = (int)(got / (size_t)ch);
        if (frames <= 0) break;
        hx_process(st, buf, frames);
        if (fwrite(buf, sizeof(float), (size_t)frames * (size_t)ch, out) !=
            (size_t)frames * (size_t)ch)
            return -1;
    }
    return 0;
}

static int child_failed(pid_t pid)
{
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return 1;
    return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

/* File mode: decoder ffmpeg -> this process -> encoder ffmpeg, wired with
 * pipes and fork/exec. Filenames are argv entries, never shell text, so a
 * filename containing quotes or semicolons cannot inject commands. */
static int process_file_mode(HxState *st, const char *in_path, const char *out_path, int fs)
{
    char rate[32];
    snprintf(rate, sizeof(rate), "%d", fs);
    int dec_pipe[2] = { -1, -1 };
    int enc_pipe[2] = { -1, -1 };
    if (pipe(dec_pipe) != 0) return -1;
    if (pipe(enc_pipe) != 0) {
        close(dec_pipe[0]); close(dec_pipe[1]);
        return -1;
    }
    signal(SIGPIPE, SIG_IGN);

    pid_t dec = fork();
    if (dec < 0) {
        close(dec_pipe[0]); close(dec_pipe[1]);
        close(enc_pipe[0]); close(enc_pipe[1]);
        return -1;
    }
    if (dec == 0) {
        signal(SIGPIPE, SIG_DFL);
        dup2(dec_pipe[1], STDOUT_FILENO);
        close(dec_pipe[0]); close(dec_pipe[1]);
        close(enc_pipe[0]); close(enc_pipe[1]);
        execlp("ffmpeg", "ffmpeg", "-v", "error", "-nostdin",
               "-i", in_path, "-f", "f32le", "-acodec", "pcm_f32le",
               "-ac", "2", "-ar", rate, "-", (char *)NULL);
        _exit(127);
    }

    pid_t enc = fork();
    if (enc < 0) {
        close(dec_pipe[0]); close(dec_pipe[1]);
        close(enc_pipe[0]); close(enc_pipe[1]);
        (void)child_failed(dec);
        return -1;
    }
    if (enc == 0) {
        signal(SIGPIPE, SIG_DFL);
        dup2(enc_pipe[0], STDIN_FILENO);
        close(dec_pipe[0]); close(dec_pipe[1]);
        close(enc_pipe[0]); close(enc_pipe[1]);
        execlp("ffmpeg", "ffmpeg", "-v", "error", "-nostdin", "-y",
               "-f", "f32le", "-ar", rate, "-ac", "2", "-i", "-", out_path,
               (char *)NULL);
        _exit(127);
    }

    close(dec_pipe[1]);
    close(enc_pipe[0]);
    FILE *fin = fdopen(dec_pipe[0], "r");
    FILE *fout = fdopen(enc_pipe[1], "w");
    if (!fin || !fout) {
        if (fin) fclose(fin); else close(dec_pipe[0]);
        if (fout) fclose(fout); else close(enc_pipe[1]);
        (void)child_failed(dec);
        (void)child_failed(enc);
        return -1;
    }
    int rc = process_raw(st, fin, fout, 2);
    /* Closing fout gives the encoder its EOF; closing fin makes a still-
     * running decoder see a broken pipe instead of blocking forever. */
    fclose(fout);
    fclose(fin);
    if (child_failed(dec)) rc = -1;
    if (child_failed(enc)) rc = -1;
    return rc;
}

int main(int argc, char *argv[])
{
    const char *preset = NULL, *cfg = NULL;
    int raw = 0, show = 0, list_modes = 0, list = 0, fs = 48000, emit = 0;
    const char *plugin = NULL, *target = NULL, *input = NULL;
    const char *pos[4] = {0};
    int npos = 0;

    HxPreset p;
    hx_preset_default(&p);

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--preset") && i + 1 < argc) preset = argv[++i];
        else if (!strcmp(argv[i], "--config") && i + 1 < argc) cfg = argv[++i];
    }
    if (preset || cfg) {
        char path[600];
        if (!cfg) {
            if (hx_preset_path(preset, path, sizeof(path)) != 0) {
                fprintf(stderr, "huruexciter: preset '%s' not found\n", preset);
                return 1;
            }
            cfg = path;
        }
        char err[256] = "";
        if (hx_preset_parse_file(cfg, &p, err, sizeof(err)) != 0) {
            fprintf(stderr, "huruexciter: %s\n", err);
            return 1;
        }
    }

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--preset") || !strcmp(argv[i], "--config")) { i++; continue; }
        if (!strcmp(argv[i], "--mode") && i + 1 < argc) {
            int m = hx_mode_from_name(argv[++i]);
            if (m < 0) { fprintf(stderr, "huruexciter: unknown mode (bp|mix1|mix2|ax)\n"); return 2; }
            p.mode = m;
        } else if (!strcmp(argv[i], "--meter") && i + 1 < argc) {
            int m = hx_meter_from_name(argv[++i]);
            if (m < 0) { fprintf(stderr, "huruexciter: unknown meter (in|out|ax)\n"); return 2; }
            p.meter = m;
        } else if (!strcmp(argv[i], "--input-db") && i + 1 < argc) {
            p.input_db = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--ax-mix") && i + 1 < argc) {
            p.ax_mix = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--output-db") && i + 1 < argc) {
            p.output_db = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--noise") && i + 1 < argc) {
            p.noise = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--mains") && i + 1 < argc) {
            const char *v = argv[++i];
            if (!strcmp(v, "off") || !strcmp(v, "0")) p.mains_hz = 0;
            else if (!strcmp(v, "50")) p.mains_hz = 50;
            else if (!strcmp(v, "60")) p.mains_hz = 60;
            else { fprintf(stderr, "huruexciter: mains must be off, 50 or 60\n"); return 2; }
        } else if (!strcmp(argv[i], "--hp") && i + 1 < argc) {
            p.hp_hz = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--drive") && i + 1 < argc) {
            p.drive_db = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--bias") && i + 1 < argc) {
            p.bias = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--thresh") && i + 1 < argc) {
            p.thresh_db = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--phase") && i + 1 < argc) {
            p.phase_hz = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--oversample") && i + 1 < argc) {
            const char *ov = argv[++i];
            char *oend = NULL;
            long ov_n = strtol(ov, &oend, 10);
            if (!oend || *oend != '\0' || (ov_n != 1 && ov_n != 2 && ov_n != 4)) {
                fprintf(stderr, "huruexciter: invalid --oversample '%s' (1, 2 or 4)\n", ov);
                return 2;
            }
            p.oversample = (int)ov_n;
        } else if (!strcmp(argv[i], "--stereo") && i + 1 < argc) {
            int st = hx_stereo_from_name(argv[++i]);
            if (st < 0) { fprintf(stderr, "huruexciter: unknown stereo (lr|ms)\n"); return 2; }
            p.stereo = st;
        } else if (!strcmp(argv[i], "--bb") && i + 1 < argc) {
            p.bb = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--bb-freq") && i + 1 < argc) {
            p.bb_freq = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--bands") && i + 1 < argc) {
            const char *bv = argv[++i];
            char *bend = NULL;
            long bv_n = strtol(bv, &bend, 10);
            if (!bend || *bend != '\0' || bv_n < 1 || bv_n > 3) {
                fprintf(stderr, "huruexciter: invalid --bands '%s' (1, 2 or 3)\n", bv);
                return 2;
            }
            p.bands = (int)bv_n;
        } else if (!strcmp(argv[i], "--split") && i + 1 < argc) {
            p.split_hz = (float)atof(argv[++i]);
        } else if ((!strcmp(argv[i], "--split2") || !strcmp(argv[i], "--split-hi")) && i + 1 < argc) {
            p.split2_hz = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--hi-mix") && i + 1 < argc) {
            p.hi_mix = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--mid-mix") && i + 1 < argc) {
            p.mid_mix = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--lo-drive") && i + 1 < argc) {
            const char *v = argv[++i];
            p.lo_drive = !strcmp(v, "inherit") ? HX_DRIVE_INHERIT : (float)atof(v);
        } else if (!strcmp(argv[i], "--hi-drive") && i + 1 < argc) {
            const char *v = argv[++i];
            p.hi_drive = !strcmp(v, "inherit") ? HX_DRIVE_INHERIT : (float)atof(v);
        } else if (!strcmp(argv[i], "--mid-drive") && i + 1 < argc) {
            const char *v = argv[++i];
            p.mid_drive = !strcmp(v, "inherit") ? HX_DRIVE_INHERIT : (float)atof(v);
        } else if (!strcmp(argv[i], "--lo-thresh") && i + 1 < argc) {
            const char *v = argv[++i];
            p.lo_thresh = !strcmp(v, "inherit") ? HX_THRESH_INHERIT : (float)atof(v);
        } else if (!strcmp(argv[i], "--hi-thresh") && i + 1 < argc) {
            const char *v = argv[++i];
            p.hi_thresh = !strcmp(v, "inherit") ? HX_THRESH_INHERIT : (float)atof(v);
        } else if (!strcmp(argv[i], "--mid-thresh") && i + 1 < argc) {
            const char *v = argv[++i];
            p.mid_thresh = !strcmp(v, "inherit") ? HX_THRESH_INHERIT : (float)atof(v);
        } else if (!strcmp(argv[i], "--linear-phase") && i + 1 < argc) {
            int lp = hx_linear_phase_from_name(argv[++i]);
            if (lp < 0) { fprintf(stderr, "huruexciter: unknown linear-phase (on|off)\n"); return 2; }
            p.linear_phase = lp;
        } else if (!strcmp(argv[i], "--rate") && i + 1 < argc) {
            const char *rv = argv[++i];
            char *end = NULL;
            errno = 0;
            long v = strtol(rv, &end, 10);
            if (errno != 0 || !end || *end != '\0' || v < 1000 || v > 768000) {
                fprintf(stderr, "huruexciter: invalid --rate '%s' (1000..768000 Hz)\n", rv);
                return 2;
            }
            fs = (int)v;
        } else if (!strcmp(argv[i], "--raw")) raw = 1;
        else if (!strcmp(argv[i], "--emit-conf")) emit = 1;
        else if (!strcmp(argv[i], "--plugin") && i + 1 < argc) plugin = argv[++i];
        else if (!strcmp(argv[i], "--target") && i + 1 < argc) target = argv[++i];
        else if (!strcmp(argv[i], "--input") && i + 1 < argc) input = argv[++i];
        else if (!strcmp(argv[i], "--print-config")) show = 1;
        else if (!strcmp(argv[i], "--list-modes")) list_modes = 1;
        else if (!strcmp(argv[i], "--list-presets")) list = 1;
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { usage(stdout); return 0; }
        else if (argv[i][0] == '-') { usage(stderr); return 2; }
        else if (npos < 4) pos[npos++] = argv[i];
        else { usage(stderr); return 2; }
    }
    if (list_modes) {
        printf("bp    hardware bypass (colored, no excitement)\n");
        printf("mix1  clean parallel insert blend\n");
        printf("mix2  original phase-shifted mix mode\n");
        printf("ax    100%% wet aux send, AX MIX ignored\n");
        return 0;
    }
    if (list) { list_presets(); return 0; }
    if (emit) { emit_conf(plugin, target, input); return 0; }
    if (show) {
        hx_preset_clamp(&p);
        hx_preset_print(&p, print_line, NULL);
        return 0;
    }
    if (!raw && npos != 2) { usage(stderr); return 2; }

    hx_preset_clamp(&p);
    HxState st;
    if (hx_init(&st, fs, 2) != 0) {
        fprintf(stderr, "huruexciter: cannot initialise DSP at %d Hz\n", fs);
        return 2;
    }
    hx_apply(&st, &p);

    if (raw) return process_raw(&st, stdin, stdout, 2) == 0 ? 0 : 1;

    if (process_file_mode(&st, pos[0], pos[1], fs) != 0) {
        fprintf(stderr, "huruexciter: rendering failed (ffmpeg missing or bad input?)\n");
        return 1;
    }
    return 0;
}
