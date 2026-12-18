// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ExportDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "ui/ExportRunner.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

QString suggestedDirectory() {
    const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    return documents.isEmpty() ? QDir::homePath() : documents;
}

/// Replaces the extension of a path without disturbing anything else the user
/// typed -- switching format should not undo a chosen directory or file name.
QString withExtension(const QString& path, const char* extension) {
    const QFileInfo info(path);
    const QString base = info.completeBaseName();
    if (base.isEmpty()) {
        return path;
    }
    return info.dir().filePath(base + QLatin1Char('.') + QLatin1String(extension));
}

} // namespace

ExportDialog::ExportDialog(ExportSubject subject, QWidget* parent)
    : QDialog(parent),
      m_subject(std::move(subject)) {
    setWindowTitle(tr("Export result"));

    m_format = new QComboBox(this);
    m_format->addItem(tr("CSV"), QVariant::fromValue(static_cast<int>(db::ExportFormat::Csv)));
    m_format->addItem(tr("JSON"), QVariant::fromValue(static_cast<int>(db::ExportFormat::Json)));
    m_format->addItem(tr("SQL INSERT statements"),
                      QVariant::fromValue(static_cast<int>(db::ExportFormat::SqlInsert)));
    m_format->addItem(tr("Pretty (text table)"),
                      QVariant::fromValue(static_cast<int>(db::ExportFormat::Pretty)));

    m_delimiter = new QComboBox(this);
    m_delimiter->addItem(tr("Comma  ,"), QStringLiteral(","));
    m_delimiter->addItem(tr("Tab  \\t"), QStringLiteral("\t"));
    m_delimiter->addItem(tr("Semicolon  ;"), QStringLiteral(";"));
    m_delimiter->addItem(tr("Pipe  |"), QStringLiteral("|"));

    m_header = new QCheckBox(tr("Write the column names as the first line"), this);
    m_header->setChecked(true);

    m_table = new QLineEdit(this);
    m_table->setText(m_subject.qualifiedTable);
    m_table->setPlaceholderText(tr("schema.table"));
    m_table->setToolTip(tr("The table the INSERT statements name. Quoted for you unless you "
                           "quote it yourself."));

    // Which rows. The whole-table option appears only when there is a relation
    // behind the grid: a console result cannot be re-read without running the
    // statement again, which may not be the same statement any more.
    m_rows = new QComboBox(this);
    m_rows->addItem(tr("The %L1 loaded rows").arg(m_subject.rowsLoaded), false);
    if (m_subject.totalRows >= 0) {
        m_rows->addItem(tr("The whole table \u2014 %L1 rows").arg(m_subject.totalRows), true);
    }

    // Which columns. Everything ticked, because that is what almost every
    // export wants; the list is here for the grid showing forty columns when
    // the user needs three.
    m_columns = new QListWidget(this);
    m_columns->setMaximumHeight(140);
    for (const QString& name : m_subject.columnNames) {
        auto* item = new QListWidgetItem(name, m_columns);
        item->setCheckState(Qt::Checked);
    }
    connect(m_columns, &QListWidget::itemChanged, this, [this](QListWidgetItem*) { validate(); });

    m_path = new QLineEdit(this);
    const QString base =
        m_subject.baseName.isEmpty() ? QStringLiteral("result") : m_subject.baseName;
    m_path->setText(QDir(suggestedDirectory()).filePath(base + QStringLiteral(".csv")));

    auto* browse = new QPushButton(tr("Browse…"), this);
    browse->setAutoDefault(false);
    connect(browse, &QPushButton::clicked, this, &ExportDialog::browse);

    auto* pathRow = new QWidget(this);
    auto* pathLayout = new QHBoxLayout(pathRow);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(6);
    pathLayout->addWidget(m_path, 1);
    pathLayout->addWidget(browse);

    m_summary = new QLabel(this);
    m_summary->setWordWrap(true);

    m_form = new QFormLayout;
    m_form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_form->setHorizontalSpacing(12);
    m_form->setVerticalSpacing(7);
    m_form->addRow(tr("Rows"), m_rows);
    m_form->addRow(tr("Columns"), m_columns);
    m_form->addRow(tr("Format"), m_format);
    m_form->addRow(tr("Separator"), m_delimiter);
    m_form->addRow(tr("Table"), m_table);
    m_form->addRow(QString(), m_header);
    m_form->addRow(tr("File"), pathRow);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    QPushButton* run = m_buttons->button(QDialogButtonBox::Save);
    run->setText(tr("Export"));
    run->setProperty("primary", true);
    run->setDefault(true);
    m_buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 12);
    layout->setSpacing(10);
    layout->addLayout(m_form);
    layout->addWidget(m_summary);
    layout->addStretch(1);
    layout->addWidget(m_buttons);

    connect(m_format, &QComboBox::currentIndexChanged, this, [this](int) { formatChanged(); });
    connect(m_rows, &QComboBox::currentIndexChanged, this, [this](int) { validate(); });
    connect(m_path, &QLineEdit::textChanged, this, &ExportDialog::validate);
    connect(m_table, &QLineEdit::textChanged, this, &ExportDialog::validate);

    formatChanged();
    applyTheme();
    resize(520, sizeHint().height());
}

db::ExportFormat ExportDialog::currentFormat() const {
    return static_cast<db::ExportFormat>(m_format->currentData().toInt());
}

void ExportDialog::formatChanged() {
    const db::ExportFormat format = currentFormat();
    m_form->setRowVisible(m_delimiter, format == db::ExportFormat::Csv);
    m_form->setRowVisible(m_header, format == db::ExportFormat::Csv);
    m_form->setRowVisible(m_table, format == db::ExportFormat::SqlInsert);

    m_path->setText(withExtension(m_path->text(), db::fileExtension(format)));
    validate();
}

void ExportDialog::validate() {
    // Everything the user should know before choosing, in one place. Saying
    // "only 500 rows were written" afterwards is not a warning, it is a report
    // of something that already went wrong.
    QStringList notes;
    const bool whole = m_rows->currentData().toBool();
    if (whole) {
        notes.append(tr("The table is read again from the server, so the file holds every row "
                        "rather than the page on screen."));
    } else {
        notes.append(tr("%1 loaded rows will be written.")
                         .arg(QLocale().toString(static_cast<qlonglong>(m_subject.rowsLoaded))));
    }
    if (!m_subject.complete && !whole) {
        notes.append(tr("The result did not finish loading, so this is a part of it."));
    }
    if (m_subject.cutToFirstRows) {
        notes.append(tr("The run kept only the first %1 rows of this result, so the rows after "
                        "them are not in the file.")
                         .arg(QLocale().toString(static_cast<qlonglong>(m_subject.rowsLoaded))));
    }
    if (m_subject.pendingEdits > 0) {
        notes.append(tr("%n unsaved edit(s) are not included — they are not in the database yet.",
                        nullptr,
                        m_subject.pendingEdits));
    }
    // Pretty holds every row before it writes the first line, so it has a
    // ceiling. Said here, with the number, rather than after the user has
    // waited for a whole table to come back from the server.
    const bool pretty = currentFormat() == db::ExportFormat::Pretty;
    const long long rowsToWrite = whole ? m_subject.totalRows : m_subject.rowsLoaded;
    const bool tooLargeForPretty =
        pretty && rowsToWrite > static_cast<long long>(db::ResultExporter::kPrettyMaxRows);
    if (tooLargeForPretty) {
        notes.append(tr("That is too many rows for Pretty, which stops at %1. Use CSV for a "
                        "result this size.")
                         .arg(QLocale().toString(
                             static_cast<qulonglong>(db::ResultExporter::kPrettyMaxRows))));
    } else if (pretty) {
        notes.append(tr("Pretty is for reading: NULL is written as <null>, and the file is not "
                        "meant to be imported back."));
    }
    int ticked = 0;
    for (int row = 0; row < m_columns->count(); ++row) {
        ticked += m_columns->item(row)->checkState() == Qt::Checked ? 1 : 0;
    }
    if (ticked == 0 && m_columns->count() > 0) {
        notes.append(tr("Tick at least one column."));
    }

    notes.append(tr("The file is created readable by you only."));
    m_summary->setText(notes.join(QLatin1Char(' ')));

    const bool needsTable = currentFormat() == db::ExportFormat::SqlInsert;
    const bool ready = !tooLargeForPretty && !m_path->text().trimmed().isEmpty() &&
                       (ticked > 0 || m_columns->count() == 0) &&
                       (!needsTable || !m_table->text().trimmed().isEmpty());
    m_buttons->button(QDialogButtonBox::Save)->setEnabled(ready);
}

void ExportDialog::browse() {
    const db::ExportFormat format = currentFormat();
    const QString filter = tr("%1 files (*.%2);;All files (*)")
                               .arg(QString::fromLatin1(db::toString(format)),
                                    QString::fromLatin1(db::fileExtension(format)));
    const QString chosen =
        QFileDialog::getSaveFileName(this, tr("Export result"), m_path->text(), filter);
    if (!chosen.isEmpty()) {
        m_path->setText(chosen);
    }
}

bool ExportDialog::exportsWholeTable() const {
    return m_rows->currentData().toBool();
}

db::ExportOptions ExportDialog::options() const {
    db::ExportOptions options;
    for (int row = 0; row < m_columns->count(); ++row) {
        if (m_columns->item(row)->checkState() == Qt::Checked) {
            options.columns.append(row);
        }
    }
    // Every column ticked is the same as no choice at all, and saying so keeps
    // the common case out of the mapping code entirely.
    if (options.columns.size() == m_columns->count()) {
        options.columns.clear();
    }
    options.format = currentFormat();
    const QString delimiter = m_delimiter->currentData().toString();
    options.delimiter = delimiter.isEmpty() ? QLatin1Char(',') : delimiter.at(0);
    options.includeHeader = m_header->isChecked();
    options.qualifiedTable = quoteTableIdentifier(m_table->text());
    return options;
}

QString ExportDialog::filePath() const {
    return m_path->text().trimmed();
}

void ExportDialog::setFilePath(const QString& path) {
    m_path->setText(path);
}

void ExportDialog::setFormat(db::ExportFormat format) {
    const int index = m_format->findData(static_cast<int>(format));
    if (index >= 0) {
        m_format->setCurrentIndex(index);
    }
}

QString ExportDialog::summaryText() const {
    return m_summary->text();
}

void ExportDialog::applyTheme() {
    // The stylesheet reaches every widget on its own; the summary is the one
    // thing here that carries meaning through colour rather than through the
    // ordinary text role.
    const Palette& palette = ThemeManager::shared().palette();
    const QColor colour = m_subject.complete ? palette.muted : palette.warning;
    m_summary->setStyleSheet(QStringLiteral("color: %1;").arg(colour.name()));
}

} // namespace bazashi::ui
