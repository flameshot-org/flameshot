// SPDX-License-Identifier: GPL-3.0-or-later

#include "captureborder.h"

#include <QPainter>

QImage addCaptureBorder(const QImage& image, int width, const QColor& color)
{
    if (width <= 0 || image.isNull()) {
        return image;
    }

    // Copy the original pixels verbatim, including any transparency. Paint
    // only the extra space, in image pixels rather than logical coordinates.
    QImage result =
      image.copy(image.rect().adjusted(-width, -width, width, width));
    if (result.isNull()) {
        return image;
    }
    if (color.alpha() < 255 && !result.hasAlphaChannel()) {
        result.convertTo(QImage::Format_ARGB32_Premultiplied);
    }
    result.setDevicePixelRatio(1);
    {
        QPainter painter(&result);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.setClipRegion(QRegion(result.rect()) -
                              image.rect().translated(width, width));
        painter.fillRect(result.rect(), color);
    }
    result.setDevicePixelRatio(image.devicePixelRatio());
    return result;
}
