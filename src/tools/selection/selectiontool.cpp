// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "selectiontool.h"
#include "utils/dprscaling.h"

#include <QPainter>

SelectionTool::SelectionTool(QObject* parent)
  : AbstractTwoPointTool(parent)
{
    m_supportsDiagonalAdj = true;
    m_resizeMode = ResizeMode::Box;
}

bool SelectionTool::closeOnButtonPressed() const
{
    return false;
}

QIcon SelectionTool::icon(const QColor& background, bool inEditor) const
{
    Q_UNUSED(inEditor)
    return QIcon(iconPath(background) + "square-outline.svg");
}
QString SelectionTool::name() const
{
    return tr("Rectangular Selection");
}

CaptureTool::Type SelectionTool::type() const
{
    return CaptureTool::TYPE_SELECTION;
}

QString SelectionTool::description() const
{
    return tr("Set Selection as the paint tool");
}

CaptureTool* SelectionTool::copy(QObject* parent)
{
    auto* tool = new SelectionTool(parent);
    copyParams(this, tool);
    return tool;
}

void SelectionTool::process(QPainter& painter, const QPixmap& pixmap)
{
    if (!painter.isActive()) {
        return;
    }

    painter.save();
    QRect rect(points().first, points().second);
    QPen pen(color(), size(), Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin);
    const qreal dpr = painter.device()->devicePixelRatioF();
    if (dpr != qRound(dpr)) {
        // Snap the outline to the capture grid without rounding its width.
        // Keep clipped edges at their original subpixel positions.
        const QRect pixels = DprScaling::toDevicePixels(rect, dpr);
        if (pixmap.rect().contains(pixels.normalized())) {
            rect = pixels;
            painter.scale(1 / dpr, 1 / dpr);
            pen.setWidthF(size() * dpr);
        }
        painter.setRenderHint(QPainter::Antialiasing);
    }
    painter.setPen(pen);
    painter.drawRect(rect);
    painter.restore();
}

void SelectionTool::pressed(CaptureContext& context)
{
    Q_UNUSED(context)
}
