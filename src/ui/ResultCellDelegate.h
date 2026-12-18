// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStyledItemDelegate>

class QFontMetrics;

namespace bazashi::ui {

/// Paints a result cell with no more of its value than the cell can show.
///
/// Qt lays out and elides a cell's *whole* display text on every paint, and
/// with a stylesheet it does so more than once per cell. A 20 KB JSON value in
/// a 600 px column costs that layout forty times a scroll step, for the
/// eighty-odd characters anyone can see -- measured by tst_resultscroll at
/// 190 ms a step, against 4 ms for short values.
///
/// The cut happens here, at the paint, and nowhere else. The model's
/// DisplayRole and EditRole stay the full value, so Copy, export, editing and
/// "filter to this value" read what the server sent; nothing that reads a
/// value for real can be handed the shortened text.
class ResultCellDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    using QStyledItemDelegate::QStyledItemDelegate;

    /// What a cell `width` pixels wide shows of `text`: enough characters to
    /// overfill it even in a proportional font, with line breaks drawn as ↵ (a
    /// space when the font has no such glyph) so the start of a multi-line
    /// value is what is shown, and a trailing … when anything was cut. A
    /// `width` of zero or less means "as wide as a fitted column gets".
    [[nodiscard]] static QString
    shownText(const QString& text, int width, const QFontMetrics& metrics);

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option,
                                 const QModelIndex& index) const override;

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override;
};

} // namespace bazashi::ui
