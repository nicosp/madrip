/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buffer.h"

/* Room for @n more bytes and a NUL. */
static bool reserve(app_buf *b, size_t n)
{
    if (b->failed)
        return false;
    if (n < b->cap - b->len) /* cap is over len, or both are 0 */
        return true;
    /* Up to half of what a size can be, so that doubling gets there. */
    if (n >= SIZE_MAX / 2 - b->len) {
        b->failed = true;
        return false;
    }
    size_t cap = b->cap ? b->cap : 256;
    while (cap <= b->len + n)
        cap *= 2;
    unsigned char *d = realloc(b->data, cap);
    if (!d) {
        b->failed = true;
        return false;
    }
    b->data = d;
    b->cap = cap;
    return true;
}

void app_buf_put(app_buf *b, const void *p, size_t n)
{
    if (!n || !reserve(b, n))
        return;
    memcpy(b->data + b->len, p, n);
    b->len += n;
    b->data[b->len] = 0;
}

void app_buf_puts(app_buf *b, const char *s)
{
    app_buf_put(b, s, strlen(s));
}

void app_buf_printf(app_buf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        b->failed = true;
        return;
    }
    if (!reserve(b, (size_t)n))
        return;
    va_start(ap, fmt);
    vsnprintf((char *)b->data + b->len, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->len += (size_t)n;
}

char *app_buf_take(app_buf *b)
{
    char *s = NULL;
    if (reserve(b, 0)) {
        s = (char *)b->data;
        s[b->len] = '\0';
        b->data = NULL;
    }
    app_buf_free(b);
    return s;
}

void app_buf_free(app_buf *b)
{
    free(b->data);
    memset(b, 0, sizeof(*b));
}
