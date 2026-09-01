// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/StyleAssets.h"

#include <QCryptographicHash>
#include <QDir>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStandardPaths>

#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

constexpr int kSize = 16;

/// Bumped whenever the drawings below change.
///
/// The cache is keyed on the theme's colours, which is not enough on its own:
/// changing how an asset is *drawn* leaves the colours identical, so every
/// existing installation would keep rendering yesterday's arrows forever. The
/// version is part of the key for exactly that reason.
constexpr int kAssetVersion = 3;

QImage chevron(const QColor& color, int direction) {
    QImage image(kSize, kSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 1.4);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::MiterJoin);
    painter.setPen(pen);

    const qreal centre = kSize / 2.0;
    const qreal reach = 3.0;
    QPainterPath path;
    if (direction == 0) {
        path.moveTo(centre - reach, centre - (reach * 0.6));
        path.lineTo(centre, centre + (reach * 0.6));
        path.lineTo(centre + reach, centre - (reach * 0.6));
    } else if (direction == 1) {
        path.moveTo(centre - reach, centre + (reach * 0.6));
        path.lineTo(centre, centre - (reach * 0.6));
        path.lineTo(centre + reach, centre + (reach * 0.6));
    } else {
        path.moveTo(centre - (reach * 0.6), centre - reach);
        path.lineTo(centre + (reach * 0.6), centre);
        path.lineTo(centre - (reach * 0.6), centre + reach);
    }
    painter.drawPath(path);
    return image;
}

/// The X on a tab.
///
/// Drawn rather than left to Qt: the default is a hairline cross in the text
/// colour, which on a dark theme is a smudge the eye slides off. On hover it
/// gets a filled disc behind it, so the target is obvious before the click.
QImage tabClose(const Palette& palette, bool hovered) {
    QImage image(kSize, kSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const qreal centre = kSize / 2.0;
    if (hovered) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette.error);
        painter.drawEllipse(QPointF(centre, centre), centre - 1.0, centre - 1.0);
    }

    QPen pen(hovered ? palette.background : palette.muted, 1.6);
    pen.setCapStyle(Qt::RoundCap);
    painter.setPen(pen);

    const qreal reach = 3.2;
    painter.drawLine(QPointF(centre - reach, centre - reach),
                     QPointF(centre + reach, centre + reach));
    painter.drawLine(QPointF(centre + reach, centre - reach),
                     QPointF(centre - reach, centre + reach));
    return image;
}

QImage checkbox(const Palette& palette, bool checked) {
    QImage image(kSize, kSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    const QRectF box(1.5, 1.5, kSize - 3.0, kSize - 3.0);

    painter.setRenderHint(QPainter::Antialiasing, false);
    // Muted, not border: the border colour is chosen to disappear into the
    // background, which is right for a hairline between panels and wrong for
    // the only thing telling the user there is a checkbox here at all.
    painter.setPen(QPen(checked ? palette.accent : palette.muted, 1));
    painter.setBrush(checked ? QBrush(palette.accent) : Qt::NoBrush);
    painter.drawRect(box);

    if (checked) {
        painter.setRenderHint(QPainter::Antialiasing, true);
        QPen tick(palette.background, 1.9);
        tick.setCapStyle(Qt::RoundCap);
        tick.setJoinStyle(Qt::MiterJoin);
        painter.setPen(tick);
        QPainterPath path;
        path.moveTo(box.left() + 3.0, box.center().y());
        path.lineTo(box.center().x() - 0.6, box.bottom() - 3.2);
        path.lineTo(box.right() - 2.8, box.top() + 3.2);
        painter.drawPath(path);
    }
    return image;
}

QString fingerprint(const Palette& palette) {
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(QByteArray::number(kAssetVersion));
    for (const QColor& color : {palette.foreground,
                                palette.muted,
                                palette.border,
                                palette.accent,
                                palette.background,
                                palette.error}) {
        hash.addData(color.name(QColor::HexArgb).toUtf8());
    }
    return QString::fromUtf8(hash.result().toHex().left(12));
}

} // namespace

QString StyleAssets::ensureFor(const Palette& palette) {
    const QString root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (root.isEmpty()) {
        return {};
    }

    QString directory = root + QStringLiteral("/style/") + fingerprint(palette);
    if (QFileInfo::exists(directory + QStringLiteral("/check-on.png"))) {
        // Already rendered for these exact colours. The fingerprint is what
        // makes that safe: a different theme is a different directory rather
        // than the same file with yesterday's colours in it.
        return directory;
    }
    if (!QDir().mkpath(directory)) {
        return {};
    }

    struct Asset {
        const char* name;
        QImage image;
    };
    const Asset assets[] = {
        {.name = "arrow-down.png", .image = chevron(palette.muted, 0)},
        {.name = "arrow-down-hover.png", .image = chevron(palette.foreground, 0)},
        {.name = "arrow-up.png", .image = chevron(palette.muted, 1)},
        {.name = "arrow-up-hover.png", .image = chevron(palette.foreground, 1)},
        {.name = "arrow-right.png", .image = chevron(palette.muted, 2)},
        {.name = "check-off.png", .image = checkbox(palette, false)},
        {.name = "check-on.png", .image = checkbox(palette, true)},
        {.name = "tab-close.png", .image = tabClose(palette, false)},
        {.name = "tab-close-hover.png", .image = tabClose(palette, true)},
    };

    for (const auto& asset : assets) {
        if (!asset.image.save(directory + QLatin1Char('/') + QLatin1StringView(asset.name))) {
            return {};
        }
    }
    return directory;
}

QString StyleAssets::path(const QString& directory, const QString& name) {
    if (directory.isEmpty()) {
        return {};
    }
    QString absolute = directory + QLatin1Char('/') + name;
    return absolute.replace(QLatin1Char('\\'), QLatin1Char('/'));
}

} // namespace bazashi::ui
