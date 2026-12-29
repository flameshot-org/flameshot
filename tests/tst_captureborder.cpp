// SPDX-License-Identifier: GPL-3.0-or-later

#include "utils/captureborder.h"

#include <QTest>

class TestCaptureBorder : public QObject
{
    Q_OBJECT

private slots:
    void disabledOrEmpty();
    void translucentColorOnOpaqueCapture();
    void border_data();
    void border();
};

void TestCaptureBorder::disabledOrEmpty()
{
    QImage image(4, 3, QImage::Format_RGB32);
    image.fill(Qt::white);
    QCOMPARE(addCaptureBorder(image, 0, Qt::red), image);
    QVERIFY(addCaptureBorder(QImage(), 2, Qt::red).isNull());
}

void TestCaptureBorder::translucentColorOnOpaqueCapture()
{
    QImage image(3, 2, QImage::Format_RGB32);
    image.fill(Qt::white);
    const QColor color(255, 0, 0, 128);
    const QImage result = addCaptureBorder(image, 1, color);
    QCOMPARE(result.pixelColor(0, 0), color);
    QCOMPARE(result.pixelColor(1, 1), QColor(Qt::white));
}

void TestCaptureBorder::border_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<int>("width");
    QTest::addColumn<qreal>("dpr");

    QTest::newRow("one pixel") << QSize(1, 1) << 1 << qreal(1);
    QTest::newRow("fractional scaling") << QSize(7, 4) << 3 << qreal(1.5);
    QTest::newRow("high DPI") << QSize(6, 5) << 2 << qreal(2);
}

void TestCaptureBorder::border()
{
    QFETCH(QSize, size);
    QFETCH(int, width);
    QFETCH(qreal, dpr);

    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    image.setPixelColor(0, 0, Qt::white);
    image.setPixelColor(size.width() - 1, size.height() - 1, Qt::blue);
    image.setDevicePixelRatio(dpr);

    const QColor color(220, 40, 30);
    const QImage result = addCaptureBorder(image, width, color);
    QCOMPARE(result.size(), size + QSize(width * 2, width * 2));
    QCOMPARE(result.devicePixelRatio(), dpr);

    const QRect content(QPoint(width, width), size);
    QCOMPARE(result.copy(content), image);
    for (int y = 0; y < result.height(); ++y) {
        for (int x = 0; x < result.width(); ++x) {
            if (!content.contains(x, y)) {
                QCOMPARE(result.pixelColor(x, y), color);
            }
        }
    }
}

QTEST_APPLESS_MAIN(TestCaptureBorder)
#include "tst_captureborder.moc"
