#include <QtTest>
#include "cellular.h"

class TstCellular : public QObject {
    Q_OBJECT
private slots:
    void signalPercentToBars_data() {
        QTest::addColumn<int>("percent");
        QTest::addColumn<int>("bars");
        QTest::newRow("unknown") << -1 << 0;
        QTest::newRow("very negative") << -50 << 0;
        QTest::newRow("zero") << 0 << 0;
        QTest::newRow("one") << 1 << 1;
        QTest::newRow("25") << 25 << 1;
        QTest::newRow("26") << 26 << 2;
        QTest::newRow("50") << 50 << 2;
        QTest::newRow("51") << 51 << 3;
        QTest::newRow("75") << 75 << 3;
        QTest::newRow("76") << 76 << 4;
        QTest::newRow("100") << 100 << 4;
        QTest::newRow("above 100") << 250 << 4;
    }
    void signalPercentToBars() {
        QFETCH(int, percent);
        QFETCH(int, bars);
        QCOMPARE(::signalPercentToBars(percent), bars);
    }
    void barsNeverDecreaseWithSignal() {
        int last = 0;
        for (int p = 0; p <= 100; ++p) {
            const int b = ::signalPercentToBars(p);
            QVERIFY(b >= last);
            QVERIFY(b <= 4);
            last = b;
        }
    }

    void stateNames_data() {
        QTest::addColumn<int>("mmState");
        QTest::addColumn<QString>("name");
        QTest::newRow("failed") << -1 << "failed";
        QTest::newRow("unknown") << 0 << "unknown";
        QTest::newRow("initializing") << 1 << "initializing";
        QTest::newRow("locked") << 2 << "locked";
        QTest::newRow("disabled") << 3 << "disabled";
        QTest::newRow("disabling") << 4 << "disabling";
        QTest::newRow("enabling") << 5 << "enabling";
        QTest::newRow("enabled") << 6 << "enabled";
        QTest::newRow("searching") << 7 << "searching";
        QTest::newRow("registered") << 8 << "registered";
        QTest::newRow("disconnecting") << 9 << "disconnecting";
        QTest::newRow("connecting") << 10 << "connecting";
        QTest::newRow("connected") << 11 << "connected";
        QTest::newRow("out of range") << 99 << "unknown";
        QTest::newRow("below range") << -7 << "unknown";
    }
    void stateNames() {
        QFETCH(int, mmState);
        QFETCH(QString, name);
        QCOMPARE(modemStateName(mmState), name);
    }

    void failedReasons() {
        QCOMPARE(modemFailedReasonName(0), QString());
        QCOMPARE(modemFailedReasonName(1), QString("unknown"));
        QCOMPARE(modemFailedReasonName(2), QString("sim-missing"));
        QCOMPARE(modemFailedReasonName(3), QString("sim-error"));
        QCOMPARE(modemFailedReasonName(42), QString("unknown"));
    }

    void registeredStates() {
        QVERIFY(modemStateRegistered("registered"));
        QVERIFY(modemStateRegistered("connecting"));
        QVERIFY(modemStateRegistered("connected"));
        QVERIFY(modemStateRegistered("disconnecting"));
        QVERIFY(!modemStateRegistered("failed"));
        QVERIFY(!modemStateRegistered("searching"));
        QVERIFY(!modemStateRegistered("enabled"));
        QVERIFY(!modemStateRegistered(QString()));
    }

    void accessTech_data() {
        QTest::addColumn<uint>("mask");
        QTest::addColumn<QString>("tech");
        QTest::addColumn<QString>("label");
        QTest::newRow("none") << 0u << "" << "";
        QTest::newRow("gsm") << (1u << 1) << "gsm" << "2G";
        QTest::newRow("gprs") << (1u << 3) << "gsm" << "2G";
        QTest::newRow("edge") << (1u << 4) << "gsm" << "2G";
        QTest::newRow("umts") << (1u << 5) << "umts" << "3G";
        QTest::newRow("hspa+") << (1u << 9) << "umts" << "3G";
        QTest::newRow("lte") << (1u << 14) << "lte" << "4G";
        QTest::newRow("lte-m") << (1u << 16) << "lte" << "4G";
        QTest::newRow("5g") << (1u << 15) << "5gnr" << "5G";
        QTest::newRow("lte beats umts and gsm") << ((1u << 14) | (1u << 5) | (1u << 1)) << "lte" << "4G";
        QTest::newRow("umts beats gsm") << ((1u << 9) | (1u << 4)) << "umts" << "3G";
        QTest::newRow("5g beats lte") << ((1u << 15) | (1u << 14)) << "5gnr" << "5G";
        QTest::newRow("only evdo is not mapped") << (1u << 12) << "" << "";
    }
    void accessTech() {
        QFETCH(uint, mask);
        QFETCH(QString, tech);
        QFETCH(QString, label);
        QCOMPARE(accessTechName(mask), tech);
        QCOMPARE(accessTechLabel(tech), label);
    }
    void unknownTechHasNoLabel() {
        QCOMPARE(accessTechLabel("wimax"), QString());
        QCOMPARE(accessTechLabel(QString()), QString());
    }
};

QTEST_MAIN(TstCellular)
#include "tst_cellular.moc"
