// SPDX-License-Identifier: GPL-3.0-or-later

#include "printtool.h"
#include "utils/filenamehandler.h"

#include <QImage>
#include <QMessageBox>
#include <QPainter>
#include <QPrintDialog>
#include <QPrinter>

PrintTool::PrintTool(QObject* parent)
  : AbstractActionTool(parent)
{}

bool PrintTool::closeOnButtonPressed() const
{
    return false;
}

QIcon PrintTool::icon(const QColor& background, bool inEditor) const
{
    Q_UNUSED(inEditor)
    return QIcon(iconPath(background) + "content-print.svg");
}

QString PrintTool::name() const
{
    return tr("Print");
}

CaptureTool::Type PrintTool::type() const
{
    return CaptureTool::TYPE_PRINT;
}

QString PrintTool::description() const
{
    return tr("Print selection");
}

CaptureTool* PrintTool::copy(QObject* parent)
{
    return new PrintTool(parent);
}

void PrintTool::pressed(CaptureContext& context)
{
    Q_UNUSED(context)
    emit requestAction(REQ_CLEAR_SELECTION);
    emit requestAction(REQ_PRINT);
}

bool PrintTool::print(const QPixmap& capture, QWidget* parent)
{
    if (capture.isNull()) {
        return false;
    }

    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dialog(&printer, parent);
    dialog.setOption(QAbstractPrintDialog::PrintPageRange, false);
    dialog.setOption(QAbstractPrintDialog::PrintSelection, false);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }

    auto showError = [parent]() {
        QMessageBox::warning(
          parent, tr("Print Error"), tr("Unable to print the screenshot."));
    };

    printer.setDocName(FileNameHandler().parsedPattern());
    printer.setFullPage(false);
    QPainter painter;
    if (!printer.isValid() || !painter.begin(&printer)) {
        showError();
        return false;
    }

    // Use the physical image pixels, including on high-DPI screens.
    const QImage image = capture.toImage();
    const QRect printable = painter.viewport();
    const QSize size =
      image.size().scaled(printable.size(), Qt::KeepAspectRatio);
    QRect target(QPoint(0, 0), size);
    target.moveCenter(printable.center());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(target, image, image.rect());

    if (!painter.end() || printer.printerState() == QPrinter::Error ||
        printer.printerState() == QPrinter::Aborted) {
        showError();
        return false;
    }

    return true;
}
