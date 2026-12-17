// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QWidget>

#include "app/SafetyPolicy.h"
#include "app/SqlFile.h"
#include "core/QuerySourceSpan.h"
#include "db/api/ResultChunk.h"

class QLabel;
class QPoint;
class QPushButton;
class QSplitter;

namespace bazashi::app {
class CompletionCatalog;
class Connection;
} // namespace bazashi::app

namespace bazashi::ui {

class PlanView;
class ResultGrid;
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
    [[nodiscard]] bool isRunning() const noexcept { return m_executionId != 0; }
    /// The rows on show. Exposed so that exporting reads the same chunks the
    /// grid is painting, rather than re-running the statement and writing a
    /// different result than the one the user is looking at.
    [[nodiscard]] ResultTableModel* resultModel() const noexcept { return m_model; }

    void setText(const QString& sql);
    [[nodiscard]] QString text() const;
    [[nodiscard]] int cursorPosition() const;
    void setCursorPosition(int position);

    /// Restores the splitter proportions saved in the workspace.
    [[nodiscard]] QByteArray splitterState() const;
    void restoreSplitterState(const QByteArray& state);

    void applyTheme();
    [[nodiscard]] ResultGrid* resultGrid() const noexcept { return m_grid; }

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
    void run();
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

    void showResultMenu(const QPoint& position);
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
};

} // namespace bazashi::ui
