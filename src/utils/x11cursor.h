// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Flameshot Contributors

#pragma once

#include <QImage>
#include <QPoint>

// Fetch the current X11 cursor image and its hotspot using XFixes.
// Returns false when XFixes is unavailable or the query fails.
bool captureX11Cursor(QImage& image, QPoint& hotspot);
