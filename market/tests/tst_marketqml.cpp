// Loads the real QML module (Revive.Market) the way main.cpp does, offscreen, against the fake tool. It
// catches what the backend test cannot: a type that QML does not know (MarketBackend is not a type), a
// singleton that does not resolve, a binding that fails at run time.
#include "marketbackend.h"
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlError>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include <cstdio>
#include <cstdlib>
#include <memory>

#ifndef FAKE_PYTHON
#error "FAKE_PYTHON (the Python 3 interpreter) must be defined by CMake"
#endif
#ifndef FAKE_TOOL
#error "FAKE_TOOL (market/tests/fake-tool.py) must be defined by CMake"
#endif

static const QString kAuthor = QString(64, QLatin1Char('a'));
static const QString kApp = QStringLiteral("org.maps.viewer");
static const QString kOther = QStringLiteral("com.chat.app");

// "python" "fake-tool.py" as REVIVE_MARKET_COMMAND reads it: space separated, double quotes keep a space in one.
static QString fakeCommandLine()
{
    return QStringLiteral("\"%1\" \"%2\"")
        .arg(QDir::fromNativeSeparators(QString::fromUtf8(FAKE_PYTHON)),
             QDir::fromNativeSeparators(QString::fromUtf8(FAKE_TOOL)));
}

static bool waitFor(QSignalSpy &spy) { return !spy.isEmpty() || spy.wait(20000); }

class TstMarketQml : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QStringList m_warnings;  // every QML warning and error the engine reported

    QString warningText() const { return m_warnings.join(QLatin1Char('\n')); }

private slots:
    void init()
    {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(m_dir->isValid());
        qunsetenv("FAKE_TOOL_MODE");
        qunsetenv("FAKE_TOOL_SCORE");
        qunsetenv("FAKE_TOOL_INSTALLED");
        qunsetenv("FAKE_TOOL_GATE");
        qunsetenv("FAKE_TOOL_KEY_FILE");
        qunsetenv("FAKE_TOOL_TRUST_FILE");
        // The app takes its commands from these, which is how the first search of the page reaches the fake.
        qputenv("REVIVE_MARKET_COMMAND", fakeCommandLine().toUtf8());
        qputenv("REVIVE_ANDROID_COMMAND", fakeCommandLine().toUtf8());
        m_warnings.clear();
        m_engine.reset(new QQmlApplicationEngine);
        connect(m_engine.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError> &list) {
            for (const QQmlError &e : list) m_warnings << e.toString();
        });
    }

    void cleanup()
    {
        m_engine.reset();
        qunsetenv("REVIVE_MARKET_COMMAND");
        qunsetenv("REVIVE_ANDROID_COMMAND");
        qunsetenv("FAKE_TOOL_INSTALLED");
        qunsetenv("FAKE_TOOL_GATE");
        qunsetenv("FAKE_TOOL_KEY_FILE");
        qunsetenv("FAKE_TOOL_TRUST_FILE");
    }

    void mainLoadsAndTheFirstSearchHitsTheFake()
    {
        m_engine->loadFromModule("Revive.Market", "Main");
        QVERIFY2(!m_engine->rootObjects().isEmpty(), qPrintable(QStringLiteral("Main.qml did not load: ") + warningText()));
        QObject *root = m_engine->rootObjects().first();
        auto *backend = root->findChild<MarketBackend *>();
        QVERIFY2(backend, "Main.qml has no MarketBackend");
        QCOMPARE(backend->command().size(), 2);  // REVIVE_MARKET_COMMAND was honoured: python + fake-tool.py
        QCOMPARE(QDir::fromNativeSeparators(backend->command().at(1)), QDir::fromNativeSeparators(QString::fromUtf8(FAKE_TOOL)));

        // The search page asks for the first list as soon as it exists.
        QTRY_COMPARE_WITH_TIMEOUT(backend->apps()->rowCount(), 2, 20000);
        QTRY_VERIFY_WITH_TIMEOUT(!backend->busy(), 20000);
        QVERIFY(backend->error().isEmpty());
        QVERIFY2(m_warnings.isEmpty(), qPrintable(warningText()));
    }

    void appPageLoadsAndShowsOnlyItsOwnInstall()
    {
        m_engine->loadFromModule("Revive.Market", "Main");
        QVERIFY2(!m_engine->rootObjects().isEmpty(), qPrintable(QStringLiteral("Main.qml did not load: ") + warningText()));
        auto *backend = m_engine->rootObjects().first()->findChild<MarketBackend *>();
        QVERIFY(backend);
        QTRY_COMPARE_WITH_TIMEOUT(backend->apps()->rowCount(), 2, 20000);

        // The pages the stack would push, made here with a backend each can read.
        auto makePage = [&](const QString &appId) -> QObject * {
            QQmlComponent component(m_engine.get(), "Revive.Market", "AppPage");
            QObject *page = component.createWithInitialProperties(
                {{QStringLiteral("backend"), QVariant::fromValue(backend)},
                 {QStringLiteral("appId"), appId},
                 {QStringLiteral("pubkey"), kAuthor}});
            if (!page) qWarning() << component.errorString();
            return page;
        };
        std::unique_ptr<QObject> atlas(makePage(kApp));
        std::unique_ptr<QObject> pigeon(makePage(kOther));
        QVERIFY(atlas && pigeon);

        qputenv("FAKE_TOOL_INSTALLED", "0");  // Atlas is not installed yet: revive-android permissions fails
        QSignalSpy loaded(backend, &MarketBackend::appLoaded);
        backend->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(loaded));
        QCOMPARE(loaded.first().first().toBool(), true);
        QCOMPARE(atlas->property("loaded").toBool(), true);
        QCOMPARE(atlas->property("mine").toBool(), false);
        QCOMPARE(atlas->property("installedHere").toBool(), false);

        // Install Atlas and hold the install open: the page of another app must not show it.
        const QString gate = m_dir->filePath(QStringLiteral("gate"));
        qputenv("FAKE_TOOL_GATE", gate.toUtf8());
        QSignalSpy finished(backend, &MarketBackend::installFinished);
        QSignalSpy perms(backend, &MarketBackend::permissionsFinished);
        backend->install(kApp, kAuthor);
        QVERIFY(backend->installing());
        QCOMPARE(atlas->property("mine").toBool(), true);
        QCOMPARE(pigeon->property("mine").toBool(), false);
        QCOMPARE(pigeon->property("otherInstallRunning").toBool(), true);
        QCOMPARE(atlas->property("otherInstallRunning").toBool(), false);
        QVERIFY(perms.isEmpty());

        qunsetenv("FAKE_TOOL_INSTALLED");  // from now on the package is there
        QFile g(gate);
        QVERIFY(g.open(QIODevice::WriteOnly));
        g.close();
        QVERIFY(waitFor(finished));
        QCOMPARE(finished.first().first().toBool(), true);
        // The page of the installed app asks for the permissions of its own package; the other page does not.
        QVERIFY(waitFor(perms));
        QCOMPARE(perms.size(), 1);
        QCOMPARE(perms.first().first().toBool(), true);
        QCOMPARE(backend->requestedGroups(), (QStringList{QStringLiteral("network"), QStringLiteral("camera")}));
        QCOMPARE(atlas->property("mine").toBool(), true);
        QCOMPARE(pigeon->property("mine").toBool(), false);
        QCOMPARE(atlas->property("installedHere").toBool(), true);  // Install button off, switches on
        QCOMPARE(atlas->property("permissionsReady").toBool(), true);
        QCOMPARE(pigeon->property("installedHere").toBool(), false);
        QVERIFY(backend->error().isEmpty());
        QVERIFY2(m_warnings.isEmpty(), qPrintable(warningText()));
    }

    void appPageWithoutScoreLoads()
    {
        qputenv("FAKE_TOOL_SCORE", "none");
        m_engine->loadFromModule("Revive.Market", "Main");
        QVERIFY(!m_engine->rootObjects().isEmpty());
        auto *backend = m_engine->rootObjects().first()->findChild<MarketBackend *>();
        QVERIFY(backend);
        QQmlComponent component(m_engine.get(), "Revive.Market", "AppPage");
        std::unique_ptr<QObject> page(component.createWithInitialProperties(
            {{QStringLiteral("backend"), QVariant::fromValue(backend)}, {QStringLiteral("appId"), kApp}}));
        QVERIFY2(page, qPrintable(component.errorString()));
        QSignalSpy loaded(backend, &MarketBackend::appLoaded);
        backend->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(loaded));
        QCOMPARE(backend->app().value(QStringLiteral("hasScore")).toBool(), false);
        QCOMPARE(page->property("loaded").toBool(), true);
        QCOMPARE(page->property("appReady").toBool(), false);  // this page has no author (pubkey): nothing to review
        QVERIFY2(m_warnings.isEmpty(), qPrintable(warningText()));
        qunsetenv("FAKE_TOOL_SCORE");
    }

    // The page of the trust list, and the trust and review parts of the app page, against the fake tool.
    void trustPageAndTheReviewPartOfTheAppPageWork()
    {
        const QString trustFile = m_dir->filePath(QStringLiteral("trust"));
        const QString trusted = QStringLiteral("npub1") + QString(58, QLatin1Char('e'));  // a reviewer of the fake
        const QString stranger = QStringLiteral("npub1") + QString(58, QLatin1Char('r'));
        {
            QFile f(trustFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write((trusted + QLatin1Char('\n')).toUtf8());
        }
        qputenv("FAKE_TOOL_TRUST_FILE", trustFile.toUtf8());

        m_engine->loadFromModule("Revive.Market", "Main");
        QVERIFY2(!m_engine->rootObjects().isEmpty(), qPrintable(QStringLiteral("Main.qml did not load: ") + warningText()));
        auto *backend = m_engine->rootObjects().first()->findChild<MarketBackend *>();
        QVERIFY(backend);

        QQmlComponent trustComponent(m_engine.get(), "Revive.Market", "TrustPage");
        std::unique_ptr<QObject> trustPage(
            trustComponent.createWithInitialProperties({{QStringLiteral("backend"), QVariant::fromValue(backend)}}));
        QVERIFY2(trustPage, qPrintable(trustComponent.errorString()));
        QTRY_COMPARE_WITH_TIMEOUT(backend->trustKeys().size(), 1, 20000);  // the page asks for the list itself
        QTRY_VERIFY_WITH_TIMEOUT(backend->hasKey(), 20000);                // and for the key
        QTRY_VERIFY_WITH_TIMEOUT(!backend->busy(), 20000);

        QQmlComponent appComponent(m_engine.get(), "Revive.Market", "AppPage");
        std::unique_ptr<QObject> app(appComponent.createWithInitialProperties(
            {{QStringLiteral("backend"), QVariant::fromValue(backend)},
             {QStringLiteral("appId"), kApp},
             {QStringLiteral("pubkey"), kAuthor}}));
        QVERIFY2(app, qPrintable(appComponent.errorString()));
        QSignalSpy loaded(backend, &MarketBackend::appLoaded);
        backend->loadApp(kApp, kAuthor);
        QVERIFY(waitFor(loaded));
        QTRY_VERIFY_WITH_TIMEOUT(!backend->busy(), 20000);
        QVERIFY(app->property("appReady").toBool());  // the loaded app is the one of this page: Send review may be on

        auto call = [&](const char *function, const QString &key) {
            QVariant result;
            QMetaObject::invokeMethod(app.get(), function, Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, key));
            return result.toBool();
        };
        QVERIFY(call("isTrusted", trusted));
        QVERIFY(!call("isTrusted", stranger));
        QVERIFY(!call("isTrusted", QString()));
        QVERIFY(call("isOwn", backend->ownNpub()));  // your own key has no Trust/Untrust button
        QVERIFY(!call("isOwn", trusted));

        QSignalSpy listed(backend, &MarketBackend::trustListFinished);
        backend->trustAdd(stranger);
        QVERIFY(waitFor(listed));
        QVERIFY(call("isTrusted", stranger));

        // A sent review empties the form of its own page.
        app->setProperty("rating", 4);
        QSignalSpy sent(backend, &MarketBackend::reviewFinished);
        backend->review(kApp, kAuthor, 4, QStringLiteral("works"));
        QVERIFY(waitFor(sent));
        QCOMPARE(sent.first().first().toBool(), true);
        QCOMPARE(app->property("reviewMine").toBool(), true);
        QCOMPARE(app->property("rating").toInt(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!backend->busy(), 20000);
        QVERIFY(backend->error().isEmpty());
        QVERIFY2(m_warnings.isEmpty(), qPrintable(warningText()));
    }
};

// Own main: the platform and the (software) scene graph are chosen before the application exists, so the test
// needs no window system and no GPU.
int main(int argc, char *argv[])
{
    // Nothing in this test may wait forever, not even the start of the application (a platform plugin that
    // does not come up would block before the first test function): a thread of its own ends the process.
    // Every wait inside the tests has its own timeout, well below this.
    QThread *watchdog = QThread::create([] {
        QThread::sleep(150);
        std::fputs("tst_marketqml: watchdog: not finished after 150 s\n", stderr);
        std::fflush(stderr);
        std::_Exit(124);
    });
    watchdog->start();  // never deleted: it ends with the process

    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));  // as main.cpp does
    TstMarketQml test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_marketqml.moc"
