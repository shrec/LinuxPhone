#include <QtTest>
#include <cmath>
#include "iio.h"

static IioScanChannel scanChannel(const QString &id, int index, bool enabled, const char *scanType)
{
    IioScanChannel c;
    c.id = id;
    c.index = index;
    c.enabled = enabled;
    c.type = parseScanType(scanType);
    return c;
}

// x, y, z as le:s16/16 and the timestamp as le:s64/64: 3 * 2 bytes, padding to 8, 8 bytes = 16 bytes.
static QList<IioScanChannel> accel16Channels()
{
    return {scanChannel("in_accel_x", 0, true, "le:s16/16>>0"), scanChannel("in_accel_y", 1, true, "le:s16/16>>0"),
            scanChannel("in_accel_z", 2, true, "le:s16/16>>0"), scanChannel("in_timestamp", 3, true, "le:s64/64>>0")};
}

// The qcom-smgr style: x, y, z as le:s32/32 and the timestamp: 12 bytes, padding to 16, 8 bytes = 24 bytes.
static QList<IioScanChannel> accel32Channels()
{
    return {scanChannel("in_accel_x", 0, true, "le:s32/32>>0"), scanChannel("in_accel_y", 1, true, "le:s32/32>>0"),
            scanChannel("in_accel_z", 2, true, "le:s32/32>>0"), scanChannel("in_timestamp", 3, true, "le:s64/64>>0")};
}

class TstIio : public QObject {
    Q_OBJECT
private slots:
    // ---- scan_type ----
    void parsesLittleEndianSigned() {
        const IioScanType t = parseScanType("le:s32/32>>0\n");
        QVERIFY(t.valid);
        QVERIFY(!t.bigEndian);
        QVERIFY(t.isSigned);
        QCOMPARE(t.realBits, 32);
        QCOMPARE(t.storageBits, 32);
        QCOMPARE(t.shift, 0);
        QCOMPARE(t.repeat, 1);
        QCOMPARE(t.bytes(), 4);
    }
    void parsesBigEndianUnsignedWithShift() {
        const IioScanType t = parseScanType("be:u12/16>>4");
        QVERIFY(t.valid);
        QVERIFY(t.bigEndian);
        QVERIFY(!t.isSigned);
        QCOMPARE(t.realBits, 12);
        QCOMPARE(t.storageBits, 16);
        QCOMPARE(t.shift, 4);
    }
    void parsesRepeat() {
        const IioScanType t = parseScanType("le:s16/16X3>>0");
        QVERIFY(t.valid);
        QCOMPARE(t.repeat, 3);
        QCOMPARE(t.bytes(), 6);
    }
    void parsesTimestampType() {
        const IioScanType t = parseScanType("  le:s64/64>>0  \n");
        QVERIFY(t.valid);
        QCOMPARE(t.realBits, 64);
        QCOMPARE(t.storageBits, 64);
    }
    void malformedScanType_data() {
        QTest::addColumn<QByteArray>("input");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("short") << QByteArray("le:");
        QTest::newRow("endian") << QByteArray("xx:s16/16>>0");
        QTest::newRow("sign") << QByteArray("le:x16/16>>0");
        QTest::newRow("no storage") << QByteArray("le:s16>>0");
        QTest::newRow("real above storage") << QByteArray("le:s17/16>>0");
        QTest::newRow("odd storage") << QByteArray("le:s16/12>>0");
        QTest::newRow("shift too large") << QByteArray("le:s16/16>>16");
        QTest::newRow("zero bits") << QByteArray("le:s0/16>>0");
        QTest::newRow("empty shift") << QByteArray("le:s16/16>>");
        QTest::newRow("trailing junk") << QByteArray("le:s16/16>>0junk");
        QTest::newRow("space before shift") << QByteArray("le:s16/16 >>0");
        QTest::newRow("zero repeat") << QByteArray("le:s16/16X0>>0");
        QTest::newRow("garbage") << QByteArray("\x01\x02 not a type");
    }
    void malformedScanType() {
        QFETCH(QByteArray, input);
        QVERIFY(!parseScanType(input).valid);
    }

    // ---- sample decoding ----
    void decodesSignedLittleEndian() {
        const IioScanType t = parseScanType("le:s16/16>>0");
        const QByteArray minusTwo = QByteArray::fromHex("feff");
        QCOMPARE(decodeIioSample(t, minusTwo.constData()), qint64(-2));
        const QByteArray thousand = QByteArray::fromHex("e803");
        QCOMPARE(decodeIioSample(t, thousand.constData()), qint64(1000));
    }
    void decodesSignedBigEndian() {
        const IioScanType t = parseScanType("be:s16/16>>0");
        const QByteArray minusTwo = QByteArray::fromHex("fffe");
        QCOMPARE(decodeIioSample(t, minusTwo.constData()), qint64(-2));
    }
    void decodesTheMostNegative32BitValue() {
        const IioScanType t = parseScanType("le:s32/32>>0");
        const QByteArray bytes = QByteArray::fromHex("00000080");
        QCOMPARE(decodeIioSample(t, bytes.constData()), qint64(-2147483648LL));
    }
    void decodesUnsigned32BitAboveTheSignBit() {
        const IioScanType t = parseScanType("le:u32/32>>0");
        const QByteArray bytes = QByteArray::fromHex("00000080");
        QCOMPARE(decodeIioSample(t, bytes.constData()), qint64(2147483648LL));
    }
    void shiftAndMaskApply() {
        const IioScanType t = parseScanType("be:u12/16>>4");
        const QByteArray bytes = QByteArray::fromHex("abc0");
        QCOMPARE(decodeIioSample(t, bytes.constData()), qint64(0xabc));
        // The bits below the shift and above the real bits are not part of the value.
        const QByteArray noisy = QByteArray::fromHex("abcf");
        QCOMPARE(decodeIioSample(t, noisy.constData()), qint64(0xabc));
    }
    void signExtendsTwelveBitValues() {
        const IioScanType t = parseScanType("le:s12/16>>4");
        const QByteArray minusOne = QByteArray::fromHex("f0ff");
        QCOMPARE(decodeIioSample(t, minusOne.constData()), qint64(-1));
        const QByteArray plus = QByteArray::fromHex("f07f");  // 0x7ff0 >> 4 = 0x7ff, masked to 12 bits = 2047
        QCOMPARE(decodeIioSample(t, plus.constData()), qint64(2047));
    }
    void decodes64BitTimestamp() {
        const IioScanType t = parseScanType("le:s64/64>>0");
        const QByteArray bytes = QByteArray::fromHex("1000000000000000");
        QCOMPARE(decodeIioSample(t, bytes.constData()), qint64(16));
        const QByteArray negative = QByteArray::fromHex("ffffffffffffffff");
        QCOMPARE(decodeIioSample(t, negative.constData()), qint64(-1));
    }
    void decodesEightBit() {
        const IioScanType t = parseScanType("le:u8/8>>0");
        const QByteArray bytes = QByteArray::fromHex("ff");
        QCOMPARE(decodeIioSample(t, bytes.constData()), qint64(255));
    }

    // ---- record layout ----
    void layoutOf16BitAccelerometer() {
        const IioRecordLayout l = recordLayout(accel16Channels());
        QVERIFY(l.valid);
        QCOMPARE(l.fields.size(), 4);
        QCOMPARE(l.fields.at(0).offset, 0);
        QCOMPARE(l.fields.at(1).offset, 2);
        QCOMPARE(l.fields.at(2).offset, 4);
        QCOMPARE(l.fields.at(3).offset, 8);  // the timestamp is aligned to its own size
        QCOMPARE(l.size, 16);
    }
    void layoutOf32BitAccelerometer() {
        const IioRecordLayout l = recordLayout(accel32Channels());
        QVERIFY(l.valid);
        QCOMPARE(l.fields.at(2).offset, 8);
        QCOMPARE(l.fields.at(3).offset, 16);
        QCOMPARE(l.size, 24);
    }
    void layoutIsPaddedToTheWidestSample() {
        // One 32-bit channel and one 8-bit channel: 5 bytes of data, 8 with padding? No: widest is 4, so 8.
        QList<IioScanChannel> channels;
        channels << scanChannel("in_a", 0, true, "le:u32/32>>0") << scanChannel("in_b", 1, true, "le:u8/8>>0");
        const IioRecordLayout l = recordLayout(channels);
        QVERIFY(l.valid);
        QCOMPARE(l.fields.at(1).offset, 4);
        QCOMPARE(l.size, 8);
    }
    void layoutSkipsDisabledChannels() {
        QList<IioScanChannel> channels = accel32Channels();
        channels[1].enabled = false;  // no y
        const IioRecordLayout l = recordLayout(channels);
        QVERIFY(l.valid);
        QCOMPARE(l.fields.size(), 3);
        QCOMPARE(l.fields.at(0).id, QString("in_accel_x"));
        QCOMPARE(l.fields.at(1).id, QString("in_accel_z"));
        QCOMPARE(l.fields.at(1).offset, 4);
        QCOMPARE(l.fields.at(2).id, QString("in_timestamp"));
        QCOMPARE(l.fields.at(2).offset, 8);
        QCOMPARE(l.size, 16);
    }
    void layoutOfProximityAndTimestamp() {
        QList<IioScanChannel> channels;
        channels << scanChannel("in_proximity", 0, true, "le:u8/8>>0") << scanChannel("in_timestamp", 1, true, "le:s64/64>>0");
        const IioRecordLayout l = recordLayout(channels);
        QVERIFY(l.valid);
        QCOMPARE(l.fields.at(1).offset, 8);
        QCOMPARE(l.size, 16);
    }
    void layoutWithNothingEnabledIsInvalid() {
        QList<IioScanChannel> channels = accel16Channels();
        for (IioScanChannel &c : channels)
            c.enabled = false;
        QVERIFY(!recordLayout(channels).valid);
        QVERIFY(!recordLayout(QList<IioScanChannel>()).valid);
    }
    void orderedScanChannelsSortsAndDropsBadOnes() {
        QList<IioScanChannel> channels;
        channels << scanChannel("in_timestamp", 3, true, "le:s64/64>>0")
                 << scanChannel("in_accel_y", 1, true, "le:s16/16>>0")
                 << scanChannel("in_accel_x", 0, true, "le:s16/16>>0")
                 << scanChannel("in_noindex", -1, true, "le:s16/16>>0")
                 << scanChannel("in_badtype", 2, true, "garbage");
        const QList<IioScanChannel> sorted = orderedScanChannels(channels);
        QCOMPARE(sorted.size(), 3);
        QCOMPARE(sorted.at(0).id, QString("in_accel_x"));
        QCOMPARE(sorted.at(1).id, QString("in_accel_y"));
        QCOMPARE(sorted.at(2).id, QString("in_timestamp"));
    }

    // ---- records ----
    void decodesAnAccelerometerRecord() {
        // x = 1000, y = -2, z = 256, 2 bytes of padding, timestamp = 16
        const QByteArray data = QByteArray::fromHex("e803" "feff" "0001" "0000" "1000000000000000");
        const IioRecordLayout l = recordLayout(accel16Channels());
        QCOMPARE(iioRecordCount(l, data), 1);
        const QList<qint64> v = decodeIioRecord(l, data);
        QCOMPARE(v.size(), 4);
        QCOMPARE(v.at(0), qint64(1000));
        QCOMPARE(v.at(1), qint64(-2));
        QCOMPARE(v.at(2), qint64(256));
        QCOMPARE(v.at(3), qint64(16));
    }
    void decodesA32BitRecord() {
        // x = -1, y = 2, z = 3, 4 bytes of padding, timestamp = 0x0102030405060708
        const QByteArray data = QByteArray::fromHex("ffffffff" "02000000" "03000000" "00000000" "0807060504030201");
        const IioRecordLayout l = recordLayout(accel32Channels());
        QCOMPARE(l.size, 24);
        const QList<qint64> v = decodeIioRecord(l, data);
        QCOMPARE(v.size(), 4);
        QCOMPARE(v.at(0), qint64(-1));
        QCOMPARE(v.at(1), qint64(2));
        QCOMPARE(v.at(2), qint64(3));
        QCOMPARE(v.at(3), qint64(0x0102030405060708LL));
    }
    void decodesTheSecondRecord() {
        const QByteArray first = QByteArray::fromHex("0100" "0200" "0300" "0000" "0100000000000000");
        const QByteArray second = QByteArray::fromHex("0a00" "0b00" "0c00" "0000" "0200000000000000");
        const QByteArray data = first + second;
        const IioRecordLayout l = recordLayout(accel16Channels());
        QCOMPARE(iioRecordCount(l, data), 2);
        const QList<qint64> v = decodeIioRecord(l, data, 1);
        QCOMPARE(v.size(), 4);
        QCOMPARE(v.at(0), qint64(10));
        QCOMPARE(v.at(2), qint64(12));
        QCOMPARE(v.at(3), qint64(2));
    }
    void aPartialRecordIsNotDecoded() {
        const QByteArray data = QByteArray::fromHex("0100" "0200" "0300" "0000" "0100000000000000" "0a00" "0b00");
        const IioRecordLayout l = recordLayout(accel16Channels());
        QCOMPARE(iioRecordCount(l, data), 1);
        QVERIFY(decodeIioRecord(l, data, 0).size() == 4);
        QVERIFY(decodeIioRecord(l, data, 1).isEmpty());
        QVERIFY(decodeIioRecord(l, data, -1).isEmpty());
    }
    void anInvalidLayoutDecodesNothing() {
        const QByteArray data = QByteArray::fromHex("0100");
        QVERIFY(decodeIioRecord(IioRecordLayout(), data).isEmpty());
        QCOMPARE(iioRecordCount(IioRecordLayout(), data), 0);
    }
    void decodesProximityRecord() {
        QList<IioScanChannel> channels;
        channels << scanChannel("in_proximity", 0, true, "le:u8/8>>0") << scanChannel("in_timestamp", 1, true, "le:s64/64>>0");
        const IioRecordLayout l = recordLayout(channels);
        const QByteArray data = QByteArray::fromHex("01" "00000000000000" "2a00000000000000");
        const QList<qint64> v = decodeIioRecord(l, data);
        QCOMPARE(v.size(), 2);
        QCOMPARE(v.at(0), qint64(1));
        QCOMPARE(v.at(1), qint64(42));
    }

    // ---- channel names ----
    void parsesAnAxisChannel() {
        const IioChannelName n = parseIioChannelName("in_accel_x_raw");
        QVERIFY(n.valid);
        QCOMPARE(n.id, QString("in_accel_x"));
        QCOMPARE(n.type, QString("accel"));
        QCOMPARE(n.modifier, QString("x"));
        QCOMPARE(n.index, QString(""));
        QCOMPARE(n.suffix, QString("raw"));
    }
    void parsesAnIndexedChannel() {
        const IioChannelName n = parseIioChannelName("in_voltage3_raw");
        QVERIFY(n.valid);
        QCOMPARE(n.id, QString("in_voltage3"));
        QCOMPARE(n.type, QString("voltage"));
        QCOMPARE(n.index, QString("3"));
        QCOMPARE(n.modifier, QString(""));
    }
    void parsesAModifierChannel() {
        const IioChannelName n = parseIioChannelName("in_intensity_both_raw");
        QVERIFY(n.valid);
        QCOMPARE(n.type, QString("intensity"));
        QCOMPARE(n.modifier, QString("both"));
        QCOMPARE(n.id, QString("in_intensity_both"));
    }
    void parsesAScaleAttribute() {
        const IioChannelName n = parseIioChannelName("in_accel_scale");
        QVERIFY(n.valid);
        QCOMPARE(n.id, QString("in_accel"));
        QCOMPARE(n.suffix, QString("scale"));
        QCOMPARE(n.modifier, QString(""));
    }
    void parsesScanElementAttributes() {
        const IioChannelName en = parseIioChannelName("in_proximity_en");
        QVERIFY(en.valid);
        QCOMPARE(en.id, QString("in_proximity"));
        QCOMPARE(en.suffix, QString("en"));
        const IioChannelName ts = parseIioChannelName("in_timestamp_en");
        QVERIFY(ts.valid);
        QCOMPARE(ts.type, QString("timestamp"));
        QCOMPARE(ts.id, QString("in_timestamp"));
    }
    void parsesAChannelWithTwoModifierWords() {
        const IioChannelName n = parseIioChannelName("in_voltage0_vref_raw");
        QVERIFY(n.valid);
        QCOMPARE(n.modifier, QString("vref"));
        QCOMPARE(n.id, QString("in_voltage0_vref"));
    }
    void parsesAnOutputChannel() {
        const IioChannelName n = parseIioChannelName("out_voltage0_raw");
        QVERIFY(n.valid);
        QCOMPARE(n.id, QString("out_voltage0"));
    }
    void notAChannelName_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("plain attribute") << QString("name");
        QTest::newRow("sampling frequency") << QString("sampling_frequency");
        QTest::newRow("only a suffix") << QString("in_raw");
        QTest::newRow("empty type") << QString("in__raw");
        QTest::newRow("digit first") << QString("in_3_raw");
        QTest::newRow("empty") << QString();
    }
    void notAChannelName() {
        QFETCH(QString, name);
        QVERIFY(!parseIioChannelName(name).valid);
    }
    void deviceNumbers() {
        QCOMPARE(iioDeviceNumber("iio:device0"), 0);
        QCOMPARE(iioDeviceNumber("iio:device12"), 12);
        QCOMPARE(iioDeviceNumber("iio:device"), -1);
        QCOMPARE(iioDeviceNumber("iio:devicex"), -1);
        QCOMPARE(iioDeviceNumber("iio:device-1"), -1);
        QCOMPARE(iioDeviceNumber("trigger0"), -1);
        QCOMPARE(iioDeviceNumber(""), -1);
    }

    // ---- kinds ----
    void kindFromChannelTypes_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QStringList>("types");
        QTest::addColumn<QString>("kind");
        QTest::newRow("accel") << QString("qcom-smgr-accel") << QStringList{"accel", "timestamp"} << QString("accel");
        QTest::newRow("gyro") << QString("x") << QStringList{"anglvel", "timestamp"} << QString("gyro");
        QTest::newRow("magnetometer") << QString("x") << QStringList{"magn", "timestamp"} << QString("magnetometer");
        QTest::newRow("proximity") << QString("x") << QStringList{"proximity", "timestamp"} << QString("proximity");
        QTest::newRow("intensity is light") << QString("x") << QStringList{"intensity", "timestamp"} << QString("light");
        QTest::newRow("illuminance is light") << QString("x") << QStringList{"illuminance"} << QString("light");
        QTest::newRow("adc with voltage and temp") << QString("pm660-rradc") << QStringList{"voltage", "temp", "current"} << QString("voltage");
        QTest::newRow("temp only") << QString("x") << QStringList{"temp"} << QString("temperature");
        QTest::newRow("motion wins over voltage") << QString("x") << QStringList{"voltage", "accel"} << QString("accel");
    }
    void kindFromChannelTypes() {
        QFETCH(QString, name);
        QFETCH(QStringList, types);
        QFETCH(QString, kind);
        QCOMPARE(iioKind(name, types), kind);
    }
    void kindFromTheDeviceNameWhenChannelsSayNothing_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("kind");
        QTest::newRow("accel") << QString("qcom-smgr-accel") << QString("accel");
        QTest::newRow("gyro") << QString("qcom-smgr-gyro") << QString("gyro");
        QTest::newRow("mag") << QString("qcom-smgr-mag") << QString("magnetometer");
        QTest::newRow("prox") << QString("qcom-smgr-prox") << QString("proximity");
        QTest::newRow("light") << QString("qcom-smgr-light") << QString("light");
        QTest::newRow("pmic adc") << QString("800f000.spmi:pmic@0:adc@3100") << QString("voltage");
        QTest::newRow("unknown") << QString("foo") << QString("other");
        QTest::newRow("empty") << QString() << QString("other");
    }
    void kindFromTheDeviceNameWhenChannelsSayNothing() {
        QFETCH(QString, name);
        QFETCH(QString, kind);
        QCOMPARE(iioKind(name, QStringList{"timestamp"}), kind);
    }

    // ---- units and values ----
    void units() {
        QCOMPARE(iioUnit("accel"), QString("m/s²"));
        QCOMPARE(iioUnit("anglvel"), QString("rad/s"));
        QCOMPARE(iioUnit("magn"), QString("G"));
        QCOMPARE(iioUnit("illuminance"), QString("lx"));
        QCOMPARE(iioUnit("voltage"), QString("mV"));
        QCOMPARE(iioUnit("temp"), QString("°C"));
        QCOMPARE(iioUnit("proximity"), QString(""));
        QCOMPARE(iioUnit("intensity"), QString(""));
        QCOMPARE(iioUnit("nonsense"), QString(""));
    }
    void temperatureIsShownInDegrees() {
        QCOMPARE(iioDisplayFactor("temp"), 0.001);
        QCOMPARE(iioDisplayFactor("accel"), 1.0);
        QCOMPARE(iioValue(36500, 1.0, 0.0, iioDisplayFactor("temp")), 36.5);
    }
    void valueIsRawPlusOffsetTimesScale() {
        QCOMPARE(iioValue(1000, 0.5, 10), 505.0);
        QCOMPARE(iioValue(-2, 0.0095, 0), -0.019);
    }
    void parsesSysfsNumbers() {
        double v = 0;
        QVERIFY(parseIioNumber("0.0383\n", &v));
        QCOMPARE(v, 0.0383);
        QVERIFY(parseIioNumber("-12", &v));
        QCOMPARE(v, -12.0);
        QVERIFY(parseIioNumber("  7  ", &v));
        QCOMPARE(v, 7.0);
    }
    void rejectsNonNumbers() {
        double v = 5;
        QVERIFY(!parseIioNumber("", &v));
        QVERIFY(!parseIioNumber("abc", &v));
        QVERIFY(!parseIioNumber("nan", &v));
        QVERIFY(!parseIioNumber("inf", &v));
        QVERIFY(!parseIioNumber("1 2", &v));
        QCOMPARE(v, 5.0);  // untouched
    }
    void formatsReadings() {
        QCOMPARE(formatIioValue(9.80665), QString("9.81"));
        QCOMPARE(formatIioValue(-9.81), QString("-9.81"));
        QCOMPARE(formatIioValue(123.456), QString("123.5"));
        QCOMPARE(formatIioValue(12345.6), QString("12346"));
        QCOMPARE(formatIioValue(0.0), QString("0.00"));
        QCOMPARE(formatIioValue(-0.001), QString("0.00"));
        QCOMPARE(formatIioValue(std::nan("")), QString("-"));
    }
};

QTEST_MAIN(TstIio)
#include "tst_iio.moc"
