// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/ExplainPlan.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QStringList>

#include <algorithm>
#include <ranges>

namespace bazashi::core::sql {
namespace {

std::optional<double> optionalDouble(const QJsonObject& object, const char* key) {
    const QJsonValue value = object.value(QLatin1String(key));
    return value.isDouble() ? std::optional(value.toDouble()) : std::nullopt;
}

/// What the node is working on, from whichever fields its kind carries.
QString detailFor(const QJsonObject& object) {
    QStringList parts;

    const QString relation = object.value(QLatin1String("Relation Name")).toString();
    const QString alias = object.value(QLatin1String("Alias")).toString();
    if (!relation.isEmpty()) {
        parts.append(alias.isEmpty() || alias == relation
                         ? relation
                         : QStringLiteral("%1 %2").arg(relation, alias));
    }
    const QString index = object.value(QLatin1String("Index Name")).toString();
    if (!index.isEmpty()) {
        parts.append(QStringLiteral("using %1").arg(index));
    }

    for (const char* key : {"Index Cond",
                            "Recheck Cond",
                            "Hash Cond",
                            "Merge Cond",
                            "Join Filter",
                            "Filter",
                            "Sort Key",
                            "Group Key"}) {
        const QJsonValue value = object.value(QLatin1String(key));
        if (value.isString() && !value.toString().isEmpty()) {
            parts.append(QStringLiteral("%1: %2").arg(QLatin1String(key), value.toString()));
        } else if (value.isArray()) {
            QStringList items;
            for (const auto& item : value.toArray()) {
                items.append(item.toString());
            }
            if (!items.isEmpty()) {
                parts.append(QStringLiteral("%1: %2").arg(QLatin1String(key),
                                                          items.join(QStringLiteral(", "))));
            }
        }
    }
    return parts.join(QStringLiteral("  ·  "));
}

PlanNode parseNode(const QJsonObject& object) {
    PlanNode node;
    node.nodeType = object.value(QLatin1String("Node Type")).toString();

    // A parallel or partial node reads very differently from the plain one,
    // and the distinction is in a separate field.
    const QString parallel = object.value(QLatin1String("Parallel Aware")).toBool()
                                 ? QStringLiteral("Parallel ")
                                 : QString();
    const QString strategy = object.value(QLatin1String("Partial Mode")).toString();
    if (strategy == QStringLiteral("Partial") || strategy == QStringLiteral("Finalize")) {
        node.nodeType = QStringLiteral("%1 %2").arg(strategy, node.nodeType);
    }
    node.nodeType.prepend(parallel);

    node.detail = detailFor(object);
    node.startupCost = object.value(QLatin1String("Startup Cost")).toDouble();
    node.totalCost = object.value(QLatin1String("Total Cost")).toDouble();
    node.planRows = object.value(QLatin1String("Plan Rows")).toDouble();
    node.actualTotalTimeMs = optionalDouble(object, "Actual Total Time");
    node.actualRows = optionalDouble(object, "Actual Rows");
    node.loops = optionalDouble(object, "Actual Loops");

    for (const auto& child : object.value(QLatin1String("Plans")).toArray()) {
        if (child.isObject()) {
            node.children.append(parseNode(child.toObject()));
        }
    }

    if (node.actualTotalTimeMs.has_value()) {
        // Inclusive and per-loop, both of which have to be undone before the
        // number means "time spent here".
        const double loops = node.loops.value_or(1.0);
        double self = *node.actualTotalTimeMs * loops;
        for (const PlanNode& child : node.children) {
            if (child.actualTotalTimeMs.has_value()) {
                self -= *child.actualTotalTimeMs * child.loops.value_or(1.0);
            }
        }
        node.selfTimeMs = std::max(0.0, self);
    }
    return node;
}

void collect(const PlanNode& node, QList<const PlanNode*>& out) {
    out.append(&node);
    for (const PlanNode& child : node.children) {
        collect(child, out);
    }
}

} // namespace

std::optional<double> PlanNode::estimateError() const {
    if (!actualRows.has_value()) {
        return std::nullopt;
    }
    // Per loop on both sides, so a nested loop's inner node is not reported as
    // being out by a factor of its loop count.
    const double estimated = std::max(planRows, 1.0);
    const double actual = std::max(*actualRows, 1.0);
    return actual > estimated ? actual / estimated : estimated / actual;
}

QList<const PlanNode*> ExplainPlan::slowest(int limit) const {
    if (!valid || !root.selfTimeMs.has_value()) {
        return {};
    }
    QList<const PlanNode*> all;
    collect(root, all);
    std::ranges::sort(all, [](const PlanNode* a, const PlanNode* b) {
        return a->selfTimeMs.value_or(0.0) > b->selfTimeMs.value_or(0.0);
    });
    if (all.size() > limit) {
        all.resize(limit);
    }
    return all;
}

ExplainPlan parseExplainJson(const QByteArray& json) {
    ExplainPlan plan;

    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError) {
        plan.error = error.errorString();
        return plan;
    }

    // PostgreSQL returns an array with one object in it. Accepting the bare
    // object too costs nothing and makes the function usable on a fragment.
    QJsonObject top;
    if (document.isArray() && !document.array().isEmpty()) {
        top = document.array().first().toObject();
    } else if (document.isObject()) {
        top = document.object();
    } else {
        plan.error = QStringLiteral("the plan was not a JSON object");
        return plan;
    }

    const QJsonValue rootValue = top.value(QLatin1String("Plan"));
    if (!rootValue.isObject()) {
        plan.error = QStringLiteral("the plan has no root node");
        return plan;
    }

    plan.root = parseNode(rootValue.toObject());
    plan.planningTimeMs = optionalDouble(top, "Planning Time");
    plan.executionTimeMs = optionalDouble(top, "Execution Time");
    plan.valid = true;
    return plan;
}

} // namespace bazashi::core::sql
