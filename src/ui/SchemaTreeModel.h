// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractItemModel>
#include <QHash>
#include <QList>

#include <memory>
#include <vector>

#include "db/api/ResultChunk.h"

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

/// The sidebar tree: connections, their schemas, relations and columns.
///
/// Everything below a node is loaded the first time the node is expanded, on
/// the connection's *metadata* session -- so opening a schema while a report
/// runs does not wait for the report. That separation is the entire reason a
/// connection owns two sessions.
class SchemaTreeModel : public QAbstractItemModel {
    Q_OBJECT

public:
    /// Server sits above Connection because PostgreSQL cannot switch database
    /// on an open connection: every database the user opens is a connection of
    /// its own, and without this level they all sat side by side at the top of
    /// the tree as "name · database" rows with no sign they were one server.
    enum class NodeKind : std::uint8_t { Root, Server, Connection, Schema, Relation, Column };

    static constexpr int kNodeKindRole = Qt::UserRole + 1;
    static constexpr int kSchemaNameRole = Qt::UserRole + 2;
    static constexpr int kRelationNameRole = Qt::UserRole + 3;
    static constexpr int kRelationKindRole = Qt::UserRole + 4;
    /// A Nerd Font glyph for the node's kind, or empty when the resolved
    /// monospace font has none. See SchemaTreeDelegate.
    static constexpr int kGlyphRole = Qt::UserRole + 5;
    /// The node's type, shown right-aligned and muted: a column's data type,
    /// a relation's kind. Already in the tooltip; this puts it where it can be
    /// read without hovering.
    static constexpr int kDetailRole = Qt::UserRole + 6;

    explicit SchemaTreeModel(QObject* parent = nullptr);
    ~SchemaTreeModel() override;

    /// Adds a connection as a top-level node. Its schemas load when expanded.
    void addConnection(app::Connection* connection);
    void removeConnection(app::Connection* connection);

    /// Forgets everything loaded under a connection so it is fetched again.
    ///
    /// The tree loads lazily and never re-asks, which means a table created
    /// since the schema was expanded is invisible until a restart. This is how
    /// the user says "look again".
    void refreshConnection(app::Connection* connection);

    /// The connection a node belongs to, for acting on a selection.
    [[nodiscard]] app::Connection* connectionForIndex(const QModelIndex& index) const;

    /// Which relation a node names. Both fields are empty unless the node is
    /// a relation, which is also how callers test for one.
    struct RelationRef {
        QString schema;
        QString relation;
    };
    [[nodiscard]] RelationRef relationForIndex(const QModelIndex& index) const;

    /// A ready-to-run SELECT for a relation node, empty for anything else.
    [[nodiscard]] QString previewStatementFor(const QModelIndex& index) const;

    [[nodiscard]] QModelIndex
    index(int row, int column, const QModelIndex& parent = {}) const override;
    [[nodiscard]] QModelIndex parent(const QModelIndex& child) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] bool hasChildren(const QModelIndex& parent = {}) const override;
    [[nodiscard]] bool canFetchMore(const QModelIndex& parent) const override;
    void fetchMore(const QModelIndex& parent) override;

    /// How many catalog queries this model has issued. Asserted by tests, which
    /// check laziness by counting queries rather than by matching SQL text --
    /// pinning the text would make every harmless query improvement a test
    /// failure.
    [[nodiscard]] int catalogQueryCount() const noexcept { return m_catalogQueryCount; }

    /// True while a node's catalog query is in flight. An empty schema and a
    /// schema still loading look identical otherwise -- to the user and to a
    /// test waiting for one.
    [[nodiscard]] bool isLoading(const QModelIndex& index) const;

signals:
    /// A catalog query failed. The tree keeps the node collapsed and says why
    /// rather than showing an empty schema that looks like an empty database.
    void loadFailed(const QString& nodeLabel, const QString& message);

private:
    struct Node {
        NodeKind kind = NodeKind::Root;
        QString name;
        QString detail;     ///< Type for a column, kind for a relation.
        QString schemaName; ///< Owning schema, for relations and columns.
        QChar relationKind;
        bool isViewLike = false;
        bool notNull = false;
        bool isPrimaryKey = false;
        double approximateRows = -1;

        app::Connection* connection = nullptr;
        Node* parent = nullptr;
        std::vector<std::unique_ptr<Node>> children;

        bool loaded = false;
        bool loading = false;
    };

    struct PendingLoad {
        Node* node = nullptr;
        QList<db::ResultChunkPtr> chunks;
    };

    [[nodiscard]] Node* nodeFor(const QModelIndex& index) const;
    [[nodiscard]] QModelIndex indexFor(Node* node) const;
    void wireConnection(app::Connection* connection);
    void startLoad(Node* node);
    /// The node holding `connection`, wherever it sits. Every caller used to
    /// scan the root's children, which stopped being true the moment servers
    /// gained a level of their own.
    [[nodiscard]] Node* nodeForConnection(const app::Connection* connection) const;
    /// Which server a connection belongs to: same host, port and user is the
    /// same server, and a different database on it is a sibling rather than a
    /// stranger.
    [[nodiscard]] static QString serverKeyFor(const app::Connection* connection);
    /// The names from the connection node down to `node`, which is how a
    /// branch is identified across a refresh: the Node pointers are destroyed
    /// and rebuilt, so nothing else survives.
    [[nodiscard]] static QStringList pathOf(const Node* node);
    /// Collects the branches that had finished loading, so a refresh can put
    /// the tree back the way the user left it.
    static void collectLoadedPaths(const Node* node, QList<QStringList>& paths);
    void applyLoad(Node* node, const QList<db::ResultChunkPtr>& chunks);

    /// Drops pending loads aimed at anything inside a subtree that is about to
    /// be destroyed. Without this the pending map keeps raw pointers to nodes
    /// that no longer exist, and the next result to arrive writes through one.
    void forgetPendingUnder(Node* node);

    std::unique_ptr<Node> m_root;
    QHash<quint64, PendingLoad> m_pending;

    /// Branches to load again as their parents come back during a refresh.
    ///
    /// A refresh that only emptied the tree left the user looking at a
    /// connection with nothing under it and no sign that anything had
    /// happened -- the view only fetches on expand, and the node was already
    /// expanded.
    QList<QStringList> m_reopening;
    int m_catalogQueryCount = 0;
};

} // namespace bazashi::ui
