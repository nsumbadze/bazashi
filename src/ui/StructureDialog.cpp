// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/StructureDialog.h"

#include <QClipboard>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <utility>

#include "app/Connection.h"
#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

QTreeWidgetItem* section(QTreeWidget* tree, const QString& title) {
    auto* item = new QTreeWidgetItem(tree);
    item->setFirstColumnSpanned(true);
    item->setText(0, title);
    QFont bold = item->font(0);
    bold.setBold(true);
    item->setFont(0, bold);
    return item;
}

} // namespace

StructureDialog::StructureDialog(app::Connection& connection,
                                 QString schema,
                                 QString relation,
                                 QWidget* parent)
    : QDialog(parent),
      m_connection(connection),
      m_schema(std::move(schema)),
      m_relation(std::move(relation)) {
    setWindowTitle(tr("%1.%2").arg(m_schema, m_relation));

    m_tree = new QTreeWidget(this);
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("Name"), tr("Kind"), tr("Definition")});
    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::Stretch);

    m_status = new QLabel(tr("Reading…"), this);
    makePlain(m_status);
    m_status->setWordWrap(true);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    // Not marked primary: the dialog exists to be read, and this is one thing
    // that can be done from it.
    m_copyDdl = buttons->addButton(tr("Copy DDL"), QDialogButtonBox::ActionRole);
    m_copyDdl->setAutoDefault(false);
    m_copyDdl->setEnabled(false);
    m_copyDdl->setToolTip(tr("Reading the definition\u2026"));
    connect(m_copyDdl, &QPushButton::clicked, this, &StructureDialog::copyDdl);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    layout->addWidget(m_tree, 1);
    layout->addWidget(m_status);
    layout->addWidget(buttons);

    connect(&m_connection, &app::Connection::rowsChunk, this, &StructureDialog::onRowsChunk);
    connect(
        &m_connection, &app::Connection::resultFinished, this, &StructureDialog::onResultFinished);

    // Three queries on the metadata session, so none of them queues behind a
    // user statement. They come back in any order; the view is built when the
    // last one lands.
    m_columnExecution = m_connection.requestColumns(m_schema, m_relation);
    m_indexExecution = m_connection.requestIndexes(m_schema, m_relation);
    m_constraintExecution = m_connection.requestConstraints(m_schema, m_relation);
    m_outstanding = 3;
    // The script has a statement of its own -- one snapshot of the catalog --
    // and does not hold up the view.
    m_definitionExecution = m_connection.requestTableDefinition(m_schema, m_relation);

    resize(720, 520);
}

void StructureDialog::onRowsChunk(quint64 executionId, const db::ResultChunkPtr& chunk) {
    if (executionId == m_columnExecution || executionId == m_indexExecution ||
        executionId == m_constraintExecution || executionId == m_definitionExecution) {
        m_chunks[executionId].append(chunk);
    }
}

void StructureDialog::onResultFinished(quint64 executionId, const db::CommandSummary& summary) {
    if (executionId == m_definitionExecution) {
        const QList<db::ResultChunkPtr> chunks = m_chunks.take(executionId);
        // A failed read is an error, never a script from what did arrive.
        m_ddl = summary.error.isError()
                    ? core::sql::DdlScript{.text = {}, .problem = summary.error.message()}
                    : app::parseTableDdl(chunks);
        m_copyDdl->setEnabled(m_ddl.isUsable());
        m_copyDdl->setToolTip(m_ddl.isUsable()
                                  ? tr("Copy a CREATE script for %1.%2").arg(m_schema, m_relation)
                                  : escapeForTooltip(m_ddl.problem));
        m_note = m_ddl.isUsable() ? QString() : tr("No DDL: %1").arg(m_ddl.problem);
        updateStatus();
        return;
    }
    if (executionId != m_columnExecution && executionId != m_indexExecution &&
        executionId != m_constraintExecution) {
        return;
    }

    const QList<db::ResultChunkPtr> chunks = m_chunks.take(executionId);
    if (!summary.error.isError()) {
        if (executionId == m_columnExecution) {
            m_columns = app::parseColumns(chunks);
        } else {
            // Both of the others are name/kind/definition, in that order.
            QList<QStringList>& into = executionId == m_indexExecution ? m_indexes : m_constraints;
            for (const db::ResultChunkPtr& chunk : chunks) {
                for (int row = 0; row < chunk->rowCount(); ++row) {
                    if (executionId == m_indexExecution) {
                        const bool primary = chunk->value(row, 2).text == QStringLiteral("t");
                        const bool unique = chunk->value(row, 1).text == QStringLiteral("t");
                        QString kind = tr("index");
                        if (primary) {
                            kind = tr("primary key");
                        } else if (unique) {
                            kind = tr("unique");
                        }
                        into.append({chunk->value(row, 0).text, kind, chunk->value(row, 3).text});
                    } else {
                        into.append({chunk->value(row, 0).text,
                                     chunk->value(row, 1).text,
                                     chunk->value(row, 2).text});
                    }
                }
            }
        }
    }

    if (--m_outstanding == 0) {
        rebuild();
    }
}

void StructureDialog::rebuild() {
    m_tree->clear();

    QTreeWidgetItem* columns = section(m_tree, tr("Columns (%1)").arg(m_columns.size()));
    for (const app::ColumnInfo& column : m_columns) {
        auto* item = new QTreeWidgetItem(columns);
        item->setText(0, column.name);
        item->setText(1, column.type);
        QStringList notes;
        if (column.isPrimaryKey) {
            notes.append(tr("primary key"));
        }
        // Said the way the server says it: NOT NULL is the constraint, and
        // "nullable" would be a different sentence from the one in the DDL.
        if (column.notNull) {
            notes.append(tr("not null"));
        }
        item->setText(2, notes.join(QStringLiteral(", ")));
    }

    QTreeWidgetItem* indexes = section(m_tree, tr("Indexes (%1)").arg(m_indexes.size()));
    for (const QStringList& row : m_indexes) {
        auto* item = new QTreeWidgetItem(indexes);
        item->setText(0, row.value(0));
        item->setText(1, row.value(1));
        item->setText(2, row.value(2));
        item->setToolTip(2, escapeForTooltip(row.value(2)));
    }

    QTreeWidgetItem* constraints =
        section(m_tree, tr("Constraints (%1)").arg(m_constraints.size()));
    for (const QStringList& row : m_constraints) {
        auto* item = new QTreeWidgetItem(constraints);
        item->setText(0, row.value(0));
        item->setText(1, row.value(1));
        item->setText(2, row.value(2));
    }

    m_tree->expandAll();
    m_tree->resizeColumnToContents(0);
    m_tree->resizeColumnToContents(1);

    m_built = true;
    updateStatus();
}

void StructureDialog::updateStatus() {
    if (!m_built) {
        return;
    }
    // The server's text, so plain: m_status went through makePlain, and the
    // problem can quote an error message.
    const QString text = m_columns.isEmpty()
                             ? tr("Nothing came back — the relation may have been dropped.")
                             : m_note;
    m_status->setText(text);
    m_status->setVisible(!text.isEmpty());
}

QString StructureDialog::copiedMessage(const QString& schema, const QString& relation) {
    return tr("Copied DDL for %1.%2").arg(schema, relation);
}

void StructureDialog::copyDdl() {
    if (!m_ddl.isUsable()) {
        return;
    }
    QGuiApplication::clipboard()->setText(m_ddl.text);
    m_note = copiedMessage(m_schema, m_relation);
    updateStatus();
}

QString StructureDialog::statusText() const {
    return m_status->isHidden() ? QString() : m_status->text();
}

QStringList StructureDialog::rowsForTesting() const {
    QStringList rows;
    for (int index = 0; index < m_tree->topLevelItemCount(); ++index) {
        const QTreeWidgetItem* heading = m_tree->topLevelItem(index);
        for (int child = 0; child < heading->childCount(); ++child) {
            const QTreeWidgetItem* row = heading->child(child);
            rows.append(QStringLiteral("%1 | %2 | %3")
                            .arg(heading->text(0).section(QLatin1Char(' '), 0, 0),
                                 row->text(0),
                                 row->text(1)));
        }
    }
    return rows;
}

QStringList StructureDialog::sectionsForTesting() const {
    QStringList sections;
    for (int index = 0; index < m_tree->topLevelItemCount(); ++index) {
        sections.append(m_tree->topLevelItem(index)->text(0));
    }
    return sections;
}

} // namespace bazashi::ui
