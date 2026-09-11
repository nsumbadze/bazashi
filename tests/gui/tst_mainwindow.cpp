// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QCheckBox>
#include <QFile>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTest>
#include <QTimer>

#include <sqlite3.h>

#include "app/CommandRegistry.h"
#include "app/Settings.h"
#include "app/Sqlite.h"
#include "bazashi/branding.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
#include "ui/ResultTableModel.h"
#include "ui/SettingsDialog.h"

using namespace bazashi;

class TestMainWindow : public QObject {
    Q_OBJECT

private slots:
    void init();
    void constructsWithBrandedTitle();
    void hasACentralWidget();
    void exportIsOfferedOnlyOnceThereIsAResult();
    void reconnectIsRegisteredAndNeedsAConnection();
    void editorPersistenceHonorsIndependentPreferences_data();
    void editorPersistenceHonorsIndependentPreferences();
    void disablingEditorPersistenceImmediatelyForgetsSavedTabs();
    void disabledEditorPersistenceDoesNotRestoreStaleTabs();
    void failedEditorPreferenceWriteIsAnnouncedAndStillStopsSaving();
};

void TestMainWindow::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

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

void TestMainWindow::editorPersistenceHonorsIndependentPreferences_data() {
    QTest::addColumn<bool>("rememberEditors");
    QTest::addColumn<bool>("restoreTabs");
    QTest::addColumn<bool>("keepHistory");
    for (const bool remember : {false, true}) {
        for (const bool restore : {false, true}) {
            for (const bool history : {false, true}) {
                QTest::newRow(qPrintable(QStringLiteral("remember-%1-restore-%2-history-%3")
                                             .arg(remember)
                                             .arg(restore)
                                             .arg(history)))
                    << remember << restore << history;
            }
        }
    }
}

void TestMainWindow::editorPersistenceHonorsIndependentPreferences() {
    QFETCH(bool, rememberEditors);
    QFETCH(bool, restoreTabs);
    QFETCH(bool, keepHistory);
    test::IsolatedHome isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const QString path = app::WorkspaceStore::defaultPath();
    {
        app::WorkspaceStore store;
        QVERIFY(store.open(path).isUsable());
        app::Settings settings(store);
        settings.setRememberSqlEditorContents(rememberEditors);
        settings.setRestoreTabs(restoreTabs);
        settings.setKeepHistory(keepHistory);
    }

    const QString secret = test::uniqueTestPassword();
    const QString sql = QStringLiteral("SELECT '%1';").arg(secret);
    {
        ui::MainWindow window;
        window.restoreWorkspace();
        QCOMPARE(window.tabCount(), 0);
        auto* tab = window.addQueryTab(nullptr, sql);
        QCOMPARE(tab->text(), sql);
        tab->setCursorPosition(9);
        QVERIFY(window.saveWorkspace());
        if (!rememberEditors) {
            sqlite3* rawDatabase = nullptr;
            const int opened = sqlite3_open_v2(
                path.toUtf8().constData(), &rawDatabase, SQLITE_OPEN_READONLY, nullptr);
            const app::sqlite::DatabasePtr database(rawDatabase);
            QCOMPARE(opened, SQLITE_OK);
            sqlite3_stmt* rawStatement = nullptr;
            const int prepared = sqlite3_prepare_v2(
                database.get(), "SELECT sql_text FROM tabs", -1, &rawStatement, nullptr);
            const app::sqlite::StatementPtr statement(rawStatement);
            QCOMPARE(prepared, SQLITE_OK);
            // Bypass WorkspaceStore::tabs(): hiding rows on reads must never
            // make a persistence regression look like a successful opt-out.
            QCOMPARE(sqlite3_step(statement.get()), SQLITE_DONE);

            // Read the actual files as well as the public API. A filter on
            // reads could hide a secret after it had already reached SQLite.
            QVERIFY(QFile::exists(path));
            for (const QString& suffix : {QString(), QStringLiteral("-wal")}) {
                QFile file(path + suffix);
                if (!file.exists()) {
                    continue;
                }
                QVERIFY(file.open(QIODevice::ReadOnly));
                QVERIFY2(!file.readAll().contains(secret.toUtf8()),
                         "SQL editor secret reached the workspace with remembering disabled");
            }
        }
        const auto saved = window.workspace().tabs();
        QCOMPARE(saved.size(), rememberEditors ? 1 : 0);
        if (rememberEditors) {
            QCOMPARE(saved.first().sql, sql);
            QCOMPARE(saved.first().cursorPosition, 9);
        }
    }

    ui::MainWindow restored;
    restored.restoreWorkspace();
    QCOMPARE(restored.tabCount(), rememberEditors && restoreTabs ? 1 : 0);
    if (rememberEditors && restoreTabs) {
        QCOMPARE(restored.tabAt(0)->text(), sql);
    }
}

void TestMainWindow::disablingEditorPersistenceImmediatelyForgetsSavedTabs() {
    test::IsolatedHome isolatedHome;
    QVERIFY(isolatedHome.isValid());
    ui::MainWindow window;
    window.restoreWorkspace();
    const QString sql = QStringLiteral("SELECT '%1';").arg(test::uniqueTestPassword());
    auto* tab = window.addQueryTab(nullptr, sql);
    QVERIFY(window.saveWorkspace());
    QCOMPARE(window.workspace().tabs().size(), 1);

    // Exercise the actual preference control, its Settings object and the
    // window's reaction. An independent Settings instance would miss the
    // signal connection that must forget these tabs immediately.
    for (const bool remember : {false, true, false}) {
        bool changedInDialog = false;
        bool reopenEnabled = false;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = window.findChild<ui::SettingsDialog*>();
            if (dialog == nullptr) {
                return;
            }
            auto* checkbox =
                dialog->findChild<QCheckBox*>(QStringLiteral("rememberSqlEditorContents"));
            auto* reopen = dialog->findChild<QCheckBox*>(QStringLiteral("restoreTabs"));
            if (checkbox != nullptr && reopen != nullptr) {
                checkbox->setChecked(remember);
                changedInDialog = checkbox->isChecked() == remember;
                reopenEnabled = reopen->isEnabled();
            }
            dialog->accept();
        });
        QVERIFY(window.commands().invoke(QStringLiteral("view.settings")));
        QVERIFY(changedInDialog);
        QCOMPARE(reopenEnabled, remember);
        if (!remember) {
            // Before another save, not merely after closing the window.
            QVERIFY(window.workspace().tabs().isEmpty());
        }
        QCOMPARE(tab->text(), sql);
        QVERIFY(window.saveWorkspace());
        QCOMPARE(window.workspace().tabs().size(), remember ? 1 : 0);
    }

    ui::MainWindow restored;
    restored.restoreWorkspace();
    QCOMPARE(restored.tabCount(), 0);
}

void TestMainWindow::disabledEditorPersistenceDoesNotRestoreStaleTabs() {
    test::IsolatedHome isolatedHome;
    QVERIFY(isolatedHome.isValid());
    {
        app::WorkspaceStore store;
        QVERIFY(store.open(app::WorkspaceStore::defaultPath()).isUsable());
        app::Settings settings(store);
        settings.setRememberSqlEditorContents(false);
        // A prior failed removal or a workspace from an older build can
        // contain tabs even when the preference is off. Do not replay them.
        app::TabState tab;
        tab.sql = QStringLiteral("SELECT '%1';").arg(test::uniqueTestPassword());
        QVERIFY(store.replaceTabs({tab}));
    }
    ui::MainWindow restored;
    restored.restoreWorkspace();
    QCOMPARE(restored.tabCount(), 0);
    QVERIFY(restored.workspace().tabs().isEmpty());
}

void TestMainWindow::failedEditorPreferenceWriteIsAnnouncedAndStillStopsSaving() {
    test::IsolatedHome isolatedHome;
    QVERIFY(isolatedHome.isValid());
    ui::MainWindow window;
    window.restoreWorkspace();
    window.addQueryTab(nullptr, QStringLiteral("SELECT '%1';").arg(test::uniqueTestPassword()));
    QVERIFY(window.saveWorkspace());
    QCOMPARE(window.workspace().tabs().size(), 1);

    // Fail only the preference write, leaving ordinary workspace writes
    // available. This avoids permission assumptions or a slow SQLite lock.
    sqlite3* rawDatabase = nullptr;
    const int opened = sqlite3_open_v2(app::WorkspaceStore::defaultPath().toUtf8().constData(),
                                       &rawDatabase,
                                       SQLITE_OPEN_READWRITE,
                                       nullptr);
    const app::sqlite::DatabasePtr database(rawDatabase);
    QCOMPARE(opened, SQLITE_OK);
    QVERIFY(app::sqlite::exec(database.get(), QStringLiteral(R"SQL(
        CREATE TRIGGER reject_privacy_setting BEFORE INSERT ON settings
        WHEN NEW.key = 'workspace.rememberSqlEditorContents'
        BEGIN SELECT RAISE(FAIL, 'test privacy write failure'); END;
    )SQL")));

    bool changedInDialog = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = window.findChild<ui::SettingsDialog*>();
        if (dialog == nullptr) {
            return;
        }
        auto* checkbox = dialog->findChild<QCheckBox*>(QStringLiteral("rememberSqlEditorContents"));
        if (checkbox != nullptr) {
            checkbox->setChecked(false);
            changedInDialog = !checkbox->isChecked();
        }
        dialog->accept();
    });
    QVERIFY(window.commands().invoke(QStringLiteral("view.settings")));
    QVERIFY(changedInDialog);
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("only to this session")));
    QVERIFY(window.workspace().tabs().isEmpty());
    QVERIFY(window.saveWorkspace());
    QVERIFY(window.workspace().tabs().isEmpty());

    // It really did fail to persist: a fresh reader resolves the old value.
    const app::Settings reloaded(window.workspace());
    QVERIFY(reloaded.rememberSqlEditorContents());
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestMainWindow testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_mainwindow.moc"
