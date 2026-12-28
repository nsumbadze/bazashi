// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ImportDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <utility>

#include "app/Connection.h"
#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

constexpr int kPreviewRows = 12;
/// Sentinel in the source combo: this column is not imported at all.
constexpr int kUnmapped = -1;

QString cellText(const std::optional<QString>& field) {
    // NULL is shown as the word so that an empty cell and a missing value are
    // not the same thing on screen -- which is the distinction the whole
    // import turns on.
    return field.has_value() ? *field : QStringLiteral("NULL");
}

} // namespace

ImportDialog::ImportDialog(app::Connection& connection,
                           QString schema,
                           QString relation,
                           QWidget* parent)
    : QDialog(parent),
      m_connection(connection),
      m_schema(std::move(schema)),
      m_relation(std::move(relation)) {
    setWindowTitle(tr("Import into %1.%2").arg(m_schema, m_relation));

    m_path = new QLineEdit(this);
    m_path->setPlaceholderText(tr("Choose a CSV file"));
    auto* browse = new QPushButton(tr("Browse…"), this);
    browse->setAutoDefault(false);
    connect(browse, &QPushButton::clicked, this, &ImportDialog::browse);

    auto* pathRow = new QWidget(this);
    auto* pathLayout = new QHBoxLayout(pathRow);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(6);
    pathLayout->addWidget(m_path, 1);
    pathLayout->addWidget(browse);

    m_delimiter = new QComboBox(this);
    m_delimiter->addItem(tr("Comma  ,"), QStringLiteral(","));
    m_delimiter->addItem(tr("Tab  \\t"), QStringLiteral("\t"));
    m_delimiter->addItem(tr("Semicolon  ;"), QStringLiteral(";"));
    m_delimiter->addItem(tr("Pipe  |"), QStringLiteral("|"));

    m_header = new QCheckBox(tr("The first line names the columns"), this);
    m_header->setChecked(true);

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(7);
    form->addRow(tr("File"), pathRow);
    form->addRow(tr("Separator"), m_delimiter);
    form->addRow(QString(), m_header);

    m_sample = new QTableWidget(this);
    m_sample->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_sample->setSelectionMode(QAbstractItemView::NoSelection);
    m_sample->verticalHeader()->setVisible(false);
    m_sample->setMaximumHeight(150);
    m_sample->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);

    m_map = new QTableWidget(this);
    m_map->setColumnCount(2);
    m_map->setHorizontalHeaderLabels({tr("Column in %1").arg(m_relation), tr("Field in the file")});
    m_map->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_map->setSelectionMode(QAbstractItemView::NoSelection);
    m_map->verticalHeader()->setVisible(false);
    m_map->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_map->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_map->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 10);

    m_status = new QLabel(tr("Reading the table's columns…"), this);
    makePlain(m_status);
    m_status->setWordWrap(true);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton* run = m_buttons->button(QDialogButtonBox::Ok);
    run->setText(tr("Import"));
    run->setProperty("primary", true);
    run->setDefault(true);
    run->setEnabled(false);
    m_buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    // Everything below the file row lives in one block that is hidden until
    // there is a file. Before, the dialog opened as two large empty boxes
    // labelled "First lines of the file" and "Where each field goes", which
    // says nothing and takes half the screen to say it.
    m_sampleLabel = new QLabel(tr("First lines of the file"), this);
    m_mapLabel = new QLabel(tr("Where each field goes"), this);

    m_details = new QWidget(this);
    auto* detailsLayout = new QVBoxLayout(m_details);
    detailsLayout->setContentsMargins(0, 0, 0, 0);
    detailsLayout->setSpacing(6);
    detailsLayout->addWidget(m_sampleLabel);
    detailsLayout->addWidget(m_sample);
    detailsLayout->addWidget(m_mapLabel);
    detailsLayout->addWidget(m_map, 1);
    m_details->hide();

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(9);
    layout->addLayout(form);
    layout->addWidget(m_details, 1);
    layout->addWidget(m_status);
    layout->addWidget(m_buttons);

    connect(m_path, &QLineEdit::textChanged, this, [this](const QString&) { reload(); });
    connect(m_delimiter, &QComboBox::currentIndexChanged, this, [this](int) { reload(); });
    connect(m_header, &QCheckBox::toggled, this, [this](bool) { reload(); });

    connect(&m_connection, &app::Connection::rowsChunk, this, &ImportDialog::onRowsChunk);
    connect(&m_connection, &app::Connection::resultFinished, this, &ImportDialog::onResultFinished);
    m_execution = m_connection.requestColumns(m_schema, m_relation);

    resize(620, 380);
}

void ImportDialog::onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk) {
    if (id == m_execution) {
        m_chunks.append(chunk);
    }
}

void ImportDialog::onResultFinished(quint64 id, const db::CommandSummary& summary) {
    if (id != m_execution) {
        return;
    }
    m_execution = 0;

    if (summary.error.isError()) {
        // Without the column list there is nothing to map onto, so the dialog
        // says why rather than offering an empty mapping.
        m_status->setText(summary.error.toDisplayString());
        m_chunks.clear();
        return;
    }

    m_columns = app::parseColumns(m_chunks);
    m_chunks.clear();
    rebuildMapping();
    validate();
}

char ImportDialog::delimiter() const {
    const QString chosen = m_delimiter->currentData().toString();
    return chosen.isEmpty() ? ',' : chosen.at(0).toLatin1();
}

void ImportDialog::browse() {
    const QString chosen = QFileDialog::getOpenFileName(
        this, tr("Import"), m_path->text(), tr("CSV files (*.csv *.tsv *.txt);;All files (*)"));
    if (!chosen.isEmpty()) {
        m_path->setText(chosen);
    }
}

void ImportDialog::reload() {
    m_preview = {};
    if (!m_path->text().trimmed().isEmpty()) {
        m_preview = app::previewCsv(
            m_path->text().trimmed(), delimiter(), m_header->isChecked(), kPreviewRows);
    }

    m_sample->clear();
    m_sample->setColumnCount(m_preview.width);
    m_sample->setRowCount(static_cast<int>(m_preview.rows.size()));
    if (m_preview.header.isEmpty()) {
        QStringList numbered;
        for (int index = 0; index < m_preview.width; ++index) {
            numbered.append(tr("Field %1").arg(index + 1));
        }
        m_sample->setHorizontalHeaderLabels(numbered);
    } else {
        m_sample->setHorizontalHeaderLabels(m_preview.header);
    }

    for (int row = 0; row < m_preview.rows.size(); ++row) {
        const core::CsvRow& record = m_preview.rows.at(row);
        for (int column = 0; column < m_preview.width; ++column) {
            const QString text =
                column < record.fields.size() ? cellText(record.fields.at(column)) : QString();
            m_sample->setItem(row, column, new QTableWidgetItem(text));
        }
    }

    // Shown only when there is something to show. An empty preview under a
    // heading is worse than no preview: it reads as a file that imported to
    // nothing.
    m_details->setVisible(!m_path->text().trimmed().isEmpty() && m_preview.error.isEmpty());

    rebuildMapping();
    validate();
    adjustSize();
}

void ImportDialog::rebuildMapping() {
    m_map->setRowCount(static_cast<int>(m_columns.size()));

    for (int row = 0; row < m_columns.size(); ++row) {
        const app::ColumnInfo& column = m_columns.at(row);
        auto* name = new QTableWidgetItem(column.isPrimaryKey ? tr("%1  (key)").arg(column.name)
                                                              : column.name);
        name->setToolTip(escapeForTooltip(column.type));
        m_map->setItem(row, 0, name);

        auto* choice = new QComboBox(m_map);
        choice->addItem(tr("— not imported —"), kUnmapped);
        for (int field = 0; field < m_preview.width; ++field) {
            const QString label = field < m_preview.header.size() ? m_preview.header.at(field)
                                                                  : tr("Field %1").arg(field + 1);
            choice->addItem(label, field);
        }

        // Matched by name when the file has a header, which is right almost
        // every time and visible when it is not. Position would be right only
        // for files this application wrote.
        int selected = 0;
        for (int field = 0; field < m_preview.header.size(); ++field) {
            if (m_preview.header.at(field).compare(column.name, Qt::CaseInsensitive) == 0) {
                selected = field + 1;
                break;
            }
        }
        choice->setCurrentIndex(selected);
        connect(choice, &QComboBox::currentIndexChanged, this, [this](int) { validate(); });
        m_map->setCellWidget(row, 1, choice);
    }
}

QList<int> ImportDialog::mapping() const {
    QList<int> fields;
    fields.reserve(m_map->rowCount());
    for (int row = 0; row < m_map->rowCount(); ++row) {
        auto* choice = qobject_cast<QComboBox*>(m_map->cellWidget(row, 1));
        fields.append(choice == nullptr ? kUnmapped : choice->currentData().toInt());
    }
    return fields;
}

void ImportDialog::validate() {
    QStringList notes;
    bool ready = true;

    if (!m_preview.error.isEmpty()) {
        notes.append(m_preview.error);
        ready = false;
    } else if (m_path->text().trimmed().isEmpty()) {
        notes.append(tr("Choose a file to import."));
        ready = false;
    }

    const QList<int> fields = mapping();
    QList<int> used;
    int mapped = 0;
    for (int field : fields) {
        if (field == kUnmapped) {
            continue;
        }
        ++mapped;
        if (used.contains(field)) {
            // PostgreSQL would reject the INSERT too, but late and with a
            // message about the table rather than about the mapping.
            notes.append(tr("A field is mapped to two columns."));
            ready = false;
            break;
        }
        used.append(field);
    }

    if (ready && mapped == 0) {
        notes.append(tr("Map at least one column."));
        ready = false;
    }

    // Said before the import rather than after it fails: a NOT NULL column
    // with nothing feeding it rejects every row, and the error the server
    // returns names the constraint rather than the mapping that caused it.
    if (ready) {
        QStringList missing;
        for (int row = 0; row < m_columns.size() && row < fields.size(); ++row) {
            const app::ColumnInfo& column = m_columns.at(row);
            if (column.notNull && fields.at(row) == kUnmapped) {
                missing.append(column.name);
            }
        }
        if (!missing.isEmpty()) {
            notes.append(tr("%1 cannot be empty and has no field. The server may fill it with a "
                            "default, or reject every row.")
                             .arg(missing.join(QStringLiteral(", "))));
        }
        notes.append(tr("Every row or none: a bad line rolls the whole import back."));
    }

    m_status->setText(notes.join(QLatin1Char(' ')));
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(ready);
}

db::ImportTarget ImportDialog::target() const {
    db::ImportTarget target;
    target.schema = m_schema;
    target.relation = m_relation;
    const QList<int> fields = mapping();
    for (int row = 0; row < m_columns.size() && row < fields.size(); ++row) {
        if (fields.at(row) != kUnmapped) {
            target.columns.append(m_columns.at(row).name);
        }
    }
    return target;
}

std::shared_ptr<db::ImportSource> ImportDialog::buildSource() const {
    auto file = std::make_unique<QFile>(m_path->text().trimmed());
    if (!file->open(QIODevice::ReadOnly)) {
        return nullptr;
    }

    QList<int> sources;
    for (int field : mapping()) {
        if (field != kUnmapped) {
            sources.append(field);
        }
    }

    return std::make_shared<app::CsvImportSource>(
        std::move(file), delimiter(), m_header->isChecked(), sources);
}

void ImportDialog::setFilePath(const QString& path) {
    m_path->setText(path);
}

QString ImportDialog::filePath() const {
    return m_path->text().trimmed();
}

QString ImportDialog::summaryText() const {
    return m_status->text();
}

} // namespace bazashi::ui
