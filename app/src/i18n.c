/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* libmadrip-app's errors, with their codes, and its messages in the
 * process's language: gettext's "libmadrip-app" domain, where this build
 * has it (MADRIP_APP_NLS), else English. */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "app_internal.h"
#include <madrip/core.h>
#include <madrip-app/codes.h>

#ifdef MADRIP_APP_NLS
#include <libintl.h>
#endif

#include "codes_names.h"

/* The formats here are translations, never literals: each one's English
 * is checked where it is used (APP_PRINTF), and msgfmt checks that a
 * translation takes the same arguments. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
/* A message longer than madrip_error.message is cut short, as ever. */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif

#define CODES_FIRST 1001

const char *madrip_app_code_name(madrip_code code)
{
    int n = (int)code;
    if (n >= CODES_FIRST &&
        (size_t)(n - CODES_FIRST) < sizeof(code_names) / sizeof(*code_names))
        return code_names[n - CODES_FIRST];
    return madrip_code_name(code);
}

#ifdef MADRIP_APP_NLS
#ifdef _WIN32
static INIT_ONCE bound = INIT_ONCE_STATIC_INIT;
#else
#include <pthread.h>
static pthread_once_t bound = PTHREAD_ONCE_INIT;
#endif

#if defined(_WIN32) && defined(LIBINTL_VERSION) && LIBINTL_VERSION >= 0x001400
/* An address in libmadrip-app, for the module it is in: a function's
 * cannot be an object pointer in ISO C. */
static const char in_module;
#endif

/* Where the translations are: the install's locale directory, or on
 * Windows the one beside the DLL (or program) libmadrip-app is in,
 * ..\share\locale, wherever it was put. */
static void bind_domain(void)
{
#if defined(_WIN32) && defined(LIBINTL_VERSION) && LIBINTL_VERSION >= 0x001400
    HMODULE module = NULL;
    wchar_t path[MAX_PATH + 32];
    DWORD n = 0;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)(const void *)&in_module, &module))
        n = GetModuleFileNameW(module, path, MAX_PATH);
    wchar_t *slash = n && n < MAX_PATH ? wcsrchr(path, L'\\') : NULL;
    if (slash) {
        wcscpy(slash, L"\\..\\share\\locale");
        wbindtextdomain(APP_GETTEXT_DOMAIN, path);
    } else {
        bindtextdomain(APP_GETTEXT_DOMAIN, MADRIP_APP_LOCALEDIR);
    }
#else
    bindtextdomain(APP_GETTEXT_DOMAIN, MADRIP_APP_LOCALEDIR);
#endif
    bind_textdomain_codeset(APP_GETTEXT_DOMAIN, "UTF-8");
}

#ifdef _WIN32
static BOOL CALLBACK bind_once(PINIT_ONCE once, PVOID param, PVOID *context)
{
    (void)once;
    (void)param;
    (void)context;
    bind_domain();
    return TRUE;
}
#endif
#endif

const char *app_tr(const char *msgid)
{
#ifdef MADRIP_APP_NLS
#ifdef _WIN32
    InitOnceExecuteOnce(&bound, bind_once, NULL, NULL);
#else
    pthread_once(&bound, bind_domain);
#endif
    return dgettext(APP_GETTEXT_DOMAIN, msgid);
#else
    return msgid;
#endif
}

static madrip_status set(madrip_error *err, madrip_status status,
                         madrip_code code, const char *fmt, va_list ap)
{
    if (!err)
        return status;
    err->status = status;
    err->code = code;
    vsnprintf(err->message, sizeof(err->message), app_tr(fmt), ap);
    return status;
}

madrip_status app_fail(madrip_error *err, madrip_status status, int code,
                       const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    set(err, status, (madrip_code)code, fmt, ap);
    va_end(ap);
    return status;
}

madrip_status app_fail_text(madrip_error *err, madrip_status status, int code,
                            const char *text)
{
    if (err) {
        err->status = status;
        err->code = (madrip_code)code;
        snprintf(err->message, sizeof(err->message), "%s", app_tr(text));
    }
    return status;
}

madrip_status app_fail_memory(madrip_error *err)
{
    return app_fail(err, MADRIP_ERR_NO_MEMORY, MADRIP_E_NO_MEMORY,
                    N_("out of memory"));
}

madrip_status app_fail_arguments(madrip_error *err, const char *function)
{
    return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_APP_E_BAD_CALL,
                    N_("%s(): an argument is missing, out of range, or of "
                       "a size this libmadrip-app does not know"),
                    function);
}

madrip_status app_fail_file(madrip_error *err, madrip_status otherwise,
                            int code, const char *fmt, const char *path)
{
    int error = errno;
    madrip_status st = error ? app_errno_status(error, otherwise) : otherwise;
    if (!err)
        return st;
    char what[sizeof(err->message)];
    snprintf(what, sizeof(what), app_tr(fmt), path);
    err->status = st;
    err->code = (madrip_code)code;
    if (error)
        /* TRANSLATORS: an error, then the system's reason, as strerror()
         * gives it. */
        snprintf(err->message, sizeof(err->message), app_tr(N_("%s: %s")), what,
                 APP_STRERROR(error));
    else
        snprintf(err->message, sizeof(err->message), "%s", what);
    return st;
}

madrip_status app_wrap(madrip_error *err, const madrip_error *from,
                       const char *fmt, ...)
{
    if (!err || !from)
        return from ? from->status : MADRIP_ERR_INVALID_ARGUMENT;
    char prefix[512], inner[sizeof(err->message)];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(prefix, sizeof(prefix), app_tr(fmt), ap);
    va_end(ap);
    /* Copied first: @from may be @err. */
    snprintf(inner, sizeof(inner), "%s", from->message);
    err->status = from->status;
    err->code = from->code;
    /* TRANSLATORS: an error, after what it happened to: "[rip] passes:
     * ...", or a file and line, "madrip.conf:12: ...". */
    snprintf(err->message, sizeof(err->message), app_tr(N_("%s: %s")), prefix,
             inner);
    return err->status;
}
