// SPDX-License-Identifier: GPL-3.0-or-later

#include "scrollstitcher.h"

#include <QPainter>
#include <algorithm>

namespace {
// Each row is compared in vertical bands, so that parts of the page that do
// not scroll with the content (sticky sidebars, animated ads, video) only
// lower the score instead of invalidating the whole row.
constexpr int kBands = 16;
// Bottom rows never appended right away (sticky footers show up late)
constexpr int kHeldBackRows = 150;
// Looser limits when only the shifts a wheel click can produce are tried
constexpr int kMinMatchedBandsHinted = 8;
constexpr double kMinMatchRatioHinted = 0.02;
// Minimum amount of non-uniform bands that must match
constexpr int kMinMatchedBands = 20;
// Fraction of non-uniform overlapping bands that must match (low: sticky ads
// can fill most of the overlap)
constexpr double kMinMatchRatio = 0.08;
// The best shift must match this many times better than any distant other
constexpr double kDistinctFactor = 1.5;
constexpr int kDistinctWindow = 4;
// Rows a band must match at a shift to count as part of that motion
constexpr int kBandPresence = 12;
// Fraction of bands that must be equal to consider a frame unchanged
constexpr double kUnchangedRatio = 0.8;
// Fraction of bands that must be equal for a row to count as not scrolling
constexpr double kStaticRowRatio = 0.75;
}

ScrollStitcher::Rows ScrollStitcher::computeRows(const QImage& img)
{
    Rows rows;
    const int h = img.height();
    const int w = img.width();
    rows.hashes.resize(h * kBands);
    rows.informative.resize(h * kBands);

    for (int y = 0; y < h; ++y) {
        const auto* px = reinterpret_cast<const quint32*>(img.constScanLine(y));
        for (int b = 0; b < kBands; ++b) {
            const int x0 = w * b / kBands;
            const int x1 = w * (b + 1) / kBands;
            quint64 hash = 1469598103934665603ULL; // FNV-1a
            bool uniform = true;
            for (int x = x0; x < x1; ++x) {
                hash = (hash ^ px[x]) * 1099511628211ULL;
                uniform = uniform && px[x] == px[x0];
            }
            const int i = y * kBands + b;
            rows.hashes[i] = hash;
            // Needs variation in both directions: a row identical to the one
            // above (vertical bars, scrollbars, flat gradients) would match
            // at almost any shift and drown the real one
            rows.informative[i] =
              !uniform && (y == 0 || hash != rows.hashes[i - kBands]);
        }
    }
    return rows;
}

int ScrollStitcher::informativeBands(const Rows& rows, int y)
{
    int count = 0;
    for (int b = 0; b < kBands; ++b) {
        count += rows.informative[y * kBands + b] ? 1 : 0;
    }
    return count;
}

bool ScrollStitcher::isStaticRow(const Rows& cur, int y) const
{
    int total = 0;
    int equal = 0;
    for (int b = 0; b < kBands; ++b) {
        const int i = y * kBands + b;
        const bool same = cur.hashes[i] == m_prevRows.hashes[i];
        if (cur.informative[i]) {
            ++total;
            equal += same ? 1 : 0;
        } else if (!same) {
            return false;
        }
    }
    return total == 0 || double(equal) / total >= kStaticRowRatio;
}

ScrollStitcher::Sticky ScrollStitcher::detectSticky(const Rows& cur) const
{
    const int n = cur.hashes.size() / kBands;
    const int limit = n / 3;
    Sticky sticky;

    // Header: static rows from the top, trimmed to the last row with content
    int y = 0;
    while (y < limit && isStaticRow(cur, y)) {
        ++y;
    }
    for (int i = y - 1; i >= 0; --i) {
        if (informativeBands(cur, i) > 0) {
            sticky.top = i + 1;
            break;
        }
    }

    // Footer: static rows from the bottom, trimmed to the first row with
    // content
    y = n - 1;
    while (y >= n - limit && isStaticRow(cur, y)) {
        --y;
    }
    for (int i = y + 1; i < n; ++i) {
        if (informativeBands(cur, i) > 0) {
            sticky.bottom = n - i;
            break;
        }
    }
    return sticky;
}

int ScrollStitcher::findScroll(const Rows& cur,
                               int top,
                               int bottom,
                               const QVector<int>* candidates) const
{
    const int n = cur.hashes.size() / kBands;
    const int rowsInRegion = bottom - top;
    const int minOverlap = std::max(6, rowsInRegion / 10);

    // prefix[k] = number of informative bands in rows [0, k)
    QVector<int> prefix(n + 1, 0);
    for (int y = 0; y < n; ++y) {
        prefix[y + 1] = prefix[y] + informativeBands(cur, y);
    }

    // The true shift stands out with many matching bands. Bands that do not
    // scroll with the content (sticky or animated ads) match at no shift and
    // therefore do not disturb the count, unlike with a ratio.
    QVector<int> matches(rowsInRegion + 1, 0);
    QVector<int> totals(rowsInRegion + 1, 0);
    QVector<int> bandMatches((rowsInRegion + 1) * kBands, 0);
    int bestScroll = 0;
    QVector<int> shifts;
    if (candidates) {
        for (int d : *candidates) {
            if (d >= 1 && d <= rowsInRegion - minOverlap) {
                shifts.append(d);
            }
        }
    } else {
        for (int d = 1; d <= rowsInRegion - minOverlap; ++d) {
            shifts.append(d);
        }
    }
    for (int d : shifts) {
        const int end = bottom - d; // cur rows [top, end) vs prev rows + d
        totals[d] = prefix[end] - prefix[top];
        int matched = 0;
        for (int y = top; y < end; ++y) {
            const int c = y * kBands;
            const int p = (y + d) * kBands;
            for (int b = 0; b < kBands; ++b) {
                if (cur.informative[c + b] &&
                    cur.hashes[c + b] == m_prevRows.hashes[p + b]) {
                    ++matched;
                    ++bandMatches[d * kBands + b];
                }
            }
        }
        matches[d] = matched;
        if (matched > matches[bestScroll]) {
            bestScroll = d;
        }
    }
    const int minMatched =
      candidates ? kMinMatchedBandsHinted : kMinMatchedBands;
    const double minRatio = candidates ? kMinMatchRatioHinted : kMinMatchRatio;
    if (bestScroll == 0 || matches[bestScroll] < minMatched ||
        double(matches[bestScroll]) / std::max(1, totals[bestScroll]) <
          minRatio) {
        return 0;
    }

    // Ambiguous (repeating content): another distant shift matches nearly as
    // well in the same part of the frame, so there is no telling which one is
    // real. A shift that explains other bands is a different moving element
    // (a sticky sidebar), not a competitor.
    int runnerUp = 0;
    for (int d : shifts) {
        if (qAbs(d - bestScroll) > kDistinctWindow &&
            matches[d] > matches[runnerUp]) {
            runnerUp = d;
        }
    }
    if (runnerUp > 0 &&
        matches[bestScroll] < kDistinctFactor * matches[runnerUp]) {
        int shared = 0;
        int rivalBands = 0;
        for (int b = 0; b < kBands; ++b) {
            const bool inRival =
              bandMatches[runnerUp * kBands + b] >= kBandPresence;
            const bool inBest =
              bandMatches[bestScroll * kBands + b] >= kBandPresence;
            rivalBands += inRival ? 1 : 0;
            shared += (inRival && inBest) ? 1 : 0;
        }
        if (shared * 2 >= rivalBands) {
            return 0;
        }
    }
    return bestScroll;
}

bool ScrollStitcher::isUnchanged(const Rows& cur) const
{
    int total = 0;
    int equal = 0;
    for (int i = 0; i < cur.hashes.size(); ++i) {
        if (cur.informative[i]) {
            ++total;
            equal += cur.hashes[i] == m_prevRows.hashes[i] ? 1 : 0;
        }
    }
    // Nothing but uniform bands: identical frames are equal as a whole
    if (total == 0) {
        return cur.hashes == m_prevRows.hashes;
    }
    return double(equal) / total >= kUnchangedRatio;
}

ScrollStitcher::Result ScrollStitcher::add(const QImage& frame)
{
    if (frame.isNull()) {
        return Result::Rejected;
    }
    const QImage img = frame.convertToFormat(QImage::Format_RGB32);
    Rows rows = computeRows(img);

    if (m_prev.isNull()) {
        m_prev = img;
        m_prevRows = std::move(rows);
        m_strips.append(img);
        m_height = img.height();
        m_coveredEnd = img.height();
        return Result::Started;
    }

    if (img.size() != m_prev.size()) {
        return Result::Rejected;
    }
    if (isUnchanged(rows)) {
        return Result::Unchanged;
    }

    // Sticky headers and footers do not scroll: match and append only what
    // lies between them
    const int n = img.height();
    Sticky sticky = detectSticky(rows);
    // A footer whose content changes (rotating ad) is not seen as static in
    // every frame, and one that has just appeared cannot be told from content
    // yet. So the bottom rows are always held back: they are captured once
    // they have scrolled up, or as the final footer. Holding back is harmless.
    const int heldBack = std::min(n / 8, kHeldBackRows);
    sticky.bottom = std::max({ sticky.bottom, m_lastFooter, heldBack });
    const int top = sticky.top;
    const int bottom = n - sticky.bottom;

    // With automatic scrolling the shift is a multiple of the distance one
    // wheel click scrolls. Looking only there is far more reliable on busy
    // pages (video, carousels); if it fails the full search still runs.
    int scroll = 0;
    if (m_pitch > 0) {
        QVector<int> candidates;
        for (int m = 1; m <= m_maxMultiple; ++m) {
            for (int delta = -1; delta <= 1; ++delta) {
                candidates.append(m * m_pitch + delta);
            }
        }
        scroll = findScroll(rows, top, bottom, &candidates);
    }
    if (scroll <= 0) {
        scroll = findScroll(rows, top, bottom, nullptr);
    }
    if (scroll <= 0) {
        return Result::Rejected;
    }

    // A footer that was not detected yet may have been appended as content
    // by the previous frame: take it back
    if (sticky.bottom > m_lastFooter && !m_strips.isEmpty()) {
        QImage& last = m_strips.last();
        const int trim = std::min(sticky.bottom - m_lastFooter, last.height());
        if (trim >= last.height()) {
            m_strips.removeLast();
        } else {
            last = last.copy(0, 0, last.width(), last.height() - trim);
        }
        m_height -= trim;
        m_coveredEnd -= trim;
    }

    // Rows of this frame above coveredEnd are already in the result
    const int coveredEnd = m_coveredEnd - scroll;
    const int from = std::max(coveredEnd, top);
    if (bottom > from) {
        m_strips.append(img.copy(0, from, img.width(), bottom - from));
        m_height += bottom - from;
    }
    m_coveredEnd = std::max(coveredEnd, bottom);
    m_lastFooter = sticky.bottom;
    m_footer = sticky.bottom > 0
                 ? img.copy(0, bottom, img.width(), sticky.bottom)
                 : QImage();
    m_prev = img;
    m_lastScroll = scroll;
    m_prevRows = std::move(rows);
    return Result::Appended;
}

QImage ScrollStitcher::result() const
{
    if (m_strips.isEmpty()) {
        return QImage();
    }
    const int footerHeight = m_footer.isNull() ? 0 : m_footer.height();
    QImage out(m_prev.width(), m_height + footerHeight, QImage::Format_RGB32);
    QPainter painter(&out);
    int y = 0;
    for (const QImage& strip : m_strips) {
        painter.drawImage(0, y, strip);
        y += strip.height();
    }
    if (footerHeight > 0) {
        painter.drawImage(0, y, m_footer);
    }
    return out;
}
