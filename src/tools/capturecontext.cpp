// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "capturecontext.h"

#if defined(Q_OS_MACOS)
#include "utils/screenshotsaver.h"
#endif

// TODO rename
QPixmap CaptureContext::selectedScreenshotArea() const
{
#if defined(Q_OS_MACOS)
    return cropScreenshot(screenshot, selection, &origScreenshot);
#else
    if (selection.isNull()) {
        return screenshot;
    } else {
        return screenshot.copy(selection);
    }
#endif
}
