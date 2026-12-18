// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/StatementBatch.h"

#include <utility>

#include "core/sql/Splitter.h"

namespace bazashi::core {

QList<QuerySourceSpan> StatementBatch::split(const QuerySourceSpan& selection) {
    QList<QuerySourceSpan> spans;
    for (const sql::Statement& statement : sql::split(selection.submittedText)) {
        QuerySourceSpan span;
        span.editorOffsetUtf16 = selection.editorOffsetUtf16 + statement.offsetUtf16;
        span.editorLengthUtf16 = statement.lengthUtf16;
        // Both are 1-based, so one of the ones goes.
        span.editorFirstLineOneBased =
            selection.editorFirstLineOneBased + statement.firstLineOneBased - 1;
        span.submittedText = statement.view(selection.submittedText).toString();
        spans.append(std::move(span));
    }
    return spans;
}

StatementBatch::StatementBatch(QList<QuerySourceSpan> statements)
    : m_statements(std::move(statements)) {}

std::optional<QuerySourceSpan> StatementBatch::current() const {
    if (isOver()) {
        return std::nullopt;
    }
    return m_statements.at(m_finished);
}

bool StatementBatch::finish(Outcome outcome, bool producedRows, std::chrono::microseconds elapsed) {
    if (isOver()) {
        return false;
    }
    ++m_finished;
    m_results += producedRows ? 1 : 0;
    m_elapsed += elapsed;

    if (outcome != Outcome::Succeeded) {
        m_stoppedBy = outcome;
    } else if (m_cancelRequested && m_finished < m_statements.size()) {
        // The cancel arrived after the server had already finished the
        // statement. It still means "send nothing more".
        m_stoppedBy = Outcome::Cancelled;
    }
    return !isOver();
}

} // namespace bazashi::core
