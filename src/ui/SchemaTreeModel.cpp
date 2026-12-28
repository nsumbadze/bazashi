// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SchemaTreeModel.h"

#include <QBrush>
#include <QFont>
#include <QStringList>

#include <algorithm>
#include <iterator>
#include <utility>

#include "app/Connection.h"
#include "app/SchemaCatalog.h"
#include "ui/ConnectionIcons.h"
#include "ui/PlainText.h"
#include "ui/SchemaTreeDelegate.h"
#include "ui/Theme.h"

namespace bazashi::ui {

SchemaTreeModel::SchemaTreeModel(QObject* parent)
    : QAbstractItemModel(parent),
      m_root(std::make_unique<Node>()) {
    m_root->kind = NodeKind::Root;
    m_root->loaded = true;
}

SchemaTreeModel::~SchemaTreeModel() = default;

SchemaTreeModel::Node* SchemaTreeModel::nodeFor(const QModelIndex& index) const {
    if (!index.isValid()) {
        return m_root.get();
    }
    return static_cast<Node*>(index.internalPointer());
}

QModelIndex SchemaTreeModel::indexFor(Node* node) const {
    if (node == nullptr || node == m_root.get() || node->parent == nullptr) {
        return {};
    }
    const auto& siblings = node->parent->children;
    for (std::size_t row = 0; row < siblings.size(); ++row) {
        if (siblings[row].get() == node) {
            return createIndex(static_cast<int>(row), 0, node);
        }
    }
    return {};
}

QString SchemaTreeModel::serverKeyFor(const app::Connection* connection) {
    const db::ConnectionConfig& config = connection->config();
    return QStringLiteral("%1\x1f%2\x1f%3").arg(config.host).arg(config.port).arg(config.user);
}

SchemaTreeModel::Node* SchemaTreeModel::nodeForConnection(const app::Connection* connection) const {
    for (const std::unique_ptr<Node>& server : m_root->children) {
        for (const std::unique_ptr<Node>& child : server->children) {
            if (child->connection == connection) {
                return child.get();
            }
        }
    }
    return nullptr;
}

void SchemaTreeModel::addConnection(app::Connection* connection) {
    if (connection == nullptr) {
        return;
    }

    // One row per server, with its databases underneath. Opening a second
    // database on the same server used to add another top-level row called
    // "name \u00b7 database", which said nothing about the two being the same
    // machine and pushed the tree wider for no reason.
    const QString key = serverKeyFor(connection);
    Node* server = nullptr;
    for (const std::unique_ptr<Node>& candidate : m_root->children) {
        if (candidate->schemaName == key) {
            server = candidate.get();
            break;
        }
    }

    if (server == nullptr) {
        beginInsertRows(QModelIndex(),
                        static_cast<int>(m_root->children.size()),
                        static_cast<int>(m_root->children.size()));
        auto node = std::make_unique<Node>();
        node->kind = NodeKind::Server;
        node->name = connection->config().name;
        node->detail = connection->config().displayTarget();
        // Borrowed as the key: a server node has no connection of its own, and
        // a second field would be one more thing to keep in step.
        node->schemaName = key;
        node->parent = m_root.get();
        // Its children are the databases, which are already here. Nothing to
        // fetch, so it must not claim otherwise or it would sit with an
        // expander that loads nothing.
        node->loaded = true;
        server = node.get();
        m_root->children.push_back(std::move(node));
        endInsertRows();
    }

    const QModelIndex serverIndex = indexFor(server);
    beginInsertRows(serverIndex,
                    static_cast<int>(server->children.size()),
                    static_cast<int>(server->children.size()));

    auto node = std::make_unique<Node>();
    node->kind = NodeKind::Connection;
    // The database, not the connection name: the name is on the server row
    // above, and repeating it on every child is noise.
    node->name = connection->config().database;
    node->detail = connection->config().displayTarget();
    node->connection = connection;
    node->parent = server;
    server->children.push_back(std::move(node));

    endInsertRows();

    wireConnection(connection);
}

void SchemaTreeModel::removeConnection(app::Connection* connection) {
    for (std::size_t serverRow = 0; serverRow < m_root->children.size(); ++serverRow) {
        Node* server = m_root->children[serverRow].get();
        for (std::size_t row = 0; row < server->children.size(); ++row) {
            if (server->children[row]->connection != connection) {
                continue;
            }
            const QModelIndex serverIndex = indexFor(server);
            forgetPendingUnder(server->children[row].get());
            beginRemoveRows(serverIndex, static_cast<int>(row), static_cast<int>(row));
            server->children.erase(server->children.begin() + static_cast<qsizetype>(row));
            endRemoveRows();

            // The last database on a server takes the server with it. A row
            // for a machine with nothing open under it is a row that does
            // nothing.
            if (server->children.empty()) {
                beginRemoveRows(
                    QModelIndex(), static_cast<int>(serverRow), static_cast<int>(serverRow));
                m_root->children.erase(m_root->children.begin() +
                                       static_cast<qsizetype>(serverRow));
                endRemoveRows();
            }
            return;
        }
    }
}

QStringList SchemaTreeModel::pathOf(const Node* node) {
    QStringList path;
    for (const Node* walk = node; walk != nullptr && walk->kind != NodeKind::Connection;
         walk = walk->parent) {
        path.prepend(walk->name);
    }
    return path;
}

void SchemaTreeModel::collectLoadedPaths(const Node* node, QList<QStringList>& paths) {
    for (const std::unique_ptr<Node>& child : node->children) {
        if (child->loaded) {
            paths.append(pathOf(child.get()));
            collectLoadedPaths(child.get(), paths);
        }
    }
}

void SchemaTreeModel::refreshConnection(app::Connection* connection) {
    Node* node = nodeForConnection(connection);
    if (node != nullptr) {
        // Remembered before the nodes are destroyed: after the clear there is
        // nothing left to ask which branches the user had open, and a refresh
        // that collapses the tree is a refresh that loses their place.
        m_reopening.clear();
        collectLoadedPaths(node, m_reopening);

        const QModelIndex index = indexFor(node);
        if (!node->children.empty()) {
            // Pending loads under these nodes hold raw pointers that are about
            // to dangle. Dropping them first is what keeps a reply arriving
            // mid-refresh from writing into freed nodes.
            forgetPendingUnder(node);
            beginRemoveRows(index, 0, static_cast<int>(node->children.size()) - 1);
            node->children.clear();
            endRemoveRows();
        }
        node->loaded = false;
        node->loading = false;

        // Started here rather than left to the view. The connection node is
        // still expanded, and an expanded node is never asked to fetch again --
        // so without this, Refresh emptied the tree and nothing refilled it
        // until the user collapsed and reopened the branch by hand.
        startLoad(node);
        return;
    }
}

void SchemaTreeModel::wireConnection(app::Connection* connection) {
    // Renaming a connection or changing its icon has to show up here without
    // rebuilding the tree, which would collapse everything the user expanded.
    connect(connection, &app::Connection::configChanged, this, [this, connection] {
        Node* node = nodeForConnection(connection);
        if (node == nullptr) {
            return;
        }
        node->name = connection->config().database;
        node->detail = connection->config().displayTarget();
        const QModelIndex changed = indexFor(node);
        emit dataChanged(changed, changed, {Qt::DisplayRole, Qt::ToolTipRole, Qt::DecorationRole});

        // The server row carries the connection's name, so renaming a
        // connection has to move it up a level too.
        if (Node* server = node->parent; server != nullptr && server->kind == NodeKind::Server) {
            server->name = connection->config().name;
            const QModelIndex serverIndex = indexFor(server);
            emit dataChanged(serverIndex, serverIndex, {Qt::DisplayRole, Qt::ToolTipRole});
        }
    });

    // Opening and closing change what the row says about itself. Without this
    // a reconnect is invisible: the tree keeps showing exactly what it showed
    // before, which reads as nothing having happened.
    const auto repaintRow = [this, connection] {
        if (Node* node = nodeForConnection(connection); node != nullptr) {
            const QModelIndex changed = indexFor(node);
            emit dataChanged(changed, changed, {kDetailRole, Qt::ToolTipRole});
        }
    };
    connect(connection, &app::Connection::opened, this, repaintRow);
    connect(connection, &app::Connection::closed, this, repaintRow);
    connect(connection, &app::Connection::openFailed, this, [repaintRow](const core::Error&) {
        repaintRow();
    });

    connect(connection,
            &app::Connection::rowsChunk,
            this,
            [this](quint64 executionId, const db::ResultChunkPtr& chunk) {
                const auto it = m_pending.find(executionId);
                if (it != m_pending.end()) {
                    it->chunks.append(chunk);
                }
            });

    connect(connection,
            &app::Connection::resultFinished,
            this,
            [this](quint64 executionId, const db::CommandSummary& summary) {
                const auto it = m_pending.find(executionId);
                if (it == m_pending.end()) {
                    return;
                }
                // Copied deliberately: erase() below invalidates the iterator
                // and the value it refers to.
                const PendingLoad load = *it; // NOLINT(performance-unnecessary-copy-initialization)
                m_pending.erase(it);

                if (load.node == nullptr) {
                    return;
                }

                if (summary.error.isError()) {
                    load.node->loading = false;
                    // Left unloaded rather than shown as empty: an empty schema
                    // and a schema we could not read are different facts, and
                    // conflating them makes a permissions problem look like an
                    // empty database.
                    emit loadFailed(load.node->name, summary.error.toDisplayString());
                    return;
                }

                applyLoad(load.node, load.chunks);
            });

    connect(connection, &app::Connection::closed, this, [this, connection] {
        Node* node = nodeForConnection(connection);
        if (node == nullptr) {
            return;
        }
        const QModelIndex index = indexFor(node);
        if (!node->children.empty()) {
            forgetPendingUnder(node);
            beginRemoveRows(index, 0, static_cast<int>(node->children.size()) - 1);
            node->children.clear();
            endRemoveRows();
        }
        node->loaded = false;
        node->loading = false;
    });
}

void SchemaTreeModel::startLoad(Node* node) {
    app::Connection* connection = node->connection;
    // `loaded` is checked here and not only in canFetchMore: fetchMore() is
    // part of the public model API and callers -- Qt's own model tester among
    // them -- may invoke it without asking first. Re-loading a populated node
    // announced an insert while actually replacing its children, which left the
    // view's row count disagreeing with the model's.
    if (connection == nullptr || !connection->isOpen() || node->loading || node->loaded) {
        return;
    }

    // The connection composes the catalog query, not the tree. Engine-specific
    // SQL on this side of the boundary is what a second adapter would have to
    // work around.
    quint64 executionId = 0;
    switch (node->kind) {
    case NodeKind::Server:
        // Its children are the databases, and they are already here.
        return;
    case NodeKind::Connection:
        executionId = connection->requestSchemas();
        break;
    case NodeKind::Schema:
        executionId = connection->requestRelations(node->name);
        break;
    case NodeKind::Relation:
        executionId = connection->requestColumns(node->schemaName, node->name);
        break;
    case NodeKind::Root:
    case NodeKind::Column:
        node->loaded = true;
        return;
    }

    node->loading = true;
    ++m_catalogQueryCount;
    m_pending.insert(executionId, PendingLoad{.node = node, .chunks = {}});
}

void SchemaTreeModel::forgetPendingUnder(Node* node) {
    if (node == nullptr) {
        return;
    }

    // Collect the whole subtree, then drop any pending load aimed at it. The
    // pending map holds raw pointers, so a result arriving after the nodes were
    // destroyed would otherwise write through a dangling one -- which is
    // exactly what happened before this existed.
    std::vector<const Node*> doomed;
    std::vector<const Node*> queue;
    queue.reserve(node->children.size());
    for (const std::unique_ptr<Node>& child : node->children) {
        queue.push_back(child.get());
    }
    while (!queue.empty()) {
        const Node* current = queue.back();
        queue.pop_back();
        doomed.push_back(current);
        for (const std::unique_ptr<Node>& child : current->children) {
            queue.push_back(child.get());
        }
    }

    for (auto it = m_pending.begin(); it != m_pending.end();) {
        const bool aimedAtDoomedNode = std::ranges::find(doomed, it->node) != doomed.end();
        it = aimedAtDoomedNode ? m_pending.erase(it) : std::next(it);
    }
}

void SchemaTreeModel::applyLoad(Node* node, const QList<db::ResultChunkPtr>& chunks) {
    // Marked finished *before* any model signal is emitted.
    //
    // beginInsertRows() emits rowsAboutToBeInserted synchronously, and anything
    // listening -- a view, or Qt's model tester -- may call canFetchMore() from
    // that slot. With the flags still saying "not loaded, not loading", it
    // would start a second load of the same node, whose result then arrived
    // after the children had been replaced.
    node->loaded = true;
    node->loading = false;

    std::vector<std::unique_ptr<Node>> children;

    const auto makeChild = [node]() {
        auto child = std::make_unique<Node>();
        child->parent = node;
        child->connection = node->connection;
        return child;
    };

    switch (node->kind) {
    case NodeKind::Server:
        // Nothing is ever loaded onto a server row.
        break;
    case NodeKind::Connection: {
        const QList<app::SchemaInfo> schemas = app::parseSchemas(chunks);
        // An empty choice means "all of them", which is what a new connection
        // wants. A server with three hundred schemas is one whose tree is
        // unusable until the user narrows it, so the choice travels with the
        // connection rather than being a view setting that resets.
        const QStringList chosen =
            node->connection == nullptr ? QStringList() : node->connection->config().visibleSchemas;

        children.reserve(static_cast<std::size_t>(schemas.size()));
        for (const app::SchemaInfo& schema : schemas) {
            if (!chosen.isEmpty() && !chosen.contains(schema.name)) {
                continue;
            }
            auto child = makeChild();
            child->kind = NodeKind::Schema;
            child->name = schema.name;
            children.push_back(std::move(child));
        }
        break;
    }
    case NodeKind::Schema: {
        const QList<app::RelationInfo> relations = app::parseRelations(chunks, node->name);
        children.reserve(static_cast<std::size_t>(relations.size()));
        for (const app::RelationInfo& relation : relations) {
            auto child = makeChild();
            child->kind = NodeKind::Relation;
            child->approximateRows = relation.approximateRows;
            child->name = relation.name;
            child->schemaName = relation.schema;
            child->relationKind = relation.kind;
            child->detail = relation.kindLabel;
            child->isViewLike = relation.isView();
            children.push_back(std::move(child));
        }
        break;
    }
    case NodeKind::Relation: {
        const QList<app::ColumnInfo> columns = app::parseColumns(chunks);
        children.reserve(static_cast<std::size_t>(columns.size()));
        for (const app::ColumnInfo& column : columns) {
            auto child = makeChild();
            child->kind = NodeKind::Column;
            child->name = column.name;
            child->detail = column.type;
            child->schemaName = node->schemaName;
            child->notNull = column.notNull;
            child->isPrimaryKey = column.isPrimaryKey;
            child->loaded = true;
            children.push_back(std::move(child));
        }
        break;
    }
    case NodeKind::Root:
    case NodeKind::Column:
        break;
    }

    const QModelIndex parentIndex = indexFor(node);

    // Remove before inserting, so this is a correct reset even when the node
    // already had children. Assigning over them while announcing an insert is
    // how a view ends up painting rows that are no longer there.
    if (!node->children.empty()) {
        forgetPendingUnder(node);
        beginRemoveRows(parentIndex, 0, static_cast<int>(node->children.size()) - 1);
        node->children.clear();
        endRemoveRows();
    }

    if (children.empty()) {
        // The node now knows it has nothing under it, which changes whether the
        // expander arrow should be drawn.
        if (parentIndex.isValid()) {
            emit dataChanged(parentIndex, parentIndex);
        }
        return;
    }

    beginInsertRows(parentIndex, 0, static_cast<int>(children.size()) - 1);
    node->children = std::move(children);
    endInsertRows();

    // A refresh remembered which branches were open. Now that this level
    // exists again, the ones on the list are loaded too, so the tree comes
    // back the way the user left it instead of collapsed to one row.
    if (m_reopening.isEmpty()) {
        return;
    }
    for (const std::unique_ptr<Node>& child : node->children) {
        if (m_reopening.contains(pathOf(child.get()))) {
            startLoad(child.get());
        }
    }
}

QModelIndex SchemaTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (column != 0 || row < 0) {
        return {};
    }
    Node* parentNode = nodeFor(parent);
    if (std::cmp_greater_equal(row, parentNode->children.size())) {
        return {};
    }
    return createIndex(row, column, parentNode->children[static_cast<std::size_t>(row)].get());
}

QModelIndex SchemaTreeModel::parent(const QModelIndex& child) const {
    Node* node = nodeFor(child);
    if (node == nullptr || node->parent == nullptr || node->parent == m_root.get()) {
        return {};
    }
    return indexFor(node->parent);
}

int SchemaTreeModel::rowCount(const QModelIndex& parent) const {
    return static_cast<int>(nodeFor(parent)->children.size());
}

int SchemaTreeModel::columnCount(const QModelIndex& /*parent*/) const {
    return 1;
}

bool SchemaTreeModel::hasChildren(const QModelIndex& parent) const {
    Node* node = nodeFor(parent);
    if (!node->children.empty()) {
        return true;
    }
    // An unloaded branch claims children so the expander is drawn; without it
    // there would be nothing to click and nothing would ever load.
    return !node->loaded && node->kind != NodeKind::Column;
}

bool SchemaTreeModel::isLoading(const QModelIndex& index) const {
    const Node* node = nodeFor(index);
    return node != nullptr && node->loading;
}

bool SchemaTreeModel::canFetchMore(const QModelIndex& parent) const {
    Node* node = nodeFor(parent);
    return !node->loaded && !node->loading && node->kind != NodeKind::Column &&
           node->connection != nullptr;
}

void SchemaTreeModel::fetchMore(const QModelIndex& parent) {
    startLoad(nodeFor(parent));
}

QVariant SchemaTreeModel::data(const QModelIndex& index, int role) const {
    Node* node = nodeFor(index);
    if (node == nullptr || node == m_root.get()) {
        return {};
    }

    const Palette& palette = ThemeManager::shared().palette();

    switch (role) {
    case Qt::DisplayRole:
        return node->name;

    case Qt::ToolTipRole: {
        // Escaped on the way out. Every name and type here came from the
        // server, a tooltip is always rich text, and a table called
        // `<img src="http://elsewhere/x">` would otherwise make the client
        // fetch it. See ui::escapeForTooltip.
        switch (node->kind) {
        case NodeKind::Connection:
            // What happened, not what was asked for: `prefer` connects in the
            // clear when the server declines TLS, and says nothing.
            if (node->connection != nullptr && node->connection->isOpen()) {
                return escapeForTooltip(
                    node->connection->capabilities().encryption == db::Encryption::Tls
                        ? QObject::tr("%1 — encrypted with TLS").arg(node->detail)
                        : QObject::tr("%1 — not encrypted").arg(node->detail));
            }
            return escapeForTooltip(node->detail);
        case NodeKind::Relation:
            return escapeForTooltip(QStringLiteral("%1 — %2").arg(node->name, node->detail));
        case NodeKind::Column: {
            QStringList parts{node->detail};
            if (node->isPrimaryKey) {
                parts << QStringLiteral("primary key");
            }
            if (node->notNull) {
                parts << QStringLiteral("not null");
            }
            return escapeForTooltip(parts.join(QStringLiteral(", ")));
        }
        default:
            return {};
        }
    }

    case kDetailRole:
        // A column's type and a relation's kind are both already in `detail`;
        // a connection's is its target, which the header shows instead and
        // would only repeat here.
        if (node->kind == NodeKind::Relation) {
            // The row estimate beside the kind. Adminer shows one and it is
            // the first thing anyone wants from a list of two hundred tables:
            // which of these has anything in it.
            if (node->approximateRows >= 0) {
                return QStringLiteral("%1  ~%L2")
                    .arg(node->detail)
                    .arg(static_cast<qlonglong>(node->approximateRows));
            }
            return node->detail;
        }
        if (node->kind == NodeKind::Column) {
            return node->detail;
        }
        // Except when it is not connected. That is the one fact about a
        // connection that has to be readable from the tree, because every
        // command on it is disabled until it is fixed -- and a row that looks
        // identical whether or not it is live explains none of that.
        if (node->kind == NodeKind::Connection && node->connection != nullptr &&
            !node->connection->isOpen()) {
            return QObject::tr("offline");
        }
        return {};

    case kNodeKindRole:
        return static_cast<int>(node->kind);
    case kSchemaNameRole:
        return node->kind == NodeKind::Schema ? node->name : node->schemaName;
    case kRelationNameRole:
        return node->kind == NodeKind::Relation ? node->name : QString();
    case kRelationKindRole:
        return node->relationKind;

    case Qt::DecorationRole: {
        // Read from the connection rather than cached on the node: editing a
        // connection's icon or environment then has one place to take effect.
        if (node->kind == NodeKind::Connection && node->connection != nullptr) {
            const db::ConnectionConfig& config = node->connection->config();
            return icons::connectionIcon(config.icon,
                                         Palette::environmentAccent(config.environment));
        }
        return {};
    }

    case kGlyphRole: {
        // A glyph rather than a pixmap for everything below a connection: the
        // tree draws it in the monospace font it already uses, so a schema, a
        // view and a primary key are distinguishable at a glance without eight
        // more drawn icons to keep in step with the theme. Empty when the
        // resolved font has no Nerd Font glyphs, and the delegate then draws
        // nothing rather than a row of boxes.
        const Typography& type = Typography::shared();
        switch (node->kind) {
        case NodeKind::Server:
            return type.glyphOr(U'\uf233', {}); // server
        case NodeKind::Schema:
            return type.glyphOr(U'\uf07b', {}); // folder
        case NodeKind::Relation:
            if (node->relationKind == QChar(u'v') || node->relationKind == QChar(u'm')) {
                return type.glyphOr(U'\uf06e', {}); // eye, for a view
            }
            if (node->relationKind == QChar(u'f')) {
                return type.glyphOr(U'\uf0c1', {}); // link, for a foreign table
            }
            return type.glyphOr(U'\uf0ce', {}); // table
        case NodeKind::Column:
            if (node->isPrimaryKey) {
                return type.glyphOr(U'\uf084', {}); // key
            }
            return type.glyphOr(U'\uf141', {}); // ellipsis, a plain column
        case NodeKind::Root:
        case NodeKind::Connection:
            return {};
        }
        return {};
    }

    case Qt::FontRole: {
        if (node->kind == NodeKind::Column && node->isPrimaryKey) {
            QFont font;
            font.setBold(true);
            return font;
        }
        return {};
    }

    case Qt::ForegroundRole: {
        // A view and a table are different things to reason about, so they do
        // not look identical.
        if (node->kind == NodeKind::Relation &&
            (node->relationKind == QChar(u'v') || node->relationKind == QChar(u'm'))) {
            return QBrush(palette.function);
        }
        if (node->kind == NodeKind::Column) {
            return QBrush(palette.muted);
        }
        return {};
    }

    default:
        return {};
    }
}

app::Connection* SchemaTreeModel::connectionForIndex(const QModelIndex& index) const {
    Node* node = nodeFor(index);
    if (node == nullptr) {
        return nullptr;
    }
    // A server row has no connection of its own, but every command the user
    // can reach from it -- properties, reconnect, dump -- needs one. The first
    // database under it is the one the server was opened as.
    if (node->kind == NodeKind::Server) {
        return node->children.empty() ? nullptr : node->children.front()->connection;
    }
    return node->connection;
}

SchemaTreeModel::RelationRef SchemaTreeModel::relationForIndex(const QModelIndex& index) const {
    Node* node = nodeFor(index);
    if (node == nullptr || node->kind != NodeKind::Relation) {
        return {};
    }
    return RelationRef{.schema = node->schemaName, .relation = node->name};
}

QString SchemaTreeModel::previewStatementFor(const QModelIndex& index) const {
    Node* node = nodeFor(index);
    if (node == nullptr || node->kind != NodeKind::Relation || node->connection == nullptr) {
        return {};
    }
    return app::Connection::previewStatement(node->schemaName, node->name);
}

} // namespace bazashi::ui
