// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/HistoryDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/Settings.h"
#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {

HistoryDialog::HistoryDialog(app::WorkspaceStore& workspace,
                             app::Settings& settings,
                             QWidget* parent)
    : QDialog(parent),
      m_workspace(workspace),
      m_settings(settings) {
    setWindowTitle(tr("History"));

    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter…"));
    m_filter->setClearButtonEnabled(true);
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString&) { rebuild(); });

    m_list = new QTreeWidget(this);
    m_list->setColumnCount(3);
    m_list->setHeaderLabels({tr("Statement"), tr("Connection"), tr("When")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);

    auto* keep = new QCheckBox(tr("Keep a history of statements"), this);
    keep->setChecked(m_settings.keepHistory());
    keep->setToolTip(tr("Passwords in known forms are removed before anything is written, but "
                        "no such filter is complete. Turning this off is a supported answer."));
    connect(keep, &QCheckBox::toggled, this, [this](bool on) { m_settings.setKeepHistory(on); });

    // Said in the dialog, not only in the docs. Someone deciding whether to
    // leave this on needs the caveat in front of them.
    m_note = new QLabel(tr("Known password forms are removed before a statement is written. "
                           "No redaction is complete — clear the history if a secret reached it "
                           "another way."),
                        this);
    m_note->setWordWrap(true);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);

    QPushButton* use = buttons->addButton(tr("Open in a console"), QDialogButtonBox::AcceptRole);
    use->setProperty("primary", true);
    use->setEnabled(false);

    QPushButton* clear = buttons->addButton(tr("Clear history"), QDialogButtonBox::DestructiveRole);
    clear->setAutoDefault(false);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(use, &QPushButton::clicked, this, [this] {
        if (const QTreeWidgetItem* item = m_list->currentItem()) {
            m_chosen = item->data(0, Qt::UserRole).toString();
            accept();
        }
    });
    connect(clear, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this,
                                  tr("Clear history?"),
                                  tr("Every recorded statement is deleted. There is no undo."),
                                  QMessageBox::Yes | QMessageBox::No,
                                  QMessageBox::No) != QMessageBox::Yes) {
            return;
        }
        if (!m_workspace.clearHistory()) {
            QMessageBox::warning(
                this,
                tr("History not fully cleared"),
                tr("Some of it may still be on disk: %1.").arg(m_workspace.clearHistoryError()));
        }
        rebuild();
    });
    connect(m_list, &QTreeWidget::currentItemChanged, this, [use](QTreeWidgetItem* item) {
        use->setEnabled(item != nullptr);
    });
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        m_chosen = item->data(0, Qt::UserRole).toString();
        accept();
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);
    layout->addWidget(m_filter);
    layout->addWidget(m_list, 1);
    layout->addWidget(keep);
    layout->addWidget(m_note);
    layout->addWidget(buttons);

    rebuild();
    resize(760, 520);
}

void HistoryDialog::rebuild() {
    m_list->clear();

    const QString filter = m_filter->text().trimmed();
    for (const app::HistoryEntry& entry : m_workspace.history()) {
        if (!filter.isEmpty() && !entry.statement.contains(filter, Qt::CaseInsensitive)) {
            continue;
        }
        auto* item = new QTreeWidgetItem(m_list);
        // One line in the list, the whole thing in the tooltip and on accept:
        // a statement that wraps over six rows makes the list unreadable.
        item->setText(0, entry.statement.simplified());
        item->setToolTip(0, escapeForTooltip(entry.statement));
        item->setData(0, Qt::UserRole, entry.statement);
        item->setText(1, entry.connectionName);
        item->setText(2, entry.ranAt);
        if (!entry.succeeded) {
            item->setForeground(0, ThemeManager::shared().palette().error);
        }
    }
    m_list->resizeColumnToContents(1);
    m_list->resizeColumnToContents(2);
}

QStringList HistoryDialog::rowsForTesting() const {
    QStringList rows;
    for (int index = 0; index < m_list->topLevelItemCount(); ++index) {
        rows.append(m_list->topLevelItem(index)->text(0));
    }
    return rows;
}

} // namespace bazashi::ui
