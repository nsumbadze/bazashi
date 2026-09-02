// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the completion pool costs at the size a real database reaches.
//
// The fixture this was written against has twenty tables. A production schema
// has several hundred, and several thousand distinct column names, and the
// list is rebuilt on every keystroke. Whether that matters is a measurement,
// not an opinion.

#include <QApplication>
#include <QElapsedTimer>
#include <QTest>

#include "app/CompletionCatalog.h"
#include "app/Connection.h"
#include "support/TestSupport.h"
#include "ui/SqlCompleter.h"
#include "ui/SqlEditor.h"

using namespace bazashi;

namespace {

constexpr int kRelations = 400;
constexpr int kColumnsPerRelation = 25;

QStringList relationNames() {
    QStringList names;
    names.reserve(kRelations);
    for (int index = 0; index < kRelations; ++index) {
        names.append(QStringLiteral("public.relation_%1").arg(index));
    }
    return names;
}

QStringList columnNames() {
    QStringList names;
    names.reserve(kColumnsPerRelation);
    for (int index = 0; index < kColumnsPerRelation; ++index) {
        names.append(QStringLiteral("column_%1").arg(index));
    }
    return names;
}

} // namespace

class TestCatalogSpeed : public QObject {
    Q_OBJECT

private slots:
    void aKeystrokeAgainstALargeSchemaIsCheap();
};

void TestCatalogSpeed::aKeystrokeAgainstALargeSchemaIsCheap() {
    db::ConnectionConfig config;
    config.host = QStringLiteral("127.0.0.1");
    config.database = QStringLiteral("unused");
    config.user = QStringLiteral("unused");
    app::Connection connection(config);

    app::CompletionCatalog catalog(connection);
    catalog.populateForTesting(relationNames(), columnNames());
    QCOMPARE(catalog.relationCount(), kRelations);
    QCOMPARE(catalog.columns().size(), kColumnsPerRelation);

    ui::SqlEditor editor;
    ui::SqlCompleter completer(editor, catalog);
    editor.setPlainText(QStringLiteral("select * from rel"));
    QTextCursor cursor = editor.textCursor();
    cursor.movePosition(QTextCursor::End);
    editor.setTextCursor(cursor);

    QElapsedTimer elapsed;
    elapsed.start();
    constexpr int kRuns = 200;
    int found = 0;
    for (int run = 0; run < kRuns; ++run) {
        found = static_cast<int>(completer.candidatesForTesting().size());
    }
    const double perCall = static_cast<double>(elapsed.nsecsElapsed()) / kRuns / 1000.0;

    qInfo("completion pool: %.1f µs per keystroke over %d relations x %d columns (%d offered)",
          perCall,
          kRelations,
          kColumnsPerRelation,
          found);
    QVERIFY2(found > 0, "the catalog offered nothing, so this measured nothing");

    // A keystroke has about 16 ms before it is late, and the editor has to
    // repaint in that time as well. Two milliseconds is the point at which
    // this stops being free and starts being a budget.
    QVERIFY2(perCall < 2000.0, qPrintable(QStringLiteral("a keystroke cost %1 µs").arg(perCall)));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestCatalogSpeed testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_catalogspeed.moc"
