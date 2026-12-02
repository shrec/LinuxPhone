#include "lockpin.h"
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>
#ifdef Q_OS_LINUX
#include <sys/stat.h>
#endif

static qint64 g_now = 1000000;  // the fake wall clock, epoch seconds

// Each wrong PIN costs a full 100000-round PBKDF2, so the tests keep their try counts small.
class TstLockPin : public QObject {
    Q_OBJECT
    QTemporaryDir m_tmp;

    QString lockFile() const { return m_tmp.filePath(QStringLiteral("revive/lock")); }
#ifdef Q_OS_LINUX
    // The rwx bits for owner, group and other (as in chmod). QFile::permissions() also reports the
    // *User flags (the current user's access), which are not part of the mode, so stat() is used.
    static int ownerGroupOtherBits(const QString &path)
    {
        struct stat st;
        if (::stat(QFile::encodeName(path).constData(), &st) != 0)
            return -1;
        return int(st.st_mode & 0777);
    }
#endif
    // A fresh instance on the shared file, on the fake clock.
    std::unique_ptr<LockPin> open() const
    {
        auto p = std::make_unique<LockPin>(lockFile());
        p->setClock([] { return g_now; });
        return p;
    }
    static void wrong(LockPin &p, int times)
    {
        for (int i = 0; i < times; ++i)
            QVERIFY(!p.verify(QStringLiteral("0000")));
    }

private slots:
    void init()
    {
        QVERIFY(m_tmp.isValid());
        QDir(m_tmp.path()).removeRecursively();
        g_now = 1000000;
    }

    void pbkdf2MatchesKnownVectors()
    {
        // PBKDF2-HMAC-SHA256, P = "password", S = "salt", dkLen = 32. pbkdf2() is whatever the build
        // uses (OpenSSL on Linux); the portable code is checked next to it so the fallback stays right.
        const QByteArray one("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
        const QByteArray many("c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
        QCOMPARE(LockPin::pbkdf2("password", "salt", 1).toHex(), one);
        QCOMPARE(LockPin::pbkdf2("password", "salt", 4096).toHex(), many);
        QCOMPARE(LockPin::pbkdf2Portable("password", "salt", 1).toHex(), one);
        QCOMPARE(LockPin::pbkdf2Portable("password", "salt", 4096).toHex(), many);
    }

    void bothImplementationsAgreeOnAPinSizedInput()
    {
        const QByteArray salt = QByteArray::fromHex("00112233445566778899aabbccddeeff");
        QCOMPARE(LockPin::pbkdf2("73920518", salt, 2000), LockPin::pbkdf2Portable("73920518", salt, 2000));
        qInfo() << "PBKDF2 backend:" << (LockPin::usesOpenSsl() ? "OpenSSL" : "portable");
#ifdef REVIVE_LOCKPIN_OPENSSL
        QVERIFY(LockPin::usesOpenSsl());
#endif
    }

    void constantTimeEqualComparesLengthAndBytes()
    {
        QVERIFY(LockPin::constantTimeEqual("abc", "abc"));
        QVERIFY(!LockPin::constantTimeEqual("abc", "abd"));
        QVERIFY(!LockPin::constantTimeEqual("abc", "abcd"));
        QVERIFY(LockPin::constantTimeEqual("", ""));
    }

    void noPinByDefault()
    {
        auto p = open();
        QVERIFY(!p->hasPin());
        QVERIFY(!p->verify(QStringLiteral("1234")));
        QCOMPARE(p->lockoutSeconds(), 0);
        QVERIFY(p->clearPin(QString()));  // nothing to clear
        QVERIFY(!QFile::exists(lockFile()));
    }

    void validPinIsFourToEightAsciiDigits()
    {
        QVERIFY(LockPin::validPin(QStringLiteral("1234")));
        QVERIFY(LockPin::validPin(QStringLiteral("12345678")));
        QVERIFY(!LockPin::validPin(QStringLiteral("123")));
        QVERIFY(!LockPin::validPin(QStringLiteral("123456789")));
        QVERIFY(!LockPin::validPin(QStringLiteral("12a4")));
        QVERIFY(!LockPin::validPin(QStringLiteral("12 4")));
        QVERIFY(!LockPin::validPin(QString::fromUtf8("\xd9\xa1\xd9\xa2\xd9\xa3\xd9\xa4")));  // Arabic-Indic digits
        QVERIFY(!LockPin::validPin(QString()));
        auto p = open();
        QVERIFY(!p->setPin(QString(), QStringLiteral("123")));
        QVERIFY(!p->setPin(QString(), QStringLiteral("abcd")));
        QVERIFY(!p->hasPin());
    }

    void fileNeverContainsThePin()
    {
        auto p = open();
        QSignalSpy spy(p.get(), &LockPin::hasPinChanged);
        const QString pin = QStringLiteral("73920518");
        QVERIFY(p->setPin(QString(), pin));
        QVERIFY(p->hasPin());
        QCOMPARE(spy.count(), 1);

        QFile f(lockFile());
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray raw = f.readAll();
        QVERIFY(!raw.isEmpty());
        QVERIFY(!raw.contains(pin.toUtf8()));
        QVERIFY(!raw.contains(pin.toUtf8().toHex()));
        QVERIFY(!raw.contains(pin.toUtf8().toBase64()));
        QVERIFY(raw.contains("iterations=100000\n"));
        QVERIFY(raw.contains("salt="));
        QVERIFY(raw.contains("hash="));
    }

    void saltIsRandomPerSet()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1234")));
        QFile a(lockFile());
        QVERIFY(a.open(QIODevice::ReadOnly));
        const QByteArray first = a.readAll();
        a.close();
        QVERIFY(p->setPin(QStringLiteral("1234"), QStringLiteral("1234")));
        QVERIFY(a.open(QIODevice::ReadOnly));
        const QByteArray second = a.readAll();
        QVERIFY(first != second);  // new salt, so new hash, for the very same PIN
    }

    void verifyRightAndWrong()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("2468")));
        QVERIFY(p->verify(QStringLiteral("2468")));
        QVERIFY(!p->verify(QStringLiteral("2469")));
        QVERIFY(!p->verify(QString()));  // malformed: refused, not even counted
        QVERIFY(p->verify(QStringLiteral("2468")));  // still fine: 1 wrong try is below the limit
    }

    void setPinRequiresTheOldPin()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1111")));
        QVERIFY(!p->setPin(QString(), QStringLiteral("2222")));
        QVERIFY(!p->setPin(QStringLiteral("9999"), QStringLiteral("2222")));
        QVERIFY(p->verify(QStringLiteral("1111")));
        QVERIFY(!p->verify(QStringLiteral("2222")));
        QVERIFY(p->setPin(QStringLiteral("1111"), QStringLiteral("2222")));
        QVERIFY(p->verify(QStringLiteral("2222")));
        QVERIFY(!p->verify(QStringLiteral("1111")));
    }

    void clearPinRequiresTheOldPin()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1111")));
        QVERIFY(!p->clearPin(QStringLiteral("2222")));
        QVERIFY(p->hasPin());
        QVERIFY(QFile::exists(lockFile()));
        QSignalSpy spy(p.get(), &LockPin::hasPinChanged);
        QVERIFY(p->clearPin(QStringLiteral("1111")));
        QVERIFY(!p->hasPin());
        QCOMPARE(spy.count(), 1);
        QVERIFY(!QFile::exists(lockFile()));
        QVERIFY(!open()->hasPin());
    }

    void lockoutStartsAfterFiveWrongTries()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
        wrong(*p, 4);
        QCOMPARE(p->lockoutSeconds(), 0);
        QSignalSpy spy(p.get(), &LockPin::lockoutChanged);
        wrong(*p, 1);
        QCOMPARE(p->lockoutSeconds(), 30);
        QVERIFY(spy.count() >= 1);

        // Locked out: even the right PIN is refused, and nothing is counted meanwhile.
        QVERIFY(!p->verify(QStringLiteral("1357")));
        g_now += 10;
        QCOMPARE(p->lockoutSeconds(), 20);
        QVERIFY(!p->verify(QStringLiteral("1357")));
        g_now += 20;
        QCOMPARE(p->lockoutSeconds(), 0);
        QVERIFY(p->verify(QStringLiteral("1357")));
    }

    void lockoutDoublesUpToFifteenMinutes()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
        wrong(*p, 5);
        const int expected[] = {30, 60, 120, 240, 480, 900, 900};
        for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
            QCOMPARE(p->lockoutSeconds(), expected[i]);
            g_now += expected[i];
            QCOMPARE(p->lockoutSeconds(), 0);
            wrong(*p, 1);
        }
    }

    void rightPinResetsTheCount()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
        wrong(*p, 4);
        QVERIFY(p->verify(QStringLiteral("1357")));
        wrong(*p, 4);  // 4 again, not 8: no lockout
        QCOMPARE(p->lockoutSeconds(), 0);
    }

    void oldPinChecksInSetAndClearAreRateLimited()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
        for (int i = 0; i < 3; ++i)
            QVERIFY(!p->setPin(QStringLiteral("0000"), QStringLiteral("2468")));
        for (int i = 0; i < 2; ++i)
            QVERIFY(!p->clearPin(QStringLiteral("0000")));
        QCOMPARE(p->lockoutSeconds(), 30);
        QVERIFY(!p->setPin(QStringLiteral("1357"), QStringLiteral("2468")));
        QVERIFY(!p->clearPin(QStringLiteral("1357")));
        QVERIFY(p->hasPin());
        g_now += 30;
        QVERIFY(p->setPin(QStringLiteral("1357"), QStringLiteral("2468")));
    }

    void lockoutSurvivesANewInstance()
    {
        {
            auto p = open();
            QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
            wrong(*p, 5);
            QCOMPARE(p->lockoutSeconds(), 30);
        }
        g_now += 12;
        auto q = open();  // "shell restart"
        QVERIFY(q->hasPin());
        QCOMPARE(q->lockoutSeconds(), 18);
        QVERIFY(!q->verify(QStringLiteral("1357")));
        g_now += 18;
        QCOMPARE(q->lockoutSeconds(), 0);
        wrong(*q, 1);
        QCOMPARE(q->lockoutSeconds(), 60);  // the doubling continued where it was
        QCOMPARE(open()->lockoutSeconds(), 60);
    }

    void wrongTriesBeforeTheLimitSurviveARestart()
    {
        {
            auto p = open();
            QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
            wrong(*p, 3);
        }
        auto q = open();
        QCOMPARE(q->lockoutSeconds(), 0);
        wrong(*q, 2);  // 3 + 2 = 5: restarting did not give back the tries
        QCOMPARE(q->lockoutSeconds(), 30);
    }

    void aClockSetBackwardsDoesNotExtendTheLockoutBeyondTheMaximum()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
        wrong(*p, 5);
        QCOMPARE(p->lockoutSeconds(), 30);
        g_now -= 10 * 24 * 3600;  // the clock jumps back ten days
        QVERIFY(p->lockoutSeconds() <= 15 * 60);

        // The deadline itself is clamped and persisted, not only the number shown.
        QFile f(lockFile());
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(f.readAll().contains("locked_until=" + QByteArray::number(g_now + 15 * 60) + "\n"));
        f.close();

        // The phone is usable again after at most 15 minutes of the (wrong) clock, not days.
        QVERIFY(!p->verify(QStringLiteral("1357")));  // still locked at the jump
        g_now += 15 * 60 - 1;
        QCOMPARE(p->lockoutSeconds(), 1);
        QVERIFY(!p->verify(QStringLiteral("1357")));
        g_now += 1;
        QCOMPARE(p->lockoutSeconds(), 0);
        QVERIFY(p->verify(QStringLiteral("1357")));
    }

    void aClockSetBackwardsIsClampedWhenTheFileIsLoaded()
    {
        {
            auto p = open();
            QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
            wrong(*p, 5);
        }
        // A deadline a year ahead of the real clock, as a boot without RTC sync could leave behind.
        const qint64 realNow = QDateTime::currentSecsSinceEpoch();
        QFile f(lockFile());
        QVERIFY(f.open(QIODevice::ReadOnly));
        QByteArray raw = f.readAll();
        f.close();
        const int at = raw.indexOf("locked_until=");
        QVERIFY(at >= 0);
        raw.truncate(at);
        raw += "locked_until=" + QByteArray::number(realNow + 365LL * 24 * 3600) + "\n";
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(raw);
        f.close();

        LockPin q(lockFile());  // real clock
        QVERIFY(q.hasPin());
        QVERIFY(q.lockoutSeconds() > 0);
        QVERIFY(q.lockoutSeconds() <= 15 * 60);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray after = f.readAll();
        const int p0 = after.indexOf("locked_until=") + int(qstrlen("locked_until="));
        const qint64 stored = after.mid(p0).trimmed().toLongLong();
        QVERIFY(stored <= QDateTime::currentSecsSinceEpoch() + 15 * 60);
    }

    void malformedInputIsRefusedAndNotCounted()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
        const QString bad[] = {QString(), QStringLiteral("1"), QStringLiteral("135"), QStringLiteral("135x"),
                               QStringLiteral("123456789"), QStringLiteral("13 57")};
        for (int round = 0; round < 3; ++round) {  // far more than 5 tries in total
            for (const QString &b : bad) {
                QVERIFY(!p->verify(b));
                QVERIFY(!p->setPin(b, QStringLiteral("2468")));
                QVERIFY(!p->clearPin(b));
            }
        }
        QCOMPARE(p->lockoutSeconds(), 0);
        QVERIFY(p->hasPin());
        // The count is untouched: 4 real wrong tries are still below the limit, the 5th starts it.
        wrong(*p, 4);
        QCOMPARE(p->lockoutSeconds(), 0);
        wrong(*p, 1);
        QCOMPARE(p->lockoutSeconds(), 30);
        // And the PIN is unchanged.
        g_now += 30;
        QVERIFY(p->verify(QStringLiteral("1357")));
    }

    void aDamagedFileFailsClosed()
    {
        {
            auto p = open();
            QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
        }
        QFile f(lockFile());
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("garbage\n");
        f.close();
        auto q = open();
        QVERIFY(q->hasPin());  // still locked, not silently open
        QVERIFY(!q->verify(QStringLiteral("1357")));
        QVERIFY(!q->clearPin(QStringLiteral("1357")));
        QVERIFY(!q->setPin(QStringLiteral("1357"), QStringLiteral("2468")));
    }

    void fileModeIs0600()
    {
#ifdef Q_OS_LINUX
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("1357")));
        QCOMPARE(ownerGroupOtherBits(lockFile()), 0600);
        wrong(*p, 1);  // a rewrite keeps the mode
        QCOMPARE(ownerGroupOtherBits(lockFile()), 0600);
        QVERIFY(p->setPin(QStringLiteral("1357"), QStringLiteral("2468")));
        QCOMPARE(ownerGroupOtherBits(lockFile()), 0600);
        // No temporary file is left next to it.
        QCOMPARE(QDir(QFileInfo(lockFile()).path()).entryList(QDir::Files).size(), 1);
#else
        QSKIP("file modes are only checked on Linux");
#endif
    }

    void asyncVerifyAnswersLaterAndCounts()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("2468")));
        QSignalSpy done(p.get(), &LockPin::verified);
        QSignalSpy busy(p.get(), &LockPin::busyChanged);

        p->verifyAsync(QStringLiteral("2468"));
        QVERIFY(p->busy());
        QCOMPARE(done.count(), 0);  // nothing is answered before the event loop runs
        QVERIFY(done.wait(60000));
        QCOMPARE(done.takeFirst().at(0).toBool(), true);
        QVERIFY(!p->busy());
        QCOMPARE(busy.count(), 2);  // on, then off

        p->verifyAsync(QStringLiteral("0000"));
        QVERIFY(done.wait(60000));
        QCOMPARE(done.takeFirst().at(0).toBool(), false);
        // The wrong try was counted: 4 more reach the limit.
        for (int i = 0; i < 4; ++i) {
            p->verifyAsync(QStringLiteral("0000"));
            QVERIFY(done.wait(60000));
            QCOMPARE(done.takeFirst().at(0).toBool(), false);
        }
        QCOMPARE(p->lockoutSeconds(), 30);

        // Locked out: refused, still answered through the signal, and nothing is hashed.
        p->verifyAsync(QStringLiteral("2468"));
        QVERIFY(!p->busy());
        QVERIFY(done.wait(60000));
        QCOMPARE(done.takeFirst().at(0).toBool(), false);
        // A malformed input is refused the same way.
        p->verifyAsync(QStringLiteral("12"));
        QVERIFY(done.wait(60000));
        QCOMPARE(done.takeFirst().at(0).toBool(), false);
    }

    void asyncSecondCallWhileBusyIsRefused()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("2468")));
        QSignalSpy done(p.get(), &LockPin::verified);
        p->verifyAsync(QStringLiteral("2468"));
        p->verifyAsync(QStringLiteral("2468"));  // refused: false, not counted, does not disturb the first
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 60000);
        // One answer is the refusal (false), the other the real check (true); the loop decides the order.
        QCOMPARE(int(done.at(0).at(0).toBool()) + int(done.at(1).at(0).toBool()), 1);
        QVERIFY(!p->busy());
        QVERIFY(p->verify(QStringLiteral("2468")));
    }

    void asyncSetAndClearFollowTheSameRules()
    {
        auto p = open();
        QSignalSpy set(p.get(), &LockPin::pinSet);
        QSignalSpy cleared(p.get(), &LockPin::pinCleared);

        p->setPinAsync(QString(), QStringLiteral("1111"));
        QVERIFY(set.wait(60000));
        QCOMPARE(set.takeFirst().at(0).toBool(), true);
        QVERIFY(p->hasPin());
        QVERIFY(p->verify(QStringLiteral("1111")));

        p->setPinAsync(QStringLiteral("9999"), QStringLiteral("2222"));  // wrong old PIN
        QVERIFY(set.wait(60000));
        QCOMPARE(set.takeFirst().at(0).toBool(), false);
        QVERIFY(p->verify(QStringLiteral("1111")));  // unchanged

        p->setPinAsync(QStringLiteral("1111"), QStringLiteral("2222"));
        QVERIFY(set.wait(60000));
        QCOMPARE(set.takeFirst().at(0).toBool(), true);
        QVERIFY(p->verify(QStringLiteral("2222")));

        p->clearPinAsync(QStringLiteral("1111"));  // the old PIN is no longer right
        QVERIFY(cleared.wait(60000));
        QCOMPARE(cleared.takeFirst().at(0).toBool(), false);
        QVERIFY(p->hasPin());

        p->clearPinAsync(QStringLiteral("2222"));
        QVERIFY(cleared.wait(60000));
        QCOMPARE(cleared.takeFirst().at(0).toBool(), true);
        QVERIFY(!p->hasPin());
        QVERIFY(!QFile::exists(lockFile()));

        p->clearPinAsync(QString());  // nothing to clear
        QVERIFY(cleared.wait(60000));
        QCOMPARE(cleared.takeFirst().at(0).toBool(), true);
    }

    void aLockPinDeletedWhileBusyWaitsForItsWorker()
    {
        auto p = open();
        QVERIFY(p->setPin(QString(), QStringLiteral("2468")));
        p->verifyAsync(QStringLiteral("2468"));
        QVERIFY(p->busy());
        p.reset();  // must neither crash nor leave a running thread behind
        QVERIFY(open()->verify(QStringLiteral("2468")));
    }
};

QTEST_GUILESS_MAIN(TstLockPin)
#include "tst_lockpin.moc"
