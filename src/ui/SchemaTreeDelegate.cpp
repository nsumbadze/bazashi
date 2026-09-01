// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SchemaTreeDelegate.h"

#include <QApplication>
#include <QFontMetrics>
#include <QPainter>

#include "ui/SchemaTreeModel.h"
#include "ui/Theme.h"

namespace bazashi::ui {

QSize SchemaTreeDelegate::sizeHint(const QStyleOptionViewItem& option,
                                   const QModelIndex& index) const {
    QSize size = QStyledItemDelegate::sizeHint(option, index);
    // Dense, but not so dense that a mouse cannot hit a row.
    size.setHeight(QFontMetrics(option.font).height() + 6);
    return size;
}

void SchemaTreeDelegate::paint(QPainter* painter,
                               const QStyleOptionViewItem& option,
                               const QModelIndex& index) const {
    const QString glyph = index.data(SchemaTreeModel::kGlyphRole).toString();
    const QString detail = index.data(SchemaTreeModel::kDetailRole).toString();

    // Every row, not only the ones with a glyph. Connection rows carry a real
    // QIcon instead, and while they fell through to the base delegate they got
    // no selection at all: the stylesheet blanks the item background so that
    // the accent below is the only thing painting it, and a row that skipped
    // this function skipped the accent too.
    QStyleOptionViewItem opt(option);
    initStyleOption(&opt, index);
    const QString name = opt.text;
    const QIcon icon = opt.icon;
    opt.text.clear();
    opt.icon = QIcon();
    opt.features &= ~QStyleOptionViewItem::HasDecoration;

    const Palette& palette = ThemeManager::shared().palette();
    const bool selected = (opt.state & QStyle::State_Selected) != 0;
    const bool hovered = (opt.state & QStyle::State_MouseOver) != 0;

    // Painted here rather than by the platform style. Left to it, a selected
    // row came out in the system highlight -- a bright blue block when the
    // view had focus and a grey one when it did not, neither of which is in
    // the theme. An accent bar over a shade of the surface says "this one" in
    // any palette, and does not change colour when focus moves.
    painter->save();
    painter->setPen(Qt::NoPen);
    if (selected) {
        // The accent at partial alpha rather than surfaceAlt: on some themes
        // the alternating-row colour is nearly the background, and a selected
        // row that cannot be told from an unselected one is not a selection.
        //
        // Selection has to beat hover clearly, not slightly. They appear
        // together constantly -- the row under the pointer is usually the row
        // just clicked -- so a wash only a little stronger than the hover
        // reads as no selection at all.
        QColor wash = palette.accent;
        wash.setAlpha(64);
        painter->fillRect(opt.rect, wash);
        painter->fillRect(QRect(opt.rect.left(), opt.rect.top(), 3, opt.rect.height()),
                          palette.accent);
    } else if (hovered) {
        QColor wash = palette.accent;
        wash.setAlpha(20);
        painter->fillRect(opt.rect, wash);
    }
    painter->restore();

    // Whether the model *supplied* a colour, not whether the colour it did not
    // supply happens to be valid: a default-constructed QBrush is black, which
    // is a perfectly valid colour and completely invisible on a dark theme.
    const QVariant foreground = index.data(Qt::ForegroundRole);
    QColor resolved = palette.foreground;
    if (selected) {
        // Foreground, not selectionForeground: the row is no longer painted in
        // the selection colour, so the text that pairs with it would be wrong.
        resolved = palette.foreground;
    } else if (foreground.isValid()) {
        resolved = foreground.value<QBrush>().color();
    }

    QRect content = opt.rect.adjusted(selected ? 7 : 4, 0, -6, 0);
    const QFontMetrics metrics(opt.font);

    // A connection's icon says which engine it is and which environment it is
    // in, so it is the one decoration that must survive selection.
    if (!icon.isNull()) {
        const int side = qMin(opt.decorationSize.height(), content.height() - 2);
        const QRect iconRect(
            content.left(), content.top() + ((content.height() - side) / 2), side, side);
        icon.paint(painter, iconRect, Qt::AlignCenter, QIcon::Normal, QIcon::On);
        content.setLeft(iconRect.right() + 6);
    }

    if (!glyph.isEmpty()) {
        QFont glyphFont = opt.font;
        glyphFont.setFamily(Typography::shared().monoFamily);
        painter->setFont(glyphFont);
        painter->setPen(palette.muted);
        const int width = QFontMetrics(glyphFont).horizontalAdvance(glyph) + 6;
        painter->drawText(content, Qt::AlignLeft | Qt::AlignVCenter, glyph);
        content.setLeft(content.left() + width);
    }

    painter->setFont(opt.font);
    painter->setPen(resolved);
    const QString elided = metrics.elidedText(name, Qt::ElideRight, content.width());
    painter->drawText(content, Qt::AlignLeft | Qt::AlignVCenter, elided);

    // The type, right-aligned and muted: it answers "what is this" without
    // competing with the name for the eye.
    if (!detail.isEmpty() && metrics.horizontalAdvance(elided) + 24 < content.width()) {
        painter->setPen(palette.muted);
        const QString shown = metrics.elidedText(
            detail, Qt::ElideRight, content.width() - metrics.horizontalAdvance(elided) - 12);
        painter->drawText(content, Qt::AlignRight | Qt::AlignVCenter, shown);
    }
}

} // namespace bazashi::ui
