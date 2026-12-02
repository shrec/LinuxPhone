#include <QSignalSpy>
#include <QtTest>
#include <memory>
#include "bluetoothservice.h"
#include "fakebluetoothbackend.h"

// BluetoothService against FakeBluetoothBackend: no BlueZ, no D-Bus connection. The fake applies every
// request at once, so only the discovery timeout needs the event loop.

static BluetoothDevice device(const QString &address, const QString &name, bool paired = false, bool connected = false,
                              int rssi = 0)
{
    BluetoothDevice d;
    d.address = address;
    d.name = name;
    d.paired = paired;
    d.connected = connected;
    d.trusted = paired;
    d.rssi = rssi;
    return d;
}

// The service owns the backend; `fake` stays valid as long as the rig lives.
struct Rig {
    FakeBluetoothBackend *fake = new FakeBluetoothBackend;
    BluetoothService service{std::unique_ptr<BluetoothBackend>(fake)};
};

static QString addressAt(const BluetoothService &s, int row)
{
    return s.data(s.index(row), BluetoothService::AddressRole).toString();
}

static QStringList addresses(const BluetoothService &s)
{
    QStringList list;
    for (int i = 0; i < s.rowCount(); ++i)
        list.append(addressAt(s, i));
    return list;
}

class TstBluetooth : public QObject {
    Q_OBJECT
private slots:
    void startsWithAControllerThatIsOff()
    {
        Rig rig;
        QVERIFY(rig.service.available());
        QVERIFY(!rig.service.powered());
        QVERIFY(!rig.service.discovering());
        QCOMPARE(rig.service.connectedName(), QString());
        QCOMPARE(rig.service.lastError(), QString());
        QCOMPARE(rig.service.rowCount(), 0);
    }

    void roleNamesAreTheDocumentedOnes()
    {
        Rig rig;
        const QHash<int, QByteArray> roles = rig.service.roleNames();
        QCOMPARE(roles.value(BluetoothService::AddressRole), QByteArray("address"));
        QCOMPARE(roles.value(BluetoothService::NameRole), QByteArray("name"));
        QCOMPARE(roles.value(BluetoothService::IconRole), QByteArray("icon"));
        QCOMPARE(roles.value(BluetoothService::PairedRole), QByteArray("paired"));
        QCOMPARE(roles.value(BluetoothService::ConnectedRole), QByteArray("connected"));
        QCOMPARE(roles.value(BluetoothService::TrustedRole), QByteArray("trusted"));
        QCOMPARE(roles.value(BluetoothService::RssiRole), QByteArray("rssi"));
        QCOMPARE(roles.size(), 7);
    }

    void aMissingControllerIsNotAvailable()
    {
        Rig rig;
        rig.fake->setAvailable(false);
        QVERIFY(!rig.service.available());
        QVERIFY(!rig.service.powered());

        rig.service.startDiscovery();  // nothing to scan with: an error, and the backend is not bothered
        QVERIFY(!rig.service.lastError().isEmpty());
        QVERIFY(!rig.fake->calls.contains(QStringLiteral("startDiscovery")));

        rig.service.setPowered(true);
        QVERIFY(!rig.service.lastError().isEmpty());
        QVERIFY(!rig.service.powered());

        rig.fake->setAvailable(true);  // bluetoothd came back
        QVERIFY(rig.service.available());
    }

    void powerFollowsTheBackend()
    {
        Rig rig;
        QSignalSpy changed(&rig.service, &BluetoothService::changed);

        rig.service.setPowered(true);
        QVERIFY(rig.service.powered());
        QCOMPARE(changed.count(), 1);
        QCOMPARE(rig.fake->calls, QStringList{QStringLiteral("setPowered:1")});

        rig.service.setPowered(false);
        QVERIFY(!rig.service.powered());
        QCOMPARE(changed.count(), 2);
        QCOMPARE(rig.fake->calls.last(), QStringLiteral("setPowered:0"));

        rig.fake->simulatePowered(true);  // switched on elsewhere (rfkill, another client)
        QVERIFY(rig.service.powered());
        QCOMPARE(changed.count(), 3);
    }

    void aFailedRequestEndsInLastErrorAndTheNextOneClearsIt()
    {
        Rig rig;
        QSignalSpy errors(&rig.service, &BluetoothService::lastErrorChanged);
        rig.fake->failNextWith = QStringLiteral("org.bluez.Error.Failed");
        rig.service.setPowered(true);
        QCOMPARE(rig.service.lastError(), QStringLiteral("power: org.bluez.Error.Failed"));
        QVERIFY(!rig.service.powered());
        QCOMPARE(errors.count(), 1);

        rig.service.setPowered(true);
        QCOMPARE(rig.service.lastError(), QString());
        QVERIFY(rig.service.powered());
        QCOMPARE(errors.count(), 2);
    }

    void discoveryStartsAndStopsByHand()
    {
        Rig rig;
        rig.service.setPowered(true);
        QSignalSpy changed(&rig.service, &BluetoothService::changed);

        rig.service.startDiscovery();
        QVERIFY(rig.service.discovering());
        QCOMPARE(changed.count(), 1);
        QVERIFY(rig.fake->calls.contains(QStringLiteral("startDiscovery")));

        rig.service.stopDiscovery();
        QVERIFY(!rig.service.discovering());
        QCOMPARE(changed.count(), 2);
        QCOMPARE(rig.fake->calls.last(), QStringLiteral("stopDiscovery"));
    }

    void discoveryNeedsAPoweredController()
    {
        Rig rig;
        rig.service.startDiscovery();  // off: BlueZ answers NotReady
        QVERIFY(!rig.service.discovering());
        QCOMPARE(rig.service.lastError(), QStringLiteral("startDiscovery: org.bluez.Error.NotReady"));
    }

    void discoveryTimeoutIsThirtySecondsByDefault()
    {
        Rig rig;
        QCOMPARE(rig.service.discoveryTimeoutMs(), 30000);
    }

    void discoveryStopsItselfAfterTheTimeout()
    {
        Rig rig;
        rig.service.setDiscoveryTimeoutMs(50);
        rig.service.setPowered(true);
        rig.service.startDiscovery();
        QVERIFY(rig.service.discovering());
        QVERIFY(!rig.fake->calls.contains(QStringLiteral("stopDiscovery")));

        QTRY_VERIFY_WITH_TIMEOUT(!rig.service.discovering(), 3000);
        QVERIFY(rig.fake->calls.contains(QStringLiteral("stopDiscovery")));
    }

    void stoppingByHandCancelsTheTimeout()
    {
        Rig rig;
        rig.service.setDiscoveryTimeoutMs(50);
        rig.service.setPowered(true);
        rig.service.startDiscovery();
        rig.service.stopDiscovery();
        QCOMPARE(rig.fake->calls.count(QStringLiteral("stopDiscovery")), 1);

        QTest::qWait(200);  // the timer would have fired by now
        QCOMPARE(rig.fake->calls.count(QStringLiteral("stopDiscovery")), 1);
    }

    void aScanThatEndsByItselfCancelsTheTimeout()
    {
        Rig rig;
        rig.service.setDiscoveryTimeoutMs(50);
        rig.service.setPowered(true);
        rig.service.startDiscovery();
        rig.fake->simulateDiscovering(false);
        QVERIFY(!rig.service.discovering());

        QTest::qWait(200);
        QVERIFY(!rig.fake->calls.contains(QStringLiteral("stopDiscovery")));
    }

    void devicesAreAddedUpdatedAndRemoved()
    {
        Rig rig;
        QSignalSpy resets(&rig.service, &QAbstractItemModel::modelReset);
        QSignalSpy dataChanges(&rig.service, &QAbstractItemModel::dataChanged);

        rig.fake->upsertDevice(device(QStringLiteral("AA:00:00:00:00:01"), QStringLiteral("Speaker")));
        QCOMPARE(rig.service.rowCount(), 1);
        QCOMPARE(resets.count(), 1);

        BluetoothDevice d = device(QStringLiteral("AA:00:00:00:00:01"), QStringLiteral("Speaker"));
        d.icon = QStringLiteral("audio-card");
        d.rssi = -70;
        rig.fake->upsertDevice(d);  // same device, new values: the row changes, the list does not rebuild
        QCOMPARE(rig.service.rowCount(), 1);
        QCOMPARE(resets.count(), 1);
        QCOMPARE(dataChanges.count(), 1);
        const QModelIndex row = rig.service.index(0);
        QCOMPARE(rig.service.data(row, BluetoothService::IconRole).toString(), QStringLiteral("audio-card"));
        QCOMPARE(rig.service.data(row, BluetoothService::RssiRole).toInt(), -70);
        QCOMPARE(rig.service.data(row, Qt::DisplayRole).toString(), QStringLiteral("Speaker"));

        rig.fake->upsertDevice(device(QStringLiteral("AA:00:00:00:00:02"), QStringLiteral("Watch")));
        QCOMPARE(rig.service.rowCount(), 2);
        QCOMPARE(resets.count(), 2);

        rig.fake->removeDevice(QStringLiteral("AA:00:00:00:00:01"));
        QCOMPARE(rig.service.rowCount(), 1);
        QCOMPARE(addressAt(rig.service, 0), QStringLiteral("AA:00:00:00:00:02"));
        QCOMPARE(resets.count(), 3);

        // An identical state changes nothing.
        const int before = dataChanges.count();
        rig.fake->upsertDevice(device(QStringLiteral("AA:00:00:00:00:02"), QStringLiteral("Watch")));
        QCOMPARE(dataChanges.count(), before);
        QCOMPARE(resets.count(), 3);
    }

    void unknownRssiIsZero()
    {
        Rig rig;
        rig.fake->upsertDevice(device(QStringLiteral("AA:00:00:00:00:01"), QStringLiteral("Mouse")));
        QCOMPARE(rig.service.data(rig.service.index(0), BluetoothService::RssiRole).toInt(), 0);
    }

    void pairedDevicesComeFirstThenFoundOnesByName()
    {
        Rig rig;
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:01"), QStringLiteral("charlie")));
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:02"), QStringLiteral("Bravo"), true));
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:03"), QStringLiteral("alpha")));
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:04"), QStringLiteral("Zulu"), true));
        // paired: Bravo, Zulu; found: alpha, charlie (names compare without regard to case)
        QCOMPARE(addresses(rig.service),
                 (QStringList{QStringLiteral("00:00:00:00:00:02"), QStringLiteral("00:00:00:00:00:04"),
                              QStringLiteral("00:00:00:00:00:03"), QStringLiteral("00:00:00:00:00:01")}));

        // Pairing "alpha" moves it into the first group, behind "Bravo" and before "Zulu".
        rig.service.pair(QStringLiteral("00:00:00:00:00:03"));
        QCOMPARE(addresses(rig.service),
                 (QStringList{QStringLiteral("00:00:00:00:00:03"), QStringLiteral("00:00:00:00:00:02"),
                              QStringLiteral("00:00:00:00:00:04"), QStringLiteral("00:00:00:00:00:01")}));
    }

    void sameNameIsOrderedByAddress()
    {
        Rig rig;
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:09"), QStringLiteral("Buds")));
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:05"), QStringLiteral("Buds")));
        QCOMPARE(addresses(rig.service),
                 (QStringList{QStringLiteral("00:00:00:00:00:05"), QStringLiteral("00:00:00:00:00:09")}));
    }

    void pairConnectDisconnectAndForget()
    {
        Rig rig;
        const QString address = QStringLiteral("AA:00:00:00:00:01");
        rig.fake->upsertDevice(device(address, QStringLiteral("Headset")));
        const QModelIndex row = rig.service.index(0);
        QVERIFY(!rig.service.data(row, BluetoothService::PairedRole).toBool());

        rig.service.pair(address);
        QVERIFY(rig.service.data(row, BluetoothService::PairedRole).toBool());
        QVERIFY(rig.service.data(row, BluetoothService::TrustedRole).toBool());  // trusted after a successful pair
        QCOMPARE(rig.fake->calls.last(), QStringLiteral("pair:") + address);
        QCOMPARE(rig.service.lastError(), QString());

        QSignalSpy changed(&rig.service, &BluetoothService::changed);
        rig.service.connectTo(address);
        QVERIFY(rig.service.data(row, BluetoothService::ConnectedRole).toBool());
        QCOMPARE(rig.service.connectedName(), QStringLiteral("Headset"));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(rig.fake->calls.last(), QStringLiteral("connectTo:") + address);

        rig.service.disconnectFrom(address);
        QVERIFY(!rig.service.data(row, BluetoothService::ConnectedRole).toBool());
        QCOMPARE(rig.service.connectedName(), QString());
        QCOMPARE(rig.fake->calls.last(), QStringLiteral("disconnectFrom:") + address);

        rig.service.forget(address);
        QCOMPARE(rig.service.rowCount(), 0);
        QCOMPARE(rig.fake->calls.last(), QStringLiteral("forget:") + address);
    }

    void connectedNameIsTheFirstConnectedDevice()
    {
        Rig rig;
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:01"), QStringLiteral("Zed"), true, true));
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:02"), QStringLiteral("Amy"), true, true));
        rig.fake->upsertDevice(device(QStringLiteral("00:00:00:00:00:03"), QStringLiteral("Bob"), true, false));
        QCOMPARE(rig.service.connectedName(), QStringLiteral("Amy"));  // first in list order

        rig.fake->removeDevice(QStringLiteral("00:00:00:00:00:02"));
        QCOMPARE(rig.service.connectedName(), QStringLiteral("Zed"));
    }

    void anUnknownDeviceEndsInLastError()
    {
        Rig rig;
        rig.service.pair(QStringLiteral("FF:FF:FF:FF:FF:FF"));
        QCOMPARE(rig.service.lastError(), QStringLiteral("pair: unknown device"));
        rig.service.connectTo(QStringLiteral("FF:FF:FF:FF:FF:FF"));
        QCOMPARE(rig.service.lastError(), QStringLiteral("connect: unknown device"));
    }

    void aConfirmationRequestReachesTheUserAndTheAcceptReachesTheBackend()
    {
        Rig rig;
        QSignalSpy asked(&rig.service, &BluetoothService::confirmationRequested);
        rig.fake->simulateConfirmationRequest(QStringLiteral("AA:00:00:00:00:01"), QStringLiteral("Phone"), 123456);
        QCOMPARE(asked.count(), 1);
        QCOMPARE(asked.at(0).at(0).toString(), QStringLiteral("AA:00:00:00:00:01"));
        QCOMPARE(asked.at(0).at(1).toString(), QStringLiteral("Phone"));
        QCOMPARE(asked.at(0).at(2).toInt(), 123456);
        QCOMPARE(rig.fake->confirmCount, 0);  // nothing is answered until the user does

        rig.service.confirmPairing(QStringLiteral("AA:00:00:00:00:01"), true);
        QCOMPARE(rig.fake->confirmCount, 1);
        QCOMPARE(rig.fake->lastConfirmAddress, QStringLiteral("AA:00:00:00:00:01"));
        QVERIFY(rig.fake->lastConfirmAccepted);
    }

    void aRejectReachesTheBackend()
    {
        Rig rig;
        QSignalSpy asked(&rig.service, &BluetoothService::confirmationRequested);
        rig.fake->simulateConfirmationRequest(QStringLiteral("AA:00:00:00:00:02"), QStringLiteral("Laptop"), -1);
        QCOMPARE(asked.count(), 1);
        QCOMPARE(asked.at(0).at(2).toInt(), -1);  // an authorization has no passkey

        rig.service.confirmPairing(QStringLiteral("AA:00:00:00:00:02"), false);
        QCOMPARE(rig.fake->confirmCount, 1);
        QCOMPARE(rig.fake->lastConfirmAddress, QStringLiteral("AA:00:00:00:00:02"));
        QVERIFY(!rig.fake->lastConfirmAccepted);
    }

    void aCancelledRequestIsReported()
    {
        Rig rig;
        QSignalSpy cancelled(&rig.service, &BluetoothService::confirmationCancelled);
        rig.fake->simulateConfirmationRequest(QStringLiteral("AA:00:00:00:00:03"), QStringLiteral("Tablet"), 42);
        rig.fake->simulateConfirmationCancel(QStringLiteral("AA:00:00:00:00:03"));
        QCOMPARE(cancelled.count(), 1);
        QCOMPARE(cancelled.at(0).at(0).toString(), QStringLiteral("AA:00:00:00:00:03"));
        QCOMPARE(rig.fake->confirmCount, 0);
    }
};

QTEST_GUILESS_MAIN(TstBluetooth)
#include "tst_bluetooth.moc"
