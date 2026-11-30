// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QPoint>

/// Whether this platform can scroll other applications' windows (Windows only)
bool autoScrollSupported();

/// Mouse cursor position in native desktop pixels
QPoint nativeCursorPos();
void moveNativeCursor(const QPoint& pos);

/// Turns the mouse wheel down by `notches` clicks over the window that is
/// under the cursor
void scrollWheelDown(int notches);
