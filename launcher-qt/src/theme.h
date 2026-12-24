// theme.h - every colour, size and font of the launcher window. Change the look here.
#pragma once

#include <QColor>
#include <QString>

namespace theme {

// near black with the Collection's yellow-gold accent
inline const QColor bg{"#0c0c0e"};
inline const QColor panel{"#a6141417"};
inline const QColor card{"#b0151519"};
inline const QColor cardLine{"#25252c"};
inline const QColor field{"#9c222228"};
inline const QColor fieldHi{"#b42c2c34"};
inline const QColor line{"#2f2f37"};
inline const QColor text{"#f2efe8"};
inline const QColor muted{"#a3a09a"};
inline const QColor dim{"#6c6a70"};
inline const QColor gold{"#e8b23e"};
inline const QColor goldHi{"#f7c75e"};
inline const QColor ink{"#16110a"};
inline const QColor red{"#c4553f"};
inline const QColor transparent{Qt::transparent};

constexpr int radiusCard = 16;
constexpr int radiusField = 10;
constexpr int gutter = 40;
constexpr int windowWidth = 1340;   // the side bar plus the page as wide as before
constexpr int sidebarWidth = 236;
constexpr int sectionsWidth = 166;  // the card with a page's own sections (Multiplayer), left of its cards
inline const QColor discord{"#5865f2"};       // the DISCORD tab: Discord's blue (its mark)
inline const QColor discordText{"#8c95ff"};   // its name, light enough on the dark side bar
inline const QColor discordHi{"#aeb4ff"};     // its name under the pointer
inline const QColor green{"#5fb36a"};   // a good step's check

inline const QString serif = QStringLiteral("Georgia");
inline const QString sans = QStringLiteral("Segoe UI");
inline const QString sansSemi = QStringLiteral("Segoe UI Semibold");

constexpr int fontSmall = 12;
constexpr int fontBody = 13;
constexpr int fontRowTitle = 14;
constexpr int fontSection = 16;

// a colour the launcher core names (pages.cpp): its own colours keep their meaning (gold notes, dim paths, red errors);
// false when it names none
inline bool mapColor(const QString &name, QColor *out)
{
    const QString k = name.toLower();
    if (k == "#e8b23e" || k == "#f7c75e") *out = gold;
    else if (k == "#a3a09a") *out = muted;
    else if (k == "#6c6a70") *out = dim;
    else if (k == "#c4553f") *out = red;
    else if (k == "#16110a") *out = ink;
    else if (k.isEmpty() || k == "#f2efe8") *out = text;
    else if (QColor::isValidColorName(name)) *out = QColor::fromString(name);
    else return false;
    return true;
}

} // namespace theme
