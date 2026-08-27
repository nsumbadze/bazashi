// SPDX-License-Identifier: GPL-3.0-or-later
#include "PgSessionHarness.h"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

#include "PgTestFixture.h"
#include "support/TestSupport.h"

namespace bazashi::test {

int ExecutionOutcome::totalRows() const {
    int total = 0;
    for (const db::ResultChunkPtr& chunk : chunks) {
        total += chunk->rowCount();
    }
    return total;
}

QString ExecutionOutcome::cell(int row, int column) const {
    int seen = 0;
    for (const db::ResultChunkPtr& chunk : chunks) {
        if (row < seen + chunk->rowCount()) {
            return chunk->value(row - seen, column).text;
        }
        seen += chunk->rowCount();
    }
    return {};
}

bool ExecutionOutcome::cellIsNull(int row, int column) const {
    int seen = 0;
    for (const db::ResultChunkPtr& chunk : chunks) {
        if (row < seen + chunk->rowCount()) {
            return chunk->isNull(row - seen, column);
        }
        seen += chunk->rowCount();
    }
    return true;
}

SessionHarness::SessionHarness(bool readOnly)
    : m_readOnly(readOnly) {
    connect(&m_session, &db::pg::PgSession::openFailed, this, [this](const core::Error& error) {
        m_openError = error;
    });

    connect(&m_session,
            &db::pg::PgSession::resultStarted,
            this,
            [this](quint64 id, const QList<db::ColumnMeta>& columns) {
                if (id == m_watchedExecutionId) {
                    m_outcome.columns = columns;
                }
            });

    connect(&m_session,
            &db::pg::PgSession::rowsChunk,
            this,
            [this](quint64 id, const db::ResultChunkPtr& chunk) {
                if (id == m_watchedExecutionId) {
                    m_outcome.chunks.append(chunk);
                }
            });

    connect(&m_session,
            &db::pg::PgSession::resultFinished,
            this,
            [this](quint64 id, const db::CommandSummary& summary) {
                if (id == m_watchedExecutionId) {
                    m_outcome.summary = summary;
                    m_outcome.finished = true;
                }
            });
}

SessionHarness::~SessionHarness() = default;

bool SessionHarness::open(int timeoutMs) {
    db::ConnectionConfig config = configFromDsn();
    config.readOnly = m_readOnly;

    QSignalSpy opened(&m_session, &db::pg::PgSession::opened);
    m_session.open(config, passwordFromDsn());

    QElapsedTimer elapsed;
    elapsed.start();
    while (opened.isEmpty() && !m_openError.isError() && elapsed.elapsed() < timeoutMs) {
        QTest::qWait(10);
    }
    return !opened.isEmpty();
}

quint64 SessionHarness::start(const QString& sql) {
    const QString normalized = core::QuerySourceSpan::normalizeNewlines(sql);

    core::QuerySourceSpan span;
    span.editorOffsetUtf16 = 0;
    span.editorLengthUtf16 = static_cast<int>(normalized.size());
    span.submittedText = normalized;

    db::ExecuteRequest request;
    request.executionId = m_nextExecutionId++;
    request.sql = normalized.toUtf8();
    request.span = span;

    m_outcome = ExecutionOutcome{};
    m_watchedExecutionId = request.executionId;
    m_session.execute(request);
    return request.executionId;
}

ExecutionOutcome SessionHarness::await(quint64 executionId, int timeoutMs) {
    Q_UNUSED(executionId);
    QElapsedTimer elapsed;
    elapsed.start();
    while (!m_outcome.finished && elapsed.elapsed() < timeoutMs) {
        QTest::qWait(5);
    }
    return m_outcome;
}

ExecutionOutcome SessionHarness::run(const QString& sql, int timeoutMs) {
    const quint64 id = start(sql);
    return await(id, timeoutMs);
}

ExecutionOutcome
SessionHarness::runWithSpan(const QString& sql, const core::QuerySourceSpan& span, int timeoutMs) {
    db::ExecuteRequest request;
    request.executionId = m_nextExecutionId++;
    request.sql = sql.toUtf8();
    request.span = span;

    m_outcome = ExecutionOutcome{};
    m_watchedExecutionId = request.executionId;
    m_session.execute(request);
    return await(request.executionId, timeoutMs);
}

} // namespace bazashi::test
