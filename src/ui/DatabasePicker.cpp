// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/DatabasePicker.h"

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/Connection.h"
#include "ui/ModalDismiss.h"
#include "ui/Theme.h"

namespace bazashi::ui {

DatabasePicker::DatabasePicker(app::Connection& connection, QWidget* parent)
    : QDialog(parent),
      m_connection(connection) {
    setWindowTitle(tr("Open databases"));

    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter…"));
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString&) { rebuild(); });

    m_list = new QTreeWidget(this);
    m_list->setColumnCount(3);
    m_list->setHeaderLabels({tr("Database"), tr("Owner"), tr("Size")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);

    m_status = new QLabel(tr("Reading the server's databases…"), this);
    m_status->setWordWrap(true);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Open"));
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    layout->addWidget(m_filter);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_status);
    layout->addWidget(m_buttons);

    connect(&m_connection, &app::Connection::rowsChunk, this, &DatabasePicker::onRowsChunk);
    connect(
        &m_connection, &app::Connection::resultFinished, this, &DatabasePicker::onResultFinished);

    m_execution = m_connection.requestDatabases();
    applyTheme();
    resize(520, 420);

    dismissOnOutsideClick(this);
}

void DatabasePicker::onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk) {
    if (id == m_execution) {
        m_chunks.append(chunk);
    }
}

void DatabasePicker::onResultFinished(quint64 id, const db::CommandSummary& summary) {
    if (id != m_execution) {
        return;
    }
    m_execution = 0;

    if (summary.error.isError()) {
        // The list is the whole dialog, so a failure to read it leaves nothing
        // to choose from and says why rather than showing an empty list.
        m_status->setText(summary.error.toDisplayString());
        m_chunks.clear();
        return;
    }

    m_databases = app::parseDatabases(m_chunks);
    m_chunks.clear();
    rebuild();
}

void DatabasePicker::rebuild() {
    m_list->clear();

    const QString filter = m_filter->text().trimmed();
    const QString current = m_connection.config().database;
    int offered = 0;

    for (const app::DatabaseInfo& database : m_databases) {
        if (!filter.isEmpty() && !database.name.contains(filter, Qt::CaseInsensitive)) {
            continue;
        }

        auto* item = new QTreeWidgetItem(m_list);
        item->setText(0, database.name);
        item->setText(1, database.owner);
        item->setText(2, database.size);
        item->setData(0, Qt::UserRole, database.name);

        if (database.name == current) {
            // Already open. Shown rather than hidden, so the list is the
            // server's databases rather than a list with a hole in it, but not
            // tickable -- opening it again would be a second connection to the
            // same place.
            item->setFlags(Qt::ItemIsEnabled);
            item->setText(0, tr("%1  (already open)").arg(database.name));
            continue;
        }

        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, Qt::Unchecked);
        ++offered;
    }

    m_status->setText(
        m_databases.isEmpty()
            ? tr("No databases you can connect to.")
            : tr("Each database opens as its own connection — PostgreSQL cannot switch "
                 "database on an open one. %n available.",
                 nullptr,
                 offered));
}

QStringList DatabasePicker::chosen() const {
    QStringList names;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        const QTreeWidgetItem* item = m_list->topLevelItem(i);
        if ((item->flags() & Qt::ItemIsUserCheckable) != 0 && item->checkState(0) == Qt::Checked) {
            names.append(item->data(0, Qt::UserRole).toString());
        }
    }
    return names;
}

void DatabasePicker::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();
    const Typography& type = Typography::shared();
    m_status->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
    m_list->setStyleSheet(
        QStringLiteral("QTreeWidget { font-family: \"%1\"; }").arg(type.monoFamily));
}

} // namespace bazashi::ui
