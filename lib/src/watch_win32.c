/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Windows tells top-level windows, hidden ones too, of discs put in and
 * taken out, and of drives plugged in and unplugged (a CD drive's volume
 * is there without a disc): WM_DEVICECHANGE, DBT_DEVICEARRIVAL and
 * DBT_DEVICEREMOVECOMPLETE for a volume.  The watch's thread has such a
 * window, and looks at the drives when it hears.  An event wakes it to
 * stop. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dbt.h>
#include <winioctl.h>

#include "internal.h"
#include "watch_private.h"

struct win32_watch {
    HANDLE thread;
    HANDLE stop;  /* set to stop the thread */
    HANDLE ready; /* set once the thread has its window, or has none */
    bool window;  /* it has */
};

/* IOCTL_STORAGE_CHECK_VERIFY2, as Explorer asks, on a handle without
 * read access: it does not spin the disc up. */
static bool has_disc(const char *device)
{
    char path[MAX_PATH];
    /* libcdio's names are D: or \\.\D: */
    if (strlen(device) == 2 && device[1] == ':')
        snprintf(path, sizeof(path), "\\\\.\\%s", device);
    else
        snprintf(path, sizeof(path), "%s", device);
    HANDLE h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD bytes;
    BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_CHECK_VERIFY2, NULL, 0, NULL, 0,
                              &bytes, NULL);
    CloseHandle(h);
    return ok != FALSE;
}

static const wchar_t class_name[] = L"madrip watch";

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam,
                                    LPARAM lparam)
{
    if (message == WM_DEVICECHANGE &&
        (wparam == DBT_DEVICEARRIVAL || wparam == DBT_DEVICEREMOVECOMPLETE)) {
        const DEV_BROADCAST_HDR *hdr = (const DEV_BROADCAST_HDR *)lparam;
        madrip_watch *w =
            (madrip_watch *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (w && hdr && hdr->dbch_devicetype == DBT_DEVTYP_VOLUME)
            madrip_watch_look(w, true, has_disc);
        return TRUE;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static HWND make_window(madrip_watch *w)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = class_name;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return NULL;
    /* Top-level, never shown: a message-only window (HWND_MESSAGE) gets
     * no broadcasts. */
    HWND hwnd = CreateWindowExW(0, class_name, L"", WS_OVERLAPPED, 0, 0, 0, 0,
                                NULL, NULL, instance, NULL);
    if (hwnd)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
    return hwnd;
}

static DWORD WINAPI run(void *opaque)
{
    madrip_watch *w = opaque;
    struct win32_watch *b = w->backend;
    madrip_use_ctx(w->ctx);
    HWND hwnd = make_window(w);
    b->window = hwnd != NULL;
    /* Before any message is taken: what is in the drives now is no
     * change. */
    if (hwnd)
        madrip_watch_look(w, false, has_disc);
    SetEvent(b->ready);
    if (!hwnd)
        return 0;

    for (;;) {
        DWORD r = MsgWaitForMultipleObjects(1, &b->stop, FALSE, INFINITE,
                                            QS_ALLINPUT);
        if (r != WAIT_OBJECT_0 + 1)
            break; /* stopped, or failed */
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    DestroyWindow(hwnd);
    return 0;
}

static void release(struct win32_watch *b)
{
    if (b->thread) {
        SetEvent(b->stop);
        WaitForSingleObject(b->thread, INFINITE);
        CloseHandle(b->thread);
    }
    if (b->stop)
        CloseHandle(b->stop);
    if (b->ready)
        CloseHandle(b->ready);
    free(b);
}

madrip_status madrip_watch_start(madrip_watch *w, madrip_watch_method method,
                                 madrip_error *err)
{
    (void)method; /* the one this system has: madrip_watch_new() asks */
    struct win32_watch *b = calloc(1, sizeof(*b));
    if (!b)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    w->backend = b;
    b->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    b->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (b->stop && b->ready)
        b->thread = CreateThread(NULL, 0, run, w, 0, NULL);
    if (b->thread)
        WaitForSingleObject(b->ready, INFINITE);
    if (!b->window) {
        release(b);
        w->backend = NULL;
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "cannot make a window to hear of discs put "
                                "in: they cannot be noticed");
    }
    return MADRIP_OK;
}

void madrip_watch_stop(madrip_watch *w)
{
    release(w->backend);
    w->backend = NULL;
}
