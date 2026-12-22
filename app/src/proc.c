/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Programs run without a shell (proc.h): posix_spawn() elsewhere,
 * CreateProcessW() on Windows, its handles given to that process alone.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* pipe2() */
#endif
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L /* posix_spawn(), sigtimedwait() */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE /* F_SETNOSIGPIPE, POSIX_SPAWN_CLOEXEC_DEFAULT */
#endif
#endif

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"
#include "proc.h"
#include <madrip-app/codes.h>

#ifdef _WIN32
#include <process.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef __USE_GNU
extern char **environ; /* glibc declares it with _GNU_SOURCE */
#endif
#endif

/* How often a wait polls the cancel callback at the least, in
 * milliseconds. */
#define POLL_MS 50
/* A program that has ended, but whose output something it started has
 * open still: how long that may say nothing before it is let be. */
#define QUIET_MS 2000

/* What is kept of what it prints: its last 8 KiB. */
#define MESSAGES_MAX 8192

#ifdef _WIN32
typedef HANDLE app_fd;
#define NO_FD NULL
#else
typedef int app_fd;
#define NO_FD (-1)
#endif

struct reader {
    struct app_proc *p;
    app_fd fd;
    bool data; /* stdout to the callback; else the messages */
#ifdef _WIN32
    HANDLE thread;
#else
    pthread_t thread;
#endif
    bool started;
};

struct app_proc {
    char *program; /* as its definition names it, for messages */
#ifdef _WIN32
    HANDLE process;
    CRITICAL_SECTION lock;
#else
    pid_t pid;
    pthread_mutex_t lock;
#endif
    bool running; /* not yet waited for */
    app_fd in;    /* its standard input, ours to write; NO_FD if none */
    struct reader out, errs;
    app_proc_out_fn cb;
    void *cb_data;
    madrip_cancel_cb cancel;
    void *cancel_data;
#ifdef _WIN32
    HANDLE job; /* it and all it starts; NULL if it could not be made */
    volatile LONG stop; /* the readers are to end */
    /* Its input, written by a thread of its own, so that a program that
     * does not read it can be given up: one piece at a time. */
    HANDLE writer, go, written;
    const unsigned char *piece;
    DWORD piece_size;
    bool piece_ok, quit;
#else
    int wake[2]; /* closed at its writing end: the readers are to end */
#endif
    /* Under lock: */
    uint64_t seen;    /* bytes read of what it says */
    int reading;      /* the readers still at it */
    bool failed;      /* the callback failed: error says why */
    madrip_error error;
    char messages[MESSAGES_MAX + 1];
    size_t n_messages;
};

static void lock(app_proc *p)
{
#ifdef _WIN32
    EnterCriticalSection(&p->lock);
#else
    pthread_mutex_lock(&p->lock);
#endif
}

static void unlock(app_proc *p)
{
#ifdef _WIN32
    LeaveCriticalSection(&p->lock);
#else
    pthread_mutex_unlock(&p->lock);
#endif
}

static bool has_failed(app_proc *p)
{
    lock(p);
    bool f = p->failed;
    unlock(p);
    return f;
}

/* Keep @n bytes more of what it says: its end, dropping its start (from
 * a line's start, where there is one) as it grows. */
static void add_messages(app_proc *p, const char *buf, size_t n)
{
    lock(p);
    if (n >= MESSAGES_MAX) {
        buf += n - MESSAGES_MAX / 2;
        n = MESSAGES_MAX / 2;
        p->n_messages = 0;
    }
    if (p->n_messages + n > MESSAGES_MAX) {
        size_t drop = p->n_messages + n - MESSAGES_MAX / 2;
        if (drop > p->n_messages)
            drop = p->n_messages;
        const char *nl = memchr(p->messages + drop, '\n', p->n_messages - drop);
        if (nl)
            drop = (size_t)(nl + 1 - p->messages);
        memmove(p->messages, p->messages + drop, p->n_messages - drop);
        p->n_messages -= drop;
    }
    memcpy(p->messages + p->n_messages, buf, n);
    p->n_messages += n;
    p->messages[p->n_messages] = '\0';
    unlock(p);
}

static bool asked_to_stop(const app_proc *p)
{
    return p->cancel && p->cancel(p->cancel_data);
}

static madrip_status fail_cancelled(madrip_error *err)
{
    return app_fail(err, MADRIP_ERR_CANCELLED, MADRIP_E_CANCELLED,
                    N_("cancelled"));
}

/* A reader begins or ends. */
static void count_reader(app_proc *p, int by)
{
    lock(p);
    p->reading += by;
    unlock(p);
}

/* Whether what a program that has ended left behind may be heard still:
 * its readers are not done, and it said something in the last QUIET_MS.
 * @seen and @quiet are the wait's, which passed @ms more. */
static bool heard_still(app_proc *p, uint64_t *seen, int *quiet, int ms)
{
    lock(p);
    bool done = p->reading == 0, more = p->seen != *seen;
    *seen = p->seen;
    unlock(p);
    *quiet = more ? 0 : *quiet + ms;
    return !done && *quiet < QUIET_MS;
}

static void got(struct reader *r, const unsigned char *buf, size_t n)
{
    app_proc *p = r->p;
    lock(p);
    p->seen += n;
    unlock(p);
    if (!r->data) {
        add_messages(p, (const char *)buf, n);
        return;
    }
    if (has_failed(p))
        return; /* dropped */
    madrip_error e;
    if (p->cb(p->cb_data, buf, n, &e) != MADRIP_OK) {
        lock(p);
        p->failed = true;
        p->error = e;
        unlock(p);
    }
}

const char *app_proc_messages(app_proc *p)
{
    return p ? p->messages : "";
}

/* --------------------------------------------------------------------- */
#ifdef _WIN32

static wchar_t *wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? malloc((size_t)n * sizeof(*w)) : NULL;
    if (w && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) !=
                 n) {
        free(w);
        w = NULL;
    }
    return w;
}

static char *narrow(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = n > 0 ? malloc((size_t)n) : NULL;
    if (s && WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL) != n) {
        free(s);
        s = NULL;
    }
    return s;
}

static bool ends_with_i(const char *s, const char *end)
{
    size_t n = strlen(s), m = strlen(end);
    if (n < m)
        return false;
    for (size_t i = 0; i < m; i++)
        if (app_ascii_tolower((unsigned char)s[n - m + i]) != end[i])
            return false;
    return true;
}

static bool is_batch(const char *path)
{
    return ends_with_i(path, ".bat") || ends_with_i(path, ".cmd");
}

static bool is_file(const wchar_t *path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

char *app_proc_find(const char *name)
{
    if (!name || !*name || is_batch(name))
        return NULL;
    if (strpbrk(name, "/\\:")) {
        wchar_t *w = wide(name);
        bool ok = w && is_file(w);
        free(w);
        return ok ? app_strdup(name) : NULL;
    }
    wchar_t *wname = wide(name);
    if (!wname)
        return NULL;
    bool has_ext = strchr(name, '.') != NULL;
    static const wchar_t *exts[] = {L"", L".exe", L".com"};
    DWORD n = GetEnvironmentVariableW(L"PATH", NULL, 0);
    wchar_t *path = n ? malloc(n * sizeof(*path)) : NULL;
    char *found = NULL;
    if (path && GetEnvironmentVariableW(L"PATH", path, n) < n) {
        wchar_t *ctx = NULL;
        for (wchar_t *dir = wcstok(path, L";", &ctx); dir && !found;
             dir = wcstok(NULL, L";", &ctx)) {
            if (!*dir)
                continue;
            for (size_t e = has_ext ? 0 : 1; e < 3 && !found; e++) {
                size_t len = wcslen(dir) + wcslen(wname) + 8;
                wchar_t *cand = malloc(len * sizeof(*cand));
                if (!cand)
                    break;
                swprintf(cand, len, L"%ls\\%ls%ls", dir, wname, exts[e]);
                if (is_file(cand)) {
                    char *u = narrow(cand);
                    if (u && !is_batch(u))
                        found = u;
                    else
                        free(u);
                }
                free(cand);
            }
        }
    }
    free(path);
    free(wname);
    return found;
}

char *app_proc_text(const char *s)
{
    wchar_t *w = wide(s);
    if (!w)
        return NULL;
    for (wchar_t *c = w; *c; c++) {
        if (*c < 0x80)
            continue;
        /* What an ANSI program's line has for it: Windows takes the most
         * like it that the code page has. */
        char a[8];
        int n =
            WideCharToMultiByte(CP_ACP, 0, c, 1, a, (int)sizeof(a), NULL, NULL);
        if (n == 1 && a[0] == '"')
            *c = L'\'';
        else if (n == 1 && a[0] == '\\')
            *c = L'_';
    }
    char *out = narrow(w);
    free(w);
    return out;
}

/* Whether @arg is to be quoted: it has what parts arguments, or may have
 * in an ANSI program's line (a wide space made a plain one). */
static bool needs_quotes(const wchar_t *arg)
{
    if (!*arg || wcspbrk(arg, L" \t\n\v\""))
        return true;
    for (; *arg; arg++)
        if (*arg >= 0x80)
            return true;
    return false;
}

/* @arg added to @line as CommandLineToArgvW() and the C runtimes read it
 * back: quoted if it has to be, its backslashes doubled before a quote. */
static void quote_arg(wchar_t *line, size_t *at, const wchar_t *arg)
{
    bool q = needs_quotes(arg);
    if (q)
        line[(*at)++] = L'"';
    for (const wchar_t *c = arg;; c++) {
        size_t slashes = 0;
        while (*c == L'\\') {
            slashes++;
            c++;
        }
        if (!*c) {
            /* Before the closing quote, each backslash doubled. */
            for (size_t i = 0; i < (q ? slashes * 2 : slashes); i++)
                line[(*at)++] = L'\\';
            break;
        }
        if (*c == L'"') {
            for (size_t i = 0; i < slashes * 2 + 1; i++)
                line[(*at)++] = L'\\';
        } else {
            for (size_t i = 0; i < slashes; i++)
                line[(*at)++] = L'\\';
        }
        line[(*at)++] = *c;
    }
    if (q)
        line[(*at)++] = L'"';
}

static wchar_t *command_line(char *const *argv)
{
    size_t len = 1, count = 0;
    wchar_t **w = NULL;
    while (argv[count])
        count++;
    if (!(w = calloc(count + 1, sizeof(*w))))
        return NULL;
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++)
        if ((ok = (w[i] = wide(argv[i])) != NULL))
            len += wcslen(w[i]) * 2 + 3 + 1;
    wchar_t *line = ok ? malloc(len * sizeof(*line)) : NULL;
    if (line) {
        size_t at = 0;
        for (size_t i = 0; i < count; i++) {
            if (i)
                line[at++] = L' ';
            quote_arg(line, &at, w[i]);
        }
        line[at] = L'\0';
    }
    for (size_t i = 0; i < count; i++)
        free(w[i]);
    free(w);
    return line;
}

static unsigned __stdcall read_thread(void *arg)
{
    struct reader *r = arg;
    unsigned char buf[65536];
    DWORD n;
    while (!InterlockedCompareExchange(&r->p->stop, 0, 0) &&
           ReadFile(r->fd, buf, sizeof(buf), &n, NULL) && n > 0)
        got(r, buf, n);
    count_reader(r->p, -1);
    return 0;
}

static bool start_reader(struct reader *r)
{
    count_reader(r->p, 1);
    uintptr_t t = _beginthreadex(NULL, 0, read_thread, r, 0, NULL);
    if (!t) {
        count_reader(r->p, -1);
        return false;
    }
    r->thread = (HANDLE)t;
    r->started = true;
    return true;
}

/* Its thread ended, and its pipe closed.  With p->stop set, one waiting on
 * a pipe that something else has open is called off. */
static void join_reader(struct reader *r)
{
    if (r->started) {
        while (WaitForSingleObject(r->thread, 20) == WAIT_TIMEOUT)
            if (InterlockedCompareExchange(&r->p->stop, 0, 0))
                CancelSynchronousIo(r->thread);
        CloseHandle(r->thread);
        r->started = false;
    }
    if (r->fd) {
        CloseHandle(r->fd);
        r->fd = NULL;
    }
}

static void close_fd(app_fd *fd)
{
    if (*fd) {
        CloseHandle(*fd);
        *fd = NULL;
    }
}

static unsigned __stdcall write_thread(void *arg)
{
    app_proc *p = arg;
    for (;;) {
        WaitForSingleObject(p->go, INFINITE);
        if (p->quit)
            return 0;
        DWORD at = 0, n = 0;
        while (at < p->piece_size &&
               WriteFile(p->in, p->piece + at, p->piece_size - at, &n, NULL) &&
               n)
            at += n;
        p->piece_ok = at == p->piece_size;
        SetEvent(p->written);
    }
}

static bool start_writer(app_proc *p)
{
    uintptr_t t = 0;
    if ((p->go = CreateEventW(NULL, FALSE, FALSE, NULL)) &&
        (p->written = CreateEventW(NULL, FALSE, FALSE, NULL)))
        t = _beginthreadex(NULL, 0, write_thread, p, 0, NULL);
    p->writer = (HANDLE)t;
    return t != 0;
}

/* Its input's end. */
static void close_input(app_proc *p)
{
    if (p->writer) {
        p->quit = true;
        SetEvent(p->go);
        WaitForSingleObject(p->writer, INFINITE);
        CloseHandle(p->writer);
        p->writer = NULL;
    }
    if (p->go)
        CloseHandle(p->go);
    if (p->written)
        CloseHandle(p->written);
    p->go = p->written = NULL;
    close_fd(&p->in);
}

/* It, and all it started, ended now; and its readers. */
static void end_now(app_proc *p)
{
    if (p->running) {
        if (!p->job || !TerminateJobObject(p->job, 1))
            TerminateProcess(p->process, 1);
        WaitForSingleObject(p->process, INFINITE);
    }
    InterlockedExchange(&p->stop, 1);
}

/* A pipe, the child's end inheritable: @child_reads says which end that
 * is. */
static bool make_pipe(HANDLE *ours, HANDLE *theirs, bool child_reads)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE r, w;
    if (!CreatePipe(&r, &w, &sa, 0))
        return false;
    *ours = child_reads ? w : r;
    *theirs = child_reads ? r : w;
    SetHandleInformation(*ours, HANDLE_FLAG_INHERIT, 0);
    return true;
}

static madrip_status start_failed(madrip_error *err, const char *program,
                                  DWORD error)
{
    madrip_status st = error == ERROR_FILE_NOT_FOUND ||
                               error == ERROR_PATH_NOT_FOUND
                           ? MADRIP_ERR_NOT_FOUND
                       : error == ERROR_ACCESS_DENIED ? MADRIP_ERR_PERMISSION
                                                      : MADRIP_ERR_UNSUPPORTED;
    wchar_t text[256];
    char why[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, error, 0, text, 256, NULL);
    while (n && (text[n - 1] == L'\r' || text[n - 1] == L'\n' ||
                 text[n - 1] == L'.'))
        text[--n] = L'\0';
    if (!n || !WideCharToMultiByte(CP_UTF8, 0, text, -1, why, (int)sizeof(why),
                                   NULL, NULL))
        snprintf(why, sizeof(why), "%lu", (unsigned long)error);
    return app_fail(err, st, MADRIP_APP_E_COMMAND_START,
                    N_("cannot run %s (%s)"), program, why);
}

app_proc *app_proc_start(const char *program, char *const *argv, bool feed,
                         app_proc_out_fn out, void *out_data,
                         madrip_cancel_cb cancel, void *cancel_data,
                         madrip_error *err)
{
    if (!program || !argv || !argv[0]) {
        app_fail_arguments(err, __func__);
        return NULL;
    }
    if (is_batch(program)) {
        app_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_APP_E_COMMAND_BATCH,
                 N_("%s: a batch file is not run, for cmd.exe would read its "
                    "arguments as commands"),
                 program);
        return NULL;
    }
    app_proc *p = calloc(1, sizeof(*p));
    if (!p) {
        app_fail_memory(err);
        return NULL;
    }
    InitializeCriticalSection(&p->lock);
    p->cb = out;
    p->cb_data = out_data;
    p->cancel = cancel;
    p->cancel_data = cancel_data;
    p->out.p = p->errs.p = p;
    p->out.data = out != NULL;
    HANDLE child_in = NULL, child_out = NULL, child_err = NULL;
    wchar_t *wprogram = wide(program), *line = command_line(argv);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = NULL;
    bool ok = (p->program = app_strdup(argv[0])) && wprogram && line;
    if (!ok) {
        app_fail_memory(err);
        goto fail;
    }
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    if (feed)
        ok = make_pipe(&p->in, &child_in, true);
    else
        ok = (child_in = CreateFileW(L"NUL", GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                     OPEN_EXISTING, 0, NULL)) !=
             INVALID_HANDLE_VALUE;
    if (!ok)
        child_in = NULL;
    ok = ok && make_pipe(&p->out.fd, &child_out, false) &&
         make_pipe(&p->errs.fd, &child_err, false);
    if (!ok) {
        start_failed(err, program, GetLastError());
        goto fail;
    }

    /* The three handles alone inherited: not another command's, started
     * from another thread meanwhile. */
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    HANDLE inherit[3] = {child_in, child_out, child_err};
    if (!(attrs = malloc(size)) ||
        !InitializeProcThreadAttributeList(attrs, 1, 0, &size) ||
        !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherit, sizeof(inherit), NULL, NULL)) {
        free(attrs);
        attrs = NULL;
        app_fail_memory(err);
        goto fail;
    }
    STARTUPINFOEXW si;
    memset(&si, 0, sizeof(si));
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = child_in;
    si.StartupInfo.hStdOutput = child_out;
    si.StartupInfo.hStdError = child_err;
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi;
    /* No console window of its own: from the window, none would flash. */
    if (!CreateProcessW(wprogram, line, NULL, NULL, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW |
                            CREATE_SUSPENDED,
                        NULL, NULL, &si.StartupInfo, &pi)) {
        start_failed(err, program, GetLastError());
        goto fail;
    }
    /* In a job before it runs, and so all it starts is. */
    if ((p->job = CreateJobObjectW(NULL, NULL)) &&
        !AssignProcessToJobObject(p->job, pi.hProcess)) {
        CloseHandle(p->job);
        p->job = NULL;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    p->process = pi.hProcess;
    p->running = true;
    DeleteProcThreadAttributeList(attrs);
    free(attrs);
    attrs = NULL;
    CloseHandle(child_in);
    CloseHandle(child_out);
    CloseHandle(child_err);
    child_in = child_out = child_err = NULL;
    free(wprogram);
    free(line);
    if (!start_reader(&p->out) || !start_reader(&p->errs) ||
        (feed && !start_writer(p))) {
        app_fail_memory(err);
        app_proc_free(p);
        return NULL;
    }
    app_clear_error(err);
    return p;

fail:
    if (attrs) {
        DeleteProcThreadAttributeList(attrs);
        free(attrs);
    }
    if (child_in)
        CloseHandle(child_in);
    if (child_out)
        CloseHandle(child_out);
    if (child_err)
        CloseHandle(child_err);
    free(wprogram);
    free(line);
    app_proc_free(p);
    return NULL;
}

madrip_status app_proc_write(app_proc *p, const void *data, size_t size,
                             madrip_error *err)
{
    if (!p || !p->in)
        return app_fail_arguments(err, __func__);
    const unsigned char *d = data;
    while (size) {
        if (has_failed(p)) {
            lock(p);
            madrip_error e = p->error;
            unlock(p);
            return app_error_forward(err, &e);
        }
        p->piece = d;
        p->piece_size = size > 65536 ? 65536 : (DWORD)size;
        SetEvent(p->go);
        bool stopped = false;
        while (WaitForSingleObject(p->written, POLL_MS) == WAIT_TIMEOUT) {
            if (!stopped && asked_to_stop(p)) {
                end_now(p); /* which breaks the pipe */
                stopped = true;
            }
            if (stopped)
                CancelSynchronousIo(p->writer);
        }
        if (stopped)
            return fail_cancelled(err);
        if (!p->piece_ok)
            return app_fail(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_INPUT,
                            N_("%s stopped reading its input"), p->program);
        d += p->piece_size;
        size -= p->piece_size;
    }
    return MADRIP_OK;
}

madrip_status app_proc_wait(app_proc *p, int *exit_status, madrip_error *err)
{
    if (exit_status)
        *exit_status = -1;
    if (!p || !p->running)
        return app_fail_arguments(err, __func__);
    close_input(p);
    uint64_t seen = 0;
    int quiet = 0;
    bool cancelled = false;
    while (!cancelled &&
           WaitForSingleObject(p->process, POLL_MS) == WAIT_TIMEOUT)
        cancelled = asked_to_stop(p);
    /* The pipes end once it, and whatever it started, has closed them:
     * what it left running is not waited for once it says nothing. */
    while (!cancelled && heard_still(p, &seen, &quiet, 10)) {
        Sleep(10);
        cancelled = asked_to_stop(p);
    }
    if (cancelled)
        end_now(p);
    InterlockedExchange(&p->stop, 1);
    DWORD code = 0;
    GetExitCodeProcess(p->process, &code);
    CloseHandle(p->process);
    p->process = NULL;
    p->running = false;
    join_reader(&p->out);
    join_reader(&p->errs);
    if (cancelled)
        return fail_cancelled(err);
    if (exit_status)
        *exit_status = (int)code;
    if (p->failed)
        return app_error_forward(err, &p->error);
    app_clear_error(err);
    return MADRIP_OK;
}

void app_proc_free(app_proc *p)
{
    if (!p)
        return;
    /* It first: a write to it under way ends with it. */
    end_now(p);
    close_input(p);
    if (p->running) {
        CloseHandle(p->process);
        p->running = false;
    }
    if (p->job)
        CloseHandle(p->job);
    join_reader(&p->out);
    join_reader(&p->errs);
    DeleteCriticalSection(&p->lock);
    free(p->program);
    free(p);
}

/* --------------------------------------------------------------------- */
#else

char *app_proc_text(const char *s)
{
    return app_strdup(s);
}

static bool executable(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) &&
           access(path, X_OK) == 0;
}

char *app_proc_find(const char *name)
{
    if (!name || !*name)
        return NULL;
    if (strchr(name, '/'))
        return executable(name) ? app_strdup(name) : NULL;
    const char *env = getenv("PATH");
#ifdef __APPLE__
    static const char extra[] = ":/opt/homebrew/bin:/usr/local/bin";
#else
    static const char extra[] = "";
#endif
    if (!env)
        env = "/usr/bin:/bin";
    size_t n = strlen(env) + sizeof(extra);
    char *path = malloc(n);
    if (!path)
        return NULL;
    snprintf(path, n, "%s%s", env, extra);
    char *found = NULL;
    for (char *dir = path; dir && !found;) {
        char *colon = strchr(dir, ':');
        if (colon)
            *colon = '\0';
        /* An empty entry, or a relative one, is not looked in: the
         * directory madrip happens to be in is not a place for programs. */
        if (*dir == '/') {
            size_t len = strlen(dir) + strlen(name) + 2;
            char *cand = malloc(len);
            if (!cand)
                break;
            snprintf(cand, len, "%s/%s", dir, name);
            if (executable(cand))
                found = cand;
            else
                free(cand);
        }
        dir = colon ? colon + 1 : NULL;
    }
    free(path);
    return found;
}

/* Reads until the pipe ends; or once woken, what is in it already (16
 * reads at most, for something that never stops). */
static void *read_thread(void *arg)
{
    struct reader *r = arg;
    unsigned char buf[65536];
    int left = 16;
    for (;;) {
        struct pollfd f[2] = {{r->fd, POLLIN, 0}, {r->p->wake[0], POLLIN, 0}};
        if (poll(f, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (f[1].revents && (!f[0].revents || left-- == 0))
            break;
        if (!f[0].revents)
            continue;
        ssize_t n = read(r->fd, buf, sizeof(buf));
        if (n > 0)
            got(r, buf, (size_t)n);
        else if (n == 0 || errno != EINTR)
            break;
    }
    count_reader(r->p, -1);
    return NULL;
}

static bool start_reader(struct reader *r)
{
    count_reader(r->p, 1);
    if (pthread_create(&r->thread, NULL, read_thread, r) != 0) {
        count_reader(r->p, -1);
        return false;
    }
    r->started = true;
    return true;
}

static void close_fd(app_fd *fd)
{
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

static void join_reader(struct reader *r)
{
    if (r->started) {
        pthread_join(r->thread, NULL);
        r->started = false;
    }
    close_fd(&r->fd);
}

/* A pipe whose ends are not inherited by what is started later. */
static int make_pipe(int fds[2])
{
#if defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) ||       \
    defined(__OpenBSD__)
    return pipe2(fds, O_CLOEXEC);
#else
    if (pipe(fds) != 0)
        return -1;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return 0;
#endif
}

app_proc *app_proc_start(const char *program, char *const *argv, bool feed,
                         app_proc_out_fn out, void *out_data,
                         madrip_cancel_cb cancel, void *cancel_data,
                         madrip_error *err)
{
    if (!program || !argv || !argv[0]) {
        app_fail_arguments(err, __func__);
        return NULL;
    }
    app_proc *p = calloc(1, sizeof(*p));
    if (!p) {
        app_fail_memory(err);
        return NULL;
    }
    pthread_mutex_init(&p->lock, NULL);
    p->in = p->out.fd = p->errs.fd = -1;
    p->wake[0] = p->wake[1] = -1;
    p->cb = out;
    p->cb_data = out_data;
    p->cancel = cancel;
    p->cancel_data = cancel_data;
    p->out.p = p->errs.p = p;
    p->out.data = out != NULL;
    int in[2] = {-1, -1}, o[2] = {-1, -1}, e[2] = {-1, -1};
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    bool have_fa = false, have_attr = false;
    int rc = 0;
    if (!(p->program = app_strdup(argv[0]))) {
        app_fail_memory(err);
        goto fail;
    }
    if ((feed && make_pipe(in) != 0) || make_pipe(o) != 0 ||
        make_pipe(e) != 0 || make_pipe(p->wake) != 0) {
        rc = errno;
        goto spawn_failed;
    }
    if ((rc = posix_spawn_file_actions_init(&fa)) != 0)
        goto spawn_failed;
    have_fa = true;
    if (feed)
        rc = posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    else
        rc = posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY,
                                              0);
    if (!rc)
        rc = posix_spawn_file_actions_adddup2(&fa, o[1], 1);
    if (!rc)
        rc = posix_spawn_file_actions_adddup2(&fa, e[1], 2);
#ifdef MADRIP_HAVE_SPAWN_CLOSEFROM
    /* No other: the drive's, which libcdio opens without FD_CLOEXEC. */
    if (!rc)
        rc = posix_spawn_file_actions_addclosefrom_np(&fa, 3);
#endif
    if (rc)
        goto spawn_failed;
    if ((rc = posix_spawnattr_init(&attr)) != 0)
        goto spawn_failed;
    have_attr = true;
    /* Signals as a program expects them: SIGPIPE's default (madrip's own
     * may ignore it), none blocked. */
    sigset_t def, none;
    sigemptyset(&def);
    sigaddset(&def, SIGPIPE);
    sigemptyset(&none);
    short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
    /* A process group of its own, with all it starts: ended together.  So
     * Ctrl-C at a terminal is madrip's alone, which ends them. */
    flags |= POSIX_SPAWN_SETPGROUP;
    posix_spawnattr_setpgroup(&attr, 0);
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    /* macOS: no descriptor but the three, whatever another thread opened
     * without FD_CLOEXEC. */
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    posix_spawnattr_setsigdefault(&attr, &def);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setflags(&attr, flags);
    rc = posix_spawn(&p->pid, program, &fa, &attr, argv, environ);
    if (rc)
        goto spawn_failed;
    p->running = true;
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    if (feed) {
        close(in[0]);
        p->in = in[1];
        /* So that a program that does not read it can be given up. */
        fcntl(p->in, F_SETFL, O_NONBLOCK);
#ifdef F_SETNOSIGPIPE
        fcntl(p->in, F_SETNOSIGPIPE, 1);
#endif
    }
    close(o[1]);
    close(e[1]);
    p->out.fd = o[0];
    p->errs.fd = e[0];
    if (!start_reader(&p->out) || !start_reader(&p->errs)) {
        app_fail_memory(err);
        app_proc_free(p);
        return NULL;
    }
    app_clear_error(err);
    return p;

spawn_failed:
    app_fail(err, app_errno_status(rc, MADRIP_ERR_UNSUPPORTED),
             MADRIP_APP_E_COMMAND_START, N_("cannot run %s (%s)"), program,
             APP_STRERROR(rc));
fail:
    if (have_fa)
        posix_spawn_file_actions_destroy(&fa);
    if (have_attr)
        posix_spawnattr_destroy(&attr);
    for (int i = 0; i < 2; i++) {
        close_fd(&in[i]);
        close_fd(&o[i]);
        close_fd(&e[i]);
    }
    app_proc_free(p);
    return NULL;
}

/* write(), without the SIGPIPE a program that stopped reading would send
 * (which would end madrip): blocked in this thread, and taken back if it
 * came. */
static ssize_t write_nosig(int fd, const void *data, size_t size)
{
#ifdef F_SETNOSIGPIPE
    return write(fd, data, size); /* set on the descriptor */
#else
    sigset_t pipe_set, old, pending;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_set, &old);
    bool before = sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE);
    ssize_t n = write(fd, data, size);
    int saved = errno;
    /* It may come with a write that wrote some of it, too. */
    if (!before && sigpending(&pending) == 0 &&
        sigismember(&pending, SIGPIPE)) {
        struct timespec zero = {0, 0};
        while (sigtimedwait(&pipe_set, NULL, &zero) < 0 && errno == EINTR)
            ;
    }
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    errno = saved;
    return n;
#endif
}

madrip_status app_proc_write(app_proc *p, const void *data, size_t size,
                             madrip_error *err)
{
    if (!p || p->in < 0)
        return app_fail_arguments(err, __func__);
    const unsigned char *d = data;
    while (size) {
        if (has_failed(p)) {
            lock(p);
            madrip_error e = p->error;
            unlock(p);
            return app_error_forward(err, &e);
        }
        ssize_t n = write_nosig(p->in, d, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd f = {p->in, POLLOUT, 0};
            if (poll(&f, 1, POLL_MS) == 0 && asked_to_stop(p))
                return fail_cancelled(err);
            continue;
        }
        if (n <= 0)
            return app_fail(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_INPUT,
                            N_("%s stopped reading its input"), p->program);
        d += n;
        size -= (size_t)n;
    }
    return MADRIP_OK;
}

/* The readers told to end, and ended. */
static void stop_readers(app_proc *p)
{
    close_fd(&p->wake[1]);
    join_reader(&p->out);
    join_reader(&p->errs);
}

/* It, and all it started that is in its group, ended now. */
static void end_now(app_proc *p)
{
    if (!p->running)
        return;
    if (kill(-p->pid, SIGKILL) != 0)
        kill(p->pid, SIGKILL);
    while (waitpid(p->pid, NULL, 0) < 0 && errno == EINTR)
        ;
    p->running = false;
}

madrip_status app_proc_wait(app_proc *p, int *exit_status, madrip_error *err)
{
    if (exit_status)
        *exit_status = -1;
    if (!p || !p->running)
        return app_fail_arguments(err, __func__);
    close_fd(&p->in);
    int status = 0, quiet = 0, ms = 1;
    uint64_t seen = 0;
    /* Until it has ended, and what it said is read: what it left running,
     * with its output open, is not waited for once that says nothing. */
    while (p->running || heard_still(p, &seen, &quiet, ms)) {
        if (asked_to_stop(p)) {
            end_now(p);
            stop_readers(p);
            return fail_cancelled(err);
        }
        if (p->running) {
            pid_t ended = waitpid(p->pid, &status, WNOHANG);
            if (ended == p->pid) {
                p->running = false;
                ms = 1;
                continue;
            }
            if (ended < 0 && errno != EINTR) {
                int error = errno;
                p->running = false;
                stop_readers(p);
                return app_fail(
                    err, MADRIP_ERR_UNSUPPORTED, MADRIP_APP_E_COMMAND_START,
                    N_("cannot run %s (%s)"), p->program, APP_STRERROR(error));
            }
        }
        struct timespec nap = {0, ms * 1000000L};
        nanosleep(&nap, NULL);
        ms = ms * 2 < POLL_MS ? ms * 2 : POLL_MS;
    }
    stop_readers(p);
    if (exit_status)
        *exit_status = WIFEXITED(status)     ? WEXITSTATUS(status)
                       : WIFSIGNALED(status) ? 128 + WTERMSIG(status)
                                             : -1;
    if (p->failed)
        return app_error_forward(err, &p->error);
    app_clear_error(err);
    return MADRIP_OK;
}

void app_proc_free(app_proc *p)
{
    if (!p)
        return;
    close_fd(&p->in);
    end_now(p);
    /* Its pipes end with it, but for what left its group and has them
     * still: that is not waited for. */
    stop_readers(p);
    close_fd(&p->wake[0]);
    pthread_mutex_destroy(&p->lock);
    free(p->program);
    free(p);
}

#endif
