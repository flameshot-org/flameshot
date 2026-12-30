#include <QQueue>
#include <QSystemTrayIcon>
#include <QTimer>

#pragma once

class QAction;

class TrayIcon : public QSystemTrayIcon
{
    Q_OBJECT
public:
    TrayIcon(QObject* parent = nullptr);
    virtual ~TrayIcon();

    void notify(const QString& title,
                const QString& text,
                const QIcon& icon,
                int timeout,
                const QString& path = {});
    bool hasPendingMessages() const { return !m_messages.isEmpty(); }

#if !defined(DISABLE_UPDATE_CHECKER)
    QAction* appUpdates();
#endif

signals:
    void saveNotificationFinished(const QString& clickedPath);

private:
    // messageClicked has no ID. Never replace the path for a visible message.
    struct Message
    {
        QString title;
        QString text;
        QIcon icon;
        int timeout;
        QString path;
    };
    QQueue<Message> m_messages;
    QTimer m_messageTimer;
    void showNextMessage();
    void finishMessage(bool clicked);

    void initTrayIcon();
    void initMenu();
    void initScreenMenu();
    void updateCaptureActionShortcut();
#if !defined(DISABLE_UPDATE_CHECKER)
    void updateCheckUpdatesMenuVisibility();
#endif

    void startGuiCapture();
    void startGuiCaptureOnScreen(int screenIndex);

    QMenu* m_menu;
    QMenu* m_screenMenu;
    QAction* m_captureAction;
    QAction* m_launcherAction;
    QAction* m_infoAction;
#if !defined(DISABLE_UPDATE_CHECKER)
    QAction* m_appUpdates;
#endif
};
