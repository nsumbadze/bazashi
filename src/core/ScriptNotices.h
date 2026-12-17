// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QLocale>
#include <QString>

#include <cstddef>
#include <vector>

namespace bazashi::core {

/// One message the server sent alongside a script's results, with its repeats.
struct ScriptNotice {
    /// As the server names it, untranslated: "NOTICE", "WARNING", "INFO".
    QString severity;
    /// The primary message, flattened to one line and cut at kMaxMessageLength.
    QString message;
    qint64 count = 0;
    /// The file lines of the statements that raised it. 0 when none of them
    /// can be named -- a notice raised at COMMIT has no statement in the file.
    qint64 firstLine = 0;
    qint64 lastLine = 0;
};

/// The notices and warnings of a script run, each distinct message once.
///
/// A migration that drops a thousand tables "IF EXISTS" gets a thousand
/// notices, and one that calls a chatty function per row gets one per row.
/// Unlike the statement log, these are collapsed by message across the whole
/// run, not only when adjacent: they interleave with statements, so adjacency
/// would collapse nothing.
///
/// Bounded twice: a message is cut at kMaxMessageLength, and past kMaxDistinct
/// different messages the new ones are counted but not kept. The first ones
/// are what explains a run; the totals still include every notice.
class ScriptNotices {
public:
    static constexpr std::size_t kMaxDistinct = 1000;
    static constexpr qsizetype kMaxMessageLength = 2000;

    /// Records one notice. `line` is 0 when no statement can be named.
    void append(const QString& severity, const QString& message, qint64 line);

    /// Folds in another record: how the GUI applies the deltas a run sends.
    void merge(const ScriptNotices& delta);

    /// How many of `delta`'s messages merge() would add as new entries.
    [[nodiscard]] std::size_t newEntriesIn(const ScriptNotices& delta) const;

    /// Hands over everything recorded so far and starts empty.
    [[nodiscard]] ScriptNotices take();

    [[nodiscard]] const std::vector<ScriptNotice>& entries() const noexcept { return m_entries; }
    [[nodiscard]] bool isEmpty() const noexcept { return m_total == 0; }
    /// Every notice received, kept or not.
    [[nodiscard]] qint64 total() const noexcept { return m_total; }
    /// Every WARNING received, kept or not.
    [[nodiscard]] qint64 warnings() const noexcept { return m_warnings; }
    /// Notices whose message was not kept because kMaxDistinct were already.
    [[nodiscard]] qint64 dropped() const noexcept { return m_dropped; }

    [[nodiscard]] static bool isWarning(const QString& severity);

    /// "412–9,001 · NOTICE ×3 · table "t" does not exist, skipping".
    [[nodiscard]] static QString describe(const ScriptNotice& notice,
                                          const QLocale& locale = QLocale());

private:
    void add(const ScriptNotice& notice);
    [[nodiscard]] static QString keyOf(const ScriptNotice& notice);

    std::vector<ScriptNotice> m_entries;
    QHash<QString, std::size_t> m_index;
    qint64 m_total = 0;
    qint64 m_warnings = 0;
    qint64 m_dropped = 0;
};

} // namespace bazashi::core
