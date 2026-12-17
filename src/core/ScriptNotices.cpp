// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ScriptNotices.h"

#include <algorithm>
#include <utility>

namespace bazashi::core {
namespace {

/// One line, because each notice is one row: RAISE NOTICE can carry any text,
/// newlines included.
QString flattened(const QString& message) {
    QString text = message.left(ScriptNotices::kMaxMessageLength);
    for (QChar& c : text) {
        if (c == QLatin1Char('\n') || c == QLatin1Char('\r') || c == QLatin1Char('\t')) {
            c = QLatin1Char(' ');
        }
    }
    text = text.trimmed();
    if (message.size() > ScriptNotices::kMaxMessageLength) {
        text += QChar(0x2026);
    }
    return text;
}

void widenLines(ScriptNotice& into, qint64 firstLine, qint64 lastLine) {
    if (firstLine <= 0) {
        return;
    }
    into.firstLine = into.firstLine <= 0 ? firstLine : std::min(into.firstLine, firstLine);
    into.lastLine = std::max(into.lastLine, lastLine);
}

} // namespace

QString ScriptNotices::keyOf(const ScriptNotice& notice) {
    return notice.severity + QChar(0x1f) + notice.message;
}

bool ScriptNotices::isWarning(const QString& severity) {
    return severity == QLatin1String("WARNING");
}

void ScriptNotices::append(const QString& severity, const QString& message, qint64 line) {
    const qint64 known = line > 0 ? line : 0;
    ++m_total;
    if (isWarning(severity)) {
        ++m_warnings;
    }
    add(ScriptNotice{.severity = severity.isEmpty() ? QStringLiteral("NOTICE") : severity,
                     .message = flattened(message),
                     .count = 1,
                     .firstLine = known,
                     .lastLine = known});
}

void ScriptNotices::add(const ScriptNotice& notice) {
    const QString key = keyOf(notice);
    const auto found = m_index.constFind(key);
    if (found != m_index.constEnd()) {
        ScriptNotice& existing = m_entries[*found];
        existing.count += notice.count;
        widenLines(existing, notice.firstLine, notice.lastLine);
        return;
    }
    if (m_entries.size() >= kMaxDistinct) {
        m_dropped += notice.count;
        return;
    }
    m_index.insert(key, m_entries.size());
    m_entries.push_back(notice);
}

void ScriptNotices::merge(const ScriptNotices& delta) {
    // The totals travel as totals: what the sender could not keep never
    // reaches here as an entry, and still happened.
    m_total += delta.m_total;
    m_warnings += delta.m_warnings;
    m_dropped += delta.m_dropped;
    for (const ScriptNotice& notice : delta.m_entries) {
        add(notice);
    }
}

std::size_t ScriptNotices::newEntriesIn(const ScriptNotices& delta) const {
    std::size_t added = 0;
    for (const ScriptNotice& notice : delta.m_entries) {
        if (m_entries.size() + added >= kMaxDistinct) {
            break;
        }
        if (!m_index.contains(keyOf(notice))) {
            ++added;
        }
    }
    return added;
}

ScriptNotices ScriptNotices::take() {
    ScriptNotices taken;
    taken.m_entries = std::exchange(m_entries, {});
    taken.m_index = std::exchange(m_index, {});
    taken.m_total = std::exchange(m_total, 0);
    taken.m_warnings = std::exchange(m_warnings, 0);
    taken.m_dropped = std::exchange(m_dropped, 0);
    return taken;
}

QString ScriptNotices::describe(const ScriptNotice& notice, const QLocale& locale) {
    QString text;
    if (notice.firstLine > 0) {
        text = notice.firstLine == notice.lastLine
                   ? locale.toString(notice.firstLine)
                   : QStringLiteral("%1–%2").arg(locale.toString(notice.firstLine),
                                                 locale.toString(notice.lastLine));
        text += QStringLiteral(" · ");
    }
    text += notice.severity;
    if (notice.count > 1) {
        text += QStringLiteral(" ×") + locale.toString(notice.count);
    }
    text += QStringLiteral(" · ") + notice.message;
    return text;
}

} // namespace bazashi::core
