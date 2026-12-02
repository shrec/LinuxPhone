#include "appmodel.h"
#include "languagemodel.h"
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

// AppModel only needs the active language; the real LanguageModel drags in QML, so stand in for it.
QString LanguageModel::activeLanguage() { return QStringLiteral("en"); }

static bool writeApp(const QString &path, const QString &name)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QByteArray("[Desktop Entry]\nType=Application\nName=") + name.toUtf8() + "\nExec=true\n");
    return true;
}

// An app id is the .desktop file name without the extension (DesktopEntry::scan).
static bool hasApp(const AppModel &m, const QString &id)
{
    for (int i = 0; i < m.rowCount(); ++i)
        if (m.data(m.index(i), AppModel::AppIdRole).toString() == id) return true;
    return false;
}

class TstAppModel : public QObject {
    Q_OBJECT
private slots:
    void cleanup() { qunsetenv("REVIVE_APP_DIRS"); }

    void addedAndRemovedAppsAppearLive()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        qputenv("REVIVE_APP_DIRS", tmp.path().toUtf8());
        AppModel model;
        QCOMPARE(model.rowCount(), 0);

        const QString file = tmp.filePath(QStringLiteral("live.desktop"));
        QVERIFY(writeApp(file, QStringLiteral("Live")));
        QTRY_VERIFY_WITH_TIMEOUT(hasApp(model, QStringLiteral("live")), 5000);

        QVERIFY(QFile::remove(file));
        QTRY_VERIFY_WITH_TIMEOUT(!hasApp(model, QStringLiteral("live")), 5000);
        QCOMPARE(model.rowCount(), 0);
    }

    void missingDirectoryIsNoticedWhenCreated()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString apps = tmp.filePath(QStringLiteral("share/applications"));
        qputenv("REVIVE_APP_DIRS", apps.toUtf8());
        AppModel model;
        QCOMPARE(model.rowCount(), 0);

        QVERIFY(QDir().mkpath(apps));
        QVERIFY(writeApp(apps + QStringLiteral("/late.desktop"), QStringLiteral("Late")));
        QTRY_VERIFY_WITH_TIMEOUT(hasApp(model, QStringLiteral("late")), 5000);

        // The watch moved to the new directory: a later removal is seen too.
        QVERIFY(QFile::remove(apps + QStringLiteral("/late.desktop")));
        QTRY_VERIFY_WITH_TIMEOUT(!hasApp(model, QStringLiteral("late")), 5000);
    }

    void entryRewrittenInPlaceShowsNewName()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        qputenv("REVIVE_APP_DIRS", tmp.path().toUtf8());
        const QString file = tmp.filePath(QStringLiteral("edit.desktop"));
        QVERIFY(writeApp(file, QStringLiteral("Before")));
        AppModel model;
        QCOMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0), AppModel::NameRole).toString(), QStringLiteral("Before"));

        // Same file, same directory entry: only a watch on the file itself sees this.
        QVERIFY(writeApp(file, QStringLiteral("After")));
        QTRY_COMPARE_WITH_TIMEOUT(model.rowCount() == 1
                                      ? model.data(model.index(0), AppModel::NameRole).toString()
                                      : QString(),
                                  QStringLiteral("After"), 5000);
    }

    // --- launch guard: an injected clock and starter, so nothing is started and nothing sleeps ---

    void sameAppWithinFiveSecondsIsRefused()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        qputenv("REVIVE_APP_DIRS", tmp.path().toUtf8());
        QVERIFY(writeApp(tmp.filePath(QStringLiteral("a.desktop")), QStringLiteral("A")));
        AppModel model;
        qint64 now = 1000;
        int starts = 0;
        model.setClock([&now] { return now; });
        model.setStarter([&starts](const AppEntry &) { ++starts; return true; });

        QVERIFY(model.launch(QStringLiteral("a")));
        QCOMPARE(model.launchingAppId(), QStringLiteral("a"));
        model.clearLaunch();  // the window appeared at once: only the 5 s rule is left
        QCOMPARE(model.launchingAppId(), QString());

        now = 1000 + AppModel::RepeatLaunchMs - 1;
        QVERIFY(!model.launch(QStringLiteral("a")));
        QCOMPARE(starts, 1);
        QCOMPARE(model.launchingAppId(), QString());  // a refused launch is not pending

        now = 1000 + AppModel::RepeatLaunchMs;
        QVERIFY(model.launch(QStringLiteral("a")));
        QCOMPARE(starts, 2);
    }

    void otherAppIsRefusedWhileOneIsPending()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        qputenv("REVIVE_APP_DIRS", tmp.path().toUtf8());
        QVERIFY(writeApp(tmp.filePath(QStringLiteral("a.desktop")), QStringLiteral("A")));
        QVERIFY(writeApp(tmp.filePath(QStringLiteral("b.desktop")), QStringLiteral("B")));
        AppModel model;
        qint64 now = 1000;
        int starts = 0;
        model.setClock([&now] { return now; });
        model.setStarter([&starts](const AppEntry &) { ++starts; return true; });

        QSignalSpy spy(&model, &AppModel::launchingAppIdChanged);
        QVERIFY(model.launch(QStringLiteral("a")));
        QCOMPARE(spy.count(), 1);
        now += 100;
        QVERIFY(!model.launch(QStringLiteral("b")));
        QVERIFY(!model.launch(QStringLiteral("a")));
        QCOMPARE(starts, 1);
        QCOMPARE(model.launchingAppId(), QStringLiteral("a"));

        model.clearLaunch();
        QCOMPARE(spy.count(), 2);
        QVERIFY(model.launch(QStringLiteral("b")));  // allowed once the first one is cleared
        QCOMPARE(starts, 2);
        QCOMPARE(model.launchingAppId(), QStringLiteral("b"));
    }

    void pendingLaunchExpiresByItself()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        qputenv("REVIVE_APP_DIRS", tmp.path().toUtf8());
        QVERIFY(writeApp(tmp.filePath(QStringLiteral("a.desktop")), QStringLiteral("A")));
        QVERIFY(writeApp(tmp.filePath(QStringLiteral("b.desktop")), QStringLiteral("B")));
        AppModel model;
        qint64 now = 1000;
        model.setClock([&now] { return now; });
        model.setStarter([](const AppEntry &) { return true; });

        QVERIFY(model.launch(QStringLiteral("a")));
        now = 1000 + AppModel::PendingLaunchMs - 1;
        QVERIFY(!model.launch(QStringLiteral("b")));
        now = 1000 + AppModel::PendingLaunchMs;
        QVERIFY(model.launch(QStringLiteral("b")));
        QCOMPARE(model.launchingAppId(), QStringLiteral("b"));
    }

    void unknownAppAndFailedStartAreNotPending()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        qputenv("REVIVE_APP_DIRS", tmp.path().toUtf8());
        QVERIFY(writeApp(tmp.filePath(QStringLiteral("a.desktop")), QStringLiteral("A")));
        AppModel model;
        qint64 now = 1000;
        bool startOk = false;
        model.setClock([&now] { return now; });
        model.setStarter([&startOk](const AppEntry &) { return startOk; });

        QVERIFY(!model.launch(QStringLiteral("nope")));
        QVERIFY(!model.launch(QStringLiteral("a")));  // the process did not start
        QCOMPARE(model.launchingAppId(), QString());
        startOk = true;
        QVERIFY(model.launch(QStringLiteral("a")));  // so a retry is not held back by the 5 s rule
    }

    // --- hidden entries: earlier XDG data dirs shadow later ones, NoDisplay hides ---

    void noDisplayOverrideInAnEarlierDirHidesTheSystemEntry()
    {
        QTemporaryDir local, system;
        QVERIFY(local.isValid() && system.isValid());
        QVERIFY(writeApp(system.filePath(QStringLiteral("org.gnome.Settings.desktop")), QStringLiteral("Settings")));
        QVERIFY(writeApp(system.filePath(QStringLiteral("keep.desktop")), QStringLiteral("Keep")));
        QFile f(local.filePath(QStringLiteral("org.gnome.Settings.desktop")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("[Desktop Entry]\nType=Application\nName=Settings\nNoDisplay=true\n");
        f.close();

        qputenv("REVIVE_APP_DIRS", (local.path() + QDir::listSeparator() + system.path()).toUtf8());
        AppModel model;
        QVERIFY(!hasApp(model, QStringLiteral("org.gnome.Settings")));
        QVERIFY(hasApp(model, QStringLiteral("keep")));
        QVERIFY(!model.launch(QStringLiteral("org.gnome.Settings")));  // hidden also means not launchable
    }

    void earlierDirShadowsTheSameDesktopId()
    {
        QTemporaryDir local, system;
        QVERIFY(local.isValid() && system.isValid());
        QVERIFY(writeApp(local.filePath(QStringLiteral("same.desktop")), QStringLiteral("Local")));
        QVERIFY(writeApp(system.filePath(QStringLiteral("same.desktop")), QStringLiteral("System")));

        qputenv("REVIVE_APP_DIRS", (local.path() + QDir::listSeparator() + system.path()).toUtf8());
        AppModel model;
        QCOMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0), AppModel::NameRole).toString(), QStringLiteral("Local"));
    }
};

QTEST_MAIN(TstAppModel)
#include "tst_appmodel.moc"
