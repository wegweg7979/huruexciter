/* shared_lifecycle_check.c - shared mmap file lifecycle:
 * creation/defaults, compatible reopen, short new-schema extension, corrupt
 * file backup + reset, create=0 untouched, no-create on missing file. */
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "huruexciter_shared.h"

static int checks = 0, failures = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static int count_backups(const char *path)
{
    char pat[700];
    snprintf(pat, sizeof(pat), "%s.bak.*", path);
    glob_t g;
    int n = (glob(pat, 0, NULL, &g) == 0) ? (int)g.gl_pathc : 0;
    if (g.gl_pathc) globfree(&g);
    return n;
}

static int write_new(const char *path, const HxPreset *p, unsigned long long frames)
{
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    HxShared sh;
    memset(&sh, 0, sizeof(sh));
    sh.magic = HX_SHARED_MAGIC;
    sh.schema = HX_SCHEMA;
    sh.fs = 48000;
    sh.seq = 13;
    sh.preset = *p;
    sh.pseq = 6;
    sh.running = 0;
    sh.frames = frames;
    ssize_t n = write(fd, &sh, sizeof(sh));
    close(fd);
    return n == (ssize_t)sizeof(sh) ? 0 : -1;
}

int main(void)
{
    char path[512], path2[512], path3[512], path4[512];
    snprintf(path, sizeof(path), "/tmp/hx-life-%d.shared", (int)getpid());
    snprintf(path2, sizeof(path2), "/tmp/hx-life2-%d.shared", (int)getpid());
    snprintf(path3, sizeof(path3), "/tmp/hx-life3-%d.shared", (int)getpid());
    snprintf(path4, sizeof(path4), "/tmp/hx-life4-%d.shared", (int)getpid());
    unlink(path); unlink(path2); unlink(path3); unlink(path4);

    /* 1. fresh file: defaults, write/reopen round-trip */
    HxPreset p;
    hx_preset_default(&p);
    p.mode = HX_MODE_MIX2;
    p.ax_mix = 6.25f;
    p.output_db = -3.5f;
    p.noise = 2.0f;
    p.mains_hz = 50;
    p.hp_hz = 750.0f;
    p.oversample = 2;
    HxShared *sh = hx_shared_open(path, 1);
    CHECK(sh != NULL, "create fresh shared file");
    if (sh) {
        HxPreset d;
        hx_preset_default(&d);
        CHECK(sh->magic == HX_SHARED_MAGIC && sh->schema == HX_SCHEMA, "magic/schema set");
        CHECK(memcmp(&sh->preset, &d, sizeof(d)) == 0, "fresh file carries default preset");
        CHECK(!hx_shared_initialised(sh), "fresh file has no writer sequence yet");
        hx_shared_write_params(sh, &p);
        CHECK(hx_shared_initialised(sh), "published params set the sequence");
        CHECK(sh->preset.ax_mix == 6.25f && sh->preset.mains_hz == 50,
              "params written into mapping");
        hx_shared_close(sh);
        HxShared *re = hx_shared_open(path, 1);
        CHECK(re != NULL, "reopen shared file");
        if (re) {
            HxPreset got;
            CHECK(hx_shared_read_params(re, &got), "read params on reopen");
            CHECK(got.mode == HX_MODE_MIX2 && got.oversample == 2 &&
                  got.output_db == -3.5f && got.noise == 2.0f,
                  "params survive close/reopen");
            hx_shared_close(re);
        }
        printf("ok  fresh shared file: defaults + write/reopen round-trip\n");
    }
    CHECK(count_backups(path) == 0, "fresh file not backed up");

    /* 2. short new-schema file: extend, keep preset, no backup */
    CHECK(write_new(path2, &p, 888888) == 0, "write short new file");
    struct stat st;
    CHECK(stat(path2, &st) == 0, "stat short file");
    if (st.st_size > 0 && st.st_size < (off_t)HX_SHARED_SIZE) {
        HxShared *sh2 = hx_shared_open(path2, 1);
        CHECK(sh2 != NULL, "open short new file");
        if (sh2) {
            CHECK(sh2->preset.ax_mix == 6.25f && sh2->preset.output_db == -3.5f,
                  "short preset preserved");
            CHECK(sh2->preset.oversample == 2, "short oversample preserved");
            CHECK(sh2->frames == 888888, "short frames preserved (%llu)", sh2->frames);
            CHECK(stat(path2, &st) == 0 && st.st_size == (off_t)HX_SHARED_SIZE,
                  "short file extended to mapping size (%ld)", (long)st.st_size);
            printf("ok  short new-schema file extended, preset preserved\n");
            hx_shared_close(sh2);
        }
        CHECK(count_backups(path2) == 0, "compatible short file was backed up");
    }

    /* 3. corrupt file: backed up, new default created */
    {
        int fd = open(path3, O_RDWR | O_CREAT | O_TRUNC, 0600);
        CHECK(fd >= 0, "create corrupt file");
        if (fd >= 0) {
            const char *bad = "XXXXBAD!";
            if (write(fd, bad, 8) != 8) {}
            close(fd);
        }
    }
    HxShared *sh3 = hx_shared_open(path3, 1);
    CHECK(sh3 != NULL, "open corrupt file with create=1");
    if (sh3) {
        HxPreset d;
        hx_preset_default(&d);
        CHECK(sh3->preset.mode == d.mode && sh3->preset.ax_mix == d.ax_mix,
              "corrupt file reset to default preset");
        CHECK(sh3->schema == HX_SCHEMA, "corrupt file schema %u", sh3->schema);
        printf("ok  corrupt file backed up and reset to default\n");
        hx_shared_close(sh3);
    }
    CHECK(count_backups(path3) == 1, "corrupt file was not backed up (%d)", count_backups(path3));

    /* 4. create=0 on corrupt/missing leaves them untouched */
    {
        int fd = open(path4, O_RDWR | O_CREAT | O_TRUNC, 0600);
        CHECK(fd >= 0, "create corrupt file 4");
        if (fd >= 0) {
            const char *bad = "XXXXBAD!";
            if (write(fd, bad, 8) != 8) {}
            close(fd);
        }
        CHECK(hx_shared_open(path4, 0) == NULL, "create=0 on corrupt returned non-NULL");
        unsigned char m[4] = {0};
        int rfd = open(path4, O_RDONLY);
        if (rfd >= 0) { if (read(rfd, m, 4) != 4) {} close(rfd); }
        CHECK(m[0] == 'X' && m[1] == 'X' && m[2] == 'X' && m[3] == 'X',
              "create=0 modified corrupt file");
        CHECK(count_backups(path4) == 0, "create=0 backed up corrupt file");
        HxShared *sh4 = hx_shared_open(path4, 1);
        CHECK(sh4 != NULL, "create=1 did not recover corrupt file");
        CHECK(count_backups(path4) == 1, "create=1 did not back up corrupt file");
        if (sh4) hx_shared_close(sh4);
        printf("ok  create=0 leaves corrupt file alone; create=1 backs it up\n");
        unlink(path4);
        char pat[700];
        snprintf(pat, sizeof(pat), "%s.bak.*", path4);
        glob_t g2;
        if (glob(pat, 0, NULL, &g2) == 0) {
            for (size_t i = 0; i < g2.gl_pathc; ++i) unlink(g2.gl_pathv[i]);
            globfree(&g2);
        }
    }
    char missing[512];
    snprintf(missing, sizeof(missing), "/tmp/hx-life-missing-%d.shared", (int)getpid());
    unlink(missing);
    CHECK(hx_shared_open(missing, 0) == NULL, "create=0 on missing returned non-NULL");
    CHECK(access(missing, F_OK) != 0, "create=0 created the file");
    printf("ok  create=0 on missing returns NULL without creating\n");

    /* 5. old-schema (HXE6, schema 6) file: backed up, reset to the new
     * default preset (the three-band fields grew HxPreset) */
    {
        char path5[512];
        snprintf(path5, sizeof(path5), "/tmp/hx-life5-%d.shared", (int)getpid());
        unlink(path5);
        int fd = open(path5, O_RDWR | O_CREAT | O_TRUNC, 0600);
        CHECK(fd >= 0, "create old-schema file");
        if (fd >= 0) {
            HxShared old;
            memset(&old, 0, sizeof(old));
            old.magic = 0x48584536u; /* "HXE6" */
            old.schema = 6;
            old.preset = p; /* ax_mix 6.25 in the old layout */
            ssize_t wn = write(fd, &old, sizeof(old));
            CHECK(wn == (ssize_t)sizeof(old), "write old-schema file");
            close(fd);
        }
        HxShared *sh5 = hx_shared_open(path5, 1);
        CHECK(sh5 != NULL, "open old-schema file with create=1");
        if (sh5) {
            HxPreset d;
            hx_preset_default(&d);
            CHECK(sh5->magic == HX_SHARED_MAGIC && sh5->schema == HX_SCHEMA &&
                  sh5->preset.ax_mix == d.ax_mix && sh5->preset.stereo == d.stereo &&
                  sh5->preset.bands == d.bands && sh5->preset.split_hz == d.split_hz &&
                  sh5->preset.split2_hz == d.split2_hz &&
                  sh5->preset.hi_mix == d.hi_mix && sh5->preset.mid_mix == d.mid_mix &&
                  sh5->preset.linear_phase == d.linear_phase &&
                  sh5->preset.lo_drive == d.lo_drive &&
                  sh5->preset.hi_drive == d.hi_drive &&
                  sh5->preset.mid_drive == d.mid_drive &&
                  sh5->preset.lo_thresh == d.lo_thresh &&
                  sh5->preset.hi_thresh == d.hi_thresh &&
                  sh5->preset.mid_thresh == d.mid_thresh,
                  "old-schema file reset to new defaults (schema %u, ax_mix %.2f, "
                  "bands %d, split2 %.0f Hz, mid_mix %.1f, linear_phase %d, "
                  "lo_drive %.0f sentinel)",
                  sh5->schema, (double)sh5->preset.ax_mix,
                  sh5->preset.bands, (double)sh5->preset.split2_hz,
                  (double)sh5->preset.mid_mix,
                  sh5->preset.linear_phase,
                  (double)sh5->preset.lo_drive);
            printf("ok  old HXE6 file backed up and reset to HXE7 defaults\n");
            hx_shared_close(sh5);
        }
        CHECK(count_backups(path5) == 1, "old-schema file was not backed up (%d)",
              count_backups(path5));
        unlink(path5);
        char pat5[700];
        snprintf(pat5, sizeof(pat5), "%s.bak.*", path5);
        glob_t g3;
        memset(&g3, 0, sizeof(g3));
        if (glob(pat5, 0, NULL, &g3) == 0) {
            for (size_t i = 0; i < g3.gl_pathc; ++i) unlink(g3.gl_pathv[i]);
        }
        if (g3.gl_pathc) globfree(&g3);
    }

    unlink(path);
    char pat[700];
    snprintf(pat, sizeof(pat), "%s.bak.*", path);
    glob_t g;
    if (glob(pat, 0, NULL, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc; ++i) unlink(g.gl_pathv[i]);
        globfree(&g);
    }
    unlink(path2);

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
