#include <QtTest>
#include "orientation.h"

class TstOrientation : public QObject {
    Q_OBJECT
private slots:
    void mapsTheOrientations_data() {
        QTest::addColumn<QString>("orientation");
        QTest::addColumn<int>("rotation");
        QTest::newRow("normal") << QString("normal") << 0;
        QTest::newRow("left-up") << QString("left-up") << 90;
        QTest::newRow("right-up") << QString("right-up") << 270;
    }
    void mapsTheOrientations() {
        QFETCH(QString, orientation);
        QFETCH(int, rotation);
        QCOMPARE(rotationForOrientation(orientation), rotation);
        QCOMPARE(rotationForOrientation(orientation, true), rotation);
    }
    void bottomUpIsIgnoredByDefault() {
        QCOMPARE(rotationForOrientation("bottom-up"), -1);
        QCOMPARE(rotationForOrientation("bottom-up", false), -1);
    }
    void bottomUpCanBeEnabled() {
        QCOMPARE(rotationForOrientation("bottom-up", true), 180);
    }
    void unknownNamesAreIgnored_data() {
        QTest::addColumn<QString>("orientation");
        QTest::newRow("empty") << QString("");
        QTest::newRow("blank") << QString("  ");
        QTest::newRow("undefined") << QString("undefined");
        QTest::newRow("garbage") << QString("sideways");
        QTest::newRow("wrong case") << QString("Normal");
    }
    void unknownNamesAreIgnored() {
        QFETCH(QString, orientation);
        QCOMPARE(rotationForOrientation(orientation), -1);
        QCOMPARE(rotationForOrientation(orientation, true), -1);
    }
    void surroundingWhitespaceIsIgnored() {
        QCOMPARE(rotationForOrientation(" left-up\n"), 90);
    }
    void rotationValidity() {
        QVERIFY(isValidRotation(0));
        QVERIFY(isValidRotation(90));
        QVERIFY(isValidRotation(180));
        QVERIFY(isValidRotation(270));
        QVERIFY(!isValidRotation(-1));
        QVERIFY(!isValidRotation(45));
        QVERIFY(!isValidRotation(360));
    }
    void transformNames() {
        QCOMPARE(transformForRotation(0), QString("normal"));
        QCOMPARE(transformForRotation(90), QString("90"));
        QCOMPARE(transformForRotation(180), QString("180"));
        QCOMPARE(transformForRotation(270), QString("270"));
        QCOMPARE(transformForRotation(-1), QString("normal"));
        QCOMPARE(transformForRotation(45), QString("normal"));
    }
    void orientationToTransform() {
        QCOMPARE(transformForRotation(rotationForOrientation("normal")), QString("normal"));
        QCOMPARE(transformForRotation(rotationForOrientation("left-up")), QString("90"));
        QCOMPARE(transformForRotation(rotationForOrientation("right-up")), QString("270"));
        QCOMPARE(transformForRotation(rotationForOrientation("bottom-up", true)), QString("180"));
    }
    void firstOutputOfWlrRandr() {
        const QString text = QString("DSI-1 \"Unknown Unknown (DSI-1)\"\n"
                                     "  Physical size: 68x136 mm\n"
                                     "  Enabled: yes\n"
                                     "  Transform: normal\n"
                                     "HDMI-A-1 \"Other\"\n"
                                     "  Enabled: no\n");
        QCOMPARE(firstWlrRandrOutput(text), QString("DSI-1"));
    }
    void firstOutputSkipsIndentedAndBlankLines() {
        QCOMPARE(firstWlrRandrOutput("\n  indented\nDP-2\n"), QString("DP-2"));
        QCOMPARE(firstWlrRandrOutput("DP-3"), QString("DP-3"));
    }
    void noOutput() {
        QCOMPARE(firstWlrRandrOutput(QString()), QString());
        QCOMPARE(firstWlrRandrOutput("  only indented\n"), QString());
    }
};

QTEST_MAIN(TstOrientation)
#include "tst_orientation.moc"
