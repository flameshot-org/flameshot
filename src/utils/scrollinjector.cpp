// SPDX-License-Identifier: GPL-3.0-or-later

#include "scrollinjector.h"

#ifdef Q_OS_WIN
#include <windows.h>

bool autoScrollSupported()
{
    return true;
}

QPoint nativeCursorPos()
{
    POINT p = {};
    GetCursorPos(&p);
    return QPoint(p.x, p.y);
}

void moveNativeCursor(const QPoint& pos)
{
    SetCursorPos(pos.x(), pos.y());
}

void scrollWheelDown(int notches)
{
    for (int i = 0; i < notches; ++i) {
        INPUT input = {};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = MOUSEEVENTF_WHEEL;
        input.mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA);
        SendInput(1, &input, sizeof(INPUT));
    }
}

#else

bool autoScrollSupported()
{
    return false;
}

QPoint nativeCursorPos()
{
    return QPoint();
}

void moveNativeCursor(const QPoint&) {}

void scrollWheelDown(int) {}

#endif
