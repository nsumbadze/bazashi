// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ResultGrid.h"

#include <QHeaderView>
#include <QMouseEvent>
#include <QScrollBar>

#include <algorithm>

#include "ui/ClipboardCommands.h"
#include "ui/GridHeader.h"
#include "ui/ResultCellDelegate.h"
#include "ui/Theme.h"

namespace bazashi::ui {

ResultGrid::ResultGrid(QWidget* parent)
    : QTableView(parent) {
    setAlternatingRowColors(true);
    setSelectionBehavior(QAbstractItemView::SelectItems);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setWordWrap(false);
    setShowGrid(true);
    setCornerButtonEnabled(false);
    // Paints no more of a value than its cell can show. See ResultCellDelegate
    // for why, and for why the model still serves the whole value.
    setItemDelegate(new ResultCellDelegate(this));

    // Its own header, because a browse view has to mark the sorted column and
    // the filtered ones and the stylesheet cannot draw either.
    m_header = new GridHeader(this);
    setHorizontalHeader(m_header);

    // Uniform row heights let the view calculate scroll geometry without
    // measuring every row -- the difference between instant and unusable on a
    // 200 000-row result.
    verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 8);
    horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    horizontalHeader()->setStretchLastSection(false);

    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
}

void ResultGrid::setClipboardCommands(ClipboardCommands* commands, const QString& qualifiedTable) {
    m_clipboard = commands;
    m_qualifiedTable = qualifiedTable;
}

void ResultGrid::addCopyActions(QMenu& menu) {
    if (m_clipboard != nullptr) {
        m_clipboard->addCopyActions(menu, this);
    }
}

void ResultGrid::mousePressEvent(QMouseEvent* event) {
    const QModelIndex index = indexAt(event->position().toPoint());
    if (event->button() == Qt::RightButton && index.isValid() &&
        selectionModel()->isSelected(index)) {
        setFocus(Qt::MouseFocusReason);
        selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
        event->accept();
        return;
    }
    QTableView::mousePressEvent(event);
}

void ResultGrid::applyTheme() {
    // Only the background and the gridlines. The stripe and the selection wash
    // come from the application stylesheet, and setting them again here -- with
    // surfaceAlt, which on most themes is a hair off the background -- was what
    // made a selected cell a flat grey block and the alternating rows
    // invisible.
    const Palette& palette = ThemeManager::shared().palette();
    setStyleSheet(QStringLiteral("QTableView { background: %1; gridline-color: %2; }")
                      .arg(palette.background.name(), palette.border.name()));
}

void ResultGrid::resetFitState() {
    m_fitted = false;
}

void ResultGrid::fitColumnsOnce() {
    if (m_fitted || model() == nullptr || model()->columnCount() == 0) {
        return;
    }
    m_fitted = true;

    // Only the first screenful is measured. resizeColumnsToContents() walks
    // every row, which on a large result is exactly the kind of work this
    // design exists to avoid.
    horizontalHeader()->resizeSections(QHeaderView::ResizeToContents);

    // The measurement already covers the header label and its marks; padding
    // goes on before the clamp so a capped column is exactly the cap.
    for (int column = 0; column < model()->columnCount(); ++column) {
        setColumnWidth(column,
                       std::clamp(columnWidth(column) + kColumnPadding,
                                  kMinFittedColumnWidth,
                                  kMaxFittedColumnWidth));
    }
}

} // namespace bazashi::ui
