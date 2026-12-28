// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QString>

#include <atomic>
#include <cstdint>
#include <optional>

#include "core/Error.h"

class QIODevice;

namespace bazashi::core::sql {

/// Why a file is not handed to psql.
struct PsqlRefusal {
    enum class Reason : std::uint8_t {
        /// A backslash command. `\!` runs a program, and `\copy`, `\o`, `\i`
        /// and backquotes reach the filesystem, all as the user. Also one of
        /// psql's own variables, whose value it would read as script.
        MetaCommand,
        /// Text whose meaning depends on a setting or on psql's version, so
        /// what psql would do with the rest of the file cannot be known.
        Ambiguous,
        /// Something after `COPY … FROM stdin;` on the same line, which psql
        /// reads only once the data below it has been consumed.
        TextAfterCopy,
        /// psql drops the rest of a line that holds one.
        NulByte,
    };
    Reason reason = Reason::MetaCommand;
    /// 1-based.
    qint64 line = 0;
    /// The command as written, `\!` or `\connect` or `:HOST`; empty for the others.
    QByteArray what;
};

struct PsqlScan {
    std::optional<PsqlRefusal> refusal;
    QString readError;
    bool cancelled = false;

    [[nodiscard]] bool ok() const noexcept { return !refusal && readError.isEmpty() && !cancelled; }
};

/// Reads a SQL file the way psql would, looking for anything psql would act on
/// itself instead of sending to the server.
///
/// Unlike ScriptSplitter this one *is* a boundary: a file it passes is given
/// to a program that runs shell commands on request. So it follows psql's own
/// lexer (psqlscan.l), and wherever two versions of psql, or the two settings
/// of standard_conforming_strings, would read the same bytes differently, it
/// refuses instead of picking one.
///
/// Two commands are let through, in exactly the form pg_dump writes them:
/// `\restrict KEY` and `\unrestrict KEY`. Every plain dump has had them since
/// the August 2025 releases, and all they do is make psql refuse the others.
///
/// Memory is one read buffer, whatever the file's size.
[[nodiscard]] PsqlScan scanForPsqlCommands(QIODevice& device,
                                           const std::atomic<bool>* cancel = nullptr);

/// The refusal in words, naming its line, with what to do about it.
[[nodiscard]] Error refusalError(const PsqlRefusal& refusal);

} // namespace bazashi::core::sql
