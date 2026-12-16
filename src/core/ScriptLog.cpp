// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ScriptLog.h"

#include <utility>

namespace bazashi::core {
namespace {

bool isCount(QByteArrayView word) {
    if (word.isEmpty()) {
        return false;
    }
    // Indexed through data(): only the members QByteArrayView had in Qt 6.0
    // are used here, because the supported minimum is 6.4.
    for (qsizetype i = 0; i < word.size(); ++i) {
        const char c = word.data()[i];
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

} // namespace

void ScriptLog::append(const QString& verb, qint64 rows, qint64 line) {
    push(ScriptLogEntry{
        .verb = verb, .statements = 1, .rows = rows, .firstLine = line, .lastLine = line});
}

void ScriptLog::push(const ScriptLogEntry& entry) {
    if (!m_entries.empty() && m_entries.back().verb == entry.verb) {
        ScriptLogEntry& last = m_entries.back();
        last.statements += entry.statements;
        if (entry.rows >= 0) {
            last.rows = (last.rows < 0 ? 0 : last.rows) + entry.rows;
        }
        last.lastLine = entry.lastLine;
        return;
    }
    m_entries.push_back(entry);
    while (m_entries.size() > kMaxEntries) {
        m_entries.pop_front();
        ++m_dropped;
    }
}

void ScriptLog::merge(const ScriptLog& delta) {
    m_dropped += delta.m_dropped;
    for (const ScriptLogEntry& entry : delta.m_entries) {
        push(entry);
    }
}

ScriptLog ScriptLog::take() {
    ScriptLog taken;
    taken.m_entries = std::exchange(m_entries, {});
    taken.m_dropped = std::exchange(m_dropped, 0);
    return taken;
}

QString ScriptLog::verbFromTag(QByteArrayView tag) {
    // Walked by hand from the end rather than split into a list: this runs once
    // per statement in a 200,000-statement file.
    qsizetype end = tag.size();
    while (end > 0) {
        qsizetype start = end;
        while (start > 0 && tag.data()[start - 1] != ' ') {
            --start;
        }
        if (!isCount(QByteArrayView(tag.data() + start, end - start))) {
            break;
        }
        end = start;
        while (end > 0 && tag.data()[end - 1] == ' ') {
            --end;
        }
    }
    return QString::fromUtf8(tag.data(), end);
}

QString ScriptLog::describe(const ScriptLogEntry& entry, const QLocale& locale) {
    QString text = entry.verb;
    if (entry.statements > 1) {
        text += QStringLiteral(" ×") + locale.toString(entry.statements);
    }
    if (entry.rows >= 0) {
        text += QStringLiteral(" · ") + locale.toString(entry.rows) +
                (entry.rows == 1 ? QStringLiteral(" row") : QStringLiteral(" rows"));
    }
    return text;
}

} // namespace bazashi::core
