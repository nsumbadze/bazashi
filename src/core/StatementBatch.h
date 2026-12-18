// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>

#include <chrono>
#include <cstdint>
#include <optional>

#include "core/QuerySourceSpan.h"

namespace bazashi::core {

/// Several statements from a console, run one after another, one execution
/// each.
///
/// The rule it keeps (docs/02-interaction-model.md, "Running a query"): the
/// next statement is sent only once the one before it has finished and
/// succeeded. The first failure stops the batch, and so does a cancel; nothing
/// after that is sent. There is no transaction around the batch and no
/// continue-on-error.
///
/// It sends nothing itself. The console hands each statement to the
/// connection exactly as if Run had been pressed on it, so every statement
/// keeps ADR 0009's one-statement-per-execution and every read-only safeguard.
/// What is left is the sequencing, which is why it lives here, testable without
/// a server or a widget.
class StatementBatch {
public:
    /// How a statement ended, as far as the batch is concerned.
    enum class Outcome : std::uint8_t {
        Succeeded,
        Failed,
        Cancelled,
    };

    /// The statements of `selection`, each a span of its own in the editor's
    /// coordinates: a server error in the third statement then lands on the
    /// third statement, not on the start of the selection.
    [[nodiscard]] static QList<QuerySourceSpan> split(const QuerySourceSpan& selection);

    explicit StatementBatch(QList<QuerySourceSpan> statements);

    [[nodiscard]] qsizetype size() const noexcept { return m_statements.size(); }
    [[nodiscard]] const QList<QuerySourceSpan>& statements() const noexcept { return m_statements; }

    /// The statement to send now; nothing once the batch is over.
    [[nodiscard]] std::optional<QuerySourceSpan> current() const;
    /// The current statement's position, counted from 1.
    [[nodiscard]] qsizetype currentNumber() const noexcept { return m_finished + 1; }

    /// Asked to stop. The statement in flight is the caller's to cancel; the
    /// batch makes sure nothing is sent after it, even if it succeeds before
    /// the cancel reaches the server.
    void cancel() noexcept { m_cancelRequested = true; }

    /// Records how the current statement ended. Returns whether there is
    /// another statement to send.
    bool finish(Outcome outcome, bool producedRows, std::chrono::microseconds elapsed);

    [[nodiscard]] bool isOver() const noexcept {
        return m_stoppedBy.has_value() || m_finished >= m_statements.size();
    }
    /// Statements that ran to an end of any kind.
    [[nodiscard]] qsizetype finished() const noexcept { return m_finished; }
    /// Statements that were never sent, because the batch stopped first.
    [[nodiscard]] qsizetype notSent() const noexcept { return m_statements.size() - m_finished; }
    /// Statements that returned rows.
    [[nodiscard]] qsizetype results() const noexcept { return m_results; }
    /// What stopped the batch early, or nothing while it runs and once every
    /// statement succeeded.
    [[nodiscard]] std::optional<Outcome> stoppedBy() const noexcept { return m_stoppedBy; }
    /// The statements' own durations added up, each as the status strip shows
    /// it: queue wait included.
    [[nodiscard]] std::chrono::microseconds elapsed() const noexcept { return m_elapsed; }

private:
    QList<QuerySourceSpan> m_statements;
    qsizetype m_finished = 0;
    qsizetype m_results = 0;
    std::chrono::microseconds m_elapsed{0};
    bool m_cancelRequested = false;
    std::optional<Outcome> m_stoppedBy;
};

} // namespace bazashi::core
