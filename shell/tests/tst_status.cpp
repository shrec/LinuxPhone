#include <QtTest>
#include <QTemporaryDir>
#include "status.h"

// Creates <root>/<name>/ with one file per key/value pair.
static void makeSupply(const QString &root, const QString &name, const QMap<QString, QByteArray> &files) {
    QVERIFY(QDir().mkpath(root + "/" + name));
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        QFile f(root + "/" + name + "/" + it.key());
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(it.value());
    }
}

class TstStatus : public QObject {
    Q_OBJECT
private slots:
    void readsChargingBattery() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "pm660-charger", {{"type", "USB\n"}, {"online", "1\n"}});
        makeSupply(dir.path(), "qcom-battery", {{"type", "Battery\n"}, {"capacity", "87\n"}, {"status", "Charging\n"}});
        const Battery b = readBattery(dir.path());
        QCOMPARE(b.percent, 87);
        QVERIFY(b.charging);
    }
    void fullIsNotCharging() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "pm660-charger", {{"type", "USB\n"}});
        makeSupply(dir.path(), "qcom-battery", {{"type", "Battery\n"}, {"capacity", "100\n"}, {"status", "Full\n"}});
        const Battery b = readBattery(dir.path());
        QCOMPARE(b.percent, 100);
        QVERIFY(!b.charging);
    }
    void dischargingIsNotCharging() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", "42\n"}, {"status", "Discharging\n"}});
        const Battery b = readBattery(dir.path());
        QCOMPARE(b.percent, 42);
        QVERIFY(!b.charging);
    }
    void noBatteryEntry() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "pm660-charger", {{"type", "USB\n"}, {"capacity", "55\n"}});
        const Battery b = readBattery(dir.path());
        QCOMPARE(b.percent, -1);
        QVERIFY(!b.charging);
    }
    void missingRoot() {
        QTemporaryDir dir;
        QCOMPARE(readBattery(dir.filePath("nope")).percent, -1);
    }
    void malformedCapacity_data() {
        QTest::addColumn<QByteArray>("capacity");
        QTest::newRow("text") << QByteArray("abc\n");
        QTest::newRow("empty") << QByteArray("");
        QTest::newRow("too high") << QByteArray("101\n");
        QTest::newRow("negative") << QByteArray("-3\n");
    }
    void malformedCapacity() {
        QFETCH(QByteArray, capacity);
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", capacity}, {"status", "Charging\n"}});
        const Battery b = readBattery(dir.path());
        QCOMPARE(b.percent, -1);
        QVERIFY(!b.charging);
    }
    void missingCapacityFile() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"status", "Charging\n"}});
        QCOMPARE(readBattery(dir.path()).percent, -1);
    }
    void readsFullPresentAndTemperature() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "pm660-charger", {{"type", "USB\n"}, {"online", "1\n"}});
        makeSupply(dir.path(), "qcom-battery",
                   {{"type", "Battery\n"}, {"capacity", "100\n"}, {"status", "Full\n"}, {"present", "1\n"},
                    {"temp", "365\n"}, {"voltage_now", "4352039\n"}});
        const Battery b = readBattery(dir.path());
        QCOMPARE(b.percent, 100);
        QVERIFY(b.full);
        QVERIFY(!b.charging);
        QVERIFY(b.present);
        QVERIFY(b.hasTemperature);
        QVERIFY(qAbs(b.temperatureC - 36.5) < 0.001);
    }
    void missingTempAndPresentFiles() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", "50\n"}, {"status", "Discharging\n"}});
        const Battery b = readBattery(dir.path());
        QCOMPARE(b.percent, 50);
        QVERIFY(!b.full);
        QVERIFY(b.present);  // no "present" file: assume inserted
        QVERIFY(!b.hasTemperature);
    }
    void presentZeroAndBadTemp() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", "50\n"}, {"present", "0\n"}, {"temp", "warm\n"}});
        const Battery b = readBattery(dir.path());
        QVERIFY(!b.present);
        QVERIFY(!b.hasTemperature);
    }
    void negativeTemperature() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", "50\n"}, {"temp", "-35\n"}});
        const Battery b = readBattery(dir.path());
        QVERIFY(b.hasTemperature);
        QVERIFY(qAbs(b.temperatureC + 3.5) < 0.001);
    }
    void namedSupplyWinsOverTheFirst() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "a-battery", {{"type", "Battery\n"}, {"capacity", "10\n"}});
        makeSupply(dir.path(), "z-battery", {{"type", "Battery\n"}, {"capacity", "80\n"}});
        QCOMPARE(readBattery(dir.path()).percent, 10);
        QCOMPARE(readBattery(dir.path(), "z-battery").percent, 80);
    }
    void unknownOrWrongTypeNameFallsBackToTheFirstBattery() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "charger", {{"type", "USB\n"}, {"capacity", "99\n"}});
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", "42\n"}});
        QCOMPARE(readBattery(dir.path(), "nope").percent, 42);
        QCOMPARE(readBattery(dir.path(), "charger").percent, 42);  // named but not a Battery
        QCOMPARE(readBattery(dir.path(), "../bat").percent, 42);   // never leaves the root
    }
    void chargerOnlineFollowsAnyExternalSupply() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", "42\n"}, {"online", "1\n"}});
        makeSupply(dir.path(), "usb", {{"type", "USB\n"}, {"online", "0\n"}});
        QVERIFY(!externalPowerOnline(dir.path()));  // a battery's own "online" does not count
        makeSupply(dir.path(), "usb", {{"type", "USB\n"}, {"online", "1\n"}});
        QVERIFY(externalPowerOnline(dir.path()));
    }
    void chargerOnlineWithoutSupplies() {
        QTemporaryDir dir;
        QVERIFY(!externalPowerOnline(dir.path()));
        QVERIFY(!externalPowerOnline(dir.filePath("nope")));
    }
    void signalBarsBoundaries_data() {
        QTest::addColumn<int>("dBm");
        QTest::addColumn<int>("bars");
        QTest::newRow("-55") << -55 << 4;
        QTest::newRow("-56") << -56 << 3;
        QTest::newRow("-66") << -66 << 3;
        QTest::newRow("-67") << -67 << 2;
        QTest::newRow("-77") << -77 << 2;
        QTest::newRow("-78") << -78 << 1;
        QTest::newRow("-88") << -88 << 1;
        QTest::newRow("-89") << -89 << 0;
    }
    void signalBarsBoundaries() {
        QFETCH(int, dBm);
        QFETCH(int, bars);
        QCOMPARE(signalBars(dBm), bars);
    }
};

QTEST_MAIN(TstStatus)
#include "tst_status.moc"
