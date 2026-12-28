// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

#include "db/api/ResultExport.h"

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace bazashi::ui {

/// Several results written at once, one file each, into a folder: the results
/// of a SQL file's run.
struct ExportBatch {
    /// How many results will be written.
    int results = 0;
    /// How many of them the run cut to their first rows.
    int cut = 0;
    /// Results the run finished and did not keep, which are not written.
    long long notKept = 0;
};

/// What is about to be exported, as far as the dialog needs to know it.
///
/// A struct rather than five constructor arguments, and deliberately not the
/// model itself: the dialog decides a format and a path, and giving it the
/// rows would invite it to touch them.
struct ExportSubject {
    /// Rows the model actually holds. This is what gets written -- not the
    /// relation's row count, which for a browse tab is a whole table.
    int rowsLoaded = 0;
    /// False while the result is still streaming, or after it was cancelled or
    /// failed part-way.
    bool complete = true;
    /// Queued cell edits, which are not in the rows and so not in the file.
    int pendingEdits = 0;
    /// Prefills the SQL table box, already quoted, when the rows came from one
    /// relation. Empty for a query console, where they came from anywhere.
    QString qualifiedTable;
    /// Suggested file name, without an extension.
    QString baseName;

    /// The result's columns, in order, so the user can pick from them.
    QStringList columnNames;
    /// The relation's total row count, or -1 when it is not a relation or the
    /// count has not come back yet.
    long long totalRows = -1;
    /// The rows are the first part of a longer result: a SQL file's run keeps
    /// only the first rows of each SELECT, and the rest never reached us.
    bool cutToFirstRows = false;

    /// Set for several results at once. The dialog then asks for a folder
    /// rather than a file, offers only the formats that suit any result, and
    /// leaves out the choice of rows and columns, which are one result's.
    /// `baseName` is what every file name starts with.
    std::optional<ExportBatch> batch = std::nullopt;
};

/// Choosing a format and a destination for a result.
///
/// Everything it needs to say about what will be written is said before the
/// user picks a file, not in an error afterwards: how many rows there are,
/// whether the result finished, and whether unsaved edits are being left out.
class ExportDialog : public QDialog {
    Q_OBJECT

public:
    /// Which button closed the dialog. Both accept it; the caller reads this
    /// afterwards to know whether to write a file or fill the clipboard.
    enum class Action : std::uint8_t {
        /// Write the file, or the folder of files, the dialog names.
        Export,
        /// Put exactly what Export would write on the clipboard instead. Only
        /// the loaded rows: the whole table is a file's job. For a batch,
        /// every result, one after another.
        Copy,
    };

    explicit ExportDialog(ExportSubject subject, QWidget* parent = nullptr);

    /// Export unless the dialog was closed with Copy.
    [[nodiscard]] Action action() const { return m_action; }

    [[nodiscard]] db::ExportOptions options() const;
    /// The file to write -- or, for a batch, the folder to write into.
    [[nodiscard]] QString filePath() const;
    /// True when the user asked for the whole relation rather than the rows
    /// the grid is holding. Only offered when there is a relation to re-read.
    [[nodiscard]] bool exportsWholeTable() const;

    /// For tests, which have no file chooser to click through.
    void setFilePath(const QString& path);
    void setFormat(db::ExportFormat format);

    /// What the dialog is telling the user about the rows it is about to
    /// write. Read by tests, because a warning that is only a pixel is a
    /// warning nothing can check.
    [[nodiscard]] QString summaryText() const;

    void applyTheme();

private:
    void addFormats();
    void formatChanged();
    void validate();
    [[nodiscard]] QStringList batchNotes(const ExportBatch& batch) const;
    void browse();
    [[nodiscard]] db::ExportFormat currentFormat() const;

    ExportSubject m_subject;
    QComboBox* m_format = nullptr;
    QComboBox* m_delimiter = nullptr;
    QCheckBox* m_header = nullptr;
    QCheckBox* m_guardFormulas = nullptr;
    QLineEdit* m_table = nullptr;
    QComboBox* m_rows = nullptr;
    QListWidget* m_columns = nullptr;
    QFormLayout* m_form = nullptr;
    QLineEdit* m_path = nullptr;
    QLabel* m_summary = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
    QPushButton* m_copy = nullptr;
    Action m_action = Action::Export;
};

} // namespace bazashi::ui
