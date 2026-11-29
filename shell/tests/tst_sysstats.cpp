#include <QtTest>
#include "sysstats.h"

static CpuTimes times(quint64 total, quint64 idle) {
    CpuTimes t;
    t.total = total;
    t.idle = idle;
    t.valid = true;
    return t;
}

class TstSysStats : public QObject {
    Q_OBJECT
private slots:
    void parsesTheAggregateLine() {
        const CpuTimes t = parseCpuTimes("cpu  100 0 100 800 0 0 0 0 0 0\ncpu0 50 0 50 400 0 0 0 0 0 0\nintr 1\n");
        QVERIFY(t.valid);
        QCOMPARE(t.total, quint64(1000));
        QCOMPARE(t.idle, quint64(800));
    }
    void iowaitCountsAsIdle() {
        const CpuTimes t = parseCpuTimes("cpu 10 0 10 70 10 0 0 0\n");
        QVERIFY(t.valid);
        QCOMPARE(t.total, quint64(100));
        QCOMPARE(t.idle, quint64(80));
    }
    void irqSoftirqAndStealCountInTotal() {
        const CpuTimes t = parseCpuTimes("cpu 1 0 1 1 0 1 1 5\n");
        QVERIFY(t.valid);
        QCOMPARE(t.total, quint64(10));
        QCOMPARE(t.idle, quint64(1));
    }
    void fourFieldsAreEnough() {
        const CpuTimes t = parseCpuTimes("cpu 1 2 3 4\n");
        QVERIFY(t.valid);
        QCOMPARE(t.total, quint64(10));
        QCOMPARE(t.idle, quint64(4));
    }
    void fieldsPastTheEighthAreIgnored() {
        const CpuTimes t = parseCpuTimes("cpu 1 1 1 1 1 1 1 1 999 999\n");
        QVERIFY(t.valid);
        QCOMPARE(t.total, quint64(8));
    }
    void aggregateLineNeedNotBeFirst() {
        const CpuTimes t = parseCpuTimes("intr 5\ncpu 1 2 3 4\n");
        QVERIFY(t.valid);
        QCOMPARE(t.total, quint64(10));
    }
    void tabsAndCarriageReturnsAreTolerated() {
        const CpuTimes t = parseCpuTimes("cpu\t1  2\t3 4\r\n");
        QVERIFY(t.valid);
        QCOMPARE(t.total, quint64(10));
    }
    void malformedCpuInput_data() {
        QTest::addColumn<QByteArray>("input");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("no cpu line") << QByteArray("intr 1\nctxt 2\n");
        QTest::newRow("only per core lines") << QByteArray("cpu0 1 2 3 4\ncpu1 1 2 3 4\n");
        QTest::newRow("bare cpu") << QByteArray("cpu\n");
        QTest::newRow("too few fields") << QByteArray("cpu 1 2 3\n");
        QTest::newRow("text field") << QByteArray("cpu 1 2 x 4\n");
        QTest::newRow("negative field") << QByteArray("cpu 1 -2 3 4\n");
        QTest::newRow("garbage") << QByteArray("\x01\x02 not a stat file");
    }
    void malformedCpuInput() {
        QFETCH(QByteArray, input);
        QVERIFY(!parseCpuTimes(input).valid);
    }
    void busyPercent_data() {
        QTest::addColumn<quint64>("prevTotal");
        QTest::addColumn<quint64>("prevIdle");
        QTest::addColumn<quint64>("curTotal");
        QTest::addColumn<quint64>("curIdle");
        QTest::addColumn<int>("percent");
        QTest::newRow("half busy") << quint64(1000) << quint64(800) << quint64(1200) << quint64(900) << 50;
        QTest::newRow("all idle") << quint64(1000) << quint64(800) << quint64(1100) << quint64(900) << 0;
        QTest::newRow("all busy") << quint64(1000) << quint64(800) << quint64(1100) << quint64(800) << 100;
        QTest::newRow("rounds down") << quint64(0) << quint64(0) << quint64(3) << quint64(2) << 33;
        QTest::newRow("rounds up") << quint64(0) << quint64(0) << quint64(3) << quint64(1) << 67;
        QTest::newRow("no time passed") << quint64(1000) << quint64(800) << quint64(1000) << quint64(800) << -1;
        QTest::newRow("total went backwards") << quint64(1000) << quint64(800) << quint64(900) << quint64(800) << -1;
        QTest::newRow("idle went backwards") << quint64(1000) << quint64(800) << quint64(1100) << quint64(700) << -1;
        QTest::newRow("idle grew more than total") << quint64(1000) << quint64(800) << quint64(1100) << quint64(950) << -1;
    }
    void busyPercent() {
        QFETCH(quint64, prevTotal);
        QFETCH(quint64, prevIdle);
        QFETCH(quint64, curTotal);
        QFETCH(quint64, curIdle);
        QFETCH(int, percent);
        QCOMPARE(cpuBusyPercent(times(prevTotal, prevIdle), times(curTotal, curIdle)), percent);
    }
    void busyPercentNeedsTwoValidSamples() {
        CpuTimes none;
        QCOMPARE(cpuBusyPercent(none, times(100, 50)), -1);
        QCOMPARE(cpuBusyPercent(times(100, 50), none), -1);
        QCOMPARE(cpuBusyPercent(none, none), -1);
    }
    void parsesMeminfo() {
        const MemInfo m = parseMeminfo("MemTotal:        2048000 kB\nMemFree:          100000 kB\nMemAvailable:     512000 kB\nBuffers: 1 kB\n");
        QVERIFY(m.valid);
        QCOMPARE(m.totalKiB, qint64(2048000));
        QCOMPARE(m.availableKiB, qint64(512000));
        QCOMPARE(m.totalMiB, 2000);
        QCOMPARE(m.usedMiB, 1500);
        QCOMPARE(m.usedPercent, 75);
    }
    void meminfoRounds() {
        const MemInfo m = parseMeminfo("MemTotal: 1000 kB\nMemAvailable: 333 kB\n");
        QVERIFY(m.valid);
        QCOMPARE(m.usedPercent, 67);
        QCOMPARE(m.totalMiB, 1);
        QCOMPARE(m.usedMiB, 1);
    }
    void meminfoEverythingFreeAndEverythingUsed() {
        QCOMPARE(parseMeminfo("MemTotal: 1000 kB\nMemAvailable: 1000 kB\n").usedPercent, 0);
        QCOMPARE(parseMeminfo("MemTotal: 1000 kB\nMemAvailable: 0 kB\n").usedPercent, 100);
    }
    void meminfoToleratesCrLfAndMissingUnit() {
        const MemInfo m = parseMeminfo("MemTotal: 2048\r\nMemAvailable: 1024\r\n");
        QVERIFY(m.valid);
        QCOMPARE(m.usedPercent, 50);
    }
    void malformedMeminfo_data() {
        QTest::addColumn<QByteArray>("input");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("no colon") << QByteArray("MemTotal 100 kB\nMemAvailable 50 kB\n");
        QTest::newRow("missing available") << QByteArray("MemTotal: 100 kB\nMemFree: 50 kB\n");
        QTest::newRow("missing total") << QByteArray("MemAvailable: 100 kB\n");
        QTest::newRow("text value") << QByteArray("MemTotal: lots kB\nMemAvailable: 50 kB\n");
        QTest::newRow("empty value") << QByteArray("MemTotal:\nMemAvailable: 50 kB\n");
        QTest::newRow("wrong unit") << QByteArray("MemTotal: 100 MB\nMemAvailable: 50 kB\n");
        QTest::newRow("zero total") << QByteArray("MemTotal: 0 kB\nMemAvailable: 0 kB\n");
        QTest::newRow("negative available") << QByteArray("MemTotal: 100 kB\nMemAvailable: -5 kB\n");
        QTest::newRow("available above total") << QByteArray("MemTotal: 100 kB\nMemAvailable: 101 kB\n");
        QTest::newRow("extra token") << QByteArray("MemTotal: 100 kB extra\nMemAvailable: 50 kB\n");
    }
    void malformedMeminfo() {
        QFETCH(QByteArray, input);
        QVERIFY(!parseMeminfo(input).valid);
    }
};

QTEST_MAIN(TstSysStats)
#include "tst_sysstats.moc"
