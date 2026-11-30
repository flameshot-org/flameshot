// SPDX-License-Identifier: GPL-3.0-or-later

#include "windowpicker.h"

#ifdef Q_OS_WIN
#include <windows.h>

#include <QLibrary>

namespace {
constexpr DWORD kDwmCloaked = 14;    // DWMWA_CLOAKED
constexpr DWORD kDwmFrameBounds = 9; // DWMWA_EXTENDED_FRAME_BOUNDS

using DwmGetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);

DwmGetWindowAttributeFn dwmGetWindowAttribute()
{
    static DwmGetWindowAttributeFn fn =
      reinterpret_cast<DwmGetWindowAttributeFn>(
        QLibrary::resolve(QStringLiteral("dwmapi"), "DwmGetWindowAttribute"));
    return fn;
}

struct Search
{
    POINT pt;
    HWND exclude;
    HWND found = nullptr;
};

BOOL CALLBACK visitWindow(HWND hwnd, LPARAM param)
{
    auto* s = reinterpret_cast<Search*>(param);
    if (hwnd == s->exclude || !IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return TRUE;
    }
    if (auto dwm = dwmGetWindowAttribute()) {
        DWORD cloaked = 0;
        if (SUCCEEDED(dwm(hwnd, kDwmCloaked, &cloaked, sizeof(cloaked))) &&
            cloaked) {
            return TRUE;
        }
    }
    const LONG ex = GetWindowLong(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TRANSPARENT) && (ex & WS_EX_LAYERED)) {
        return TRUE; // click-through overlay
    }
    RECT r;
    if (!GetWindowRect(hwnd, &r) || !PtInRect(&r, s->pt)) {
        return TRUE;
    }
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") ||
        !wcscmp(cls, L"Shell_TrayWnd")) {
        return TRUE; // desktop and taskbar
    }
    s->found = hwnd;
    return FALSE;
}
}

QRect nativeWindowRectUnderCursor(quintptr excludeWindow)
{
    Search s;
    if (!GetCursorPos(&s.pt)) {
        return QRect();
    }
    s.exclude = reinterpret_cast<HWND>(excludeWindow);
    EnumWindows(visitWindow, reinterpret_cast<LPARAM>(&s)); // top to bottom
    if (!s.found) {
        return QRect();
    }

    // Descend to the innermost child under the cursor
    HWND current = s.found;
    for (;;) {
        POINT p = s.pt;
        ScreenToClient(current, &p);
        HWND child = ChildWindowFromPointEx(current, p, CWP_SKIPINVISIBLE);
        if (!child || child == current) {
            break;
        }
        current = child;
    }

    RECT r;
    if (current == s.found) {
        // Top-level windows have an invisible resize border
        auto dwm = dwmGetWindowAttribute();
        if (!dwm || FAILED(dwm(current, kDwmFrameBounds, &r, sizeof(r)))) {
            GetWindowRect(current, &r);
        }
    } else {
        GetWindowRect(current, &r);
    }
    return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

#else

QRect nativeWindowRectUnderCursor(quintptr)
{
    return QRect();
}

#endif
