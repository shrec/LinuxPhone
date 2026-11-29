#include <QtTest>
#include <QTemporaryDir>
#include "backends.h"
#include "deviceprofile.h"

// Creates <root>/<name>/ with one file per key/value pair.
static void makeSupply(const QString &root, const QString &name, const QMap<QString, QByteArray> &files) {
    QVERIFY(QDir().mkpath(root + "/" + name));
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        QFile f(root + "/" + name + "/" + it.key());
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(it.value());
    }
}

static void writeFile(const QString &path, const QByteArray &data) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

class TstDeviceProfile : public QObject {
    Q_OBJECT
private slots:
    void parsesTheShippedMiA2Profile() {
        QString error = "stale";
        const DeviceProfile p = parseDeviceProfile("{\"battery\": {\"backend\": \"power_supply\", \"name\": \"qcom-battery\"}}", &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(p.batteryBackend, QString("power_supply"));
        QCOMPARE(p.batteryName, QString("qcom-battery"));
        QVERIFY(p.statsBackend.isEmpty());
    }
    void parsesEveryKey() {
        const DeviceProfile p = parseDeviceProfile(
            "{\"battery\": {\"backend\": \" power_supply \", \"name\": \"bat0\"}, \"stats\": {\"backend\": \"proc\"}, \"other\": 1}");
        QCOMPARE(p.batteryBackend, QString("power_supply"));
        QCOMPARE(p.batteryName, QString("bat0"));
        QCOMPARE(p.statsBackend, QString("proc"));
    }
    void emptyObjectMeansAutoDetect() {
        QString error;
        const DeviceProfile p = parseDeviceProfile("{}", &error);
        QVERIFY(error.isEmpty());
        QVERIFY(p == DeviceProfile());
    }
    void missingKeysStayEmpty() {
        const DeviceProfile p = parseDeviceProfile("{\"battery\": {\"name\": \"bat0\"}}");
        QVERIFY(p.batteryBackend.isEmpty());
        QCOMPARE(p.batteryName, QString("bat0"));
        QVERIFY(p.statsBackend.isEmpty());
    }
    void wrongTypesAreIgnored() {
        QString error;
        const DeviceProfile p = parseDeviceProfile(
            "{\"battery\": {\"backend\": 5, \"name\": [\"x\"]}, \"stats\": \"proc\"}", &error);
        QVERIFY(error.isEmpty());
        QVERIFY(p == DeviceProfile());
        QVERIFY(parseDeviceProfile("{\"battery\": \"qcom-battery\"}") == DeviceProfile());
    }
    void badInputGivesAnEmptyProfileAndAnError_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("blank") << QByteArray("  \n");
        QTest::newRow("truncated") << QByteArray("{\"battery\": ");
        QTest::newRow("array") << QByteArray("[1, 2]");
        QTest::newRow("scalar") << QByteArray("42");
        QTest::newRow("garbage") << QByteArray("not json");
    }
    void badInputGivesAnEmptyProfileAndAnError() {
        QFETCH(QByteArray, json);
        QString error;
        const DeviceProfile p = parseDeviceProfile(json, &error);
        QVERIFY(!error.isEmpty());
        QVERIFY(p == DeviceProfile());
    }
    void errorPointerIsOptional() {
        QVERIFY(parseDeviceProfile("nope") == DeviceProfile());
    }
    void loadingAMissingFileIsNotAnError() {
        QTemporaryDir dir;
        QString error = "stale";
        const DeviceProfile p = loadDeviceProfile(dir.filePath("device.json"), &error);
        QVERIFY(error.isEmpty());
        QVERIFY(p == DeviceProfile());
    }
    void loadsAFile() {
        QTemporaryDir dir;
        writeFile(dir.filePath("device.json"), "{\"battery\": {\"name\": \"qcom-battery\"}}");
        QString error;
        const DeviceProfile p = loadDeviceProfile(dir.filePath("device.json"), &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(p.batteryName, QString("qcom-battery"));
    }
    void aBrokenFileReportsAnError() {
        QTemporaryDir dir;
        writeFile(dir.filePath("device.json"), "{ broken");
        QString error;
        const DeviceProfile p = loadDeviceProfile(dir.filePath("device.json"), &error);
        QVERIFY(!error.isEmpty());
        QVERIFY(p == DeviceProfile());
    }
    void profilePathHonoursTheEnvironment() {
        qunsetenv("REVIVE_DEVICE_PROFILE");
        QCOMPARE(deviceProfilePath(), QString("/etc/revive/device.json"));
        qputenv("REVIVE_DEVICE_PROFILE", "/tmp/other.json");
        QCOMPARE(deviceProfilePath(), QString("/tmp/other.json"));
        qunsetenv("REVIVE_DEVICE_PROFILE");
    }

    // Backend selection from the profile.
    void noProfilePicksTheFirstBattery() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "a-battery", {{"type", "Battery\n"}, {"capacity", "10\n"}});
        makeSupply(dir.path(), "z-battery", {{"type", "Battery\n"}, {"capacity", "80\n"}});
        const std::unique_ptr<BatteryBackend> backend = createBatteryBackend(DeviceProfile(), dir.path());
        QCOMPARE(backend->id(), QString("power_supply"));
        QCOMPARE(backend->read().percent, 10);
    }
    void profileNamePicksThatSupply() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "pm660-charger", {{"type", "USB\n"}, {"online", "1\n"}});
        makeSupply(dir.path(), "a-battery", {{"type", "Battery\n"}, {"capacity", "10\n"}});
        makeSupply(dir.path(), "qcom-battery", {{"type", "Battery\n"}, {"capacity", "100\n"}, {"status", "Full\n"}});
        const DeviceProfile p = parseDeviceProfile("{\"battery\": {\"backend\": \"power_supply\", \"name\": \"qcom-battery\"}}");
        const std::unique_ptr<BatteryBackend> backend = createBatteryBackend(p, dir.path());
        const Battery b = backend->read();
        QCOMPARE(b.percent, 100);
        QVERIFY(b.full);
        QVERIFY(backend->chargerOnline());
    }
    void unknownNameFallsBackToTheFirstBattery() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", "42\n"}});
        DeviceProfile p;
        p.batteryName = "does-not-exist";
        QCOMPARE(createBatteryBackend(p, dir.path())->read().percent, 42);
    }
    void unknownBackendFallsBackToPowerSupply() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "bat", {{"type", "Battery\n"}, {"capacity", "42\n"}});
        DeviceProfile p;
        p.batteryBackend = "fuel-gauge-9000";
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("unknown battery backend"));
        const std::unique_ptr<BatteryBackend> backend = createBatteryBackend(p, dir.path());
        QCOMPARE(backend->id(), QString("power_supply"));
        QCOMPARE(backend->read().percent, 42);
    }
    void backendWithoutABatteryReportsUnknown() {
        QTemporaryDir dir;
        const std::unique_ptr<BatteryBackend> backend = createBatteryBackend(DeviceProfile(), dir.path());
        QCOMPARE(backend->read().percent, -1);
        QVERIFY(!backend->chargerOnline());
    }
    void procStatsBackendReadsStatAndMeminfo() {
        QTemporaryDir dir;
        writeFile(dir.filePath("stat"), "cpu 100 0 100 800 0 0 0 0 0 0\n");
        writeFile(dir.filePath("meminfo"), "MemTotal: 2048000 kB\nMemAvailable: 512000 kB\n");
        const std::unique_ptr<SystemStatsBackend> backend = createSystemStatsBackend(DeviceProfile(), dir.path());
        QCOMPARE(backend->id(), QString("proc"));
        const CpuTimes cpu = backend->readCpuTimes();
        QVERIFY(cpu.valid);
        QCOMPARE(cpu.total, quint64(1000));
        const MemInfo mem = backend->readMemInfo();
        QVERIFY(mem.valid);
        QCOMPARE(mem.usedPercent, 75);
    }
    void procStatsBackendWithoutFilesIsInvalid() {
        QTemporaryDir dir;
        const std::unique_ptr<SystemStatsBackend> backend = createSystemStatsBackend(DeviceProfile(), dir.path());
        QVERIFY(!backend->readCpuTimes().valid);
        QVERIFY(!backend->readMemInfo().valid);
    }
    void unknownStatsBackendFallsBackToProc() {
        QTemporaryDir dir;
        DeviceProfile p;
        p.statsBackend = "nope";
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("unknown stats backend"));
        QCOMPARE(createSystemStatsBackend(p, dir.path())->id(), QString("proc"));
    }
};

QTEST_MAIN(TstDeviceProfile)
#include "tst_deviceprofile.moc"
