// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ConnectionIcons.h"

#include <QCoreApplication>
#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include <algorithm>
#include <array>
#include <cmath>

#include "ui/Theme.h"

namespace bazashi::ui::icons {
namespace {

/// Every glyph is drawn in a 24x24 box and scaled from there, so one set of
/// coordinates serves the sidebar, the tab bar and any future toolbar.
constexpr qreal kDesignSize = 24.0;

QPainterPath databasePath() {
    QPainterPath path;
    path.addEllipse(QRectF(4, 3, 16, 5));
    path.addRect(QRectF(4, 5.5, 16, 6));
    path.addEllipse(QRectF(4, 9, 16, 5));
    path.addRect(QRectF(4, 11.5, 16, 6));
    path.addEllipse(QRectF(4, 15, 16, 5));
    return path.simplified();
}

QPainterPath serverPath() {
    QPainterPath path;
    path.addRoundedRect(QRectF(3, 4, 18, 6), 2, 2);
    path.addRoundedRect(QRectF(3, 14, 18, 6), 2, 2);
    return path;
}

QPainterPath cloudPath() {
    // united() rather than simplified(): simplifying a path of overlapping
    // ellipses obeys the fill rule and punches holes where three of them meet,
    // which drew a bowl with two bites out of it rather than a cloud.
    const auto disc = [](qreal x, qreal y, qreal diameter) {
        QPainterPath circle;
        circle.addEllipse(QRectF(x, y, diameter, diameter));
        return circle;
    };

    QPainterPath base;
    base.addRoundedRect(QRectF(4, 13, 16, 5), 2.5, 2.5);
    return base.united(disc(4, 10, 8)).united(disc(8, 5, 11)).united(disc(13, 9.5, 7));
}

QPainterPath containerPath() {
    QPainterPath path;
    path.addRoundedRect(QRectF(3, 5, 18, 14), 2, 2);
    // Not named `slots`: Qt defines that as a macro, and the error it produces
    // does not mention Qt at all.
    QPainterPath bars;
    bars.addRect(QRectF(7, 8, 2, 8));
    bars.addRect(QRectF(11, 8, 2, 8));
    bars.addRect(QRectF(15, 8, 2, 8));
    return path.subtracted(bars);
}

QPainterPath flaskPath() {
    QPainterPath path;
    path.moveTo(9, 3);
    path.lineTo(15, 3);
    path.lineTo(15, 9);
    path.lineTo(20, 19);
    path.quadTo(21, 21, 18.5, 21);
    path.lineTo(5.5, 21);
    path.quadTo(3, 21, 4, 19);
    path.lineTo(9, 9);
    path.closeSubpath();
    return path;
}

QPainterPath shieldPath() {
    QPainterPath path;
    path.moveTo(12, 2);
    path.lineTo(20, 5);
    path.lineTo(20, 12);
    path.quadTo(20, 19, 12, 22);
    path.quadTo(4, 19, 4, 12);
    path.lineTo(4, 5);
    path.closeSubpath();
    return path;
}

QPainterPath starPath() {
    QPainterPath path;
    // Ten alternating points on two radii, which is what makes a star a star
    // rather than five triangles that nearly meet.
    constexpr qreal kOuter = 10.0;
    constexpr qreal kInner = 4.2;
    constexpr qreal kCentre = 12.0;
    for (int step = 0; step < 10; ++step) {
        const qreal radius = (step % 2 == 0) ? kOuter : kInner;
        const qreal angle = (-M_PI / 2.0) + (step * M_PI / 5.0);
        const QPointF point(kCentre + (radius * std::cos(angle)),
                            kCentre + (radius * std::sin(angle)));
        if (step == 0) {
            path.moveTo(point);
        } else {
            path.lineTo(point);
        }
    }
    path.closeSubpath();
    return path;
}

QPainterPath boltPath() {
    QPainterPath path;
    path.moveTo(13, 2);
    path.lineTo(5, 13.5);
    path.lineTo(11, 13.5);
    path.lineTo(10, 22);
    path.lineTo(19, 10);
    path.lineTo(12.5, 10);
    path.closeSubpath();
    return path;
}

struct Glyph {
    const char* name = nullptr;
    const char* label = nullptr;
    /// Drawn form. Always present, because it is also the fallback for a
    /// vendor mark on a machine whose font has no Nerd Font glyphs.
    QPainterPath (*path)() = nullptr;
    /// Nerd Font code point, or 0 for the drawn shapes. Vendor marks are
    /// glyphs rather than paths on purpose: nobody wants a hand-traced
    /// elephant, and the fonts already ship the real ones.
    char32_t codePoint = 0;
};

const std::array<Glyph, 12>& glyphs() {
    static const std::array<Glyph, 12> table{{
        {.name = "database",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "Database"),
         .path = databasePath},
        {.name = "postgres",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "PostgreSQL"),
         .path = databasePath,
         .codePoint = U'\ue76e'},
        {.name = "mysql",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "MySQL"),
         .path = databasePath,
         .codePoint = U'\ue704'},
        {.name = "mariadb",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "MariaDB"),
         .path = databasePath,
         // Nerd Fonts has no MariaDB mark, so this is a neutral database
         // glyph distinct from the MySQL one. Labelling it MariaDB while
         // drawing MySQL's dolphin would be worse than not being a logo.
         .codePoint = U'\uebb7'},
        {.name = "sqlite",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "SQLite"),
         .path = databasePath,
         .codePoint = U'\ue7c4'},
        {.name = "server",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "Server"),
         .path = serverPath},
        {.name = "cloud",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "Cloud"),
         .path = cloudPath},
        {.name = "container",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "Container"),
         .path = containerPath},
        {.name = "flask",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "Testing"),
         .path = flaskPath},
        {.name = "shield",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "Protected"),
         .path = shieldPath},
        {.name = "star",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "Favourite"),
         .path = starPath},
        {.name = "bolt",
         .label = QT_TRANSLATE_NOOP("bazashi::ui::icons", "Fast"),
         .path = boltPath},
    }};
    return table;
}

const Glyph& glyphFor(const QString& name) {
    for (const Glyph& glyph : glyphs()) {
        if (name == QLatin1StringView(glyph.name)) {
            return glyph;
        }
    }
    return glyphs().front();
}

QPixmap render(const Glyph& glyph, const QColor& tint, int size) {
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // A vendor mark is a font glyph when the font has it. Checked per code
    // point rather than per family: Nerd Font patches differ, and a missing
    // glyph draws a tofu box, which is the one thing worse than the plain
    // shape below.
    if (glyph.codePoint != 0 && Typography::shared().hasGlyph(glyph.codePoint)) {
        QFont font(Typography::shared().monoFamily);
        font.setPixelSize(static_cast<int>(size * 0.86));
        painter.setFont(font);
        painter.setPen(tint);
        painter.drawText(
            QRect(0, 0, size, size), Qt::AlignCenter, QString::fromUcs4(&glyph.codePoint, 1));
        return pixmap;
    }

    painter.scale(size / kDesignSize, size / kDesignSize);
    painter.setPen(Qt::NoPen);
    painter.setBrush(tint);
    painter.drawPath(glyph.path());
    return pixmap;
}

} // namespace

QStringList connectionIconNames() {
    QStringList names;
    names.reserve(static_cast<qsizetype>(glyphs().size()));
    for (const Glyph& glyph : glyphs()) {
        names.append(QString::fromUtf8(glyph.name));
    }
    return names;
}

QString connectionIconLabel(const QString& name) {
    return QCoreApplication::translate("bazashi::ui::icons", glyphFor(name).label);
}

bool isKnownConnectionIcon(const QString& name) {
    return std::ranges::any_of(
        glyphs(), [&name](const Glyph& glyph) { return name == QLatin1StringView(glyph.name); });
}

bool isDistinctlyDrawn(const QString& name) {
    const Glyph& glyph = glyphFor(name);
    if (glyph.codePoint == 0) {
        return true; // A drawn shape is always its own drawing.
    }
    return Typography::shared().hasGlyph(glyph.codePoint);
}

QPixmap connectionPixmap(const QString& name, const QColor& tint, int size) {
    return render(glyphFor(name), tint, size);
}

QIcon connectionIcon(const QString& name, const QColor& tint) {
    const Glyph& glyph = glyphFor(name);
    QIcon icon;
    // The three sizes a tree row, a tab and a high-DPI tab actually ask for.
    for (int size : {16, 24, 32}) {
        icon.addPixmap(render(glyph, tint, size));
    }
    return icon;
}

} // namespace bazashi::ui::icons
