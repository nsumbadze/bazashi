// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QWidget>

#include <optional>

#include "app/SafetyPolicy.h"
#include "app/SqlFile.h"
#include "core/Error.h"
#include "core/QuerySourceSpan.h"
#include "core/StatementBatch.h"
#include "core/sql/RowWindow.h"
#include "db/api/ResultChunk.h"
#include "ui/ResultGrid.h"

class QComboBox;
class QLabel;
class QPoint;
class QPushButton;
class QSplitter;
class QTabWidget;
class QToolButton;

namespace bazashi::app {
class CompletionCatalog;
class Connection;
} // namespace bazashi::app

namespace bazashi::ui {

class PlanView;
class ResultTableModel;
class SqlCompleter;
class SqlEditor;
class StatusStrip;

/// One editor, one grid, one status line, bound to one connection.
///
/// The tab owns the execution id of whatever it is running and filters every
/// signal from the connection by it. Two tabs share a connection, so results
/// arrive for statements this tab never started.
class QueryTab : public QWidget {
    Q_OBJECT

public:
    explicit QueryTab(app::Connection* connection, QWidget* parent = nullptr);

    [[nodiscard]] SqlEditor* editor() const noexcept { return m_editor; }
    [[nodiscard]] app::Connection* connection() const noexcept { return m_connection; }
    /// A statement is in flight, or a run of several has more to send.
    [[nodiscard]] bool isRunning() const noexcept {
        return m_executionId != 0 || m_batch.has_value();
    }
    /// The rows on show: the result tab in front after a run of several
    /// statements. Exposed so that exporting reads the same chunks the grid is
    /// painting, rather than re-running the statement and writing a different
    /// result than the one the user is looking at.
    [[nodiscard]] ResultTableModel* resultModel() const;

    /// Which page of a statement's rows a result holds. A plain read is sent
    /// with a LIMIT, as DataGrip does, so a large table is a page rather than
    /// a memory error; anything else runs as written. See core/sql/RowWindow.
    struct Page {
        /// The statement as the user wrote it, not as sent.
        core::QuerySourceSpan statement;
        core::sql::RowWindow window;
        bool paged = false;
    };
    /// Rows per page until the user picks another. DataGrip's default.
    static constexpr qint64 kDefaultPageSize = 500;

    /// One result of a run of several statements.
    struct BatchResult {
        ResultTableModel* model = nullptr;
        /// The editor line the statement starts on.
        qint64 line = 0;
        /// The statement's position in the run, counted from 1.
        qint64 ordinal = 0;
        Page page;
    };
    /// The results of the last run of several statements, in order. Empty
    /// after a run of one: its result is resultModel(), as it always was.
    [[nodiscard]] const QList<BatchResult>& batchResults() const noexcept { return m_batchResults; }
    /// A run of several statements keeps this many results. The rest still
    /// run; their rows are not held.
    static constexpr int kMaxBatchResults = 20;

    void setText(const QString& sql);
    [[nodiscard]] QString text() const;
    [[nodiscard]] int cursorPosition() const;
    void setCursorPosition(int position);

    /// Restores the splitter proportions saved in the workspace.
    [[nodiscard]] QByteArray splitterState() const;
    void restoreSplitterState(const QByteArray& state);

    void applyTheme();
    /// The grid on show: the result tab in front after a run of several.
    [[nodiscard]] ResultGrid* resultGrid() const;

    /// From preferences: widen confirmations to every write. Pushed in rather
    /// than read from a singleton, so a tab has no opinion about where the
    /// setting lives.
    void setConfirmEveryWrite(bool confirm) { m_confirmEveryWrite = confirm; }

    /// Gives the editor suggestions from this connection's catalog. Pushed in
    /// rather than fetched, so a tab has no opinion about who owns the names.
    void setCompletionCatalog(const app::CompletionCatalog& catalog);
    [[nodiscard]] SqlCompleter* completer() const noexcept { return m_completer; }

    /// Makes this the editor of `path`, as read from disk in `format`. A
    /// large file turns off highlighting and completion and says so, with a
    /// way to run the file as a script instead.
    void setFile(const QString& path, const app::SqlFileFormat& format, bool large);
    [[nodiscard]] const QString& filePath() const noexcept { return m_filePath; }
    [[nodiscard]] const app::SqlFileFormat& fileFormat() const noexcept { return m_fileFormat; }
    [[nodiscard]] bool isLargeFile() const noexcept { return m_largeFile; }
    /// Edited since it was opened or last saved.
    [[nodiscard]] bool isModified() const;
    void setModified(bool modified);

public slots:
    /// The selection, or the statement under the cursor. A selection holding
    /// several statements runs them one after another, each as its own
    /// execution, with a result tab for each that returns rows.
    void run();
    /// Every statement in the editor, one after another, as run() does with a
    /// selection of several.
    void runAll();
    /// Shows another page of the result in front: the statement runs again
    /// with this window. Nothing for a result that is not paged.
    void showPage(core::sql::RowWindow window);
    /// Lays out the statement under the cursor, or the selection.
    void formatStatement();
    /// Runs EXPLAIN over the statement under the cursor and shows the plan in
    /// place of the grid. `analyze` actually executes it, which is why the
    /// safety policy treats it as a write.
    void explain(bool analyze);
    void cancel();

signals:
    void runningChanged(bool running);

    /// A statement finished. The window records it in the history, which the
    /// tab has no business knowing about -- and which the user can turn off.
    void statementFinished(QString statement, qint64 durationMs, bool succeeded);

    /// The user asked to write this result to a file. See
    /// TableTab::exportRequested(): the window owns the command.
    void exportRequested();
    /// The same, for every result of a run of several statements.
    void exportAllRequested();
    /// A result grid was created for a run of several statements. The window
    /// binds the clipboard commands to it, as it does to the first grid.
    void gridAdded(bazashi::ui::ResultGrid* grid);
    void titleHintChanged(const QString& hint);
    /// The file, or whether it has unsaved changes, changed: the window
    /// relabels the tab.
    void fileStateChanged();
    /// The large-file banner's button: run the file on disk with Run SQL file.
    void runAsScriptRequested(const QString& path);

private:
    /// Shows the confirmation and returns whether to go ahead.
    [[nodiscard]] bool confirmDangerousStatement(const app::SafetyDecision& decision,
                                                 const QString& sql);

    void showResultMenu(ResultGrid* grid, const QPoint& position);

    /// Whether Run can go ahead at all; says why not on the status strip.
    [[nodiscard]] bool readyToRun();
    /// Sends one statement, after its confirmation, as Run always has.
    void runOne(const core::QuerySourceSpan& span);
    /// Starts a run of several statements, after one confirmation for all of
    /// them.
    void runSeveral(const QList<core::QuerySourceSpan>& statements);
    void sendNextInBatch();
    void finishBatch(const db::CommandSummary& last);
    /// Back to one grid with no tabs.
    void clearBatchResults();
    void onBatchResultFinished(const db::CommandSummary& summary);

    /// The first page of `statement` at the chosen page size.
    [[nodiscard]] Page firstPage(const core::QuerySourceSpan& statement) const;
    /// Sends `page`: with its LIMIT when it is paged, as written otherwise.
    [[nodiscard]] quint64 executePage(const Page& page);
    /// The page of the result in front, or null when there is no result.
    [[nodiscard]] const Page* pageInFront() const;
    void updatePager();
    /// The pager's row is also where export sits, so it is there for any
    /// result with columns; the page controls only for a paged one.
    void updateResultBar(bool paged);
    void updateLargeFileBanner();

    void onResultStarted(quint64 executionId, const QList<db::ColumnMeta>& columns);
    void onRowsChunk(quint64 executionId, const db::ResultChunkPtr& chunk);
    void onResultFinished(quint64 executionId, const db::CommandSummary& summary);

    app::Connection* m_connection = nullptr;
    SqlEditor* m_editor = nullptr;
    SqlCompleter* m_completer = nullptr;
    ResultGrid* m_grid = nullptr;
    PlanView* m_plan = nullptr;
    ResultTableModel* m_model = nullptr;
    StatusStrip* m_status = nullptr;
    QSplitter* m_splitter = nullptr;
    QWidget* m_largeBanner = nullptr;
    QLabel* m_largeText = nullptr;
    QPushButton* m_runAsScript = nullptr;

    QString m_filePath;
    app::SqlFileFormat m_fileFormat;
    bool m_largeFile = false;

    bool m_confirmEveryWrite = false;
    /// Set while an EXPLAIN is in flight, so its single JSON row is read as a
    /// plan rather than shown as a one-cell result.
    bool m_explaining = false;
    QString m_planJson;

    quint64 m_executionId = 0;
    core::QuerySourceSpan m_span;
    /// What the status strip's error points at, for click-to-jump.
    core::Error m_lastError;

    /// A run of several statements, while it lasts.
    std::optional<core::StatementBatch> m_batch;
    QTabWidget* m_resultTabs = nullptr;
    QList<BatchResult> m_batchResults;
    /// Where the statement in flight writes its rows; null when it returned
    /// none yet, or when kMaxBatchResults are already held.
    ResultTableModel* m_batchModel = nullptr;
    ResultGrid* m_batchGrid = nullptr;
    int m_batchResultsNotKept = 0;

    Page m_singlePage;
    /// The page of the batch statement in flight, until its tab exists.
    Page m_pendingPage;
    qint64 m_pageSize = kDefaultPageSize;
    /// Set while another page of an existing result is loading: its rows go
    /// here, not to a new result.
    ResultTableModel* m_reloadModel = nullptr;
    QWidget* m_pager = nullptr;
    QLabel* m_pageLabel = nullptr;
    QComboBox* m_pageSizeBox = nullptr;
    QToolButton* m_previousPage = nullptr;
    QToolButton* m_nextPage = nullptr;
    QToolButton* m_exportResult = nullptr;
    QToolButton* m_exportAll = nullptr;
};

} // namespace bazashi::ui
