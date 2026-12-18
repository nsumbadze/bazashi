// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QTableView>

class QMenu;

namespace bazashi::ui {

class ClipboardCommands;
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
    void setClipboardCommands(ClipboardCommands* commands, const QString& qualifiedTable);
    void addCopyActions(QMenu& menu);
    [[nodiscard]] QString qualifiedTable() const { return m_qualifiedTable; }

    /// Room added to a column beyond its widest measured cell or header, so
    /// the end of one value does not run into the start of the next.
    static constexpr int kColumnPadding = 16;
    /// The narrowest a fitted column gets: an `id` of 1 is still a target
    /// worth clicking, and reads as a column rather than a sliver.
    static constexpr int kMinFittedColumnWidth = 64;
    /// The widest a fitted column gets. Under a third of a 1920 px screen, so
    /// a long JSON or text value shows a useful run of its contents while a
    /// couple of them and the short columns around them still fit without
    /// scrolling sideways. The user can drag any column wider.
    static constexpr int kMaxFittedColumnWidth = 600;

    /// Sizes columns to their content once, on the first chunk, and not again.
    /// Re-fitting on every chunk would make a streaming result jitter for as
    /// long as it took to arrive. The header's type and key mark count as
    /// content; when they arrive after the fit, a fitted column grows to show
    /// them, still within kMaxFittedColumnWidth.
    void fitColumnsOnce();

    /// Forgets the fit and the widths kept across a reload, so the next
    /// chunk fits afresh. For a new run, not for another page of the same one.
    void resetFitState();

    void setModel(QAbstractItemModel* model) override;

    /// The column header, for the marks a browse view puts on it. A console
    /// result leaves them alone -- nothing there is sorted or filtered by us.
    [[nodiscard]] GridHeader* columnHeader() const noexcept { return m_header; }

protected:
    void mousePressEvent(QMouseEvent* event) override;

private:
    GridHeader* m_header = nullptr;
    ClipboardCommands* m_clipboard = nullptr;
    QString m_qualifiedTable;
    bool m_fitted = false;
    /// Column widths from before the model last reset, put back when the
    /// same number of columns returns. Another page is a clear() and then a
    /// beginResult(): the header drops every section at the empty model in
    /// between, so without this a fitted or dragged width is lost.
    QList<int> m_keptWidths;
    /// The widths fitColumnsOnce() gave, so a header that learns its type
    /// afterwards can widen a column the fit sized -- and leave alone one the
    /// user has dragged since.
    QList<int> m_fittedWidths;
    QMetaObject::Connection m_aboutToReset;
    QMetaObject::Connection m_reset;
    QMetaObject::Connection m_headerChanged;

    /// The catalog answered after the fit: room for the type, within the cap.
    void widenForHeaders(int first, int last);
};

} // namespace bazashi::ui
