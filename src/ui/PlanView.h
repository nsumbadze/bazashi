// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QWidget>

#include "core/sql/ExplainPlan.h"

class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace bazashi::ui {

/// A query plan, as a tree.
///
/// Ordered by what actually answers "why is this slow": the time a node spent
/// on its own, and how far the planner's row estimate was out. Both are
/// derived rather than reported -- PostgreSQL gives inclusive, per-loop
/// numbers -- and both are put in their own column instead of being left for
/// the reader to work out from the raw ones.
class PlanView : public QWidget {
    Q_OBJECT

public:
    explicit PlanView(QWidget* parent = nullptr);

    void show(const core::sql::ExplainPlan& plan);
    void clear();

    void applyTheme();

    /// The rows, flattened, as "type | detail". For tests, which have no tree
    /// to walk.
    [[nodiscard]] QStringList rowsForTesting() const;

private:
    void addNode(QTreeWidgetItem* parent, const core::sql::PlanNode& node, double worstSelfTime);

    QTreeWidget* m_tree = nullptr;
    QLabel* m_summary = nullptr;
};

} // namespace bazashi::ui
