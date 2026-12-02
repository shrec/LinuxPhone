#include "marketbackend.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

#ifndef FAKE_PYTHON
#error "FAKE_PYTHON (the Python 3 interpreter) must be defined by CMake"
#endif
#ifndef FAKE_TOOL
#error "FAKE_TOOL (market/tests/fake-tool.py) must be defined by CMake"
#endif

static const QString kAuthor = QString(64, QLatin1Char('a'));
static const QString kApp = QStringLiteral("org.maps.viewer");

// The fake stands in for both revive-market and revive-android.
static QStringList fakeCommand() { return {QString::fromUtf8(FAKE_PYTHON), QString::fromUtf8(FAKE_TOOL)}; }

static bool waitFor(QSignalSpy &spy) { return !spy.isEmpty() || spy.wait(20000); }

// The environment variables that steer the fake and the backend; every test starts without them.
static void clearEnvironment()
{
    for (const char *name : {"FAKE_TOOL_MODE", "FAKE_TOOL_SCORE", "FAKE_TOOL_GRANTED", "FAKE_TOOL_INSTALLED",
                             "FAKE_TOOL_GATE", "FAKE_TOOL_TRUST_GATE", "FAKE_TOOL_KEY_FILE", "FAKE_TOOL_KEY_NEW_FAIL",
                             "FAKE_TOOL_TRUST_FILE", "REVIVE_MARKET_COMMAND", "REVIVE_ANDROID_COMMAND"})
        qunsetenv(name);
}

class TstMarketBackend : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> m_dir;

    // Every argv the fake saw, one entry per call.
    QList<QStringList> calls() const
    {
        QList<QStringList> out;
        QFile f(m_dir->filePath(QStringLiteral("argv.log")));
        if (!f.open(QIODevice::ReadOnly)) return out;
        const QList<QByteArray> lines = f.readAll().split('\n');
        for (const QByteArray &line : lines) {
            if (line.trimmed().isEmpty()) continue;
            QStringList argv;
            const QJsonArray a = QJsonDocument::fromJson(line.trimmed()).array();
            for (const QJsonValue &v : a) argv << v.toString();
            out << argv;
        }
        return out;
    }

    MarketBackend *makeBackend()
    {
        auto *b = new MarketBackend(this);
        b->setCommand(fakeCommand());
        b->setAndroidCommand(fakeCommand());
        return b;
    }

private slots:
    void init()
    {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(m_dir->isValid());
        clearEnvironment();
        qputenv("FAKE_TOOL_LOG", m_dir->filePath(QStringLiteral("argv.log")).toUtf8());
    }

    void cleanup()
    {
        qunsetenv("FAKE_TOOL_LOG");
        clearEnvironment();
    }

    void defaultCommands()
    {
        MarketBackend b;
        QCOMPARE(b.command(), QStringList{QStringLiteral("revive-market")});
        QCOMPARE(b.androidCommand(), QStringList{QStringLiteral("revive-android")});
        QVERIFY(!b.busy());
        QVERIFY(b.error().isEmpty());
    }

    void searchParsesAppsAndTrustedFlag()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::searchFinished);
        b->search(QString());
        QVERIFY(b->busy());
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(!b->busy());
        QVERIFY(b->error().isEmpty());

        QAbstractItemModel *m = b->apps();
        QCOMPARE(m->rowCount(), 2);
        const QModelIndex atlas = m->index(0, 0), pigeon = m->index(1, 0);
        QCOMPARE(m->data(atlas, MarketAppModel::NameRole).toString(), QStringLiteral("Atlas"));
        QCOMPARE(m->data(atlas, MarketAppModel::AppIdRole).toString(), kApp);
        QCOMPARE(m->data(atlas, MarketAppModel::SummaryRole).toString(), QStringLiteral("Offline maps and routes"));
        QVERIFY(m->data(atlas, MarketAppModel::NpubRole).toString().startsWith(QStringLiteral("npub1")));
        QCOMPARE(m->data(atlas, MarketAppModel::PubkeyRole).toString(), kAuthor);
        QCOMPARE(m->data(atlas, MarketAppModel::TrustedRole).toBool(), true);
        QCOMPARE(m->data(pigeon, MarketAppModel::NameRole).toString(), QStringLiteral("Pigeon"));
        QCOMPARE(m->data(pigeon, MarketAppModel::TrustedRole).toBool(), false);

        QList<QStringList> expected;
        expected << QStringList{QStringLiteral("search"), QStringLiteral("--json")};
        QCOMPARE(calls(), expected);
    }

    void searchTextIsPassedToTheTool()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::searchFinished);
        b->search(QStringLiteral("  pig "));
        QVERIFY(waitFor(done));
        QCOMPARE(b->apps()->rowCount(), 1);
        QCOMPARE(b->apps()->data(b->apps()->index(0, 0), MarketAppModel::NameRole).toString(),
                 QStringLiteral("Pigeon"));
        QList<QStringList> expected;
        expected << QStringList{QStringLiteral("search"), QStringLiteral("--json"), QStringLiteral("--"),
                                QStringLiteral("pig")};
        QCOMPARE(calls(), expected);
    }

    void appDetailWithScore()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy searched(b.get(), &MarketBackend::searchFinished);
        b->search(QString());
        QVERIFY(waitFor(searched));

        QSignalSpy done(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(b->error().isEmpty());

        const QVariantMap app = b->app();
        QCOMPARE(app.value(QStringLiteral("appId")).toString(), kApp);
        QCOMPARE(app.value(QStringLiteral("authorHex")).toString(), kAuthor);
        QCOMPARE(app.value(QStringLiteral("name")).toString(), QStringLiteral("Atlas"));
        QCOMPARE(app.value(QStringLiteral("version")).toString(), QStringLiteral("1.2.0"));
        QCOMPARE(app.value(QStringLiteral("size")).toLongLong(), 2048576LL);
        QCOMPARE(app.value(QStringLiteral("url")).toString(), QStringLiteral("https://example.invalid/atlas-1.2.0.apk"));
        QVERIFY(app.value(QStringLiteral("npub")).toString().startsWith(QStringLiteral("npub1")));  // from the search row
        QCOMPARE(app.value(QStringLiteral("hasScore")).toBool(), true);
        QCOMPARE(app.value(QStringLiteral("score")).toDouble(), 4.0);
        const QVariantMap trusted = app.value(QStringLiteral("trusted")).toMap();
        QCOMPARE(trusted.value(QStringLiteral("count")).toInt(), 2);
        QCOMPARE(trusted.value(QStringLiteral("mean")).toDouble(), 4.5);
        const QVariantMap second = app.value(QStringLiteral("second")).toMap();
        QCOMPARE(second.value(QStringLiteral("count")).toInt(), 1);
        QCOMPARE(second.value(QStringLiteral("mean")).toDouble(), 2.0);
        const QVariantMap others = app.value(QStringLiteral("others")).toMap();
        QCOMPARE(others.value(QStringLiteral("count")).toInt(), 5);
        QCOMPARE(others.value(QStringLiteral("mean")).toDouble(), 1.0);
        const QVariantList reviews = app.value(QStringLiteral("trustedReviews")).toList();
        QCOMPARE(reviews.size(), 2);
        QCOMPARE(reviews.at(0).toMap().value(QStringLiteral("rating")).toInt(), 4);
        QCOMPARE(reviews.at(0).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("solid"));
        QVERIFY(reviews.at(0).toMap().value(QStringLiteral("npub")).toString().startsWith(QStringLiteral("npub1")));
        QCOMPARE(reviews.at(1).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("great"));

        const QList<QStringList> c = calls();
        QCOMPARE(c.size(), 4);  // search, fetch, reviews, and the "is it installed" check
        QCOMPARE(c.at(1), (QStringList{QStringLiteral("fetch"), kApp, QStringLiteral("--author"), kAuthor,
                                       QStringLiteral("--json")}));
        QCOMPARE(c.at(2), (QStringList{QStringLiteral("reviews"), kApp, QStringLiteral("--author"), kAuthor,
                                       QStringLiteral("--json")}));
    }

    void appDetailWithoutScore()
    {
        qputenv("FAKE_TOOL_SCORE", "none");
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(b->error().isEmpty());

        const QVariantMap app = b->app();
        QCOMPARE(app.value(QStringLiteral("name")).toString(), QStringLiteral("Atlas"));
        QCOMPARE(app.value(QStringLiteral("hasScore")).toBool(), false);
        QVERIFY(app.contains(QStringLiteral("score")));
        QVERIFY(app.value(QStringLiteral("score")).isNull());
        QCOMPARE(app.value(QStringLiteral("trusted")).toMap().value(QStringLiteral("count")).toInt(), 0);
        QVERIFY(app.value(QStringLiteral("trusted")).toMap().value(QStringLiteral("mean")).isNull());
        QCOMPARE(app.value(QStringLiteral("trustedReviews")).toList().size(), 0);
    }

    void installSuccessStreamsTheLog()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy lines(b.get(), &MarketBackend::installLogChanged);
        QSignalSpy done(b.get(), &MarketBackend::installFinished);
        b->install(kApp, kAuthor);
        QVERIFY(b->installing());
        QVERIFY(!b->installed());
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(!b->installing());
        QVERIFY(b->installed());
        QVERIFY(b->error().isEmpty());

        const QStringList log = b->installLog().split(QLatin1Char('\n'));
        QCOMPARE(log.size(), 4);
        QVERIFY(log.at(0).startsWith(QStringLiteral("trust: ")));
        QVERIFY(log.at(1).startsWith(QStringLiteral("downloading ")));
        QVERIFY(log.at(2).startsWith(QStringLiteral("verified: ")));
        QCOMPARE(log.at(3), QStringLiteral("Installed org.maps.viewer (Atlas)"));
        QVERIFY(lines.size() >= 5);  // one for the reset, one per line

        // No grants at install: the permissions come afterwards.
        QList<QStringList> expected;
        expected << QStringList{QStringLiteral("install"), kApp, QStringLiteral("--author"), kAuthor};
        QCOMPARE(calls(), expected);
    }

    void installFailureReportsTheExitCode()
    {
        qputenv("FAKE_TOOL_MODE", "fail");
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::installFinished);
        b->install(kApp, kAuthor);
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), false);
        QVERIFY(!b->installing());
        QVERIFY(!b->installed());
        QVERIFY(b->installError().contains(QStringLiteral("exit code 3")));
        QVERIFY(b->error().isEmpty());  // the install failure has its own property
        QVERIFY(b->installLog().contains(QStringLiteral("downloading ")));  // what happened before it failed
        QVERIFY(b->installLog().contains(QStringLiteral("FAIL: sha256 differs")));
    }

    void installStateBelongsToTheInstalledApp()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QVERIFY(b->installAppId().isEmpty());
        QVERIFY(b->installPackage().isEmpty());
        QSignalSpy done(b.get(), &MarketBackend::installFinished);
        b->install(kApp, kAuthor);
        QCOMPARE(b->installAppId(), kApp);  // from the moment the install starts
        QCOMPARE(b->installPackage(), kApp);
        QVERIFY(waitFor(done));
        QCOMPARE(b->installAppId(), kApp);  // and after it has finished
        QCOMPARE(b->installPackage(), kApp);
        QVERIFY(b->installed());
    }

    void aRunningInstallKeepsItsAppWhenAnotherAppIsOpened()
    {
        const QString gate = m_dir->filePath(QStringLiteral("gate"));
        qputenv("FAKE_TOOL_GATE", gate.toUtf8());  // the install waits until this file exists
        qputenv("FAKE_TOOL_INSTALLED", "0");
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy finished(b.get(), &MarketBackend::installFinished);
        b->install(kApp, kAuthor);
        QVERIFY(b->installing());

        const QString other = QStringLiteral("com.chat.app");
        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(other, kAuthor);
        QVERIFY(waitFor(loaded));
        QCOMPARE(loaded.first().first().toBool(), true);
        QCOMPARE(b->app().value(QStringLiteral("appId")).toString(), other);
        // The install that is still running is Atlas's, so a page for the other app must not show it.
        QVERIFY(b->installing());
        QCOMPARE(b->installAppId(), kApp);
        QCOMPARE(b->installPackage(), kApp);
        QVERIFY(finished.isEmpty());
        QVERIFY(!b->appInstalled());  // FAKE_TOOL_INSTALLED=0: the other app is not installed

        QFile g(gate);
        QVERIFY(g.open(QIODevice::WriteOnly));
        g.close();
        QVERIFY(waitFor(finished));
        QCOMPARE(finished.first().first().toBool(), true);
        QCOMPARE(b->installAppId(), kApp);
        QVERIFY(b->installed());
    }

    void openingAnotherAppDropsTheInstallStateOfTheFinishedOne()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy finished(b.get(), &MarketBackend::installFinished);
        b->install(kApp, kAuthor);
        QVERIFY(waitFor(finished));
        QVERIFY(b->installed());
        QVERIFY(!b->installLog().isEmpty());

        qputenv("FAKE_TOOL_INSTALLED", "0");  // the other app is not installed
        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(QStringLiteral("com.chat.app"), kAuthor);
        QVERIFY(waitFor(loaded));
        QVERIFY(!b->installed());
        QVERIFY(b->installAppId().isEmpty());
        QVERIFY(b->installLog().isEmpty());
        QVERIFY(b->requestedGroups().isEmpty());
        QVERIFY(b->error().isEmpty());  // "not installed" is not an error
    }

    void loadAppFindsOutThatTheAppIsInstalled()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        // `revive-android permissions APP` exited 0: installed, with its permission switches ready.
        QVERIFY(b->installed());
        QVERIFY(!b->installing());
        QCOMPARE(b->installAppId(), kApp);
        QCOMPARE(b->installPackage(), kApp);
        QCOMPARE(b->requestedGroups(), (QStringList{QStringLiteral("network"), QStringLiteral("camera")}));
        QCOMPARE(b->grantedGroups(), QStringList{QStringLiteral("network")});
        QVERIFY(b->error().isEmpty());
        const QList<QStringList> c = calls();
        QCOMPARE(c.size(), 3);  // fetch, reviews, permissions
        QCOMPARE(c.at(2), (QStringList{QStringLiteral("permissions"), kApp}));
    }

    void loadAppFindsOutThatTheAppIsNotInstalled()
    {
        qputenv("FAKE_TOOL_INSTALLED", "0");  // revive-android permissions exits non-zero
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(!b->installed());
        QVERIFY(b->installAppId().isEmpty());
        QVERIFY(b->requestedGroups().isEmpty());
        QVERIFY(b->error().isEmpty());
        QVERIFY(!b->app().isEmpty());
    }

    void aLoadedInstalledAppIsInstalledWhileAnotherAppIsInstalling()
    {
        const QString gate = m_dir->filePath(QStringLiteral("gate"));
        qputenv("FAKE_TOOL_GATE", gate.toUtf8());  // the install waits until this file exists
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy finished(b.get(), &MarketBackend::installFinished);
        const QString other = QStringLiteral("com.chat.app");
        b->install(other, kAuthor);
        QVERIFY(b->installing());

        // Atlas is installed (FAKE_TOOL_INSTALLED is not "0"), and its page must know it although the install
        // that is running is Pigeon's.
        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(loaded));
        QCOMPARE(loaded.first().first().toBool(), true);
        QVERIFY(b->appInstalled());
        QCOMPARE(b->permissionsPackage(), kApp);
        QCOMPARE(b->requestedGroups(), (QStringList{QStringLiteral("network"), QStringLiteral("camera")}));
        // The install target is still Pigeon's, running.
        QVERIFY(b->installing());
        QVERIFY(!b->installed());
        QCOMPARE(b->installAppId(), other);
        QVERIFY(finished.isEmpty());
        QVERIFY(b->error().isEmpty());

        QFile g(gate);
        QVERIFY(g.open(QIODevice::WriteOnly));
        g.close();
        QVERIFY(waitFor(finished));
        QCOMPARE(finished.first().first().toBool(), true);
        QVERIFY(b->appInstalled());  // still about Atlas, the loaded app
        QCOMPARE(b->installAppId(), other);
    }

    void appInstalledFollowsTheInstallOfTheLoadedApp()
    {
        qputenv("FAKE_TOOL_INSTALLED", "0");
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(loaded));
        QVERIFY(!b->appInstalled());

        QSignalSpy finished(b.get(), &MarketBackend::installFinished);
        b->install(kApp, kAuthor);
        QVERIFY(!b->appInstalled());
        QVERIFY(waitFor(finished));
        QCOMPARE(finished.first().first().toBool(), true);
        QVERIFY(b->appInstalled());

        // Opening the app again asks revive-android, which now says it is not installed (still "0").
        QSignalSpy again(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(!b->appInstalled());  // reset at once, until the check has answered
        QVERIFY(waitFor(again));
        QVERIFY(!b->appInstalled());
    }

    void anInstallFailureStaysWithItsApp()
    {
        qputenv("FAKE_TOOL_MODE", "fail");
        qputenv("FAKE_TOOL_INSTALLED", "0");
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::installFinished);
        b->install(kApp, kAuthor);
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), false);
        QVERIFY(b->installError().contains(QStringLiteral("exit code 3")));
        QCOMPARE(b->installAppId(), kApp);  // a page shows the error only when this is its own app
        QVERIFY(b->error().isEmpty());      // and it is not the shared error that every page shows

        // Another app is opened: the failure of the first install is not its business.
        qunsetenv("FAKE_TOOL_MODE");
        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(QStringLiteral("com.chat.app"), kAuthor);
        QVERIFY(waitFor(loaded));
        QCOMPARE(loaded.first().first().toBool(), true);
        QVERIFY(b->installError().isEmpty());
        QVERIFY(b->installAppId().isEmpty());
        QVERIFY(b->error().isEmpty());

        // A new attempt clears the old failure.
        QSignalSpy second(b.get(), &MarketBackend::installFinished);
        b->install(kApp, kAuthor);
        QVERIFY(b->installError().isEmpty());
        QVERIFY(waitFor(second));
        QCOMPARE(second.first().first().toBool(), true);
        QVERIFY(b->installError().isEmpty());
    }

    void commandsCanComeFromTheEnvironment()
    {
        qputenv("REVIVE_MARKET_COMMAND", "\"/opt/my tools/python\" tool.py --x");
        qputenv("REVIVE_ANDROID_COMMAND", "android-tool");
        MarketBackend b;
        QCOMPARE(b.command(), (QStringList{QStringLiteral("/opt/my tools/python"), QStringLiteral("tool.py"),
                                           QStringLiteral("--x")}));
        QCOMPARE(b.androidCommand(), QStringList{QStringLiteral("android-tool")});
    }

    void permissionsAreParsed()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::permissionsFinished);
        b->permissions(kApp);
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(b->error().isEmpty());
        QCOMPARE(b->requestedGroups(), (QStringList{QStringLiteral("network"), QStringLiteral("camera")}));
        QCOMPARE(b->grantedGroups(), QStringList{QStringLiteral("network")});
        QCOMPARE(b->unavailableGroups(), QStringList{QStringLiteral("location")});
        QList<QStringList> expected;
        expected << QStringList{QStringLiteral("permissions"), kApp};
        QCOMPARE(calls(), expected);
    }

    void grantAndRevokeRunTheRightCommand()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy granted(b.get(), &MarketBackend::permissionsFinished);
        b->grant(kApp, QStringLiteral("camera"));
        QVERIFY(waitFor(granted));
        QCOMPARE(granted.first().first().toBool(), true);
        QCOMPARE(b->grantedGroups(), (QStringList{QStringLiteral("network"), QStringLiteral("camera")}));

        qputenv("FAKE_TOOL_GRANTED", "network,camera");
        QSignalSpy revoked(b.get(), &MarketBackend::permissionsFinished);
        b->revoke(kApp, QStringLiteral("network"));
        QVERIFY(waitFor(revoked));
        QCOMPARE(revoked.first().first().toBool(), true);
        QCOMPARE(b->grantedGroups(), QStringList{QStringLiteral("camera")});

        const QList<QStringList> c = calls();
        QCOMPARE(c.size(), 2);
        QCOMPARE(c.at(0), (QStringList{QStringLiteral("permissions"), kApp, QStringLiteral("grant"),
                                       QStringLiteral("camera")}));
        QCOMPARE(c.at(1), (QStringList{QStringLiteral("permissions"), kApp, QStringLiteral("revoke"),
                                       QStringLiteral("network")}));
    }

    void permissionTextParser()
    {
        QStringList requested, granted, unavailable;
        QVERIFY(MarketBackend::parsePermissions(
            QStringLiteral("Requests: nothing that needs a grant\nGranted: none\n"), &requested, &granted, &unavailable));
        QVERIFY(requested.isEmpty() && granted.isEmpty() && unavailable.isEmpty());

        QVERIFY(MarketBackend::parsePermissions(
            QStringLiteral("Granted camera for x (takes effect at the next start)\nRequests: microphone, files, contacts, location\n"
                           "Granted: microphone, files\nNot available in the sandbox: location, contacts\n"),
            &requested, &granted, &unavailable));
        QCOMPARE(requested, (QStringList{QStringLiteral("microphone"), QStringLiteral("files")}));
        QCOMPARE(granted, (QStringList{QStringLiteral("microphone"), QStringLiteral("files")}));
        QCOMPARE(unavailable, (QStringList{QStringLiteral("contacts"), QStringLiteral("location")}));

        // Output of an older revive-android: `audio` is the same thing as `microphone`.
        QVERIFY(MarketBackend::parsePermissions(
            QStringLiteral("Requests: audio, files\nGranted: audio\n"), &requested, &granted, &unavailable));
        QCOMPARE(requested, (QStringList{QStringLiteral("microphone"), QStringLiteral("files")}));
        QCOMPARE(granted, QStringList{QStringLiteral("microphone")});
        QVERIFY(unavailable.isEmpty());

        QVERIFY(!MarketBackend::parsePermissions(QStringLiteral("hello\n"), &requested, &granted, &unavailable));
    }

    void processFailureIsAnErrorState()
    {
        qputenv("FAKE_TOOL_MODE", "fail");
        std::unique_ptr<MarketBackend> b(makeBackend());

        QSignalSpy searched(b.get(), &MarketBackend::searchFinished);
        b->search(QString());
        QVERIFY(waitFor(searched));
        QCOMPARE(searched.first().first().toBool(), false);
        QVERIFY(b->error().contains(QStringLiteral("exit code 3")));
        QVERIFY(b->error().contains(QStringLiteral("simulated failure")));  // the tool's own words
        QCOMPARE(b->apps()->rowCount(), 0);
        QVERIFY(!b->busy());

        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(b->error().isEmpty());  // a new request clears the old error
        QVERIFY(waitFor(loaded));
        QCOMPARE(loaded.first().first().toBool(), false);
        QVERIFY(!b->error().isEmpty());
        QVERIFY(b->app().isEmpty());

        QSignalSpy perms(b.get(), &MarketBackend::permissionsFinished);
        b->permissions(kApp);
        QVERIFY(waitFor(perms));
        QCOMPARE(perms.first().first().toBool(), false);
        QVERIFY(!b->error().isEmpty());

        b->clearError();
        QVERIFY(b->error().isEmpty());
    }

    void badJsonIsAnErrorState()
    {
        qputenv("FAKE_TOOL_MODE", "badjson");
        std::unique_ptr<MarketBackend> b(makeBackend());

        QSignalSpy searched(b.get(), &MarketBackend::searchFinished);
        b->search(QString());
        QVERIFY(waitFor(searched));
        QCOMPARE(searched.first().first().toBool(), false);
        QVERIFY(!b->error().isEmpty());
        QCOMPARE(b->apps()->rowCount(), 0);

        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(loaded));
        QCOMPARE(loaded.first().first().toBool(), false);
        QVERIFY(!b->error().isEmpty());
        QVERIFY(b->app().isEmpty());

        QSignalSpy perms(b.get(), &MarketBackend::permissionsFinished);
        b->permissions(kApp);  // text that is not a permission list
        QVERIFY(waitFor(perms));
        QCOMPARE(perms.first().first().toBool(), false);
        QVERIFY(!b->error().isEmpty());
        QVERIFY(b->requestedGroups().isEmpty());
    }

    void missingProgramIsAnErrorState()
    {
        MarketBackend b;
        b.setCommand({QStringLiteral("this-program-does-not-exist-revive-market")});
        QSignalSpy searched(&b, &MarketBackend::searchFinished);
        b.search(QStringLiteral("x"));
        QVERIFY(waitFor(searched));
        QCOMPARE(searched.first().first().toBool(), false);
        QVERIFY(b.error().contains(QStringLiteral("Cannot run")));
        QVERIFY(!b.busy());

        b.setCommand({});
        QSignalSpy again(&b, &MarketBackend::searchFinished);
        b.search(QString());
        QVERIFY(waitFor(again));
        QCOMPARE(again.first().first().toBool(), false);
        QVERIFY(!b.error().isEmpty());
    }

    // No session bus or no sm.puri.OSK0 (the usual case on a dev machine and in CI): returns at once, no crash.
    void hideKeyboardWithoutBusOrService()
    {
        MarketBackend b;
        QElapsedTimer t;
        t.start();
        b.hideKeyboard();
        b.hideKeyboard();
        QVERIFY(t.elapsed() < 5000);
        QTest::qWait(50);  // let a pending call's error reply (if any) arrive
        QVERIFY(!b.busy());
        QVERIFY(b.error().isEmpty());
    }

    // ---------------------------------------------------------------- trust list

    void trustListIsParsed()
    {
        QString e;
        const QVariantList keys = MarketBackend::parseTrustList(
            QByteArrayLiteral("{\"keys\": [{\"npub\": \"npub1aaa\", \"hex\": \"aa\"},"
                              " {\"npub\": \"npub1bbb\", \"hex\": \"bb\", \"note\": \"a friend\"}], \"own\": null}"),
            &e);
        QVERIFY2(e.isEmpty(), qPrintable(e));
        QCOMPARE(keys.size(), 2);
        QCOMPARE(keys.at(0).toMap().value(QStringLiteral("npub")).toString(), QStringLiteral("npub1aaa"));
        QCOMPARE(keys.at(0).toMap().value(QStringLiteral("hex")).toString(), QStringLiteral("aa"));
        QCOMPARE(keys.at(0).toMap().value(QStringLiteral("note")).toString(), QString());  // no note: empty
        QCOMPARE(keys.at(1).toMap().value(QStringLiteral("note")).toString(), QStringLiteral("a friend"));

        QVERIFY(MarketBackend::parseTrustList(QByteArrayLiteral("{\"keys\": [], \"own\": null}"), &e).isEmpty());
        QVERIFY(e.isEmpty());  // an empty list is a list

        QVERIFY(MarketBackend::parseTrustList(QByteArrayLiteral("not json"), &e).isEmpty());
        QVERIFY(!e.isEmpty());
        e.clear();
        QVERIFY(MarketBackend::parseTrustList(QByteArrayLiteral("{\"keys\": [{}]}"), &e).isEmpty());
        QVERIFY(!e.isEmpty());
    }

    void trustListRunsTheCommand()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QVERIFY(b->trustKeys().isEmpty());
        QSignalSpy done(b.get(), &MarketBackend::trustListFinished);
        b->trustList();
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(b->error().isEmpty());
        QCOMPARE(b->trustKeys().size(), 1);  // the fixed key of the fake
        QVERIFY(b->trustKeys().at(0).toMap().value(QStringLiteral("npub")).toString().startsWith(QStringLiteral("npub1")));
        QList<QStringList> expected;
        expected << QStringList{QStringLiteral("trust"), QStringLiteral("list"), QStringLiteral("--json")};
        QCOMPARE(calls(), expected);
    }

    void trustAddAndRemoveRunTheRightCommands()
    {
        qputenv("FAKE_TOOL_TRUST_FILE", m_dir->filePath(QStringLiteral("trust")).toUtf8());  // starts empty
        const QString npub = QStringLiteral("npub1") + QString(58, QLatin1Char('q'));
        const QString hex = QString(64, QLatin1Char('c'));
        std::unique_ptr<MarketBackend> b(makeBackend());

        QSignalSpy added(b.get(), &MarketBackend::trustEditFinished);
        QSignalSpy listed(b.get(), &MarketBackend::trustListFinished);
        b->trustAdd(QLatin1Char(' ') + npub + QLatin1Char(' '));  // trimmed
        QVERIFY(waitFor(added));
        QCOMPARE(added.first().first().toBool(), true);
        QVERIFY(waitFor(listed));  // the list is reloaded after an edit
        QCOMPARE(b->trustKeys().size(), 1);
        QCOMPARE(b->trustKeys().at(0).toMap().value(QStringLiteral("npub")).toString(), npub);

        QSignalSpy addedHex(b.get(), &MarketBackend::trustEditFinished);
        QSignalSpy listedAgain(b.get(), &MarketBackend::trustListFinished);
        b->trustAdd(hex);
        QVERIFY(waitFor(addedHex));
        QVERIFY(waitFor(listedAgain));
        QCOMPARE(b->trustKeys().size(), 2);
        QCOMPARE(b->trustKeys().at(1).toMap().value(QStringLiteral("hex")).toString(), hex);

        QSignalSpy removed(b.get(), &MarketBackend::trustEditFinished);
        QSignalSpy listedLast(b.get(), &MarketBackend::trustListFinished);
        b->trustRemove(npub);
        QVERIFY(waitFor(removed));
        QCOMPARE(removed.first().first().toBool(), true);
        QVERIFY(waitFor(listedLast));
        QCOMPARE(b->trustKeys().size(), 1);
        QCOMPARE(b->trustKeys().at(0).toMap().value(QStringLiteral("hex")).toString(), hex);
        QVERIFY(b->error().isEmpty());

        const QStringList list{QStringLiteral("trust"), QStringLiteral("list"), QStringLiteral("--json")};
        QList<QStringList> expected;
        expected << QStringList{QStringLiteral("trust"), QStringLiteral("add"), npub} << list
                 << QStringList{QStringLiteral("trust"), QStringLiteral("add"), hex} << list
                 << QStringList{QStringLiteral("trust"), QStringLiteral("remove"), npub} << list;
        QCOMPARE(calls(), expected);
    }

    void trustEditErrorsAreReported()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());

        QSignalSpy empty(b.get(), &MarketBackend::trustEditFinished);
        b->trustAdd(QStringLiteral("   "));  // nothing to run
        QVERIFY(waitFor(empty));
        QCOMPARE(empty.first().first().toBool(), false);
        QVERIFY(!b->error().isEmpty());
        QVERIFY(calls().isEmpty());

        QSignalSpy bad(b.get(), &MarketBackend::trustEditFinished);
        b->trustAdd(QStringLiteral("not-a-key"));
        QVERIFY(b->error().isEmpty());  // a new edit clears the old error
        QVERIFY(waitFor(bad));
        QCOMPARE(bad.first().first().toBool(), false);
        QVERIFY(b->error().contains(QStringLiteral("exit code 1")));
        QVERIFY(b->error().contains(QStringLiteral("not an npub")));  // the tool's own words
        QCOMPARE(calls().size(), 1);  // no reload after a failure

        QSignalSpy absent(b.get(), &MarketBackend::trustEditFinished);
        b->trustRemove(QString(64, QLatin1Char('d')));
        QVERIFY(waitFor(absent));
        QCOMPARE(absent.first().first().toBool(), false);
        QVERIFY(b->error().contains(QStringLiteral("not in the trust list")));
    }

    void trustListFailureIsAnError()
    {
        qputenv("FAKE_TOOL_MODE", "fail");
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::trustListFinished);
        b->trustList();
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), false);
        QVERIFY(b->error().contains(QStringLiteral("exit code 3")));
        QVERIFY(b->trustKeys().isEmpty());

        qputenv("FAKE_TOOL_MODE", "badjson");
        QSignalSpy bad(b.get(), &MarketBackend::trustListFinished);
        b->trustList();
        QVERIFY(waitFor(bad));
        QCOMPARE(bad.first().first().toBool(), false);
        QVERIFY(!b->error().isEmpty());
    }

    // ---------------------------------------------------------------- key

    void keyShowSetsHasKey()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QVERIFY(!b->hasKey());
        QSignalSpy done(b.get(), &MarketBackend::keyChecked);
        b->checkKey();
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(b->hasKey());
        QVERIFY(b->ownNpub().startsWith(QStringLiteral("npub1")));
        QVERIFY(b->error().isEmpty());
        QList<QStringList> expected;
        expected << QStringList{QStringLiteral("key"), QStringLiteral("show"), QStringLiteral("--json")};
        QCOMPARE(calls(), expected);
    }

    void aMissingKeyIsReportedAndCanBeCreated()
    {
        qputenv("FAKE_TOOL_KEY_FILE", m_dir->filePath(QStringLiteral("key")).toUtf8());  // there is no key yet
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy checked(b.get(), &MarketBackend::keyChecked);
        b->checkKey();
        QVERIFY(waitFor(checked));
        QCOMPARE(checked.first().first().toBool(), false);
        QVERIFY(!b->hasKey());
        QVERIFY(b->error().isEmpty());  // no key is not an error of the page

        // The key is known to be missing: the review does not even start the tool, and says what to do.
        QSignalSpy sent(b.get(), &MarketBackend::reviewFinished);
        b->review(kApp, kAuthor, 5, QStringLiteral("nice"));
        QVERIFY(waitFor(sent));
        QCOMPARE(sent.first().first().toBool(), false);
        QVERIFY(!b->reviewing());
        QVERIFY(!b->reviewSent());
        QVERIFY(b->reviewError().contains(QStringLiteral("no key")));
        QVERIFY(b->reviewError().contains(QStringLiteral("Create one")));
        QCOMPARE(calls().size(), 1);  // only `key show`

        QSignalSpy created(b.get(), &MarketBackend::keyCreated);
        b->createKey();
        QVERIFY(waitFor(created));
        QCOMPARE(created.first().first().toBool(), true);
        QVERIFY(b->hasKey());
        QVERIFY(b->ownNpub().startsWith(QStringLiteral("npub1")));
        QVERIFY(b->reviewError().isEmpty());
        const QList<QStringList> c = calls();
        QCOMPARE(c.size(), 3);
        QCOMPARE(c.at(1), (QStringList{QStringLiteral("key"), QStringLiteral("new")}));  // never --force
        QCOMPARE(c.at(2), (QStringList{QStringLiteral("key"), QStringLiteral("show"), QStringLiteral("--json")}));

        QSignalSpy again(b.get(), &MarketBackend::reviewFinished);
        b->review(kApp, kAuthor, 5, QStringLiteral("nice"));
        QVERIFY(waitFor(again));
        QCOMPARE(again.first().first().toBool(), true);

        // A second `key new` is refused by the tool: the key is not replaced and the error is shown.
        QSignalSpy second(b.get(), &MarketBackend::keyCreated);
        b->createKey();
        QVERIFY(waitFor(second));
        QCOMPARE(second.first().first().toBool(), false);
        QVERIFY(b->keyError().contains(QStringLiteral("exists already")));
        QVERIFY(b->reviewError().isEmpty());  // the key has its own error, a review is not involved
        QVERIFY(b->hasKey());
    }

    // The error of `key new` is the key's, visible without any review, and a page that opens forgets it.
    void aFailedKeyCreationHasItsOwnError()
    {
        qputenv("FAKE_TOOL_KEY_FILE", m_dir->filePath(QStringLiteral("key")).toUtf8());
        qputenv("FAKE_TOOL_KEY_NEW_FAIL", "1");
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy errors(b.get(), &MarketBackend::keyErrorChanged);
        QSignalSpy created(b.get(), &MarketBackend::keyCreated);
        b->createKey();
        QVERIFY(waitFor(created));
        QCOMPARE(created.first().first().toBool(), false);
        QVERIFY(b->keyError().contains(QStringLiteral("cannot write the key file")));
        QVERIFY(b->keyError().contains(QStringLiteral("exit code 1")));
        QVERIFY(!errors.isEmpty());
        QVERIFY(!b->hasKey());
        QVERIFY(b->reviewError().isEmpty());
        QVERIFY(b->reviewAppId().isEmpty());  // no review was started, so no page shows a review error
        QVERIFY(b->error().isEmpty());
        QVERIFY(!b->busy());

        // Trying again clears the old error first; a page that opens (checkKey) forgets it too.
        qunsetenv("FAKE_TOOL_KEY_NEW_FAIL");
        QSignalSpy checked(b.get(), &MarketBackend::keyChecked);
        b->checkKey();
        QVERIFY(b->keyError().isEmpty());
        QVERIFY(waitFor(checked));
        QCOMPARE(checked.first().first().toBool(), false);

        QSignalSpy again(b.get(), &MarketBackend::keyCreated);
        b->createKey();
        QVERIFY(b->keyError().isEmpty());
        QVERIFY(waitFor(again));
        QCOMPARE(again.first().first().toBool(), true);
        QVERIFY(b->hasKey());
        QVERIFY(b->keyError().isEmpty());
    }

    // A key generation must never be killed by a page load (checkKey), nor started twice.
    void aKeyCreationSurvivesAKeyCheck()
    {
        qputenv("FAKE_TOOL_KEY_FILE", m_dir->filePath(QStringLiteral("key")).toUtf8());
        const QString gate = m_dir->filePath(QStringLiteral("gate"));
        qputenv("FAKE_TOOL_GATE", gate.toUtf8());  // `key new` waits until this file exists
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy created(b.get(), &MarketBackend::keyCreated);
        QSignalSpy checked(b.get(), &MarketBackend::keyChecked);
        b->createKey();
        QVERIFY(b->busy());
        QTRY_COMPARE_WITH_TIMEOUT(calls().size(), 1, 20000);  // `key new` is running (it waits for the gate)

        b->checkKey();   // a page opens meanwhile: it must not touch the running key creation
        b->createKey();  // and a second tap does not start a second one
        QTest::qWait(300);
        QCOMPARE(calls().size(), 1);
        QVERIFY(checked.isEmpty());
        QVERIFY(created.isEmpty());
        QVERIFY(b->busy());
        QVERIFY(!b->hasKey());

        QFile g(gate);
        QVERIFY(g.open(QIODevice::WriteOnly));
        g.close();
        QVERIFY(waitFor(created));
        QCOMPARE(created.first().first().toBool(), true);  // it was not killed
        QVERIFY(b->hasKey());
        QVERIFY(b->ownNpub().startsWith(QStringLiteral("npub1")));
        QVERIFY(b->keyError().isEmpty());
        QTest::qWait(100);
        QCOMPARE(created.size(), 1);  // once per run
        const QList<QStringList> c = calls();
        QCOMPARE(c.size(), 2);
        QCOMPARE(c.at(0), (QStringList{QStringLiteral("key"), QStringLiteral("new")}));
        QCOMPARE(c.at(1), (QStringList{QStringLiteral("key"), QStringLiteral("show"), QStringLiteral("--json")}));
        QVERIFY(!b->busy());

        // Once it is done, a check works again.
        QSignalSpy later(b.get(), &MarketBackend::keyChecked);
        b->checkKey();
        QVERIFY(waitFor(later));
        QCOMPARE(later.first().first().toBool(), true);
    }

    // ---------------------------------------------------------------- trust edits that overlap

    // A second edit while one runs is answered at once (a page must leave its busy state); the first one goes on.
    void aSecondTrustEditWhileOneRunsIsAnsweredAndRefused()
    {
        const QString gate = m_dir->filePath(QStringLiteral("trustgate"));
        qputenv("FAKE_TOOL_TRUST_FILE", m_dir->filePath(QStringLiteral("trust")).toUtf8());  // starts empty
        qputenv("FAKE_TOOL_TRUST_GATE", gate.toUtf8());  // `trust add|remove` waits until this file exists
        const QString first = QStringLiteral("npub1") + QString(58, QLatin1Char('q'));
        const QString second = QStringLiteral("npub1") + QString(58, QLatin1Char('w'));
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy finished(b.get(), &MarketBackend::trustEditFinished);
        b->trustAdd(first);
        QTRY_COMPARE_WITH_TIMEOUT(calls().size(), 1, 20000);  // the first edit runs and waits for the gate

        b->trustAdd(second);
        QCOMPARE(finished.size(), 1);  // answered synchronously, not silently dropped
        QCOMPARE(finished.at(0).at(0).toBool(), false);
        QVERIFY(finished.at(0).at(1).toString().contains(QStringLiteral("another change is still running")));
        QVERIFY(b->error().contains(QStringLiteral("another change is still running")));
        b->trustRemove(first);
        QCOMPARE(finished.size(), 2);
        QCOMPARE(finished.at(1).at(0).toBool(), false);
        QCOMPARE(calls().size(), 1);  // neither of them reached the tool

        QFile g(gate);
        QVERIFY(g.open(QIODevice::WriteOnly));
        g.close();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 3, 20000);  // the first edit is not lost
        QCOMPARE(finished.at(2).at(0).toBool(), true);
        QVERIFY(finished.at(2).at(1).toString().isEmpty());
        QVERIFY(b->error().isEmpty());  // the refusal is not left on screen after the edit that ran succeeded
        QTRY_COMPARE_WITH_TIMEOUT(b->trustKeys().size(), 1, 20000);
        QCOMPARE(b->trustKeys().at(0).toMap().value(QStringLiteral("npub")).toString(), first);
        QCOMPARE(calls().at(0), (QStringList{QStringLiteral("trust"), QStringLiteral("add"), first}));
    }

    // ---------------------------------------------------------------- reviews

    void reviewSuccessStreamsTheLines()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy lines(b.get(), &MarketBackend::reviewLogChanged);
        QSignalSpy done(b.get(), &MarketBackend::reviewFinished);
        b->review(kApp, kAuthor, 4, QStringLiteral("  solid work "));
        QVERIFY(b->reviewing());
        QCOMPARE(b->reviewAppId(), kApp);  // from the moment the review starts
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), true);
        QVERIFY(!b->reviewing());
        QVERIFY(b->reviewSent());
        QCOMPARE(b->reviewAppId(), kApp);
        QVERIFY(b->reviewError().isEmpty());
        QVERIFY(b->error().isEmpty());

        const QStringList log = b->reviewLog().split(QLatin1Char('\n'));
        QCOMPARE(log.size(), 2);
        QVERIFY(log.at(0).startsWith(QStringLiteral("review of org.maps.viewer")));
        QVERIFY(log.at(0).contains(QStringLiteral("(rating 4)")));
        QVERIFY(log.at(1).startsWith(QStringLiteral("published to ")));
        QVERIFY(lines.size() >= 2);  // one per line

        QList<QStringList> expected;
        expected << QStringList{QStringLiteral("review"), kApp, QStringLiteral("--author"), kAuthor,
                                QStringLiteral("--rating"), QStringLiteral("4"), QStringLiteral("--text"),
                                QStringLiteral("solid work")};
        QCOMPARE(calls(), expected);  // no app is loaded, so there are no reviews to reload
    }

    void reviewTextIsOptionalAndNeverAnOption()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy plain(b.get(), &MarketBackend::reviewFinished);
        b->review(kApp, kAuthor, 5, QStringLiteral("   "));
        QVERIFY(waitFor(plain));
        QCOMPARE(plain.first().first().toBool(), true);

        QSignalSpy dash(b.get(), &MarketBackend::reviewFinished);
        b->review(kApp, kAuthor, 1, QStringLiteral("-1 stars"));
        QVERIFY(waitFor(dash));
        QCOMPARE(dash.first().first().toBool(), true);

        const QList<QStringList> c = calls();
        QCOMPARE(c.size(), 2);
        QCOMPARE(c.at(0), (QStringList{QStringLiteral("review"), kApp, QStringLiteral("--author"), kAuthor,
                                       QStringLiteral("--rating"), QStringLiteral("5")}));  // no --text at all
        QCOMPARE(c.at(1), (QStringList{QStringLiteral("review"), kApp, QStringLiteral("--author"), kAuthor,
                                       QStringLiteral("--rating"), QStringLiteral("1"),
                                       QStringLiteral("--text=-1 stars")}));
        QVERIFY(b->reviewLog().contains(QStringLiteral("(rating 1)")));  // a new review starts a new log
        QVERIFY(!b->reviewLog().contains(QStringLiteral("(rating 5)")));
    }

    void reviewFailureReportsTheExitCodeAndKeepsTheLog()
    {
        qputenv("FAKE_TOOL_MODE", "fail");
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy done(b.get(), &MarketBackend::reviewFinished);
        b->review(kApp, kAuthor, 3, QStringLiteral("hm"));
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), false);
        QVERIFY(!b->reviewing());
        QVERIFY(!b->reviewSent());
        QVERIFY(b->reviewError().contains(QStringLiteral("exit code 1")));
        QVERIFY(b->reviewError().contains(QStringLiteral("no relay accepted")));
        QVERIFY(b->reviewLog().contains(QStringLiteral("review of ")));  // what happened before it failed
        QVERIFY(b->reviewLog().contains(QStringLiteral("FAIL: no relay accepted")));
        QVERIFY(b->error().isEmpty());  // the review failure has its own property
        QVERIFY(b->hasKey() == false);  // nobody asked for the key, and a failed review is not a missing key

        // Opening an app drops the failure of the review of another one.
        qunsetenv("FAKE_TOOL_MODE");
        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(loaded));
        QVERIFY(b->reviewError().isEmpty());
        QVERIFY(b->reviewAppId().isEmpty());
        QVERIFY(b->reviewLog().isEmpty());
    }

    void aReviewWithoutKnownKeyFindsOutThatTheKeyIsMissing()
    {
        qputenv("FAKE_TOOL_KEY_FILE", m_dir->filePath(QStringLiteral("key")).toUtf8());
        std::unique_ptr<MarketBackend> b(makeBackend());  // checkKey was not called: the tool is asked
        QSignalSpy done(b.get(), &MarketBackend::reviewFinished);
        b->review(kApp, kAuthor, 5, QString());
        QVERIFY(waitFor(done));
        QCOMPARE(done.first().first().toBool(), false);
        QVERIFY(b->reviewError().contains(QStringLiteral("no key")));
        QVERIFY(b->reviewError().contains(QStringLiteral("Create one")));
        QVERIFY(b->reviewLog().contains(QStringLiteral("no key at")));
        QVERIFY(!b->hasKey());
        QCOMPARE(calls().size(), 1);
        QCOMPARE(calls().first().first(), QStringLiteral("review"));
    }

    void aRatingOutsideOneToFiveIsNotSent()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        for (int rating : {0, 6, -1}) {
            QSignalSpy done(b.get(), &MarketBackend::reviewFinished);
            b->review(kApp, kAuthor, rating, QString());
            QVERIFY(waitFor(done));
            QCOMPARE(done.first().first().toBool(), false);
            QVERIFY(!b->reviewError().isEmpty());
        }
        QVERIFY(calls().isEmpty());
    }

    void reviewsOfTheLoadedAppAreReloadedAfterAReviewAndATrustChange()
    {
        std::unique_ptr<MarketBackend> b(makeBackend());
        QSignalSpy loaded(b.get(), &MarketBackend::appLoaded);
        b->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(loaded));
        QCOMPARE(calls().size(), 3);  // fetch, reviews, permissions
        const QVariantMap before = b->app();

        const QStringList reviews{QStringLiteral("reviews"), kApp, QStringLiteral("--author"), kAuthor,
                                  QStringLiteral("--json")};
        QSignalSpy changed(b.get(), &MarketBackend::appChanged);
        QSignalSpy sent(b.get(), &MarketBackend::reviewFinished);
        b->review(kApp, kAuthor, 5, QStringLiteral("great"));
        QVERIFY(waitFor(sent));
        QCOMPARE(sent.first().first().toBool(), true);
        QVERIFY(waitFor(changed));
        QList<QStringList> c = calls();
        QCOMPARE(c.size(), 5);  // + review, + reviews: no fetch, no install check
        QCOMPARE(c.at(4), reviews);
        // Everything else of the app is kept: the npub of the search row, the version, the score.
        QCOMPARE(b->app().value(QStringLiteral("name")), before.value(QStringLiteral("name")));
        QCOMPARE(b->app().value(QStringLiteral("version")), before.value(QStringLiteral("version")));
        QCOMPARE(b->app().value(QStringLiteral("score")), before.value(QStringLiteral("score")));
        QCOMPARE(b->app().value(QStringLiteral("trustedReviews")).toList().size(), 2);
        QVERIFY(b->appInstalled());  // the install state is not touched

        QSignalSpy changedAgain(b.get(), &MarketBackend::appChanged);
        QSignalSpy listed(b.get(), &MarketBackend::trustListFinished);
        b->trustAdd(QStringLiteral("npub1") + QString(58, QLatin1Char('z')));
        QVERIFY(waitFor(listed));
        QVERIFY(waitFor(changedAgain));  // the score depends on whom you trust
        c = calls();
        QCOMPARE(c.size(), 8);  // + trust add, + trust list, + reviews (the last two in any order)
        QCOMPARE(c.at(5), (QStringList{QStringLiteral("trust"), QStringLiteral("add"),
                                       QStringLiteral("npub1") + QString(58, QLatin1Char('z'))}));
        QVERIFY(c.mid(6).contains(reviews));
    }
};

QTEST_GUILESS_MAIN(TstMarketBackend)
#include "tst_marketbackend.moc"
