/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A buffer that grows as it is written, of bytes or of text.
 */

#ifndef MADRIP_APP_BUFFER_H
#define MADRIP_APP_BUFFER_H

#include <stdbool.h>
#include <stddef.h>

#include "app_internal.h"

/* Starts as {0}; app_buf_free() frees it.  Once memory runs out, @failed
 * is set, what it has is kept, and what is put after is dropped: checked
 * once, at the end.  @data has a NUL after its @len bytes, or is NULL if
 * nothing was put. */
typedef struct app_buf {
    unsigned char *data;
    size_t len, cap;
    bool failed;
} app_buf;

void app_buf_put(app_buf *b, const void *p, size_t n);
/* @s, a string, or @fmt's. */
void app_buf_puts(app_buf *b, const char *s);
void app_buf_printf(app_buf *b, const char *fmt, ...) APP_PRINTF(2, 3);
/* Its text, "" if nothing was put: the caller's to free, and @b empty
 * again.  NULL if memory ran out. */
char *app_buf_take(app_buf *b);
void app_buf_free(app_buf *b);

#endif
