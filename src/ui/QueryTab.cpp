// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/QueryTab.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QTextDocument>
#include <QVBoxLayout>

#include <optional>
#include <utility>

#include "app/Connection.h"
#include "app/SafetyPolicy.h"
#include "core/sql/ExplainPlan.h"
#include "core/sql/Formatter.h"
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

/// Why a selection cannot be sent as one statement, or nothing when it can.
///
/// The server refuses several statements in one execution anyway (ADR 0009),
/// but its "cannot insert multiple commands into a prepared statement" names
/// the protocol, not the selection, and does not say what to do. Counting
/// first costs one pass of the splitter that already chose the statement under
/// the cursor; the server stays the second line of defence.
std::optional<core::Error> severalStatements(const QString& text, bool explaining) {
    const auto count = static_cast<int>(core::sql::split(text).size());
    if (count <= 1) {
        return std::nullopt;
    }
    const QString what =
        explaining
            ? QueryTab::tr(
                  "The selection holds %n statements, and EXPLAIN takes one.", nullptr, count)
            : QueryTab::tr(
                  "The selection holds %n statements, and Run runs one at a time.", nullptr, count);
    return core::Error(core::ErrorKind::Config, what)
        .withNextAction(QueryTab::tr("Select one, or put the cursor in it. To run them all, save "
                                     "the file and use Run SQL file."));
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
    connect(m_grid, &QWidget::customContextMenuRequested, this, &QueryTab::showResultMenu);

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
        if (m_model->summary().error.location().has_value()) {
            m_editor->showErrorAt(*m_model->summary().error.location());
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
    m_status->applyTheme();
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
    if (auto refused = severalStatements(span->submittedText, true)) {
        db::CommandSummary summary;
        summary.state = db::ResultState::Failed;
        summary.error = std::move(*refused);
        m_status->showResult(summary, 0);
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

void QueryTab::run() {
    if (m_connection == nullptr || !m_connection->isOpen()) {
        db::CommandSummary summary;
        summary.state = db::ResultState::Failed;
        summary.error =
            core::Error(core::ErrorKind::Connection, tr("This tab is not connected to a database."))
                .withNextAction(tr("Choose a connection, or create one."));
        m_status->showResult(summary, 0);
        return;
    }

    if (m_executionId != 0) {
        // One in flight per tab. Running again would orphan the first result.
        return;
    }

    const auto span = m_editor->statementToRun();
    if (!span.has_value()) {
        db::CommandSummary summary;
        summary.state = db::ResultState::Failed;
        summary.error = core::Error(core::ErrorKind::Config, tr("There is no statement to run."))
                            .withNextAction(tr("Type a statement, or select the text to run."));
        m_status->showResult(summary, 0);
        return;
    }
    if (auto refused = severalStatements(span->submittedText, false)) {
        db::CommandSummary summary;
        summary.state = db::ResultState::Failed;
        summary.error = std::move(*refused);
        m_status->showResult(summary, 0);
        return;
    }

    // Asked before anything is sent, and only where a prompt is rare enough to
    // still mean something. See app/SafetyPolicy.
    const app::SafetyDecision safety = app::SafetyPolicy::evaluate(
        m_connection->config(), span->submittedText, m_confirmEveryWrite);
    if (safety.requiresConfirmation && !confirmDangerousStatement(safety, span->submittedText)) {
        return;
    }

    m_editor->clearErrorMarker();
    m_span = *span;
    m_model->clear();
    m_grid->resetFitState();
    m_explaining = false;
    m_plan->hide();
    m_grid->show();

    m_executionId = m_connection->execute(m_span.submittedText, m_span);
    m_status->showRunning();
    emit runningChanged(true);
}

void QueryTab::cancel() {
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

void QueryTab::showResultMenu(const QPoint& position) {
    QMenu menu(this);
    m_grid->addCopyActions(menu);

    menu.addSeparator();
    QAction* exportResult = menu.addAction(tr("Export result\u2026"));
    exportResult->setEnabled(m_model->columnCount() > 0);
    connect(exportResult, &QAction::triggered, this, [this] { emit exportRequested(); });

    menu.exec(m_grid->viewport()->mapToGlobal(position));
}

void QueryTab::onResultStarted(quint64 executionId, const QList<db::ColumnMeta>& columns) {
    if (executionId != m_executionId) {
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
    m_executionId = 0;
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
}

} // namespace bazashi::ui
