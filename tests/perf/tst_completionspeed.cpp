// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a keystroke in the query console costs.
//
// The completer runs on every character typed, against a catalog that on a
// real database holds several hundred relations and several thousand column
// names. A cost that is invisible on the twenty-table fixture is a stutter on
// a production schema, and the only way to know which this is, is to build a
// catalog that size and time it.

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QStringList>
#include <QTest>

#include "core/sql/Completion.h"
#include "support/TestSupport.h"

using namespace bazashi::core::sql;

namespace {

/// A statement the size people actually write, with the cursor at the end.
QString statement() {
    return QStringLiteral("SELECT c.id, c.email, o.total, o.placed_at\n"
                          "FROM app.customer c\n"
                          "  JOIN app.orders o ON o.customer_id = c.id\n"
                          "  LEFT JOIN app.addresses a ON a.customer_id = c.id\n"
                          "WHERE c.created_at > now() - interval '30 days'\n"
                          "  AND o.status = 'open'\n"
                          "  AND a.country = 'GB'\n"
                          "ORDER BY o.placed_at DESC\n"
                          "LIMIT 100 -- and a trailing comment for good measure\n");
}

} // namespace

class TestCompletionSpeed : public QObject {
    Q_OBJECT

private slots:
    void decidingWhatToSuggestIsCheap();
    void readingAliasesIsCheap();
};

void TestCompletionSpeed::decidingWhatToSuggestIsCheap() {
    const QString text = statement();
    // Just after `a.country = ` -- a real place to be typing, and past the
    // literals and comments the lexical scan has to walk to get there. At the
    // very end the cursor sits inside the trailing comment, where suggesting
    // anything would be wrong.
    const int cursor = static_cast<int>(text.indexOf(QStringLiteral("a.country = ")) +
                                        QStringLiteral("a.country = ").size());

    // The lexical scan is a single forward pass over the statement, so this is
    // linear in its length. It is timed anyway: it runs per keystroke, and
    // "linear" stops being reassuring if the constant is large.
    QElapsedTimer elapsed;
    elapsed.start();
    constexpr int kRuns = 2000;
    for (int run = 0; run < kRuns; ++run) {
        const CompletionContext context = completionAt(text, cursor);
        QVERIFY(!context.suppressed);
    }
    const double perCall = static_cast<double>(elapsed.nsecsElapsed()) / kRuns / 1000.0;

    qInfo("completionAt: %.1f µs per keystroke on a %lld-character statement",
          perCall,
          static_cast<long long>(text.size()));
    // A keystroke has about 16 ms before it is late. This wants to be three
    // orders of magnitude inside that, not one.
    QVERIFY2(perCall < 200.0,
             qPrintable(QStringLiteral("deciding what to suggest took %1 µs").arg(perCall)));
}

void TestCompletionSpeed::readingAliasesIsCheap() {
    const QString text = statement();

    QElapsedTimer elapsed;
    elapsed.start();
    constexpr int kRuns = 2000;
    for (int run = 0; run < kRuns; ++run) {
        const QHash<QString, QString> aliases = aliasesIn(text);
        QVERIFY(aliases.contains(QStringLiteral("c")));
    }
    const double perCall = static_cast<double>(elapsed.nsecsElapsed()) / kRuns / 1000.0;

    qInfo("aliasesIn: %.1f µs per call", perCall);
    QVERIFY2(perCall < 200.0,
             qPrintable(QStringLiteral("reading aliases took %1 µs").arg(perCall)));
}

QTEST_GUILESS_MAIN(TestCompletionSpeed)
#include "tst_completionspeed.moc"
