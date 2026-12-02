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
};

QTEST_MAIN(TstAppModel)
#include "tst_appmodel.moc"
