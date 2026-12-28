
#include "screengrabber.h"
#include "config/generalconf.h"
#include "core/qguiappcurrentscreen.h"
#include "utils/abstractlogger.h"
#include "utils/confighandler.h"
#include "utils/dprscaling.h"
#include "utils/monitorfocus.h"
#include "utils/monitorpreview.h"
#include "utils/systemnotification.h"
#include "utils/x11cursor.h"

#include <QApplication>
#include <QCursor>
#include <QEventLoop>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>
#include <QProcess>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <algorithm>

#ifdef FLAMESHOT_DEBUG_CAPTURE
#include <QDebug>
#endif

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
#include "request.h"
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDir>
#include <QUrl>
#include <QUuid>
#endif

bool ScreenGrabber::m_monitorSelectionActive = false;
QPixmap* ScreenGrabber::m_sessionPixmap = nullptr;

ScreenGrabber::SessionCache::SessionCache(const QPixmap& fullDesktop)
{
    delete ScreenGrabber::m_sessionPixmap;
    ScreenGrabber::m_sessionPixmap = new QPixmap(fullDesktop);
}

ScreenGrabber::SessionCache::~SessionCache()
{
    delete ScreenGrabber::m_sessionPixmap;
    ScreenGrabber::m_sessionPixmap = nullptr;
}

bool ScreenGrabber::hasSessionPixmap()
{
    return m_sessionPixmap != nullptr && !m_sessionPixmap->isNull();
}

QPixmap ScreenGrabber::sessionPixmap()
{
    return m_sessionPixmap != nullptr ? *m_sessionPixmap : QPixmap();
}

namespace {

// Generic arrow pointer with the hotspot at (0, 0), in logical pixels.
void drawGenericCursor(QPainter& painter, const QPointF& tip, qreal scale)
{
    static const QPointF s_arrow[] = {
        { 0.0, 0.0 },  { 0.0, 16.5 }, { 4.0, 12.5 }, { 7.0, 19.0 },
        { 9.5, 18.0 }, { 6.5, 11.5 }, { 11.5, 11.5 },
    };
    QPolygonF polygon;
    for (const QPointF& point : s_arrow) {
        polygon << tip + point * scale;
    }
    painter.setPen(QPen(Qt::black, qMax<qreal>(1.0, scale)));
    painter.setBrush(Qt::white);
    painter.drawPolygon(polygon);
}

} // namespace

ScreenGrabber::ScreenGrabber(QObject* parent)
  : QObject(parent)
  , m_selectedMonitor(-1)
  , m_highlightedMonitorPreview(-1)
  , m_monitorSelectionLoop(nullptr)
  , m_userCancelled(false)
  , m_captureCursor(false)
{
    // Increase image allocation limit for large screenshots
    // (multi-monitor/high-DPI) Default is 128MB, set to 1GB to handle 4K+
    // multi-monitor setups
    QImageReader::setAllocationLimit(1024);
}

void ScreenGrabber::setCaptureCursor(bool enabled)
{
    m_captureCursor = enabled;
}

void ScreenGrabber::drawCursor(QPixmap& pixmap, const QRect& logicalArea) const
{
    if (!m_captureCursor || pixmap.isNull() || logicalArea.isEmpty()) {
        return;
    }
    const QPoint cursorPos = QCursor::pos();
    if (!logicalArea.contains(cursorPos)) {
        return;
    }

    const qreal scaleX = qreal(pixmap.width()) / logicalArea.width();
    const qreal scaleY = qreal(pixmap.height()) / logicalArea.height();
    const QPointF cursorPixel((cursorPos.x() - logicalArea.x()) * scaleX,
                              (cursorPos.y() - logicalArea.y()) * scaleY);

    QImage cursorImage;
    QPoint hotspot;
    const bool hasNativeCursor =
      QGuiApplication::platformName() == QLatin1String("xcb") &&
      captureX11Cursor(cursorImage, hotspot);

    // Work in physical pixels while painting, then restore the DPR.
    const qreal dpr = pixmap.devicePixelRatio();
    pixmap.setDevicePixelRatio(1.0);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (hasNativeCursor) {
        painter.drawImage(cursorPixel - QPointF(hotspot), cursorImage);
    } else {
        drawGenericCursor(painter, cursorPixel, qMax(scaleX, scaleY));
    }
    painter.end();
    pixmap.setDevicePixelRatio(dpr);
}

ScreenGrabber::PortalStatus ScreenGrabber::freeDesktopPortal(
  QPixmap& res,
  QString& errorDetail)
{

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto* connectionInterface = QDBusConnection::sessionBus().interface();
    auto service = QStringLiteral("org.freedesktop.portal.Desktop");

    if (!connectionInterface->isServiceRegistered(service)) {
        errorDetail =
          tr("Could not locate the `org.freedesktop.portal.Desktop` service");
        return PortalStatus::Unavailable;
    }

    QDBusInterface screenshotInterface(
      service,
      QStringLiteral("/org/freedesktop/portal/desktop"),
      QStringLiteral("org.freedesktop.portal.Screenshot"));

    // unique token
    QString token =
      QUuid::createUuid().toString().remove('-').remove('{').remove('}');

    // premake interface
    auto* request = new OrgFreedesktopPortalRequestInterface(
      service,
      "/org/freedesktop/portal/desktop/request/" +
        QDBusConnection::sessionBus().baseService().remove(':').replace('.',
                                                                        '_') +
        "/" + token,
      QDBusConnection::sessionBus(),
      this);

    QEventLoop loop;

    const auto onPortalResponse = [&res, &loop, this](uint status,
                                                      const QVariantMap& map) {
        if (status == 0) {
            // Parse this as URI to handle unicode properly
            QUrl uri(map.value("uri").toString());
            QString uriString = uri.toLocalFile();
            res = QPixmap(uriString);
            QFile imgFile(uriString);
            imgFile.remove();
        }
        loop.quit();
    };

    // prevent racy situations and listen before calling screenshot
    QMetaObject::Connection conn =
      QObject::connect(request,
                       &org::freedesktop::portal::Request::Response,
                       this,
                       onPortalResponse);

    bool timedOut = false;
    QTimer timeout;
    timeout.setSingleShot(true);
    timeout.setInterval(15000); // 15 second timeout

    QObject::connect(&timeout, &QTimer::timeout, &loop, [&loop, &timedOut]() {
        timedOut = true;
        loop.quit();
    });
    timeout.start();

    // Build a non-empty parent_window handle. xdg-desktop-portal-gnome
    // (>= 46) rejects an empty string with "Failed to associate portal
    // window with parent window ''" and the Screenshot request fails.
    // On X11 we pass a real x11:<hex> handle from an offscreen QWidget.
    // On Wayland we fall back to an empty string inside a wayland: prefix
    // (xdg-desktop-portal-gnome treats unknown handles as no-parent and
    // proceeds, instead of rejecting outright).
    QString parentWindow;
    QWidget parentDummy;
    parentDummy.setAttribute(Qt::WA_DontShowOnScreen, true);
    parentDummy.resize(1, 1);
    parentDummy.show();
    if (QGuiApplication::platformName() == QLatin1String("wayland")) {
        parentWindow = QStringLiteral("wayland:");
    } else {
        parentWindow =
          QStringLiteral("x11:0x%1").arg(parentDummy.winId(), 0, 16);
    }

    QDBusMessage reply = screenshotInterface.call(
      QStringLiteral("Screenshot"),
      parentWindow,
      QMap<QString, QVariant>({ { "handle_token", QVariant(token) },
                                { "interactive", QVariant(false) } }));

    if (reply.type() == QDBusMessage::ErrorMessage) {
        // No backend provides org.freedesktop.portal.Screenshot (or the
        // portal rejected the request outright); the Response signal will
        // never arrive, so fail now instead of waiting for the timeout.
        QObject::disconnect(conn);
        request->deleteLater();
        errorDetail =
          tr("The `org.freedesktop.portal.Screenshot` request failed: %1")
            .arg(reply.errorMessage());
        return PortalStatus::Unavailable;
    }

    loop.exec();
    timeout.stop();
    QObject::disconnect(conn);
    request->Close().waitForFinished();
    request->deleteLater();

    if (timedOut) {
        errorDetail =
          tr("The xdg-desktop-portal backend did not respond. "
             "If you are on Wayland, make sure an xdg-desktop-portal backend "
             "for your desktop is "
             "installed and properly configured.\n \n"
             "If on X11, enable Legacy X11 method in the General Settings");
        return PortalStatus::Failed;
    }

    if (res.isNull()) {
        return PortalStatus::Failed;
    }

#ifdef FLAMESHOT_DEBUG_CAPTURE
    qDebug() << tr("FreeDesktop portal screenshot size: %1x%2, DPR: %3")
                  .arg(res.width())
                  .arg(res.height())
                  .arg(res.devicePixelRatio());
#endif
    return PortalStatus::Success;
#else
    Q_UNUSED(res)
    Q_UNUSED(errorDetail)
    return PortalStatus::Failed;
#endif
}

QPixmap ScreenGrabber::unixScreenshot(bool& ok)
{
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    QPixmap screenshot;

    if (!m_info.waylandDetected() && ConfigHandler().useX11LegacyScreenshot()) {
        screenshot = x11LegacyScreenshot();
        ok = !screenshot.isNull();
        if (!ok) {
            AbstractLogger::error() << tr("Unable to capture screen");
        }
        return screenshot;
    }

    QString portalError;
    const PortalStatus status = freeDesktopPortal(screenshot, portalError);
    ok = status == PortalStatus::Success;

    if (status == PortalStatus::Unavailable && !m_info.waylandDetected()) {
        // The portal cannot take screenshots here, which is common on X11
        // window managers such as i3 or XMonad, so take the native X11
        // grab instead.
        AbstractLogger::info(AbstractLogger::Stderr | AbstractLogger::LogFile)
          << tr("Screenshot portal unavailable, using direct X11 capture");
        screenshot = x11LegacyScreenshot();
        ok = !screenshot.isNull();
    }

    if (!ok) {
        if (!portalError.isEmpty()) {
            AbstractLogger::error() << portalError;
        }
        AbstractLogger::error() << tr("Unable to capture screen");
    }

    return screenshot;
#else
    ok = false;
    return QPixmap();
#endif
}

QPixmap ScreenGrabber::selectMonitorAndCrop(const QPixmap& fullScreenshot,
                                            bool& ok)
{
    ok = true;
#if defined(Q_OS_MACOS)
    // Avoid showing additional top-level monitor selection UI on macOS
    // Only screenshot the monitor where the tray activated the screenshot
    return cropToMonitor(fullScreenshot, 0);
#else

    // If there's only one monitor, skip selection
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (screens.size() == 1) {
        return cropToMonitor(fullScreenshot, 0);
    }

    // The interactive capture follows the cursor with
    // MultiMonitorCaptureSession and never gets here; a one-shot capture
    // (`flameshot screen`) does, and honours the same setting.
    {
        std::optional<QPoint> cursorPos;
        if (!m_info.waylandDetected()) {
            cursorPos = QCursor::pos();
        }
        QVector<QRect> geometries;
        for (QScreen* screen : screens) {
            geometries.append(screen->geometry());
        }
        const int monitor = MonitorFocus::monitorWithoutPicker(
          ConfigHandler().monitorSelectionMode() ==
            GeneralConf::monitor_selection_follow_cursor,
          cursorPos,
          geometries);
        if (monitor >= 0) {
            m_selectedMonitor = monitor;
            return cropToMonitor(fullScreenshot, monitor);
        }
    }

    if (m_monitorSelectionActive) {
        AbstractLogger::error()
          << tr("Screenshot already in progress, please wait for the current "
                "screenshot to complete");
        ok = false;
        return QPixmap();
    }

    m_monitorSelectionActive = true;
    m_selectedMonitor = -1;
    m_userCancelled = false;
    QWidget* container = createMonitorPreviews(fullScreenshot);

    // Wait for user to select a monitor
    QEventLoop loop;
    m_monitorSelectionLoop = &loop;
    loop.exec();
    m_monitorSelectionLoop = nullptr;

    delete container;
    m_monitorPreviews.clear();
    m_highlightedMonitorPreview = -1;
    m_monitorSelectionActive = false;

    if (m_selectedMonitor >= 0) {
        return cropToMonitor(fullScreenshot, m_selectedMonitor);
    } else {
        ok = false;
        if (m_userCancelled) {
            AbstractLogger::info() << tr("Screenshot cancelled");
        }
        return fullScreenshot;
    }
#endif
}

QPixmap ScreenGrabber::grabEntireDesktop(bool& ok, int preSelectedMonitor)
{
    ok = true;
    int wid = 0;
    QPixmap screenshot;

#if defined(Q_OS_MACOS)
    QScreen* currentScreen = QGuiAppCurrentScreen().currentScreen();
    if (!currentScreen) {
        AbstractLogger::error() << tr("Unable to get current screen");
        ok = false;
        return QPixmap();
    }
    m_selectedMonitor = QGuiApplication::screens().indexOf(currentScreen);
    if (m_selectedMonitor < 0) {
        AbstractLogger::error() << tr("Unable to get current screen");
        ok = false;
        return QPixmap();
    }
    const QRect geom = currentScreen->geometry();
    screenshot = currentScreen->grabWindow(
      wid, geom.x(), geom.y(), geom.width(), geom.height());
    screenshot.setDevicePixelRatio(currentScreen->devicePixelRatio());
    drawCursor(screenshot, currentScreen->geometry());
    return screenshot;

#elif defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    if (hasSessionPixmap()) {
        screenshot = sessionPixmap();
    } else {
        screenshot = unixScreenshot(ok);
        if (!ok) {
            return QPixmap();
        }
    }
#elif defined(Q_OS_WIN)
    screenshot = hasSessionPixmap() ? sessionPixmap() : windowsScreenshot(wid);
#endif

    // If monitor was pre-selected skip UI and crop directly
    if (preSelectedMonitor >= 0) {
        const QList<QScreen*> screens = QGuiApplication::screens();
        if (preSelectedMonitor < screens.size()) {
            m_selectedMonitor = preSelectedMonitor;
            QPixmap cropped = cropToMonitor(screenshot, preSelectedMonitor);
            drawCursor(cropped, screens[preSelectedMonitor]->geometry());
            return cropped;
        }
    }

    QPixmap result = selectMonitorAndCrop(screenshot, ok);
    if (ok) {
        const QList<QScreen*> screens = QGuiApplication::screens();
        QScreen* selectedScreen = getSelectedScreen();
        if (!selectedScreen && screens.size() == 1) {
            selectedScreen = screens.first();
        }
        if (selectedScreen) {
            drawCursor(result, selectedScreen->geometry());
        }
    }
    return result;
}

QPixmap ScreenGrabber::grabFullDesktop(bool& ok)
{
    ok = true;
    QPixmap screenshot;
    QRect logicalArea;

#if defined(Q_OS_MACOS)
    // On macOS, composite all screens into a single pixmap.
    const QList<QScreen*> screens = QGuiApplication::screens();
    QRect totalGeom;
    for (QScreen* s : screens) {
        totalGeom = totalGeom.united(s->geometry());
    }
    qreal maxDpr = 1.0;
    for (QScreen* s : screens) {
        maxDpr = qMax(maxDpr, s->devicePixelRatio());
    }
    screenshot = QPixmap(qRound(totalGeom.width() * maxDpr),
                         qRound(totalGeom.height() * maxDpr));
    screenshot.setDevicePixelRatio(maxDpr);
    screenshot.fill(Qt::black);
    QPainter painter(&screenshot);
    for (QScreen* s : screens) {
        QRect geom = s->geometry();
        QPixmap p = s->grabWindow(0);
        QPoint offset = geom.topLeft() - totalGeom.topLeft();
        painter.drawPixmap(offset, p);
    }
    painter.end();
    logicalArea = totalGeom;
#elif defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    screenshot = unixScreenshot(ok);
#elif defined(Q_OS_WIN)
    screenshot = windowsScreenshot(0);
#endif

    if (ok) {
        if (logicalArea.isEmpty()) {
            for (QScreen* s : QGuiApplication::screens()) {
                logicalArea = logicalArea.united(s->geometry());
            }
        }
        drawCursor(screenshot, logicalArea);
    }

    return screenshot;
}

QRect ScreenGrabber::screenGeometry(QScreen* screen)
{
    QRect geometry = screen->geometry();
    if (m_info.waylandDetected()) {
        QPoint topLeft(0, 0);
        geometry.moveTo(geometry.topLeft() - topLeft);
    }
    return geometry;
}

QPixmap ScreenGrabber::grabScreen(QScreen* screen, bool& ok)
{
    QPixmap p;
    QRect geometry = screenGeometry(screen);
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    const QList<QScreen*> screens = QGuiApplication::screens();
    int screenIndex = screens.indexOf(screen);

    p = grabEntireDesktop(ok, screenIndex);
#else
    ok = true;
    p = screen->grabWindow(
      0, geometry.x(), geometry.y(), geometry.width(), geometry.height());
    drawCursor(p, geometry);
#endif
    return p;
}

QRect ScreenGrabber::desktopGeometry()
{
    QRect geometry;

    for (QScreen* const screen : QGuiApplication::screens()) {
        QRect scrRect = screen->geometry();
#if !defined(Q_OS_WIN)
        // https://doc.qt.io/qt-6/highdpi.html#device-independent-screen-geometry
        qreal dpr = screen->devicePixelRatio();
        scrRect.moveTo(QPointF(scrRect.x() / dpr, scrRect.y() / dpr).toPoint());
#endif
        geometry = geometry.united(scrRect);
    }
    return geometry;
}

QScreen* ScreenGrabber::getSelectedScreen() const
{
    const QList<QScreen*> screens = QGuiApplication::screens();

    if ((m_selectedMonitor < 0) || (m_selectedMonitor >= screens.size())) {
        return nullptr;
    }

    return screens[m_selectedMonitor];
}

QWidget* ScreenGrabber::createMonitorPreviews(const QPixmap& fullScreenshot)
{
    const QList<QScreen*> screens = QGuiApplication::screens();
    m_monitorPreviews.clear();
    m_highlightedMonitorPreview = -1;

#ifdef FLAMESHOT_DEBUG_CAPTURE
    qDebug() << tr("=== All Screen Information ===");
    for (int i = 0; i < screens.size(); ++i) {
        QScreen* s = screens[i];
        qDebug() << tr("Screen %1: %2").arg(i).arg(s->name());
        qDebug() << tr("  Logical geometry: %1x%2+%3+%4")
                      .arg(s->geometry().width())
                      .arg(s->geometry().height())
                      .arg(s->geometry().x())
                      .arg(s->geometry().y());
        qDebug() << tr("  DPR: %1").arg(s->devicePixelRatio());
    }
#endif

    QWidget* monitorPreviews = new QWidget(
      nullptr, Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    monitorPreviews->setAttribute(Qt::WA_TranslucentBackground);
    monitorPreviews->setStyleSheet(
      "QWidget { background-color: transparent; }");
    monitorPreviews->installEventFilter(this); // For ESC key handling
    monitorPreviews->setFocusPolicy(Qt::StrongFocus);

    QHBoxLayout* containerLayout = new QHBoxLayout(monitorPreviews);
    containerLayout->setSpacing(20);
    containerLayout->setContentsMargins(20, 20, 20, 20);

    // Build list of screen indices sorted by X position (left to right)
    QList<int> sortedIndices;
    for (int i = 0; i < screens.size(); ++i) {
        sortedIndices.append(i);
    }
    std::sort(
      sortedIndices.begin(), sortedIndices.end(), [&screens](int a, int b) {
          return screens[a]->geometry().x() < screens[b]->geometry().x();
      });

    for (int i : sortedIndices) {
        QScreen* screen = screens[i];

        QPixmap cropped = cropToMonitor(fullScreenshot, i);
        QPixmap thumbnail = cropped.scaled(
          400, 250, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        thumbnail.setDevicePixelRatio(1.0);

        MonitorPreview* preview =
          new MonitorPreview(i, screen, thumbnail, monitorPreviews);

        connect(preview,
                &MonitorPreview::monitorSelected,
                this,
                [this](int index) { selectMonitor(index); });

        m_monitorPreviews.append(preview);
        containerLayout->addWidget(preview);
    }

    int initialPreviewIndex = 0;
    QScreen* currentScreen = QGuiAppCurrentScreen().currentScreen();
    int currentMonitorIndex = screens.indexOf(currentScreen);
    int currentPreviewIndex = previewIndexForMonitor(currentMonitorIndex);
    if (currentPreviewIndex >= 0) {
        initialPreviewIndex = currentPreviewIndex;
    }
    setHighlightedMonitorPreview(initialPreviewIndex);

    monitorPreviews->setLayout(containerLayout);
    monitorPreviews->adjustSize();

    QScreen* primaryScreen = QGuiApplication::primaryScreen();
    QRect screenGeometry = primaryScreen->geometry();
    QPoint center = screenGeometry.center();
    monitorPreviews->move(center.x() - monitorPreviews->width() / 2,
                          center.y() - monitorPreviews->height() / 2);

    monitorPreviews->show();
    monitorPreviews->raise();
    monitorPreviews->activateWindow();
    monitorPreviews->setFocus(Qt::ActiveWindowFocusReason);
    return monitorPreviews;
}

void ScreenGrabber::cancelMonitorSelection()
{
    m_selectedMonitor = -1;
    m_userCancelled = true;
    if (m_monitorSelectionLoop) {
        m_monitorSelectionLoop->quit();
    }
}

void ScreenGrabber::moveHighlightedMonitorPreview(int offset)
{
    if (m_monitorPreviews.isEmpty()) {
        return;
    }

    int nextPreviewIndex = m_highlightedMonitorPreview;
    if (nextPreviewIndex < 0) {
        nextPreviewIndex = 0;
    } else {
        nextPreviewIndex += offset;
    }

    setHighlightedMonitorPreview(nextPreviewIndex);
}

int ScreenGrabber::previewIndexForMonitor(int monitorIndex) const
{
    for (int i = 0; i < m_monitorPreviews.size(); ++i) {
        if (m_monitorPreviews[i]->monitorIndex() == monitorIndex) {
            return i;
        }
    }

    return -1;
}

void ScreenGrabber::selectHighlightedMonitorPreview()
{
    if (m_highlightedMonitorPreview < 0 ||
        m_highlightedMonitorPreview >= m_monitorPreviews.size()) {
        return;
    }

    selectMonitor(
      m_monitorPreviews[m_highlightedMonitorPreview]->monitorIndex());
}

void ScreenGrabber::selectMonitor(int monitorIndex)
{
    m_selectedMonitor = monitorIndex;
    if (m_monitorSelectionLoop) {
        m_monitorSelectionLoop->quit();
    }
}

void ScreenGrabber::setHighlightedMonitorPreview(int previewIndex)
{
    if (m_monitorPreviews.isEmpty()) {
        m_highlightedMonitorPreview = -1;
        return;
    }

    const int previewCount = m_monitorPreviews.size();
    int normalizedIndex = previewIndex % previewCount;
    if (normalizedIndex < 0) {
        normalizedIndex += previewCount;
    }

    for (int i = 0; i < previewCount; ++i) {
        m_monitorPreviews[i]->setSelected(i == normalizedIndex);
    }
    m_highlightedMonitorPreview = normalizedIndex;
}

bool ScreenGrabber::eventFilter(QObject* obj, QEvent* event)
{
    if (event->type() == QEvent::Close) {
        cancelMonitorSelection();
        return true;
    }
    if (event->type() == QEvent::KeyPress) {
        QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
        switch (keyEvent->key()) {
            case Qt::Key_Escape:
                cancelMonitorSelection();
                return true;
            case Qt::Key_Left:
            case Qt::Key_Up:
            case Qt::Key_Backtab:
                moveHighlightedMonitorPreview(-1);
                return true;
            case Qt::Key_Right:
            case Qt::Key_Down:
            case Qt::Key_Tab:
                moveHighlightedMonitorPreview(1);
                return true;
            case Qt::Key_Return:
            case Qt::Key_Enter:
            case Qt::Key_Space:
                selectHighlightedMonitorPreview();
                return true;
            default:
                if (keyEvent->key() >= Qt::Key_1 &&
                    keyEvent->key() <= Qt::Key_9) {
                    int monitorIndex = keyEvent->key() - Qt::Key_1;
                    if (previewIndexForMonitor(monitorIndex) >= 0) {
                        selectMonitor(monitorIndex);
                    }
                    return true;
                }
        }
    }
    return QObject::eventFilter(obj, event);
}

QPixmap ScreenGrabber::cropToMonitor(const QPixmap& fullScreenshot,
                                     int monitorIndex)
{
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (monitorIndex >= screens.size()) {
        return fullScreenshot;
    }

    QScreen* targetScreen = screens[monitorIndex];
    QRect targetGeometry = targetScreen->geometry();
    qreal targetDpr = targetScreen->devicePixelRatio();

    // Calculate total logical dimensions and minimum coordinates
    int minX = INT_MAX, minY = INT_MAX;
    int maxX = INT_MIN, maxY = INT_MIN;

    for (QScreen* screen : screens) {
        QRect geo = screen->geometry();
        minX = qMin(minX, geo.x());
        minY = qMin(minY, geo.y());
        maxX = qMax(maxX, geo.x() + geo.width());
        maxY = qMax(maxY, geo.y() + geo.height());
    }

    int totalLogicalWidth = maxX - minX;
    int totalLogicalHeight = maxY - minY;

#ifdef FLAMESHOT_DEBUG_CAPTURE
    qDebug() << tr("Total logical dimensions: %1x%2 (min: %3,%4)")
                  .arg(totalLogicalWidth)
                  .arg(totalLogicalHeight)
                  .arg(minX)
                  .arg(minY);
    qDebug() << tr("Screenshot dimensions: %1x%2")
                  .arg(fullScreenshot.width())
                  .arg(fullScreenshot.height());
#endif

    int cropX, cropY, cropWidth, cropHeight;

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    // Linux (both X11 and Wayland via freedesktop portal):
    // Use logical coordinate-based cropping since portal returns full
    // desktop
    qreal screenshotScaleX = (qreal)fullScreenshot.width() / totalLogicalWidth;
    qreal screenshotScaleY =
      (qreal)fullScreenshot.height() / totalLogicalHeight;

#ifdef FLAMESHOT_DEBUG_CAPTURE
    qDebug() << tr("Screenshot scale factors: X=%1 Y=%2")
                  .arg(screenshotScaleX)
                  .arg(screenshotScaleY);
#endif

    cropX = qRound((targetGeometry.x() - minX) * screenshotScaleX);
    cropY = qRound((targetGeometry.y() - minY) * screenshotScaleY);
    cropWidth = qRound(targetGeometry.width() * screenshotScaleX);
    cropHeight = qRound(targetGeometry.height() * screenshotScaleY);
#else
    // Windows: Calculate physical pixel positions for mixed DPI
    cropX = 0;
    cropY = 0;

    for (QScreen* screen : screens) {
        QRect geom = screen->geometry();
        qreal dpr = screen->devicePixelRatio();

        // Sum physical widths of screens completely to the left
        if (geom.x() + geom.width() <= targetGeometry.x()) {
            cropX += qRound(geom.width() * dpr);
        }

        // Sum physical heights of screens completely above
        if (geom.y() + geom.height() <= targetGeometry.y()) {
            cropY += qRound(geom.height() * dpr);
        }
    }

    cropWidth = qRound(targetGeometry.width() * targetDpr);
    cropHeight = qRound(targetGeometry.height() * targetDpr);

#ifdef FLAMESHOT_DEBUG_CAPTURE
    qDebug() << tr("Calculated crop position for mixed DPI: X=%1 Y=%2")
                  .arg(cropX)
                  .arg(cropY);
#endif
#endif

    QRect cropRect(cropX, cropY, cropWidth, cropHeight);

#ifdef FLAMESHOT_DEBUG_CAPTURE
    qDebug() << tr("Screen %1: %2").arg(monitorIndex).arg(targetScreen->name());
    qDebug() << tr("  Logical geometry: %1x%2+%3+%4 DPR: %5")
                  .arg(targetGeometry.width())
                  .arg(targetGeometry.height())
                  .arg(targetGeometry.x())
                  .arg(targetGeometry.y())
                  .arg(targetDpr);
    qDebug() << tr("  Crop rect in screenshot: %1x%2+%3+%4")
                  .arg(cropRect.width())
                  .arg(cropRect.height())
                  .arg(cropRect.x())
                  .arg(cropRect.y());
#endif

    // Ensure crop rect is within bounds
    cropRect = cropRect.intersected(
      QRect(0, 0, fullScreenshot.width(), fullScreenshot.height()));

    if (cropRect.isEmpty()) {
        AbstractLogger::warning()
          << tr("Crop rect is empty, returning full screenshot");
        return fullScreenshot;
    }

    QPixmap cropped = fullScreenshot.copy(cropRect);

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    // The portal composites every monitor at one scale, which need not be the
    // one Qt reports for this monitor. Keep the pixels it captured rather than
    // stretching them to match that figure.
    const DprScaling::Fit fit =
      DprScaling::fitCrop(cropped.size(), targetGeometry.size(), targetDpr);

    if (fit.size != cropped.size()) {
        cropped = cropped.scaled(
          fit.size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
#ifdef FLAMESHOT_DEBUG_CAPTURE
        qDebug() << tr("Scaling screenshot to: %1 %2")
                      .arg(fit.size.width())
                      .arg(fit.size.height());
#endif
    }
    cropped.setDevicePixelRatio(fit.dpr);
#else
    // Cropped region should be at target monitor's native DPR
    cropped.setDevicePixelRatio(targetDpr);
#endif

    return cropped;
}

QPixmap ScreenGrabber::windowsScreenshot(int wid)
{
    const QList<QScreen*> screens = QGuiApplication::screens();
    QRect geometry = desktopGeometry();

    int canvasWidth = 0;
    int canvasHeight = 0;

    // Build a map tracking where each screen should be positioned in
    // physical pixels
    struct ScreenInfo
    {
        QRect physicalRect; // Where to draw in the canvas
        QPixmap pixmap;
    };
    QMap<QScreen*, ScreenInfo> screenInfos;

    int minLogicalX = geometry.x();
    int minLogicalY = geometry.y();

    for (QScreen* screen : screens) {
        QRect screenGeom = screen->geometry();
        qreal screenDpr = screen->devicePixelRatio();

        QPixmap screenPixmap = screen->grabWindow(wid);
        screenPixmap.setDevicePixelRatio(1.0);

        int logicalX = screenGeom.x() - minLogicalX;
        int logicalY = screenGeom.y() - minLogicalY;

        int physicalWidth = screenPixmap.width();
        int physicalHeight = screenPixmap.height();

        int physicalX = 0;
        int physicalY = 0;

        for (QScreen* otherScreen : screens) {
            QRect otherGeom = otherScreen->geometry();
            qreal otherDpr = otherScreen->devicePixelRatio();

            // If this screen is entirely to the left of current screen
            if (otherGeom.x() + otherGeom.width() <= screenGeom.x()) {
                physicalX += qRound(otherGeom.width() * otherDpr);
            }

            // If this screen is entirely above the current screen
            if (otherGeom.y() + otherGeom.height() <= screenGeom.y()) {
                physicalY += qRound(otherGeom.height() * otherDpr);
            }
        }

        ScreenInfo info;
        info.physicalRect =
          QRect(physicalX, physicalY, physicalWidth, physicalHeight);
        info.pixmap = screenPixmap;
        screenInfos[screen] = info;

        canvasWidth = qMax(canvasWidth, physicalX + physicalWidth);
        canvasHeight = qMax(canvasHeight, physicalY + physicalHeight);
    }

    // Composite all screens onto canvas
    QPixmap desktop(canvasWidth, canvasHeight);
    desktop.fill(Qt::black);

    QPainter painter(&desktop);
    painter.setCompositionMode(QPainter::CompositionMode_Source);

    for (QScreen* screen : screens) {
        const ScreenInfo& info = screenInfos[screen];
        painter.drawPixmap(info.physicalRect.topLeft(), info.pixmap);
    }
    painter.end();

    return desktop;
}

QPixmap ScreenGrabber::x11LegacyScreenshot()
{
    const QList<QScreen*> screens = QGuiApplication::screens();

    if (screens.isEmpty()) {
        return QPixmap();
    }

    if (screens.size() == 1) {
        QScreen* screen = screens.first();
        QPixmap p = screen->grabWindow(0);
        p.setDevicePixelRatio(screen->devicePixelRatio());
        return p;
    }

    // Composite all screens using logical geometry.
    // On i3 (tested) DPR is uniform so we don't need the per-screen
    // physical pixel math that the Windows backend does. Not sure if this is
    // true for other DE's like xmonad.
    QRect totalGeom;
    for (QScreen* s : screens) {
        totalGeom = totalGeom.united(s->geometry());
    }

    qreal dpr = screens.first()->devicePixelRatio();
    QPixmap desktop(qRound(totalGeom.width() * dpr),
                    qRound(totalGeom.height() * dpr));
    desktop.setDevicePixelRatio(dpr);
    desktop.fill(Qt::black);

    QPainter painter(&desktop);
    for (QScreen* s : screens) {
        QPixmap p = s->grabWindow(0);
        QPoint offset = s->geometry().topLeft() - totalGeom.topLeft();
        painter.drawPixmap(offset, p);
    }
    painter.end();

    return desktop;
}
