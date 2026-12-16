// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArrayView>
#include <QLocale>
#include <QString>

#include <deque>

namespace bazashi::core {

/// Consecutive statements of one kind, shown as one line.
struct ScriptLogEntry {
    /// The command as the server named it: "INSERT", "CREATE TABLE".
    QString verb;
    qint64 statements = 0;
    /// Rows the statements reported, summed. -1 when none of them reports a
    /// count -- DDL does not, and "0 rows" would claim something it never said.
    qint64 rows = -1;
    qint64 firstLine = 0;
    qint64 lastLine = 0;
};

/// The record of a script run, with repeats collapsed.
///
/// A 200,000-statement migration is mostly the same few statements in long
/// runs. Logging each one would cost a model row apiece and tell the reader
/// nothing the collapsed form does not: "INSERT ×4,210 · 84,944 rows" says what
/// happened, and line numbers say where.
///
/// Bounded: past `kMaxEntries` the oldest entries are dropped and counted, so a
/// file that alternates two kinds of statement cannot grow the log with it.
class ScriptLog {
public:
    static constexpr std::size_t kMaxEntries = 10000;

    /// Records one completed statement. `rows` is -1 when the statement
    /// reports no count.
    void append(const QString& verb, qint64 rows, qint64 line);

    /// Appends another log's entries, collapsing across the seam. How the GUI
    /// folds in the deltas the I/O thread sends.
    void merge(const ScriptLog& delta);

    /// Hands over everything recorded so far and starts empty. How the I/O
    /// thread produces those deltas.
    [[nodiscard]] ScriptLog take();

    [[nodiscard]] const std::deque<ScriptLogEntry>& entries() const noexcept { return m_entries; }
    [[nodiscard]] bool isEmpty() const noexcept { return m_entries.empty(); }
    /// Entries dropped from the front to stay under kMaxEntries.
    [[nodiscard]] qint64 droppedEntries() const noexcept { return m_dropped; }

    /// The verb in a command tag: "INSERT 0 5" is "INSERT", "CREATE TABLE" is
    /// itself. Trailing counts are what PostgreSQL appends; they are not part
    /// of the name.
    [[nodiscard]] static QString verbFromTag(QByteArrayView tag);

    /// "INSERT ×4,210 · 84,944 rows", "CREATE TABLE", "UPDATE · 1 row".
    [[nodiscard]] static QString describe(const ScriptLogEntry& entry,
                                          const QLocale& locale = QLocale());

private:
    void push(const ScriptLogEntry& entry);

    std::deque<ScriptLogEntry> m_entries;
    qint64 m_dropped = 0;
};

} // namespace bazashi::core
