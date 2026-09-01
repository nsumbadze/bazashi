// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>

#include <optional>

namespace bazashi::core::sql {

/// One node of a PostgreSQL query plan.
struct PlanNode {
    QString nodeType;
    /// What the node is working on: the relation, the index, the join
    /// condition. Assembled from whichever fields the node kind carries.
    QString detail;

    double startupCost = 0;
    double totalCost = 0;
    double planRows = 0;

    // Present only for EXPLAIN ANALYZE.
    std::optional<double> actualTotalTimeMs;
    std::optional<double> actualRows;
    std::optional<double> loops;

    /// Time in this node alone, with its children's time subtracted and loops
    /// multiplied out.
    ///
    /// The number that says where the time actually went. PostgreSQL reports
    /// "Actual Total Time" *inclusive* of children and *per loop*, so reading
    /// it directly makes the top node look responsible for everything and a
    /// node inside a nested loop look almost free.
    std::optional<double> selfTimeMs;

    QList<PlanNode> children;

    /// How far the planner's row estimate was out, as a factor ≥ 1. Nothing
    /// when the plan was not analyzed. This is what explains most bad plans.
    [[nodiscard]] std::optional<double> estimateError() const;
};

/// A parsed `EXPLAIN (FORMAT JSON)` result.
struct ExplainPlan {
    bool valid = false;
    /// Why it could not be read. Shown rather than an empty tree.
    QString error;

    PlanNode root;
    std::optional<double> planningTimeMs;
    std::optional<double> executionTimeMs;

    /// Every node, deepest-first, ordered by self time. Empty without ANALYZE.
    [[nodiscard]] QList<const PlanNode*> slowest(int limit) const;
};

/// Parses what `EXPLAIN (FORMAT JSON)` returns.
///
/// JSON rather than the text form: the text form is laid out for people, and
/// re-deriving structure from its indentation is guesswork that breaks on
/// every version that adds a line.
[[nodiscard]] ExplainPlan parseExplainJson(const QByteArray& json);

} // namespace bazashi::core::sql
