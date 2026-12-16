// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QMetaType>
#include <QString>

#include <array>
#include <atomic>
#include <cstddef>
#include <functional>
#include <optional>

#include "core/Error.h"
#include "core/sql/Classifier.h"
#include "core/sql/ScriptSplitter.h"

class QIODevice;

namespace bazashi::core::sql {

inline constexpr std::size_t kStatementKindCount =
    static_cast<std::size_t>(StatementKind::Unknown) + 1;

struct ScriptCheckOptions {
    /// Classify every statement, for the summary a production connection
    /// shows before Commit. Off otherwise: it is most of the pass's cost.
    bool countKinds = false;
    qsizetype chunkBytes = qsizetype{1} << 20;
    ScriptSplitter::Limits limits;
};

/// What reading a whole script found, without running any of it.
struct ScriptCheck {
    /// The first reason the file cannot run, with its line.
    std::optional<ScriptRefusal> refusal;
    /// The file could not be read to its end.
    QString readError;
    bool cancelled = false;

    qint64 statements = 0;
    qint64 bytes = 0;
    /// Statements per StatementKind, when countKinds was set. Advisory, like
    /// the classifier it comes from: it decides what a confirmation says,
    /// never what the server allows.
    std::array<qint64, kStatementKindCount> kinds{};
    /// UPDATE or DELETE without WHERE, counted on their own because they are
    /// the accident a confirmation exists for.
    qint64 unqualifiedWrites = 0;

    [[nodiscard]] bool ok() const noexcept { return !refusal && readError.isEmpty() && !cancelled; }
    [[nodiscard]] qint64 count(StatementKind kind) const noexcept {
        return kinds.at(static_cast<std::size_t>(kind));
    }
};

/// The refusal in words, naming its line, with what to do about it.
[[nodiscard]] Error refusalError(const ScriptRefusal& refusal);

/// Reads `device` to its end through a ScriptSplitter: the refusals a run
/// would hit, found before anything is sent. Memory is one chunk plus the
/// largest statement, whatever the file's size.
///
/// `progress` is called after each chunk with the bytes read so far.
/// `cancel` is polled between chunks.
[[nodiscard]] ScriptCheck checkScript(QIODevice& device,
                                      const ScriptCheckOptions& options = {},
                                      const std::function<void(qint64)>& progress = {},
                                      const std::atomic<bool>* cancel = nullptr);

} // namespace bazashi::core::sql

Q_DECLARE_METATYPE(bazashi::core::sql::ScriptCheck)
