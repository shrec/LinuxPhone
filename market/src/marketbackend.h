#pragma once
#include <QAbstractItemModel>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <functional>

class QProcess;

// One row of the search result: an app listing from `revive-market search --json`.
struct MarketApp {
    QString name, appId, summary, npub, pubkey;
    bool trusted = false;
};

class MarketAppModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Role { NameRole = Qt::UserRole + 1, AppIdRole, SummaryRole, NpubRole, PubkeyRole, TrustedRole };
    explicit MarketAppModel(QObject *parent = nullptr) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_apps.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void setApps(const QList<MarketApp> &apps);
    // The author's npub as the search listed it, or an empty string.
    QString npubFor(const QString &appId, const QString &pubkey) const;

private:
    QList<MarketApp> m_apps;
};

// The App Market's front end over the command line: it runs `revive-market --json` and `revive-android`
// with QProcess and parses their output. No network and no Nostr code lives here.
class MarketBackend : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QStringList command READ command WRITE setCommand NOTIFY commandChanged)
    Q_PROPERTY(QStringList androidCommand READ androidCommand WRITE setAndroidCommand NOTIFY androidCommandChanged)
    Q_PROPERTY(QAbstractItemModel *apps READ apps CONSTANT)
    Q_PROPERTY(QVariantMap app READ app NOTIFY appChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool installing READ installing NOTIFY installingChanged)
    Q_PROPERTY(bool installed READ installed NOTIFY installedChanged)
    Q_PROPERTY(bool appInstalled READ appInstalled NOTIFY appInstalledChanged)
    Q_PROPERTY(QString installLog READ installLog NOTIFY installLogChanged)
    Q_PROPERTY(QString installError READ installError NOTIFY installErrorChanged)
    Q_PROPERTY(QString installAppId READ installAppId NOTIFY installTargetChanged)
    Q_PROPERTY(QString installPackage READ installPackage NOTIFY installTargetChanged)
    Q_PROPERTY(QString permissionsPackage READ permissionsPackage NOTIFY permissionsChanged)
    Q_PROPERTY(QStringList requestedGroups READ requestedGroups NOTIFY permissionsChanged)
    Q_PROPERTY(QStringList grantedGroups READ grantedGroups NOTIFY permissionsChanged)
    Q_PROPERTY(QStringList unavailableGroups READ unavailableGroups NOTIFY permissionsChanged)
    Q_PROPERTY(QVariantList trustKeys READ trustKeys NOTIFY trustChanged)
    Q_PROPERTY(bool hasKey READ hasKey NOTIFY keyChanged)
    Q_PROPERTY(QString ownNpub READ ownNpub NOTIFY keyChanged)
    Q_PROPERTY(QString keyError READ keyError NOTIFY keyErrorChanged)
    Q_PROPERTY(bool reviewing READ reviewing NOTIFY reviewChanged)
    Q_PROPERTY(bool reviewSent READ reviewSent NOTIFY reviewChanged)
    Q_PROPERTY(QString reviewAppId READ reviewAppId NOTIFY reviewChanged)
    Q_PROPERTY(QString reviewError READ reviewError NOTIFY reviewChanged)
    Q_PROPERTY(QString reviewLog READ reviewLog NOTIFY reviewLogChanged)
public:
    explicit MarketBackend(QObject *parent = nullptr);

    QStringList command() const { return m_command; }
    void setCommand(const QStringList &c);
    QStringList androidCommand() const { return m_androidCommand; }
    void setAndroidCommand(const QStringList &c);
    QAbstractItemModel *apps() { return m_apps; }
    // App detail: appId, authorHex, npub, name, summary, version, size, url, hasScore, score (null without
    // one), trusted/second/others {count, mean}, trustedReviews [{npub, rating, text}].
    QVariantMap app() const { return m_app; }
    bool busy() const { return m_running > 0; }
    QString error() const { return m_error; }
    bool installing() const { return m_installing; }
    bool installed() const { return m_installed; }
    // The app that is loaded (app()) is installed. Unlike installed(), which follows the install target, this
    // is about the loaded app alone, also while another app is being installed.
    bool appInstalled() const { return m_appInstalled; }
    QString installLog() const { return m_log; }
    // Why the last install failed. It belongs to installAppId(): a page shows it only for its own app.
    QString installError() const { return m_installError; }
    // The app (and its Android package, which equals the app id) that installing/installed/installLog and
    // installError belong to; empty when none. A page must show them only when this is its own app.
    QString installAppId() const { return m_installApp; }
    QString installPackage() const { return m_installPackage; }
    // The package that requestedGroups/grantedGroups/unavailableGroups were read for; empty when none.
    QString permissionsPackage() const { return m_permPackage; }
    QStringList requestedGroups() const { return m_requested; }
    QStringList grantedGroups() const { return m_granted; }
    QStringList unavailableGroups() const { return m_unavailable; }
    QVariantList trustKeys() const { return m_trust; }
    // You have a key (`key show` found one). False also while that has not been asked yet.
    bool hasKey() const { return m_hasKey; }
    QString ownNpub() const { return m_ownNpub; }
    // Why the last `key new` failed; independent of any review. Empty when none (or when a key was found since).
    QString keyError() const { return m_keyError; }
    bool reviewing() const { return m_reviewing; }
    // The last review was sent (for reviewAppId()).
    bool reviewSent() const { return m_reviewSent; }
    // The app that reviewing/reviewSent/reviewError/reviewLog belong to; empty when none. A page shows them only
    // when this is its own app.
    QString reviewAppId() const { return m_reviewApp; }
    QString reviewError() const { return m_reviewError; }
    QString reviewLog() const { return m_reviewLog; }

    Q_INVOKABLE void search(const QString &text);
    Q_INVOKABLE void loadApp(const QString &appId, const QString &authorHex);
    Q_INVOKABLE void install(const QString &appId, const QString &authorHex);
    Q_INVOKABLE void permissions(const QString &package);
    Q_INVOKABLE void grant(const QString &package, const QString &group);
    Q_INVOKABLE void revoke(const QString &package, const QString &group);
    Q_INVOKABLE void clearError();
    // The people whose reviews count: `revive-market trust list --json`, then trustKeys. Errors go to error().
    Q_INVOKABLE void trustList();
    // `trust add|remove KEY` (an npub or 64 hex characters); on success the list (and the reviews of the loaded
    // app, whose score changes with it) is reloaded. Errors go to error(). Ignored while another edit runs.
    Q_INVOKABLE void trustAdd(const QString &npubOrHex);
    Q_INVOKABLE void trustRemove(const QString &npubOrHex);
    // `key show --json`: sets hasKey/ownNpub. A missing key is not an error. Does nothing while a key is being
    // created (createKey asks again itself when it is done).
    Q_INVOKABLE void checkKey();
    // `key new` (never --force: an existing key is not replaced), then `key show`. It runs in a slot of its own, so
    // that checkKey cannot kill it; a second call while it runs is ignored. keyCreated is emitted once per run.
    // A failure goes to keyError(), not to a review.
    Q_INVOKABLE void createKey();
    // `review APP --author HEX --rating N [--text T]`. The tool signs with your key and publishes; its output
    // lines stream into reviewLog while it runs. On success the reviews of the loaded app are reloaded.
    Q_INVOKABLE void review(const QString &appId, const QString &authorHex, int rating, const QString &text);
    // Asks the on-screen keyboard (phosh-osk-stevia, sm.puri.OSK0 on the session bus) to hide: Qt's
    // inputMethod.hide() does not close it. Asynchronous; does nothing when the bus or the service is missing.
    Q_INVOKABLE void hideKeyboard();

    // Pure parsers, public so the tests can reach them. On failure `error` is set to a readable text.
    static QList<MarketApp> parseSearch(const QByteArray &json, QString *error);
    static QVariantMap parseDetail(const QByteArray &fetchJson, const QByteArray &reviewsJson, QString *error);
    static bool parsePermissions(const QString &text, QStringList *requested, QStringList *granted,
                                 QStringList *unavailable);
    // `trust list --json`: [{npub, hex, note}] (note is "" unless the tool gives one). Your own key is not in it.
    static QVariantList parseTrustList(const QByteArray &json, QString *error);
    // `key show --json`: {npub, hex}.
    static QVariantMap parseKey(const QByteArray &json, QString *error);

signals:
    void commandChanged();
    void androidCommandChanged();
    void appChanged();
    void busyChanged();
    void errorChanged();
    void installingChanged();
    void installedChanged();
    void appInstalledChanged();
    void installLogChanged();
    void installErrorChanged();
    void installTargetChanged();
    void permissionsChanged();
    void searchFinished(bool ok);
    void appLoaded(bool ok);
    void installFinished(bool ok);
    void permissionsFinished(bool ok);
    void trustChanged();
    void keyChanged();
    void keyErrorChanged();
    void reviewChanged();
    void reviewLogChanged();
    void trustListFinished(bool ok);
    // `error` is the readable reason when !ok (the same text as error()), empty on success.
    void trustEditFinished(bool ok, const QString &error);
    void keyChecked(bool hasKey);
    void keyCreated(bool ok);
    void reviewFinished(bool ok);

private:
    // What a finished process left behind.
    struct Result {
        bool ok = false;
        QByteArray out;
        QString error;  // readable, set when !ok
    };
    // KeyCreateSlot is apart from KeySlot: a `key show` (a page opening) must never kill a `key new` that runs.
    enum Slot { SearchSlot, DetailSlot, InstallSlot, PermissionsSlot, TrustListSlot, TrustEditSlot, ReviewSlot, KeySlot,
                KeyCreateSlot, SlotCount };

    // Runs base + args. `done` is called exactly once, also when the program cannot start. A newer run in the
    // same slot replaces a running one (the old one is killed and its `done` never called). `onLine`, when
    // given, gets every output line (stdout and stderr) while the process runs.
    void run(Slot slot, const QStringList &base, const QStringList &args, std::function<void(const Result &)> done,
             std::function<void(const QString &)> onLine = {});
    static Result resultOf(QProcess *p);
    void setError(const QString &e);
    void setRunning(int delta);
    void setInstallState(bool installing, bool installed);
    void setAppInstalled(bool installed);
    void setInstallError(const QString &e);
    void setInstallTarget(const QString &appId, const QString &package);
    // Parses revive-android's permission text into the three lists (for `package`); false when it is not such a text.
    bool storePermissions(const QString &package, const QByteArray &out);
    void clearPermissions();
    void runPermissions(const QString &package, const QStringList &extra);
    void loadReviews(const QString &appId, const QString &authorHex, const QByteArray &fetchJson);
    // Last step of loadApp: `revive-android permissions APP` exiting 0 means the app is installed.
    void checkInstalled(const QString &appId);
    // Reloads `reviews --json` of the loaded app and keeps everything else of it (after a review or a trust change).
    void refreshReviews();
    void editTrust(const QStringList &args);
    void runKeyShow(std::function<void()> after);
    void setKey(bool has, const QString &npub);
    void setKeyError(const QString &e);
    void resetReview();
    void finishReview(bool ok, const QString &error);

    QStringList m_command{QStringLiteral("revive-market")};
    QStringList m_androidCommand{QStringLiteral("revive-android")};
    MarketAppModel *m_apps;
    QVariantMap m_app;
    QByteArray m_fetchJson;  // `fetch --json` of the loaded app, kept so that the reviews can be reloaded alone
    QProcess *m_proc[SlotCount] = {};
    int m_loadSerial = 0;  // counts loadApp calls, so that a late "is it installed" answer can be dropped
    int m_running = 0;
    QString m_error;
    bool m_installing = false, m_installed = false;
    bool m_appInstalled = false;  // the loaded app is installed, whatever the install target is
    QString m_installApp, m_installPackage;  // the app that m_installing/m_installed/m_log/m_installError belong to
    QString m_installError;
    QString m_log;
    QString m_permPackage;  // the package the permission lists were read for
    QStringList m_requested, m_granted, m_unavailable;
    QVariantList m_trust;  // [{npub, hex, note}] from `trust list --json`
    bool m_keyKnown = false, m_hasKey = false, m_creatingKey = false;
    QString m_ownNpub, m_keyError;
    bool m_reviewing = false, m_reviewSent = false;
    QString m_reviewApp, m_reviewError, m_reviewLog;
};
