// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QModelIndexList>
#include <QObject>
#include <QSaveFile>
#include <QString>

#include <memory>

#include "db/api/ResultExport.h"

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

class ResultTableModel;

struct ExportOutcome {
    bool ok = false;
    quint64 rows = 0;
    /// Why it failed. Empty when it did not.
    QString error;
};

/// Streams a model's loaded rows to a file.
///
/// Chunk by chunk, through db::ResultExporter, so a 200 000-row export costs
/// one chunk of memory rather than a second copy of the whole result. Pretty
/// holds the model's chunk pointers until it has measured every row, which for
/// rows the grid already holds costs nothing more.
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

/// Uses an unopened file supplied by the caller. Atomic replacement and
/// owner-only permissions are enforced before any result bytes are written.
[[nodiscard]] ExportOutcome
exportResult(const ResultTableModel& model, QSaveFile& file, const db::ExportOptions& options);

/// What exportResultToText() produced.
struct TextExport {
    bool ok = false;
    quint64 rows = 0;
    /// The export, decoded from UTF-8. Empty when it failed.
    QString text;
    /// Why it failed. Empty when it did not.
    QString error;
};

/// The text exportResult() would write to a file, for the clipboard.
///
/// The same db::ResultExporter writing into a buffer, so a copy and a file
/// written with the same options hold the same characters -- including
/// Pretty's row cap, which is the exporter's and so applies here too.
[[nodiscard]] TextExport exportResultToText(const ResultTableModel& model,
                                            const db::ExportOptions& options);

/// Writes a result to a file as it arrives from the server.
///
/// The other exportResult() writes the rows the grid is holding, which for a
/// browse tab is one page. This one drives a statement of its own and writes
/// each chunk as it lands, releasing it after writing. Queued chunks still
/// count against the sessions' shared memory budget.
///
/// Owns the file until the result finishes. It deletes itself when the export
/// ends, so a caller that starts one and walks away leaks nothing.
class StreamingExport : public QObject {
    Q_OBJECT

public:
    StreamingExport(app::Connection& connection,
                    quint64 executionId,
                    const QString& path,
                    db::ExportOptions options,
                    QObject* parent = nullptr);

    /// Takes ownership of a non-null, unopened file. The path overload uses
    /// this same route, including its permission and atomic-write checks.
    StreamingExport(app::Connection& connection,
                    quint64 executionId,
                    std::unique_ptr<QSaveFile> file,
                    db::ExportOptions options,
                    QObject* parent = nullptr);

signals:
    void progress(quint64 rows);
    void finished(quint64 rows, QString path);
    void failed(QString message);

private:
    void onStarted(quint64 executionId, const QList<db::ColumnMeta>& columns);
    void onChunk(quint64 executionId, const db::ResultChunkPtr& chunk);
    void onFinished(quint64 executionId, const db::CommandSummary& summary);
    void fail(const QString& message);

    quint64 m_executionId;
    QString m_path;
    db::ExportOptions m_options;
    std::unique_ptr<QSaveFile> m_file;
    std::unique_ptr<db::ResultExporter> m_exporter;
    bool m_done = false;
};

/// The limits a whole-table read for this export runs under.
///
/// Every format but Pretty writes each chunk and lets it go, so the read has
/// no cumulative limit. Pretty keeps every chunk until the last row: its read
/// stops one row past what Pretty will hold -- enough for the exporter to say
/// so -- and keeps the per-result memory limit an ordinary query has.
[[nodiscard]] db::ResultLimits wholeTableLimits(const db::ExportOptions& options);

/// The selected cells, formatted for the clipboard.
///
/// Adminer's most-used affordance and the one thing a grid is for that no
/// export dialog covers: seeing three rows and wanting them somewhere else,
/// now. Whole rows when whole rows are selected, otherwise exactly the
/// rectangle the user picked.
///
/// `qualifiedTable` empty means tab-separated text; supplied means INSERT statements.
///
/// Tab-separated cells go through db::guardFormula, and a tab or line break
/// inside one is written `\t`, `\n` or `\r` so that it stays one cell. A single
/// cell without its header is not a table and is copied exactly.
[[nodiscard]] QString copySelection(const ResultTableModel& model,
                                    const QModelIndexList& selected,
                                    const QString& qualifiedTable,
                                    bool includeHeader);

/// Turns what a user typed in the table box into something PostgreSQL accepts.
///
/// `public.customer` becomes `"public"."customer"`. Text that already contains
/// a quote is passed through untouched, because someone who typed one is
/// spelling out an identifier we would otherwise mangle -- `"my.table"` is one
/// name with a dot in it, not two names.
[[nodiscard]] QString quoteTableIdentifier(const QString& typed);

} // namespace bazashi::ui
