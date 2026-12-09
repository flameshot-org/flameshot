// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "screenshotsaver.h"
#include "core/flameshotdaemon.h"
#include "utils/abstractlogger.h"
#include "utils/confighandler.h"
#include "utils/desktopinfo.h"
#include "utils/filenamehandler.h"
#include "utils/globalvalues.h"

#include <QByteArray>
#include <QDebug>
#include <QImageWriter>
#include <QPixmap>
#include <QProcess>
#include <QTemporaryFile>

#if USE_WAYLAND_CLIPBOARD
#include <KSystemClipboard>
#endif

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QFileDialog>
#include <QGuiApplication>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>
#include <qimagewriter.h>
#include <qmimedatabase.h>
#if defined(Q_OS_MACOS)
#include "widgets/capture/capturewidget.h"
#include <QUtiMimeConverter>

namespace {
// Qt has no native pasteboard mapping for image/png or image/jpeg, so it
// publishes them under com.trolltech.anymime.*, which only Qt apps can read.
// This converter exposes the encoded bytes as public.png / public.jpeg.
class EncodedImageUtiConverter : public QUtiMimeConverter
{
public:
    QString utiForMime(const QString& mime) const override
    {
        if (mime == QLatin1String("image/png")) {
            return QStringLiteral("public.png");
        }
        if (mime == QLatin1String("image/jpeg")) {
            return QStringLiteral("public.jpeg");
        }
        return {};
    }

    QString mimeForUti(const QString& uti) const override
    {
        if (uti == QLatin1String("public.png")) {
            return QStringLiteral("image/png");
        }
        if (uti == QLatin1String("public.jpeg")) {
            return QStringLiteral("image/jpeg");
        }
        return {};
    }

    QList<QByteArray> convertFromMime(const QString& mime,
                                      const QVariant& data,
                                      const QString& uti) const override
    {
        if (!canConvert(mime, uti)) {
            return {};
        }
        return { data.toByteArray() };
    }

    QVariant convertToMime(const QString& mime,
                           const QList<QByteArray>& data,
                           const QString& uti) const override
    {
        if (!canConvert(mime, uti) || data.isEmpty()) {
            return {};
        }
        return data.first();
    }
};

// Converters must be created after QGuiApplication; the instance registers
// itself globally and lives for the rest of the process.
void ensureEncodedImageUtiConverter()
{
    static EncodedImageUtiConverter converter;
}
} // namespace
#endif

bool saveToFilesystem(const QPixmap& capture,
                      const QString& path,
                      const QString& messagePrefix)
{
    QString completePath = FileNameHandler().properScreenshotPath(
      path, ConfigHandler().saveAsFileExtension());
    QFile file{ completePath };
    bool okay = false;

    if (file.open(QIODevice::WriteOnly)) {
        QString saveExtension;
        saveExtension = QFileInfo(completePath).suffix().toLower();
        if (saveExtension == "jpg" || saveExtension == "jpeg") {
            okay = capture.save(&file, nullptr, ConfigHandler().jpegQuality());
        } else {
            okay = capture.save(&file);
        }

        QString saveMessage = messagePrefix;
        QString notificationPath = completePath;
        if (!saveMessage.isEmpty()) {
            saveMessage += " ";
        }

        if (okay) {
            saveMessage += QObject::tr("Capture saved as ") + completePath;
            AbstractLogger::info().attachNotificationPath(notificationPath)
              << saveMessage;
        } else {
            saveMessage +=
              QObject::tr("Error trying to save as ") + completePath;
            if (file.error() != QFile::NoError) {
                saveMessage += ": " + file.errorString();
            }
            notificationPath = "";
            AbstractLogger::error().attachNotificationPath(notificationPath)
              << saveMessage;
        }
    }
    return okay;
}

QString ShowSaveFileDialog(const QString& title, const QString& directory)
{
    QFileDialog dialog(nullptr, title, directory);
    dialog.setAcceptMode(QFileDialog::AcceptSave);

    // Build string list of supported image formats
    QStringList mimeTypeList;
    for (const auto& mimeType : QImageWriter::supportedMimeTypes()) {
        // image/heif has several aliases and they cause glitch in save dialog
        // It is necessary to keep the image/heif (otherwise HEIF plug-in from
        // kimageformats will not work) but the aliases could be filtered out.
        if (mimeType != "image/heic" && mimeType != "image/heic-sequence" &&
            mimeType != "image/heif-sequence") {
            mimeTypeList.append(mimeType);
        }
    }
    dialog.setMimeTypeFilters(mimeTypeList);

    QString suffix = ConfigHandler().saveAsFileExtension();
    if (suffix.isEmpty()) {
        suffix = "png";
    }
    QString defaultMimeType =
      QMimeDatabase().mimeTypeForFile("image." + suffix).name();
    dialog.selectMimeTypeFilter(defaultMimeType);
    dialog.setDefaultSuffix(suffix);
    // Follow the format picked in the file type dropdown: use its suffix
    // when the typed name has none, and swap the extension of a name that
    // already has one (the Qt dialog does this itself, GTK's does not).
    QObject::connect(&dialog,
                     &QFileDialog::filterSelected,
                     &dialog,
                     [&dialog](const QString&) {
                         QString newSuffix =
                           QMimeDatabase()
                             .mimeTypeForName(dialog.selectedMimeTypeFilter())
                             .preferredSuffix();
                         if (newSuffix.isEmpty()) {
                             return;
                         }
                         dialog.setDefaultSuffix(newSuffix);
                         QStringList files = dialog.selectedFiles();
                         if (files.isEmpty()) {
                             return;
                         }
                         QFileInfo info(files.constFirst());
                         QString oldSuffix = info.suffix().toLower();
                         if (oldSuffix != newSuffix &&
                             QImageWriter::supportedImageFormats().contains(
                               oldSuffix.toLatin1())) {
                             dialog.selectFile(info.dir().filePath(
                               info.completeBaseName() + "." + newSuffix));
                         }
                     });
    if (dialog.exec() == QDialog::Accepted) {
        return dialog.selectedFiles().constFirst();
    } else {
        return {};
    }
}

QString ShowGifSaveFileDialog(const QString& defaultFilePath)
{
    QFileDialog dialog(
      nullptr, QObject::tr("Save GIF animation"), defaultFilePath);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilter(QObject::tr("GIF animation (*.gif)"));
    dialog.setDefaultSuffix(QStringLiteral("gif"));

    if (dialog.exec() == QDialog::Accepted) {
        return dialog.selectedFiles().constFirst();
    }
    return {};
}

bool saveGifToFilesystem(const QString& tempFilePath, const QString& path)
{
    if (!QFileInfo::exists(tempFilePath)) {
        AbstractLogger::error() << QObject::tr("The recorded GIF is missing");
        return false;
    }

    const QString completePath =
      FileNameHandler().properScreenshotPath(path, QStringLiteral("gif"));
    bool okay = false;

    if (completePath == tempFilePath) {
        okay = true;
    } else if (QFile::rename(tempFilePath, completePath)) {
        okay = true;
    } else {
        QFile tempFile(tempFilePath);
        if (tempFile.copy(completePath)) {
            tempFile.remove();
            okay = true;
        }
    }

    if (okay) {
#if defined(Q_OS_UNIX)
        // QTemporaryFile creates the file with 0600 permissions; make the
        // saved GIF readable like a regular screenshot.
        QFile::setPermissions(completePath,
                              QFile::ReadOwner | QFile::WriteOwner |
                                QFile::ReadGroup | QFile::ReadOther);
#endif
        const QString pathNoFile =
          completePath.left(completePath.lastIndexOf(QLatin1Char('/')));
        ConfigHandler().setSavePath(pathNoFile);

        AbstractLogger::info().attachNotificationPath(completePath)
          << QObject::tr("GIF saved as ") + completePath;

        if (ConfigHandler().copyPathAfterSave()) {
            QString printablePath = completePath;
#ifdef Q_OS_WIN
            printablePath.replace('/', '\\');
#endif
            FlameshotDaemon::copyToClipboard(
              printablePath,
              QObject::tr("Path copied to clipboard as ") + printablePath);
        }
    } else {
        AbstractLogger::error()
          << QObject::tr("Error trying to save as ") + completePath;
    }
    return okay;
}

void saveToClipboardMime(const QPixmap& capture, const QString& imageType)
{
    QByteArray array;
    QBuffer buffer{ &array };
    QImageWriter imageWriter{ &buffer, imageType.toUpper().toUtf8() };
    if (imageType == "jpeg") {
        imageWriter.setQuality(ConfigHandler().jpegQuality());
    }
    imageWriter.write(capture.toImage());

    QPixmap formattedPixmap;
    bool isLoaded =
      formattedPixmap.loadFromData(reinterpret_cast<uchar*>(array.data()),
                                   array.size(),
                                   imageType.toUpper().toUtf8().constData());
    if (isLoaded) {

        auto* mimeData = new QMimeData();

#if defined(Q_OS_MACOS)
        // Publish the encoded bytes first (as public.png / public.jpeg) so
        // apps pick them over TIFF, then setImageData for a public.tiff
        // fallback that macOS can always access.
        ensureEncodedImageUtiConverter();
        mimeData->setData("image/" + imageType, array);
        mimeData->setImageData(formattedPixmap.toImage());
        QApplication::clipboard()->setMimeData(mimeData);
#elif defined(USE_WAYLAND_CLIPBOARD)
        if (QGuiApplication::platformName() == "wayland") {
            mimeData->setImageData(formattedPixmap.toImage());
            mimeData->setData(QStringLiteral("x-kde-force-image-copy"),
                              QByteArray());
            KSystemClipboard::instance()->setMimeData(mimeData,
                                                      QClipboard::Clipboard);
        } else {
            mimeData->setData("image/" + imageType, array);
            QApplication::clipboard()->setMimeData(mimeData);
        }
#else
        mimeData->setData("image/" + imageType, array);
        QApplication::clipboard()->setMimeData(mimeData);
#endif

    } else {
        AbstractLogger::error()
          << QObject::tr("Error while saving to clipboard");
    }
}

// If data is saved to the clipboard before the notification is sent via
// dbus, the application freezes.
void saveToClipboard(const QPixmap& capture)
{
    // If we are able to properly save the file, save the file and copy to
    // clipboard.
    if ((ConfigHandler().saveAfterCopy()) &&
        (!ConfigHandler().savePath().isEmpty())) {
        saveToFilesystem(capture,
                         ConfigHandler().savePath(),
                         QObject::tr("Capture saved to clipboard."));
    } else {
        AbstractLogger() << QObject::tr("Capture saved to clipboard.");
    }
#if defined(Q_OS_MACOS)
    // On macOS, setPixmap uses lazy clipboard which fails when the
    // process exits ("Cannot keep promise"). Always use serialized bytes.
    saveToClipboardMime(capture,
                        ConfigHandler().useJpgForClipboard() ? "jpeg" : "png");
#else
    if (ConfigHandler().useJpgForClipboard()) {
        saveToClipboardMime(capture, "jpeg");
    } else {
#if defined(Q_OS_UNIX)
        if (DesktopInfo().waylandDetected()) {
            saveToClipboardMime(capture, "png");
        } else {
            QApplication::clipboard()->setPixmap(capture);
        }
#else
        QApplication::clipboard()->setPixmap(capture);
#endif
    }
#endif
}

class ClipboardWatcherMimeData : public QMimeData
{
public:
    ClipboardWatcherMimeData(const QImage& img, QWidget* owner)
      : m_image(img)
      , m_owner(owner)
    {}

protected:
    QStringList formats() const override
    {
        return { QStringLiteral("image/png"),
                 QStringLiteral("application/x-qt-image") };
    }

    QVariant retrieveData(const QString& mimeType,
                          QMetaType type) const override
    {
        if (mimeType == QLatin1String("application/x-qt-image")) {
            notifyOwner();
            return QVariant::fromValue(m_image);
        }
        if (mimeType == QLatin1String("image/png")) {
            QByteArray ba;
            QBuffer buffer(&ba);
            buffer.open(QIODevice::WriteOnly);
            m_image.save(&buffer, "PNG");
            notifyOwner();
            return ba;
        }
        auto result = QMimeData::retrieveData(mimeType, type);
        if (result.isValid())
            notifyOwner();
        return result;
    }

private:
    void notifyOwner() const
    {
        if (m_notified || m_owner.isNull())
            return;
        m_notified = true;
        AbstractLogger::info() << QObject::tr("Capture saved to clipboard.");
        QPointer<QWidget> guard = m_owner;
        QTimer::singleShot(0, [guard]() {
            if (guard)
                guard->close();
        });
    }

    QImage m_image;
    mutable bool m_notified{ false };
    QPointer<QWidget> m_owner;
};

bool saveToClipboardGnomeWorkaround(const QPixmap& pixmap, QWidget* keepAlive)
{
    auto* mimeData = new ClipboardWatcherMimeData(pixmap.toImage(), keepAlive);
    QClipboard* clipboard = QGuiApplication::clipboard();
    clipboard->setMimeData(mimeData);

    keepAlive->hide();

    // Safety net: force close after 500ms if compositor never fetches
    QTimer::singleShot(500, keepAlive, [keepAlive]() {
        qWarning() << "GNOME workaround timed out, compositor did not request "
                      "clipboard data within 500ms. Force closing.";
        if (keepAlive)
            keepAlive->close();
    });

    return true;
}

bool saveToFilesystemGUI(const QPixmap& capture)
{
    bool okay = false;
    ConfigHandler config;
    QString defaultSavePath = ConfigHandler().savePath();
    if (defaultSavePath.isEmpty() || !QDir(defaultSavePath).exists() ||
        !QFileInfo(defaultSavePath).isWritable()) {
        defaultSavePath =
          QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    }
    QString savePath = FileNameHandler().properScreenshotPath(
      defaultSavePath, ConfigHandler().saveAsFileExtension());
#if defined(Q_OS_MACOS)
    for (QWidget* widget : qApp->topLevelWidgets()) {
        QString className(widget->metaObject()->className());
        if (0 ==
            className.compare(CaptureWidget::staticMetaObject.className())) {
            widget->showNormal();
            widget->hide();
            break;
        }
    }
#endif
    if (!config.savePathFixed()) {
        savePath = ShowSaveFileDialog(QObject::tr("Save screenshot"), savePath);
    }
    if (savePath == "") {
        return okay;
    }

    QFile file{ savePath };
    if (file.open(QIODevice::WriteOnly)) {
        QString saveExtension;
        saveExtension = QFileInfo(savePath).suffix().toLower();
        if (saveExtension == "jpg" || saveExtension == "jpeg") {
            okay = capture.save(&file, nullptr, ConfigHandler().jpegQuality());
        } else {
            okay = capture.save(&file);
        }

        if (okay) {
            // Don't use QDir::separator() here, as Qt internally always uses
            // '/'
            QString pathNoFile = savePath.left(savePath.lastIndexOf('/'));

            ConfigHandler().setSavePath(pathNoFile);

            QString msg = QObject::tr("Capture saved as ") + savePath;
            AbstractLogger().attachNotificationPath(savePath) << msg;

            if (config.copyPathAfterSave()) {
#ifdef Q_OS_WIN
                savePath.replace('/', '\\');
#endif
                FlameshotDaemon::copyToClipboard(
                  savePath,
                  QObject::tr("Path copied to clipboard as ") + savePath);
            }

        } else {
            QString msg = QObject::tr("Error trying to save as ") + savePath;

            if (file.error() != QFile::NoError) {
                msg += ": " + file.errorString();
            }

            QMessageBox saveErrBox(
              QMessageBox::Warning, QObject::tr("Save Error"), msg);
            saveErrBox.setWindowIcon(QIcon(GlobalValues::iconPath()));
            saveErrBox.exec();
        }
    }

    return okay;
}
