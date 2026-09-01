// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include "db/api/ResultExport.h"

namespace bazashi::ui {

class ResultTableModel;

struct ExportOutcome {
    bool ok = false;
    quint64 rows = 0;
    /// Why it failed. Empty when it did not.
    QString error;
    /// Something worth saying about a file that was written anyway -- so far,
    /// only a failure to restrict its permissions.
    QString warning;
};

/// Streams a model's loaded rows to a file.
///
/// Chunk by chunk, through db::ResultExporter, so a 200 000-row export costs
/// one chunk of memory rather than a second copy of the whole result.
///
/// Written through QSaveFile: a failure halfway leaves the previous file, or
/// no file, but never a truncated one that looks complete. An export you
/// cannot tell apart from a successful one is worse than no export.
///
/// The file is created readable by its owner only. A result set is usually the
/// most confidential thing on the machine, and the default umask on most Linux
/// systems would make it world-readable.
[[nodiscard]] ExportOutcome
exportResult(const ResultTableModel& model, const QString& path, const db::ExportOptions& options);

/// Turns what a user typed in the table box into something PostgreSQL accepts.
///
/// `public.customer` becomes `"public"."customer"`. Text that already contains
/// a quote is passed through untouched, because someone who typed one is
/// spelling out an identifier we would otherwise mangle -- `"my.table"` is one
/// name with a dot in it, not two names.
[[nodiscard]] QString quoteTableIdentifier(const QString& typed);

} // namespace bazashi::ui
