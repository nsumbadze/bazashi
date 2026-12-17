// SPDX-License-Identifier: GPL-3.0-or-later
//
// Open and Save for .sql files in the editor, and the large-file mode.

#include <QAbstractButton>
#include <QApplication>
#include <QFile>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include "app/CommandRegistry.h"
#include "app/SqlFile.h"
#include "app/WorkspaceStore.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
#include "ui/SqlEditor.h"

using namespace bazashi;

namespace {

void writeBytes(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(bytes), bytes.size());
}

QByteArray readBytes(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString tabText(const ui::MainWindow& window, const ui::QueryTab* tab) {
    const auto* tabs = window.findChild<QTabWidget*>();
    return tabs->tabText(tabs->indexOf(const_cast<ui::QueryTab*>(tab)));
}

/// Answers the next message box with `button`, and records that one was shown.
void answerNextMessageBox(QObject* context, QMessageBox::StandardButton button, bool* shown) {
    QTimer::singleShot(0, context, [button, shown] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box == nullptr) {
            return;
        }
        *shown = true;
        box->button(button)->click();
    });
}

} // namespace

class TestSqlFileTabs : public QObject {
    Q_OBJECT

private slots:
    void init();

    void commandsAreRegisteredWithShortcuts();
    void openEditAndSaveKeepsTheFileAsItWasLaidOut();
    void openingAnOpenFileBringsItToTheFront();
    void aLargeFileOpensWithoutHighlightingAndOffersTheScript();
    void anOrdinaryFileKeepsHighlightingAndCompletion();
    void closingAnUnsavedFileAsks();
    void fileTabsComeBackFromTheirFilesAndKeepUnsavedEdits();

private:
    std::unique_ptr<QTemporaryDir> m_directory;
    QString path(const QString& name) const { return m_directory->filePath(name); }
};

void TestSqlFileTabs::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    m_directory = std::make_unique<QTemporaryDir>();
    QVERIFY(m_directory->isValid());
}

void TestSqlFileTabs::commandsAreRegisteredWithShortcuts() {
    ui::MainWindow window;
    for (const auto& [id, shortcut] : {std::pair{"file.open", "Ctrl+O"},
                                       std::pair{"file.save", "Ctrl+S"},
                                       std::pair{"file.saveAs", "Ctrl+Shift+S"}}) {
        const app::Command* command = window.commands().find(QString::fromLatin1(id));
        QVERIFY2(command != nullptr, id);
        QCOMPARE(command->defaultShortcut, QString::fromLatin1(shortcut));
    }
    QVERIFY(window.commands().isEnabled(QStringLiteral("file.open")));
    // Nothing to save until there is an editor.
    QVERIFY(!window.commands().isEnabled(QStringLiteral("file.save")));
    window.addQueryTab(nullptr);
    QVERIFY(window.commands().isEnabled(QStringLiteral("file.save")));
    QVERIFY(window.commands().isEnabled(QStringLiteral("file.saveAs")));
}

void TestSqlFileTabs::openEditAndSaveKeepsTheFileAsItWasLaidOut() {
    const QString file = path(QStringLiteral("report.sql"));
    writeBytes(file, "SELECT 'Привет';\r\nSELECT 2;\r\n");

    ui::MainWindow window;
    ui::QueryTab* tab = window.openSqlFile(file);
    QVERIFY(tab != nullptr);
    QCOMPARE(tab->text(), QStringLiteral("SELECT 'Привет';\nSELECT 2;\n"));
    QCOMPARE(tab->filePath(), file);
    QVERIFY(!tab->isModified());
    QCOMPARE(tabText(window, tab), QStringLiteral("report.sql"));

    tab->editor()->moveCursor(QTextCursor::End);
    tab->editor()->insertPlainText(QStringLiteral("SELECT 3;\n"));
    QVERIFY(tab->isModified());
    QCOMPARE(tabText(window, tab), QStringLiteral("report.sql •"));

    QVERIFY(window.saveTab(tab, false));
    QVERIFY(!tab->isModified());
    QCOMPARE(tabText(window, tab), QStringLiteral("report.sql"));
    // The CRLF it came with, not the editor's "\n".
    QCOMPARE(readBytes(file), QByteArray("SELECT 'Привет';\r\nSELECT 2;\r\nSELECT 3;\r\n"));
}

void TestSqlFileTabs::openingAnOpenFileBringsItToTheFront() {
    const QString file = path(QStringLiteral("once.sql"));
    writeBytes(file, "SELECT 1;\n");
    ui::MainWindow window;
    ui::QueryTab* first = window.openSqlFile(file);
    window.addQueryTab(nullptr);
    QCOMPARE(window.tabCount(), 2);
    // Two tabs on one file would each save over the other's edits.
    QCOMPARE(window.openSqlFile(file), first);
    QCOMPARE(window.tabCount(), 2);
    QCOMPARE(window.findChild<QTabWidget*>()->currentWidget(), first);
}

void TestSqlFileTabs::aLargeFileOpensWithoutHighlightingAndOffersTheScript() {
    const QString file = path(QStringLiteral("big.sql"));
    QByteArray body;
    const QByteArray line = "INSERT INTO t VALUES (1, 'some text to fill the file');\n";
    while (body.size() <= app::SqlFile::kLargeBytes) {
        body.append(line);
    }
    writeBytes(file, body);

    ui::MainWindow window;
    window.show();
    ui::QueryTab* tab = window.openSqlFile(file);
    QVERIFY(tab != nullptr);
    QVERIFY(tab->isLargeFile());
    QVERIFY(!tab->editor()->isHighlighting());
    QVERIFY(tab->completer() == nullptr);

    auto* banner = tab->findChild<QWidget*>(QStringLiteral("largeFileBanner"));
    auto* button = tab->findChild<QPushButton*>(QStringLiteral("runAsScript"));
    QVERIFY(banner != nullptr);
    QVERIFY(button != nullptr);
    QVERIFY(banner->isVisible());
    QVERIFY(button->isEnabled());

    QSignalSpy asked(tab, &ui::QueryTab::runAsScriptRequested);
    button->click();
    QCOMPARE(asked.size(), 1);
    QCOMPARE(asked.at(0).at(0).toString(), file);

    // With unsaved edits the file on disk is not what is on screen, and the
    // script would run the wrong thing.
    tab->editor()->insertPlainText(QStringLiteral("-- edit\n"));
    QVERIFY(!button->isEnabled());
    QVERIFY(window.saveTab(tab, false));
    QVERIFY(button->isEnabled());
}

void TestSqlFileTabs::anOrdinaryFileKeepsHighlightingAndCompletion() {
    const QString file = path(QStringLiteral("small.sql"));
    writeBytes(file, "SELECT 1;\n");
    ui::MainWindow window;
    window.show();
    ui::QueryTab* tab = window.openSqlFile(file);
    QVERIFY(tab != nullptr);
    QVERIFY(!tab->isLargeFile());
    QVERIFY(tab->editor()->isHighlighting());
    QVERIFY(!tab->findChild<QWidget*>(QStringLiteral("largeFileBanner"))->isVisible());
}

void TestSqlFileTabs::closingAnUnsavedFileAsks() {
    const QString file = path(QStringLiteral("draft.sql"));
    writeBytes(file, "SELECT 1;\n");
    ui::MainWindow window;
    window.show();
    ui::QueryTab* tab = window.openSqlFile(file);
    QVERIFY(tab != nullptr);

    // Unmodified: closes without a word.
    bool shown = false;
    answerNextMessageBox(&window, QMessageBox::Cancel, &shown);
    QVERIFY(window.closeTabAt(0));
    QTest::qWait(0);
    QVERIFY(!shown);

    tab = window.openSqlFile(file);
    tab->editor()->insertPlainText(QStringLiteral("-- unsaved\n"));

    answerNextMessageBox(&window, QMessageBox::Cancel, &shown);
    QVERIFY(!window.closeTabAt(0));
    QVERIFY(shown);
    QCOMPARE(window.tabCount(), 1);

    shown = false;
    answerNextMessageBox(&window, QMessageBox::Discard, &shown);
    QVERIFY(window.closeTabAt(0));
    QVERIFY(shown);
    QCOMPARE(window.tabCount(), 0);
    QCOMPARE(readBytes(file), QByteArray("SELECT 1;\n"));

    tab = window.openSqlFile(file);
    tab->editor()->insertPlainText(QStringLiteral("-- kept\n"));
    shown = false;
    answerNextMessageBox(&window, QMessageBox::Save, &shown);
    QVERIFY(window.closeTabAt(0));
    QVERIFY(shown);
    QCOMPARE(readBytes(file), QByteArray("-- kept\nSELECT 1;\n"));
}

void TestSqlFileTabs::fileTabsComeBackFromTheirFilesAndKeepUnsavedEdits() {
    test::IsolatedHome isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const QString saved = path(QStringLiteral("saved.sql"));
    const QString edited = path(QStringLiteral("edited.sql"));
    const QString vanished = path(QStringLiteral("vanished.sql"));
    writeBytes(saved, "SELECT 'saved';\n");
    writeBytes(edited, "SELECT 'edited';\n");
    writeBytes(vanished, "SELECT 'vanished';\n");

    {
        ui::MainWindow window;
        window.restoreWorkspace();
        QVERIFY(window.openSqlFile(saved) != nullptr);
        ui::QueryTab* changed = window.openSqlFile(edited);
        changed->editor()->insertPlainText(QStringLiteral("-- not saved\n"));
        QVERIFY(window.openSqlFile(vanished) != nullptr);
        QVERIFY(window.saveWorkspace());

        // The saved file is its own record: only the path went in.
        const QList<app::TabState> stored = window.workspace().tabs();
        QCOMPARE(stored.size(), 3);
        QCOMPARE(stored.at(0).filePath, saved);
        QVERIFY(stored.at(0).sql.isEmpty());
        QCOMPARE(stored.at(1).sql, QStringLiteral("-- not saved\nSELECT 'edited';\n"));
    }

    // Changed on disk while the application was closed: the file wins.
    writeBytes(saved, "SELECT 'changed on disk';\n");
    QVERIFY(QFile::remove(vanished));

    ui::MainWindow restored;
    restored.restoreWorkspace();
    QCOMPARE(restored.tabCount(), 2);
    auto* tabs = restored.findChild<QTabWidget*>();
    auto* first = qobject_cast<ui::QueryTab*>(tabs->widget(0));
    auto* second = qobject_cast<ui::QueryTab*>(tabs->widget(1));
    QVERIFY(first != nullptr);
    QVERIFY(second != nullptr);
    QCOMPARE(first->filePath(), saved);
    QCOMPARE(first->text(), QStringLiteral("SELECT 'changed on disk';\n"));
    QVERIFY(!first->isModified());
    QCOMPARE(second->filePath(), edited);
    QCOMPARE(second->text(), QStringLiteral("-- not saved\nSELECT 'edited';\n"));
    QVERIFY(second->isModified());
    QCOMPARE(tabText(restored, second), QStringLiteral("edited.sql •"));
}

QTEST_MAIN(TestSqlFileTabs)
#include "tst_sqlfiletabs.moc"
