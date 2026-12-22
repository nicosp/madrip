/* This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * An ISO 9660 file system's addresses moved to count from its file, and
 * its files copied out: madrip_iso_relocate(), madrip_iso_extract().
 * The images are make_image.py's. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <madrip/madrip.h>

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

static unsigned char *slurp(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    unsigned char *data = NULL;
    *size = 0;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0) {
        long n = ftell(f);
        rewind(f);
        data = n >= 0 ? malloc((size_t)n + 1) : NULL;
        if (data && fread(data, 1, (size_t)n, f) == (size_t)n)
            *size = (size_t)n;
    }
    fclose(f);
    return data;
}

static bool copy(const char *from, const char *to)
{
    size_t n;
    unsigned char *d = slurp(from, &n);
    FILE *f = d ? fopen(to, "wb") : NULL;
    bool ok = f && fwrite(d, 1, n, f) == n;
    if (f && fclose(f) != 0)
        ok = false;
    free(d);
    return ok;
}

static bool same(const char *a, const char *b)
{
    size_t na, nb;
    unsigned char *x = slurp(a, &na), *y = slurp(b, &nb);
    bool s = x && y && na == nb && memcmp(x, y, na) == 0;
    free(x);
    free(y);
    return s;
}

/* @path holds the @n bytes of @iso from sector @sector. */
static bool holds(const char *path, const char *iso, long sector, size_t n)
{
    size_t na, nb;
    unsigned char *x = slurp(path, &na), *y = slurp(iso, &nb);
    bool s = x && y && na == n && (size_t)sector * 2048 + n <= nb &&
             memcmp(x, y + sector * 2048, n) == 0;
    free(x);
    free(y);
    return s;
}

static void both(unsigned char *at, unsigned v)
{
    for (int i = 0; i < 4; i++)
        at[i] = at[7 - i] = (unsigned char)(v >> 8 * i);
}

/* A directory's record at @at, of @length bytes at LSN @extent. */
static size_t record(unsigned char *at, unsigned extent, unsigned length,
                     unsigned char name)
{
    at[0] = 34;
    both(at + 2, extent);
    both(at + 10, length);
    at[25] = 2;
    at[32] = 1;
    at[33] = name;
    return 34;
}

/* Directories one in another's sectors, each as long as the file: reading
 * each would take the square of its size, for ever for a disc's. */
static void test_overlapping(void)
{
    enum { SECTORS = 400, ROOT = 20, START = 1000, DIRS = 50 };
    unsigned char *b = calloc(SECTORS, 2048);
    CHECK(b != NULL);
    if (!b)
        return;
    unsigned char *vd = b + 16 * 2048, *root = b + ROOT * 2048;
    vd[0] = 1;
    memcpy(vd + 1, "CD001", 5);
    vd[129] = vd[130] = 8; /* 2048, both ways round */
    record(vd + 156, START + ROOT, 2048, 0);
    vd[2048] = 255;
    memcpy(vd + 2049, "CD001", 5);
    size_t at = record(root, START + ROOT, 2048, 0);
    at += record(root + at, START + ROOT, 2048, 1);
    for (unsigned i = 0; i < DIRS; i++)
        at += record(root + at, START + ROOT + 1 + i, 300 * 2048,
                     (unsigned char)('A' + i));
    FILE *f = fopen("iso-overlap.iso", "wb");
    CHECK(f && fwrite(b, 2048, SECTORS, f) == SECTORS);
    if (f)
        fclose(f);
    free(b);
    madrip_error err;
    CHECK(madrip_iso_relocate("iso-overlap.iso", START, NULL, &err) ==
          MADRIP_ERR_PARSE);
    remove("iso-overlap.iso");
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: test_iso PLAIN ABSOLUTE EVIL BROKEN\n");
        return EXIT_FAILURE;
    }
    const char *plain = argv[1], *absolute = argv[2], *evil = argv[3],
               *broken = argv[4];
    madrip_error err;
    madrip_iso_relocation *rel = NULL;

    /* Counting from LSN 1000: moved, it is the file system at LSN 0. */
    CHECK(copy(absolute, "iso-work.iso"));
    CHECK(madrip_iso_relocate("iso-work.iso", 1000, &rel, &err) == MADRIP_OK);
    CHECK(rel && rel->size == sizeof(*rel) && MADRIP_HAS_FIELD(rel, unchanged));
    CHECK(rel && rel->shift == 1000 && rel->addresses == 52 &&
          rel->outside == 0);
    madrip_free(rel);
    CHECK(same("iso-work.iso", plain));
    /* Again: it counts from the file already, and nothing changes. */
    CHECK(madrip_iso_relocate("iso-work.iso", 1000, &rel, &err) == MADRIP_OK);
    CHECK(rel && rel->shift == 0 && rel->addresses == 0);
    madrip_free(rel);
    CHECK(same("iso-work.iso", plain));
    /* A track at LSN 0 has nothing to move; what it did is not wanted. */
    CHECK(madrip_iso_relocate("iso-work.iso", 0, NULL, &err) == MADRIP_OK);

    /* A record that makes no sense: refused, and the file as it was. */
    CHECK(copy(broken, "iso-work.iso"));
    static madrip_iso_relocation before;
    rel = &before; /* not left as it was */
    CHECK(madrip_iso_relocate("iso-work.iso", 1000, &rel, &err) ==
          MADRIP_ERR_PARSE);
    CHECK(!rel);
    CHECK(err.code == MADRIP_E_ISO);
    CHECK(same("iso-work.iso", broken));
    /* No file system at all. */
    FILE *f = fopen("iso-work.iso", "wb");
    CHECK(f && fwrite("not an ISO", 1, 10, f) == 10);
    if (f)
        fclose(f);
    CHECK(madrip_iso_relocate("iso-work.iso", 1000, &rel, &err) ==
          MADRIP_ERR_PARSE);
    CHECK(madrip_iso_relocate("no-such.iso", 1000, &rel, &err) ==
          MADRIP_ERR_NOT_FOUND);
    CHECK(!rel);

    /* Its files, with Rock Ridge's names: A.TXT is a.text (from the
     * continuation area); B.TXT has none, so its ISO 9660 name without
     * ";1". */
    madrip_iso_extraction *x = NULL;
    madrip_status st = madrip_iso_extract(plain, "iso-work/plain", &x, &err);
    if (st == MADRIP_ERR_UNSUPPORTED) {
        fprintf(stderr, "no libiso9660: extraction not tested\n");
        CHECK(!x);
    } else {
        CHECK(st == MADRIP_OK && x && x->size == sizeof(*x));
        CHECK(x && x->files == 2 && x->directories == 1 &&
              x->bytes == 3 * 2048 && x->skipped == 0 && x->names &&
              strcmp(x->names, "Rock Ridge") == 0);
        madrip_free(x);
        CHECK(holds("iso-work/plain/a.text", plain, 29, 2048));
        CHECK(holds("iso-work/plain/DIR/B.TXT", plain, 30, 4096));

        /* A name that would climb out stays in: one component. */
        CHECK(madrip_iso_extract(evil, "iso-work/evil/in", &x, &err) ==
              MADRIP_OK);
        CHECK(x && x->files == 2);
        madrip_free(x);
        FILE *out = fopen("iso-work/escape", "rb");
        CHECK(!out);
        if (out)
            fclose(out);
        CHECK(holds("iso-work/evil/in/.._.._escape", evil, 29, 2048));

        CHECK(madrip_iso_extract(broken, "iso-work/broken", &x, &err) !=
              MADRIP_OK);
        CHECK(!x);
    }

    test_overlapping();

    if (failures)
        fprintf(stderr, "%d failures\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
