#include "systemnotification.h"
#include "core/flameshotdaemon.h"
#include "utils/abstractlogger.h"
#include "utils/confighandler.h"

#include <QApplication>
#include <QUrl>
#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#endif

// work-around for snap, which cannot install icons into
// the system folder, so instead the absolute path to the
// icon (saved somewhere in /snap/flameshot/...) is passed
#ifndef FLAMESHOT_ICON
#define FLAMESHOT_ICON "flameshot"
#endif

SystemNotification::SystemNotification(QObject* parent)
  : QObject(parent)
{}

void SystemNotification::sendMessage(const QString& text,
                                     const QString& savePath)
{
    sendMessage(text, tr("Flameshot Info"), savePath);
}

void SystemNotification::sendMessage(const QString& text,
                                     const QString& title,
                                     const QString& savePath,
                                     const int timeout)
{
    if (!ConfigHandler().showDesktopNotification()) {
        return;
    }

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if (!savePath.isEmpty() &&
        FlameshotDaemon::forwardSaveNotification(savePath)) {
        return;
    }
    QMetaObject::invokeMethod(
      qApp,
      [text, title, timeout, savePath]() {
          // The call is queued to avoid recursive static initialization of
          // Flameshot and ConfigHandler.
          if (auto* daemon = FlameshotDaemon::instance()) {
              daemon->sendTrayNotification(text, title, timeout, savePath);
          }
      },
      Qt::QueuedConnection);
#else
    auto bus = QDBusConnection::sessionBus();
    const QString service = QStringLiteral("org.freedesktop.Notifications");
    if (!bus.isConnected() || !bus.interface()->isServiceRegistered(service)) {
        AbstractLogger::warning(AbstractLogger::Stderr |
                                AbstractLogger::LogFile)
          << tr("No DBus System Notification service found");
        return;
    }

    QStringList actions;
    QVariantMap hints;
    if (!savePath.isEmpty()) {
        if (FlameshotDaemon::forwardSaveNotification(savePath)) {
            return;
        }
        if (FlameshotDaemon::instance()) {
            actions << QStringLiteral("default") << tr("Open image");
        }
        // Keep KDE drag-and-drop even when no daemon can handle a click.
        hints[QStringLiteral("x-kde-urls")] =
          QStringList{ QUrl::fromLocalFile(savePath).toString() };
    }

    // A raw async call avoids blocking on notification server introspection.
    auto message = QDBusMessage::createMethodCall(
      service,
      QStringLiteral("/org/freedesktop/Notifications"),
      service,
      QStringLiteral("Notify"));
    message << qAppName() << uint(0) << QStringLiteral(FLAMESHOT_ICON) << title
            << (savePath.isEmpty() ? text : text.toHtmlEscaped()) << actions
            << hints << timeout;
    auto call = bus.asyncCall(message);
    if (!actions.isEmpty()) {
        FlameshotDaemon::instance()->trackSaveNotification(call, savePath);
    }
#endif
}
