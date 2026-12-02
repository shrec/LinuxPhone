#include "lockpin.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <algorithm>
#include <memory>
#ifdef REVIVE_LOCKPIN_OPENSSL
#include <openssl/evp.h>
#endif

namespace {
const QByteArray kVersion = QByteArrayLiteral("1");
constexpr int kMaxIterations = 10000000;  // a sane file never asks for more; guards against a hang

QByteArray num(qint64 n) { return QByteArray::number(n); }
}  // namespace

LockPin::LockPin(QObject *parent)
    : LockPin(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                  + QStringLiteral("/revive/lock"), parent)
{
}

LockPin::LockPin(const QString &path, QObject *parent) : QObject(parent), m_path(path)
{
    m_ticker.setInterval(1000);
    connect(&m_ticker, &QTimer::timeout, this, [this] {
        emit lockoutChanged();
        updateTicker();
    });
    load();
    updateTicker();
}

LockPin::~LockPin()
{
    // A running derivation holds copies only, but its thread object is ours: let it finish first.
    if (m_worker)
        m_worker->wait();
}

qint64 LockPin::now() const
{
    return m_now ? m_now() : QDateTime::currentSecsSinceEpoch();
}

void LockPin::clampLockout() const
{
    if (m_state != Valid || m_lockedUntil <= 0)
        return;
    // The clock went backwards (no RTC sync yet at boot, a manual change): the stored deadline is now
    // far in the future. Pull it in at the source, so the deadline itself - not just what is shown -
    // never lies more than the maximum lockout ahead; persist it so a restart sees the same.
    const qint64 limit = now() + maxLockoutSec;
    if (m_lockedUntil > limit) {
        m_lockedUntil = limit;
        save();
    }
}

int LockPin::lockoutSeconds() const
{
    clampLockout();
    if (m_state != Valid || m_lockedUntil <= 0)
        return 0;
    const qint64 left = m_lockedUntil - now();
    return int(std::clamp<qint64>(left, 0, maxLockoutSec));
}

void LockPin::updateTicker()
{
    if (lockoutSeconds() > 0)
        m_ticker.start();
    else
        m_ticker.stop();
}

bool LockPin::validPin(const QString &pin)
{
    if (pin.size() < minDigits || pin.size() > maxDigits)
        return false;
    return std::all_of(pin.begin(), pin.end(), [](QChar c) { return c >= QLatin1Char('0') && c <= QLatin1Char('9'); });
}

bool LockPin::usesOpenSsl()
{
#ifdef REVIVE_LOCKPIN_OPENSSL
    return true;
#else
    return false;
#endif
}

QByteArray LockPin::pbkdf2(const QByteArray &password, const QByteArray &salt, int iterations)
{
#ifdef REVIVE_LOCKPIN_OPENSSL
    // OpenSSL uses the CPU's SHA2 instructions: 100000 rounds take ~0.2 s on the phone, against seconds
    // for the portable code below.
    QByteArray out(32, '\0');
    if (PKCS5_PBKDF2_HMAC(password.constData(), int(password.size()),
                          reinterpret_cast<const unsigned char *>(salt.constData()), int(salt.size()),
                          iterations, EVP_sha256(), int(out.size()),
                          reinterpret_cast<unsigned char *>(out.data())) == 1)
        return out;
    // OpenSSL refused (not expected for sane input): the portable code gives the same answer.
#endif
    return pbkdf2Portable(password, salt, iterations);
}

QByteArray LockPin::pbkdf2Portable(const QByteArray &password, const QByteArray &salt, int iterations)
{
    // dkLen = hLen = 32, so a single block: T1 = U1 ^ U2 ^ ... ^ Uc, U1 = HMAC(P, salt || INT(1)).
    // One MAC object, keyed once: reset() keeps the key, so a round is two hash passes and no allocation of a new key.
    QMessageAuthenticationCode mac(QCryptographicHash::Sha256, password);
    static const char blockIndex[4] = {0, 0, 0, 1};
    mac.addData(salt);
    mac.addData(QByteArrayView(blockIndex, 4));
    QByteArray u = mac.result();
    QByteArray t = u;
    for (int i = 1; i < iterations; ++i) {
        mac.reset();
        mac.addData(u);
        u = mac.result();
        for (qsizetype k = 0; k < t.size(); ++k)
            t[k] = char(t.at(k) ^ u.at(k));
    }
    return t;
}

bool LockPin::constantTimeEqual(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (qsizetype i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a.at(i) ^ b.at(i));
    return diff == 0;
}

void LockPin::load()
{
    m_state = None;
    QFile f(m_path);
    if (!f.exists())
        return;
    // From here the file exists: any problem leaves the PIN set but unknowable (fail closed).
    m_state = Unreadable;
    if (!f.open(QIODevice::ReadOnly) || f.size() > 4096)
        return;

    QByteArray version, salt, hash;
    int iters = 0;
    int failures = -1;
    qint64 until = -1;
    bool ok = true;
    const QList<QByteArray> lines = f.readAll().split('\n');
    for (const QByteArray &raw : lines) {
        const QByteArray line = raw.trimmed();
        const qsizetype eq = line.indexOf('=');
        if (eq <= 0)
            continue;
        const QByteArray key = line.left(eq);
        const QByteArray value = line.mid(eq + 1);
        bool numOk = true;
        if (key == "version") version = value;
        else if (key == "iterations") iters = value.toInt(&numOk);
        else if (key == "salt") salt = value;
        else if (key == "hash") hash = value;
        else if (key == "failures") failures = value.toInt(&numOk);
        else if (key == "locked_until") until = value.toLongLong(&numOk);
        ok = ok && numOk;
    }
    const QByteArray saltRaw = QByteArray::fromHex(salt);
    const QByteArray hashRaw = QByteArray::fromHex(hash);
    if (!ok || version != kVersion || iters < iterations || iters > kMaxIterations
        || saltRaw.size() != saltBytes || saltRaw.toHex() != salt.toLower()
        || hashRaw.size() != 32 || hashRaw.toHex() != hash.toLower()
        || failures < 0 || until < 0)
        return;

    m_salt = saltRaw;
    m_hash = hashRaw;
    m_iterations = iters;
    m_failures = failures;
    m_lockedUntil = until;
    m_state = Valid;
    clampLockout();  // a deadline written under a wrong clock must not outlive the maximum
}

bool LockPin::save() const
{
    const QFileInfo info(m_path);
    const QDir dir = info.dir();
    if (!dir.exists()) {
        if (!QDir().mkpath(dir.absolutePath()))
            return false;
        QFile::setPermissions(dir.absolutePath(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    // QSaveFile writes a temporary file next to the target and renames it over on commit: the file is
    // either the old or the new content, never half of one. The mode is fixed before any data goes in.
    QSaveFile f(m_path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    if (!f.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
        return false;
    QByteArray out;
    out += "version=" + kVersion + "\n";
    out += "iterations=" + num(m_iterations) + "\n";
    out += "salt=" + m_salt.toHex() + "\n";
    out += "hash=" + m_hash.toHex() + "\n";
    out += "failures=" + num(m_failures) + "\n";
    out += "locked_until=" + num(m_lockedUntil) + "\n";
    if (f.write(out) != out.size()) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

void LockPin::recordFailure()
{
    ++m_failures;
    if (m_failures >= freeTries) {
        // 30 s, 60 s, 120 s ... doubling per further wrong try, capped at 15 min.
        const int step = std::min(m_failures - freeTries, 10);
        const qint64 secs = std::min<qint64>(qint64(firstLockoutSec) << step, maxLockoutSec);
        m_lockedUntil = now() + secs;
    }
    save();  // the count must outlive a restart; if the disk refuses, the in-memory count still holds
    emit lockoutChanged();
    updateTicker();
}

bool LockPin::prepare(Kind kind, const QString &oldPin, const QString &newPin, Job &job) const
{
    job = Job();
    job.kind = kind;
    // A malformed input (empty, too short or long, not digits) cannot be the PIN: refuse it without
    // hashing and without counting a wrong try, so a stray tap never eats into the 5 free tries.
    if (kind == Set && !validPin(newPin))
        return false;
    // Verify and Clear always check the old PIN; Set only when there is one to change.
    if (kind != Set || m_state != None) {
        if (!validPin(oldPin))
            return false;
        // lockoutSeconds() clamps a deadline the clock moved far away from before it is judged.
        if (m_state != Valid || lockoutSeconds() > 0)
            return false;  // no PIN / unknowable PIN / locked out: neither hashed nor counted
        job.checkOld = true;
        job.oldPin = oldPin.toUtf8();
        job.oldSalt = m_salt;
        job.oldIterations = m_iterations;
    }
    if (kind == Set) {
        job.deriveNew = true;
        job.newPin = newPin.toUtf8();
        quint32 words[saltBytes / 4];
        QRandomGenerator::system()->fillRange(words);
        job.newSalt = QByteArray(reinterpret_cast<const char *>(words), saltBytes);
    }
    return true;
}

LockPin::Result LockPin::compute(const Job &job)
{
    Result r;
    if (job.checkOld)
        r.oldKey = pbkdf2(job.oldPin, job.oldSalt, job.oldIterations);
    if (job.deriveNew)
        r.newKey = pbkdf2(job.newPin, job.newSalt, iterations);
    return r;
}

bool LockPin::finish(const Job &job, const Result &res)
{
    if (job.checkOld) {
        // The PIN was swapped or removed while the worker ran (a synchronous call on the same object):
        // the answer no longer belongs to what is stored.
        if (m_state != Valid || m_salt != job.oldSalt)
            return false;
        if (!constantTimeEqual(res.oldKey, m_hash)) {
            recordFailure();
            return false;
        }
        if (m_failures != 0 || m_lockedUntil != 0) {
            m_failures = 0;
            m_lockedUntil = 0;
            save();
            emit lockoutChanged();
            updateTicker();
        }
    }

    if (job.kind == Verify)
        return true;

    if (job.kind == Clear) {
        QFile::remove(m_path);
        if (QFile::exists(m_path))
            return false;
        m_state = None;
        m_salt.clear();
        m_hash.clear();
        m_failures = 0;
        m_lockedUntil = 0;
        emit hasPinChanged();
        emit lockoutChanged();
        updateTicker();
        return true;
    }

    const State oldState = m_state;
    const QByteArray oldSalt = m_salt, oldHash = m_hash;
    const int oldIterations = m_iterations;
    m_salt = job.newSalt;
    m_iterations = iterations;
    m_hash = res.newKey;
    m_failures = 0;
    m_lockedUntil = 0;
    m_state = Valid;
    if (!save()) {
        m_state = oldState;
        m_salt = oldSalt;
        m_hash = oldHash;
        m_iterations = oldIterations;
        return false;
    }
    if (oldState != Valid)
        emit hasPinChanged();
    return true;
}

bool LockPin::runSync(Kind kind, const QString &oldPin, const QString &newPin)
{
    if (kind == Clear && m_state == None)
        return true;  // nothing to clear
    Job job;
    if (!prepare(kind, oldPin, newPin, job))
        return false;
    return finish(job, compute(job));
}

void LockPin::emitResult(Kind kind, bool ok)
{
    switch (kind) {
    case Verify: emit verified(ok); break;
    case Set: emit pinSet(ok); break;
    case Clear: emit pinCleared(ok); break;
    }
}

void LockPin::runAsync(Kind kind, const QString &oldPin, const QString &newPin)
{
    // One at a time: a second call while the first derives would race on the counted tries.
    Job job;
    bool answerNow = false, answer = false;
    if (m_worker) {
        answerNow = true;
    } else if (kind == Clear && m_state == None) {
        answerNow = answer = true;
    } else if (!prepare(kind, oldPin, newPin, job)) {
        answerNow = true;
    }
    if (answerNow) {
        QTimer::singleShot(0, this, [this, kind, answer] { emitResult(kind, answer); });
        return;
    }

    auto res = std::make_shared<Result>();
    QThread *t = QThread::create([job, res] { *res = compute(job); });
    t->setParent(this);
    connect(t, &QThread::finished, this, [this, t, job, res, kind] {
        m_worker = nullptr;
        const bool ok = finish(job, *res);
        t->deleteLater();
        emit busyChanged();
        emitResult(kind, ok);
    });
    m_worker = t;
    t->start();
    emit busyChanged();
}

bool LockPin::verify(const QString &pin)
{
    return runSync(Verify, pin, QString());
}

bool LockPin::setPin(const QString &oldPin, const QString &newPin)
{
    return runSync(Set, oldPin, newPin);
}

bool LockPin::clearPin(const QString &oldPin)
{
    return runSync(Clear, oldPin, QString());
}

void LockPin::verifyAsync(const QString &pin)
{
    runAsync(Verify, pin, QString());
}

void LockPin::setPinAsync(const QString &oldPin, const QString &newPin)
{
    runAsync(Set, oldPin, newPin);
}

void LockPin::clearPinAsync(const QString &oldPin)
{
    runAsync(Clear, oldPin, QString());
}
