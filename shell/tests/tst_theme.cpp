#include <QtTest>
#include "theme.h"

class TstTheme : public QObject {
    Q_OBJECT
private slots:
    void builtinIsTheOriginalLook() {
        const ThemeData t = builtinTheme();
        QCOMPARE(t.id, QString("revive-dark"));
        QCOMPARE(t.background, QString("#050806"));
        QCOMPARE(t.panel, QString("#0b120d"));
        QCOMPARE(t.accent, QString("#39ff88"));
        QCOMPARE(t.text, QString("#c9e8d3"));
        QCOMPARE(t.dim, QString("#6f8f7a"));
        QCOMPARE(t.warn, QString("#ff5d5d"));
        QCOMPARE(t.mono, QString("JetBrains Mono"));
    }
    void readsAValidTheme() {
        QString error = "stale";
        const ThemeData t = themeFromJson(
            "{\"name\": \"Paper\", \"colors\": {\"background\": \"#ffffff\", \"panel\": \"#eeeeee\", \"accent\": \"#006600\", \"text\": \"#111111\", \"dim\": \"#777777\", \"warn\": \"#cc0000\"}, \"font\": {\"mono\": \"DejaVu Sans Mono\"}}",
            builtinTheme(), &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(t.id, QString("revive-dark"));  // the id is the caller's business
        QCOMPARE(t.name, QString("Paper"));
        QCOMPARE(t.background, QString("#ffffff"));
        QCOMPARE(t.panel, QString("#eeeeee"));
        QCOMPARE(t.accent, QString("#006600"));
        QCOMPARE(t.text, QString("#111111"));
        QCOMPARE(t.dim, QString("#777777"));
        QCOMPARE(t.warn, QString("#cc0000"));
        QCOMPARE(t.mono, QString("DejaVu Sans Mono"));
    }
    void acceptsShortAndAlphaColours() {
        const ThemeData t = themeFromJson(
            "{\"colors\": {\"background\": \"#FFF\", \"panel\": \"#80AABBCC\", \"accent\": \"#ABCDEF\"}}", builtinTheme());
        QCOMPARE(t.background, QString("#fff"));
        QCOMPARE(t.panel, QString("#80aabbcc"));
        QCOMPARE(t.accent, QString("#abcdef"));
    }
    void missingKeysKeepTheFallback() {
        ThemeData fb = builtinTheme();
        fb.id = "mine";
        fb.name = "Mine";
        QString error;
        const ThemeData t = themeFromJson("{\"colors\": {\"accent\": \"#ff0000\"}}", fb, &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(t.id, QString("mine"));
        QCOMPARE(t.name, QString("Mine"));
        QCOMPARE(t.accent, QString("#ff0000"));
        QCOMPARE(t.background, fb.background);
        QCOMPARE(t.panel, fb.panel);
        QCOMPARE(t.text, fb.text);
        QCOMPARE(t.dim, fb.dim);
        QCOMPARE(t.mono, fb.mono);
        QCOMPARE(t.warn, fb.warn);
    }
    void badColourKeepsTheFallbackForThatKeyOnly() {
        const ThemeData fb = builtinTheme();
        QString error;
        const ThemeData t = themeFromJson(
            "{\"colors\": {\"background\": \"not a colour\", \"panel\": 12, \"accent\": \"#zzzzzz\", \"text\": \"#123456\", \"dim\": \"#12345\"}}",
            fb, &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(t.background, fb.background);
        QCOMPARE(t.panel, fb.panel);
        QCOMPARE(t.accent, fb.accent);
        QCOMPARE(t.text, QString("#123456"));
        QCOMPARE(t.dim, fb.dim);
    }
    void badFontAndNameKeepTheFallback() {
        const ThemeData fb = builtinTheme();
        const ThemeData t = themeFromJson("{\"name\": 5, \"font\": {\"mono\": \"\"}}", fb);
        QCOMPARE(t.name, fb.name);
        QCOMPARE(t.mono, fb.mono);
    }
    void badJsonReturnsTheFallbackAndAnError() {
        const ThemeData fb = builtinTheme();
        QString error;
        const ThemeData t = themeFromJson("{ \"colors\": ", fb, &error);
        QVERIFY(!error.isEmpty());
        QVERIFY(t == fb);
    }
    void nonObjectIsAnError() {
        QString error;
        const ThemeData t = themeFromJson("[1, 2]", builtinTheme(), &error);
        QVERIFY(!error.isEmpty());
        QVERIFY(t == builtinTheme());
    }
    void emptyInputIsAnError() {
        QString error;
        const ThemeData t = themeFromJson(QByteArray(), builtinTheme(), &error);
        QVERIFY(!error.isEmpty());
        QVERIFY(t == builtinTheme());
    }
    void emptyObjectIsTheFallback() {
        QString error;
        const ThemeData t = themeFromJson("{}", builtinTheme(), &error);
        QVERIFY(error.isEmpty());
        QVERIFY(t == builtinTheme());
    }
    void warnIsOptionalAndDefaultsToRed() {
        QString error;
        const ThemeData t = themeFromJson("{\"colors\": {\"accent\": \"#00ff00\"}}", builtinTheme(), &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(t.warn, QString("#ff5d5d"));
        QCOMPARE(t.accent, QString("#00ff00"));
    }
    void warnIsReadAndValidated() {
        const ThemeData good = themeFromJson("{\"colors\": {\"warn\": \"#C62828\"}}", builtinTheme());
        QCOMPARE(good.warn, QString("#c62828"));
        const ThemeData bad = themeFromJson("{\"colors\": {\"warn\": \"red\"}}", builtinTheme());
        QCOMPARE(bad.warn, builtinTheme().warn);
        const ThemeData notAString = themeFromJson("{\"colors\": {\"warn\": 7}}", builtinTheme());
        QCOMPARE(notAString.warn, builtinTheme().warn);
    }
    void warnTakesPartInEquality() {
        ThemeData a = builtinTheme();
        ThemeData b = builtinTheme();
        QVERIFY(a == b);
        b.warn = "#123456";
        QVERIFY(a != b);
    }
    void errorPointerIsOptional() {
        QVERIFY(themeFromJson("nope", builtinTheme()) == builtinTheme());
    }
};

QTEST_MAIN(TstTheme)
#include "tst_theme.moc"
