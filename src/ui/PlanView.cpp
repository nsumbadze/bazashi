// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/PlanView.h"

#include <QHeaderView>
#include <QLabel>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <functional>

#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

constexpr int kTypeColumn = 0;
constexpr int kSelfTimeColumn = 1;
constexpr int kRowsColumn = 2;
constexpr int kCostColumn = 3;

QString milliseconds(double value) {
    return value >= 1000.0 ? QStringLiteral("%1 s").arg(value / 1000.0, 0, 'f', 2)
                           : QStringLiteral("%1 ms").arg(value, 0, 'f', 2);
}

} // namespace

PlanView::PlanView(QWidget* parent)
    : QWidget(parent) {
    m_tree = new QTreeWidget(this);
    m_tree->setColumnCount(4);
    m_tree->setHeaderLabels({tr("Node"), tr("Time here"), tr("Rows"), tr("Cost")});
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setSectionResizeMode(kTypeColumn, QHeaderView::Stretch);
    m_tree->header()->setStretchLastSection(false);

    m_summary = new QLabel(this);
    makePlain(m_summary);
    m_summary->setObjectName(QStringLiteral("browseStatus"));
    m_summary->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_tree, 1);
    layout->addWidget(m_summary);
}

void PlanView::clear() {
    m_tree->clear();
    m_summary->clear();
}

void PlanView::show(const core::sql::ExplainPlan& plan) {
    clear();
    if (!plan.valid) {
        m_summary->setText(tr("The plan could not be read: %1").arg(plan.error));
        return;
    }

    // The worst self time sets the scale for the heat marking, so a plan where
    // everything is fast does not get a red node just for being the least
    // fast thing in it.
    double worst = 0;
    for (const core::sql::PlanNode* node : plan.slowest(1)) {
        worst = node->selfTimeMs.value_or(0.0);
    }

    addNode(nullptr, plan.root, worst);
    m_tree->expandAll();
    for (int column = kSelfTimeColumn; column <= kCostColumn; ++column) {
        m_tree->resizeColumnToContents(column);
    }

    QStringList summary;
    if (plan.planningTimeMs.has_value()) {
        summary.append(tr("Planning %1").arg(milliseconds(*plan.planningTimeMs)));
    }
    if (plan.executionTimeMs.has_value()) {
        summary.append(tr("Execution %1").arg(milliseconds(*plan.executionTimeMs)));
    }
    if (summary.isEmpty()) {
        // Estimates only. Saying so matters: every number on screen is a guess
        // the planner made, not a measurement.
        summary.append(tr("Estimated only — run Explain analyze to measure it."));
    }
    m_summary->setText(summary.join(QStringLiteral("   ·   ")));
}

void PlanView::addNode(QTreeWidgetItem* parent,
                       const core::sql::PlanNode& node,
                       double worstSelfTime) {
    const Palette& palette = ThemeManager::shared().palette();

    auto* item = parent == nullptr ? new QTreeWidgetItem(m_tree) : new QTreeWidgetItem(parent);
    item->setText(kTypeColumn,
                  node.detail.isEmpty()
                      ? node.nodeType
                      : QStringLiteral("%1  —  %2").arg(node.nodeType, node.detail));

    if (node.selfTimeMs.has_value()) {
        item->setText(kSelfTimeColumn, milliseconds(*node.selfTimeMs));
        // Marked by share of the worst node rather than by an absolute
        // threshold: 40 ms is nothing in a query that takes ten seconds and
        // everything in one that takes fifty.
        if (worstSelfTime > 0 && *node.selfTimeMs >= worstSelfTime * 0.5) {
            item->setForeground(kSelfTimeColumn, palette.error);
        }
    } else {
        item->setText(kSelfTimeColumn, QStringLiteral("—"));
    }

    if (node.actualRows.has_value()) {
        item->setText(kRowsColumn,
                      tr("%L1 of %L2 est.")
                          .arg(static_cast<qlonglong>(*node.actualRows))
                          .arg(static_cast<qlonglong>(node.planRows)));
        // A row estimate an order of magnitude out is the usual reason a plan
        // is bad, and it is invisible unless it is pointed at.
        if (const std::optional<double> error = node.estimateError();
            error.has_value() && *error >= 10.0) {
            item->setForeground(kRowsColumn, palette.warning);
            item->setToolTip(
                kRowsColumn,
                tr("The planner was out by a factor of %1 here.").arg(*error, 0, 'f', 0));
        }
    } else {
        item->setText(kRowsColumn, tr("%L1 est.").arg(static_cast<qlonglong>(node.planRows)));
    }

    item->setText(kCostColumn, QStringLiteral("%1").arg(node.totalCost, 0, 'f', 2));

    for (const core::sql::PlanNode& child : node.children) {
        addNode(item, child, worstSelfTime);
    }
}

QStringList PlanView::rowsForTesting() const {
    QStringList rows;
    std::function<void(QTreeWidgetItem*)> walk = [&](QTreeWidgetItem* item) {
        rows.append(item->text(kTypeColumn));
        for (int index = 0; index < item->childCount(); ++index) {
            walk(item->child(index));
        }
    };
    for (int index = 0; index < m_tree->topLevelItemCount(); ++index) {
        walk(m_tree->topLevelItem(index));
    }
    return rows;
}

void PlanView::applyTheme() {
    // The stylesheet reaches the tree; only the summary carries meaning
    // through colour.
    m_summary->setStyleSheet(
        QStringLiteral("color: %1;").arg(ThemeManager::shared().palette().muted.name()));
}

} // namespace bazashi::ui
