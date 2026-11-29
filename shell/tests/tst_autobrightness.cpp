#include <QtTest>
#include <cmath>
#include <limits>
#include "autobrightness.h"

class TstAutoBrightness : public QObject {
    Q_OBJECT
private slots:
    void anchorPoints_data() {
        QTest::addColumn<double>("lux");
        QTest::addColumn<int>("percent");
        QTest::newRow("dark") << 0.0 << 5;
        QTest::newRow("10 lux") << 10.0 << 20;
        QTest::newRow("100 lux") << 100.0 << 45;
        QTest::newRow("1000 lux") << 1000.0 << 80;
        QTest::newRow("10000 lux") << 10000.0 << 100;
    }
    void anchorPoints() {
        QFETCH(double, lux);
        QFETCH(int, percent);
        QCOMPARE(brightnessForLux(lux), percent);
    }
    void brightDaylightIsFull() {
        QCOMPARE(brightnessForLux(10001.0), 100);
        QCOMPARE(brightnessForLux(100000.0), 100);
        QCOMPARE(brightnessForLux(1e9), 100);
        QCOMPARE(brightnessForLux(std::numeric_limits<double>::infinity()), 100);
    }
    void invalidReadingsCountAsDark() {
        QCOMPARE(brightnessForLux(-1.0), 5);
        QCOMPARE(brightnessForLux(-500.0), 5);
        QCOMPARE(brightnessForLux(std::numeric_limits<double>::quiet_NaN()), 5);
    }
    void betweenTheAnchors() {
        // A quarter of the way between two anchors in the log domain is a quarter of the way in percent
        // (values away from a rounding boundary).
        QCOMPARE(brightnessForLux(17.7828), 26);    // 10 -> 100 lux: 20 + 0.25 * 25 = 26.25
        QCOMPARE(brightnessForLux(177.828), 54);    // 100 -> 1000 lux: 45 + 0.25 * 35 = 53.75
        QCOMPARE(brightnessForLux(3162.28), 90);    // 1000 -> 10000 lux: halfway, 80 + 0.5 * 20
        // The indoor reading measured on the Mi A2 (40.5 lux) is a dim-room brightness.
        const int indoor = brightnessForLux(40.549492);
        QVERIFY(indoor > 20 && indoor < 45);
    }
    void monotonicAndClamped() {
        int previous = brightnessForLux(0.0);
        for (double lux = 0.0; lux <= 20000.0; lux += (lux < 100.0 ? 0.25 : 5.0)) {
            const int percent = brightnessForLux(lux);
            QVERIFY2(percent >= previous, qPrintable(QString("not monotonic at %1 lux").arg(lux)));
            QVERIFY(percent >= 1 && percent <= 100);
            previous = percent;
        }
        QCOMPARE(previous, 100);
    }
    void smoothingThreshold() {
        QCOMPARE(kAutoBrightnessThreshold, 5);
        QVERIFY(!shouldChangeBrightness(50, 50));
        QVERIFY(!shouldChangeBrightness(50, 53));
        QVERIFY(!shouldChangeBrightness(50, 47));
        QVERIFY(!shouldChangeBrightness(50, 55));  // exactly 5 points: leave it
        QVERIFY(!shouldChangeBrightness(50, 45));
        QVERIFY(shouldChangeBrightness(50, 56));
        QVERIFY(shouldChangeBrightness(50, 44));
        QVERIFY(shouldChangeBrightness(5, 100));
        QVERIFY(shouldChangeBrightness(100, 5));
    }
    void customThreshold() {
        QVERIFY(shouldChangeBrightness(50, 53, 2));
        QVERIFY(!shouldChangeBrightness(50, 52, 2));
        QVERIFY(shouldChangeBrightness(50, 51, 0));
        QVERIFY(!shouldChangeBrightness(50, 50, 0));
    }
    void aShortShadowStaysBelowTheThreshold() {
        // Indoors at 300 lux a hand that dims the sensor to 250 lux barely changes the target.
        QVERIFY(!shouldChangeBrightness(brightnessForLux(300.0), brightnessForLux(250.0)));
        // Covering the sensor completely does change it.
        QVERIFY(shouldChangeBrightness(brightnessForLux(300.0), brightnessForLux(0.0)));
    }
};

QTEST_MAIN(TstAutoBrightness)
#include "tst_autobrightness.moc"
