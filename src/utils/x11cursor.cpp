// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Flameshot Contributors

#include "utils/x11cursor.h"

#if defined(FLAMESHOT_HAVE_XFIXES)
#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#endif

bool captureX11Cursor(QImage& image, QPoint& hotspot)
{
#if defined(FLAMESHOT_HAVE_XFIXES)
    Display* display = XOpenDisplay(nullptr);
    if (!display) {
        return false;
    }

    bool ok = false;
    int eventBase = 0;
    int errorBase = 0;
    if (XFixesQueryExtension(display, &eventBase, &errorBase)) {
        XFixesCursorImage* cursor = XFixesGetCursorImage(display);
        if (cursor) {
            const int width = cursor->width;
            const int height = cursor->height;
            if (width > 0 && height > 0 && cursor->pixels) {
                // XFixes returns premultiplied ARGB pixels packed in the low
                // 32 bits of each unsigned long.
                image =
                  QImage(width, height, QImage::Format_ARGB32_Premultiplied);
                for (int y = 0; y < height; ++y) {
                    const unsigned long* src =
                      cursor->pixels + static_cast<size_t>(y) * cursor->width;
                    QRgb* dst = reinterpret_cast<QRgb*>(image.scanLine(y));
                    for (int x = 0; x < width; ++x) {
                        const quint32 pixel = static_cast<quint32>(src[x]);
                        dst[x] = qRgba((pixel >> 16) & 0xff,
                                       (pixel >> 8) & 0xff,
                                       pixel & 0xff,
                                       (pixel >> 24) & 0xff);
                    }
                }
                hotspot = QPoint(cursor->xhot, cursor->yhot);
                ok = true;
            }
            XFree(cursor);
        }
    }
    XCloseDisplay(display);
    return ok;
#else
    Q_UNUSED(image)
    Q_UNUSED(hotspot)
    return false;
#endif
}
