// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include "core/QuerySourceSpan.h"
#include "db/api/QueryEvents.h"
#include "db/api/ResultChunk.h"
#include "db/pg/PgSession.h"

namespace bazashi::test {

/// Collects everything one execute() produced, so tests can assert on the whole
/// outcome rather than racing individual signals.
struct ExecutionOutcome {
    bool finished = false;
    QList<db::ColumnMeta> columns;
    QList<db::ResultChunkPtr> chunks;
    db::CommandSummary summary;

    [[nodiscard]] int totalRows() const;
    [[nodiscard]] QString cell(int row, int column) const;
    [[nodiscard]] bool cellIsNull(int row, int column) const;
};

/// An open session plus a synchronous run() helper.
///
/// Tests are far more readable when "run this and tell me what happened" is one
/// call. The event loop still runs underneath, so this exercises the real
/// asynchronous path rather than a shortcut around it.
class SessionHarness : public QObject {
    Q_OBJECT

public:
    explicit SessionHarness(bool readOnly = false);
    ~SessionHarness() override;

    [[nodiscard]] bool open(int timeoutMs = 10000);
    [[nodiscard]] db::pg::PgSession& session() { return m_session; }
    [[nodiscard]] const core::Error& openError() const { return m_openError; }

    /// Runs one statement to completion. The span defaults to the statement
    /// occupying the whole buffer, which is what a single-statement editor tab
    /// looks like.
    ExecutionOutcome run(const QString& sql, int timeoutMs = 30000);

    /// Runs one statement with an explicit span, for error-position tests.
    ExecutionOutcome
    runWithSpan(const QString& sql, const core::QuerySourceSpan& span, int timeoutMs = 30000);

    /// Starts a statement without waiting, for cancellation tests.
    quint64 start(const QString& sql);
    ExecutionOutcome await(quint64 executionId, int timeoutMs = 30000);

private:
    db::pg::PgSession m_session;
    core::Error m_openError;
    bool m_readOnly = false;
    quint64 m_nextExecutionId = 1;
    ExecutionOutcome m_outcome;
    quint64 m_watchedExecutionId = 0;
};

} // namespace bazashi::test
