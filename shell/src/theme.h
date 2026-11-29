#pragma once
#include <QByteArray>
#include <QString>

// One colour scheme + monospace font family. Pure data, no QML, Qt6::Core only (no QColor, so the
// unit tests need no window system). Colours are validated "#rgb", "#rrggbb" or "#aarrggbb" strings;
// ThemeModel turns them into QColor.
struct ThemeData {
    QString id;    // file name without ".json" (set by the caller, not read from the JSON)
    QString name;  // display name
    QString background, panel, accent, text, dim;  // "#rrggbb" etc.
    QString warn;  // warning colour (low battery); optional in the file, built-in "#ff5d5d"
    QString mono;  // font family
};

inline bool operator==(const ThemeData &a, const ThemeData &b)
{
    return a.id == b.id && a.name == b.name && a.background == b.background && a.panel == b.panel
           && a.accent == b.accent && a.text == b.text && a.dim == b.dim && a.warn == b.warn && a.mono == b.mono;
}
inline bool operator!=(const ThemeData &a, const ThemeData &b) { return !(a == b); }

// The built-in theme: the shell's original colours (id "revive-dark").
ThemeData builtinTheme();

// Reads {"name": "...", "colors": {"background": "#rrggbb", ...}, "font": {"mono": "..."}}.
// A missing or invalid key keeps the value from `fallback`. Invalid JSON (or a non-object) returns
// `fallback` unchanged and sets *error; otherwise *error is cleared. The id is always fallback.id.
ThemeData themeFromJson(const QByteArray &json, const ThemeData &fallback, QString *error = nullptr);
