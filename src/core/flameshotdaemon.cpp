#include "flameshotdaemon.h"
#include "core/flameshot.h"
#include "tools/pin/pinwidget.h"
#include "utils/abstractlogger.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"
#include "utils/screenshotsaver.h"
#include "widgets/capture/capturewidget.h"
#include "widgets/trayicon.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QIODevice>
#include <QImageReader>
#include <QMimeDatabase>
#include <QPixmap>
#include <QRect>
#include <QTimer>
#include <QUrl>

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#endif

#if !defined(DISABLE_UPDATE_CHECKER)
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#endif

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
#include <QBuffer>
#include <kdsingleapplication.h>
#endif

#ifdef Q_OS_WIN
#include "core/globalshortcutfilter.h"
#endif

namespace {
/**
 * @brief Read a pin message written by FlameshotDaemon::createPin.
 *
 * A QPixmap loses its device pixel ratio when it goes through a QDataStream,
 * so it travels next to the pixmap and is restored here. Without it the pin is
 * laid out in device pixels and comes out too big on a scaled screen. Messages
 * from an older flameshot don't carry it, in which case the pixmap keeps the
 * ratio it was created with.
 */
void readPin(QDataStream& stream, QPixmap& pixmap, QRect& geometry)
{
    qreal devicePixelRatio = 0;
    stream >> pixmap >> geometry >> devicePixelRatio;
    if (stream.status() == QDataStream::Ok && devicePixelRatio > 0) {
        pixmap.setDevicePixelRatio(devicePixelRatio);
    }
}
}

/**
 * @brief A way of accessing the flameshot daemon both from the daemon itself,
 * and from subcommands.
 *
 * The daemon is necessary in order to:
 * - Host the system tray,
 * - Listen for hotkey events that will trigger captures,
 * - Host pinned screenshot widgets,
 * - Host the clipboard on X11, where the clipboard gets lost once flameshot
 *   quits.
 *
 * If the `autoCloseIdleDaemon` option is true, the daemon will close as soon as
 * it is not needed to host pinned screenshots and the clipboard.
 *
 * Both the daemon and non-daemon flameshot processes use the same public API,
 * which is implemented as static methods. In the daemon process, this class is
 * also instantiated as a singleton, so it can listen to D-Bus calls via the
 * sigslot mechanism. The instantiation is done by calling `start` (this must be
 * done only in the daemon process). Any instance (as opposed to static) members
 * can only be used if the current process is a daemon.
 *
 * @note The daemon will be automatically launched where necessary, via D-Bus.
 * This applies only to Linux.
 */
FlameshotDaemon::FlameshotDaemon()
  : m_persist(false)
  , m_hostingClipboard(false)
  , m_clipboardSignalBlocked(false)
  , m_trayIcon(nullptr)
#if !defined(DISABLE_UPDATE_CHECKER)
  , m_appLatestVersion(QStringLiteral(APP_VERSION).replace("v", ""))
  , m_showManualCheckAppUpdateStatus(false)
  , m_networkCheckUpdates(nullptr)
#endif
{
    connect(
      QApplication::clipboard(), &QClipboard::dataChanged, this, [this]() {
          if (!m_hostingClipboard || m_clipboardSignalBlocked) {
              m_clipboardSignalBlocked = false;
              return;
          }
          m_hostingClipboard = false;
          quitIfIdle();
      });

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto bus = QDBusConnection::sessionBus();
    const QString service = QStringLiteral("org.freedesktop.Notifications");
    const QString path = QStringLiteral("/org/freedesktop/Notifications");
    bus.connect(service,
                path,
                service,
                "ActionInvoked",
                this,
                SLOT(notificationAction(uint, QString)));
    bus.connect(service,
                path,
                service,
                "NotificationClosed",
                this,
                SLOT(notificationClosed(uint, uint)));
    // IDs are only meaningful for the notification server that issued them.
    auto* watcher = new QDBusServiceWatcher(
      service, bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, [this]() {
        ++m_notificationGeneration;
        if (!m_savedImages.isEmpty()) {
            m_savedImages.clear();
            quitIfIdle();
        }
    });
#endif

    m_persist = !ConfigHandler().autoCloseIdleDaemon();
    connect(ConfigHandler::getInstance(),
            &ConfigHandler::fileChanged,
            this,
            [this]() {
                ConfigHandler config;
                enableTrayIcon(!config.disabledTrayIcon());
                m_persist = !config.autoCloseIdleDaemon();
            });

#if !defined(DISABLE_UPDATE_CHECKER)
    if (ConfigHandler().checkForUpdates()) {
        getLatestAvailableVersion();
    }
#endif
}

void FlameshotDaemon::start()
{
    if (!m_instance) {
        m_instance = new FlameshotDaemon();
        // Tray icon needs FlameshotDaemon::instance() to be non-null
        m_instance->initTrayIcon();
        // A previous notification may have closed while this capture was
        // active. Recheck after the cancelled editor has been destroyed.
        connect(Flameshot::instance(),
                &Flameshot::captureFailed,
                m_instance,
                &FlameshotDaemon::quitIfIdle,
                Qt::QueuedConnection);
        qApp->setQuitOnLastWindowClosed(false);
    }
}

void FlameshotDaemon::createPin(const QPixmap& capture, QRect geometry)
{
    if (instance()) {
        instance()->attachPin(capture, geometry);
        return;
    }

    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);

    // A QPixmap loses its device pixel ratio when streamed, so send it along.
#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto kdsa = KDSingleApplication(QStringLiteral("org.flameshot.Flameshot"));
    stream << QStringLiteral("attachPin") << capture << geometry
           << capture.devicePixelRatio();
    kdsa.sendMessage(data);
#else
    stream << capture << geometry << capture.devicePixelRatio();
    QDBusMessage m = createMethodCall(QStringLiteral("attachPin"));
    m << data;
    call(m);
#endif
}

void FlameshotDaemon::copyToClipboard(const QPixmap& capture)
{
    if (instance()) {
        instance()->attachScreenshotToClipboard(capture);
        return;
    }

    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto kdsa = KDSingleApplication(QStringLiteral("org.flameshot.Flameshot"));
    stream << QStringLiteral("attachScreenshotToClipboard") << capture;
    kdsa.sendMessage(data);
#else
    stream << capture;
    QDBusMessage m =
      createMethodCall(QStringLiteral("attachScreenshotToClipboard"));

    m << data;
    call(m);
#endif
}

void FlameshotDaemon::copyToClipboard(const QString& text,
                                      const QString& notification)
{
    if (instance()) {
        instance()->attachTextToClipboard(text, notification);
        return;
    }

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto kdsa = KDSingleApplication(QStringLiteral("org.flameshot.Flameshot"));
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);
    stream << QStringLiteral("attachTextToClipboard") << text << notification;
    kdsa.sendMessage(data);
#else
    auto m = createMethodCall(QStringLiteral("attachTextToClipboard"));
    m << text << notification;
    call(m);
#endif
}

/**
 * @brief Is this instance of flameshot hosting any windows as a daemon?
 */
bool FlameshotDaemon::isThisInstanceHostingWidgets()
{
    return instance() && !instance()->m_widgets.isEmpty();
}

// The process that sends a notification must still be around for its click.
// Hand off at save time, including for the launcher and save-after-copy.
bool FlameshotDaemon::forwardSaveNotification(const QString& path)
{
    // On macOS even a CLI process may have its own temporary daemon.
    if (Flameshot::origin() != Flameshot::CLI) {
        return false;
    }
#if defined(Q_OS_WIN)
    Q_UNUSED(path)
    return false;
#elif defined(Q_OS_MACOS)
#ifdef USE_KDSINGLEAPPLICATION
    KDSingleApplication app(QStringLiteral("org.flameshot.Flameshot"));
    if (!app.isPrimaryInstance()) {
        QByteArray data;
        QDataStream stream(&data, QIODevice::WriteOnly);
        stream << QStringLiteral("notifySaved") << path;
        return app.sendMessageWithTimeout(data, 500);
    }
#endif
    return false;
#else
    auto message = createMethodCall(QStringLiteral("notifySaved"));
    message << path;
    // Only wait for the hand-off, never for the notification server or click.
    // Older daemons return UnknownMethod, so the CLI can still notify locally.
    auto reply = QDBusConnection::sessionBus().call(message, QDBus::Block, 500);
    // A slow daemon may already have accepted the save. Don't send it twice.
    return reply.type() == QDBusMessage::ReplyMessage ||
           QDBusError(reply).type() == QDBusError::NoReply;
#endif
}

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
void FlameshotDaemon::trackSaveNotification(const QDBusPendingCall& call,
                                            const QString& path)
{
    ++m_pendingNotifications;
    auto* watcher = new QDBusPendingCallWatcher(call, this);
    connect(watcher,
            &QDBusPendingCallWatcher::finished,
            this,
            [this, watcher, path, generation = m_notificationGeneration]() {
                QDBusPendingReply<uint> reply = *watcher;
                watcher->deleteLater();
                --m_pendingNotifications;
                if (generation != m_notificationGeneration ||
                    !reply.isValid() || !reply.value()) {
                    quitIfIdle();
                    return;
                }
                // Some notification servers never send NotificationClosed.
                const uint id = reply.value();
                m_savedImages.insert(id, path);
                QTimer::singleShot(
                  5 * 60 * 1000, this, [this, id, path, generation]() {
                      if (generation == m_notificationGeneration &&
                          m_savedImages.value(id) == path) {
                          notificationClosed(id, 0);
                      }
                  });
            });
}
#endif

void FlameshotDaemon::notifySaved(const QString& path)
{
    // Construct the message here so IPC callers cannot supply a misleading
    // title or body for a different file.
    const QFileInfo file(path);
    if (file.isAbsolute() && file.isFile() && !file.isSymLink()) {
        AbstractLogger::info(AbstractLogger::Notification)
            .attachNotificationPath(path)
          << QObject::tr("Capture saved as ") + path;
    }
}

void FlameshotDaemon::notificationAction(uint id, const QString& action)
{
    if (action != QStringLiteral("default") || !m_savedImages.contains(id)) {
        return;
    }
    finishSaveNotification(m_savedImages.take(id));
}

void FlameshotDaemon::finishSaveNotification(const QString& path)
{
    // The path can come from another process or have changed since saving.
    // Never dispatch arbitrary files or URLs to their default applications.
    QFileInfo file(path);
    if (!path.isEmpty() && file.isAbsolute() && file.isFile() &&
        !file.isSymLink() &&
        QMimeDatabase()
          .mimeTypeForFile(path, QMimeDatabase::MatchExtension)
          .name()
          .startsWith("image/") &&
        !QImageReader::imageFormat(path).isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    }
    quitIfIdle();
}

void FlameshotDaemon::notificationClosed(uint id, uint)
{
    if (m_savedImages.remove(id)) {
        quitIfIdle();
    }
}

void FlameshotDaemon::sendTrayNotification(const QString& text,
                                           const QString& title,
                                           const int timeout,
                                           const QString& path)
{
    if (m_trayIcon && m_trayIcon->isVisible()) {
        m_trayIcon->notify(
          title, text, QIcon(GlobalValues::iconPath()), timeout, path);
    }
}

#if !defined(DISABLE_UPDATE_CHECKER)
void FlameshotDaemon::showUpdateNotificationIfAvailable(CaptureWidget* widget)
{
    if (!m_appLatestUrl.isEmpty() &&
        ConfigHandler().ignoreUpdateToVersion().compare(m_appLatestVersion) <
          0) {
        widget->showAppUpdateNotification(m_appLatestVersion, m_appLatestUrl);
    }
}

void FlameshotDaemon::getLatestAvailableVersion()
{
    // This features is required for MacOS and Windows user and for Linux users
    // who installed Flameshot not from the repository.
    QNetworkRequest requestCheckUpdates(QUrl(FLAMESHOT_APP_VERSION_URL));
    if (nullptr == m_networkCheckUpdates) {
        m_networkCheckUpdates = new QNetworkAccessManager(this);
        connect(m_networkCheckUpdates,
                &QNetworkAccessManager::finished,
                this,
                &FlameshotDaemon::handleReplyCheckUpdates);
    }
    m_networkCheckUpdates->get(requestCheckUpdates);

    // check for updates each 24 hours
    QTimer::singleShot(1000 * 60 * 60 * 24, [this]() {
        if (ConfigHandler().checkForUpdates()) {
            this->getLatestAvailableVersion();
        }
    });
}

void FlameshotDaemon::checkForUpdates()
{
    bool autoCheckEnabled = ConfigHandler().checkForUpdates();

    if (autoCheckEnabled) {
        if (!m_appLatestUrl.isEmpty()) {
            QDesktopServices::openUrl(QUrl(m_appLatestUrl));
        }
    } else {
        m_showManualCheckAppUpdateStatus = true;

        if (m_appLatestUrl.isEmpty()) {
            getLatestAvailableVersion();
        } else {
            QVersionNumber appLatestVersion =
              QVersionNumber::fromString(m_appLatestVersion);
            if (Flameshot::instance()->getVersion() < appLatestVersion) {
                QDesktopServices::openUrl(QUrl(m_appLatestUrl));
            } else {
                sendTrayNotification(tr("You have the latest version"),
                                     "Flameshot");
            }
        }
    }
}
#endif

/**
 * @brief Return the daemon instance.
 *
 * If this instance of flameshot is the daemon, a singleton instance of
 * `FlameshotDaemon` is returned. As a side effect`start` will called if it
 * wasn't called earlier. If this instance of flameshot is not the daemon,
 * `nullptr` is returned.
 *
 * This strategy is used because the daemon needs to receive signals from D-Bus,
 * for which an instance of a `QObject` is required. The singleton serves as
 * that object.
 */
FlameshotDaemon* FlameshotDaemon::instance()
{
    // Because we don't use DBus on MacOS, each instance of flameshot is its own
    // mini-daemon, responsible for hosting its own persistent widgets (e.g.
    // pins).
#if defined(Q_OS_MACOS)
    start();
#endif
    return m_instance;
}

/**
 * @brief Quit the daemon if it has nothing to do and the 'persist' flag is not
 * set.
 */
void FlameshotDaemon::quitIfIdle()
{
    if (m_persist) {
        return;
    }
    if (m_hostingClipboard || !m_widgets.isEmpty() ||
        !m_savedImages.isEmpty() || m_pendingNotifications ||
        (m_trayIcon && m_trayIcon->hasPendingMessages())) {
        return;
    }
    // Closing an earlier notification must not interrupt another capture,
    // a save dialog or a settings window.
    if (Flameshot::instance()->hasActiveCapture()) {
        return;
    }
    for (auto* window : QApplication::topLevelWidgets()) {
        if (window->isVisible()) {
            return;
        }
    }
    qApp->exit(E_OK);
}

// SERVICE METHODS

void FlameshotDaemon::attachPin(const QPixmap& pixmap, QRect geometry)
{
    auto* pinWidget = new PinWidget(pixmap, geometry);
    m_widgets.append(pinWidget);
    connect(pinWidget, &QObject::destroyed, this, [=, this]() {
        m_widgets.removeOne(pinWidget);
        quitIfIdle();
    });

    pinWidget->show();
    pinWidget->activateWindow();
}

void FlameshotDaemon::attachScreenshotToClipboard(const QPixmap& pixmap)
{
    m_hostingClipboard = true;
    QClipboard* clipboard = QApplication::clipboard();
    clipboard->blockSignals(true);
    // This variable is necessary because the signal doesn't get blocked on
    // windows for some reason
    m_clipboardSignalBlocked = true;
    saveToClipboard(pixmap);
    clipboard->blockSignals(false);
}

// D-BUS / KDSingleApplication METHODS

void FlameshotDaemon::attachPin(const QByteArray& data)
{
    QDataStream stream(data);
    QPixmap pixmap;
    QRect geometry;

    readPin(stream, pixmap, geometry);

    attachPin(pixmap, geometry);
}

void FlameshotDaemon::attachScreenshotToClipboard(const QByteArray& screenshot)
{
    QDataStream stream(screenshot);
    QPixmap p;
    stream >> p;

    attachScreenshotToClipboard(p);
}

void FlameshotDaemon::attachTextToClipboard(const QString& text,
                                            const QString& notification)
{
    // Must send notification before clipboard modification on linux
    if (!notification.isEmpty()) {
        AbstractLogger::info() << notification;
    }

    m_hostingClipboard = true;
    QClipboard* clipboard = QApplication::clipboard();

    clipboard->blockSignals(true);
    // This variable is necessary because the signal doesn't get blocked on
    // windows for some reason
    m_clipboardSignalBlocked = true;
    clipboard->setText(text);
    clipboard->blockSignals(false);
}

void FlameshotDaemon::initTrayIcon()
{
    if (!ConfigHandler().disabledTrayIcon()) {
        enableTrayIcon(true);
    }
#if defined(Q_OS_WIN)
    GlobalShortcutFilter* nativeFilter = new GlobalShortcutFilter(this);
    qApp->installNativeEventFilter(nativeFilter);
#endif
}

void FlameshotDaemon::enableTrayIcon(bool enable)
{
    if (enable) {
        if (m_trayIcon == nullptr) {
            m_trayIcon = new TrayIcon();
            connect(m_trayIcon,
                    &TrayIcon::saveNotificationFinished,
                    this,
                    &FlameshotDaemon::finishSaveNotification);
        } else {
            m_trayIcon->show();
            return;
        }
    } else if (m_trayIcon) {
        m_trayIcon->hide();
    }
}

#if !defined(DISABLE_UPDATE_CHECKER)
void FlameshotDaemon::handleReplyCheckUpdates(QNetworkReply* reply)
{
    if (!ConfigHandler().checkForUpdates() &&
        !m_showManualCheckAppUpdateStatus) {
        return;
    }

    if (reply->error() == QNetworkReply::NoError) {
        QJsonDocument response = QJsonDocument::fromJson(reply->readAll());
        QJsonObject json = response.object();
        m_appLatestVersion = json["tag_name"].toString().replace("v", "");

        QVersionNumber appLatestVersion =
          QVersionNumber::fromString(m_appLatestVersion);
        if (Flameshot::instance()->getVersion() < appLatestVersion) {
            emit newVersionAvailable(appLatestVersion);
            m_appLatestUrl = json["html_url"].toString();
            if (m_showManualCheckAppUpdateStatus) {
                QDesktopServices::openUrl(QUrl(m_appLatestUrl));
            }
        } else if (m_showManualCheckAppUpdateStatus) {
            sendTrayNotification(tr("You have the latest version"),
                                 "Flameshot");
        }
    } else {
        qWarning() << "Failed to get information about the latest version. "
                   << reply->errorString();
        if (m_showManualCheckAppUpdateStatus) {
            if (FlameshotDaemon::instance()) {
                FlameshotDaemon::instance()->sendTrayNotification(
                  tr("Failed to get information about the latest version."),
                  "Flameshot");
            }
        }
    }
    m_showManualCheckAppUpdateStatus = false;
}
#endif

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
QDBusMessage FlameshotDaemon::createMethodCall(const QString& method)
{
    QDBusMessage m =
      QDBusMessage::createMethodCall(QStringLiteral("org.flameshot.Flameshot"),
                                     QStringLiteral("/"),
                                     QLatin1String(""),
                                     method);
    return m;
}

void FlameshotDaemon::checkDBusConnection(const QDBusConnection& connection)
{
    if (!connection.isConnected()) {
        AbstractLogger::error() << tr("Unable to connect via DBus");
        qApp->exit(E_DBUSCONN);
    }
}

void FlameshotDaemon::call(const QDBusMessage& m)
{
    QDBusConnection sessionBus = QDBusConnection::sessionBus();
    checkDBusConnection(sessionBus);
    sessionBus.call(m);
}
#endif

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
void FlameshotDaemon::messageReceivedFromSecondaryInstance(
  const QByteArray& message)
{
    // qDebug() << "Received message from second instance:" << message;

    QByteArray messageCopy = message;
    QBuffer buffer(&messageCopy);
    buffer.open(QIODevice::ReadOnly);
    QDataStream stream(&buffer);
    QString methodCall;
    stream >> methodCall;
    // qDebug() << "Method:" << methodCall;

#if defined(Q_OS_MACOS)
    if (methodCall == QStringLiteral("notifySaved")) {
        QString path;
        stream >> path;
        if (stream.status() == QDataStream::Ok) {
            notifySaved(path);
        }
        return;
    }
#endif
    if (methodCall == QStringLiteral("attachPin")) {
        QPixmap capture;
        QRect geometry;
        readPin(stream, capture, geometry);
        // qDebug() << "Pixmap:" << capture;
        // qDebug() << "Geometry:" << geometry;
        if (!capture.isNull()) {
            FlameshotDaemon::instance()->attachPin(capture, geometry);
        } else {
            qWarning() << "Received \"attachPin\" from second instance, but "
                          "pixmap is empty!";
        }
    } else if (methodCall == QStringLiteral("attachScreenshotToClipboard")) {
        QPixmap capture;
        stream >> capture;
        // qDebug() << "Pixmap:" << capture;
        if (!capture.isNull()) {
            FlameshotDaemon::instance()->attachScreenshotToClipboard(capture);
        } else {
            qWarning() << "Received \"attachScreenshotToClipboard\" from "
                          "second instance, but pixmap is empty!";
        }
    } else if (methodCall == (QStringLiteral("attachTextToClipboard"))) {
        QString text;
        QString notification;
        stream >> text >> notification;
        // qDebug() << "Text:" << text;
        // qDebug() << "Notification:" << notification;
        if (!text.isEmpty()) {
            FlameshotDaemon::instance()->attachTextToClipboard(text,
                                                               notification);
        } else {
            qWarning() << "Received \"attachTextToClipboard\" from second "
                          "instance, but text is empty!";
        }
    } else {
        qWarning() << "Received unknown message from second instance:"
                   << message;
    }
}
#endif

// STATIC ATTRIBUTES
FlameshotDaemon* FlameshotDaemon::m_instance = nullptr;
