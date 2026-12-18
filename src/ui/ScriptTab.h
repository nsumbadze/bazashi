// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QWidget>

#include <functional>
#include <memory>
#include <optional>

#include "core/LockWait.h"
#include "core/sql/ScriptCheck.h"
#include "db/api/ConnectionConfig.h"
#include "db/api/ScriptRun.h"

class QLabel;
class QListView;
class QPlainTextEdit;
class QPoint;
class QProgressBar;
class QPushButton;
class QTabWidget;
class QTimer;
class QToolButton;

namespace bazashi::app {
class BlockerProbe;
class Connection;
class ScriptRun;
} // namespace bazashi::app

namespace bazashi::ui {

class ResultGrid;
class ResultTableModel;
class ScriptLogModel;
class ScriptNoticeModel;

/// One SQL file, checked and run against one connection.
///
/// The file is checked as soon as the tab opens. Nothing is sent until the
/// user picks "Run as check" (the default, always rolled back) or "Commit",
/// which on a production connection asks once, with what the file contains.
/// See docs/02-interaction-model.md, "Running a SQL file".
class ScriptTab : public QWidget {
    Q_OBJECT

public:
    /// Finds the password for a new session of a connection; the window
    /// supplies ConnectionManager::withPassword.
    using PasswordRequest = std::function<void(
        const db::ConnectionConfig&, QObject* context, std::function<void(const QString&)>)>;

    ScriptTab(app::Connection* connection,
              QString path,
              PasswordRequest passwords,
              QWidget* parent = nullptr);
    ~ScriptTab() override;

    ScriptTab(const ScriptTab&) = delete;
    ScriptTab& operator=(const ScriptTab&) = delete;

    [[nodiscard]] app::Connection* connection() const noexcept { return m_connection; }
    [[nodiscard]] const QString& path() const noexcept { return m_path; }
    /// Connecting or running: closing the tab now rolls the run back.
    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] const ScriptLogModel& log() const noexcept { return *m_log; }
    [[nodiscard]] const ScriptNoticeModel& notices() const noexcept { return *m_notices; }

    /// What "Save log" writes: the file, the connection, the outcome, the
    /// collapsed log and the failing statement.
    [[nodiscard]] QString logText() const;
    /// Writes logText() through QSaveFile, owner-only, before a byte is
    /// written: a log quotes the statement that failed, values and all.
    [[nodiscard]] bool saveLogTo(const QString& path, QString* error = nullptr) const;

    /// A SELECT result the panel is holding, with what an export needs to say
    /// about it. The model belongs to the panel and lives until the next run
    /// starts or a newer result pushes it out.
    struct KeptResult {
        ResultTableModel* model = nullptr;
        /// The file line the statement starts on.
        qint64 line = 0;
        /// The statement's position in the file, counted from 1.
        qint64 ordinal = 0;
        /// The run kept only the first rows of it.
        bool truncated = false;
    };
    /// The result whose grid is in front, if any.
    [[nodiscard]] std::optional<KeptResult> currentResult() const;
    /// Every result the panel holds, oldest first: the newest
    /// db::ScriptRunRequest::keptResults of the last run.
    [[nodiscard]] QList<KeptResult> results() const;
    [[nodiscard]] qsizetype resultCount() const noexcept { return m_held.size(); }
    /// Results the last run finished but the panel does not hold, because
    /// only the newest are kept. Counted by the run, not inferred.
    [[nodiscard]] qint64 resultsNotKept() const noexcept {
        return m_resultsFinished - m_held.size();
    }

    void applyTheme();

    /// No statement answered for this long, with some in flight, and the
    /// panel asks the server why.
    static constexpr qint64 kStallMs = 1000;

    /// For tests: the window's production confirmation is replaced, so a test
    /// can answer it without a modal dialog.
    void setConfirmation(std::function<bool(const QString& text)> confirm) {
        m_confirm = std::move(confirm);
    }

public slots:
    void recheck();
    void runAsCheck();
    void commit();
    void cancel();
    void saveLog();

    /// What the run reports. Connected to app::ScriptRun; public so that the
    /// panel can be shown a run without a server behind it.
    void onProgress(const db::ScriptProgress& progress);
    void onFinished(const db::ScriptSummary& summary);
    /// What the server says the run's backend is waiting on. Shown only while
    /// the run is still stalled; an answer that arrives after it moved on is
    /// dropped.
    void onBlockers(int backendPid, const QList<bazashi::core::LockBlocker>& blockers);

signals:
    void runningChanged(bool running);
    /// A result arrived or went, or another one came to the front.
    void resultsChanged();
    /// "Export result…" from a result grid's menu, or the Export button by
    /// the result tabs. The window owns the command, as for
    /// QueryTab::exportRequested().
    void exportRequested();
    /// "Export all results…" from a result grid's menu, or its button.
    void exportAllRequested();

private:
    void start(db::ScriptMode mode);
    void onCheckProgress(qint64 bytesRead, qint64 totalBytes);
    void onChecked(const core::sql::ScriptCheck& check);
    void addResult(const db::ScriptResult& result);
    void clearResults();
    void showResultMenu(ResultGrid& grid, const QPoint& position);
    /// Enables the export buttons when their commands would be.
    void updateExportButtons();
    void showFailure(const db::ScriptSummary& summary);
    void setStatus(const QString& text);
    void updateButtons();
    [[nodiscard]] bool isProduction() const;
    [[nodiscard]] QString productionConfirmationText() const;
    [[nodiscard]] static QString outcomeText(const db::ScriptSummary& summary);
    void updateNoticeTitle();
    void checkForStall();
    [[nodiscard]] bool isStalled() const;

    app::Connection* m_connection;
    QString m_path;
    PasswordRequest m_passwords;
    std::function<bool(const QString&)> m_confirm;
    std::unique_ptr<app::ScriptRun> m_run;

    bool m_checking = false;
    bool m_checkPassed = false;
    bool m_running = false;
    core::sql::ScriptCheck m_check;
    db::ScriptMode m_mode = db::ScriptMode::DryRun;
    QDateTime m_startedAt;
    std::optional<db::ScriptSummary> m_summary;

    QLabel* m_file = nullptr;
    QLabel* m_status = nullptr;
    QProgressBar* m_progress = nullptr;
    QPushButton* m_recheck = nullptr;
    QPushButton* m_runCheck = nullptr;
    QPushButton* m_commit = nullptr;
    QPushButton* m_cancel = nullptr;
    QPushButton* m_save = nullptr;
    ScriptLogModel* m_log = nullptr;
    QListView* m_logView = nullptr;
    ScriptNoticeModel* m_notices = nullptr;
    QLabel* m_noticeTitle = nullptr;
    QListView* m_noticeView = nullptr;
    QLabel* m_waiting = nullptr;
    QTimer* m_stallTimer = nullptr;
    app::BlockerProbe* m_probe = nullptr;
    QElapsedTimer m_doneChangedAt;
    qint64 m_lastDone = -1;
    qint64 m_lastSent = 0;
    int m_backendPid = 0;
    QLabel* m_failure = nullptr;
    QPlainTextEdit* m_statement = nullptr;
    QTabWidget* m_results = nullptr;
    QToolButton* m_exportResult = nullptr;
    QToolButton* m_exportAll = nullptr;
    /// What each result tab holds, in tab order.
    struct HeldResult {
        ResultGrid* grid = nullptr;
        KeptResult facts;
    };
    QList<HeldResult> m_held;
    /// Every SELECT the last run finished, kept or not.
    qint64 m_resultsFinished = 0;
};

} // namespace bazashi::ui
