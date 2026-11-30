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
    // ---- per core, swap, thermal ----
    void parsesPerCoreLines() {
        const QList<CpuCoreTimes> cores = parseCoreTimes("cpu  100 0 100 800 0 0 0 0 0 0\ncpu0 50 0 50 400 0 0 0 0 0 0\ncpu1 50 0 50 300 100 0 0\nintr 1\n");
        QCOMPARE(cores.size(), 2);
        QCOMPARE(cores.at(0).id, 0);
        QCOMPARE(cores.at(0).times.total, quint64(500));
        QCOMPARE(cores.at(0).times.idle, quint64(400));
        QCOMPARE(cores.at(1).id, 1);
        QCOMPARE(cores.at(1).times.total, quint64(500));
        QCOMPARE(cores.at(1).times.idle, quint64(400));  // idle + iowait
        QVERIFY(cores.at(1).times.valid);
    }
    void offlineCoresHaveNoLine() {
        const QList<CpuCoreTimes> cores = parseCoreTimes("cpu 3 0 3 3\ncpu0 1 1 1 1\ncpu2 2 2 2 2\n");
        QCOMPARE(cores.size(), 2);
        QCOMPARE(cores.at(0).id, 0);
        QCOMPARE(cores.at(1).id, 2);
    }
    void malformedCoreLinesAreSkipped() {
        const QList<CpuCoreTimes> cores = parseCoreTimes("cpu0 1 2 x 4\ncpux 1 2 3 4\ncpu-1 1 2 3 4\ncpu 1 2 3 4\ncpu1 1 2 3 4\ncpu3 1 2\n");
        QCOMPARE(cores.size(), 1);
        QCOMPARE(cores.at(0).id, 1);
        QVERIFY(parseCoreTimes(QByteArray()).isEmpty());
    }
    void tabsAndCarriageReturnsInCoreLines() {
        const QList<CpuCoreTimes> cores = parseCoreTimes("cpu0\t1  2\t3 4\r\n");
        QCOMPARE(cores.size(), 1);
        QCOMPARE(cores.at(0).times.total, quint64(10));
    }
    void coreBusyPercentsMatchCoresById() {
        auto core = [](int id, quint64 total, quint64 idle) {
            CpuCoreTimes c;
            c.id = id;
            c.times.total = total;
            c.times.idle = idle;
            c.times.valid = true;
            return c;
        };
        const QList<CpuCoreTimes> prev = {core(0, 1000, 800), core(1, 1000, 500)};
        const QList<CpuCoreTimes> cur = {core(0, 1200, 900), core(1, 1100, 500), core(3, 100, 50)};
        const QList<int> percents = coreBusyPercents(prev, cur);
        QCOMPARE(percents.size(), 3);
        QCOMPARE(percents.at(0), 50);
        QCOMPARE(percents.at(1), 100);
        QCOMPARE(percents.at(2), -1);  // no previous sample for core 3
        QCOMPARE(coreBusyPercents(QList<CpuCoreTimes>(), cur).at(0), -1);
        QVERIFY(coreBusyPercents(prev, QList<CpuCoreTimes>()).isEmpty());
    }
    void parsesAvailableAndSwap() {
        const MemInfo m = parseMeminfo("MemTotal: 2048000 kB\nMemAvailable: 512000 kB\nSwapTotal: 1048576 kB\nSwapFree: 524288 kB\n");
        QVERIFY(m.valid);
        QCOMPARE(m.availableMiB, 500);
        QCOMPARE(m.swapTotalKiB, qint64(1048576));
        QCOMPARE(m.swapFreeKiB, qint64(524288));
        QCOMPARE(m.swapTotalMiB, 1024);
        QCOMPARE(m.swapUsedMiB, 512);
    }
    void noSwapLinesMeansNoSwap() {
        const MemInfo m = parseMeminfo("MemTotal: 2048000 kB\nMemAvailable: 512000 kB\n");
        QVERIFY(m.valid);
        QCOMPARE(m.swapTotalMiB, 0);
        QCOMPARE(m.swapUsedMiB, 0);
    }
    void swapOffMeansZero() {
        const MemInfo m = parseMeminfo("MemTotal: 2048000 kB\nMemAvailable: 512000 kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n");
        QVERIFY(m.valid);
        QCOMPARE(m.swapTotalMiB, 0);
        QCOMPARE(m.swapUsedMiB, 0);
    }
    void brokenSwapLinesDoNotHideTheMemory() {
        const MemInfo broken = parseMeminfo("MemTotal: 2048000 kB\nMemAvailable: 512000 kB\nSwapTotal: lots kB\nSwapFree: 5 kB\n");
        QVERIFY(broken.valid);
        QCOMPARE(broken.usedPercent, 75);
        QCOMPARE(broken.swapTotalMiB, 0);
        const MemInfo inverted = parseMeminfo("MemTotal: 2048000 kB\nMemAvailable: 512000 kB\nSwapTotal: 100 kB\nSwapFree: 200 kB\n");
        QVERIFY(inverted.valid);
        QCOMPARE(inverted.swapTotalMiB, 0);
    }
    void parsesScaledNumbers() {
        QCOMPARE(parseScaledNumber("3700000\n", 1e-6), 3.7);
        QCOMPARE(parseScaledNumber("-1500\n", 0.001), -1.5);
        QCOMPARE(parseScaledNumber("  42  ", 1.0), 42.0);
        QVERIFY(qIsNaN(parseScaledNumber("", 1.0)));
        QVERIFY(qIsNaN(parseScaledNumber("x", 1.0)));
        QVERIFY(qIsNaN(parseScaledNumber("1 2", 1.0)));
        QVERIFY(qIsNaN(parseScaledNumber("nan", 1.0)));
        QVERIFY(qIsNaN(parseScaledNumber("inf", 1.0)));
    }
    void parsesThermalTemperatures() {
        QCOMPARE(parseThermalTempC("36500\n"), 36.5);
        QCOMPARE(parseThermalTempC("-5000\n"), -5.0);
        QCOMPARE(parseThermalTempC("0\n"), 0.0);
    }
    void unbelievableThermalTemperaturesAreNaN() {
        QVERIFY(qIsNaN(parseThermalTempC("")));
        QVERIFY(qIsNaN(parseThermalTempC("garbage")));
        QVERIFY(qIsNaN(parseThermalTempC("400000")));    // 400 degrees
        QVERIFY(qIsNaN(parseThermalTempC("-150000")));   // -150 degrees
    }
};

QTEST_MAIN(TstSysStats)
#include "tst_sysstats.moc"
