#include <QtTest>
#include <QTemporaryDir>
#include "desktopentry.h"

static void write(const QString &path, const QByteArray &text) {
    QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(text);
}

class TstDesktopEntry : public QObject {
    Q_OBJECT
private slots:
    void parsesApplication() {
        auto e = DesktopEntry::parse("[Desktop Entry]\nType=Application\nName=Foot\nExec=foot\nIcon=foot\n"
                                     "StartupWMClass=FootTerm\nTerminal=false\n", "foot", "en_US");
        QVERIFY(e);
        QCOMPARE(e->id, QString("foot"));
        QCOMPARE(e->name, QString("Foot"));
        QCOMPARE(e->icon, QString("foot"));
        QCOMPARE(e->exec, QString("foot"));
        QCOMPARE(e->wmClass, QString("FootTerm"));
        QVERIFY(!e->terminal);
    }
    void skipsWhatALauncherMustNotShow_data() {
        QTest::addColumn<QString>("text");
        QTest::newRow("NoDisplay") << "[Desktop Entry]\nType=Application\nName=A\nExec=a\nNoDisplay=true\n";
        QTest::newRow("Hidden") << "[Desktop Entry]\nType=Application\nName=A\nExec=a\nHidden=true\n";
        QTest::newRow("Link") << "[Desktop Entry]\nType=Link\nName=A\nURL=https://x\n";
        QTest::newRow("no Exec") << "[Desktop Entry]\nType=Application\nName=A\n";
        QTest::newRow("no Name") << "[Desktop Entry]\nType=Application\nExec=a\n";
    }
    void skipsWhatALauncherMustNotShow() {
        QFETCH(QString, text);
        QVERIFY(!DesktopEntry::parse(text, "a", "en_US"));
    }
    void ignoresOtherGroupsAndComments() {
        auto e = DesktopEntry::parse("# c\n[Desktop Entry]\nType=Application\nName=Real\nExec=real\n"
                                     "[Desktop Action new]\nName=Fake\nExec=fake\n", "r", "en_US");
        QVERIFY(e);
        QCOMPARE(e->name, QString("Real"));
        QCOMPARE(e->exec, QString("real"));
    }
    void prefersLocalizedName() {
        const QString t = "[Desktop Entry]\nType=Application\nName=Calculator\nName[ka]=კალკულატორი\nExec=c\n";
        QCOMPARE(DesktopEntry::parse(t, "c", "ka_GE.UTF-8")->name, QString("კალკულატორი"));
        QCOMPARE(DesktopEntry::parse(t, "c", "en_US")->name, QString("Calculator"));
    }
    void nameFollowsTheLanguage_data() {
        QTest::addColumn<QString>("locale");
        QTest::addColumn<QString>("name");
        QTest::newRow("language only") << "ka" << "კალკულატორი";
        QTest::newRow("language_COUNTRY beats language") << "ka_GE" << "კალკულატორი GE";
        QTest::newRow("encoding and modifier are ignored") << "ka_GE.UTF-8@latin" << "კალკულატორი GE";
        QTest::newRow("unknown country falls back to language") << "ka_XX" << "კალკულატორი";
        QTest::newRow("other language gets Name") << "en" << "Calculator";
        QTest::newRow("en_US gets Name") << "en_US.UTF-8" << "Calculator";
        QTest::newRow("C gets Name") << "C" << "Calculator";
        QTest::newRow("empty gets Name") << "" << "Calculator";
    }
    void nameFollowsTheLanguage() {
        QFETCH(QString, locale);
        QFETCH(QString, name);
        const QString t = "[Desktop Entry]\nType=Application\nName=Calculator\nName[ka]=კალკულატორი\n"
                          "Name[ka_GE]=კალკულატორი GE\nExec=c\n";
        QCOMPARE(DesktopEntry::parse(t, "c", locale)->name, name);
    }
    void localizedNameFromAnotherGroupIsIgnored() {
        const QString t = "[Desktop Entry]\nType=Application\nName=Calculator\nExec=c\n"
                          "[Desktop Action x]\nName[ka]=სხვა\n";
        QCOMPARE(DesktopEntry::parse(t, "c", "ka")->name, QString("Calculator"));
    }
    void scanUsesTheLanguageForNames() {
        QTemporaryDir dir;
        write(dir.filePath("c.desktop"), "[Desktop Entry]\nType=Application\nName=Calculator\n"
                                         "Name[ka]=კალკულატორი\nExec=c\n");
        QCOMPARE(DesktopEntry::scan({dir.path()}, "ka").at(0).name, QString("კალკულატორი"));
        QCOMPARE(DesktopEntry::scan({dir.path()}, "en").at(0).name, QString("Calculator"));
    }
    void tryExecHidesMissingPrograms_data() {
        QTest::addColumn<QString>("tryExec");
        QTest::addColumn<bool>("shown");
        QTest::newRow("program in PATH") << "sh" << true;
        QTest::newRow("absolute existing") << QCoreApplication::applicationFilePath() << true;
        QTest::newRow("missing in PATH") << "revive-no-such-program-xyz" << false;
        QTest::newRow("absolute missing") << "/nonexistent/dir/revive-no-such-program" << false;
        QTest::newRow("absent key") << "" << true;
    }
    void tryExecHidesMissingPrograms() {
        QFETCH(QString, tryExec);
        QFETCH(bool, shown);
        QString t = "[Desktop Entry]\nType=Application\nName=A\nExec=a\n";
        if (!tryExec.isEmpty())
            t += "TryExec=" + tryExec + "\n";
        QCOMPARE(bool(DesktopEntry::parse(t, "a", "en_US")), shown);
    }
    void tryExecMissingStillShadowsLaterDirs() {
        QTemporaryDir user, sys;
        write(user.filePath("a.desktop"), "[Desktop Entry]\nType=Application\nName=A\nExec=a\n"
                                          "TryExec=revive-no-such-program-xyz\n");
        write(sys.filePath("a.desktop"), "[Desktop Entry]\nType=Application\nName=A\nExec=a\n");
        QCOMPARE(DesktopEntry::scan({user.path(), sys.path()}, "en").size(), 0);
    }
    void readsTerminalFlag() {
        QVERIFY(DesktopEntry::parse("[Desktop Entry]\nType=Application\nName=b\nExec=btop\nTerminal=true\n",
                                    "btop", "C")->terminal);
    }
    void commandLine_data() {
        QTest::addColumn<QString>("exec");
        QTest::addColumn<QStringList>("argv");
        QTest::newRow("plain") << "foot" << QStringList{"foot"};
        QTest::newRow("field codes dropped") << "firefox-esr %u" << QStringList{"firefox-esr"};
        QTest::newRow("several codes") << "app --new %F %i %c" << QStringList{"app", "--new"};
        QTest::newRow("quoted") << "sh -c \"echo hi there\"" << QStringList{"sh", "-c", "echo hi there"};
        QTest::newRow("escaped quote") << "a \"say \\\"x\\\"\"" << QStringList{"a", "say \"x\""};
        QTest::newRow("percent") << "printf 100%%" << QStringList{"printf", "100%"};
        QTest::newRow("extra spaces") << "  a   b  " << QStringList{"a", "b"};
        QTest::newRow("empty quoted arg") << "a \"\"" << QStringList{"a", ""};
    }
    void commandLine() {
        QFETCH(QString, exec);
        QFETCH(QStringList, argv);
        QCOMPARE(DesktopEntry::commandLine(exec), argv);
    }
    void scanSortsAndEarlierDirShadowsLater() {
        QTemporaryDir user, sys;
        write(sys.filePath("b.desktop"), "[Desktop Entry]\nType=Application\nName=Bravo\nExec=b\n");
        write(sys.filePath("a.desktop"), "[Desktop Entry]\nType=Application\nName=alpha\nExec=a\n");
        write(sys.filePath("gone.desktop"), "[Desktop Entry]\nType=Application\nName=Gone\nExec=g\n");
        write(user.filePath("gone.desktop"), "[Desktop Entry]\nType=Application\nName=Gone\nExec=g\nHidden=true\n");
        write(sys.filePath("notes.txt"), "not a desktop file");
        const auto apps = DesktopEntry::scan({user.path(), sys.path()}, "C");
        QCOMPARE(apps.size(), 2);
        QCOMPARE(apps[0].name, QString("alpha"));
        QCOMPARE(apps[1].name, QString("Bravo"));
    }
    void systemdRunArgs() {
        AppEntry foot{"foot", "Foot", "foot", "foot", "", false};
        QCOMPARE(DesktopEntry::systemdRunArgs(foot, "1a2b"),
                 (QStringList{"--user", "--scope", "--collect", "--unit=app-revive-foot-1a2b", "--", "foot"}));
    }
    void terminalAppsRunInFoot() {
        AppEntry btop{"btop", "btop++", "btop", "btop --utf-force", "", true};
        QCOMPARE(DesktopEntry::systemdRunArgs(btop, "9"),
                 (QStringList{"--user", "--scope", "--collect", "--unit=app-revive-btop-9", "--",
                              "foot", "--", "btop", "--utf-force"}));
    }
    void unitNameIsSanitized() {
        AppEntry odd{"my app+x@1", "Odd", "", "odd", "", false};
        QCOMPARE(DesktopEntry::systemdRunArgs(odd, "7").at(3), QString("--unit=app-revive-my_app_x_1-7"));
    }
    void matchesAppId() {
        AppEntry calc{"org.gnome.Calculator", "Calculator", "", "gnome-calculator", "", false};
        AppEntry ff{"firefox-esr", "Firefox", "", "firefox-esr", "firefox-esr", false};
        AppEntry klass{"telegram", "Telegram", "", "telegram-desktop", "TelegramDesktop", false};
        QVERIFY(DesktopEntry::matchesAppId(calc, "org.gnome.Calculator"));
        QVERIFY(DesktopEntry::matchesAppId(calc, "ORG.GNOME.CALCULATOR"));
        QVERIFY(DesktopEntry::matchesAppId(ff, "firefox-esr"));
        QVERIFY(DesktopEntry::matchesAppId(klass, "telegramdesktop"));
        QVERIFY(!DesktopEntry::matchesAppId(calc, ""));
        QVERIFY(!DesktopEntry::matchesAppId(calc, "foot"));
    }
};

QTEST_MAIN(TstDesktopEntry)
#include "tst_desktopentry.moc"
