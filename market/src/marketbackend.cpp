#include "marketbackend.h"
#include <QByteArray>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QLatin1Char>
#include <QLatin1String>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// ---------------------------------------------------------------- the search model

QVariant MarketAppModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_apps.size()) return {};
    const MarketApp &a = m_apps.at(index.row());
    switch (role) {
    case NameRole: return a.name;
    case AppIdRole: return a.appId;
    case SummaryRole: return a.summary;
    case NpubRole: return a.npub;
    case PubkeyRole: return a.pubkey;
    case TrustedRole: return a.trusted;
    }
    return {};
}

QHash<int, QByteArray> MarketAppModel::roleNames() const
{
    return {{NameRole, "name"}, {AppIdRole, "appId"}, {SummaryRole, "summary"},
            {NpubRole, "npub"}, {PubkeyRole, "pubkey"}, {TrustedRole, "trusted"}};
}

void MarketAppModel::setApps(const QList<MarketApp> &apps)
{
    beginResetModel();
    m_apps = apps;
    endResetModel();
}

QString MarketAppModel::npubFor(const QString &appId, const QString &pubkey) const
{
    for (const MarketApp &a : m_apps)
        if (a.appId == appId && a.pubkey == pubkey) return a.npub;
    return QString();
}

// ---------------------------------------------------------------- JSON helpers

static QJsonValue member(const QJsonObject &o, const char *key) { return o.value(QLatin1String(key)); }

// The first value of a Nostr tag: ["size", "1234"] -> "1234".
static QString tagValue(const QJsonObject &event, const char *name)
{
    const QJsonArray tags = member(event, "tags").toArray();
    for (const QJsonValue &t : tags) {
        const QJsonArray a = t.toArray();
        if (a.size() >= 2 && a.at(0).toString() == QLatin1String(name)) return a.at(1).toString();
    }
    return QString();
}

static QVariant numberOrNull(const QJsonValue &v) { return v.isDouble() ? QVariant(v.toDouble()) : QVariant(); }

static QVariantMap groupSummary(const QJsonObject &g)
{
    QVariantMap m;
    m.insert(QStringLiteral("count"), member(g, "count").toInt());
    m.insert(QStringLiteral("mean"), numberOrNull(member(g, "mean")));
    return m;
}

static bool parseDocument(const QByteArray &json, QJsonDocument *doc)
{
    QJsonParseError pe;
    *doc = QJsonDocument::fromJson(json, &pe);
    return pe.error == QJsonParseError::NoError;
}

// ---------------------------------------------------------------- parsers

QList<MarketApp> MarketBackend::parseSearch(const QByteArray &json, QString *error)
{
    const QString bad = tr("The market answered with something that is not valid search JSON");
    QJsonDocument doc;
    if (!parseDocument(json, &doc) || !doc.isObject() || !member(doc.object(), "apps").isArray()) {
        *error = bad;
        return {};
    }
    QList<MarketApp> apps;
    const QJsonArray rows = member(doc.object(), "apps").toArray();
    for (const QJsonValue &v : rows) {
        const QJsonObject o = v.toObject();
        MarketApp a;
        a.appId = member(o, "app_id").toString();
        if (a.appId.isEmpty()) {
            *error = bad;
            return {};
        }
        a.name = member(o, "name").toString();
        if (a.name.isEmpty()) a.name = a.appId;
        a.summary = member(o, "summary").toString();
        a.npub = member(o, "npub").toString();
        a.pubkey = member(o, "pubkey").toString();
        a.trusted = member(o, "trusted").toBool();
        apps.append(a);
    }
    return apps;
}

QVariantMap MarketBackend::parseDetail(const QByteArray &fetchJson, const QByteArray &reviewsJson, QString *error)
{
    const QString bad = tr("The market answered with something that is not valid app JSON");
    QJsonDocument fetched, reviews;
    if (!parseDocument(fetchJson, &fetched) || !fetched.isArray() || !parseDocument(reviewsJson, &reviews)
        || !reviews.isObject()) {
        *error = bad;
        return {};
    }
    // fetch --json is the three signed events of a release: asset (3063), release (30063), app (32267).
    QJsonObject asset, appEvent;
    const QJsonArray events = fetched.array();
    for (const QJsonValue &v : events) {
        const QJsonObject e = v.toObject();
        const int kind = member(e, "kind").toInt();
        if (kind == 3063) asset = e;
        else if (kind == 32267) appEvent = e;
    }
    const QJsonObject r = reviews.object();
    if (asset.isEmpty() || appEvent.isEmpty() || !r.contains(QLatin1String("score"))
        || !member(r, "trusted").isObject()) {
        *error = bad;
        return {};
    }

    QVariantMap m;
    m.insert(QStringLiteral("appId"), tagValue(appEvent, "d"));
    m.insert(QStringLiteral("authorHex"), member(appEvent, "pubkey").toString());
    const QString name = tagValue(appEvent, "name");
    m.insert(QStringLiteral("name"), name.isEmpty() ? tagValue(appEvent, "d") : name);
    m.insert(QStringLiteral("summary"), tagValue(appEvent, "summary"));
    m.insert(QStringLiteral("version"), tagValue(asset, "version"));
    m.insert(QStringLiteral("size"), QVariant::fromValue<qlonglong>(tagValue(asset, "size").toLongLong()));
    m.insert(QStringLiteral("url"), tagValue(asset, "url"));

    // The score is the personal web-of-trust score; null means nobody the user trusts has reviewed the app.
    // There is no global average anywhere in this model.
    const QJsonValue score = member(r, "score");
    m.insert(QStringLiteral("hasScore"), score.isDouble());
    m.insert(QStringLiteral("score"), numberOrNull(score));
    const QJsonObject trusted = member(r, "trusted").toObject();
    m.insert(QStringLiteral("trusted"), groupSummary(trusted));
    m.insert(QStringLiteral("second"), groupSummary(member(r, "second").toObject()));
    m.insert(QStringLiteral("others"), groupSummary(member(r, "others").toObject()));
    QVariantList list;
    const QJsonArray rows = member(trusted, "reviews").toArray();
    for (const QJsonValue &v : rows) {
        const QJsonObject o = v.toObject();
        QVariantMap review;
        review.insert(QStringLiteral("npub"), member(o, "npub").toString());
        review.insert(QStringLiteral("rating"), member(o, "rating").toInt());
        review.insert(QStringLiteral("text"), member(o, "text").toString());
        list.append(review);
    }
    m.insert(QStringLiteral("trustedReviews"), list);
    return m;
}

static QStringList splitGroups(const QString &values)
{
    static const QStringList known{QStringLiteral("network"), QStringLiteral("camera"), QStringLiteral("microphone"),
                                   QStringLiteral("files"),   QStringLiteral("location"), QStringLiteral("contacts")};
    QStringList out;
    const QStringList parts = values.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &p : parts) {
        QString g = p.trimmed().toLower();
        if (g == QLatin1String("audio")) g = QStringLiteral("microphone");  // the old name of `microphone`
        if (known.contains(g) && !out.contains(g)) out << g;  // "none" and "nothing that needs a grant" fall out
    }
    return out;
}

// This is revive-android's text format, not JSON (tools/atl/revive-android, out_groups):
//   Requests: network, camera, location      ("nothing that needs a grant" when empty)
//   Granted: network                         ("none" when empty)
//   Not available in the sandbox: location   (only when location or contacts are requested)
// `grant` and `revoke` print one more line first ("Granted network for ..."), which has no colon after
// "Granted" and is ignored. Returns false when neither the Requests nor the Granted line is there.
bool MarketBackend::parsePermissions(const QString &text, QStringList *requested, QStringList *granted,
                                     QStringList *unavailable)
{
    static const QStringList grantable{QStringLiteral("network"), QStringLiteral("camera"),
                                       QStringLiteral("microphone"), QStringLiteral("files")};
    requested->clear();
    granted->clear();
    unavailable->clear();
    bool found = false;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1String("Requests:"))) {
            found = true;
            for (const QString &g : splitGroups(line.mid(9))) {
                if (grantable.contains(g)) requested->append(g);
                else if (!unavailable->contains(g)) unavailable->append(g);
            }
        } else if (line.startsWith(QLatin1String("Granted:"))) {
            found = true;
            *granted = splitGroups(line.mid(8));
        } else if (line.startsWith(QLatin1String("Not available in the sandbox:"))) {
            for (const QString &g : splitGroups(line.mid(29)))
                if (!unavailable->contains(g)) unavailable->append(g);
        }
    }
    return found;
}

QVariantList MarketBackend::parseTrustList(const QByteArray &json, QString *error)
{
    const QString bad = tr("The market answered with something that is not a valid trust list");
    QJsonDocument doc;
    if (!parseDocument(json, &doc) || !doc.isObject() || !member(doc.object(), "keys").isArray()) {
        *error = bad;
        return {};
    }
    QVariantList list;
    const QJsonArray rows = member(doc.object(), "keys").toArray();
    for (const QJsonValue &v : rows) {
        const QJsonObject o = v.toObject();
        const QString npub = member(o, "npub").toString();
        const QString hex = member(o, "hex").toString();
        if (npub.isEmpty() && hex.isEmpty()) {
            *error = bad;
            return {};
        }
        QVariantMap m;
        m.insert(QStringLiteral("npub"), npub.isEmpty() ? hex : npub);
        m.insert(QStringLiteral("hex"), hex);
        m.insert(QStringLiteral("note"), member(o, "note").toString());
        list.append(m);
    }
    return list;
}

QVariantMap MarketBackend::parseKey(const QByteArray &json, QString *error)
{
    QJsonDocument doc;
    if (!parseDocument(json, &doc) || !doc.isObject() || member(doc.object(), "npub").toString().isEmpty()) {
        *error = tr("The market answered with something that is not a valid key");
        return {};
    }
    QVariantMap m;
    m.insert(QStringLiteral("npub"), member(doc.object(), "npub").toString());
    m.insert(QStringLiteral("hex"), member(doc.object(), "hex").toString());
    return m;
}

// ---------------------------------------------------------------- backend

// REVIVE_MARKET_COMMAND / REVIVE_ANDROID_COMMAND replace the default programs: a command line (arguments are
// separated by spaces, "double quotes" keep a space inside one). The smoke test of the UI uses them to run the
// app against market/tests/fake-tool.py; the QML never sets `command` itself.
static QStringList commandFromEnvironment(const char *name, const QStringList &fallback)
{
    const QString text = QString::fromLocal8Bit(qgetenv(name)).trimmed();
    if (text.isEmpty()) return fallback;
    const QStringList argv = QProcess::splitCommand(text);
    return argv.isEmpty() ? fallback : argv;
}

MarketBackend::MarketBackend(QObject *parent) : QObject(parent), m_apps(new MarketAppModel(this))
{
    m_command = commandFromEnvironment("REVIVE_MARKET_COMMAND", m_command);
    m_androidCommand = commandFromEnvironment("REVIVE_ANDROID_COMMAND", m_androidCommand);
}

void MarketBackend::setCommand(const QStringList &c)
{
    if (c == m_command) return;
    m_command = c;
    emit commandChanged();
}

void MarketBackend::setAndroidCommand(const QStringList &c)
{
    if (c == m_androidCommand) return;
    m_androidCommand = c;
    emit androidCommandChanged();
}

void MarketBackend::setError(const QString &e)
{
    if (e == m_error) return;
    m_error = e;
    emit errorChanged();
}

void MarketBackend::clearError() { setError(QString()); }

void MarketBackend::hideKeyboard()
{
    // Same call as shell/src/osk.cpp. No isServiceRegistered() check: it blocks. A missing bus gives an
    // invalid pending call and a missing service an error reply that nobody reads; neither is a problem.
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return;
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("sm.puri.OSK0"), QStringLiteral("/sm/puri/OSK0"), QStringLiteral("sm.puri.OSK0"),
        QStringLiteral("SetVisible"));
    msg << false;
    bus.asyncCall(msg);
}

void MarketBackend::setRunning(int delta)
{
    const bool before = busy();
    m_running += delta;
    if (busy() != before) emit busyChanged();
}

void MarketBackend::setInstallState(bool installing, bool installed)
{
    if (m_installing != installing) {
        m_installing = installing;
        emit installingChanged();
    }
    if (m_installed != installed) {
        m_installed = installed;
        emit installedChanged();
    }
}

void MarketBackend::setAppInstalled(bool installed)
{
    if (m_appInstalled == installed) return;
    m_appInstalled = installed;
    emit appInstalledChanged();
}

void MarketBackend::setInstallError(const QString &e)
{
    if (e == m_installError) return;
    m_installError = e;
    emit installErrorChanged();
}

void MarketBackend::setInstallTarget(const QString &appId, const QString &package)
{
    if (m_installApp == appId && m_installPackage == package) return;
    m_installApp = appId;
    m_installPackage = package;
    emit installTargetChanged();
}

MarketBackend::Result MarketBackend::resultOf(QProcess *p)
{
    Result r;
    r.out = p->readAllStandardOutput();
    const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed();
    const QString name = QFileInfo(p->program()).fileName();
    if (p->error() == QProcess::FailedToStart) {
        r.error = tr("Cannot run %1: %2").arg(name, p->errorString());
        return r;
    }
    if (p->exitStatus() != QProcess::NormalExit) {
        r.error = tr("%1 stopped unexpectedly").arg(name);
        return r;
    }
    if (p->exitCode() != 0) {
        r.error = tr("%1 failed (exit code %2)").arg(name).arg(p->exitCode());
        const QString last = err.section(QLatin1Char('\n'), -1).trimmed();
        if (!last.isEmpty()) r.error += QStringLiteral(": ") + last;
        return r;
    }
    r.ok = true;
    return r;
}

void MarketBackend::run(Slot slot, const QStringList &base, const QStringList &args,
                        std::function<void(const Result &)> done, std::function<void(const QString &)> onLine)
{
    if (QProcess *old = m_proc[slot]) {  // a newer request replaces the one still running
        m_proc[slot] = nullptr;
        old->disconnect(this);
        old->kill();
        old->deleteLater();
        setRunning(-1);
    }
    if (base.isEmpty()) {
        Result r;
        r.error = tr("No command is configured");
        done(r);
        return;
    }
    auto *p = new QProcess(this);
    m_proc[slot] = p;
    setRunning(+1);
    p->setProgram(base.first());
    p->setArguments(base.mid(1) + args);

    // Complete lines from both channels; `all` also flushes a last line that has no newline.
    auto emitLines = [p, onLine](bool all) {
        if (!onLine) return;
        const QProcess::ProcessChannel channels[] = {QProcess::StandardOutput, QProcess::StandardError};
        for (QProcess::ProcessChannel ch : channels) {
            p->setReadChannel(ch);
            while (p->canReadLine()) {
                const QString l = QString::fromUtf8(p->readLine()).trimmed();
                if (!l.isEmpty()) onLine(l);
            }
            if (all) {
                const QString l = QString::fromUtf8(p->readAll()).trimmed();
                if (!l.isEmpty()) onLine(l);
            }
        }
    };
    // Runs once: a program that cannot start reports errorOccurred only, any other end reports finished.
    auto finish = [this, slot, p, done, emitLines] {
        if (m_proc[slot] != p) return;
        m_proc[slot] = nullptr;
        emitLines(true);
        const Result r = resultOf(p);
        p->deleteLater();
        setRunning(-1);
        done(r);
    };
    connect(p, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) finish();
    });
    connect(p, &QProcess::finished, this, [finish](int, QProcess::ExitStatus) { finish(); });
    if (onLine) {
        connect(p, &QProcess::readyReadStandardOutput, this, [emitLines] { emitLines(false); });
        connect(p, &QProcess::readyReadStandardError, this, [emitLines] { emitLines(false); });
    }
    p->start();
}

void MarketBackend::search(const QString &text)
{
    clearError();
    QStringList args{QStringLiteral("search"), QStringLiteral("--json")};
    if (!text.trimmed().isEmpty()) args << QStringLiteral("--") << text.trimmed();
    run(SearchSlot, m_command, args, [this](const Result &r) {
        if (!r.ok) {
            m_apps->setApps({});
            setError(r.error);
            emit searchFinished(false);
            return;
        }
        QString e;
        const QList<MarketApp> apps = parseSearch(r.out, &e);
        if (!e.isEmpty()) {
            m_apps->setApps({});
            setError(e);
            emit searchFinished(false);
            return;
        }
        m_apps->setApps(apps);
        emit searchFinished(true);
    });
}

void MarketBackend::loadApp(const QString &appId, const QString &authorHex)
{
    clearError();
    ++m_loadSerial;
    if (!m_app.isEmpty()) {
        m_app.clear();
        emit appChanged();
    }
    setAppInstalled(false);  // checkInstalled finds out for the app that is opened now
    if (!m_installing) {  // a running install keeps its state (and its app id); anything else starts over
        setInstallTarget(QString(), QString());
        setInstallState(false, false);
        setInstallError(QString());
        if (!m_log.isEmpty()) {
            m_log.clear();
            emit installLogChanged();
        }
    }
    clearPermissions();
    m_fetchJson.clear();
    resetReview();
    run(DetailSlot, m_command,
        {QStringLiteral("fetch"), appId, QStringLiteral("--author"), authorHex, QStringLiteral("--json")},
        [this, appId, authorHex](const Result &r) {
            if (!r.ok) {
                setError(r.error);
                emit appLoaded(false);
                return;
            }
            m_fetchJson = r.out;
            loadReviews(appId, authorHex, r.out);
        });
}

void MarketBackend::loadReviews(const QString &appId, const QString &authorHex, const QByteArray &fetchJson)
{
    run(DetailSlot, m_command,
        {QStringLiteral("reviews"), appId, QStringLiteral("--author"), authorHex, QStringLiteral("--json")},
        [this, appId, authorHex, fetchJson](const Result &r) {
            if (!r.ok) {
                setError(r.error);
                emit appLoaded(false);
                return;
            }
            QString e;
            QVariantMap detail = parseDetail(fetchJson, r.out, &e);
            if (!e.isEmpty()) {
                setError(e);
                emit appLoaded(false);
                return;
            }
            detail.insert(QStringLiteral("npub"), m_apps->npubFor(appId, authorHex));
            m_app = detail;
            emit appChanged();
            checkInstalled(appId);  // emits appLoaded(true)
        });
}

void MarketBackend::install(const QString &appId, const QString &authorHex)
{
    if (m_installing) return;
    clearError();
    setInstallError(QString());
    m_log.clear();
    emit installLogChanged();
    setInstallTarget(appId, appId);  // the package of an app is its app id
    setInstallState(true, false);
    // No --grant: the app starts with nothing, permissions are granted afterwards.
    run(InstallSlot, m_command,
        {QStringLiteral("install"), appId, QStringLiteral("--author"), authorHex},
        [this, appId](const Result &r) {
            if (r.ok) {
                setInstallState(false, true);
                if (m_app.value(QStringLiteral("appId")).toString() == appId) setAppInstalled(true);
                emit installFinished(true);
                return;
            }
            QString message = r.error;
            const QString last = m_log.section(QLatin1Char('\n'), -1).trimmed();
            if (!last.isEmpty() && !message.contains(last)) message += QStringLiteral(": ") + last;
            // Not the shared error: it belongs to the app that was being installed, whatever page is open now.
            setInstallError(message);
            setInstallState(false, false);
            emit installFinished(false);
        },
        [this](const QString &line) {
            if (!m_log.isEmpty()) m_log += QLatin1Char('\n');
            m_log += line;
            emit installLogChanged();
        });
}

void MarketBackend::permissions(const QString &package) { runPermissions(package, {}); }

void MarketBackend::grant(const QString &package, const QString &group)
{
    runPermissions(package, {QStringLiteral("grant"), group});
}

void MarketBackend::revoke(const QString &package, const QString &group)
{
    runPermissions(package, {QStringLiteral("revoke"), group});
}

bool MarketBackend::storePermissions(const QString &package, const QByteArray &out)
{
    QStringList requested, granted, unavailable;
    if (!parsePermissions(QString::fromUtf8(out), &requested, &granted, &unavailable)) return false;
    m_permPackage = package;
    m_requested = requested;
    m_granted = granted;
    m_unavailable = unavailable;
    emit permissionsChanged();
    return true;
}

void MarketBackend::clearPermissions()
{
    m_permPackage.clear();
    m_requested.clear();
    m_granted.clear();
    m_unavailable.clear();
    emit permissionsChanged();
}

void MarketBackend::runPermissions(const QString &package, const QStringList &extra)
{
    clearError();
    run(PermissionsSlot, m_androidCommand, QStringList{QStringLiteral("permissions"), package} + extra,
        [this, package](const Result &r) {
            if (!r.ok) {
                setError(r.error);
                emit permissionsFinished(false);
                return;
            }
            if (!storePermissions(package, r.out)) {
                setError(tr("revive-android answered with something that is not a permission list"));
                emit permissionsFinished(false);
                return;
            }
            emit permissionsFinished(true);
        });
}

void MarketBackend::checkInstalled(const QString &appId)
{
    // Exit 0 means installed (the package of an app is its app id); any failure just means "not installed"
    // here, it is not an error of the page: revive-android says what is wrong when the user installs. The
    // check also runs while another app is being installed: it only sets appInstalled (and the permission
    // lists) for the loaded app and leaves the install target alone.
    const int serial = m_loadSerial;
    run(PermissionsSlot, m_androidCommand, {QStringLiteral("permissions"), appId}, [this, appId, serial](const Result &r) {
        if (serial != m_loadSerial) return;  // another app was opened since: this answer is about the old one
        // A running install of this very app owns the answer: its package may be only half there.
        const bool ownInstallRunning = m_installing && m_installApp == appId;
        if (r.ok && !ownInstallRunning) {
            setAppInstalled(true);
            if (!storePermissions(appId, r.out)) clearPermissions();
            if (!m_installing) {
                setInstallTarget(appId, appId);
                setInstallState(false, true);
            }
        }
        emit appLoaded(true);
    });
}

// ---------------------------------------------------------------- trust list, key, reviews

static QString noKeyMessage()
{
    return MarketBackend::tr("You have no key yet. Create one to sign your reviews.");
}

// `trust add|remove KEY`; a key that starts with '-' is put after "--" so that it is never read as an option.
static QStringList trustArgs(const char *verb, const QString &key)
{
    QStringList args{QStringLiteral("trust"), QLatin1String(verb)};
    if (key.startsWith(QLatin1Char('-'))) args << QStringLiteral("--");
    args << key;
    return args;
}

void MarketBackend::trustList()
{
    // No clearError() here: pages ask for the list in the background, and that must not hide another error.
    run(TrustListSlot, m_command, {QStringLiteral("trust"), QStringLiteral("list"), QStringLiteral("--json")},
        [this](const Result &r) {
            if (!r.ok) {
                setError(r.error);
                emit trustListFinished(false);
                return;
            }
            QString e;
            const QVariantList keys = parseTrustList(r.out, &e);
            if (!e.isEmpty()) {
                setError(e);
                emit trustListFinished(false);
                return;
            }
            m_trust = keys;
            emit trustChanged();
            emit trustListFinished(true);
        });
}

void MarketBackend::trustAdd(const QString &npubOrHex) { editTrust(trustArgs("add", npubOrHex.trimmed())); }

void MarketBackend::trustRemove(const QString &npubOrHex) { editTrust(trustArgs("remove", npubOrHex.trimmed())); }

void MarketBackend::editTrust(const QStringList &args)
{
    // One edit at a time: the file is rewritten as a whole. The caller still gets its answer, so that a page
    // never stays in its busy state.
    if (m_proc[TrustEditSlot]) {
        const QString message = tr("another change is still running");
        setError(message);
        emit trustEditFinished(false, message);
        return;
    }
    clearError();
    if (args.last().isEmpty()) {
        const QString message = tr("Enter an npub or a hex key");
        setError(message);
        emit trustEditFinished(false, message);
        return;
    }
    run(TrustEditSlot, m_command, args, [this](const Result &r) {
        if (!r.ok) {
            setError(r.error);
            emit trustEditFinished(false, r.error);
            return;
        }
        clearError();  // also the "another change is still running" of a second tap
        emit trustEditFinished(true, QString());
        trustList();
        refreshReviews();  // the score of the loaded app depends on whom you trust
    });
}

void MarketBackend::refreshReviews()
{
    if (m_app.isEmpty() || m_fetchJson.isEmpty()) return;
    const QString appId = m_app.value(QStringLiteral("appId")).toString();
    const QString authorHex = m_app.value(QStringLiteral("authorHex")).toString();
    const int serial = m_loadSerial;
    run(DetailSlot, m_command,
        {QStringLiteral("reviews"), appId, QStringLiteral("--author"), authorHex, QStringLiteral("--json")},
        [this, serial](const Result &r) {
            if (serial != m_loadSerial) return;  // another app was opened since
            if (!r.ok) {
                setError(r.error);
                return;
            }
            QString e;
            QVariantMap detail = parseDetail(m_fetchJson, r.out, &e);
            if (!e.isEmpty()) {
                setError(e);
                return;
            }
            detail.insert(QStringLiteral("npub"), m_app.value(QStringLiteral("npub")));
            m_app = detail;
            emit appChanged();
        });
}

void MarketBackend::setKey(bool has, const QString &npub)
{
    if (m_keyKnown && m_hasKey == has && m_ownNpub == npub) return;
    m_keyKnown = true;
    m_hasKey = has;
    m_ownNpub = npub;
    emit keyChanged();
}

void MarketBackend::runKeyShow(std::function<void()> after)
{
    run(KeySlot, m_command, {QStringLiteral("key"), QStringLiteral("show"), QStringLiteral("--json")},
        [this, after](const Result &r) {
            // Any failure means "no key" here; revive-market says what is wrong when the user creates one.
            bool has = false;
            QString npub;
            if (r.ok) {
                QString e;
                const QVariantMap key = parseKey(r.out, &e);
                if (e.isEmpty()) {
                    has = true;
                    npub = key.value(QStringLiteral("npub")).toString();
                }
            }
            setKey(has, npub);
            emit keyChecked(has);
            if (after) after();
        });
}

void MarketBackend::checkKey()
{
    // A key that is being created is asked for by createKey itself when `key new` is done; a `key show` that
    // overtakes it would only report "no key" and could finish after the real answer.
    if (m_creatingKey) return;
    setKeyError(QString());  // a page opening forgets the failure of an earlier `key new`
    runKeyShow({});
}

void MarketBackend::createKey()
{
    if (m_creatingKey) return;  // the run that is going on emits keyCreated
    m_creatingKey = true;
    setKeyError(QString());
    run(KeyCreateSlot, m_command, {QStringLiteral("key"), QStringLiteral("new")}, [this](const Result &r) {
        if (!r.ok) {
            m_creatingKey = false;
            setKeyError(r.error);
            emit keyCreated(false);
            return;
        }
        runKeyShow([this] {
            m_creatingKey = false;
            if (!m_hasKey) {
                setKeyError(tr("The key was created, but it could not be read back"));
            } else if (!m_reviewing && m_reviewError == noKeyMessage()) {
                // "You have no key yet" of a review that was refused is out of date now.
                m_reviewError.clear();
                emit reviewChanged();
            }
            emit keyCreated(m_hasKey);
        });
    });
}

void MarketBackend::setKeyError(const QString &e)
{
    if (e == m_keyError) return;
    m_keyError = e;
    emit keyErrorChanged();
}

void MarketBackend::resetReview()
{
    if (m_reviewing) return;  // a running review keeps its state, as a running install does
    const bool hadLog = !m_reviewLog.isEmpty();
    const bool changed = !m_reviewApp.isEmpty() || m_reviewSent || !m_reviewError.isEmpty();
    m_reviewApp.clear();
    m_reviewSent = false;
    m_reviewError.clear();
    m_reviewLog.clear();
    if (hadLog) emit reviewLogChanged();
    if (changed) emit reviewChanged();
}

void MarketBackend::finishReview(bool ok, const QString &error)
{
    m_reviewing = false;
    m_reviewSent = ok;
    m_reviewError = error;
    emit reviewChanged();
    emit reviewFinished(ok);
}

void MarketBackend::review(const QString &appId, const QString &authorHex, int rating, const QString &text)
{
    if (m_reviewing) return;
    const bool hadLog = !m_reviewLog.isEmpty();
    m_reviewLog.clear();
    if (hadLog) emit reviewLogChanged();
    m_reviewApp = appId;
    m_reviewSent = false;
    m_reviewError.clear();
    if (rating < 1 || rating > 5) {
        finishReview(false, tr("Choose 1 to 5 stars"));
        return;
    }
    if (m_keyKnown && !m_hasKey) {  // known to be missing: do not even start the tool
        finishReview(false, noKeyMessage());
        return;
    }
    m_reviewing = true;
    emit reviewChanged();
    QStringList args{QStringLiteral("review"), appId, QStringLiteral("--author"), authorHex,
                     QStringLiteral("--rating"), QString::number(rating)};
    const QString t = text.trimmed();
    if (!t.isEmpty()) {
        if (t.startsWith(QLatin1Char('-'))) args << QStringLiteral("--text=") + t;  // not read as an option
        else args << QStringLiteral("--text") << t;
    }
    run(ReviewSlot, m_command, args,
        [this](const Result &r) {
            if (r.ok) {
                finishReview(true, QString());
                refreshReviews();  // the new review is among the reviews of the loaded app, if you trust yourself
                return;
            }
            QString message = r.error;
            const QString last = m_reviewLog.section(QLatin1Char('\n'), -1).trimmed();
            if (!last.isEmpty() && !message.contains(last)) message += QStringLiteral(": ") + last;
            if (m_reviewLog.contains(QLatin1String("no key"), Qt::CaseInsensitive)) {
                setKey(false, QString());
                message = noKeyMessage();
            }
            finishReview(false, message);
        },
        [this](const QString &line) {
            if (!m_reviewLog.isEmpty()) m_reviewLog += QLatin1Char('\n');
            m_reviewLog += line;
            emit reviewLogChanged();
        });
}
