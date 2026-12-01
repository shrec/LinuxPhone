#include "notificationmodel.h"

NotificationModel::NotificationModel(QObject *parent) : QAbstractListModel(parent) {}

int NotificationModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_entries.size());
}

QHash<int, QByteArray> NotificationModel::roleNames() const
{
    // "id" is a reserved word in QML, so the id role is notifId.
    return {
        {IdRole, "notifId"},
        {AppNameRole, "appName"},
        {SummaryRole, "summary"},
        {BodyRole, "body"},
        {IconRole, "icon"},
        {ActionsRole, "actions"},
        {UrgencyRole, "urgency"},
        {ExpireTimeoutRole, "expireTimeout"},
        {HasDefaultActionRole, "hasDefault"},
    };
}

QVariant NotificationModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.parent().isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    return roleValue(m_entries.at(index.row()), role);
}

QVariant NotificationModel::roleValue(const Entry &entry, int role)
{
    switch (role) {
    case IdRole: return entry.id;
    case AppNameRole: return entry.appName;
    case SummaryRole: return entry.summary;
    case BodyRole: return entry.body;
    case IconRole: return entry.icon;
    case ActionsRole: return entry.actions;
    case UrgencyRole: return entry.urgency;
    case ExpireTimeoutRole: return entry.expireTimeout;
    case HasDefaultActionRole: return hasDefault(entry);
    default: return {};
    }
}

bool NotificationModel::hasDefault(const Entry &entry)
{
    for (qsizetype i = 0; i + 1 < entry.actions.size(); i += 2) {
        if (entry.actions.at(i) == QLatin1String("default"))
            return true;
    }
    return false;
}

int NotificationModel::rowOfId(uint id) const
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).id == id)
            return i;
    }
    return -1;
}

uint NotificationModel::allocateId()
{
    // Counts up from 1; after a wrap 0 is skipped (0 means "no notification" in the spec), and so is
    // an id that is still in the list.
    do {
        ++m_lastId;
        if (m_lastId == 0)
            m_lastId = 1;
    } while (rowOfId(m_lastId) >= 0);
    return m_lastId;
}

uint NotificationModel::notify(const QString &appName, uint replacesId, const QString &appIcon,
                               const QString &summary, const QString &body, const QStringList &actions,
                               int urgency, int expireTimeout)
{
    Entry entry;
    entry.appName = appName;
    entry.summary = summary;
    entry.body = stripMarkup(body);
    entry.icon = appIcon;
    entry.actions = actions;
    if (entry.actions.size() % 2 != 0)
        entry.actions.removeLast();  // a key without a label
    entry.urgency = qBound(0, urgency, 2);
    entry.expireTimeout = expireTimeout < -1 ? -1 : expireTimeout;

    const int row = replacesId != 0 ? rowOfId(replacesId) : -1;
    if (row >= 0) {
        entry.id = replacesId;
        m_entries[row] = entry;
        emit dataChanged(index(row), index(row));
        return entry.id;
    }

    entry.id = allocateId();
    beginInsertRows(QModelIndex(), 0, 0);
    m_entries.prepend(entry);
    endInsertRows();
    if (m_entries.size() > kMaxEntries)
        removeRow(int(m_entries.size()) - 1, Undefined);  // the oldest goes
    return entry.id;
}

void NotificationModel::removeRow(int row, uint reason)
{
    const uint id = m_entries.at(row).id;
    beginRemoveRows(QModelIndex(), row, row);
    m_entries.removeAt(row);
    endRemoveRows();
    emit closed(id, reason);
}

bool NotificationModel::close(uint id, uint reason)
{
    const int row = rowOfId(id);
    if (row < 0)
        return false;
    removeRow(row, reason);
    return true;
}

void NotificationModel::clearAll(uint reason)
{
    while (!m_entries.isEmpty())
        removeRow(0, reason);
}

QVariantMap NotificationModel::entry(uint id) const
{
    QVariantMap map;
    const int row = rowOfId(id);
    if (row < 0)
        return map;
    const QHash<int, QByteArray> names = roleNames();
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        map.insert(QString::fromLatin1(it.value()), roleValue(m_entries.at(row), it.key()));
    return map;
}

bool NotificationModel::hasDefaultAction(uint id) const
{
    const int row = rowOfId(id);
    return row >= 0 && hasDefault(m_entries.at(row));
}

int NotificationModel::bannerTimeoutMs(int expireTimeout)
{
    if (expireTimeout < 0)
        return kDefaultBannerMs;
    return expireTimeout;  // 0 stays 0: no auto-hide
}

// The text of one XML entity (the part between & and ;), empty when it is not one we know.
static QString decodeEntity(const QString &name)
{
    if (name == QLatin1String("amp")) return QStringLiteral("&");
    if (name == QLatin1String("lt")) return QStringLiteral("<");
    if (name == QLatin1String("gt")) return QStringLiteral(">");
    if (name == QLatin1String("quot")) return QStringLiteral("\"");
    if (name == QLatin1String("apos")) return QStringLiteral("'");
    if (name.size() >= 2 && name.at(0) == QLatin1Char('#')) {
        const bool hex = name.at(1) == QLatin1Char('x') || name.at(1) == QLatin1Char('X');
        bool ok = false;
        const uint code = name.mid(hex ? 2 : 1).toUInt(&ok, hex ? 16 : 10);
        if (ok && code > 0 && code <= 0x10FFFF && !(code >= 0xD800 && code <= 0xDFFF)) {
            const char32_t cp = char32_t(code);
            return QString::fromUcs4(&cp, 1);
        }
    }
    return QString();
}

QString NotificationModel::stripMarkup(const QString &text)
{
    QString out;
    out.reserve(text.size());
    const int n = int(text.size());
    int i = 0;
    while (i < n) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('<') && i + 1 < n) {
            const QChar next = text.at(i + 1);
            if (next.isLetter() || next == QLatin1Char('/') || next == QLatin1Char('!')) {
                const int end = int(text.indexOf(QLatin1Char('>'), i + 1));
                if (end > 0) {
                    const QString tag = text.mid(i + 1, end - i - 1).trimmed().toLower();
                    if (tag == QLatin1String("br") || tag == QLatin1String("br/") || tag == QLatin1String("br /"))
                        out += QLatin1Char('\n');
                    i = end + 1;
                    continue;
                }
            }
        } else if (c == QLatin1Char('&')) {
            const int semi = int(text.indexOf(QLatin1Char(';'), i + 1));
            if (semi > i + 1 && semi - i <= 10) {
                const QString decoded = decodeEntity(text.mid(i + 1, semi - i - 1));
                if (!decoded.isEmpty()) {
                    out += decoded;
                    i = semi + 1;
                    continue;
                }
            }
        }
        out += c;
        ++i;
    }
    return out.trimmed();
}
