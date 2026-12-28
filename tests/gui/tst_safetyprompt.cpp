// SPDX-License-Identifier: GPL-3.0-or-later
//
// Production asks, whichever way the write is made.
//
// The console always did. Editing a cell and importing a file reach the same
// tables and used to say nothing. The stand-in server is here for its record
// of what it was sent: "the dialog appeared" is only half of it, and the half
// that matters is that Cancel means nothing arrived.

#include <QApplication>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <algorithm>

#include "app/Connection.h"
#include "db/api/ResultChunk.h"
#include "support/FakePgServer.h"
#include "support/TestSupport.h"
#include "ui/DataActions.h"
#include "ui/ImportDialog.h"
#include "ui/ResultTableModel.h"
#include "ui/SafetyPrompt.h"
#include "ui/TableTab.h"

using namespace bazashi;
using test::FakePgServer;

namespace {

/// Answers every message box that appears, and remembers what each one said.
/// Presses Return when not accepting: the default button is the safe one.
class Answerer {
public:
    explicit Answerer(bool accept) {
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this, accept] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (box == nullptr) {
                return;
            }
            texts.append(box->text());
            details.append(box->detailedText());
            plain = plain && box->textFormat() == Qt::PlainText;
            if (!accept) {
                QTest::keyClick(box, Qt::Key_Return);
                return;
            }
            for (QAbstractButton* button : box->buttons()) {
                if (box->buttonRole(button) == QMessageBox::DestructiveRole) {
                    button->click();
                    return;
                }
            }
            box->button(QMessageBox::Ok)->click(); // a report, not a question
        });
        m_timer.start(5);
    }

    QStringList texts;
    QStringList details;
    bool plain = true;

private:
    QTimer m_timer;
};

db::ConnectionConfig production(db::ConnectionConfig config) {
    config.name = QStringLiteral("Main <b>shop</b>");
    config.environment = db::Environment::Production;
    return config;
}

/// One row, `1 | before`, in a grid that knows its key, with the note edited.
/// Waits for the tab's own page and key first, which would replace these.
void editOneCell(ui::TableTab& tab) {
    QSignalSpy refreshed(&tab, &ui::TableTab::refreshed);
    QVERIFY(test::waitForCount(refreshed, 1));
    QTRY_VERIFY(tab.isEditable());

    db::ColumnMeta id;
    id.name = QStringLiteral("id");
    db::ColumnMeta note;
    note.name = QStringLiteral("note");
    auto chunk = std::make_shared<db::ResultChunk>(2);
    chunk->appendValue("1", 1, false);
    chunk->appendValue("before", 6, false);

    ui::ResultTableModel* model = tab.resultModel();
    model->beginResult({id, note});
    model->appendChunk(chunk);
    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("after"), Qt::EditRole));
    QCOMPARE(tab.pendingEditCount(), 1);
}

/// Column lookups answer with one column. A table with a key can be edited.
void describeColumn(FakePgServer& server, const QByteArray& name, const QByteArray& isKey) {
    server.onStatement = [name, isKey](const QByteArray& sql) -> std::optional<QByteArray> {
        if (sql.contains("pg_attribute") && sql.contains("format_type")) {
            return FakePgServer::oneRow({"name", "type", "notnull", "key"},
                                        {name, "text", "f", isKey});
        }
        if (sql.startsWith("COPY")) {
            return FakePgServer::errorResponse("42501", "far enough");
        }
        return std::nullopt;
    };
}

bool sent(const FakePgServer& server, const QString& verb) {
    return std::ranges::any_of(server.statements,
                               [&verb](const QString& sql) { return sql.startsWith(verb); });
}

} // namespace

class TestSafetyPrompt : public QObject {
    Q_OBJECT

private slots:
    void init();
    void returnAndEscapeBothMeanNo();
    void applyingGridEditsOnProductionAsks_data();
    void applyingGridEditsOnProductionAsks();
    void applyingGridEditsInDevelopmentDoesNot();
    void importingOnProductionAsks_data();
    void importingOnProductionAsks();
};

void TestSafetyPrompt::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestSafetyPrompt::returnAndEscapeBothMeanNo() {
    const db::ConnectionConfig config = production({});
    const QStringList statements{QStringLiteral("SELECT 1"), QStringLiteral("DROP TABLE t")};
    {
        const Answerer returnKey(false);
        QVERIFY(!ui::confirmStatements(nullptr, config, statements));
        QCOMPARE(returnKey.texts.size(), 1);
        QVERIFY(returnKey.plain);
        QCOMPARE(returnKey.details.first(), QStringLiteral("DROP TABLE t"));
    }
    QTimer::singleShot(
        20, qApp, [] { QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape); });
    QVERIFY(!ui::confirmStatements(nullptr, config, statements));

    // And nothing at all for a read.
    QVERIFY(ui::confirmStatements(nullptr, config, {QStringLiteral("SELECT 1")}));
}

void TestSafetyPrompt::applyingGridEditsOnProductionAsks_data() {
    QTest::addColumn<bool>("accept");
    QTest::newRow("cancelled") << false;
    QTest::newRow("confirmed") << true;
}

void TestSafetyPrompt::applyingGridEditsOnProductionAsks() {
    QFETCH(const bool, accept);
    FakePgServer server;
    describeColumn(server, "id", "t");
    app::Connection connection(production(server.config()));
    QSignalSpy opened(&connection, &app::Connection::opened);
    connection.open(QString());
    QVERIFY(test::waitForCount(opened, 1));

    ui::TableTab tab(&connection, QStringLiteral("app"), QStringLiteral("customer"));
    editOneCell(tab);
    const Answerer answer(accept);
    tab.applyPendingEdits();

    QCOMPARE(answer.texts.size(), 1);
    QVERIFY2(answer.details.first().startsWith(QStringLiteral("UPDATE")),
             qPrintable(answer.details.first()));
    if (accept) {
        QTRY_VERIFY(sent(server, QStringLiteral("UPDATE")));
        return;
    }
    QTest::qWait(50);
    QVERIFY(!sent(server, QStringLiteral("BEGIN")));
    QVERIFY(!sent(server, QStringLiteral("UPDATE")));
    QCOMPARE(tab.pendingEditCount(), 1); // declining keeps the work
}

void TestSafetyPrompt::applyingGridEditsInDevelopmentDoesNot() {
    FakePgServer server;
    describeColumn(server, "id", "t");
    app::Connection connection(server.config());
    QSignalSpy opened(&connection, &app::Connection::opened);
    connection.open(QString());
    QVERIFY(test::waitForCount(opened, 1));

    ui::TableTab tab(&connection, QStringLiteral("app"), QStringLiteral("customer"));
    editOneCell(tab);
    const Answerer answer(false);
    tab.applyPendingEdits();
    QCOMPARE(answer.texts.size(), 0);
    QTRY_VERIFY(sent(server, QStringLiteral("UPDATE")));
}

void TestSafetyPrompt::importingOnProductionAsks_data() {
    applyingGridEditsOnProductionAsks_data();
}

void TestSafetyPrompt::importingOnProductionAsks() {
    QFETCH(const bool, accept);
    const QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("rows.csv"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("note\nhello\n");
    file.close();

    FakePgServer server;
    describeColumn(server, "note", "f");
    app::Connection connection(production(server.config()));
    QSignalSpy opened(&connection, &app::Connection::opened);
    connection.open(QString());
    QVERIFY(test::waitForCount(opened, 1));

    QWidget window;
    auto* tabs = new QTabWidget(&window);
    auto* status = new QStatusBar(&window);
    ui::DataActions actions(*tabs, *status, window);

    // The dialog is not modal, so it is found by type once it is up.
    QTimer driver;
    connect(&driver, &QTimer::timeout, &driver, [&] {
        auto* dialog = window.findChild<ui::ImportDialog*>();
        if (dialog == nullptr) {
            return;
        }
        if (dialog->filePath().isEmpty()) {
            dialog->setFilePath(path);
        }
        QPushButton* import = dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
        if (import->isEnabled()) {
            driver.stop();
            import->click();
        }
    });
    driver.start(5);

    Answerer answer(accept);
    db::TableQuery target;
    target.schema = QStringLiteral("app");
    target.relation = QStringLiteral("customer");
    actions.importInto(connection, target);

    QVERIFY(!answer.details.isEmpty());
    QVERIFY2(answer.details.first().startsWith(QStringLiteral("COPY")),
             qPrintable(answer.details.first()));
    if (accept) {
        QTRY_VERIFY(sent(server, QStringLiteral("COPY")));
        QTRY_VERIFY(!connection.isImporting());
        return;
    }
    QTest::qWait(50);
    QVERIFY(!connection.isImporting());
    QVERIFY(!sent(server, QStringLiteral("COPY")));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestSafetyPrompt testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_safetyprompt.moc"
