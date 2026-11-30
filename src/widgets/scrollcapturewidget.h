// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "utils/scrollstitcher.h"

#include <QPixmap>
#include <QPoint>
#include <QRect>
#include <QTimer>
#include <QWidget>

class QLabel;
class QScreen;

/**
 * @brief Guided scrolling capture.
 *
 * 1. Choosing: a frozen copy of the screen is shown. The window or control
 *    under the cursor is highlighted (Windows); a click picks it, a drag draws
 *    a free area, Enter takes the whole screen.
 * 2. Adjusting: the chosen area can be moved and resized with handles, then
 *    confirmed with "Start" (Enter).
 * 3. Scrolling: the area is grabbed periodically while the user scrolls the
 *    content under it by hand. A click-through frame marks the area and a small
 *    panel (outside of the area) offers "Finish" and "Cancel". The grabbed
 *    frames are stitched into a single tall image.
 *
 * Emits exactly one of captured() or cancelled(), then deletes itself.
 */
class ScrollCaptureWidget : public QWidget
{
    Q_OBJECT
public:
    explicit ScrollCaptureWidget(QScreen* screen, QWidget* parent = nullptr);
    ~ScrollCaptureWidget() override;

    /// Grabs the screen and shows the selection overlay. False on failure.
    bool start();

signals:
    /// @param geometry Position (global) and logical size of the result
    void captured(const QPixmap& pixmap, const QRect& geometry);
    void cancelled();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    enum class Phase
    {
        Choosing,
        Adjusting,
        Scrolling,
    };
    enum class Handle
    {
        None,
        Move,
        TopLeft,
        Top,
        TopRight,
        Right,
        BottomRight,
        Bottom,
        BottomLeft,
        Left,
    };

    Handle handleAt(const QPoint& pos) const;
    void enterAdjusting(const QRect& selection);
    void updateCursorFor(const QPoint& pos);
    void updateHover();
    void positionAdjustBar();
    void startScrolling(bool autoScroll);
    void autoStep(ScrollStitcher::Result result);
    void sendScrollStep();
    void beginScrolling(const QRect& selection);
    void grabFrame();
    void finish();
    void cancel();

    QScreen* m_screen;
    QPixmap m_frozen;
    qreal m_dpr = 1.0;
    Phase m_phase = Phase::Choosing;

    // Choosing / adjusting phases
    QRect m_hover;     // Window under the cursor (widget coordinates)
    QRect m_selection; // Area being drawn or adjusted
    bool m_pressed = false;
    bool m_drawing = false; // A drag creating a new area is in progress
    QPoint m_pressPos;
    Handle m_activeHandle = Handle::None;
    QRect m_selectionAtPress;
    QWidget* m_adjustBar = nullptr;

    // Scrolling phase
    QRect m_region; // Logical, relative to the screen
    QTimer m_timer;
    ScrollStitcher m_stitcher;
    QWidget* m_frame = nullptr;
    QWidget* m_panel = nullptr;
    QLabel* m_status = nullptr;
    bool m_done = false;

    // Automatic scrolling (Windows)
    bool m_auto = false;
    int m_notches = 1;     // Wheel clicks per step
    int m_sentNotches = 0; // Clicks sent since the last accepted frame
    int m_unchangedStreak = 0;
    int m_rejectStreak = 0;
    int m_pitch = 0; // Pixels one wheel click scrolls, once learned
    bool m_cursorSaved = false;
    QPoint m_savedCursor;
};
