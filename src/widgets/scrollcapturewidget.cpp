// SPDX-License-Identifier: GPL-3.0-or-later

#include "scrollcapturewidget.h"

#include "utils/scrollinjector.h"
#include "utils/windowpicker.h"

#include <algorithm>

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QtMath>

namespace {
constexpr int kMinSelectionSize = 40;
constexpr int kFrameThickness = 3;
constexpr int kFirstGrabDelayMs = 300;
constexpr int kGrabIntervalMs = 250;
// Time to let the page render (and smooth scrolling finish) after a wheel step
constexpr int kSettleMs = 500;
constexpr int kSettleRetryMs = 300;
constexpr int kMaxAlignRetries = 4;
// Hard limit in physical pixels, keeps memory bounded (4K width: ~0.5 GB)
constexpr int kMaxHeight = 30000;
const QColor kAccent(0x2d, 0xc9, 0x6b);

/// Click-through border drawn *outside* the captured area so it is never part
/// of a frame.
class FrameWindow : public QWidget
{
public:
    FrameWindow(const QRect& region, QWidget* parent = nullptr)
      : QWidget(parent,
                Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                  Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus)
    {
        setAttribute(Qt::WA_ShowWithoutActivating);
        const QRect outer = region.adjusted(
          -kFrameThickness, -kFrameThickness, kFrameThickness, kFrameThickness);
        setGeometry(outer);
        // Mask instead of a translucent background so it also works without a
        // compositing window manager
        setMask(QRegion(QRect(QPoint(0, 0), outer.size())) -
                QRegion(QRect(QPoint(kFrameThickness, kFrameThickness),
                              region.size())));
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter(this).fillRect(rect(), kAccent);
    }
};
}

ScrollCaptureWidget::ScrollCaptureWidget(QScreen* screen, QWidget* parent)
  : QWidget(parent,
            Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
  , m_screen(screen)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);

    m_adjustBar = new QWidget(this);
    m_adjustBar->setAutoFillBackground(true);
    m_adjustBar->setCursor(Qt::ArrowCursor);
    QPalette pal = m_adjustBar->palette();
    pal.setColor(QPalette::Window, QColor(32, 32, 32));
    pal.setColor(QPalette::WindowText, Qt::white);
    m_adjustBar->setPalette(pal);
    auto* barLayout = new QHBoxLayout(m_adjustBar);
    const bool canAuto = autoScrollSupported();
    auto* startAuto =
      canAuto ? new QPushButton(tr("Start auto-scroll"), m_adjustBar) : nullptr;
    auto* startManual = new QPushButton(
      canAuto ? tr("Start manual") : tr("Start capture"), m_adjustBar);
    auto* barCancel = new QPushButton(tr("Cancel"), m_adjustBar);
    (startAuto ? startAuto : startManual)->setDefault(true);
    if (startAuto) {
        barLayout->addWidget(startAuto);
        connect(startAuto, &QPushButton::clicked, this, [this]() {
            startScrolling(true);
        });
    }
    barLayout->addWidget(startManual);
    barLayout->addWidget(barCancel);
    connect(startManual, &QPushButton::clicked, this, [this]() {
        startScrolling(false);
    });
    connect(
      barCancel, &QPushButton::clicked, this, &ScrollCaptureWidget::cancel);
    m_adjustBar->adjustSize();
    m_adjustBar->hide();

    m_timer.setInterval(kGrabIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &ScrollCaptureWidget::grabFrame);
}

ScrollCaptureWidget::~ScrollCaptureWidget()
{
    delete m_frame;
    delete m_panel;
}

bool ScrollCaptureWidget::start()
{
    m_frozen = m_screen->grabWindow(0);
    if (m_frozen.isNull()) {
        return false;
    }
    m_dpr = qreal(m_frozen.width()) / m_screen->geometry().width();
    m_frozen.setDevicePixelRatio(m_dpr);

    setGeometry(m_screen->geometry());
    show();
    raise();
    activateWindow();
    setFocus();
    return true;
}

void ScrollCaptureWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.drawPixmap(rect(), m_frozen, m_frozen.rect());

    const QRect lit = m_selection.isNull() ? m_hover : m_selection;
    const QColor shade(0, 0, 0, 130);
    if (lit.isNull()) {
        painter.fillRect(rect(), shade);
    } else {
        for (const QRect& r : QRegion(rect()) - QRegion(lit)) {
            painter.fillRect(r, shade);
        }
        if (m_selection.isNull()) {
            painter.fillRect(lit, QColor(0x2d, 0xc9, 0x6b, 50));
        }
        painter.setPen(QPen(kAccent, kFrameThickness));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(lit.adjusted(1, 1, -2, -2));
    }

    if (!lit.isNull()) {
        // Size label, in physical pixels
        const QString size = QStringLiteral("%1 \u00d7 %2")
                               .arg(qRound(lit.width() * m_dpr))
                               .arg(qRound(lit.height() * m_dpr));
        const QFontMetrics fm(painter.font());
        QRect label(0, 0, fm.horizontalAdvance(size) + 12, fm.height() + 6);
        label.moveTopLeft(lit.topLeft() + QPoint(0, -label.height() - 4));
        if (label.top() < 0) {
            label.moveTop(lit.top() + 6);
            label.moveLeft(lit.left() + 6);
        }
        painter.fillRect(label, QColor(32, 32, 32, 220));
        painter.setPen(Qt::white);
        painter.drawText(label, Qt::AlignCenter, size);
    }

    if (m_phase == Phase::Adjusting) {
        const QRect s = m_selection;
        const QPoint points[] = {
            s.topLeft(),     QPoint(s.center().x(), s.top()),
            s.topRight(),    QPoint(s.right(), s.center().y()),
            s.bottomRight(), QPoint(s.center().x(), s.bottom()),
            s.bottomLeft(),  QPoint(s.left(), s.center().y()),
        };
        painter.setPen(QPen(kAccent, 2));
        painter.setBrush(Qt::white);
        for (const QPoint& p : points) {
            painter.drawRect(QRect(p - QPoint(5, 5), QSize(10, 10)));
        }
    }

    const QString hint =
      m_phase == Phase::Choosing
        ? tr("Click a window or area, drag to draw your own, Enter for the "
             "whole screen. Esc to cancel.")
        : tr("Move or resize the area, then press Enter or Start capture. "
             "Esc to cancel.");
    const int hintWidth = painter.fontMetrics().horizontalAdvance(hint) + 24;
    QRect pill(0, 0, hintWidth, 28);
    pill.moveCenter(QPoint(width() / 2, 30));
    painter.fillRect(pill, QColor(32, 32, 32, 220));
    painter.setPen(Qt::white);
    painter.drawText(pill, Qt::AlignCenter, hint);
}

ScrollCaptureWidget::Handle ScrollCaptureWidget::handleAt(
  const QPoint& pos) const
{
    constexpr int m = 7;
    const QRect s = m_selection;
    if (pos.x() < s.left() - m || pos.x() > s.right() + m ||
        pos.y() < s.top() - m || pos.y() > s.bottom() + m) {
        return Handle::None;
    }
    const bool l = qAbs(pos.x() - s.left()) <= m;
    const bool r = qAbs(pos.x() - s.right()) <= m;
    const bool t = qAbs(pos.y() - s.top()) <= m;
    const bool b = qAbs(pos.y() - s.bottom()) <= m;
    if (t && l)
        return Handle::TopLeft;
    if (t && r)
        return Handle::TopRight;
    if (b && l)
        return Handle::BottomLeft;
    if (b && r)
        return Handle::BottomRight;
    if (t)
        return Handle::Top;
    if (b)
        return Handle::Bottom;
    if (l)
        return Handle::Left;
    if (r)
        return Handle::Right;
    return s.contains(pos) ? Handle::Move : Handle::None;
}

void ScrollCaptureWidget::updateCursorFor(const QPoint& pos)
{
    switch (handleAt(pos)) {
        case Handle::TopLeft:
        case Handle::BottomRight:
            setCursor(Qt::SizeFDiagCursor);
            break;
        case Handle::TopRight:
        case Handle::BottomLeft:
            setCursor(Qt::SizeBDiagCursor);
            break;
        case Handle::Top:
        case Handle::Bottom:
            setCursor(Qt::SizeVerCursor);
            break;
        case Handle::Left:
        case Handle::Right:
            setCursor(Qt::SizeHorCursor);
            break;
        case Handle::Move:
            setCursor(Qt::SizeAllCursor);
            break;
        case Handle::None:
            setCursor(Qt::CrossCursor);
            break;
    }
}

void ScrollCaptureWidget::updateHover()
{
    QRect hover;
    const QRect phys = nativeWindowRectUnderCursor(winId());
    if (!phys.isNull()) {
        const QPoint origin = m_screen->geometry().topLeft();
        hover = QRectF((phys.x() - origin.x()) / m_dpr,
                       (phys.y() - origin.y()) / m_dpr,
                       phys.width() / m_dpr,
                       phys.height() / m_dpr)
                  .toRect()
                  .intersected(rect());
        if (hover.width() < kMinSelectionSize ||
            hover.height() < kMinSelectionSize) {
            hover = QRect();
        }
    }
    if (hover != m_hover) {
        m_hover = hover;
        update();
    }
}

void ScrollCaptureWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || m_phase == Phase::Scrolling) {
        return;
    }
    if (m_phase == Phase::Adjusting) {
        const Handle handle = handleAt(event->pos());
        if (handle != Handle::None) {
            m_activeHandle = handle;
            m_pressed = true;
            m_pressPos = event->pos();
            m_selectionAtPress = m_selection;
            return;
        }
        // Clicking outside starts over
        m_adjustBar->hide();
        m_selection = QRect();
        m_phase = Phase::Choosing;
    }
    m_pressed = true;
    m_drawing = false;
    m_pressPos = event->pos();
}

void ScrollCaptureWidget::mouseMoveEvent(QMouseEvent* event)
{
    const QPoint pos = event->pos();
    if (m_pressed && m_activeHandle != Handle::None) {
        const QPoint d = pos - m_pressPos;
        const QRect s = m_selectionAtPress;
        int l = s.left(), t = s.top(), r = s.right() + 1, b = s.bottom() + 1;
        const Handle h = m_activeHandle;
        if (h == Handle::Move) {
            const int dx = qBound(-l, d.x(), width() - r);
            const int dy = qBound(-t, d.y(), height() - b);
            l += dx;
            r += dx;
            t += dy;
            b += dy;
        } else {
            if (h == Handle::TopLeft || h == Handle::Left ||
                h == Handle::BottomLeft) {
                l = qBound(0, l + d.x(), r - kMinSelectionSize);
            }
            if (h == Handle::TopRight || h == Handle::Right ||
                h == Handle::BottomRight) {
                r = qBound(l + kMinSelectionSize, r + d.x(), width());
            }
            if (h == Handle::TopLeft || h == Handle::Top ||
                h == Handle::TopRight) {
                t = qBound(0, t + d.y(), b - kMinSelectionSize);
            }
            if (h == Handle::BottomLeft || h == Handle::Bottom ||
                h == Handle::BottomRight) {
                b = qBound(t + kMinSelectionSize, b + d.y(), height());
            }
        }
        m_selection = QRect(l, t, r - l, b - t);
        positionAdjustBar();
        update();
        return;
    }
    if (m_pressed) {
        if (!m_drawing && (pos - m_pressPos).manhattanLength() > 4) {
            m_drawing = true;
            m_hover = QRect();
        }
        if (m_drawing) {
            m_selection =
              QRect(m_pressPos, pos).normalized().intersected(rect());
            update();
        }
        return;
    }
    if (m_phase == Phase::Adjusting) {
        updateCursorFor(pos);
    } else if (m_phase == Phase::Choosing) {
        updateHover();
    }
}

void ScrollCaptureWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (!m_pressed || event->button() != Qt::LeftButton) {
        return;
    }
    m_pressed = false;
    if (m_activeHandle != Handle::None) {
        m_activeHandle = Handle::None;
        return;
    }
    if (m_drawing) {
        m_drawing = false;
        if (m_selection.width() >= kMinSelectionSize &&
            m_selection.height() >= kMinSelectionSize) {
            enterAdjusting(m_selection);
        } else {
            m_selection = QRect();
            update();
        }
        return;
    }
    // A plain click picks the highlighted window, or the whole screen
    enterAdjusting(m_hover.isNull() ? rect() : m_hover);
}

void ScrollCaptureWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        cancel();
        return;
    }
    if (event->key() != Qt::Key_Return && event->key() != Qt::Key_Enter) {
        return;
    }
    if (m_phase == Phase::Choosing) {
        enterAdjusting(rect());
    } else if (m_phase == Phase::Adjusting) {
        startScrolling(autoScrollSupported());
    }
}

void ScrollCaptureWidget::enterAdjusting(const QRect& selection)
{
    m_phase = Phase::Adjusting;
    m_selection = selection;
    m_hover = QRect();
    positionAdjustBar();
    m_adjustBar->show();
    m_adjustBar->raise();
    updateCursorFor(mapFromGlobal(QCursor::pos()));
    update();
}

void ScrollCaptureWidget::positionAdjustBar()
{
    constexpr int gap = 10;
    const QSize size = m_adjustBar->size();
    const QRect s = m_selection;
    int y = s.bottom() + gap;
    if (y + size.height() > height() - gap) {
        y = s.top() - gap - size.height();
        if (y < gap) {
            y = s.bottom() - gap - size.height(); // inside, at the bottom
        }
    }
    const int x = qBound(gap,
                         s.center().x() - size.width() / 2,
                         qMax(gap, width() - size.width() - gap));
    m_adjustBar->move(x, y);
}

void ScrollCaptureWidget::startScrolling(bool autoScroll)
{
    m_adjustBar->hide();
    m_phase = Phase::Scrolling;
    m_auto = autoScroll && autoScrollSupported();
    if (m_auto) {
        m_savedCursor = nativeCursorPos();
        m_cursorSaved = true;
    }
    beginScrolling(m_selection);
    if (m_auto) {
        m_status->setText(tr("Auto-scrolling..."));
    }
}

void ScrollCaptureWidget::beginScrolling(const QRect& selection)
{
    const QRect screenGeom = m_screen->geometry();

    // Control panel, must stay outside of the captured area
    m_panel = new QWidget(
      nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    m_panel->setAttribute(Qt::WA_ShowWithoutActivating);
    m_panel->setAutoFillBackground(true);
    QPalette pal = m_panel->palette();
    pal.setColor(QPalette::Window, QColor(32, 32, 32));
    pal.setColor(QPalette::WindowText, Qt::white);
    m_panel->setPalette(pal);

    auto* layout = new QHBoxLayout(m_panel);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->setSpacing(6);
    m_status = new QLabel(tr("Scroll the content down slowly"), m_panel);
    m_status->setMinimumWidth(200);
    auto* finishButton = new QPushButton(tr("Finish"), m_panel);
    auto* cancelButton = new QPushButton(tr("Cancel"), m_panel);
    layout->addWidget(m_status);
    layout->addWidget(finishButton);
    layout->addWidget(cancelButton);
    connect(
      finishButton, &QPushButton::clicked, this, &ScrollCaptureWidget::finish);
    connect(
      cancelButton, &QPushButton::clicked, this, &ScrollCaptureWidget::cancel);
    m_panel->adjustSize();

    // Place the panel centered below the area, else centered above it. When
    // neither fits, take the room from the bottom of the area.
    const int gap = kFrameThickness + 4;
    const QSize panelSize = m_panel->size();
    m_region = selection;
    QRect global = m_region.translated(screenGeom.topLeft());
    int panelY = global.bottom() + 1 + gap;
    if (panelY + panelSize.height() > screenGeom.bottom() + 1) {
        panelY = global.top() - gap - panelSize.height();
        if (panelY < screenGeom.top()) {
            m_region.setBottom(m_region.bottom() - panelSize.height() -
                               gap * 2);
            global = m_region.translated(screenGeom.topLeft());
            panelY = global.bottom() + 1 + gap;
        }
    }
    const int panelX = qBound(screenGeom.left(),
                              global.center().x() - panelSize.width() / 2,
                              screenGeom.right() + 1 - panelSize.width());
    m_panel->move(panelX, panelY);

    m_frame = new FrameWindow(global);

    // Drop the selection overlay so it does not end up in the frames
    hide();
    m_frame->show();
    m_panel->show();

    m_timer.start(kFirstGrabDelayMs);
}

void ScrollCaptureWidget::grabFrame()
{
    m_timer.setInterval(kGrabIntervalMs);

    const QPixmap shot = m_screen->grabWindow(0);
    const QRect crop(qRound(m_region.x() * m_dpr),
                     qRound(m_region.y() * m_dpr),
                     qRound(m_region.width() * m_dpr),
                     qRound(m_region.height() * m_dpr));
    const QImage frame = shot.toImage().copy(crop.intersected(shot.rect()));

    const ScrollStitcher::Result result = m_stitcher.add(frame);
    if (m_auto) {
        autoStep(result);
        return;
    }

    switch (result) {
        case ScrollStitcher::Result::Rejected:
            m_status->setText(tr("Cannot align, scroll slower or less"));
            return;
        case ScrollStitcher::Result::Unchanged:
            return;
        default:
            break;
    }
    m_status->setText(tr("Captured height: %1 px").arg(m_stitcher.height()));

    if (m_stitcher.height() >= kMaxHeight) {
        finish();
    }
}

void ScrollCaptureWidget::autoStep(ScrollStitcher::Result result)
{
    using R = ScrollStitcher::Result;
    switch (result) {
        case R::Started:
            break;
        case R::Appended: {
            m_rejectStreak = 0;
            m_unchangedStreak = 0;
            // Learn how far one wheel click scrolls and aim for half a frame
            // per step, so consecutive frames always overlap
            // After a single click the shift is exactly one wheel step
            if (m_pitch == 0 && m_sentNotches == 1) {
                m_pitch = m_stitcher.lastScroll();
                m_stitcher.setScrollPitch(m_pitch, 40);
            }
            const double pxPerNotch =
              m_pitch > 0
                ? double(m_pitch)
                : double(m_stitcher.lastScroll()) / std::max(1, m_sentNotches);
            const double target = 0.5 * m_region.height() * m_dpr;
            m_notches =
              qBound(1, qRound(target / std::max(1.0, pxPerNotch)), 30);
            m_sentNotches = 0;
            break;
        }
        case R::Unchanged:
            m_rejectStreak = 0;
            if (++m_unchangedStreak >= 2) {
                finish(); // The content stopped moving: end of the page
                return;
            }
            break;
        case R::Rejected:
            if (++m_rejectStreak <= kMaxAlignRetries) {
                m_timer.setInterval(kSettleRetryMs); // Probably mid-animation
                return;
            }
            m_auto = false;
            m_status->setText(
              tr("Auto-scroll stopped: cannot align. Scroll by hand."));
            return;
    }

    m_status->setText(
      tr("Auto-scrolling... %1 px captured").arg(m_stitcher.height()));
    if (m_stitcher.height() >= kMaxHeight) {
        finish();
        return;
    }
    sendScrollStep();
}

void ScrollCaptureWidget::sendScrollStep()
{
    // The wheel goes to the window under the cursor: park it inside the area,
    // at the right edge where it rarely hovers links (whose address pops up)
    const QPoint spot(m_region.right() - 3, m_region.center().y());
    moveNativeCursor(
      m_screen->geometry().topLeft() +
      QPoint(qRound(spot.x() * m_dpr), qRound(spot.y() * m_dpr)));
    scrollWheelDown(m_notches);
    m_sentNotches += m_notches;
    m_timer.setInterval(kSettleMs);
}

void ScrollCaptureWidget::finish()
{
    if (m_done) {
        return;
    }
    m_timer.stop();
    if (m_cursorSaved) {
        moveNativeCursor(m_savedCursor);
    }
    const QImage image = m_stitcher.result();
    if (image.isNull()) {
        cancel();
        return;
    }
    m_done = true;

    QPixmap pixmap = QPixmap::fromImage(image);
    pixmap.setDevicePixelRatio(m_dpr);
    const QRect geometry(
      m_region.topLeft() + m_screen->geometry().topLeft(),
      QSize(qRound(image.width() / m_dpr), qRound(image.height() / m_dpr)));
    emit captured(pixmap, geometry);
    close();
}

void ScrollCaptureWidget::cancel()
{
    if (m_done) {
        return;
    }
    m_done = true;
    m_timer.stop();
    if (m_cursorSaved) {
        moveNativeCursor(m_savedCursor);
    }
    emit cancelled();
    close();
}
