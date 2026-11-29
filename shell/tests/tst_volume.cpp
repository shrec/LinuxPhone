#include <QtTest>
#include "volume.h"

class TstVolume : public QObject {
    Q_OBJECT
private slots:
    void plainLevel() {
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume: 0.40")), 40);
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume: 0.40\n")), 40);
    }
    void fullLevel() {
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume: 1.00")), 100);
    }
    void aboveFullIsCapped() {
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume: 1.50")), 100);
    }
    void mutedStillReportsLevel() {
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume: 0.05 [MUTED]")), 5);
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume: 0.00 [MUTED]\n")), 0);
    }
    void garbage() {
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("garbage")), -1);
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume: abc")), -1);
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume:")), -1);
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Volume: -0.20")), -1);
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("Could not connect to PipeWire")), -1);
    }
    void empty() {
        QCOMPARE(volumePercentFromWpctl(QString()), -1);
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("")), -1);
        QCOMPARE(volumePercentFromWpctl(QStringLiteral("  \n")), -1);
    }
};

QTEST_MAIN(TstVolume)
#include "tst_volume.moc"
