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
    if (glyph.isEmpty() && detail.isEmpty()) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }

    QStyleOptionViewItem opt(option);
    initStyleOption(&opt, index);
    const QString name = opt.text;
    opt.text.clear();
    opt.icon = QIcon();
    opt.features &= ~QStyleOptionViewItem::HasDecoration;

    QStyle* style = opt.widget != nullptr ? opt.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

    const Palette& palette = ThemeManager::shared().palette();
    const bool selected = (opt.state & QStyle::State_Selected) != 0;

    // Whether the model *supplied* a colour, not whether the colour it did not
    // supply happens to be valid: a default-constructed QBrush is black, which
    // is a perfectly valid colour and completely invisible on a dark theme.
    const QVariant foreground = index.data(Qt::ForegroundRole);
    QColor resolved = palette.foreground;
    if (selected) {
        resolved = palette.selectionForeground;
    } else if (foreground.isValid()) {
        resolved = foreground.value<QBrush>().color();
    }

    QRect content = opt.rect.adjusted(4, 0, -6, 0);
    const QFontMetrics metrics(opt.font);

    if (!glyph.isEmpty()) {
        QFont glyphFont = opt.font;
        glyphFont.setFamily(Typography::shared().monoFamily);
        painter->setFont(glyphFont);
        painter->setPen(selected ? palette.selectionForeground : palette.muted);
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
