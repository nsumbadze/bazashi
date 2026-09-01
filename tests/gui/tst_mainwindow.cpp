// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QTest>

#include "app/CommandRegistry.h"
#include "bazashi/branding.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
#include "ui/ResultTableModel.h"

class TestMainWindow : public QObject {
    Q_OBJECT

private slots:
    void constructsWithBrandedTitle();
    void hasACentralWidget();
    void exportIsOfferedOnlyOnceThereIsAResult();
    void reconnectIsRegisteredAndNeedsAConnection();
};

void TestMainWindow::constructsWithBrandedTitle() {
    // The title comes from the generated branding header. If someone hardcodes
    // a product name in a widget, renaming stops being a one-line change --
    // which is exactly what cmake/Branding.cmake exists to prevent.
    bazashi::ui::MainWindow window;
    QCOMPARE(window.windowTitle(), QString::fromUtf8(bazashi::branding::kDisplayName));
}

void TestMainWindow::hasACentralWidget() {
    bazashi::ui::MainWindow window;
    QVERIFY(window.centralWidget() != nullptr);
}

void TestMainWindow::exportIsOfferedOnlyOnceThereIsAResult() {
    bazashi::ui::MainWindow window;
    const QString id = QStringLiteral("data.export");

    // In the registry rather than wired straight to a menu: with no menu bar,
    // a command that is not registered is reachable by nothing at all.
    QVERIFY2(window.commands().find(id) != nullptr, "export is missing from the command registry");
    QVERIFY2(!window.commands().isEnabled(id), "with no tab open there is nothing to export");

    auto* tab = window.addQueryTab(nullptr);
    QVERIFY(tab != nullptr);
    QVERIFY2(!window.commands().isEnabled(id), "a console that has not run anything has no result");

    // Columns, not rows: a statement that legitimately returned nothing is
    // still a result, and a header-only file is the honest record of it.
    tab->resultModel()->beginResult({bazashi::db::ColumnMeta{.name = QStringLiteral("id")}});
    QVERIFY(window.commands().isEnabled(id));
}

void TestMainWindow::reconnectIsRegisteredAndNeedsAConnection() {
    bazashi::ui::MainWindow window;
    const QString id = QStringLiteral("connection.reconnect");

    // Refresh reloads the schema of a connection that is up; this is for one
    // that is not. Without it, a connection that dropped could only be
    // recovered by quitting, because every other command on it is disabled
    // while it is closed.
    const bazashi::app::Command* command = window.commands().find(id);
    QVERIFY2(command != nullptr, "reconnect is missing from the command registry");
    QVERIFY2(!command->defaultShortcut.isEmpty(), "reconnect needs a key of its own");
    QVERIFY(!window.commands().isEnabled(id));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestMainWindow testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_mainwindow.moc"
