#pragma once
#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// The notifications the shell holds, newest first: the model behind org.freedesktop.Notifications.
// Pure logic on Qt6::Core, no D-Bus and no GUI, so it is unit-tested headless (tst_notifications).
//
// notify() follows the Notifications spec 1.2: a new notification gets an id above 0; a known
// replaces_id updates that entry in place (same row, same id); an unknown replaces_id is treated as a
// new notification. The body is reduced to plain text (the spec allows a little markup). At most
// kMaxEntries are kept: the oldest is dropped when one more arrives (closed() with reason 4).
//
// The list keeps an entry until it is closed (the user dismisses it, the app calls
// CloseNotification, clearAll()). expire_timeout is only the banner's: bannerTimeoutMs().
//
// Every removal emits closed(id, reason) so the D-Bus side can send NotificationClosed.
class NotificationModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        AppNameRole,
        SummaryRole,
        BodyRole,
        IconRole,
        ActionsRole,
        UrgencyRole,
        ExpireTimeoutRole,
        HasDefaultActionRole,
    };

    // The reasons NotificationClosed carries (spec 1.2).
    enum CloseReason : uint {
        Expired = 1,    // not used: the list keeps entries until they are dismissed
        Dismissed = 2,  // the user dismissed it (swipe, clear all, a tap that invoked the default action)
        Closed = 3,     // the application called CloseNotification
        Undefined = 4,  // anything else, here: dropped because the list was full
    };

    static constexpr int kMaxEntries = 50;
    static constexpr int kDefaultBannerMs = 5000;

    explicit NotificationModel(QObject *parent = nullptr);

    // Stores a notification and returns its id (above 0). `actions` is the spec's flat list
    // (key, label, key, label ...); a trailing key without a label is ignored. `urgency` is 0 low,
    // 1 normal, 2 critical (anything else is clamped). `expireTimeout` is in ms: -1 server default,
    // 0 never expires.
    uint notify(const QString &appName, uint replacesId, const QString &appIcon, const QString &summary,
                const QString &body, const QStringList &actions, int urgency, int expireTimeout);

    // Removes the entry with that id; false when there is none. Emits closed(id, reason).
    bool close(uint id, uint reason);
    // Removes every entry, newest first, each with closed(id, reason).
    void clearAll(uint reason = Dismissed);

    bool contains(uint id) const { return rowOfId(id) >= 0; }
    // The entry as a map with the role names as keys, empty when the id is unknown.
    Q_INVOKABLE QVariantMap entry(uint id) const;
    Q_INVOKABLE bool hasDefaultAction(uint id) const;

    // How long the banner stays up for an expire_timeout: -1 gives 5 s, 0 gives 0 (no auto-hide), a
    // positive value is used as it is; anything below -1 counts as -1.
    static int bannerTimeoutMs(int expireTimeout);
    // Body markup to plain text: tags are dropped, <br> becomes a line break, the XML entities
    // (&amp; &lt; &gt; &quot; &apos; and numeric ones) are decoded once.
    static QString stripMarkup(const QString &text);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void closed(uint id, uint reason);

private:
    struct Entry {
        uint id = 0;
        QString appName;
        QString summary;
        QString body;
        QString icon;
        QStringList actions;  // key, label pairs, flat
        int urgency = 1;
        int expireTimeout = -1;
    };

    int rowOfId(uint id) const;
    uint allocateId();
    void removeRow(int row, uint reason);
    static bool hasDefault(const Entry &entry);
    static QVariant roleValue(const Entry &entry, int role);

    QList<Entry> m_entries;  // newest first
    uint m_lastId = 0;
};
