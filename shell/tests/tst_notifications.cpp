#include <QtTest>
#include "notificationmodel.h"

class TstNotifications : public QObject {
    Q_OBJECT
private:
    static uint post(NotificationModel &m, const QString &summary, uint replaces = 0)
    {
        return m.notify(QStringLiteral("app"), replaces, QString(), summary, QString(), {}, 1, -1);
    }

private slots:
    void idsStartAboveZeroAndGrow() {
        NotificationModel m;
        const uint a = post(m, QStringLiteral("a"));
        const uint b = post(m, QStringLiteral("b"));
        QVERIFY(a > 0);
        QVERIFY(b > a);
        QCOMPARE(m.rowCount(), 2);
    }
    void newestFirst() {
        NotificationModel m;
        post(m, QStringLiteral("first"));
        post(m, QStringLiteral("second"));
        QCOMPARE(m.data(m.index(0), NotificationModel::SummaryRole).toString(), QStringLiteral("second"));
        QCOMPARE(m.data(m.index(1), NotificationModel::SummaryRole).toString(), QStringLiteral("first"));
    }
    void fieldsAreStored() {
        NotificationModel m;
        const QStringList actions{QStringLiteral("default"), QStringLiteral("Open"), QStringLiteral("reply"), QStringLiteral("Reply")};
        const uint id = m.notify(QStringLiteral("Chats"), 0, QStringLiteral("chat-icon"), QStringLiteral("Anna"),
                                 QStringLiteral("hello"), actions, 2, 8000);
        const QVariantMap e = m.entry(id);
        QCOMPARE(e.value(QStringLiteral("notifId")).toUInt(), id);
        QCOMPARE(e.value(QStringLiteral("appName")).toString(), QStringLiteral("Chats"));
        QCOMPARE(e.value(QStringLiteral("icon")).toString(), QStringLiteral("chat-icon"));
        QCOMPARE(e.value(QStringLiteral("summary")).toString(), QStringLiteral("Anna"));
        QCOMPARE(e.value(QStringLiteral("body")).toString(), QStringLiteral("hello"));
        QCOMPARE(e.value(QStringLiteral("actions")).toStringList(), actions);
        QCOMPARE(e.value(QStringLiteral("urgency")).toInt(), 2);
        QCOMPARE(e.value(QStringLiteral("expireTimeout")).toInt(), 8000);
        QVERIFY(e.value(QStringLiteral("hasDefault")).toBool());
        QVERIFY(m.hasDefaultAction(id));
    }
    void noDefaultAction() {
        NotificationModel m;
        const uint id = m.notify(QStringLiteral("a"), 0, QString(), QStringLiteral("s"), QString(),
                                 {QStringLiteral("reply"), QStringLiteral("Reply")}, 1, -1);
        QVERIFY(!m.hasDefaultAction(id));
        QVERIFY(!m.hasDefaultAction(9999));
    }
    void oddActionListDropsTheKeyWithoutLabel() {
        NotificationModel m;
        const uint id = m.notify(QStringLiteral("a"), 0, QString(), QStringLiteral("s"), QString(),
                                 {QStringLiteral("default"), QStringLiteral("Open"), QStringLiteral("dangling")}, 1, -1);
        QCOMPARE(m.entry(id).value(QStringLiteral("actions")).toStringList().size(), 2);
    }
    void urgencyIsClamped() {
        NotificationModel m;
        const uint high = m.notify(QStringLiteral("a"), 0, QString(), QStringLiteral("s"), QString(), {}, 9, -1);
        const uint low = m.notify(QStringLiteral("a"), 0, QString(), QStringLiteral("s"), QString(), {}, -3, -1);
        QCOMPARE(m.entry(high).value(QStringLiteral("urgency")).toInt(), 2);
        QCOMPARE(m.entry(low).value(QStringLiteral("urgency")).toInt(), 0);
    }
    void replacesIdUpdatesInPlace() {
        NotificationModel m;
        const uint a = post(m, QStringLiteral("a"));
        post(m, QStringLiteral("b"));
        QSignalSpy changed(&m, &QAbstractItemModel::dataChanged);
        QSignalSpy inserted(&m, &QAbstractItemModel::rowsInserted);
        const uint again = post(m, QStringLiteral("a2"), a);
        QCOMPARE(again, a);
        QCOMPARE(m.rowCount(), 2);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(inserted.count(), 0);
        // it keeps its row: "a" was the older one, so it is still row 1
        QCOMPARE(m.data(m.index(1), NotificationModel::IdRole).toUInt(), a);
        QCOMPARE(m.data(m.index(1), NotificationModel::SummaryRole).toString(), QStringLiteral("a2"));
    }
    void replacesUnknownIdIsNew() {
        NotificationModel m;
        const uint id = post(m, QStringLiteral("a"), 4242);
        QVERIFY(id > 0);
        QVERIFY(id != 4242);
        QCOMPARE(m.rowCount(), 1);
    }
    void replacesAClosedIdIsNew() {
        NotificationModel m;
        const uint a = post(m, QStringLiteral("a"));
        QVERIFY(m.close(a, NotificationModel::Closed));
        const uint b = post(m, QStringLiteral("b"), a);
        QVERIFY(b != a);
        QCOMPARE(m.rowCount(), 1);
    }
    void markupIsStripped() {
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("<b>Hello</b> <i>world</i>")), QStringLiteral("Hello world"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("see <a href=\"http://x.org/?a=1&amp;b=2\">link</a>")),
                 QStringLiteral("see link"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("one<br/>two<br>three")), QStringLiteral("one\ntwo\nthree"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("<img src=\"x.png\" alt=\"pic\"/>after")), QStringLiteral("after"));
    }
    void entitiesAreDecodedOnce() {
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("a &amp; b &lt; c &gt; d")), QStringLiteral("a & b < c > d"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("&quot;q&quot; &apos;s&apos;")), QStringLiteral("\"q\" 's'"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("&#65;&#x42;")), QStringLiteral("AB"));
        // an escaped tag is text, not a tag; a double escape stays one level escaped
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("&lt;b&gt;x&lt;/b&gt;")), QStringLiteral("<b>x</b>"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("&amp;lt;")), QStringLiteral("&lt;"));
    }
    void strayAngleBracketsAndAmpersandsStay() {
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("1 < 2 and 3 > 2")), QStringLiteral("1 < 2 and 3 > 2"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("Tom & Jerry")), QStringLiteral("Tom & Jerry"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("&unknown; &#0; &#xD800;")), QStringLiteral("&unknown; &#0; &#xD800;"));
        QCOMPARE(NotificationModel::stripMarkup(QStringLiteral("unterminated <b text")), QStringLiteral("unterminated <b text"));
        QCOMPARE(NotificationModel::stripMarkup(QString()), QString());
    }
    void bodyIsStrippedOnNotify() {
        NotificationModel m;
        const uint id = m.notify(QStringLiteral("a"), 0, QString(), QStringLiteral("<b>kept as is</b>"),
                                 QStringLiteral("<u>plain</u> &amp; simple"), {}, 1, -1);
        QCOMPARE(m.entry(id).value(QStringLiteral("body")).toString(), QStringLiteral("plain & simple"));
        // the summary is plain text by the spec: it is not touched
        QCOMPARE(m.entry(id).value(QStringLiteral("summary")).toString(), QStringLiteral("<b>kept as is</b>"));
    }
    void capDropsTheOldest() {
        NotificationModel m;
        QSignalSpy closed(&m, &NotificationModel::closed);
        const uint first = post(m, QStringLiteral("0"));
        for (int i = 1; i < NotificationModel::kMaxEntries; ++i)
            post(m, QString::number(i));
        QCOMPARE(m.rowCount(), NotificationModel::kMaxEntries);
        QCOMPARE(closed.count(), 0);
        const uint newest = post(m, QStringLiteral("one more"));
        QCOMPARE(m.rowCount(), NotificationModel::kMaxEntries);
        QVERIFY(!m.contains(first));
        QVERIFY(m.contains(newest));
        QCOMPARE(m.data(m.index(0), NotificationModel::IdRole).toUInt(), newest);
        QCOMPARE(closed.count(), 1);
        QCOMPARE(closed.at(0).at(0).toUInt(), first);
        QCOMPARE(closed.at(0).at(1).toUInt(), uint(NotificationModel::Undefined));
    }
    void replacingAtTheCapDropsNothing() {
        NotificationModel m;
        uint last = 0;
        for (int i = 0; i < NotificationModel::kMaxEntries; ++i)
            last = post(m, QString::number(i));
        QSignalSpy closed(&m, &NotificationModel::closed);
        post(m, QStringLiteral("again"), last);
        QCOMPARE(m.rowCount(), NotificationModel::kMaxEntries);
        QCOMPARE(closed.count(), 0);
    }
    void closeReasons() {
        NotificationModel m;
        const uint a = post(m, QStringLiteral("a"));
        const uint b = post(m, QStringLiteral("b"));
        QSignalSpy closed(&m, &NotificationModel::closed);
        QVERIFY(m.close(a, NotificationModel::Dismissed));
        QVERIFY(m.close(b, NotificationModel::Closed));
        QCOMPARE(closed.count(), 2);
        QCOMPARE(closed.at(0).at(0).toUInt(), a);
        QCOMPARE(closed.at(0).at(1).toUInt(), 2u);
        QCOMPARE(closed.at(1).at(0).toUInt(), b);
        QCOMPARE(closed.at(1).at(1).toUInt(), 3u);
        QCOMPARE(m.rowCount(), 0);
    }
    void closeUnknownIdDoesNothing() {
        NotificationModel m;
        post(m, QStringLiteral("a"));
        QSignalSpy closed(&m, &NotificationModel::closed);
        QVERIFY(!m.close(777, NotificationModel::Closed));
        QCOMPARE(closed.count(), 0);
        QCOMPARE(m.rowCount(), 1);
    }
    void clearAllClosesEveryEntry() {
        NotificationModel m;
        post(m, QStringLiteral("a"));
        post(m, QStringLiteral("b"));
        post(m, QStringLiteral("c"));
        QSignalSpy closed(&m, &NotificationModel::closed);
        m.clearAll();
        QCOMPARE(m.rowCount(), 0);
        QCOMPARE(closed.count(), 3);
        for (int i = 0; i < 3; ++i)
            QCOMPARE(closed.at(i).at(1).toUInt(), 2u);
        m.clearAll();  // empty: nothing more
        QCOMPARE(closed.count(), 3);
    }
    void idsAreNotReused() {
        NotificationModel m;
        const uint a = post(m, QStringLiteral("a"));
        m.close(a, NotificationModel::Closed);
        const uint b = post(m, QStringLiteral("b"));
        QVERIFY(b > a);
    }
    void bannerTimeout() {
        QCOMPARE(NotificationModel::bannerTimeoutMs(-1), 5000);
        QCOMPARE(NotificationModel::bannerTimeoutMs(-7), 5000);
        QCOMPARE(NotificationModel::bannerTimeoutMs(0), 0);
        QCOMPARE(NotificationModel::bannerTimeoutMs(2500), 2500);
    }
    void expireTimeoutNeverRemovesFromTheList() {
        NotificationModel m;
        const uint id = m.notify(QStringLiteral("a"), 0, QString(), QStringLiteral("s"), QString(), {}, 1, 1);
        QTest::qWait(30);
        QVERIFY(m.contains(id));
    }
    void entryOfUnknownIdIsEmpty() {
        NotificationModel m;
        QVERIFY(m.entry(5).isEmpty());
    }
    void roleNamesCoverTheRoles() {
        NotificationModel m;
        const QHash<int, QByteArray> names = m.roleNames();
        QCOMPARE(names.value(NotificationModel::IdRole), QByteArray("notifId"));
        QCOMPARE(names.value(NotificationModel::SummaryRole), QByteArray("summary"));
        QCOMPARE(names.value(NotificationModel::HasDefaultActionRole), QByteArray("hasDefault"));
    }
};

QTEST_MAIN(TstNotifications)
#include "tst_notifications.moc"
