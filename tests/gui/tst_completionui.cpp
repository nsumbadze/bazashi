// SPDX-License-Identifier: GPL-3.0-or-later
//
// Suggestions in a query console, against a real database.
//
// The rules about *what* to suggest are unit-tested in tst_completion. What
// needs a server is the catalog: that one query brings back every relation and
// column, that an alias resolves to the right table, and that the list the
// editor would show is the one the schema actually contains.

#include <QApplication>
#include <QSignalSpy>
#include <QTest>

#include "../integration/PgTestFixture.h"
#include "app/CompletionCatalog.h"
#include "app/Connection.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
#include "ui/SqlCompleter.h"
#include "ui/SqlEditor.h"

using namespace bazashi;

class TestCompletionUi : public QObject {
    Q_OBJECT

private slots:
    void init();

    void theCatalogReadsEveryRelationAndColumn();
    void afterFromOnlyRelationsAreOffered();
    void anAliasResolvesToItsTablesColumns();
    void insideAStringNothingIsOffered();
    void aConsoleGetsACompleterOfItsOwn();
    void aBareNameBelongsToOneSchemaNotToTheUnion();

private:
    [[nodiscard]] app::Connection* open(ui::MainWindow& window);
};

void TestCompletionUi::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

app::Connection* TestCompletionUi::open(ui::MainWindow& window) {
    db::ConnectionConfig config = test::configFromDsn();
    config.name = QStringLiteral("completion");
    app::Connection* connection = window.addConnection(config, test::passwordFromDsn());
    QSignalSpy opened(connection, &app::Connection::opened);
    return test::waitForCount(opened, 1, 15000) ? connection : nullptr;
}

void TestCompletionUi::theCatalogReadsEveryRelationAndColumn() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    app::CompletionCatalog catalog(*connection);
    QSignalSpy ready(&catalog, &app::CompletionCatalog::ready);
    catalog.refresh();
    QVERIFY(test::waitForCount(ready, 1, 20000));

    // Both forms: people type `customer`, not `app.customer`.
    QVERIFY2(catalog.relations().contains(QStringLiteral("app.customer")),
             "the qualified name should be offered");
    QVERIFY2(catalog.relations().contains(QStringLiteral("customer")),
             "and the bare one, which is what people actually type");
    QVERIFY(catalog.columns().contains(QStringLiteral("email")));
    QVERIFY(catalog.relationCount() > 0);

    // One query, not one per table: the whole point of doing it this way.
    QCOMPARE(catalog.columnsOf(QStringLiteral("app.customer"), {}).contains(QStringLiteral("id")),
             true);
}

void TestCompletionUi::afterFromOnlyRelationsAreOffered() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    app::CompletionCatalog catalog(*connection);
    QSignalSpy ready(&catalog, &app::CompletionCatalog::ready);
    catalog.refresh();
    QVERIFY(test::waitForCount(ready, 1, 20000));

    ui::SqlEditor editor;
    ui::SqlCompleter completer(editor, catalog);

    editor.setPlainText(QStringLiteral("select * from cus"));
    QTextCursor cursor = editor.textCursor();
    cursor.movePosition(QTextCursor::End);
    editor.setTextCursor(cursor);

    const QStringList offered = completer.candidatesForTesting();
    QVERIFY2(offered.contains(QStringLiteral("customer")), qPrintable(offered.join(u',')));
    // Column names and keywords have no business here: after FROM, a relation
    // is the only thing that can follow.
    QVERIFY2(!offered.contains(QStringLiteral("email")), "a column is not a table");
    QVERIFY2(!offered.contains(QStringLiteral("SELECT")), "a keyword is not a table");
}

void TestCompletionUi::anAliasResolvesToItsTablesColumns() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    app::CompletionCatalog catalog(*connection);
    QSignalSpy ready(&catalog, &app::CompletionCatalog::ready);
    catalog.refresh();
    QVERIFY(test::waitForCount(ready, 1, 20000));

    ui::SqlEditor editor;
    ui::SqlCompleter completer(editor, catalog);

    // The alias is declared after the cursor, which is how it is while typing:
    // a completion that needed the statement finished first would be silent
    // exactly when it is wanted.
    editor.setPlainText(QStringLiteral("select c. from app.customer c"));
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(static_cast<int>(QStringLiteral("select c.").size()));
    editor.setTextCursor(cursor);

    const QStringList offered = completer.candidatesForTesting();
    QVERIFY2(offered.contains(QStringLiteral("email")), qPrintable(offered.join(u',')));
    QVERIFY2(!offered.contains(QStringLiteral("app.customer")),
             "after a dot the columns are wanted, not the tables");
}

void TestCompletionUi::insideAStringNothingIsOffered() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    app::CompletionCatalog catalog(*connection);
    QSignalSpy ready(&catalog, &app::CompletionCatalog::ready);
    catalog.refresh();
    QVERIFY(test::waitForCount(ready, 1, 20000));

    ui::SqlEditor editor;
    ui::SqlCompleter completer(editor, catalog);

    editor.setPlainText(QStringLiteral("select * from t where name = 'cus"));
    QTextCursor cursor = editor.textCursor();
    cursor.movePosition(QTextCursor::End);
    editor.setTextCursor(cursor);

    // Accepting one here would splice a table name into a literal.
    QVERIFY(completer.candidatesForTesting().isEmpty());
}

void TestCompletionUi::aConsoleGetsACompleterOfItsOwn() {
    // The wiring, not the rules: a console opened from the window must come
    // with suggestions attached, or every test above is testing a class the
    // application never builds.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    QVERIFY(tab != nullptr);
    QVERIFY2(tab->completer() != nullptr, "a query console must come with a completer attached");
}

void TestCompletionUi::aBareNameBelongsToOneSchemaNotToTheUnion() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    // The same relation name in two schemas. Appending both into the bare
    // entry would offer `dup.` the union of their columns -- a set of columns
    // that exists in no single table, so every suggestion from it is wrong for
    // one of them.
    const auto run = [&](const QString& sql) {
        QSignalSpy finished(connection, &app::Connection::resultFinished);
        core::QuerySourceSpan span;
        span.submittedText = sql;
        span.editorLengthUtf16 = static_cast<int>(sql.size());
        const quint64 id = connection->execute(sql, span);
        QVERIFY(test::waitForResult(finished, id) >= 0);
    };
    run(QStringLiteral("CREATE SCHEMA IF NOT EXISTS dupe_a"));
    run(QStringLiteral("CREATE SCHEMA IF NOT EXISTS dupe_b"));
    run(QStringLiteral("CREATE TABLE IF NOT EXISTS dupe_a.dup (only_in_a int)"));
    run(QStringLiteral("CREATE TABLE IF NOT EXISTS dupe_b.dup (only_in_b int)"));

    app::CompletionCatalog catalog(*connection);
    QSignalSpy ready(&catalog, &app::CompletionCatalog::ready);
    catalog.refresh();
    QVERIFY(test::waitForCount(ready, 1, 20000));

    const QStringList bare = catalog.columnsOf(QStringLiteral("dup"), {});
    QCOMPARE(bare.size(), 1);
    QCOMPARE(bare.first(), QStringLiteral("only_in_a"));

    // And the qualified names still say exactly what they hold.
    QCOMPARE(catalog.columnsOf(QStringLiteral("dupe_b.dup"), {}),
             QStringList{QStringLiteral("only_in_b")});

    run(QStringLiteral("DROP SCHEMA IF EXISTS dupe_a CASCADE"));
    run(QStringLiteral("DROP SCHEMA IF EXISTS dupe_b CASCADE"));
}

int main(int argc, char** argv) {
    if (!bazashi::test::hasPostgres()) {
        return 77;
    }
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestCompletionUi testObject;
    return QTest::qExec(&testObject, argc, argv);
}
#include "tst_completionui.moc"
