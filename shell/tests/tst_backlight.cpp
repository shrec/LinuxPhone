#include <QtTest>
#include "backlight.h"

class TstBacklight : public QObject {
    Q_OBJECT
private slots:
    void zeroPercentIsFloor() {
        // 5% of 4095 is 204.75: rounded up so it is never below 5%.
        QCOMPARE(brightnessFromPercent(0, 4095), 205);
        QCOMPARE(brightnessFromPercent(0, 255), 13);
    }
    void belowFloorIsFloor() {
        QCOMPARE(brightnessFromPercent(3, 4095), brightnessFromPercent(0, 4095));
        QCOMPARE(brightnessFromPercent(-20, 4095), brightnessFromPercent(0, 4095));
    }
    void floorIsAtLeastOne() {
        QCOMPARE(brightnessFromPercent(0, 10), 1);
        QCOMPARE(brightnessFromPercent(0, 1), 1);
        QCOMPARE(brightnessFromPercent(100, 1), 1);
    }
    void fullPercentIsMax() {
        QCOMPARE(brightnessFromPercent(100, 4095), 4095);
        QCOMPARE(brightnessFromPercent(100, 255), 255);
        QCOMPARE(brightnessFromPercent(250, 255), 255);
    }
    void halfRoundsToNearest() {
        QCOMPARE(brightnessFromPercent(50, 4095), 2048);
        QCOMPARE(brightnessFromPercent(50, 255), 128);
    }
    void zeroMax() {
        QCOMPARE(brightnessFromPercent(50, 0), 0);
        QCOMPARE(brightnessFromPercent(0, 0), 0);
        QCOMPARE(brightnessFromPercent(100, -5), 0);
        QCOMPARE(percentFromBrightness(10, 0), 0);
        QCOMPARE(percentFromBrightness(0, 0), 0);
    }
    void percentFromBrightnessBasics() {
        QCOMPARE(percentFromBrightness(0, 4095), 0);
        QCOMPARE(percentFromBrightness(4095, 4095), 100);
        QCOMPARE(percentFromBrightness(2048, 4095), 50);
        QCOMPARE(percentFromBrightness(-7, 4095), 0);
        QCOMPARE(percentFromBrightness(9000, 4095), 100);
    }
    void roundTrip_data() {
        QTest::addColumn<int>("maxBrightness");
        QTest::newRow("4095") << 4095;
        QTest::newRow("255") << 255;
        QTest::newRow("1000") << 1000;
        QTest::newRow("100") << 100;
    }
    void roundTrip() {
        QFETCH(int, maxBrightness);
        for (int percent = 5; percent <= 100; ++percent) {
            const int raw = brightnessFromPercent(percent, maxBrightness);
            QVERIFY2(raw >= 1 && raw <= maxBrightness, qPrintable(QString::number(percent)));
            QCOMPARE(percentFromBrightness(raw, maxBrightness), percent);
        }
    }
    void neverBelowFloorAndMonotonic() {
        int previous = 0;
        for (int percent = 0; percent <= 100; ++percent) {
            const int raw = brightnessFromPercent(percent, 4095);
            QVERIFY(raw >= 205);
            QVERIFY(raw >= previous);
            previous = raw;
        }
    }
};

QTEST_MAIN(TstBacklight)
#include "tst_backlight.moc"
