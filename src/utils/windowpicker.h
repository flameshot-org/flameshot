// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QRect>
#include <QtTypes>

/**
 * @brief Finds the window or child control (for example the page area of a
 * browser) under the mouse cursor.
 *
 * @param excludeWindow Native handle (QWidget::winId()) that is never
 * returned, normally the selection overlay itself.
 * @return Rectangle in native desktop pixels, or a null rectangle when
 * nothing was found or the platform is not supported (Windows only).
 */
QRect nativeWindowRectUnderCursor(quintptr excludeWindow);
