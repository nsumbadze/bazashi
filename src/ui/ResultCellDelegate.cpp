// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ResultCellDelegate.h"

#include <QFontMetrics>

#include <algorithm>

#include "ui/ResultGrid.h"

namespace bazashi::ui {
namespace {

/// Characters kept per average character width. One would exactly fill a
/// monospaced cell; a proportional fallback font's narrowest glyphs are about
/// a third of its average, and keeping too few would end the text short of
/// the cell's edge.
constexpr qsizetype kOverscan = 3;

constexpr char16_t kLineBreakMark = u'\u21B5';
constexpr char16_t kEllipsis = u'\u2026';

} // namespace

QString ResultCellDelegate::shownText(const QString& text, int width, const QFontMetrics& metrics) {
    const int pixels = width > 0 ? width : ResultGrid::kMaxFittedColumnWidth;
    const int advance = std::max(1, metrics.averageCharWidth());
    qsizetype keep = ((pixels / advance) + 1) * kOverscan;

    const bool cut = text.size() > keep;
    const bool breaks = text.contains(QLatin1Char('\n')) || text.contains(QLatin1Char('\r'));
    if (!cut && !breaks) {
        return text;
    }

    // Never split a surrogate pair: half of one is not a character.
    if (cut && text.at(keep - 1).isHighSurrogate()) {
        --keep;
    }
    QString shown = cut ? text.left(keep) : text;

    if (breaks) {
        const QChar mark =
            metrics.inFont(QChar(kLineBreakMark)) ? QChar(kLineBreakMark) : QChar(QLatin1Char(' '));
        shown.replace(QStringLiteral("\r\n"), QString(mark));
        shown.replace(QLatin1Char('\n'), mark);
        shown.replace(QLatin1Char('\r'), mark);
    }
    if (cut) {
        shown.append(QChar(kEllipsis));
    }
    return shown;
}

QSize ResultCellDelegate::sizeHint(const QStyleOptionViewItem& option,
                                   const QModelIndex& index) const {
    // Measured against the widest a fitted column gets, not the width the
    // column happens to have now: fitting a column to text that was cut to
    // its current width would only ever shrink it.
    QStyleOptionViewItem unbounded = option;
    unbounded.rect.setWidth(0);
    return QStyledItemDelegate::sizeHint(unbounded, index);
}

void ResultCellDelegate::initStyleOption(QStyleOptionViewItem* option,
                                         const QModelIndex& index) const {
    QStyledItemDelegate::initStyleOption(option, index);
    if (option->features.testFlag(QStyleOptionViewItem::HasDisplay)) {
        option->text = shownText(option->text, option->rect.width(), option->fontMetrics);
    }
}

} // namespace bazashi::ui
