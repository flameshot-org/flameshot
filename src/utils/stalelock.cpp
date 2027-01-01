// SPDX-License-Identifier: GPL-3.0-or-later

#include "stalelock.h"

#include <QCoreApplication>
#include <QLockFile>
#include <QSysInfo>

void removeStaleInstanceLock(const QDir& dir, const QString& appName)
{
    // The library puts the user name and session ID between these two
    const QString pattern = QStringLiteral("kdsingleapp-*%1.lock").arg(appName);

    for (const QString& fileName : dir.entryList({ pattern }, QDir::Files)) {
        QLockFile lock(dir.filePath(fileName));
        qint64 pid = 0;
        QString hostname;
        if (lock.getLockInfo(&pid, &hostname, nullptr) &&
            pid == QCoreApplication::applicationPid() &&
            hostname == QSysInfo::machineHostName()) {
            // Fails if an instance in another sandbox still holds the lock
            lock.removeStaleLockFile();
        }
    }
}
