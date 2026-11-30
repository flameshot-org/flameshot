// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QImage>
#include <QVector>

/**
 * @brief Stitches successive frames of a vertically scrolling area.
 *
 * Every frame must have the same size. When the content scrolls down by `d`
 * pixels, row `y` of the new frame equals row `y + d` of the previous one. The
 * offset is found by comparing row hashes; only the `d` new bottom rows of the
 * frame are appended to the result.
 */
class ScrollStitcher
{
public:
    enum class Result
    {
        Started,   // First frame accepted
        Appended,  // New content was found and appended
        Unchanged, // Frame identical to the last accepted one
        Rejected,  // No downward overlap found (scrolled up, animation in
                   // progress, scrolled further than a frame, size changed)
    };

    Result add(const QImage& frame);

    bool isEmpty() const { return m_strips.isEmpty(); }
    int height() const { return m_height; }
    int width() const { return m_prev.width(); }
    /// Pixels the content moved in the last accepted frame (0 before any)
    int lastScroll() const { return m_lastScroll; }

    /// Tells that shifts are multiples of `pitch` pixels (up to `maxMultiple`
    /// times), as with mouse wheel clicks. 0 disables the hint.
    void setScrollPitch(int pitch, int maxMultiple)
    {
        m_pitch = pitch;
        m_maxMultiple = maxMultiple;
    }

    /// Assembles all accepted content. Null image when nothing was added.
    QImage result() const;

private:
    struct Rows
    {
        // kBands entries per image row
        QVector<quint64> hashes;
        QVector<bool> informative; // false for single-colored bands
    };

    static Rows computeRows(const QImage& img);
    /// Whether the content is (almost) the same as in the last accepted frame.
    bool isUnchanged(const Rows& cur) const;
    /// Rows at the top and bottom that do not move between frames
    struct Sticky
    {
        int top = 0;
        int bottom = 0;
    };

    static int informativeBands(const Rows& rows, int y);
    bool isStaticRow(const Rows& cur, int y) const;
    Sticky detectSticky(const Rows& cur) const;
    /// Returns the downward scroll in pixels of the rows [top, bottom), or 0
    /// when there is no match. With `candidates` only those shifts are tried.
    int findScroll(const Rows& cur,
                   int top,
                   int bottom,
                   const QVector<int>* candidates) const;

    QImage m_prev;
    Rows m_prevRows;
    QVector<QImage> m_strips;
    QImage m_footer; // Sticky footer of the last frame, added at the end
    int m_height = 0;
    int m_lastScroll = 0;
    int m_coveredEnd = 0; // Row of the last frame where the result ends
    int m_lastFooter = 0; // Sticky footer height found in the last frame
    int m_pitch = 0;
    int m_maxMultiple = 0;
};
