/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A program run with its arguments as they are, no shell between: what
 * the command formats (command.c) run their encoders and decoders with.
 * Its standard input is a pipe madrip writes to, or nothing; its standard
 * output goes to a callback, or with its standard error into the
 * messages kept for when it fails.  Both are read all the time, by a
 * thread each, so that a program that prints a lot never stops waiting
 * for madrip to read it.  It has no other of madrip's files, and it and
 * what it starts are ended together.
 */

#ifndef MADRIP_APP_PROC_H
#define MADRIP_APP_PROC_H

#include <stdbool.h>
#include <stddef.h>

#include <madrip/core.h>

/* The program's standard output, as it comes, from the thread that reads
 * it.  An error stops the data: what follows is read and dropped, and
 * app_proc_write() and app_proc_wait() return the error. */
typedef madrip_status (*app_proc_out_fn)(void *data, const unsigned char *buf,
                                         size_t size, madrip_error *err);

typedef struct app_proc app_proc;

/*
 * The program @name would run: itself if it is a path (it has a '/', or
 * on Windows a '\\' or ':'), else the first executable of that name in
 * the PATH's directories (on Windows NAME.exe or NAME.com there; on
 * macOS Homebrew's and /usr/local's after them, which an app started
 * from Finder lacks).  malloc'd; NULL if there is none.  On Windows a
 * .bat or .cmd file is never one: cmd.exe would read its arguments again,
 * a tag's text as commands.
 */
char *app_proc_find(const char *name);

/*
 * @s, a tag's, as it may be in an argument, malloc'd; NULL if out of
 * memory.  On Windows a program is given one line, which it parts itself,
 * and one that reads it in the ANSI code page has the characters that
 * lacks as others like them: a fullwidth quote as '"', which would end the
 * argument, and what follows be options; a yen sign as a backslash.  Those
 * are replaced ("'", "_").  Elsewhere it is @s as it is.
 */
char *app_proc_text(const char *s);

/*
 * Start @program (app_proc_find()'s) with @argv (argv[0] its name, as
 * the program sees it; NULL-terminated).  With @feed, its standard input
 * is a pipe for app_proc_write(); else it has none (an empty file).
 * With @out, its standard output goes to @out; else to the messages.
 * @cancel (NULL for never) is polled as app_proc_write() and
 * app_proc_wait() wait for it, on the thread that calls them: true ends
 * it, and they return MADRIP_ERR_CANCELLED.
 * Errors: MADRIP_ERR_NOT_FOUND, MADRIP_ERR_PERMISSION or
 * MADRIP_ERR_UNSUPPORTED if it cannot be run.
 */
app_proc *app_proc_start(const char *program, char *const *argv, bool feed,
                         app_proc_out_fn out, void *out_data,
                         madrip_cancel_cb cancel, void *cancel_data,
                         madrip_error *err);

/* Write @size bytes to its standard input.  MADRIP_ERR_WRITE if it has
 * closed it (it ended, or reads no more), or @out's error. */
madrip_status app_proc_write(app_proc *p, const void *data, size_t size,
                             madrip_error *err);

/* Close its standard input, read what it has left to say, and wait for
 * it to end: its exit status in @exit_status, 128 + the signal for one a
 * signal ended.  What it started and left running is not waited for once
 * it says nothing.  @out's error, if it had one. */
madrip_status app_proc_wait(app_proc *p, int *exit_status, madrip_error *err);

/* The end of what it printed but for the data (at most 8 KiB, its
 * last lines), so far; "" for nothing.  Complete after app_proc_wait(). */
const char *app_proc_messages(app_proc *p);

/* End it if it is running, and all it started (killed: for a rip given
 * up), and free it. */
void app_proc_free(app_proc *p);

#endif
