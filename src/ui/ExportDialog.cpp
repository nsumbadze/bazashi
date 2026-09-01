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
#include <QLocale>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "ui/ExportRunner.h"
#include "ui/ModalDismiss.h"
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
    connect(m_path, &QLineEdit::textChanged, this, &ExportDialog::validate);
    connect(m_table, &QLineEdit::textChanged, this, &ExportDialog::validate);

    formatChanged();
    applyTheme();
    resize(520, sizeHint().height());

    dismissOnOutsideClick(this);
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
    notes.append(tr("%1 loaded rows will be written.")
                     .arg(QLocale().toString(static_cast<qlonglong>(m_subject.rowsLoaded))));
    if (!m_subject.complete) {
        notes.append(tr("The result did not finish loading, so this is a part of it."));
    }
    if (m_subject.pendingEdits > 0) {
        notes.append(tr("%n unsaved edit(s) are not included — they are not in the database yet.",
                        nullptr,
                        m_subject.pendingEdits));
    }
    notes.append(tr("The file is created readable by you only."));
    m_summary->setText(notes.join(QLatin1Char(' ')));

    const bool needsTable = currentFormat() == db::ExportFormat::SqlInsert;
    const bool ready = !m_path->text().trimmed().isEmpty() &&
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

db::ExportOptions ExportDialog::options() const {
    db::ExportOptions options;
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
