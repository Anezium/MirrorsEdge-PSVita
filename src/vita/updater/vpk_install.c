#include "update.h"
#include "archive.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __vita__
#include <psp2/io/stat.h>
#endif

#define SELF "eboot.bin"
#define SFO "sce_sys/param.sfo"
#define TITLE "MEDG00001"

enum { PATH_CAP = 256, MAX_TARGETS = 2 * UP_FILES };

typedef struct {
    Member *member;
    int meta, placed;
    char path[PATH_CAP], stage[PATH_CAP], backup[PATH_CAP], hash[65];
} Entry;

typedef struct {
    unsigned index;  // position in the swap order, including parent directories
    int directory;
    char path[PATH_CAP];
} Addition;

typedef struct {
    Member members[UP_RECORDS];
    Entry files[MAX_TARGETS];
    unsigned count, replaced[MAX_TARGETS], saved;
    Addition *added;
    unsigned created, capacity;
    int mirror;
} Transaction;

enum { MISSING, REGULAR, DIRECTORY, INVALID };

static int kind(const char *path, size_t *size) {
#ifdef __vita__
    SceIoStat st;
    int rc = sceIoGetstat(path, &st);
    if (rc < 0) return (uint32_t)rc == (0x80010000u | ENOENT) ? MISSING : INVALID;
    if (SCE_S_ISDIR(st.st_mode)) return DIRECTORY;
    if (!SCE_S_ISREG(st.st_mode)) return INVALID;
#else
    struct stat st;
    if (lstat(path, &st)) return errno == ENOENT ? MISSING : INVALID;
    if (S_ISDIR(st.st_mode)) return DIRECTORY;
    if (!S_ISREG(st.st_mode)) return INVALID;
#endif
    if (size) {
        if ((uint64_t)st.st_size > SIZE_MAX) return INVALID;
        *size = (size_t)st.st_size;
    }
    return REGULAR;
}

static int valid_sfo(FILE *f, int version) {
    unsigned char b[16384];
    size_t n = fread(b, 1, sizeof b, f);
    if (n < 20 || n == sizeof b || ferror(f) || memcmp(b, "\0PSF\1\1\0\0", 8)) return 0;
    unsigned keys = le32(b+8), data = le32(b+12), count = le32(b+16);
    if (count > (n-20)/16 || 20+16*count > keys || keys > data || data > n) return 0;
    char expected[16];
    snprintf(expected, sizeof expected, "%02d.%02d", version/100, version%100);
    unsigned found = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *p = b+20+16*i;
        unsigned k = le16(p), fmt = le16(p+2), len = le32(p+4), cap = le32(p+8), off = le32(p+12);
        if (k >= data-keys || len > cap || off > n-data || cap > n-data-off) return 0;
        const char *name = (const char *)b+keys+k;
        if (!memchr(name, 0, data-keys-k)) return 0;
        int id = !strcmp(name, "TITLE_ID");
        if (!id && strcmp(name, "APP_VER")) continue;
        const char *s = id ? TITLE : expected;
        unsigned bit = id ? 1 : 2;
        if ((found & bit) || fmt != 0x204 || len != strlen(s)+1 || memcmp(s, b+data+off, len)) return 0;
        found |= bit;
    }
    return found == 3;
}

static int required(const char *path, int version, int sfo) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char magic[4];
    int ok = sfo ? valid_sfo(f, version) :
        fread(magic, 1, 4, f) == 4 && !memcmp(magic, "SCE\0", 4);
    return !fclose(f) && ok;
}

static int matches(const Entry *e, const char *path) {
    char actual[65];
    return up_hash_file(path, e->member->length, actual) && !strcmp(actual, e->hash);
}

static int target(Transaction *t, const Install *fs, Member *m, int meta) {
    unsigned i = t->count;
    Entry *e = &t->files[i];
    e->member = m;
    e->meta = meta;
    const char *root = meta ? fs->meta : fs->app;
    const char *name = meta ? m->name + strlen("sce_sys/") : m->name;
    if (snprintf(e->path, PATH_CAP, "%s/%s", root, name) >= PATH_CAP ||
        snprintf(e->stage, PATH_CAP, "%s/new%u", meta ? fs->meta_tmp : fs->tmp, i) >= PATH_CAP ||
        snprintf(e->backup, PATH_CAP, "%s/old%u", meta ? fs->meta_tmp : fs->bak, i) >= PATH_CAP)
        return 0;
    ++t->count;
    return 1;
}

// Mirror into scratch on ur0 so every rename stays on its own volume.
static int stage(FILE *f, Transaction *t, const Install *fs, int current, int version) {
    int count = up_directory(f, t->members, UP_RECORDS);
    Member *sfo = NULL, *self = NULL;
    uint64_t app = 0, meta = 0;
    for (int i = 0; i < count; ++i) {
        Member *m = t->members+i;
        if (m->directory) {
            if (!up_extract(f, m, NULL, NULL)) return 0;
            continue;
        }
        app += m->length;
        if (!strcmp(m->name, SFO)) sfo = m;
        else if (!strcmp(m->name, SELF)) self = m;
        else {
            if (!target(t, fs, m, 0)) return 0;
            if (!strcasecmp(m->name, "sce_sys/icon0.png") ||
                !strncasecmp(m->name, "sce_sys/livearea/contents/", strlen("sce_sys/livearea/contents/"))) {
                if (!target(t, fs, m, 1)) return 0;
                meta += m->length + 4096;
            }
        }
    }
    char system_dir[PATH_CAP];
    if (snprintf(system_dir, PATH_CAP, "%s/sce_sys", fs->app) >= PATH_CAP ||
        kind(system_dir, NULL) != DIRECTORY) return 0;
    if (!sfo || !self || !target(t, fs, sfo, 0) || !target(t, fs, self, 0) ||
        !fs->space(0, app + 4096*t->count)) return 0;
    if (meta) {
        if (!fs->space(1, meta) || mkdir(fs->meta_tmp, 0777)) return 0;
        t->mirror = 1;
    }
    for (unsigned i = 0; i < t->count; ++i) {
        Entry *e = t->files+i;
        FILE *out = fopen(e->stage, "wb");
        if (!out) return 0;
        int ok = up_extract(f, e->member, out, e->hash);
        if (fclose(out) || !ok || !matches(e, e->stage)) return 0;
        if (e->member == sfo || e->member == self) {
            size_t length;
            if (kind(e->path, &length) != REGULAR ||
                !required(e->stage, version, e->member == sfo)) return 0;
            if (e->member == sfo && !required(e->path, current, 1)) return 0;
            if (e->member == self) {
                char old[65];
                if (!up_hash_file(e->path, length, old) || !strcmp(old, e->hash)) return 0;
            }
        }
        fs->progress(74 + (i+1)*20/t->count);
    }
    return 1;
}

// Reserve the undo record before creating anything. Parent directories
// precede their children and only directories created by us are removed.
static int add(Transaction *t, const Install *fs, unsigned i, const char *path, int dir) {
    if (t->created == t->capacity) {
        unsigned capacity = t->capacity ? 2*t->capacity : 32;
        Addition *p = realloc(t->added, capacity*sizeof *p);
        if (!p) return 0;
        t->added = p;
        t->capacity = capacity;
    }
    Addition *a = &t->added[t->created];
    a->index = i;
    a->directory = dir;
    strcpy(a->path, path);
    if (dir ? mkdir(path, 0777) : fs->move(t->files[i].stage, path)) return 0;
    ++t->created;
    return 1;
}

static int parents(Transaction *t, const Install *fs, unsigned i) {
    Entry *e = t->files+i;
    char path[PATH_CAP];
    strcpy(path, e->path);
    char *p = path + strlen(e->meta ? fs->meta : fs->app);
    while ((p = strchr(p, '/'))) {
        *p = 0;
        int type = kind(path, NULL);
        if (type != DIRECTORY && (type != MISSING || !add(t, fs, i, path, 1))) return 0;
        *p++ = '/';
    }
    return 1;
}

static int swap(Transaction *t, const Install *fs) {
    if (!fs->flush(t->mirror) || !fs->release_mount()) return UP_FAILED;
    for (unsigned i = 0; i < t->count; ++i) {
        Entry *e = t->files+i;
        if (!parents(t, fs, i)) goto undo;
        int type = kind(e->path, NULL);
        if (type == MISSING) {
            if (i >= t->count-2) goto undo;  // required originals disappeared
            if (!add(t, fs, i, e->path, 0)) goto undo;
        } else {
            if (type != REGULAR || fs->move(e->path, e->backup)) goto undo;
            t->replaced[t->saved++] = i;
            if (fs->move(e->stage, e->path)) goto undo;
            e->placed = 1;
        }
    }
    if (!fs->flush(t->mirror)) goto undo;
    for (unsigned i = 0; i < t->count; ++i) {
        if (!matches(&t->files[i], t->files[i].path)) goto undo;
        fs->progress(94 + (i+1)*5/t->count);
    }
    return UP_OK;

undo:;
    int restored = 1;
    for (unsigned i = t->count; i-- > 0;) {
        if (t->saved && t->replaced[t->saved-1] == i) {
            Entry *e = t->files+i;
            if (e->placed && unlink(e->path)) restored = 0;
            if (fs->move(e->backup, e->path)) restored = 0;
            --t->saved;
        }
        while (t->created && t->added[t->created-1].index == i) {
            Addition *a = &t->added[--t->created];
            if (a->directory ? rmdir(a->path) : unlink(a->path)) restored = 0;
        }
    }
    return fs->flush(t->mirror) && restored ? UP_FAILED : UP_RECOVER;
}

int up_install(const Install *fs, const Release *r, int current) {
    char archive[PATH_CAP], actual[65];
    if (current <= 0 || r->version <= current || up_version(r->tag) != r->version ||
        !r->bytes || r->bytes > UP_MAX_VPK || strlen(r->hash) != 64 ||
        snprintf(archive, PATH_CAP, "%s/update.vpk", fs->tmp) >= PATH_CAP ||
        kind(fs->app, NULL) != DIRECTORY || kind(fs->bak, NULL) != MISSING ||
        kind(fs->meta_tmp, NULL) != MISSING || !fs->space(0, r->bytes) || mkdir(fs->tmp, 0777))
        return UP_FAILED;
    int result = UP_FAILED;
    Transaction *t = calloc(1, sizeof *t);
    if (!t || mkdir(fs->bak, 0777)) {
        free(t);
        rmdir(fs->tmp);
        return UP_FAILED;
    }
    if (fs->fetch(r, archive) && up_hash_file(archive, r->bytes, actual) && !strcmp(actual, r->hash)) {
        FILE *f = fopen(archive, "rb");
        if (f) {
            int ok = stage(f, t, fs, current, r->version);
            if (!fclose(f) && ok) result = swap(t, fs);
        }
    }
    if (result != UP_RECOVER) {
        unlink(archive);
        for (unsigned i = 0; i < t->count; ++i) {
            Entry *e = t->files+i;
            if (e->meta && !t->mirror) continue;
            unlink(e->stage);
            if (result == UP_OK) unlink(e->backup);
        }
        int clean = !rmdir(fs->tmp);
        if (rmdir(fs->bak)) clean = 0;
        if (t->mirror && rmdir(fs->meta_tmp)) clean = 0;
        if (result == UP_OK) {
            fs->progress(100);
            if (!clean) result = UP_CLEANUP;
        }
    }
    free(t->added);
    free(t);
    return result;
}
