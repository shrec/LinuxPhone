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
                             "FAKE_TOOL_GATE", "REVIVE_MARKET_COMMAND", "REVIVE_ANDROID_COMMAND"})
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
            QStringLiteral("Granted camera for x (takes effect at the next start)\nRequests: audio, files, contacts, location\n"
                           "Granted: audio, files\nNot available in the sandbox: location, contacts\n"),
            &requested, &granted, &unavailable));
        QCOMPARE(requested, (QStringList{QStringLiteral("audio"), QStringLiteral("files")}));
        QCOMPARE(granted, (QStringList{QStringLiteral("audio"), QStringLiteral("files")}));
        QCOMPARE(unavailable, (QStringList{QStringLiteral("contacts"), QStringLiteral("location")}));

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
};

QTEST_GUILESS_MAIN(TstMarketBackend)
#include "tst_marketbackend.moc"
