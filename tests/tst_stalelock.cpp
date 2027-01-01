// SPDX-License-Identifier: GPL-3.0-or-later

#include "utils/stalelock.h"

#include <QCoreApplication>
#include <QFile>
#include <QLockFile>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

static const auto APP_NAME = QStringLiteral("org.flameshot.Flameshot");
static const auto LOCK_NAME =
  QStringLiteral("kdsingleapp-user-2-org.flameshot.Flameshot.lock");

class TestStaleLock : public QObject
{
    Q_OBJECT

private slots:
    void init();

    void removesLeftoverWithOwnPid();
    void keepsLockInUse();
    void keepsOtherPid();
    void keepsOtherApp();

private:
    // A lock file as a killed instance with our PID leaves it behind
    void createLeftover(const QString& fileName, const QByteArray& pid);

    std::unique_ptr<QTemporaryDir> m_dir;
};

void TestStaleLock::init()
{
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
}

void TestStaleLock::createLeftover(const QString& fileName,
                                   const QByteArray& pid)
{
    const QString livePath = m_dir->filePath(QStringLiteral("live"));
    QLockFile live(livePath);
    QVERIFY(live.tryLock());

    QFile in(livePath);
    QVERIFY(in.open(QIODevice::ReadOnly));
    in.readLine(); // the PID
    QFile out(m_dir->filePath(fileName));
    QVERIFY(out.open(QIODevice::WriteOnly));
    out.write(pid + '\n' + in.readAll());
}

void TestStaleLock::removesLeftoverWithOwnPid()
{
    const auto ownPid = QByteArray::number(QCoreApplication::applicationPid());
    createLeftover(LOCK_NAME, ownPid);

    QLockFile lock(m_dir->filePath(LOCK_NAME));
    lock.setStaleLockTime(0);
    QVERIFY(!lock.tryLock());

    removeStaleInstanceLock(QDir(m_dir->path()), APP_NAME);
    QVERIFY(lock.tryLock());
}

void TestStaleLock::keepsLockInUse()
{
    QLockFile lock(m_dir->filePath(LOCK_NAME));
    QVERIFY(lock.tryLock());

    removeStaleInstanceLock(QDir(m_dir->path()), APP_NAME);
    QVERIFY(QFile::exists(m_dir->filePath(LOCK_NAME)));
}

void TestStaleLock::keepsOtherPid()
{
    const auto otherPid =
      QByteArray::number(QCoreApplication::applicationPid() + 1);
    createLeftover(LOCK_NAME, otherPid);

    removeStaleInstanceLock(QDir(m_dir->path()), APP_NAME);
    QVERIFY(QFile::exists(m_dir->filePath(LOCK_NAME)));
}

void TestStaleLock::keepsOtherApp()
{
    const auto other = QStringLiteral("kdsingleapp-user-2-other.lock");
    const auto ownPid = QByteArray::number(QCoreApplication::applicationPid());
    createLeftover(other, ownPid);

    removeStaleInstanceLock(QDir(m_dir->path()), APP_NAME);
    QVERIFY(QFile::exists(m_dir->filePath(other)));
}

QTEST_GUILESS_MAIN(TestStaleLock)
#include "tst_stalelock.moc"
