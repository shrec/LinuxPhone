#include "androidapps.h"
#include <QSignalSpy>
#include <QtTest>
#include <initializer_list>

// QStringList from plain literals, to keep the expectations short.
static QStringList sl(std::initializer_list<const char *> items)
{
    QStringList out;
    for (const char *s : items) out << QString::fromLatin1(s);
    return out;
}

// The output of revive-android is built line by line, as the tool prints it (out_groups).
static QString lines(std::initializer_list<const char *> items)
{
    return sl(items).join(QLatin1Char('\n')) + QLatin1Char('\n');
}

class TstAndroidApps : public QObject {
    Q_OBJECT
private slots:
    void requestsWithNothingGranted()
    {
        const AndroidApps::Permissions p =
            AndroidApps::parsePermissions(lines({"Requests: network, camera", "Granted: none"}));
        QVERIFY(p.valid);
        QCOMPARE(p.requested, sl({"network", "camera"}));
        QVERIFY(p.granted.isEmpty());
        QVERIFY(p.unavailable.isEmpty());
    }

    void someGranted()
    {
        const AndroidApps::Permissions p = AndroidApps::parsePermissions(
            lines({"Requests: network, microphone, files", "Granted: network, files"}));
        QVERIFY(p.valid);
        QCOMPARE(p.requested, sl({"network", "microphone", "files"}));
        QCOMPARE(p.granted, sl({"network", "files"}));
        QVERIFY(p.unavailable.isEmpty());
    }

    void unavailableGroupsAreSeparate()
    {
        const AndroidApps::Permissions p = AndroidApps::parsePermissions(
            lines({"Requests: network, location, contacts", "Granted: network",
                   "Not available in the sandbox: location, contacts"}));
        QVERIFY(p.valid);
        QCOMPARE(p.requested, sl({"network"}));
        QCOMPARE(p.granted, sl({"network"}));
        QCOMPARE(p.unavailable, sl({"location", "contacts"}));  // each once, not once per line
    }

    void unavailableFromTheRequestsLineAlone()
    {
        const AndroidApps::Permissions p =
            AndroidApps::parsePermissions(lines({"Requests: location", "Granted: none"}));
        QVERIFY(p.valid);
        QVERIFY(p.requested.isEmpty());
        QCOMPARE(p.unavailable, sl({"location"}));
    }

    void nothingToGrant()
    {
        const AndroidApps::Permissions p = AndroidApps::parsePermissions(
            lines({"Requests: nothing that needs a grant", "Granted: none"}));
        QVERIFY(p.valid);  // an answer, only an empty one
        QVERIFY(p.requested.isEmpty());
        QVERIFY(p.granted.isEmpty());
        QVERIFY(p.unavailable.isEmpty());
    }

    void grantAndRevokePrintOneMoreLine()
    {
        const AndroidApps::Permissions p = AndroidApps::parsePermissions(
            lines({"Granted camera for com.example.app (takes effect at the next start)",
                   "Requests: network, camera", "Granted: camera"}));
        QVERIFY(p.valid);
        QCOMPARE(p.requested, sl({"network", "camera"}));
        QCOMPARE(p.granted, sl({"camera"}));
    }

    void oldAudioNameAndCrLf()
    {
        const AndroidApps::Permissions p = AndroidApps::parsePermissions(
            QStringLiteral("Requests: audio\r\nGranted: audio\r\n"));
        QVERIFY(p.valid);
        QCOMPARE(p.requested, sl({"microphone"}));
        QCOMPARE(p.granted, sl({"microphone"}));
    }

    void somethingElseIsNotAnAnswer()
    {
        QVERIFY(!AndroidApps::parsePermissions(QString()).valid);
        QVERIFY(!AndroidApps::parsePermissions(QStringLiteral("Traceback (most recent call last):\n")).valid);
    }

    void packageOfAnAppId_data()
    {
        QTest::addColumn<QString>("appId");
        QTest::addColumn<QString>("package");
        QTest::newRow("android") << "revive-android-com.example.app" << "com.example.app";
        QTest::newRow("underscore") << "revive-android-org.fdroid_x.app2" << "org.fdroid_x.app2";
        QTest::newRow("debian") << "org.gnome.Calculator" << "";
        QTest::newRow("prefix only") << "revive-android-" << "";
        QTest::newRow("not a package") << "revive-android--rf" << "";
        QTest::newRow("path") << "revive-android-../x" << "";
        QTest::newRow("space") << "revive-android-com.example app" << "";
        QTest::newRow("empty") << "" << "";
    }
    void packageOfAnAppId()
    {
        QFETCH(QString, appId);
        QFETCH(QString, package);
        QCOMPARE(AndroidApps::packageForAppId(appId), package);
    }

    void errorTextPrefersStderr()
    {
        QCOMPARE(AndroidApps::errorText(1, QStringLiteral("error: not installed\n"), QStringLiteral("out")),
                 QStringLiteral("error: not installed"));
        QCOMPARE(AndroidApps::errorText(1, QString(), QStringLiteral(" only stdout\n")), QStringLiteral("only stdout"));
        QVERIFY(AndroidApps::errorText(3, QString(), QString()).contains(QLatin1Char('3')));
    }

    void aProgramThatDoesNotStartIsAnErrorNotAHang()
    {
        AndroidApps apps;
        apps.setProgram(QStringLiteral("revive-android-does-not-exist"));
        QSignalSpy busy(&apps, &AndroidApps::busyChanged);
        apps.load(QStringLiteral("com.example.app"));
        // load() returns at once (the failure may even be reported before it does); never a wait
        QTRY_VERIFY_WITH_TIMEOUT(!apps.busy(), 5000);
        QVERIFY(!apps.error().isEmpty());
        QVERIFY(!apps.loaded());
        QCOMPARE(busy.count(), 2);  // on, then off
    }

    void anInvalidPackageIsRefusedBeforeRunning()
    {
        AndroidApps apps;
        apps.remove(QStringLiteral("--help"));
        QVERIFY(!apps.busy());
        QVERIFY(!apps.error().isEmpty());
        apps.clear();
        QVERIFY(apps.error().isEmpty());
        apps.grant(QStringLiteral("com.example.app"), QStringLiteral("location"));  // not grantable
        QVERIFY(!apps.busy());
        QVERIFY(!apps.error().isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstAndroidApps)
#include "tst_androidapps.moc"
