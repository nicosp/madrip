/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Errors with their codes, and messages in the process's language: gettext's
 * "libmadrip" domain, where this build has it (MADRIP_NLS), else English.
 * The English of each error is kept too, for the rip log, which is read
 * back and compared between people in every language. */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "internal.h"
#include <madrip/core.h>

#ifdef MADRIP_NLS
#include <libintl.h>
#endif
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#include <limits.h> /* PATH_MAX */
#include <sys/stat.h>
#endif

#include "codes_names.h"

/* The formats here are translations, never literals: each one's English
 * is checked where it is used (MADRIP_PRINTF), and msgfmt checks that a
 * translation takes the same arguments. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
/* A message longer than madrip_error.message is cut short, as ever. */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif

const char *madrip_code_name(madrip_code code)
{
    return (size_t)code < sizeof(code_names) / sizeof(code_names[0])
               ? code_names[code]
               : NULL;
}

/* Where the catalogues are: beside libmadrip, wherever it was put, on
 * Windows (share\locale in a package's folder, or ..\share\locale from an
 * install's bin) and on macOS (an app's Contents/Resources/locale, or the
 * same two); else the install's locale directory. */
#ifndef MADRIP_LOCALEDIR /* a test's own build of this file */
#define MADRIP_LOCALEDIR ""
#endif
#if defined(_WIN32) || defined(__APPLE__)
/* An address in libmadrip, for the module it is in: a function's cannot
 * be an object pointer in ISO C. */
static const char in_module = 0;
#endif
static char translations[4096];
static madrip_once translations_once = MADRIP_ONCE_INIT;

static void find_translations(void)
{
#ifdef _WIN32
    static const wchar_t *const beside[] = {L"\\share\\locale",
                                            L"\\..\\share\\locale"};
    HMODULE module = NULL;
    wchar_t path[MAX_PATH + 32];
    DWORD n = 0;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)(const void *)&in_module, &module))
        n = GetModuleFileNameW(module, path, MAX_PATH);
    wchar_t *slash = n && n < MAX_PATH ? wcsrchr(path, L'\\') : NULL;
    for (size_t i = 0; slash && i < sizeof(beside) / sizeof(*beside); i++) {
        wcscpy(slash, beside[i]);
        DWORD a = GetFileAttributesW(path);
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) &&
            WideCharToMultiByte(CP_UTF8, 0, path, -1, translations,
                                (int)sizeof(translations), NULL, NULL) > 0)
            return;
    }
#elif defined(__APPLE__)
    static const char *const beside[] = {"/../Resources/locale",
                                         "/share/locale", "/../share/locale"};
    Dl_info info;
    char real[PATH_MAX];
    const char *slash;
    if (dladdr(&in_module, &info) && info.dli_fname &&
        realpath(info.dli_fname, real) && (slash = strrchr(real, '/')))
        for (size_t i = 0; i < sizeof(beside) / sizeof(*beside); i++) {
            struct stat st;
            snprintf(translations, sizeof(translations), "%.*s%s",
                     (int)(slash - real), real, beside[i]);
            if (stat(translations, &st) == 0 && S_ISDIR(st.st_mode))
                return;
        }
#endif
    snprintf(translations, sizeof(translations), "%s", MADRIP_LOCALEDIR);
}

const char *madrip_translations_dir(void)
{
    madrip_call_once(&translations_once, find_translations);
    return translations;
}

#ifdef MADRIP_NLS
static madrip_once bound = MADRIP_ONCE_INIT;

static void bind_domain(void)
{
    const char *dir = madrip_translations_dir();
#if defined(_WIN32) && defined(LIBINTL_VERSION) && LIBINTL_VERSION >= 0x001400
    wchar_t wide[MAX_PATH + 32];
    if (MultiByteToWideChar(CP_UTF8, 0, dir, -1, wide, MAX_PATH + 32) > 0)
        wbindtextdomain(MADRIP_GETTEXT_DOMAIN, wide);
    else
        bindtextdomain(MADRIP_GETTEXT_DOMAIN, dir);
#else
    bindtextdomain(MADRIP_GETTEXT_DOMAIN, dir);
#endif
    bind_textdomain_codeset(MADRIP_GETTEXT_DOMAIN, "UTF-8");
}
#endif

const char *madrip_tr(const char *msgid)
{
#ifdef MADRIP_NLS
    madrip_call_once(&bound, bind_domain);
    return dgettext(MADRIP_GETTEXT_DOMAIN, msgid);
#else
    return msgid;
#endif
}

const char *madrip_tr_n(const char *singular, const char *plural,
                        unsigned long n)
{
#ifdef MADRIP_NLS
    madrip_call_once(&bound, bind_domain);
    return dngettext(MADRIP_GETTEXT_DOMAIN, singular, plural, n);
#else
    return n == 1 ? singular : plural;
#endif
}

void madrip_vformat(char *out, size_t size, const char *fmt, va_list ap)
{
    vsnprintf(out, size, madrip_tr(fmt), ap);
    madrip_plain(out);
}

void madrip_vformat_n(char *out, size_t size, const char *singular,
                      const char *plural, unsigned long n, va_list ap)
{
    vsnprintf(out, size, madrip_tr_n(singular, plural, n), ap);
    madrip_plain(out);
}

/* The English of the last errors this thread set, by where it set them:
 * a few, as an error is read back (madrip_error_english()) right after
 * the call that set it. */
static MADRIP_THREAD_LOCAL struct english {
    const madrip_error *err;
    char text[sizeof(((madrip_error *)0)->message)];
} english[8];
static MADRIP_THREAD_LOCAL unsigned english_next;

static struct english *english_slot(const madrip_error *err)
{
    for (unsigned i = 0; i < 8; i++)
        if (english[i].err == err)
            return &english[i];
    struct english *e = &english[english_next++ % 8];
    e->err = err;
    return e;
}

static const struct english *english_find(const madrip_error *err)
{
    for (unsigned i = 0; i < 8; i++)
        if (err && english[i].err == err)
            return &english[i];
    return NULL;
}

const char *madrip_error_english(const madrip_error *err)
{
    const struct english *e = english_find(err);
    return e ? e->text : err ? err->message : "";
}

static madrip_status set(madrip_error *err, madrip_status status,
                         madrip_code code, const char *english_fmt,
                         const char *fmt, va_list ap)
{
    if (!err)
        return status;
    va_list again;
    va_copy(again, ap);
    err->status = status;
    err->code = code;
    vsnprintf(err->message, sizeof(err->message), fmt, ap);
    madrip_plain(err->message);
    struct english *e = english_slot(err);
    vsnprintf(e->text, sizeof(e->text), english_fmt, again);
    madrip_plain(e->text);
    va_end(again);
    return status;
}

void madrip_clear_error(madrip_error *err)
{
    if (err) {
        err->status = MADRIP_OK;
        err->code = MADRIP_CODE_NONE;
        err->message[0] = '\0';
        /* Not a slot of its own: success is common, and would push the
         * errors out. */
        for (unsigned i = 0; i < 8; i++)
            if (english[i].err == err)
                english[i].text[0] = '\0';
    }
}

madrip_status madrip_fail(madrip_error *err, madrip_status status,
                          madrip_code code, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    set(err, status, code, fmt, err ? madrip_tr(fmt) : fmt, ap);
    va_end(ap);
    return status;
}

madrip_status madrip_vfail(madrip_error *err, madrip_status status,
                           madrip_code code, const char *fmt, va_list ap)
{
    set(err, status, code, fmt, err ? madrip_tr(fmt) : fmt, ap);
    return status;
}

madrip_status madrip_fail_arguments(madrip_error *err, const char *function)
{
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_INVALID_ARGUMENTS,
                       N_("%s(): an argument is missing, out of range, or of "
                          "a size this libmadrip does not know"),
                       function);
}

madrip_status madrip_fail_memory(madrip_error *err)
{
    return madrip_fail(err, MADRIP_ERR_NO_MEMORY, MADRIP_E_NO_MEMORY,
                       N_("out of memory"));
}

madrip_status madrip_fail_cancelled(madrip_error *err)
{
    return madrip_fail(err, MADRIP_ERR_CANCELLED, MADRIP_E_CANCELLED,
                       N_("cancelled"));
}

madrip_status madrip_fail_n(madrip_error *err, madrip_status status,
                            madrip_code code, unsigned long n,
                            const char *singular, const char *plural, ...)
{
    va_list ap;
    va_start(ap, plural);
    const char *english_fmt = n == 1 ? singular : plural;
    set(err, status, code, english_fmt,
        err ? madrip_tr_n(singular, plural, n) : english_fmt, ap);
    va_end(ap);
    return status;
}

madrip_status madrip_wrap(madrip_error *err, const madrip_error *from,
                          const char *fmt, ...)
{
    if (!err || !from)
        return from ? from->status : MADRIP_ERR_INVALID_ARGUMENT;
    char prefix[512], prefix_en[512];
    va_list ap, again;
    va_start(ap, fmt);
    va_copy(again, ap);
    vsnprintf(prefix, sizeof(prefix), madrip_tr(fmt), ap);
    vsnprintf(prefix_en, sizeof(prefix_en), fmt, again);
    va_end(again);
    va_end(ap);
    /* Copied first: @from may be @err. */
    const struct english *inner = english_find(from);
    char inner_en[sizeof(((madrip_error *)0)->message)];
    char inner_tr[sizeof(inner_en)];
    snprintf(inner_en, sizeof(inner_en), "%s",
             inner ? inner->text : from->message);
    snprintf(inner_tr, sizeof(inner_tr), "%s", from->message);
    madrip_status status = from->status;
    madrip_code code = from->code;
    err->status = status;
    err->code = code;
    /* TRANSLATORS: an error, after what it happened to: "track 3: ..." */
    snprintf(err->message, sizeof(err->message), madrip_tr(N_("%s: %s")),
             prefix, inner_tr);
    struct english *e = english_slot(err);
    snprintf(e->text, sizeof(e->text), "%s: %s", prefix_en, inner_en);
    return status;
}

madrip_status madrip_fail_file(madrip_error *err, madrip_status otherwise,
                               madrip_code code, const char *fmt,
                               const char *path)
{
    int error = errno;
    madrip_status st = madrip_errno_status(error, otherwise);
    if (!err)
        return st;
    char what[sizeof(err->message)], what_en[sizeof(err->message)];
    snprintf(what, sizeof(what), madrip_tr(fmt), path);
    snprintf(what_en, sizeof(what_en), fmt, path);
    err->status = st;
    err->code = code;
    struct english *e = english_slot(err);
    if (error) {
        /* The system's reason, in its own language as strerror() gives
         * it. */
        const char *why = MADRIP_STRERROR(error);
        snprintf(err->message, sizeof(err->message), madrip_tr(N_("%s: %s")),
                 what, why);
        snprintf(e->text, sizeof(e->text), "%s: %s", what_en, why);
    } else {
        snprintf(err->message, sizeof(err->message), "%s", what);
        snprintf(e->text, sizeof(e->text), "%s", what_en);
    }
    return st;
}

void madrip_error_log(const madrip_error *err, char *out, size_t size)
{
    const char *name = madrip_code_name(err->code);
    if (name)
        snprintf(out, size, "%s [%s]", madrip_error_english(err), name);
    else
        snprintf(out, size, "%s", madrip_error_english(err));
}

madrip_status madrip_error_forward(madrip_error *err, const madrip_error *from)
{
    if (err && err != from) {
        *err = *from;
        const struct english *inner = english_find(from);
        if (inner) {
            char text[sizeof(inner->text)];
            snprintf(text, sizeof(text), "%s", inner->text);
            struct english *e = english_slot(err);
            snprintf(e->text, sizeof(e->text), "%s", text);
        }
    }
    return from->status;
}
