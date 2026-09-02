// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Sidebar.h"

#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QShortcut>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include "app/CommandRegistry.h"
#include "core/Fuzzy.h"
#include "ui/EmptyState.h"
#include "ui/SchemaTreeDelegate.h"
#include "ui/Theme.h"

namespace bazashi::ui {

Sidebar::Sidebar(app::CommandRegistry& commands, QWidget* parent)
    : QWidget(parent),
      m_commands(commands) {
    setObjectName(QStringLiteral("sidebarPanel"));
    setMinimumWidth(220);

    m_tree = new QTreeView(this);
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setExpandsOnDoubleClick(false);
    m_tree->setIndentation(14);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);

    m_model = new SchemaTreeModel(this);
    m_tree->setModel(m_model);
    m_tree->setItemDelegate(new SchemaTreeDelegate(m_tree));

    connect(m_tree, &QTreeView::customContextMenuRequested, this, &Sidebar::menuRequested);
    connect(m_tree->selectionModel(),
            &QItemSelectionModel::currentChanged,
            this,
            [this](const QModelIndex&, const QModelIndex&) { emit selectionChanged(); });
    connect(m_model, &SchemaTreeModel::loadFailed, this, &Sidebar::loadFailed);

    // "?" from the tree, where there is nothing to type into. Not a
    // window-wide shortcut: one on a printable character makes that character
    // impossible to type in the SQL editor.
    auto* help = new QShortcut(QKeySequence(Qt::Key_Question), m_tree);
    help->setContext(Qt::WidgetShortcut);
    connect(help, &QShortcut::activated, this, &Sidebar::helpRequested);

    // Double-clicking a table browses it. That is what a double click on a
    // table means everywhere else, and it is the fastest path to the thing
    // most sessions start with: looking at some rows. It never *executes*
    // without being asked -- opening a tab and running is how clients surprise
    // people on production.
    connect(m_tree, &QTreeView::doubleClicked, this, [this](const QModelIndex& index) {
        const SchemaTreeModel::RelationRef ref = m_model->relationForIndex(index);
        if (!ref.relation.isEmpty()) {
            emit browseRequested(m_model->connectionForIndex(index), ref.schema, ref.relation);
            return;
        }
        const QString sql = m_model->previewStatementFor(index);
        if (sql.isEmpty()) {
            m_tree->setExpanded(index, !m_tree->isExpanded(index));
            return;
        }
        emit consoleRequested(m_model->connectionForIndex(index), sql);
    });

    // Shown instead of an empty tree, which would leave the user with nothing
    // to act on and no hint of what to do next.
    m_empty =
        new EmptyState(tr("No connections"), tr("They will appear here with their schemas."), this);
    m_empty->setCompact(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(buildHeader());
    layout->addWidget(m_tree);
    layout->addWidget(m_empty);
}

QWidget* Sidebar::buildHeader() {
    // A titled panel rather than a bare tree. The label is the only thing
    // saying what the column is for before anything is in it, and the buttons
    // beside it are the things done most often to a connection -- reaching for
    // a right-click menu to reload a schema is a step too many.
    m_title = new QLabel(tr("CONNECTIONS"), this);
    m_title->setObjectName(QStringLiteral("panelTitle"));

    const auto glyph = [](char32_t codePoint, const QString& fallback) {
        return Typography::shared().glyphOr(codePoint, fallback);
    };

    const auto addButton = [this](const QString& id, const QString& text) {
        auto* button = new QToolButton(this);
        button->setObjectName(QStringLiteral("panelButton"));
        button->setText(text);
        button->setAutoRaise(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setProperty("commandId", id);
        if (const app::Command* command = m_commands.find(id)) {
            const QString shortcut =
                QKeySequence::fromString(command->defaultShortcut, QKeySequence::PortableText)
                    .toString(QKeySequence::NativeText);
            button->setToolTip(shortcut.isEmpty()
                                   ? command->title
                                   : QStringLiteral("%1  (%2)").arg(command->title, shortcut));
        }
        connect(button, &QToolButton::clicked, this, [this, id] {
            static_cast<void>(m_commands.invoke(id));
        });
        m_buttons.append(button);
        return button;
    };

    auto* titleRow = new QWidget(this);
    titleRow->setObjectName(QStringLiteral("panelHeader"));
    auto* titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(0, 0, 4, 0);
    titleLayout->setSpacing(0);
    titleLayout->addWidget(m_title);
    titleLayout->addStretch(1);
    titleLayout->addWidget(
        addButton(QStringLiteral("view.filterSidebar"), glyph(U'', QStringLiteral("/"))));
    titleLayout->addWidget(
        addButton(QStringLiteral("connection.refresh"), glyph(U'', QStringLiteral("↻"))));
    titleLayout->addWidget(
        addButton(QStringLiteral("connection.new"), glyph(U'', QStringLiteral("+"))));

    m_filter = new QLineEdit(this);
    m_filter->setObjectName(QStringLiteral("panelFilter"));
    m_filter->setClearButtonEnabled(true);
    // Said plainly: the tree fetches a schema when it is expanded, so there is
    // nothing to search in a branch nobody has opened.
    m_filter->setPlaceholderText(tr("Filter what is loaded…"));
    m_filter->hide();

    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString& text) {
        applyFilter(text);
    });

    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), m_filter);
    escape->setContext(Qt::WidgetShortcut);
    connect(escape, &QShortcut::activated, this, [this] {
        m_filter->clear();
        m_filter->hide();
        m_tree->setFocus();
    });

    // Expanding a schema while a filter is on fetches rows that have never
    // been through it, and they would arrive visible in a tree showing only
    // matches.
    connect(m_model, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex&, int, int) {
        if (!m_filter->text().trimmed().isEmpty()) {
            applyFilter(m_filter->text());
        }
    });

    auto* header = new QWidget(this);
    auto* layout = new QVBoxLayout(header);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(titleRow);
    layout->addWidget(m_filter);
    return header;
}

void Sidebar::focusFilter() {
    m_filter->show();
    m_filter->setFocus();
    m_filter->selectAll();
}

void Sidebar::setHasConnections(bool any) {
    m_tree->setVisible(any);
    m_empty->setVisible(!any);
}

void Sidebar::refreshCommandStates() {
    for (QToolButton* button : m_buttons) {
        button->setEnabled(m_commands.isEnabled(button->property("commandId").toString()));
    }
}

app::Connection* Sidebar::selectedConnection() const {
    return m_model->connectionForIndex(m_tree->currentIndex());
}

SchemaTreeModel::RelationRef Sidebar::selectedRelation() const {
    return m_model->relationForIndex(m_tree->currentIndex());
}

void Sidebar::applyFilter(const QString& query) {
    const QString trimmed = query.trimmed();
    const int rows = m_model->rowCount();
    for (int row = 0; row < rows; ++row) {
        static_cast<void>(filterNode(m_model->index(row, 0), trimmed, false));
    }
}

bool Sidebar::filterNode(const QModelIndex& index, const QString& query, bool ancestorMatched) {
    const QString name = m_model->data(index, Qt::DisplayRole).toString();
    // fuzzyMatches, not fuzzyMatch: this hides rows, it does not order them,
    // and the scoring dynamic program cost a couple of milliseconds per
    // keystroke on a schema with a few hundred tables.
    const bool selfMatches = core::fuzzyMatches(query, name);
    // A node that matched shows everything under it: having found "orders",
    // hiding its columns would answer the search with an empty branch.
    const bool showEverything = ancestorMatched || selfMatches;

    bool descendantMatched = false;
    const int rows = m_model->rowCount(index);
    for (int row = 0; row < rows; ++row) {
        if (filterNode(m_model->index(row, 0, index), query, showEverything)) {
            descendantMatched = true;
        }
    }

    m_tree->setRowHidden(index.row(), index.parent(), !(showEverything || descendantMatched));
    if (!query.isEmpty() && descendantMatched && !selfMatches) {
        // Opened so the match is on screen. A filter that leaves the answer
        // inside a collapsed branch has not found anything the user can see.
        m_tree->expand(index);
    }
    return showEverything || descendantMatched;
}

} // namespace bazashi::ui
