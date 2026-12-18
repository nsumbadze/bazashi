// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/QueryTab.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QStringList>
#include <QTabWidget>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <optional>
#include <utility>

#include "app/Connection.h"
#include "app/SafetyPolicy.h"
#include "core/sql/ExplainPlan.h"
#include "core/sql/Formatter.h"
#include "core/sql/ResultTitle.h"
#include "core/sql/RowWindow.h"
#include "core/sql/Splitter.h"
#include "ui/PlainText.h"
#include "ui/PlanView.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/SqlCompleter.h"
#include "ui/SqlEditor.h"
#include "ui/StatusStrip.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// Why a selection cannot be explained, or nothing when it can: EXPLAIN takes
/// exactly one statement. Run takes several (see runSeveral), EXPLAIN does not.
///
/// The server would refuse several statements in one execution anyway (ADR
/// 0009), but its "cannot insert multiple commands into a prepared statement"
/// names the protocol, not the selection, and does not say what to do.
std::optional<core::Error> severalStatementsToExplain(const QString& text) {
    const auto count = static_cast<int>(core::sql::split(text).size());
    if (count <= 1) {
        return std::nullopt;
    }
    return core::Error(core::ErrorKind::Config,
                       QueryTab::tr("The selection holds %n statements, and EXPLAIN takes one.",
                                    nullptr,
                                    count))
        .withNextAction(QueryTab::tr("Select one, or put the cursor in it."));
}

/// "1 statement after it was not sent." Spelled out rather than `%n`, which
/// without a translation loaded reads "1 statement(s)".
QString notSentText(int notSent) {
    return notSent == 1 ? QueryTab::tr("1 statement after it was not sent.")
                        : QueryTab::tr("%1 statements after it were not sent.")
                              .arg(QLocale().toString(notSent));
}

/// A run refused before anything was sent, as the status strip shows it.
db::CommandSummary refused(core::Error error) {
    db::CommandSummary summary;
    summary.state = db::ResultState::Failed;
    summary.error = std::move(error);
    return summary;
}

} // namespace

QueryTab::QueryTab(app::Connection* connection, QWidget* parent)
    : QWidget(parent),
      m_connection(connection) {
    m_editor = new SqlEditor(this);
    m_grid = new ResultGrid(this);
    m_model = new ResultTableModel(this);
    m_status = new StatusStrip(this);
    m_grid->setModel(m_model);

    // Without this, right-clicking a result does nothing at all -- and export
    // would live only in the palette, which is not where anyone looks for it.
    m_grid->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_grid, &QWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        showResultMenu(m_grid, position);
    });

    // The plan takes the grid's place rather than sitting beside it: they
    // answer the same question about the same statement, and showing both
    // leaves the user reading a stale grid next to a fresh plan.
    m_plan = new PlanView(this);
    m_plan->hide();

    auto* results = new QWidget(this);
    auto* resultsLayout = new QVBoxLayout(results);
    resultsLayout->setContentsMargins(0, 0, 0, 0);
    resultsLayout->setSpacing(0);
    resultsLayout->addWidget(m_grid, 1);
    resultsLayout->addWidget(m_plan, 1);

    // A run of several statements shows its results here, a tab each, in
    // place of the grid. A run of one never shows it: that layout is exactly
    // what it always was.
    m_resultTabs = new QTabWidget(this);
    m_resultTabs->setObjectName(QStringLiteral("resultTabs"));
    m_resultTabs->setDocumentMode(true);
    m_resultTabs->hide();
    resultsLayout->addWidget(m_resultTabs, 1);
    connect(m_resultTabs, &QTabWidget::currentChanged, this, [this](int) { updatePager(); });

    // The browse tab's paging, for a console: which rows are on show, how many
    // to a page, and the next and previous page. The same object names, so
    // the two look alike.
    m_pager = new QWidget(this);
    m_pager->setObjectName(QStringLiteral("browseHeader"));
    auto* pagerLayout = new QHBoxLayout(m_pager);
    pagerLayout->setContentsMargins(10, 4, 8, 4);
    pagerLayout->setSpacing(8);
    m_pageLabel = new QLabel(m_pager);
    makePlain(m_pageLabel);
    m_pageLabel->setObjectName(QStringLiteral("browsePaging"));
    m_pageSizeBox = new QComboBox(m_pager);
    m_pageSizeBox->setObjectName(QStringLiteral("consolePageSize"));
    m_pageSizeBox->setToolTip(tr("Rows per page"));
    for (const qint64 size : {qint64{100}, qint64{500}, qint64{1000}, qint64{5000}}) {
        m_pageSizeBox->addItem(tr("%L1 rows").arg(size), size);
    }
    m_pageSizeBox->addItem(tr("All rows"), qint64{0});
    m_pageSizeBox->setCurrentIndex(m_pageSizeBox->findData(kDefaultPageSize));
    connect(m_pageSizeBox, &QComboBox::currentIndexChanged, this, [this](int) {
        m_pageSize = m_pageSizeBox->currentData().toLongLong();
        // From the same first row, so "1,000 rows" after "500 rows" is more of
        // the same rather than somewhere else.
        if (const Page* page = pageInFront(); page != nullptr && page->paged) {
            showPage(core::sql::RowWindow{.offset = page->window.offset, .limit = m_pageSize});
        }
    });
    m_previousPage = new QToolButton(m_pager);
    m_previousPage->setText(QStringLiteral("‹"));
    m_previousPage->setAutoRaise(true);
    m_previousPage->setToolTip(tr("Previous page"));
    connect(m_previousPage, &QToolButton::clicked, this, [this] {
        if (const Page* page = pageInFront(); page != nullptr && page->window.limit > 0) {
            showPage(core::sql::RowWindow{
                .offset = std::max<qint64>(0, page->window.offset - page->window.limit),
                .limit = page->window.limit});
        }
    });
    m_nextPage = new QToolButton(m_pager);
    m_nextPage->setText(QStringLiteral("›"));
    m_nextPage->setAutoRaise(true);
    m_nextPage->setToolTip(tr("Next page"));
    connect(m_nextPage, &QToolButton::clicked, this, [this] {
        if (const Page* page = pageInFront(); page != nullptr && page->window.limit > 0) {
            showPage(core::sql::RowWindow{.offset = page->window.offset + page->window.limit,
                                          .limit = page->window.limit});
        }
    });
    // Export, over the result it writes, for anyone who would not think to
    // right-click a grid. The tab only asks, as the menu does: the window owns
    // the commands, and the enablement below mirrors theirs.
    m_exportResult = new QToolButton(m_pager);
    m_exportResult->setObjectName(QStringLiteral("resultExport"));
    m_exportResult->setText(tr("Export\u2026"));
    m_exportResult->setAutoRaise(true);
    m_exportResult->setToolTip(tr("Export the result in front (Ctrl+Shift+E)"));
    connect(m_exportResult, &QToolButton::clicked, this, [this] { emit exportRequested(); });
    m_exportAll = new QToolButton(m_pager);
    m_exportAll->setObjectName(QStringLiteral("resultExportAll"));
    m_exportAll->setText(tr("Export all\u2026"));
    m_exportAll->setAutoRaise(true);
    m_exportAll->setToolTip(tr("Export every result of this run (Ctrl+Alt+E)"));
    m_exportAll->hide();
    connect(m_exportAll, &QToolButton::clicked, this, [this] { emit exportAllRequested(); });
    pagerLayout->addStretch(1);
    pagerLayout->addWidget(m_pageLabel);
    pagerLayout->addWidget(m_pageSizeBox);
    pagerLayout->addWidget(m_previousPage);
    pagerLayout->addWidget(m_nextPage);
    pagerLayout->addSpacing(8);
    pagerLayout->addWidget(m_exportResult);
    pagerLayout->addWidget(m_exportAll);
    m_pager->hide();
    resultsLayout->insertWidget(0, m_pager);

    // Shown only for a large file: what is switched off, and the better tool
    // for a file this size.
    m_largeBanner = new QWidget(this);
    m_largeBanner->setObjectName(QStringLiteral("largeFileBanner"));
    auto* bannerLayout = new QHBoxLayout(m_largeBanner);
    bannerLayout->setContentsMargins(12, 6, 12, 6);
    m_largeText = new QLabel(m_largeBanner);
    makePlain(m_largeText);
    m_largeText->setWordWrap(true);
    m_runAsScript = new QPushButton(tr("Run as script\u2026"), m_largeBanner);
    m_runAsScript->setObjectName(QStringLiteral("runAsScript"));
    m_runAsScript->setAutoDefault(false);
    connect(m_runAsScript, &QPushButton::clicked, this, [this] {
        if (!m_filePath.isEmpty() && !isModified()) {
            emit runAsScriptRequested(m_filePath);
        }
    });
    bannerLayout->addWidget(m_largeText, 1);
    bannerLayout->addWidget(m_runAsScript);
    m_largeBanner->hide();

    auto* editorPane = new QWidget(this);
    auto* editorLayout = new QVBoxLayout(editorPane);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(0);
    editorLayout->addWidget(m_largeBanner);
    editorLayout->addWidget(m_editor, 1);

    connect(m_editor->document(), &QTextDocument::modificationChanged, this, [this] {
        updateLargeFileBanner();
        emit fileStateChanged();
    });

    m_splitter = new QSplitter(Qt::Vertical, this);
    m_splitter->addWidget(editorPane);
    m_splitter->addWidget(results);
    m_splitter->setStretchFactor(0, 2);
    m_splitter->setStretchFactor(1, 3);
    m_splitter->setChildrenCollapsible(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_splitter, 1);
    layout->addWidget(m_status);

    connect(m_editor, &SqlEditor::runRequested, this, &QueryTab::run);
    connect(m_editor, &SqlEditor::cancelRequested, this, &QueryTab::cancel);

    connect(m_status, &StatusStrip::errorLocationRequested, this, [this] {
        if (const auto& location = m_lastError.location(); location.has_value()) {
            m_editor->showErrorAt(*location);
            m_editor->setFocus();
        }
    });

    if (m_connection != nullptr) {
        connect(m_connection,
                &app::Connection::executionQueued,
                this,
                [this](quint64 id, int position) {
                    if (id == m_executionId) {
                        m_status->showQueued(position);
                    }
                });
        connect(m_connection, &app::Connection::executionStarted, this, [this](quint64 id) {
            if (id == m_executionId) {
                m_status->showRunning();
            }
        });
        connect(m_connection, &app::Connection::resultStarted, this, &QueryTab::onResultStarted);
        connect(m_connection, &app::Connection::rowsChunk, this, &QueryTab::onRowsChunk);
        connect(m_connection, &app::Connection::resultFinished, this, &QueryTab::onResultFinished);

        // The transaction belongs to the connection, so every tab on it shows
        // the same indicator -- including tabs that did not open it, which are
        // nonetheless inside it.
        connect(m_connection,
                &app::Connection::transactionStateChanged,
                this,
                [this](db::TransactionState state) { m_status->setTransactionState(state); });
        m_status->setTransactionState(m_connection->transactionState());
    }

    applyTheme();
}

void QueryTab::applyTheme() {
    m_editor->applyTheme();
    m_grid->applyTheme();
    for (int index = 0; index < m_resultTabs->count(); ++index) {
        if (auto* grid = qobject_cast<ResultGrid*>(m_resultTabs->widget(index))) {
            grid->applyTheme();
        }
    }
    m_status->applyTheme();
}

ResultTableModel* QueryTab::resultModel() const {
    const int index = m_resultTabs->currentIndex();
    if (!m_resultTabs->isHidden() && index >= 0 && index < m_batchResults.size()) {
        return m_batchResults.at(index).model;
    }
    return m_model;
}

ResultGrid* QueryTab::resultGrid() const {
    if (!m_resultTabs->isHidden()) {
        if (auto* grid = qobject_cast<ResultGrid*>(m_resultTabs->currentWidget())) {
            return grid;
        }
    }
    return m_grid;
}

void QueryTab::setText(const QString& sql) {
    m_editor->setPlainText(sql);
}

QString QueryTab::text() const {
    return m_editor->toPlainText();
}

int QueryTab::cursorPosition() const {
    return m_editor->textCursor().position();
}

void QueryTab::setCursorPosition(int position) {
    QTextCursor cursor = m_editor->textCursor();
    cursor.setPosition(qBound(0, position, m_editor->document()->characterCount() - 1));
    m_editor->setTextCursor(cursor);
}

QByteArray QueryTab::splitterState() const {
    return m_splitter->saveState();
}

void QueryTab::restoreSplitterState(const QByteArray& state) {
    if (!state.isEmpty()) {
        m_splitter->restoreState(state);
    }
}

bool QueryTab::confirmDangerousStatement(const app::SafetyDecision& decision, const QString& sql) {
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(decision.title);
    box.setText(decision.message);

    // The statement itself, verbatim and in the editor's font. A prompt that
    // describes a statement without showing it asks the user to trust our
    // summary of their own SQL.
    QString shown = sql.trimmed();
    constexpr int kMaxShown = 600;
    if (shown.size() > kMaxShown) {
        shown = shown.left(kMaxShown) + QStringLiteral("\n…");
    }
    box.setDetailedText(shown);

    QPushButton* go = box.addButton(decision.confirmLabel, QMessageBox::DestructiveRole);
    box.addButton(tr("Cancel"), QMessageBox::RejectRole);
    // Cancel is the default: the safe answer is the one you get by pressing
    // Return without reading.
    box.setDefaultButton(qobject_cast<QPushButton*>(box.button(QMessageBox::Cancel)));
    box.exec();
    return box.clickedButton() == go;
}

void QueryTab::explain(bool analyze) {
    if (m_connection == nullptr || !m_connection->isOpen() || m_executionId != 0) {
        return;
    }

    const auto span = m_editor->statementToRun();
    if (!span.has_value()) {
        db::CommandSummary summary;
        summary.state = db::ResultState::Failed;
        summary.error =
            core::Error(core::ErrorKind::Config, tr("There is no statement to explain."))
                .withNextAction(tr("Type a statement, or select the text to run."));
        m_status->showResult(summary, 0);
        return;
    }
    if (auto error = severalStatementsToExplain(span->submittedText)) {
        m_status->showResult(refused(std::move(*error)), 0);
        return;
    }

    // ANALYZE runs the statement. On a DELETE that is a DELETE, so it goes
    // through exactly the same confirmation as running it would -- which is
    // what app::SafetyPolicy already decides, given the wrapped text.
    const QString wrapped =
        QStringLiteral("EXPLAIN (FORMAT JSON, VERBOSE false%1)\n%2")
            .arg(analyze ? QStringLiteral(", ANALYZE, BUFFERS") : QString(), span->submittedText);

    const app::SafetyDecision safety =
        app::SafetyPolicy::evaluate(m_connection->config(), wrapped, m_confirmEveryWrite);
    if (safety.requiresConfirmation && !confirmDangerousStatement(safety, wrapped)) {
        return;
    }

    m_editor->clearErrorMarker();
    m_span = *span;
    m_model->clear();
    m_planJson.clear();
    m_explaining = true;
    // The plan is not a result to page through or export.
    updatePager();

    core::QuerySourceSpan sent = m_span;
    sent.submittedText = wrapped;
    m_executionId = m_connection->execute(wrapped, sent);
    m_status->showRunning();
    emit runningChanged(true);
}

void QueryTab::formatStatement() {
    QTextCursor cursor = m_editor->textCursor();

    // The selection when there is one, the statement under the cursor
    // otherwise -- the same rule as Run, so the two never disagree about what
    // "this statement" means.
    if (cursor.hasSelection()) {
        const QString formatted = core::sql::format(
            cursor.selectedText().replace(QChar(QChar::ParagraphSeparator), QLatin1Char('\n')));
        if (!formatted.isEmpty()) {
            cursor.insertText(formatted);
            m_editor->setTextCursor(cursor);
        }
        return;
    }

    const auto span = m_editor->statementToRun();
    if (!span.has_value()) {
        return;
    }
    const QString formatted = core::sql::format(span->submittedText);
    if (formatted.isEmpty() || formatted == span->submittedText) {
        return;
    }

    cursor.setPosition(span->editorOffsetUtf16);
    cursor.setPosition(span->editorOffsetUtf16 + span->editorLengthUtf16, QTextCursor::KeepAnchor);
    cursor.insertText(formatted);
    m_editor->setTextCursor(cursor);
}

bool QueryTab::readyToRun() {
    if (m_connection == nullptr || !m_connection->isOpen()) {
        m_status->showResult(
            refused(core::Error(core::ErrorKind::Connection,
                                tr("This tab is not connected to a database."))
                        .withNextAction(tr("Choose a connection, or create one."))),
            0);
        return false;
    }
    // One in flight per tab. Running again would orphan the first result.
    return !isRunning();
}

void QueryTab::run() {
    if (!readyToRun()) {
        return;
    }
    const auto span = m_editor->statementToRun();
    if (!span.has_value()) {
        m_status->showResult(
            refused(core::Error(core::ErrorKind::Config, tr("There is no statement to run."))
                        .withNextAction(tr("Type a statement, or select the text to run."))),
            0);
        return;
    }
    // Only a selection can hold more than one: without one, the editor picks
    // the statement under the cursor.
    const QList<core::QuerySourceSpan> statements = core::StatementBatch::split(*span);
    if (statements.size() > 1) {
        runSeveral(statements);
        return;
    }
    // The statement without the selection's trailing semicolon and comments,
    // so a LIMIT can follow it. A selection of nothing but comments has no
    // statement, and goes as it always did.
    runOne(statements.isEmpty() ? *span : statements.front());
}

void QueryTab::runAll() {
    if (!readyToRun()) {
        return;
    }
    core::QuerySourceSpan whole;
    whole.submittedText = core::QuerySourceSpan::normalizeNewlines(m_editor->toPlainText());
    whole.editorOffsetUtf16 = 0;
    whole.editorLengthUtf16 = static_cast<int>(whole.submittedText.size());
    whole.editorFirstLineOneBased = 1;
    const QList<core::QuerySourceSpan> statements = core::StatementBatch::split(whole);
    if (statements.isEmpty()) {
        m_status->showResult(
            refused(core::Error(core::ErrorKind::Config, tr("There is no statement to run."))
                        .withNextAction(tr("Type a statement first."))),
            0);
        return;
    }
    if (statements.size() == 1) {
        runOne(statements.front());
        return;
    }
    runSeveral(statements);
}

void QueryTab::runOne(const core::QuerySourceSpan& span) {
    // Asked before anything is sent, and only where a prompt is rare enough to
    // still mean something. See app/SafetyPolicy.
    const app::SafetyDecision safety = app::SafetyPolicy::evaluate(
        m_connection->config(), span.submittedText, m_confirmEveryWrite);
    if (safety.requiresConfirmation && !confirmDangerousStatement(safety, span.submittedText)) {
        return;
    }

    m_editor->clearErrorMarker();
    clearBatchResults();
    m_span = span;
    m_model->clear();
    m_grid->resetFitState();
    m_explaining = false;
    m_plan->hide();
    m_grid->show();

    m_singlePage = firstPage(m_span);
    m_executionId = executePage(m_singlePage);
    m_status->showRunning();
    emit runningChanged(true);
    updatePager();
}

void QueryTab::runSeveral(const QList<core::QuerySourceSpan>& statements) {
    // One question for the whole run, asked before anything is sent: a prompt
    // in the middle would leave the statements before it run and the rest in
    // the air. It lists only the statements that need it, so a run of SELECTs
    // on a development connection asks nothing, exactly as each would alone.
    std::optional<app::SafetyDecision> question;
    QStringList needing;
    for (const core::QuerySourceSpan& statement : statements) {
        const app::SafetyDecision decision = app::SafetyPolicy::evaluate(
            m_connection->config(), statement.submittedText, m_confirmEveryWrite);
        if (decision.requiresConfirmation) {
            if (!question.has_value()) {
                question = decision;
            }
            needing.append(statement.submittedText.trimmed());
        }
    }
    if (question.has_value()) {
        app::SafetyDecision decision = *question;
        decision.message +=
            QStringLiteral("\n\n") +
            tr("%1 of the %2 statements in this run need this; they are shown "
               "below. Nothing is sent unless you go ahead.")
                .arg(QLocale().toString(needing.size()), QLocale().toString(statements.size()));
        if (!confirmDangerousStatement(decision, needing.join(QStringLiteral("\n\n")))) {
            return;
        }
    }

    m_editor->clearErrorMarker();
    clearBatchResults();
    m_explaining = false;
    m_plan->hide();
    m_model->clear();
    m_grid->hide();
    m_resultTabs->show();

    m_batch.emplace(statements);
    emit runningChanged(true);
    updatePager();
    sendNextInBatch();
}

void QueryTab::sendNextInBatch() {
    if (!m_batch.has_value()) {
        return;
    }
    const std::optional<core::QuerySourceSpan> statement = m_batch->current();
    if (!statement.has_value()) {
        return;
    }
    // Each statement is its own execution, exactly as if Run had been pressed
    // on it: one statement per execution (ADR 0009), and every read-only
    // safeguard applies to each.
    m_span = *statement;
    m_batchModel = nullptr;
    m_batchGrid = nullptr;
    m_pendingPage = firstPage(m_span);
    m_executionId = executePage(m_pendingPage);
    m_status->showRunning();
}

QueryTab::Page QueryTab::firstPage(const core::QuerySourceSpan& statement) const {
    Page page;
    page.statement = statement;
    page.window = core::sql::RowWindow{.offset = 0, .limit = m_pageSize};
    page.paged = core::sql::isPageable(statement.submittedText);
    return page;
}

quint64 QueryTab::executePage(const Page& page) {
    if (page.paged) {
        if (const std::optional<QString> sent =
                core::sql::withRowWindow(page.statement.submittedText, page.window)) {
            // Appended, so an error position in the statement still maps to
            // the same character in the editor.
            core::QuerySourceSpan span = page.statement;
            span.submittedText = *sent;
            return m_connection->execute(*sent, span);
        }
    }
    return m_connection->execute(page.statement.submittedText, page.statement);
}

const QueryTab::Page* QueryTab::pageInFront() const {
    if (!m_resultTabs->isHidden()) {
        const int index = m_resultTabs->currentIndex();
        if (index < 0 || index >= m_batchResults.size()) {
            return nullptr;
        }
        return &m_batchResults.at(index).page;
    }
    return &m_singlePage;
}

void QueryTab::showPage(core::sql::RowWindow window) {
    if (isRunning() || m_connection == nullptr || !m_connection->isOpen()) {
        return;
    }
    Page* page = nullptr;
    ResultTableModel* model = nullptr;
    if (!m_resultTabs->isHidden()) {
        const int index = m_resultTabs->currentIndex();
        if (index < 0 || index >= m_batchResults.size()) {
            return;
        }
        page = &m_batchResults[index].page;
        model = m_batchResults.at(index).model;
    } else {
        page = &m_singlePage;
        model = m_model;
    }
    if (!page->paged) {
        return;
    }
    // Another page is the statement run again: pageable statements are reads
    // (core::sql::isPageable), so running one twice changes nothing.
    page->window = window;
    m_reloadModel = model;
    model->clear();
    m_editor->clearErrorMarker();
    m_executionId = executePage(*page);
    m_status->showRunning();
    emit runningChanged(true);
    updatePager();
}

void QueryTab::updatePager() {
    const Page* page = pageInFront();
    const ResultTableModel* model = resultModel();
    const bool loading = m_reloadModel != nullptr;
    const bool paged = page != nullptr && page->paged && (model->columnCount() > 0 || loading);
    updateResultBar(paged);
    if (!paged) {
        return;
    }

    const qint64 offset = page->window.offset;
    const qint64 limit = page->window.limit;
    const auto rows = static_cast<qint64>(model->rowCount());
    // A full page is the only sign there may be more: the server was asked
    // for a page, not for a count.
    const bool full = limit > 0 && rows >= limit;
    QString text;
    if (loading) {
        text = tr("Loading\u2026");
    } else if (rows == 0) {
        text = offset > 0 ? tr("No rows after row %L1").arg(offset) : tr("No rows");
    } else {
        text = tr("Rows %L1\u2013%L2").arg(offset + 1).arg(offset + rows);
    }
    m_pageLabel->setText(text);

    const bool idle = !isRunning();
    m_previousPage->setEnabled(idle && offset > 0);
    m_nextPage->setEnabled(idle && full);
    m_pageSizeBox->setEnabled(idle);
    const QSignalBlocker blocker(m_pageSizeBox);
    m_pageSizeBox->setCurrentIndex(m_pageSizeBox->findData(limit));
}

void QueryTab::updateResultBar(bool paged) {
    for (QWidget* control :
         std::initializer_list<QWidget*>{m_pageLabel, m_pageSizeBox, m_previousPage, m_nextPage}) {
        control->setVisible(paged);
    }
    // The commands' own conditions, so a button and its shortcut never
    // disagree. Columns rather than rows, as data.export asks: a statement
    // that returned nothing is still a result worth writing out.
    const bool result = resultModel()->columnCount() > 0;
    m_exportResult->setEnabled(result);
    // Only after a run of several, and only once it has finished, as
    // data.exportAll: a run still going does not have all of them yet.
    m_exportAll->setVisible(!m_batchResults.isEmpty());
    m_exportAll->setEnabled(!isRunning());
    m_pager->setVisible(paged || result);
}

void QueryTab::clearBatchResults() {
    while (m_resultTabs->count() > 0) {
        QWidget* grid = m_resultTabs->widget(0);
        m_resultTabs->removeTab(0);
        // Later, not now: this can run from inside a slot of the very grid.
        grid->deleteLater();
    }
    m_batchResults.clear();
    m_batchResultsNotKept = 0;
    m_batchModel = nullptr;
    m_batchGrid = nullptr;
    m_resultTabs->hide();
    m_grid->show();
    updatePager();
}

void QueryTab::cancel() {
    // Nothing after the statement in flight is sent, even if it finishes
    // before the cancel reaches the server.
    if (m_batch.has_value()) {
        m_batch->cancel();
    }
    if (m_executionId == 0 || m_connection == nullptr) {
        return;
    }
    m_status->showCancelling();
    m_connection->cancel(m_executionId);
}

void QueryTab::setFile(const QString& path, const app::SqlFileFormat& format, bool large) {
    m_filePath = path;
    m_fileFormat = format;
    m_largeFile = large;
    if (large) {
        m_editor->setHighlighting(false);
        // Deleting the completer removes its filters and connections with
        // it; the Ctrl+Space shortcut checks for it before asking.
        delete m_completer;
        m_completer = nullptr;
    }
    updateLargeFileBanner();
    emit fileStateChanged();
}

bool QueryTab::isModified() const {
    return m_editor->document()->isModified();
}

void QueryTab::setModified(bool modified) {
    m_editor->document()->setModified(modified);
}

void QueryTab::updateLargeFileBanner() {
    m_largeBanner->setVisible(m_largeFile);
    if (!m_largeFile) {
        return;
    }
    m_largeText->setText(tr("Large file: highlighting and completion are off. To run all of "
                            "it, Run as script streams it from disk instead."));
    // The script runs the file as saved; with unsaved edits that is not what
    // is on screen.
    m_runAsScript->setEnabled(!isModified());
    m_runAsScript->setToolTip(isModified() ? tr("Save the file first: a script runs what is "
                                                "on disk.")
                                           : QString());
}

void QueryTab::setCompletionCatalog(const app::CompletionCatalog& catalog) {
    if (m_completer != nullptr || m_largeFile) {
        return;
    }
    m_completer = new SqlCompleter(*m_editor, catalog, this);

    // Ctrl+Space asks for the list outright, which is the habit from every
    // other editor; typing opens it once there is enough to narrow by.
    auto* request = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Space), m_editor);
    request->setContext(Qt::WidgetShortcut);
    connect(request, &QShortcut::activated, this, [this] {
        if (m_completer != nullptr) {
            m_completer->suggest(true);
        }
    });
}

void QueryTab::showResultMenu(ResultGrid* grid, const QPoint& position) {
    QMenu menu(this);
    grid->addCopyActions(menu);

    menu.addSeparator();
    QAction* exportResult = menu.addAction(tr("Export result\u2026"));
    exportResult->setEnabled(grid->model() != nullptr && grid->model()->columnCount() > 0);
    connect(exportResult, &QAction::triggered, this, [this] { emit exportRequested(); });
    if (!m_batchResults.isEmpty()) {
        QAction* exportAll = menu.addAction(tr("Export all results\u2026"));
        exportAll->setEnabled(!isRunning());
        connect(exportAll, &QAction::triggered, this, [this] { emit exportAllRequested(); });
    }

    menu.exec(grid->viewport()->mapToGlobal(position));
}

void QueryTab::onResultStarted(quint64 executionId, const QList<db::ColumnMeta>& columns) {
    if (executionId != m_executionId) {
        return;
    }
    if (m_reloadModel != nullptr) {
        m_reloadModel->beginResult(columns);
        return;
    }
    if (m_batch.has_value()) {
        if (m_batchResults.size() >= kMaxBatchResults) {
            // It still runs; its rows are simply not held.
            ++m_batchResultsNotKept;
            return;
        }
        auto* grid = new ResultGrid(m_resultTabs);
        auto* model = new ResultTableModel(grid);
        grid->setModel(model);
        grid->applyTheme();
        grid->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(grid,
                &QWidget::customContextMenuRequested,
                this,
                [this, grid](const QPoint& position) { showResultMenu(grid, position); });

        const auto ordinal = static_cast<qint64>(m_batch->currentNumber());
        const auto line = static_cast<qint64>(m_span.editorFirstLineOneBased);
        const QString statement = m_span.submittedText.trimmed();
        // Named for what it reads; the number keeps two queries of one table
        // apart.
        const int index =
            m_resultTabs->addTab(grid,
                                 tr("%1 \u00b7 %2")
                                     .arg(QLocale().toString(ordinal),
                                          escapeMnemonic(core::sql::resultTitle(statement))));
        // The user's own SQL, but a tooltip is rich text all the same.
        m_resultTabs->setTabToolTip(index,
                                    escapeForTooltip(tr("Line %1").arg(QLocale().toString(line)) +
                                                     QLatin1Char('\n') + statement));
        m_batchResults.append(
            BatchResult{.model = model, .line = line, .ordinal = ordinal, .page = m_pendingPage});
        m_batchModel = model;
        m_batchGrid = grid;
        emit gridAdded(grid);

        model->beginResult(columns);
        grid->resetFitState();
        return;
    }
    m_model->beginResult(columns);
    m_grid->resetFitState();
}

void QueryTab::onRowsChunk(quint64 executionId, const db::ResultChunkPtr& chunk) {
    if (m_explaining && executionId == m_executionId) {
        // EXPLAIN (FORMAT JSON) answers with one row and one column. Kept as
        // text rather than shown, because a plan in a grid cell is a plan
        // nobody can read.
        for (int row = 0; row < chunk->rowCount(); ++row) {
            m_planJson += chunk->value(row, 0).text;
        }
        return;
    }

    if (executionId != m_executionId) {
        return;
    }
    if (m_reloadModel != nullptr) {
        m_reloadModel->appendChunk(chunk);
        return;
    }
    if (m_batch.has_value()) {
        if (m_batchModel != nullptr) {
            m_batchModel->appendChunk(chunk);
            m_batchGrid->fitColumnsOnce();
        }
        return;
    }
    m_model->appendChunk(chunk);
    // Fitted once, on the first chunk. Re-fitting per chunk would make a
    // streaming result jitter for as long as it took to arrive.
    m_grid->fitColumnsOnce();
}

void QueryTab::onResultFinished(quint64 executionId, const db::CommandSummary& summary) {
    if (m_explaining && executionId == m_executionId) {
        m_explaining = false;
        m_executionId = 0;
        emit runningChanged(false);
        m_lastError = summary.error;
        m_status->showResult(summary, 0);

        if (summary.error.isError()) {
            // The statement failed to plan at all -- a missing column, a
            // syntax error. That is the editor's business, not the plan view's.
            m_plan->hide();
            m_grid->show();
            return;
        }

        m_grid->hide();
        m_plan->show(core::sql::parseExplainJson(m_planJson.toUtf8()));
        m_plan->QWidget::show();
        m_plan->applyTheme();
        return;
    }

    if (executionId != m_executionId) {
        return;
    }
    if (m_reloadModel != nullptr) {
        // Another page of a result on show: not a new statement, so not a
        // new history entry either.
        m_executionId = 0;
        ResultTableModel* model = std::exchange(m_reloadModel, nullptr);
        model->endResult(summary);
        m_lastError = summary.error;
        m_status->showResult(summary, model->rowCount());
        if (const auto& location = summary.error.location(); location.has_value()) {
            m_editor->showErrorAt(*location);
        }
        emit runningChanged(false);
        updatePager();
        return;
    }
    if (m_batch.has_value()) {
        onBatchResultFinished(summary);
        return;
    }
    m_executionId = 0;
    m_lastError = summary.error;
    m_model->endResult(summary);
    m_status->showResult(summary, m_model->rowCount());

    // Bound once rather than called twice: clang-tidy 18 cannot see that two
    // calls to the same const reference getter yield the same optional, and
    // reports the dereference as unchecked.
    if (const auto& location = summary.error.location(); location.has_value()) {
        m_editor->showErrorAt(*location);
    }

    emit statementFinished(m_span.submittedText,
                           static_cast<qint64>(summary.execution.count() / 1000),
                           !summary.error.isError());
    emit runningChanged(false);
    updatePager();
}

void QueryTab::onBatchResultFinished(const db::CommandSummary& summary) {
    m_executionId = 0;
    if (m_batchModel != nullptr) {
        m_batchModel->endResult(summary);
    }
    // Each result can be paged and exported as soon as it is in, not only
    // once the whole run is.
    updatePager();
    // Into the history one by one, as if each had been run alone.
    emit statementFinished(m_span.submittedText,
                           static_cast<qint64>(summary.execution.count() / 1000),
                           !summary.error.isError());

    using Outcome = core::StatementBatch::Outcome;
    Outcome outcome = Outcome::Succeeded;
    if (summary.state == db::ResultState::Cancelled) {
        outcome = Outcome::Cancelled;
    } else if (summary.error.isError()) {
        outcome = Outcome::Failed;
    }
    // The history signal above runs other code first; the batch is checked
    // again rather than assumed.
    if (!m_batch.has_value()) {
        return;
    }
    if (m_batch->finish(outcome, summary.producedRows, summary.totalElapsed)) {
        sendNextInBatch();
        return;
    }
    finishBatch(summary);
}

void QueryTab::finishBatch(const db::CommandSummary& last) {
    if (!m_batch.has_value()) {
        return;
    }
    const core::StatementBatch batch = std::move(*m_batch);
    m_batch.reset();
    m_batchModel = nullptr;
    m_batchGrid = nullptr;
    if (m_batchResults.isEmpty()) {
        // Nothing returned rows: no tabs, and the empty grid as after any
        // statement without rows.
        m_resultTabs->hide();
        m_grid->show();
    }

    db::CommandSummary shown;
    const auto notSent = static_cast<int>(batch.notSent());
    const std::optional<core::StatementBatch::Outcome> stopped = batch.stoppedBy();
    if (stopped == core::StatementBatch::Outcome::Failed) {
        // Which statement, where, and that nothing after it was sent: the
        // server's message alone does not say which of several it was about.
        shown = last;
        const auto number = static_cast<int>(batch.finished());
        const core::QuerySourceSpan& where = batch.statements().at(number - 1);
        QString context = tr("Statement %1 of %2, on line %3.")
                              .arg(QLocale().toString(number),
                                   QLocale().toString(static_cast<int>(batch.size())),
                                   QLocale().toString(where.editorFirstLineOneBased));
        if (notSent > 0) {
            context += QLatin1Char(' ') + notSentText(notSent);
        }
        if (!last.error.nextAction().isEmpty()) {
            context += QLatin1Char(' ') + last.error.nextAction();
        }
        core::Error error = core::Error(last.error).withNextAction(context);
        shown.error = std::move(error);
        if (const auto& location = shown.error.location(); location.has_value()) {
            m_editor->showErrorAt(*location);
        }
    } else if (stopped == core::StatementBatch::Outcome::Cancelled) {
        shown = last;
        if (!shown.error.isError()) {
            // The cancel came after the server had finished this one.
            shown.state = db::ResultState::Cancelled;
            shown.error = core::Error::cancelled();
        }
        if (notSent > 0) {
            core::Error error = core::Error(shown.error).withNextAction(notSentText(notSent));
            shown.error = std::move(error);
        }
    } else {
        shown.state = db::ResultState::Complete;
        shown.transactionState = last.transactionState;
        shown.execution = batch.elapsed();
        shown.totalElapsed = batch.elapsed();
        shown.commandTag =
            tr("%1 statements").arg(QLocale().toString(static_cast<int>(batch.size()))) +
            QStringLiteral(" \u00b7 ") +
            (batch.results() == 1
                 ? tr("1 result")
                 : tr("%1 results").arg(QLocale().toString(static_cast<int>(batch.results()))));
        if (m_batchResultsNotKept > 0) {
            shown.commandTag +=
                QStringLiteral(" \u00b7 ") + tr("rows kept for the first %1").arg(kMaxBatchResults);
        }
    }

    m_lastError = shown.error;
    m_status->showResult(shown, 0);
    emit runningChanged(false);
    updatePager();
}

} // namespace bazashi::ui
