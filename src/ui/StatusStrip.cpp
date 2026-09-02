// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/StatusStrip.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>

#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// Milliseconds with enough precision to be useful and not so much that it is
/// noise. Sub-millisecond queries are common enough to deserve a real number.
QString formatDuration(std::chrono::microseconds duration) {
    const double milliseconds = static_cast<double>(duration.count()) / 1000.0;
    if (milliseconds < 1.0) {
        return QStringLiteral("%1 ms").arg(milliseconds, 0, 'f', 2);
    }
    if (milliseconds < 1000.0) {
        return QStringLiteral("%1 ms").arg(milliseconds, 0, 'f', 1);
    }
    return QStringLiteral("%1 s").arg(milliseconds / 1000.0, 0, 'f', 2);
}

} // namespace

StatusStrip::StatusStrip(QWidget* parent)
    : QWidget(parent) {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 4, 10, 4);
    layout->setSpacing(16);

    // First in the row on purpose: "you are inside a transaction" changes the
    // meaning of everything to its right.
    m_transaction = new QLabel(this);
    m_transaction->hide();

    m_state = new QLabel(this);
    m_timings = new QLabel(this);
    m_rows = new QLabel(this);
    makePlain(m_rows);
    m_message = new QLabel(this);
    makePlain(m_message);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // Clicking an error message moves the caret to the position the server
    // reported. Errors that carry a position are the ones worth clicking, and
    // the strip only offers it for those.
    m_message->installEventFilter(this);

    layout->addWidget(m_transaction);
    layout->addWidget(m_state);
    layout->addWidget(m_timings);
    layout->addWidget(m_rows);
    layout->addWidget(m_message, 1);

    showIdle();
    applyTheme();
}

void StatusStrip::setTransactionState(db::TransactionState state) {
    m_transactionState = state;
    refreshTransactionLabel();
}

void StatusStrip::refreshTransactionLabel() {
    const Palette& palette = ThemeManager::shared().palette();

    switch (m_transactionState) {
    case db::TransactionState::Active:
        m_transaction->setText(tr("● IN TRANSACTION"));
        m_transaction->setToolTip(
            tr("Nothing is durable until you commit. Every tab on this connection is "
               "inside this transaction."));
        m_transaction->setStyleSheet(
            QStringLiteral("color: %1; font-weight: bold;").arg(palette.warning.name()));
        m_transaction->show();
        return;
    case db::TransactionState::Failed:
        // A separate wording because commit is not on offer from here: the
        // server rejects everything but ROLLBACK.
        m_transaction->setText(tr("● TRANSACTION FAILED"));
        m_transaction->setToolTip(
            tr("The transaction has failed. PostgreSQL will refuse every statement "
               "until it is rolled back."));
        m_transaction->setStyleSheet(
            QStringLiteral("color: %1; font-weight: bold;").arg(palette.error.name()));
        m_transaction->show();
        return;
    case db::TransactionState::Idle:
    case db::TransactionState::Unknown:
        m_transaction->hide();
        return;
    }
}

bool StatusStrip::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_message && event->type() == QEvent::MouseButtonRelease &&
        m_messageIsClickableError) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton) {
            emit errorLocationRequested();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void StatusStrip::applyTheme() {
    refreshTransactionLabel();
    const Palette& palette = ThemeManager::shared().palette();
    setStyleSheet(QStringLiteral("background: %1; border-top: 1px solid %2;")
                      .arg(palette.surface.name(), palette.border.name()));
    m_timings->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
    m_rows->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
}

void StatusStrip::setMessage(const QString& text, const QColor& color) {
    m_message->setText(text);
    m_message->setStyleSheet(QStringLiteral("color: %1;").arg(color.name()));
    m_message->setToolTip(escapeForTooltip(text));
}

void StatusStrip::showIdle() {
    const Palette& palette = ThemeManager::shared().palette();
    m_state->setText(tr("Ready"));
    m_state->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
    m_timings->clear();
    m_rows->clear();
    setMessage(QString(), palette.muted);
    m_messageIsClickableError = false;
}

void StatusStrip::showQueued(int position) {
    const Palette& palette = ThemeManager::shared().palette();
    m_state->setText(tr("Queued"));
    m_state->setStyleSheet(QStringLiteral("color: %1;").arg(palette.warning.name()));
    m_timings->clear();
    m_rows->clear();
    // Said out loud rather than left looking hung: two tabs on one connection
    // serialize, and the user is entitled to know why nothing is happening.
    setMessage(
        position <= 1
            ? tr("Waiting for the connection to finish its current statement.")
            : tr("Waiting for the connection — %n statement(s) ahead.", nullptr, position - 1),
        palette.muted);
    m_messageIsClickableError = false;
}

void StatusStrip::showRunning() {
    const Palette& palette = ThemeManager::shared().palette();
    m_state->setText(tr("Running…"));
    m_state->setStyleSheet(QStringLiteral("color: %1;").arg(palette.accent.name()));
    m_timings->clear();
    m_rows->clear();
    setMessage(tr("Press Esc to cancel."), palette.muted);
    m_messageIsClickableError = false;
}

void StatusStrip::showCancelling() {
    const Palette& palette = ThemeManager::shared().palette();
    m_state->setText(tr("Cancelling…"));
    m_state->setStyleSheet(QStringLiteral("color: %1;").arg(palette.warning.name()));
    setMessage(tr("Waiting for the server to confirm."), palette.muted);
}

void StatusStrip::showResult(const db::CommandSummary& summary, int rowsShown) {
    const Palette& palette = ThemeManager::shared().palette();
    const QLocale locale;

    QColor stateColor = palette.success;
    QString stateText = tr("Done");

    switch (summary.state) {
    case db::ResultState::Complete:
        break;
    case db::ResultState::Partial:
        stateText = tr("Partial");
        stateColor = palette.warning;
        break;
    case db::ResultState::Cancelled:
        stateText = tr("Cancelled");
        stateColor = palette.warning;
        break;
    case db::ResultState::Failed:
        stateText = tr("Failed");
        stateColor = palette.error;
        break;
    }

    m_state->setText(stateText);
    m_state->setStyleSheet(QStringLiteral("color: %1;").arg(stateColor.name()));

    // Three numbers. Queue wait is only shown when there was one, so the common
    // case stays uncluttered.
    QStringList timings;
    if (summary.queueWait.count() > 0) {
        timings << tr("queued %1").arg(formatDuration(summary.queueWait));
    }
    timings << tr("exec %1").arg(formatDuration(summary.execution));
    timings << tr("total %1").arg(formatDuration(summary.totalElapsed));
    m_timings->setText(timings.join(QStringLiteral(" · ")));

    if (summary.producedRows) {
        m_rows->setText(tr("%1 rows").arg(locale.toString(rowsShown)));
    } else if (summary.affectedRows >= 0) {
        m_rows->setText(tr("%1 affected").arg(locale.toString(summary.affectedRows)));
    } else {
        m_rows->setText(summary.commandTag);
    }

    if (summary.error.isError()) {
        QString text = summary.error.toDisplayString();
        if (!summary.error.nextAction().isEmpty()) {
            text += QStringLiteral("  —  ") + summary.error.nextAction();
        }
        setMessage(text,
                   summary.state == db::ResultState::Failed ? palette.error : palette.warning);
        m_messageIsClickableError = summary.error.location().has_value();
        if (m_messageIsClickableError) {
            m_message->setCursor(Qt::PointingHandCursor);
            m_message->setToolTip(tr("Click to jump to the error position."));
        }
        return;
    }

    if (summary.multipleResults) {
        setMessage(tr("More than one result was returned; the last one is shown."),
                   palette.warning);
    } else {
        setMessage(QString(), palette.muted);
    }
    m_message->unsetCursor();
    m_messageIsClickableError = false;
}

} // namespace bazashi::ui
