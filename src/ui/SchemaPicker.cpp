// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SchemaPicker.h"

#include <QCheckBox>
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

SchemaPicker::SchemaPicker(app::Connection& connection, QWidget* parent)
    : QDialog(parent),
      m_connection(connection),
      m_ticked(connection.config().visibleSchemas) {
    setWindowTitle(tr("Schemas to show"));

    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter…"));
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString&) { rebuild(); });

    m_list = new QTreeWidget(this);
    m_list->setColumnCount(1);
    m_list->setHeaderLabels({tr("Schema")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);

    connect(m_list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (m_rebuilding || column != 0) {
            return;
        }
        const QString name = item->text(0);
        if (item->checkState(0) == Qt::Checked) {
            if (!m_ticked.contains(name)) {
                m_ticked.append(name);
            }
        } else {
            m_ticked.removeAll(name);
        }
        updateSummary();
    });

    m_showSystem = new QCheckBox(tr("List pg_catalog and information_schema"), this);
    m_showSystem->setChecked(connection.config().showSystemSchemas);
    m_showSystem->setToolTip(tr("The server's own catalogs. Useful when you are reading them, "
                                "and noise the rest of the time."));

    m_status = new QLabel(tr("Reading the server's schemas…"), this);
    m_status->setWordWrap(true);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton* apply = m_buttons->button(QDialogButtonBox::Ok);
    apply->setText(tr("Apply"));
    apply->setProperty("primary", true);
    apply->setDefault(true);
    m_buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);

    QPushButton* all = m_buttons->addButton(tr("Show all"), QDialogButtonBox::ResetRole);
    all->setAutoDefault(false);
    all->setToolTip(tr("Clears the choice, so every schema is listed again."));
    connect(all, &QPushButton::clicked, this, [this] {
        m_ticked.clear();
        rebuild();
    });

    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    layout->addWidget(m_filter);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_showSystem);
    layout->addWidget(m_status);
    layout->addWidget(m_buttons);

    connect(&m_connection, &app::Connection::rowsChunk, this, &SchemaPicker::onRowsChunk);
    connect(&m_connection, &app::Connection::resultFinished, this, &SchemaPicker::onResultFinished);

    m_execution = m_connection.requestAllSchemas();
    resize(460, 440);

    dismissOnOutsideClick(this);
}

void SchemaPicker::onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk) {
    if (id == m_execution) {
        m_chunks.append(chunk);
    }
}

void SchemaPicker::onResultFinished(quint64 id, const db::CommandSummary& summary) {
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

    m_schemas = app::parseSchemas(m_chunks);
    m_chunks.clear();
    rebuild();
}

void SchemaPicker::rebuild() {
    // The guard stops itemChanged() from firing while the ticks are being
    // restored, which would rewrite m_ticked from a partly built list.
    m_rebuilding = true;
    m_list->clear();

    const QString filter = m_filter->text().trimmed();
    for (const app::SchemaInfo& schema : m_schemas) {
        if (!filter.isEmpty() && !schema.name.contains(filter, Qt::CaseInsensitive)) {
            continue;
        }
        auto* item = new QTreeWidgetItem(m_list);
        item->setText(0, schema.name);
        item->setCheckState(0, m_ticked.contains(schema.name) ? Qt::Checked : Qt::Unchecked);
    }
    m_rebuilding = false;
    updateSummary();
}

void SchemaPicker::updateSummary() {
    if (m_execution != 0) {
        return;
    }
    // Said out loud, because an empty set of ticks meaning "all" is the one
    // thing about this dialog a user could reasonably get backwards.
    m_status->setText(
        m_ticked.isEmpty()
            ? tr("Nothing ticked, so every schema is listed.")
            : tr("%n schema(s) will be listed.", nullptr, static_cast<int>(m_ticked.size())));
}

QStringList SchemaPicker::chosen() const {
    return m_ticked;
}

bool SchemaPicker::showSystemSchemas() const {
    return m_showSystem->isChecked();
}

} // namespace bazashi::ui
