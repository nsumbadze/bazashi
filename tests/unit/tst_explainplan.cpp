// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading a PostgreSQL query plan.
//
// The two numbers that matter are the two PostgreSQL does not report
// directly: how long a node spent *on its own*, and how far the planner's row
// estimate was out. "Actual Total Time" is inclusive of children and per loop,
// so reading it as written makes the top node look responsible for everything
// and a node inside a nested loop look almost free -- which is exactly
// backwards from what is wrong with a slow query.

#include <QTest>

#include "core/sql/ExplainPlan.h"
#include "support/TestSupport.h"

using namespace bazashi::core::sql;

namespace {

/// A plan shaped like the ones PostgreSQL returns: a hash join over a
/// sequential scan and a hash of an index scan, analyzed.
QByteArray analyzedPlan() {
    return R"JSON([
  {
    "Plan": {
      "Node Type": "Hash Join",
      "Hash Cond": "(o.customer_id = c.id)",
           "Startup Cost" : 22.15,
           "Total Cost" : 180.40,
           "Plan Rows" : 1200,
           "Actual Total Time" : 100.0,
           "Actual Rows" : 1150,
           "Actual Loops" : 1,
           "Plans" : [
               {
                   "Node Type" : "Seq Scan",
                   "Relation Name" : "orders",
                   "Alias" : "o",
                   "Filter" : "(status = 'open'::text)",
                   "Startup Cost" : 0.00,
                   "Total Cost" : 90.00,
                   "Plan Rows" : 1200,
                   "Actual Total Time" : 70.0,
                   "Actual Rows" : 1150,
                   "Actual Loops" : 1,
                   "Plans" : []
               },
               {
                   "Node Type" : "Hash",
                   "Startup Cost" : 12.00,
                   "Total Cost" : 12.00,
                   "Plan Rows" : 400,
                   "Actual Total Time" : 5.0,
                   "Actual Rows" : 400,
                   "Actual Loops" : 1,
                   "Plans" : [ {
                       "Node Type" : "Index Scan",
                       "Relation Name" : "customer",
                       "Alias" : "c",
                       "Index Name" : "customer_pkey",
                       "Startup Cost" : 0.00,
                       "Total Cost" : 12.00,
                       "Plan Rows" : 10,
                       "Actual Total Time" : 2.0,
                       "Actual Rows" : 400,
                       "Actual Loops" : 1,
                       "Plans" : []
                   } ]
               }
           ]
},
    "Planning Time" : 0.42, "Execution Time" : 101.3
}
])JSON";
}

} // namespace

class TestExplainPlan : public QObject {
    Q_OBJECT

private slots:
    void aPlanTreeIsReadWithItsShape();
    void selfTimeExcludesChildren();
    void selfTimeMultipliesOutLoops();
    void aPlanWithoutAnalyzeHasNoTimes();
    void theEstimateErrorIsAFactor();
    void theSlowestNodesComeOutInOrder();
    void detailNamesWhatTheNodeIsWorkingOn();
    void malformedJsonIsReportedNotGuessed();
    void aPlanWithNoRootIsRefused();
};

void TestExplainPlan::aPlanTreeIsReadWithItsShape() {
    const ExplainPlan plan = parseExplainJson(analyzedPlan());
    QVERIFY2(plan.valid, qPrintable(plan.error));
    QCOMPARE(plan.root.nodeType, QStringLiteral("Hash Join"));
    QCOMPARE(plan.root.children.size(), 2);
    QCOMPARE(plan.root.children.at(0).nodeType, QStringLiteral("Seq Scan"));
    QCOMPARE(plan.root.children.at(1).children.at(0).nodeType, QStringLiteral("Index Scan"));
    QCOMPARE(plan.planningTimeMs.value_or(-1), 0.42);
    QCOMPARE(plan.executionTimeMs.value_or(-1), 101.3);
}

void TestExplainPlan::selfTimeExcludesChildren() {
    const ExplainPlan plan = parseExplainJson(analyzedPlan());
    QVERIFY(plan.valid);

    // 100 total, minus 70 in the scan and 5 in the hash: the join itself cost
    // 25ms. Read as written, the join looks like the whole hundred.
    QCOMPARE(plan.root.selfTimeMs.value_or(-1), 25.0);
    QCOMPARE(plan.root.children.at(0).selfTimeMs.value_or(-1), 70.0);
    // The hash spent 5 including its child's 2.
    QCOMPARE(plan.root.children.at(1).selfTimeMs.value_or(-1), 3.0);
}

void TestExplainPlan::selfTimeMultipliesOutLoops() {
    // A node inside a nested loop reports the time for *one* loop. Without
    // multiplying, the inner side of a loop that ran ten thousand times looks
    // like the cheapest thing in the plan.
    const QByteArray json = R"JSON([{"Plan":{
        "Node Type":"Nested Loop","Actual Total Time":500.0,"Actual Rows":10,"Actual Loops":1,
        "Plans":[{"Node Type":"Index Scan","Relation Name":"t","Actual Total Time":0.05,
                  "Actual Rows":1,"Actual Loops":10000,"Plans":[]}]}}])JSON";
    const ExplainPlan plan = parseExplainJson(json);
    QVERIFY(plan.valid);

    QCOMPARE(plan.root.children.at(0).selfTimeMs.value_or(-1), 500.0);
    // And the parent is left with nothing, which is the honest answer: all of
    // its time was the loop.
    QCOMPARE(plan.root.selfTimeMs.value_or(-1), 0.0);
}

void TestExplainPlan::aPlanWithoutAnalyzeHasNoTimes() {
    const QByteArray json =
        R"JSON([{"Plan":{"Node Type":"Seq Scan","Relation Name":"t","Total Cost":10.0,
             "Plan Rows":100,"Plans":[]}}])JSON";
    const ExplainPlan plan = parseExplainJson(json);
    QVERIFY(plan.valid);
    QCOMPARE(plan.root.totalCost, 10.0);
    // Absent, not zero: a plan that was never run has no measured time, and
    // showing 0 ms would be a measurement nobody took.
    QVERIFY(!plan.root.selfTimeMs.has_value());
    QVERIFY(!plan.root.actualRows.has_value());
    QVERIFY(!plan.root.estimateError().has_value());
    QVERIFY(plan.slowest(5).isEmpty());
}

void TestExplainPlan::theEstimateErrorIsAFactor() {
    const ExplainPlan plan = parseExplainJson(analyzedPlan());
    QVERIFY(plan.valid);

    // The index scan expected 10 rows and got 400: out by forty, which is the
    // kind of thing that makes the planner choose a nested loop over a hash.
    const PlanNode& index = plan.root.children.at(1).children.at(0);
    QCOMPARE(index.estimateError().value_or(-1), 40.0);

    // And a good estimate is close to 1 whichever way it went.
    QVERIFY(plan.root.estimateError().value_or(0) < 1.1);
}

void TestExplainPlan::theSlowestNodesComeOutInOrder() {
    const ExplainPlan plan = parseExplainJson(analyzedPlan());
    const QList<const PlanNode*> slowest = plan.slowest(2);
    QCOMPARE(slowest.size(), 2);
    QCOMPARE(slowest.at(0)->nodeType, QStringLiteral("Seq Scan"));
    QCOMPARE(slowest.at(1)->nodeType, QStringLiteral("Hash Join"));
}

void TestExplainPlan::detailNamesWhatTheNodeIsWorkingOn() {
    const ExplainPlan plan = parseExplainJson(analyzedPlan());
    const PlanNode& scan = plan.root.children.at(0);
    QVERIFY2(scan.detail.contains(QStringLiteral("orders o")), qPrintable(scan.detail));
    QVERIFY2(scan.detail.contains(QStringLiteral("status = 'open'")), qPrintable(scan.detail));

    const PlanNode& index = plan.root.children.at(1).children.at(0);
    QVERIFY2(index.detail.contains(QStringLiteral("using customer_pkey")),
             qPrintable(index.detail));
}

void TestExplainPlan::malformedJsonIsReportedNotGuessed() {
    const ExplainPlan plan = parseExplainJson(QByteArray("not json at all"));
    QVERIFY(!plan.valid);
    QVERIFY2(!plan.error.isEmpty(), "a plan that cannot be read must say so");
}

void TestExplainPlan::aPlanWithNoRootIsRefused() {
    const ExplainPlan plan = parseExplainJson(QByteArray(R"JSON([{"Planning Time": 1.0}])JSON"));
    QVERIFY(!plan.valid);
    QVERIFY(!plan.error.isEmpty());
}

QTEST_GUILESS_MAIN(TestExplainPlan)
#include "tst_explainplan.moc"
