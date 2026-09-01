// SPDX-License-Identifier: GPL-3.0-or-later
//
// Deciding what to suggest, and where.
//
// The cases here are the ones that make a completion useful rather than
// irritating: knowing that FROM is followed by a table, that `c.` means the
// columns of whatever `c` is, and -- above all -- staying quiet inside a
// string or a comment, where a suggestion is noise and accepting one would
// rewrite text that is not an identifier.
//
// Deliberately not a parser. A completion that only worked on valid SQL would
// be silent exactly when it is wanted, because a statement being typed is
// incomplete by definition.

#include <QTest>

#include "core/sql/Completion.h"
#include "support/TestSupport.h"

using namespace bazashi::core::sql;

namespace {

/// The context at the `|` in `text`, which is removed before parsing.
CompletionContext at(const QString& marked) {
    const int cursor = static_cast<int>(marked.indexOf(QLatin1Char('|')));
    QString text = marked;
    text.remove(QLatin1Char('|'));
    return completionAt(text, cursor);
}

} // namespace

class TestCompletion : public QObject {
    Q_OBJECT

private slots:
    void aWordBeingTypedIsThePrefix();
    void afterFromATableIsWhatComesNext();
    void afterJoinUpdateIntoAndTableToo();
    void afterADotTheColumnsOfWhatPrecedesIt();
    void aQualifierMayBeQuoted();
    void anEmptyPrefixStillOffersAList();
    void insideAStringNothingIsSuggested();
    void aDoubledQuoteDoesNotEndTheString();
    void insideACommentNothingIsSuggested();
    void insideDollarQuotingNothingIsSuggested();
    void afterAClosedStringSuggestionsResume();
    void aliasesAreReadFromFromAndJoin();
    void aClauseKeywordIsNotAnAlias();
    void theOffsetPointsAtTheStartOfTheWord();
};

void TestCompletion::aWordBeingTypedIsThePrefix() {
    const CompletionContext context = at(QStringLiteral("select cust|"));
    QCOMPARE(context.prefix, QStringLiteral("cust"));
    QCOMPARE(context.kind, CompletionKind::Anything);
    QVERIFY(!context.suppressed);
}

void TestCompletion::afterFromATableIsWhatComesNext() {
    QCOMPARE(at(QStringLiteral("select * from cu|")).kind, CompletionKind::Relations);
    QCOMPARE(at(QStringLiteral("select * from |")).kind, CompletionKind::Relations);
    // Case is not a signal: people type SQL both ways, often in one statement.
    QCOMPARE(at(QStringLiteral("SELECT * FROM |")).kind, CompletionKind::Relations);
}

void TestCompletion::afterJoinUpdateIntoAndTableToo() {
    QCOMPARE(at(QStringLiteral("select * from a join |")).kind, CompletionKind::Relations);
    QCOMPARE(at(QStringLiteral("update |")).kind, CompletionKind::Relations);
    QCOMPARE(at(QStringLiteral("insert into |")).kind, CompletionKind::Relations);
    QCOMPARE(at(QStringLiteral("drop table |")).kind, CompletionKind::Relations);
    // And not after a word that merely ends in one of them.
    QCOMPARE(at(QStringLiteral("select platform |")).kind, CompletionKind::Anything);
}

void TestCompletion::afterADotTheColumnsOfWhatPrecedesIt() {
    const CompletionContext context = at(QStringLiteral("select c.na|"));
    QCOMPARE(context.kind, CompletionKind::Columns);
    QCOMPARE(context.qualifier, QStringLiteral("c"));
    QCOMPARE(context.prefix, QStringLiteral("na"));

    const CompletionContext bare = at(QStringLiteral("select customer.|"));
    QCOMPARE(bare.kind, CompletionKind::Columns);
    QCOMPARE(bare.qualifier, QStringLiteral("customer"));
    QVERIFY(bare.prefix.isEmpty());
}

void TestCompletion::aQualifierMayBeQuoted() {
    const CompletionContext context = at(QStringLiteral("select \"odd name\".|"));
    QCOMPARE(context.kind, CompletionKind::Columns);
    QCOMPARE(context.qualifier, QStringLiteral("odd name"));
}

void TestCompletion::anEmptyPrefixStillOffersAList() {
    // Pressing the key to see what is available is a normal thing to do.
    const CompletionContext context = at(QStringLiteral("select |"));
    QVERIFY(context.prefix.isEmpty());
    QVERIFY(!context.suppressed);
}

void TestCompletion::insideAStringNothingIsSuggested() {
    QVERIFY(at(QStringLiteral("select 'hello wo|")).suppressed);
    QVERIFY(at(QStringLiteral("where name = 'cust|")).suppressed);
}

void TestCompletion::aDoubledQuoteDoesNotEndTheString() {
    // 'it''s a value' is one string. Searching backwards for the nearest quote
    // would decide the cursor was outside it and offer table names inside a
    // literal.
    QVERIFY(at(QStringLiteral("select 'it''s wo|")).suppressed);
}

void TestCompletion::insideACommentNothingIsSuggested() {
    QVERIFY(at(QStringLiteral("select 1 -- pick a tab|")).suppressed);
    QVERIFY(at(QStringLiteral("select /* which tab|")).suppressed);
    // A block comment that closed lets suggestions resume.
    QVERIFY(!at(QStringLiteral("select /* note */ cust|")).suppressed);
}

void TestCompletion::insideDollarQuotingNothingIsSuggested() {
    QVERIFY(at(QStringLiteral("do $$ begin select tab|")).suppressed);
    QVERIFY(at(QStringLiteral("do $body$ select tab|")).suppressed);
    QVERIFY(!at(QStringLiteral("do $$ x $$; select tab|")).suppressed);
}

void TestCompletion::afterAClosedStringSuggestionsResume() {
    const CompletionContext context = at(QStringLiteral("where name = 'x' and cu|"));
    QVERIFY(!context.suppressed);
    QCOMPARE(context.prefix, QStringLiteral("cu"));
}

void TestCompletion::aliasesAreReadFromFromAndJoin() {
    const QHash<QString, QString> aliases = aliasesIn(
        QStringLiteral("select * from app.customer c join app.orders AS o on o.id = c.id"));
    QCOMPARE(aliases.value(QStringLiteral("c")), QStringLiteral("app.customer"));
    QCOMPARE(aliases.value(QStringLiteral("o")), QStringLiteral("app.orders"));
}

void TestCompletion::aClauseKeywordIsNotAnAlias() {
    // Without this, `from customer where ...` registers "where" as an alias
    // for customer, and `where.` then offers its columns.
    const QHash<QString, QString> aliases =
        aliasesIn(QStringLiteral("select * from customer where id = 1"));
    QVERIFY(!aliases.contains(QStringLiteral("where")));
    QVERIFY(aliases.isEmpty());
}

void TestCompletion::theOffsetPointsAtTheStartOfTheWord() {
    // What gets replaced when a suggestion is accepted. One off and the
    // accepted text is spliced into the middle of what the user typed.
    const QString text = QStringLiteral("select * from cust");
    const CompletionContext context = completionAt(text, static_cast<int>(text.size()));
    QCOMPARE(context.prefixOffset, 14);
    QCOMPARE(text.mid(context.prefixOffset), QStringLiteral("cust"));
}

QTEST_GUILESS_MAIN(TestCompletion)
#include "tst_completion.moc"
