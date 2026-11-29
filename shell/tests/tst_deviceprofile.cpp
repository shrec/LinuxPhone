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

    // Display, Power, Keys and Audio keys of the profile.
    void parsesTheDisplayPowerKeysAndAudioKeys() {
        const DeviceProfile p = parseDeviceProfile(
            "{\"display\": {\"backend\": \"logind\", \"backlight\": \" ae94000.dsi.0 \"}, \"power\": {\"backend\": \"logind\"},"
            " \"keys\": [\"gpio-keys\", \" pm8941_pwrkey \"], \"audio\": {\"backend\": \"wpctl\"}}");
        QCOMPARE(p.displayBackend, QString("logind"));
        QCOMPARE(p.displayBacklight, QString("ae94000.dsi.0"));
        QCOMPARE(p.powerBackend, QString("logind"));
        QCOMPARE(p.keysDevices, QStringList({"gpio-keys", "pm8941_pwrkey"}));
        QCOMPARE(p.audioBackend, QString("wpctl"));
    }
    void keysSkipsEntriesThatAreNotNames() {
        const DeviceProfile p = parseDeviceProfile("{\"keys\": [\"gpio-keys\", 5, \"\", null, [\"x\"], \"  \"]}");
        QCOMPARE(p.keysDevices, QStringList({"gpio-keys"}));
    }
    void displayPowerKeysAudioWrongTypesAreIgnored() {
        const DeviceProfile p = parseDeviceProfile(
            "{\"display\": \"ae94000\", \"power\": [1], \"keys\": \"gpio-keys\", \"audio\": {\"backend\": 3}}");
        QVERIFY(p == DeviceProfile());
    }
    void parsesTheWifiAndModemKeys() {
        const DeviceProfile p = parseDeviceProfile("{\"wifi\": {\"backend\": \" iwd \"}, \"modem\": {\"backend\": \"modemmanager\"}}");
        QCOMPARE(p.wifiBackend, QString("iwd"));
        QCOMPARE(p.modemBackend, QString("modemmanager"));
        QVERIFY(p != DeviceProfile());
    }
    void wifiAndModemWrongTypesAreIgnored() {
        const DeviceProfile p = parseDeviceProfile("{\"wifi\": \"iwd\", \"modem\": {\"backend\": 7}}");
        QVERIFY(p == DeviceProfile());
    }
    void parsesTheDisplayOutputAndOrientationKeys() {
        const DeviceProfile p = parseDeviceProfile(
            "{\"display\": {\"output\": \" DSI-1 \"}, \"orientation\": {\"backend\": \"iio-sensor-proxy\", \"bottom_up\": true}}");
        QCOMPARE(p.displayOutput, QString("DSI-1"));
        QCOMPARE(p.orientationBackend, QString("iio-sensor-proxy"));
        QVERIFY(p.orientationBottomUp);
        QVERIFY(p != DeviceProfile());
    }
    void orientationDefaultsIgnoreBottomUp() {
        const DeviceProfile p = parseDeviceProfile("{\"orientation\": {\"backend\": \"iio-sensor-proxy\"}}");
        QVERIFY(!p.orientationBottomUp);
        QVERIFY(p.displayOutput.isEmpty());
        QVERIFY(!DeviceProfile().orientationBottomUp);
    }
    void orientationAndOutputWrongTypesAreIgnored() {
        const DeviceProfile p = parseDeviceProfile(
            "{\"display\": {\"output\": 3}, \"orientation\": {\"backend\": [1], \"bottom_up\": \"yes\"}}");
        QVERIFY(p == DeviceProfile());
        QVERIFY(parseDeviceProfile("{\"orientation\": \"iio-sensor-proxy\"}") == DeviceProfile());
    }
    void parsesTheAmbientLightKey() {
        const DeviceProfile p = parseDeviceProfile("{\"ambientLight\": {\"backend\": \" iio-sensor-proxy \"}}");
        QCOMPARE(p.ambientLightBackend, QString("iio-sensor-proxy"));
        QVERIFY(p != DeviceProfile());
        QVERIFY(DeviceProfile().ambientLightBackend.isEmpty());
    }
    void ambientLightWrongTypesAreIgnored() {
        QVERIFY(parseDeviceProfile("{\"ambientLight\": {\"backend\": 3}}") == DeviceProfile());
        QVERIFY(parseDeviceProfile("{\"ambientLight\": \"iio-sensor-proxy\"}") == DeviceProfile());
    }

    // Backlight discovery with a temp directory standing in for /sys/class/backlight.
    void noBacklightGivesAnInvalidDevice() {
        QTemporaryDir dir;
        QVERIFY(!findBacklightDevice(dir.path()).isValid());
        QVERIFY(!findBacklightDevice(dir.path() + "/missing").isValid());
    }
    void firstUsableBacklightIsPickedInNameOrder() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "a-broken", {{"max_brightness", "zero\n"}});
        makeSupply(dir.path(), "b-panel", {{"max_brightness", "255\n"}, {"brightness", "100\n"}});
        makeSupply(dir.path(), "c-other", {{"max_brightness", "100\n"}});
        const BacklightDevice d = findBacklightDevice(dir.path());
        QVERIFY(d.isValid());
        QCOMPARE(d.name, QString("b-panel"));
        QCOMPARE(d.max, 255);
        QCOMPARE(readSysfsInt(d.dir + "/brightness"), 100);
    }
    void profileNamePicksThatBacklight() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "b-panel", {{"max_brightness", "255\n"}});
        makeSupply(dir.path(), "c-other", {{"max_brightness", "100\n"}});
        const BacklightDevice d = findBacklightDevice(dir.path(), "c-other");
        QCOMPARE(d.name, QString("c-other"));
        QCOMPARE(d.max, 100);
    }
    void unknownOrUnusableBacklightNameFallsBackToTheFirst() {
        QTemporaryDir dir;
        makeSupply(dir.path(), "b-panel", {{"max_brightness", "255\n"}});
        makeSupply(dir.path(), "c-other", {{"max_brightness", "0\n"}});
        QCOMPARE(findBacklightDevice(dir.path(), "does-not-exist").name, QString("b-panel"));
        QCOMPARE(findBacklightDevice(dir.path(), "c-other").name, QString("b-panel"));
    }
    void sysfsIntIsMinusOneWhenMissingOrMalformed() {
        QTemporaryDir dir;
        writeFile(dir.filePath("n"), "42\n");
        writeFile(dir.filePath("bad"), "forty-two\n");
        QCOMPARE(readSysfsInt(dir.filePath("n")), 42);
        QCOMPARE(readSysfsInt(dir.filePath("bad")), -1);
        QCOMPARE(readSysfsInt(dir.filePath("absent")), -1);
    }
};

QTEST_MAIN(TstDeviceProfile)
#include "tst_deviceprofile.moc"
