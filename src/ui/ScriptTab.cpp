// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ScriptTab.h"

#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListView>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <chrono>

#include "app/BlockerProbe.h"
#include "app/Connection.h"
#include "app/ScriptRun.h"
#include "core/sql/Classifier.h"
#include "core/sql/ResultTitle.h"
#include "ui/PlainText.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/ScriptLogModel.h"
#include "ui/ScriptNoticeModel.h"

namespace bazashi::ui {

namespace {

/// "120k", the way the progress line reads: the exact number changes too
/// fast to be read, and the brief's "sent 120k · done 118k" is the shape.
QString compact(qint64 value) {
    const QLocale locale;
    if (value < 10'000) {
        return locale.toString(value);
    }
    if (value < 1'000'000) {
        return QStringLiteral("%1k").arg(locale.toString(value / 1000));
    }
    return QStringLiteral("%1M").arg(
        locale.toString(static_cast<double>(value) / 1'000'000.0, 'f', 1));
}

QString duration(std::chrono::microseconds elapsed) {
    const QLocale locale;
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    if (milliseconds.count() < 1000) {
        return QCoreApplication::translate("bazashi::ui::ScriptTab", "%1 ms")
            .arg(locale.toString(static_cast<qint64>(milliseconds.count())));
    }
    return QCoreApplication::translate("bazashi::ui::ScriptTab", "%1 s")
        .arg(locale.toString(static_cast<double>(milliseconds.count()) / 1000.0, 'f', 1));
}

/// The kinds a production confirmation lists, in the order worth reading:
/// what destroys first.
struct KindName {
    core::sql::StatementKind kind;
    const char* name;
};
constexpr KindName kKindNames[] = {
    {.kind = core::sql::StatementKind::Destructive,
     .name = QT_TRANSLATE_NOOP("bazashi::ui::ScriptTab", "drop or truncate")},
    {.kind = core::sql::StatementKind::Unknown,
     .name = QT_TRANSLATE_NOOP("bazashi::ui::ScriptTab", "not recognised")},
    {.kind = core::sql::StatementKind::Permission,
     .name = QT_TRANSLATE_NOOP("bazashi::ui::ScriptTab", "permission")},
    {.kind = core::sql::StatementKind::Structure,
     .name = QT_TRANSLATE_NOOP("bazashi::ui::ScriptTab", "structure")},
    {.kind = core::sql::StatementKind::Write,
     .name = QT_TRANSLATE_NOOP("bazashi::ui::ScriptTab", "write")},
    {.kind = core::sql::StatementKind::Utility,
     .name = QT_TRANSLATE_NOOP("bazashi::ui::ScriptTab", "utility")},
    {.kind = core::sql::StatementKind::Session,
     .name = QT_TRANSLATE_NOOP("bazashi::ui::ScriptTab", "session")},
    {.kind = core::sql::StatementKind::Read,
     .name = QT_TRANSLATE_NOOP("bazashi::ui::ScriptTab", "read")},
};

} // namespace

ScriptTab::ScriptTab(app::Connection* connection,
                     QString path,
                     PasswordRequest passwords,
                     QWidget* parent)
    : QWidget(parent),
      m_connection(connection),
      m_path(std::move(path)),
      m_passwords(std::move(passwords)) {
    m_confirm = [this](const QString& text) {
        return QMessageBox::question(this,
                                     tr("Commit to production?"),
                                     text,
                                     QMessageBox::Yes | QMessageBox::No,
                                     QMessageBox::No) == QMessageBox::Yes;
    };

    m_file = new QLabel(QFileInfo(m_path).fileName(), this);
    makePlain(m_file);
    m_file->setToolTip(escapeForTooltip(m_path));
    m_file->setObjectName(QStringLiteral("scriptFile"));
    m_status = new QLabel(this);
    makePlain(m_status);
    m_status->setObjectName(QStringLiteral("scriptStatus"));
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // A run that stops moving is usually waiting on somebody else's lock, and
    // "sent 120k · done 118k" standing still says nothing about whose.
    m_waiting = new QLabel(this);
    makePlain(m_waiting);
    m_waiting->setWordWrap(true);
    m_waiting->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_waiting->setContentsMargins(12, 0, 12, 4);
    m_waiting->setObjectName(QStringLiteral("scriptWaiting"));
    m_waiting->hide();
    m_stallTimer = new QTimer(this);
    m_stallTimer->setInterval(500);
    connect(m_stallTimer, &QTimer::timeout, this, &ScriptTab::checkForStall);
    if (m_connection != nullptr) {
        m_probe = new app::BlockerProbe(m_connection, this);
        connect(m_probe, &app::BlockerProbe::blockersFound, this, &ScriptTab::onBlockers);
    }

    m_progress = new QProgressBar(this);
    m_progress->setTextVisible(false);
    m_progress->setMaximumHeight(4);

    m_recheck = new QPushButton(tr("Check again"), this);
    m_runCheck = new QPushButton(tr("Run as check"), this);
    m_runCheck->setToolTip(tr("Runs every statement, then rolls back. Nothing is saved."));
    m_runCheck->setProperty("primary", true);
    m_commit = new QPushButton(tr("Commit"), this);
    m_cancel = new QPushButton(tr("Cancel"), this);
    m_save = new QPushButton(tr("Save log…"), this);
    m_recheck->setObjectName(QStringLiteral("scriptRecheck"));
    m_runCheck->setObjectName(QStringLiteral("scriptRunCheck"));
    m_commit->setObjectName(QStringLiteral("scriptCommit"));
    m_cancel->setObjectName(QStringLiteral("scriptCancel"));
    m_save->setObjectName(QStringLiteral("scriptSave"));
    for (QPushButton* button : {m_recheck, m_commit, m_cancel, m_save}) {
        button->setAutoDefault(false);
    }

    auto* top = new QHBoxLayout;
    top->setContentsMargins(12, 8, 12, 4);
    top->addWidget(m_file);
    top->addSpacing(12);
    top->addWidget(m_status, 1);
    top->addWidget(m_recheck);
    top->addWidget(m_save);
    top->addWidget(m_cancel);
    top->addWidget(m_commit);
    top->addWidget(m_runCheck);

    m_log = new ScriptLogModel(this);
    m_logView = new QListView(this);
    m_logView->setModel(m_log);
    m_logView->setUniformItemSizes(true);
    m_logView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_logView->setObjectName(QStringLiteral("scriptLog"));

    // Hidden until the server says something: most runs have no notices, and
    // an empty box would be a question with no answer.
    m_notices = new ScriptNoticeModel(this);
    m_noticeTitle = new QLabel(this);
    makePlain(m_noticeTitle);
    m_noticeTitle->setContentsMargins(12, 6, 12, 2);
    m_noticeTitle->setObjectName(QStringLiteral("scriptNoticesTitle"));
    m_noticeTitle->hide();
    m_noticeView = new QListView(this);
    m_noticeView->setModel(m_notices);
    m_noticeView->setUniformItemSizes(true);
    m_noticeView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_noticeView->setObjectName(QStringLiteral("scriptNotices"));
    m_noticeView->hide();

    m_failure = new QLabel(this);
    makePlain(m_failure);
    m_failure->setWordWrap(true);
    m_failure->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_failure->setObjectName(QStringLiteral("scriptFailure"));
    m_failure->hide();
    m_statement = new QPlainTextEdit(this);
    m_statement->setReadOnly(true);
    m_statement->setObjectName(QStringLiteral("scriptStatement"));
    m_statement->hide();

    auto* logSide = new QWidget(this);
    auto* logLayout = new QVBoxLayout(logSide);
    logLayout->setContentsMargins(0, 0, 0, 0);
    logLayout->setSpacing(0);
    logLayout->addWidget(m_logView, 3);
    logLayout->addWidget(m_noticeTitle);
    logLayout->addWidget(m_noticeView, 1);
    logLayout->addWidget(m_failure);
    logLayout->addWidget(m_statement, 1);

    m_results = new QTabWidget(this);
    m_results->setDocumentMode(true);
    m_results->hide();
    connect(m_results, &QTabWidget::currentChanged, this, [this](int) { emit resultsChanged(); });

    // Export, beside the result tabs it writes, for anyone who would not think
    // to right-click a grid. In the tab bar's corner rather than a row of its
    // own, and only there while there are results, as the tabs are. The tab
    // asks; the window owns the commands.
    auto* exportBar = new QWidget(m_results);
    auto* exportLayout = new QHBoxLayout(exportBar);
    exportLayout->setContentsMargins(0, 0, 8, 0);
    exportLayout->setSpacing(4);
    m_exportResult = new QToolButton(exportBar);
    m_exportResult->setObjectName(QStringLiteral("resultExport"));
    m_exportResult->setText(tr("Export\u2026"));
    m_exportResult->setAutoRaise(true);
    m_exportResult->setToolTip(tr("Export the result in front (Ctrl+Shift+E)"));
    connect(m_exportResult, &QToolButton::clicked, this, [this] { emit exportRequested(); });
    m_exportAll = new QToolButton(exportBar);
    m_exportAll->setObjectName(QStringLiteral("resultExportAll"));
    m_exportAll->setText(tr("Export all\u2026"));
    m_exportAll->setAutoRaise(true);
    m_exportAll->setToolTip(tr("Export every result this run kept (Ctrl+Alt+E)"));
    connect(m_exportAll, &QToolButton::clicked, this, [this] { emit exportAllRequested(); });
    exportLayout->addWidget(m_exportResult);
    exportLayout->addWidget(m_exportAll);
    m_results->setCornerWidget(exportBar, Qt::TopRightCorner);
    connect(this, &ScriptTab::resultsChanged, this, &ScriptTab::updateExportButtons);
    updateExportButtons();

    auto* splitter = new QSplitter(Qt::Vertical, this);
    splitter->addWidget(logSide);
    splitter->addWidget(m_results);
    splitter->setChildrenCollapsible(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(top);
    layout->addWidget(m_waiting);
    layout->addWidget(m_progress);
    layout->addWidget(splitter, 1);

    connect(m_recheck, &QPushButton::clicked, this, &ScriptTab::recheck);
    connect(m_runCheck, &QPushButton::clicked, this, &ScriptTab::runAsCheck);
    connect(m_commit, &QPushButton::clicked, this, &ScriptTab::commit);
    connect(m_cancel, &QPushButton::clicked, this, &ScriptTab::cancel);
    connect(m_save, &QPushButton::clicked, this, &ScriptTab::saveLog);

    db::ConnectionConfig target =
        m_connection != nullptr ? m_connection->config() : db::ConnectionConfig();
    m_run = std::make_unique<app::ScriptRun>(m_path, std::move(target));
    connect(m_run.get(), &app::ScriptRun::checkProgress, this, &ScriptTab::onCheckProgress);
    connect(m_run.get(), &app::ScriptRun::checked, this, &ScriptTab::onChecked);
    connect(
        m_run.get(), &app::ScriptRun::started, this, [this] { setStatus(tr("sent 0 · done 0")); });
    connect(m_run.get(), &app::ScriptRun::progress, this, &ScriptTab::onProgress);
    connect(m_run.get(), &app::ScriptRun::finished, this, &ScriptTab::onFinished);

    recheck();
}

// Out of line: app::ScriptRun is incomplete in the header. Destroying it rolls
// back a run still in flight, by closing its session.
ScriptTab::~ScriptTab() {
    // The result tabs go after the members do, and a tab widget losing its
    // pages may say its current one changed. Nobody should hear about it from
    // a panel that is already half gone.
    m_results->disconnect(this);
}

bool ScriptTab::isRunning() const noexcept {
    return m_running;
}

QString ScriptTab::statusText() const {
    return m_status->text();
}

bool ScriptTab::isProduction() const {
    return m_connection != nullptr &&
           m_connection->config().environment == db::Environment::Production;
}

void ScriptTab::recheck() {
    if (m_running || m_checking) {
        return;
    }
    m_checking = true;
    m_checkPassed = false;
    m_summary.reset();
    m_progress->setRange(0, 0);
    m_progress->show();
    setStatus(tr("Checking…"));
    updateButtons();
    // Kinds are counted every time: a check is a fraction of a second even for
    // a large file, and the production confirmation needs them.
    m_run->check(true);
}

void ScriptTab::onCheckProgress(qint64 bytesRead, qint64 totalBytes) {
    if (totalBytes <= 0) {
        return;
    }
    // The bar works in thousandths: a file over 2 GiB does not fit an int.
    m_progress->setRange(0, 1000);
    m_progress->setValue(static_cast<int>(bytesRead * 1000 / totalBytes));
    setStatus(
        tr("Checking… %1 of %2")
            .arg(QLocale().formattedDataSize(bytesRead), QLocale().formattedDataSize(totalBytes)));
}

void ScriptTab::onChecked(const core::sql::ScriptCheck& check) {
    m_checking = false;
    m_check = check;
    m_checkPassed = check.ok();
    m_progress->hide();
    if (check.cancelled) {
        setStatus(tr("Check stopped."));
    } else if (!check.readError.isEmpty()) {
        setStatus(tr("The file could not be read: %1").arg(check.readError));
    } else if (check.refusal) {
        setStatus(core::sql::refusalError(*check.refusal).message());
    } else {
        const QString statements =
            check.statements == 1 ? tr("1 statement")
                                  : tr("%1 statements").arg(QLocale().toString(check.statements));
        setStatus(tr("%1 · %2 · checked, ready to run")
                      .arg(statements, QLocale().formattedDataSize(check.bytes)));
    }
    updateButtons();
}

void ScriptTab::runAsCheck() {
    start(db::ScriptMode::DryRun);
}

void ScriptTab::commit() {
    if (isProduction() && !m_confirm(productionConfirmationText())) {
        return;
    }
    start(db::ScriptMode::Commit);
}

QString ScriptTab::productionConfirmationText() const {
    const QLocale locale;
    QStringList parts;
    for (const KindName& entry : kKindNames) {
        const qint64 count = m_check.count(entry.kind);
        if (count > 0) {
            parts << QStringLiteral("%1 %2").arg(
                locale.toString(count),
                QCoreApplication::translate("bazashi::ui::ScriptTab", entry.name));
        }
    }
    QString text = tr("%1 commits to %2 on %3, a production connection.")
                       .arg(QFileInfo(m_path).fileName(),
                            m_connection->config().database,
                            m_connection->config().displayTarget());
    text += QStringLiteral("\n\n") + tr("Statements: %1.").arg(parts.join(QStringLiteral(", ")));
    if (m_check.unqualifiedWrites > 0) {
        text += QStringLiteral("\n") + tr("%1 UPDATE or DELETE without a WHERE clause.")
                                           .arg(locale.toString(m_check.unqualifiedWrites));
    }
    text += QStringLiteral("\n\n") +
            tr("It runs as one transaction and commits only if every statement succeeds.");
    return text;
}

void ScriptTab::start(db::ScriptMode mode) {
    if (m_running || m_checking || !m_checkPassed || m_connection == nullptr) {
        return;
    }
    if (mode == db::ScriptMode::Commit && m_connection->config().readOnly) {
        return;
    }
    const std::optional<db::ConnectionConfig> target = m_connection->sessionTarget();
    if (!target) {
        setStatus(tr("Open the connection first: the run connects the same way."));
        return;
    }

    m_mode = mode;
    m_running = true;
    m_summary.reset();
    m_startedAt = QDateTime::currentDateTime();
    m_log->clear();
    m_notices->clear();
    m_waiting->hide();
    m_lastDone = -1;
    m_lastSent = 0;
    m_backendPid = 0;
    m_doneChangedAt.invalidate();
    m_stallTimer->start();
    m_noticeTitle->hide();
    m_noticeView->hide();
    m_failure->hide();
    m_statement->hide();
    m_statement->clear();
    clearResults();
    m_progress->setRange(0, 0);
    m_progress->show();
    setStatus(tr("Connecting…"));
    updateButtons();
    emit runningChanged(true);

    m_run->setTarget(*target);
    m_passwords(m_connection->config(), this, [this, mode](const QString& password) {
        if (m_running && !m_summary) {
            m_run->start(mode, password);
        }
    });
}

void ScriptTab::cancel() {
    if (m_checking) {
        m_run->cancel();
        return;
    }
    if (m_running) {
        setStatus(tr("Cancelling…"));
        m_run->cancel();
    }
}

void ScriptTab::onProgress(const db::ScriptProgress& progress) {
    if (m_check.statements > 0) {
        m_progress->setRange(0, 1000);
        m_progress->setValue(static_cast<int>(qMin<qint64>(progress.done, m_check.statements) *
                                              1000 / m_check.statements));
    }
    setStatus(tr("sent %1 · done %2").arg(compact(progress.sent), compact(progress.done)));
    if (progress.backendPid > 0) {
        m_backendPid = progress.backendPid;
    }
    m_lastSent = progress.sent;
    if (progress.done != m_lastDone || !m_doneChangedAt.isValid()) {
        m_lastDone = progress.done;
        m_doneChangedAt.start();
        m_waiting->hide();
    }
    m_log->merge(progress.log);
    if (!progress.notices.isEmpty()) {
        m_notices->merge(progress.notices);
        updateNoticeTitle();
        m_noticeTitle->show();
        m_noticeView->show();
    }
    m_resultsFinished +=
        static_cast<qint64>(progress.results.size()) + qMax<qint64>(0, progress.resultsNotKept);
    for (const db::ScriptResult& result : progress.results) {
        addResult(result);
    }
    // Follow the end of the log unless the user has scrolled up to read.
    const QAbstractItemView* view = m_logView;
    if (view->verticalScrollBar()->value() >= view->verticalScrollBar()->maximum() - 1) {
        m_logView->scrollToBottom();
    }
}

void ScriptTab::clearResults() {
    m_held.clear();
    m_resultsFinished = 0;
    while (m_results->count() > 0) {
        QWidget* page = m_results->widget(0);
        m_results->removeTab(0);
        delete page;
    }
    m_results->hide();
    emit resultsChanged();
}

void ScriptTab::addResult(const db::ScriptResult& result) {
    auto* grid = new ResultGrid(m_results);
    auto* model = new ResultTableModel(grid);
    grid->setModel(model);
    grid->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(grid, &QWidget::customContextMenuRequested, this, [this, grid](const QPoint& position) {
        showResultMenu(*grid, position);
    });
    model->beginResult(result.columns);
    for (const db::ResultChunkPtr& chunk : result.chunks) {
        model->appendChunk(chunk);
    }
    db::CommandSummary summary;
    summary.rowsDelivered = result.rowsKept;
    summary.producedRows = true;
    model->endResult(summary);

    m_held.append(HeldResult{.grid = grid,
                             .facts = KeptResult{.model = model,
                                                 .line = result.line,
                                                 .ordinal = result.ordinal,
                                                 .truncated = result.truncated}});
    // Named for what it reads, like a console's results, and numbered by its
    // statement in the file. A result from before the run kept its statement
    // has only its line to go by.
    const QString statement = QString::fromUtf8(result.statementHead).trimmed();
    const QString label = statement.isEmpty()
                              ? tr("Line %1").arg(QLocale().toString(result.line))
                              : tr("%1 \u00b7 %2")
                                    .arg(QLocale().toString(result.ordinal),
                                         escapeMnemonic(core::sql::resultTitle(statement)));
    const int index = m_results->addTab(grid, label);
    QString tip = tr("Line %1, statement %2")
                      .arg(QLocale().toString(result.line), QLocale().toString(result.ordinal));
    if (result.truncated) {
        tip +=
            QLatin1Char('\n') + tr("Only the first %1 rows are kept.")
                                    .arg(QLocale().toString(static_cast<qint64>(result.rowsKept)));
    }
    if (!statement.isEmpty()) {
        tip += QLatin1Char('\n') + statement;
        if (result.statementCut) {
            tip += QChar(0x2026);
        }
    }
    // The file's own SQL, but a tooltip is rich text all the same.
    m_results->setTabToolTip(index, escapeForTooltip(tip));
    // The run keeps only the newest results; so does the panel.
    while (m_results->count() > db::ScriptRunRequest().keptResults) {
        QWidget* oldest = m_results->widget(0);
        m_held.removeFirst();
        m_results->removeTab(0);
        delete oldest;
    }
    m_results->show();
    emit resultsChanged();
}

std::optional<ScriptTab::KeptResult> ScriptTab::currentResult() const {
    QWidget* front = m_results->currentWidget();
    for (const HeldResult& held : m_held) {
        if (held.grid == front) {
            return held.facts;
        }
    }
    return std::nullopt;
}

QList<ScriptTab::KeptResult> ScriptTab::results() const {
    QList<KeptResult> kept;
    kept.reserve(m_held.size());
    for (const HeldResult& held : m_held) {
        kept.append(held.facts);
    }
    return kept;
}

void ScriptTab::updateExportButtons() {
    // The commands' own conditions, so a button and its shortcut never
    // disagree: columns for the one in front, any result at all for every one.
    const std::optional<KeptResult> front = currentResult();
    m_exportResult->setEnabled(front.has_value() && front->model->columnCount() > 0);
    m_exportAll->setEnabled(!m_held.isEmpty());
}

void ScriptTab::showResultMenu(ResultGrid& grid, const QPoint& position) {
    // The grid clicked is the one in front: the others are hidden tabs, and
    // the export commands read the one in front.
    QMenu menu(this);
    QAction* exportResult = menu.addAction(tr("Export result\u2026"));
    exportResult->setEnabled(grid.model() != nullptr && grid.model()->columnCount() > 0);
    connect(exportResult, &QAction::triggered, this, [this] { emit exportRequested(); });
    QAction* exportAll = menu.addAction(tr("Export all results\u2026"));
    connect(exportAll, &QAction::triggered, this, [this] { emit exportAllRequested(); });
    menu.exec(grid.viewport()->mapToGlobal(position));
}

QString ScriptTab::outcomeText(const db::ScriptSummary& summary) {
    switch (summary.outcome) {
    case db::ScriptOutcome::Checked:
        return tr("Checked, nothing saved");
    case db::ScriptOutcome::Committed:
        return tr("Committed");
    case db::ScriptOutcome::Failed:
        return tr("Failed, nothing saved");
    case db::ScriptOutcome::Cancelled:
        return tr("Cancelled, nothing saved");
    case db::ScriptOutcome::CommitUnknown:
        return tr("Unknown: the connection was lost after COMMIT was sent. Check the server.");
    case db::ScriptOutcome::TransactionEnded:
        return tr("Ended partway: the transaction ended inside the file, and later "
                  "statements may be saved");
    case db::ScriptOutcome::NotRun:
        return tr("Not run");
    }
    return {};
}

void ScriptTab::onFinished(const db::ScriptSummary& summary) {
    m_summary = summary;
    m_running = false;
    m_stallTimer->stop();
    m_waiting->hide();
    m_progress->hide();

    QString text = QStringLiteral("%1 · %2 · %3")
                       .arg(outcomeText(summary),
                            tr("%1 statements").arg(QLocale().toString(summary.done)),
                            duration(summary.elapsed));
    // Warnings go in the line everyone reads: a check that passed with
    // warnings is not the same news as one that passed clean.
    const qint64 warnings = m_notices->notices().warnings();
    if (warnings > 0) {
        text +=
            QStringLiteral(" · ") +
            (warnings == 1 ? tr("1 warning") : tr("%1 warnings").arg(QLocale().toString(warnings)));
    }
    if (summary.outcome == db::ScriptOutcome::NotRun) {
        text = QStringLiteral("%1 · %2").arg(outcomeText(summary), summary.error.message());
    }
    setStatus(text);
    showFailure(summary);
    updateButtons();
    emit runningChanged(false);
}

void ScriptTab::showFailure(const db::ScriptSummary& summary) {
    const bool failed = summary.outcome == db::ScriptOutcome::Failed ||
                        summary.outcome == db::ScriptOutcome::CommitUnknown ||
                        summary.outcome == db::ScriptOutcome::TransactionEnded;
    if (!failed || !summary.error.isError()) {
        return;
    }
    const db::ScriptFailure* failure = summary.failure ? &*summary.failure : nullptr;
    QStringList lines;
    if (failure != nullptr) {
        lines << tr("Line %1, statement %2")
                     .arg(QLocale().toString(failure->line), QLocale().toString(failure->ordinal));
    }
    lines << summary.error.toDisplayString();
    if (!summary.error.detail().isEmpty()) {
        lines << summary.error.detail();
    }
    if (!summary.error.hint().isEmpty()) {
        lines << summary.error.hint();
    }
    m_failure->setText(lines.join(QLatin1Char('\n')));
    m_failure->show();
    if (failure != nullptr && !failure->statement.isEmpty()) {
        m_statement->setPlainText(QString::fromUtf8(failure->statement));
        m_statement->show();
    }
}

bool ScriptTab::isStalled() const {
    return !m_summary && m_backendPid > 0 && m_lastSent > m_lastDone && m_doneChangedAt.isValid() &&
           m_doneChangedAt.elapsed() >= kStallMs;
}

void ScriptTab::checkForStall() {
    // Asked again on every tick while stalled, so "idle in transaction for
    // 3 min" keeps counting and a second blocker in the queue appears once
    // the first lets go. The probe ignores a question while one is out.
    if (m_running && m_probe != nullptr && isStalled()) {
        (void)m_probe->probe(m_backendPid);
    }
}

void ScriptTab::onBlockers(int backendPid, const QList<core::LockBlocker>& blockers) {
    if (backendPid != m_backendPid || !isStalled()) {
        return;
    }
    const QString text = core::describeBlockers(blockers);
    if (text.isEmpty()) {
        // Nothing holds it: the statement is just slow.
        m_waiting->hide();
        return;
    }
    m_waiting->setText(text);
    m_waiting->show();
}

void ScriptTab::updateNoticeTitle() {
    const core::ScriptNotices& notices = m_notices->notices();
    const QLocale locale;
    QString text = notices.total() == 1
                       ? tr("Notices · 1 message")
                       : tr("Notices · %1 messages").arg(locale.toString(notices.total()));
    if (notices.warnings() > 0) {
        text +=
            QStringLiteral(" · ") +
            (notices.warnings() == 1 ? tr("1 warning")
                                     : tr("%1 warnings").arg(locale.toString(notices.warnings())));
    }
    if (notices.dropped() > 0) {
        text += QStringLiteral(" · ") +
                tr("%1 not shown: only the first %2 different messages "
                   "are kept")
                    .arg(locale.toString(notices.dropped()),
                         locale.toString(static_cast<qint64>(core::ScriptNotices::kMaxDistinct)));
    }
    m_noticeTitle->setText(text);
}

void ScriptTab::setStatus(const QString& text) {
    m_status->setText(text);
}

void ScriptTab::updateButtons() {
    const bool readOnly = m_connection != nullptr && m_connection->config().readOnly;
    const bool idle = !m_running && !m_checking;
    m_recheck->setEnabled(idle);
    m_runCheck->setEnabled(idle && m_checkPassed && m_connection != nullptr);
    m_commit->setEnabled(idle && m_checkPassed && m_connection != nullptr && !readOnly);
    m_commit->setToolTip(readOnly ? tr("This connection is read-only: a file can only be "
                                       "checked.")
                                  : tr("Runs every statement and commits if all of them "
                                       "succeed."));
    m_cancel->setEnabled(m_running || m_checking);
    m_save->setEnabled(idle && m_summary.has_value());
}

QString ScriptTab::logText() const {
    const QLocale locale;
    QStringList lines;
    lines << tr("File: %1").arg(m_path);
    if (m_connection != nullptr) {
        lines << tr("Connection: %1 (%2)")
                     .arg(m_connection->config().name, m_connection->config().displayTarget());
    }
    lines << tr("Mode: %1")
                 .arg(m_mode == db::ScriptMode::Commit ? tr("commit") : tr("check, rolled back"));
    lines << tr("Started: %1").arg(m_startedAt.toString(Qt::ISODate));
    if (m_summary) {
        const db::ScriptSummary& summary = *m_summary;
        lines << tr("Outcome: %1").arg(outcomeText(summary));
        lines << tr("Statements: sent %1, done %2")
                     .arg(locale.toString(summary.sent), locale.toString(summary.done));
        lines << tr("Elapsed: %1").arg(duration(summary.elapsed));
        if (summary.error.isError()) {
            lines << tr("Error: %1").arg(summary.error.toDisplayString());
            if (!summary.error.detail().isEmpty()) {
                lines << tr("Detail: %1").arg(summary.error.detail());
            }
            if (!summary.error.hint().isEmpty()) {
                lines << tr("Hint: %1").arg(summary.error.hint());
            }
        }
        if (summary.failure) {
            const db::ScriptFailure& failure = *summary.failure;
            lines << tr("Failed at line %1, statement %2:")
                         .arg(locale.toString(failure.line), locale.toString(failure.ordinal));
            lines << QString::fromUtf8(failure.statement);
        }
    }
    lines << QString() << tr("Log:");
    if (m_log->droppedEntries() > 0) {
        lines << tr("(%1 earlier entries not kept)").arg(locale.toString(m_log->droppedEntries()));
    }
    for (const core::ScriptLogEntry& entry : m_log->entries()) {
        lines << ScriptLogModel::lineFor(entry);
    }
    const core::ScriptNotices& notices = m_notices->notices();
    if (!notices.isEmpty()) {
        lines << QString()
              << tr("Notices: %1, warnings: %2")
                     .arg(locale.toString(notices.total()), locale.toString(notices.warnings()));
        if (notices.dropped() > 0) {
            lines << tr("(%1 not kept: only the first %2 different messages are)")
                         .arg(locale.toString(notices.dropped()),
                              locale.toString(
                                  static_cast<qint64>(core::ScriptNotices::kMaxDistinct)));
        }
        for (const core::ScriptNotice& notice : notices.entries()) {
            lines << core::ScriptNotices::describe(notice, locale);
        }
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

bool ScriptTab::saveLogTo(const QString& path, QString* error) const {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    const auto failWith = [&](const QString& reason) {
        if (error != nullptr) {
            *error = reason;
        }
        file.cancelWriting();
        return false;
    };
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return failWith(file.errorString());
    }
    // Narrowed before the first byte: QSaveFile inherits an existing file's
    // permissions, and a log quotes the statement that failed, values and all.
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        return failWith(file.errorString());
    }
    const QByteArray bytes = logText().toUtf8();
    if (file.write(bytes) != bytes.size()) {
        return failWith(file.errorString());
    }
    if (!file.commit()) {
        if (error != nullptr) {
            *error = file.errorString();
        }
        return false;
    }
    return true;
}

void ScriptTab::saveLog() {
    const QString chosen = QFileDialog::getSaveFileName(
        this, tr("Save run log"), m_path + QStringLiteral(".log"), tr("Logs (*.log *.txt)"));
    if (chosen.isEmpty()) {
        return;
    }
    QString error;
    if (!saveLogTo(chosen, &error)) {
        QMessageBox::warning(this, tr("Save run log"), tr("The log was not saved: %1").arg(error));
    }
}

void ScriptTab::applyTheme() {
    for (int index = 0; index < m_results->count(); ++index) {
        if (auto* grid = qobject_cast<ResultGrid*>(m_results->widget(index))) {
            grid->applyTheme();
        }
    }
}

} // namespace bazashi::ui
