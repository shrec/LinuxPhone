#pragma once
#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include <functional>

class QThread;

// The optional lock screen PIN (4-8 digits). Only a salted, slow hash is stored, never the PIN:
// PBKDF2-HMAC-SHA256, a random 16-byte salt and at least 100000 iterations, in
// $XDG_CONFIG_HOME/revive/lock (default ~/.config/revive/lock), mode 0600, replaced atomically.
//
// Wrong tries are counted in the same file. From the 5th wrong try on, the PIN is locked for 30 s,
// then 60 s, 120 s ... up to 15 min; the count and the deadline survive a shell restart. While a
// lockout runs, verify() refuses without hashing and without counting. A right PIN resets the count.
// setPin() and clearPin() check the old PIN through the same counted path, so they are no way
// around the rate limit.
//
// Speed: the derivation uses OpenSSL where the build has it (REVIVE_LOCKPIN_OPENSSL, ~0.2 s on the
// phone with the ARMv8 SHA2 extension) and QMessageAuthenticationCode otherwise (seconds on the phone,
// fine for host tests). Either way QML must use the *Async functions: the derivation runs on a worker
// thread and the result comes back as a signal on the UI thread, so the shell never freezes. The
// synchronous functions do the same on the calling thread; the tests use them.
//
// A file that exists but cannot be parsed counts as "a PIN is set that nobody knows" (fails closed):
// delete the file over ssh to recover.
class LockPin : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool hasPin READ hasPin NOTIFY hasPinChanged)
    // Seconds until the next try is allowed; 0 when not locked out.
    Q_PROPERTY(int lockoutSeconds READ lockoutSeconds NOTIFY lockoutChanged)
    // An async call is running; further async calls are refused (answered false) until it is done.
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
public:
    static constexpr int minDigits = 4;
    static constexpr int maxDigits = 8;
    static constexpr int iterations = 100000;
    static constexpr int saltBytes = 16;
    static constexpr int freeTries = 5;          // wrong tries before the first lockout
    static constexpr int firstLockoutSec = 30;
    static constexpr int maxLockoutSec = 15 * 60;

    // The default file: $XDG_CONFIG_HOME/revive/lock, else ~/.config/revive/lock.
    explicit LockPin(QObject *parent = nullptr);
    explicit LockPin(const QString &path, QObject *parent = nullptr);
    ~LockPin() override;

    bool hasPin() const { return m_state != None; }
    int lockoutSeconds() const;
    bool busy() const { return m_worker != nullptr; }

    // True for 4-8 ASCII digits.
    Q_INVOKABLE static bool validPin(const QString &pin);

    // The right PIN. False for a wrong one (counted), while locked out, and when no PIN is set. An
    // input that is not 4-8 digits is refused outright: false, and not counted as a wrong try.
    Q_INVOKABLE bool verify(const QString &pin);
    // Set or change the PIN. With a PIN already set, oldPin must verify (counted). False when newPin
    // or (with a PIN set) oldPin is not 4-8 digits (not counted), oldPin is wrong or locked out, or the
    // file cannot be written.
    Q_INVOKABLE bool setPin(const QString &oldPin, const QString &newPin);
    // Remove the PIN; oldPin must verify when one is set (a malformed oldPin is refused, not counted).
    // True when no PIN is set afterwards.
    Q_INVOKABLE bool clearPin(const QString &oldPin);

    // The same three, derived on a worker thread; the answer arrives as a signal (always later, also
    // for a refusal): verified(ok), pinSet(ok), pinCleared(ok). Answered false while busy().
    Q_INVOKABLE void verifyAsync(const QString &pin);
    Q_INVOKABLE void setPinAsync(const QString &oldPin, const QString &newPin);
    Q_INVOKABLE void clearPinAsync(const QString &oldPin);

    // PBKDF2-HMAC-SHA256, one 32-byte block, with whatever the build has (OpenSSL or portable).
    static QByteArray pbkdf2(const QByteArray &password, const QByteArray &salt, int iterations);
    // The portable implementation on QMessageAuthenticationCode, always built; the known-answer test
    // runs it next to pbkdf2().
    static QByteArray pbkdf2Portable(const QByteArray &password, const QByteArray &salt, int iterations);
    // True when pbkdf2() is the OpenSSL one.
    static bool usesOpenSsl();
    // Equal length and equal bytes, in time that does not depend on where they differ.
    static bool constantTimeEqual(const QByteArray &a, const QByteArray &b);

    // Seconds since the epoch; tests replace it to move time without waiting.
    void setClock(std::function<qint64()> nowSecs) { m_now = std::move(nowSecs); }
    QString path() const { return m_path; }

signals:
    void hasPinChanged();
    void lockoutChanged();
    void busyChanged();
    void verified(bool ok);
    void pinSet(bool ok);
    void pinCleared(bool ok);

private:
    enum State { None, Valid, Unreadable };
    enum Kind { Verify, Set, Clear };

    // What the (slow) derivation needs, copied out of the object so a worker thread never touches it.
    struct Job {
        Kind kind = Verify;
        bool checkOld = false;     // derive the old PIN's key (with the stored salt) to compare
        QByteArray oldPin;
        QByteArray oldSalt;
        int oldIterations = 0;
        bool deriveNew = false;    // Set: derive the new PIN's key under a fresh salt
        QByteArray newPin;
        QByteArray newSalt;
    };
    struct Result {
        QByteArray oldKey;
        QByteArray newKey;
    };

    // Everything that can be decided without hashing. False = refused: nothing hashed, nothing counted.
    bool prepare(Kind kind, const QString &oldPin, const QString &newPin, Job &job) const;
    static Result compute(const Job &job);           // the slow part; touches no member, any thread
    bool finish(const Job &job, const Result &res);  // judges, counts, saves; UI thread
    bool runSync(Kind kind, const QString &oldPin, const QString &newPin);
    void runAsync(Kind kind, const QString &oldPin, const QString &newPin);
    void emitResult(Kind kind, bool ok);

    void load();
    bool save() const;
    qint64 now() const;
    // A deadline further away than maxLockoutSec (the clock went backwards, e.g. no RTC sync yet at
    // boot) is pulled in to now + maxLockoutSec and persisted. Every lockout decision goes through it.
    void clampLockout() const;
    void recordFailure();
    void updateTicker();

    QString m_path;
    State m_state = None;
    QByteArray m_salt;
    QByteArray m_hash;
    int m_iterations = iterations;
    int m_failures = 0;
    mutable qint64 m_lockedUntil = 0;  // epoch seconds; clamped by clampLockout()
    std::function<qint64()> m_now;
    QTimer m_ticker;
    QThread *m_worker = nullptr;
};
