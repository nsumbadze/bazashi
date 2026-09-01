// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QList>
#include <QString>

#include <memory>

#include "app/CsvImportSource.h"
#include "app/SchemaCatalog.h"
#include "db/api/RowImport.h"

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QTableWidget;

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

/// Loading a CSV file into a table.
///
/// The mapping is the whole dialog. A file whose columns happen to be in the
/// table's order imports correctly by accident; every other file needs someone
/// to say which field goes where, and a client that guesses silently writes
/// the address into the name column.
///
/// Nothing is sent until Import: the preview and the mapping are read from the
/// file on this side, so a mistake costs a re-read rather than a rolled-back
/// transaction.
class ImportDialog : public QDialog {
    Q_OBJECT

public:
    ImportDialog(app::Connection& connection,
                 QString schema,
                 QString relation,
                 QWidget* parent = nullptr);

    /// Where the rows go, with only the mapped columns named.
    [[nodiscard]] db::ImportTarget target() const;
    /// A source over the chosen file, ready for Connection::importRows.
    /// Null when the file could not be opened.
    [[nodiscard]] std::shared_ptr<db::ImportSource> buildSource() const;

    /// For tests, which have no file chooser to click through.
    void setFilePath(const QString& path);
    [[nodiscard]] QString filePath() const;
    /// The source field feeding each target column, -1 for "not imported".
    [[nodiscard]] QList<int> mapping() const;
    [[nodiscard]] QString summaryText() const;

private:
    void onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk);
    void onResultFinished(quint64 id, const db::CommandSummary& summary);

    void browse();
    /// Re-reads the top of the file and rebuilds the preview and the mapping.
    void reload();
    void rebuildMapping();
    void validate();
    [[nodiscard]] char delimiter() const;

    app::Connection& m_connection;
    QString m_schema;
    QString m_relation;

    quint64 m_execution = 0;
    QList<db::ResultChunkPtr> m_chunks;
    QList<app::ColumnInfo> m_columns;
    app::CsvPreview m_preview;

    QLineEdit* m_path = nullptr;
    QComboBox* m_delimiter = nullptr;
    QCheckBox* m_header = nullptr;
    QTableWidget* m_sample = nullptr;
    QTableWidget* m_map = nullptr;
    QWidget* m_details = nullptr;
    QLabel* m_sampleLabel = nullptr;
    QLabel* m_mapLabel = nullptr;
    QLabel* m_status = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
};

} // namespace bazashi::ui
