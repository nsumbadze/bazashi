// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QTableView>

namespace bazashi::ui {

class GridHeader;

/// The result grid.
///
/// Deliberately thin: a QTableView over a QAbstractTableModel is already
/// virtualized, materializing only the cells on screen. Anything that reached
/// for setIndexWidget would throw that away, which is why nothing here does.
class ResultGrid : public QTableView {
    Q_OBJECT

public:
    explicit ResultGrid(QWidget* parent = nullptr);

    void applyTheme();

    /// Sizes columns to their content once, on the first chunk, and not again.
    /// Re-fitting on every chunk would make a streaming result jitter for as
    /// long as it took to arrive.
    void fitColumnsOnce();

    void resetFitState();

    /// The column header, for the marks a browse view puts on it. A console
    /// result leaves them alone -- nothing there is sorted or filtered by us.
    [[nodiscard]] GridHeader* columnHeader() const noexcept { return m_header; }

private:
    GridHeader* m_header = nullptr;
    bool m_fitted = false;
};

} // namespace bazashi::ui
