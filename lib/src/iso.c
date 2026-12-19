/* This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ISO 9660 of a later session: its addresses moved to count from the
 * track, so that the file mounts.  First every address is found and
 * checked, then all are changed. */
#include "internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <madrip/core.h>
#include <madrip/template.h>

#define BLOCK 2048
#define MAX_PATCHES (1u << 24)
#define MAX_CE_DEPTH 16

struct patch {
    long offset;
    bool big_endian;
};

struct visited {
    uint32_t *v;
    size_t n, cap;
};

struct walk {
    FILE *f;
    long size;
    uint32_t shift;
    struct patch *p;
    size_t n, cap;
    struct visited dirs, ces;
    int32_t outside;
    bool susp;           /* Rock Ridge's SUSP: CE entries to follow */
    unsigned susp_skip;  /* SP's bytes to skip in each system use area */
    char why[160];       /* what made no sense */
};

static uint32_t le32(const unsigned char *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 |
           (uint32_t)b[3] << 24;
}

static uint32_t be32(const unsigned char *b)
{
    return (uint32_t)b[3] | (uint32_t)b[2] << 8 | (uint32_t)b[1] << 16 |
           (uint32_t)b[0] << 24;
}

MADRIP_PRINTF(2, 3)
static bool fail(struct walk *w, const char *fmt, ...)
{
    if (!w->why[0]) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(w->why, sizeof(w->why), fmt, ap);
        va_end(ap);
    }
    return false;
}

static bool get(struct walk *w, long offset, void *buf, size_t n)
{
    if (offset < 0 || (unsigned long)offset > (unsigned long)w->size ||
        n > (size_t)(w->size - offset))
        return fail(w, "byte %ld is past the end", offset);
    if (fseek(w->f, offset, SEEK_SET) != 0 || fread(buf, 1, n, w->f) != n)
        return fail(w, "cannot read byte %ld", offset);
    return true;
}

static bool seen(struct visited *s, uint32_t key)
{
    for (size_t i = 0; i < s->n; i++)
        if (s->v[i] == key)
            return true;
    if (s->n == s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 64;
        uint32_t *v = realloc(s->v, cap * sizeof(*v));
        if (!v)
            return true; /* out of memory: add() fails too */
        s->v = v;
        s->cap = cap;
    }
    s->v[s->n++] = key;
    return false;
}

static bool add(struct walk *w, long offset, bool big_endian)
{
    if (w->n == w->cap) {
        size_t cap = w->cap ? w->cap * 2 : 256;
        struct patch *p =
            cap <= MAX_PATCHES ? realloc(w->p, cap * sizeof(*p)) : NULL;
        if (!p)
            return fail(w, "too many addresses, or out of memory");
        w->p = p;
        w->cap = cap;
    }
    w->p[w->n].offset = offset;
    w->p[w->n++].big_endian = big_endian;
    return true;
}

/* The address @v at @offset (and, both-endian, its big-endian copy 4
 * bytes on): to change if it is in the track.  @*rel gets it as it will
 * be; false if it is not to change (0, or before the track). */
static bool address(struct walk *w, long offset, uint32_t v, bool both,
                    bool big_endian, uint32_t *rel)
{
    if (v == 0)
        return false;
    if (v < w->shift) {
        w->outside++;
        return false;
    }
    if (!add(w, offset, big_endian) || (both && !add(w, offset + 4, true)))
        return false;
    *rel = v - w->shift;
    return true;
}

/* A SUSP system use area: CE entries' continuation areas. */
static bool susp(struct walk *w, long offset, const unsigned char *b, size_t n,
                 int depth)
{
    if (depth > MAX_CE_DEPTH)
        return fail(w, "Rock Ridge continuation areas too deep");
    for (size_t i = 0; i + 4 <= n;) {
        unsigned len = b[i + 2];
        if (len < 4 || i + len > n)
            break;
        if (b[i] == 'S' && b[i + 1] == 'T')
            break;
        if (b[i] == 'C' && b[i + 1] == 'E' && len >= 28) {
            uint32_t block = le32(b + i + 4), off = le32(b + i + 12),
                     size = le32(b + i + 20), rel;
            if (address(w, offset + (long)i + 4, block, true, false, &rel) &&
                !seen(&w->ces, rel * BLOCK + off)) {
                if (off >= BLOCK || size > BLOCK - off || !size)
                    return fail(w,
                                "a Rock Ridge CE entry at byte %ld makes "
                                "no sense",
                                offset + (long)i);
                unsigned char area[BLOCK];
                long at = (long)rel * BLOCK + (long)off;
                if (!get(w, at, area, size) ||
                    !susp(w, at, area, size, depth + 1))
                    return false;
            }
        }
        if (w->why[0])
            return false;
        i += len;
    }
    return true;
}

struct dir {
    uint32_t extent, length;
};

/* Each directory of a tree, from its root: their records' extents, and
 * Rock Ridge's for the primary tree. */
static bool tree(struct walk *w, uint32_t root, uint32_t length, bool primary)
{
    size_t cap = 64, n = 0;
    struct dir *stack = malloc(cap * sizeof(*stack));
    if (!stack)
        return fail(w, "out of memory");
    stack[n++] = (struct dir){root, length};
    bool ok = true;
    while (ok && n) {
        struct dir d = stack[--n];
        if (seen(&w->dirs, d.extent))
            continue;
        if (d.length > (uint32_t)w->size) {
            ok = fail(w, "a directory at sector %u is %u bytes", d.extent,
                      d.length);
            break;
        }
        unsigned char b[BLOCK];
        for (uint32_t s = 0; ok && s * BLOCK < d.length; s++) {
            long base = ((long)d.extent + (long)s) * BLOCK;
            if (!(ok = get(w, base, b, BLOCK)))
                break;
            for (unsigned pos = 0;
                 ok && pos + 34 <= BLOCK && s * BLOCK + pos < d.length;) {
                unsigned len = b[pos];
                if (len == 0)
                    break; /* the rest of the sector is unused */
                unsigned name = b[pos + 32];
                if (len < 34 || pos + len > BLOCK || 33 + name > len) {
                    ok = fail(w,
                              "a directory record at byte %ld makes no "
                              "sense",
                              base + (long)pos);
                    break;
                }
                const unsigned char *r = b + pos;
                bool dot = name == 1 && (r[33] == 0 || r[33] == 1);
                uint32_t rel;
                if (address(w, base + (long)pos + 2, le32(r + 2), true, false,
                            &rel) &&
                    (r[25] & 2) && !dot) {
                    if (n == cap) {
                        struct dir *more =
                            realloc(stack, cap * 2 * sizeof(*stack));
                        if (!more) {
                            ok = fail(w, "out of memory");
                            break;
                        }
                        stack = more;
                        cap *= 2;
                    }
                    stack[n++] = (struct dir){rel, le32(r + 10)};
                }
                if (primary && w->susp) {
                    unsigned su = 33 + name + (name & 1 ? 0 : 1) + w->susp_skip;
                    /* CD-ROM XA's record first, if there. */
                    if (su + 14 <= len && r[su + 6] == 'X' && r[su + 7] == 'A')
                        su += 14;
                    if (su < len)
                        ok = susp(w, base + (long)pos + (long)su, r + su,
                                  len - su, 0);
                }
                ok = ok && !w->why[0];
                pos += len;
            }
        }
    }
    free(stack);
    return ok;
}

/* A path table at the address in the descriptor at @field. */
static bool path_table(struct walk *w, long field, uint32_t at, uint32_t size,
                       bool big_endian)
{
    uint32_t rel;
    if (!address(w, field, at, false, big_endian, &rel))
        return !w->why[0];
    if (size > (uint32_t)w->size)
        return fail(w, "a path table of %u bytes", size);
    unsigned char *t = malloc(size ? size : 1);
    if (!t)
        return fail(w, "out of memory");
    long base = (long)rel * BLOCK;
    bool ok = get(w, base, t, size);
    for (uint32_t i = 0; ok && i + 8 <= size;) {
        unsigned name = t[i];
        if (name == 0)
            break;
        uint32_t v = big_endian ? be32(t + i + 2) : le32(t + i + 2), dummy;
        address(w, base + (long)i + 2, v, false, big_endian, &dummy);
        ok = !w->why[0];
        i += 8 + name + (name & 1);
    }
    free(t);
    return ok;
}

/* El Torito's boot catalogue: its entries' load addresses. */
static bool boot_catalog(struct walk *w, long field, uint32_t at)
{
    uint32_t rel;
    if (!address(w, field, at, false, false, &rel))
        return !w->why[0];
    unsigned char c[BLOCK];
    long base = (long)rel * BLOCK;
    if (!get(w, base, c, BLOCK))
        return false;
    if (c[0] != 1 || c[30] != 0x55 || c[31] != 0xAA)
        return fail(w, "El Torito's boot catalogue makes no sense");
    uint32_t dummy;
    address(w, base + 32 + 8, le32(c + 32 + 8), false, false, &dummy);
    /* Section headers (0x90, the last 0x91), each with its entries. */
    for (unsigned pos = 64; pos + 32 <= BLOCK && !w->why[0];) {
        unsigned char kind = c[pos];
        if (kind != 0x90 && kind != 0x91)
            break;
        unsigned count = (unsigned)c[pos + 2] | (unsigned)c[pos + 3] << 8;
        pos += 32;
        for (unsigned e = 0; e < count && pos + 32 <= BLOCK; e++, pos += 32)
            address(w, base + (long)pos + 8, le32(c + pos + 8), false, false,
                    &dummy);
        if (kind == 0x91)
            break;
    }
    return !w->why[0];
}

static int compare(const void *a, const void *b)
{
    long x = ((const struct patch *)a)->offset,
         y = ((const struct patch *)b)->offset;
    return (x > y) - (x < y);
}

madrip_status madrip_iso_relocate_into(const char *path, int32_t start,
                                       madrip_iso_relocation *result,
                                       madrip_error *err)
{
    madrip_iso_relocation res = {0};
    res.size = sizeof(res);
    if (result)
        *result = res;
    if (!path || start < 0)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no file, or a start before the disc");
    struct walk w = {0};
    w.f = madrip_fopen(path, "rb+");
    if (!w.f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    madrip_status st = MADRIP_OK;
    if (fseek(w.f, 0, SEEK_END) != 0 || (w.size = ftell(w.f)) < 0) {
        st = madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot read", path);
        goto done;
    }

    /* The primary volume descriptor says where the file system counts
     * from: its root directory either is in the file as it is, or is
     * past it by the track's start. */
    unsigned char vd[BLOCK];
    bool ok = get(&w, 16L * BLOCK, vd, BLOCK) && vd[0] == 1 &&
              memcmp(vd + 1, "CD001", 5) == 0;
    if (!ok) {
        st = madrip_set_error(err, MADRIP_ERR_PARSE,
                              "%s: no ISO 9660 file system", path);
        goto done;
    }
    if (le32(vd + 128) % 65536 != BLOCK) {
        st = madrip_set_error(err, MADRIP_ERR_PARSE,
                              "%s: blocks of %u bytes, not 2048", path,
                              le32(vd + 128) & 0xFFFF);
        goto done;
    }
    uint32_t root = le32(vd + 156 + 2);
    if (start == 0 || root < (uint32_t)start ||
        (long)(root - (uint32_t)start) * BLOCK >= w.size) {
        /* It counts from the file already. */
        madrip_clear_error(err);
        goto done;
    }
    w.shift = (uint32_t)start;

    /* Rock Ridge (SUSP): the root's "." record says, with SP. */
    {
        unsigned char r[BLOCK];
        long at = (long)(root - w.shift) * BLOCK;
        if (get(&w, at, r, BLOCK) && r[0] >= 34 + 7 && r[32] == 1 &&
            r[34] == 'S' && r[35] == 'P' && r[38] == 0xBE && r[39] == 0xEF) {
            w.susp = true;
            w.susp_skip = r[40];
        }
        w.why[0] = '\0';
    }

    for (long s = 16; ok && s < 16 + 64; s++) {
        long at = s * BLOCK;
        if (!(ok = get(&w, at, vd, BLOCK)))
            break;
        if (memcmp(vd + 1, "CD001", 5) != 0) {
            ok = fail(&w, "volume descriptor %ld makes no sense", s);
            break;
        }
        uint32_t rel;
        if (vd[0] == 255)
            break;
        if (vd[0] == 0 && memcmp(vd + 7, "EL TORITO SPECIFICATION", 23) == 0) {
            ok = boot_catalog(&w, at + 71, le32(vd + 71));
        } else if (vd[0] == 1 || vd[0] == 2) {
            /* The volume's size counts from the disc's start too. */
            address(&w, at + 80, le32(vd + 80), true, false, &rel);
            uint32_t size = le32(vd + 132);
            ok = path_table(&w, at + 140, le32(vd + 140), size, false) &&
                 path_table(&w, at + 144, le32(vd + 144), size, false) &&
                 path_table(&w, at + 148, be32(vd + 148), size, true) &&
                 path_table(&w, at + 152, be32(vd + 152), size, true);
            if (ok && address(&w, at + 156 + 2, le32(vd + 156 + 2), true, false,
                              &rel))
                ok = tree(&w, rel, le32(vd + 156 + 10), vd[0] == 1);
            ok = ok && !w.why[0];
        }
    }
    if (ok) {
        /* What else is there, which madrip leaves: UDF's descriptors
         * after ISO 9660's, an HFS hybrid's Apple partition map. */
        unsigned char b[8];
        for (long s = 17; s < 16 + 64; s++)
            if (get(&w, s * BLOCK, b, 6) && memcmp(b + 1, "BEA01", 5) == 0) {
                snprintf(res.unchanged, sizeof(res.unchanged), "UDF");
                break;
            }
        if (get(&w, 0, b, 2) && b[0] == 'E' && b[1] == 'R' &&
            get(&w, 512, b, 2) && b[0] == 'P' && b[1] == 'M')
            snprintf(res.unchanged + strlen(res.unchanged),
                     sizeof(res.unchanged) - strlen(res.unchanged), "%sHFS",
                     res.unchanged[0] ? ", " : "");
        w.why[0] = '\0';
    }
    if (!ok || w.why[0]) {
        st = madrip_set_error(err, MADRIP_ERR_PARSE,
                              "%s: the file system's addresses were left: %s",
                              path, w.why[0] ? w.why : "it makes no sense");
        goto done;
    }

    /* Every address once, then all changed. */
    qsort(w.p, w.n, sizeof(*w.p), compare);
    size_t kept = 0;
    for (size_t i = 0; i < w.n; i++)
        if (!kept || w.p[kept - 1].offset != w.p[i].offset)
            w.p[kept++] = w.p[i];
    for (size_t i = 0; i < kept && st == MADRIP_OK; i++) {
        unsigned char b[4];
        bool be = w.p[i].big_endian;
        if (!get(&w, w.p[i].offset, b, 4)) {
            st =
                madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot read", path);
            break;
        }
        uint32_t v = (be ? be32(b) : le32(b)) - w.shift;
        for (int k = 0; k < 4; k++)
            b[be ? 3 - k : k] = (unsigned char)(v >> (8 * k));
        if (fseek(w.f, w.p[i].offset, SEEK_SET) != 0 ||
            fwrite(b, 1, 4, w.f) != 4)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), path);
    }
    if (st == MADRIP_OK) {
        res.shift = (int32_t)w.shift;
        res.addresses = (int32_t)kept;
        res.outside = w.outside;
    }

done:
    if (fclose(w.f) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    free(w.p);
    free(w.dirs.v);
    free(w.ces.v);
    if (result)
        *result = res;
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

/* --------------------------------------------------------------------- */
/* Its files, copied out                                                 */

#ifdef MADRIP_HAVE_ISO9660
#include <cdio/iso9660.h>

#define MAX_DEPTH 64
#define MAX_ENTRIES 1000000u
#define READ_BLOCKS 32

struct extract {
    iso9660_t *iso;
    madrip_iso_extraction *res;
    unsigned char *buf;
    uint32_t entries;
};

static char *join(const char *a, const char *b, const char *between)
{
    size_t n = strlen(a) + strlen(between) + strlen(b) + 1;
    char *s = malloc(n);
    if (s)
        snprintf(s, n, "%s%s%s", a, between, b);
    return s;
}

/* The name to make: without ISO 9660's version (";1"), which a Rock
 * Ridge record without a name of its own has too; and, but for Rock
 * Ridge's, without the "." before it when there is no extension. */
static char *local_name(const iso9660_stat_t *s)
{
    const char *n = s->filename;
    size_t len = strlen(n);
    const char *semi = strrchr(n, ';');
    if (semi && semi[1]) {
        bool digits = true;
        for (const char *c = semi + 1; *c; c++)
            digits = digits && *c >= '0' && *c <= '9';
        if (digits)
            len = (size_t)(semi - n);
    }
    if (s->rr.b3_rock != yep && len > 1 && n[len - 1] == '.')
        len--;
    return madrip_path_component(n, len);
}

static madrip_status copy_file(struct extract *x, const iso9660_stat_t *s,
                               const char *path, madrip_error *err)
{
    FILE *f = madrip_fopen(path, "wb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                N_("%s: cannot create"), path);
    madrip_status st = MADRIP_OK;
    uint64_t left = s->total_size;
    lsn_t lsn = s->lsn;
    while (left && st == MADRIP_OK) {
        uint64_t blocks = (left + ISO_BLOCKSIZE - 1) / ISO_BLOCKSIZE;
        if (blocks > READ_BLOCKS)
            blocks = READ_BLOCKS;
        long want = (long)blocks * ISO_BLOCKSIZE;
        size_t n = left < (uint64_t)want ? (size_t)left : (size_t)want;
        if (iso9660_iso_seek_read(x->iso, x->buf, lsn, (long)blocks) != want)
            st = madrip_set_error(err, MADRIP_ERR_PARSE,
                                  "%s: sector %ld is past the file system",
                                  path, (long)lsn);
        else if (fwrite(x->buf, 1, n, f) != n)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), path);
        lsn += (lsn_t)blocks;
        left -= n;
    }
    if (fclose(f) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    if (st == MADRIP_OK) {
        x->res->files++;
        x->res->bytes += (int64_t)s->total_size; /* libiso9660's */
    }
    return st;
}

/* The directory @iso_path ("/DIR/") into @dir. */
static madrip_status copy_dir(struct extract *x, const char *iso_path,
                              const char *dir, int depth, madrip_error *err)
{
    if (depth > MAX_DEPTH)
        return madrip_set_error(err, MADRIP_ERR_PARSE,
                                "%s: directories more than %d deep", iso_path,
                                MAX_DEPTH);
    if (madrip_mkdir(dir) != 0)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                N_("%s: cannot create"), dir);
    CdioISO9660FileList_t *list = iso9660_ifs_readdir(x->iso, iso_path);
    if (!list)
        return madrip_set_error(err, MADRIP_ERR_PARSE,
                                "%s: cannot read the directory", iso_path);
    madrip_status st = MADRIP_OK;
    /* The names made here: two the same once made safe, the first is
     * kept (what was there before is written over). */
    char **made = NULL;
    size_t made_count = 0, made_cap = 0;
    CdioListNode_t *node;
    _CDIO_LIST_FOREACH(node, list)
    {
        const iso9660_stat_t *s = _cdio_list_node_data(node);
        if (st != MADRIP_OK)
            break;
        if (strcmp(s->filename, ".") == 0 || strcmp(s->filename, "..") == 0)
            continue;
        if (++x->entries > MAX_ENTRIES) {
            st = madrip_set_error(err, MADRIP_ERR_PARSE, "more than %u files",
                                  MAX_ENTRIES);
            break;
        }
        if (s->rr.b3_rock == yep && (s->rr.st_mode & 0170000) == 0120000) {
            x->res->skipped++; /* a symbolic link */
            continue;
        }
        char *name = local_name(s);
        char *path = name ? join(dir, name, "/") : NULL;
        char *inner = path && s->type == _STAT_DIR
                          ? join(iso_path, s->filename, "")
                          : NULL;
        char *inner_dir = inner ? join(inner, "/", "") : NULL;
        bool twice = false;
        for (size_t i = 0; name && i < made_count && !twice; i++)
            twice = strcmp(made[i], name) == 0;
        if (name && !twice && made_count == made_cap) {
            size_t cap = made_cap ? made_cap * 2 : 32;
            char **more = realloc(made, cap * sizeof(*more));
            if (more) {
                made = more;
                made_cap = cap;
            }
        }
        if (!path || (s->type == _STAT_DIR && !inner_dir) ||
            (!twice && made_count == made_cap)) {
            st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        } else if (twice) {
            x->res->skipped++;
        } else if (s->type == _STAT_DIR) {
            st = copy_dir(x, inner_dir, path, depth + 1, err);
            if (st == MADRIP_OK)
                x->res->directories++;
        } else {
            st = copy_file(x, s, path, err);
        }
        if (name && !twice && st == MADRIP_OK && made_count < made_cap) {
            made[made_count++] = name;
            name = NULL;
        }
        free(name);
        free(path);
        free(inner);
        free(inner_dir);
    }
    for (size_t i = 0; i < made_count; i++)
        free(made[i]);
    free(made);
    iso9660_filelist_free(list);
    return st;
}

/* Whether the root has Rock Ridge. */
static bool rock_ridge(iso9660_t *iso)
{
    CdioISO9660FileList_t *list = iso9660_ifs_readdir(iso, "/");
    bool rock = false;
    CdioListNode_t *node;
    if (list) {
        _CDIO_LIST_FOREACH(node, list)
        {
            const iso9660_stat_t *s = _cdio_list_node_data(node);
            rock = rock || s->rr.b3_rock == yep;
        }
        iso9660_filelist_free(list);
    }
    return rock;
}

madrip_status madrip_iso_extract_into(const char *iso_path,
                                      const char *directory,
                                      madrip_iso_extraction *result,
                                      madrip_error *err)
{
    madrip_iso_extraction res = {0};
    res.size = sizeof(res);
    if (result)
        *result = res;
    if (!iso_path || !directory)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no ISO or directory");
    /* Rock Ridge's names first: they are the whole name, as made; else
     * Joliet's; else ISO 9660's. */
    iso9660_t *iso = iso9660_open_ext(iso_path, ISO_EXTENSION_ROCK_RIDGE);
    res.names = "Rock Ridge";
    if (iso && !rock_ridge(iso)) {
        iso9660_close(iso);
        iso = iso9660_open_ext(iso_path, ISO_EXTENSION_ALL);
        res.names =
            iso && iso9660_ifs_get_joliet_level(iso) ? "Joliet" : "ISO 9660";
    }
    if (!iso)
        return madrip_set_error(err, MADRIP_ERR_PARSE,
                                "%s: no ISO 9660 file system that can be "
                                "read",
                                iso_path);
    struct extract x = {iso, &res, malloc((size_t)READ_BLOCKS * ISO_BLOCKSIZE),
                        0};
    madrip_status st =
        x.buf ? madrip_path_make_parents(directory, err) : MADRIP_ERR_NO_MEMORY;
    if (!x.buf)
        madrip_set_error(err, st, "out of memory");
    if (st == MADRIP_OK)
        st = copy_dir(&x, "/", directory, 0, err);
    free(x.buf);
    iso9660_close(iso);
    if (result)
        *result = res;
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

#else

madrip_status madrip_iso_extract_into(const char *iso_path,
                                      const char *directory,
                                      madrip_iso_extraction *result,
                                      madrip_error *err)
{
    (void)iso_path;
    (void)directory;
    if (result) {
        memset(result, 0, sizeof(*result));
        result->size = sizeof(*result);
    }
    return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                            "this madrip was built without libiso9660, "
                            "which copies files out of an ISO");
}

#endif

madrip_status madrip_iso_relocate(const char *path, int32_t start,
                                  madrip_iso_relocation **result,
                                  madrip_error *err)
{
    madrip_iso_relocation *res = NULL;
    if (result) {
        *result = NULL;
        if (!(res = malloc(sizeof(*res))))
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    madrip_iso_relocation own;
    madrip_status st =
        madrip_iso_relocate_into(path, start, res ? res : &own, err);
    if (st == MADRIP_OK && result)
        *result = res;
    else
        free(res);
    return st;
}

madrip_status madrip_iso_extract(const char *iso_path, const char *directory,
                                 madrip_iso_extraction **result,
                                 madrip_error *err)
{
    madrip_iso_extraction *res = NULL;
    if (result) {
        *result = NULL;
        if (!(res = malloc(sizeof(*res))))
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    madrip_iso_extraction own;
    madrip_status st =
        madrip_iso_extract_into(iso_path, directory, res ? res : &own, err);
    if (st == MADRIP_OK && result)
        *result = res;
    else
        free(res);
    return st;
}
