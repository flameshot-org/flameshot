// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QImage>

/// Add a border outside the captured pixels, independent of display scaling.
QImage addCaptureBorder(const QImage& image, int width, const QColor& color);
