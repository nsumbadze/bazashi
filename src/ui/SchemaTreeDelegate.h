// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStyledItemDelegate>

namespace bazashi::ui {

/// Draws the sidebar's rows: a Nerd Font glyph for the node's kind, then its
/// name, then its type in muted text.
///
/// A delegate rather than a decoration pixmap per row, because the glyph is
/// text: it wants the monospace font, the row's own colour, and no icon cache.
/// When the resolved font has no Nerd Font glyphs the model returns none and
/// this draws the row exactly as Qt would have.
class SchemaTreeDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option,
                                 const QModelIndex& index) const override;
};

} // namespace bazashi::ui
