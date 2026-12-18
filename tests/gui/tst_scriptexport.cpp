// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exporting the results of a SQL file's run.
//
// A run keeps its newest SELECT results as grids, each the first rows of what
// the statement returned. What is checked here is the way from those grids to
// files: the names say which line of which file a result came from, a result
// the run cut short says so before a file is chosen, and every file is written
// the way any export is -- through QSaveFile, owner-only.
//
// Nothing here reaches a server. ScriptTab::onProgress is public so that a
// panel can be shown results without one, and that is how they arrive here.

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <functional>
#include <memory>

#include "app/CommandRegistry.h"
#include "db/api/ScriptRun.h"
#include "support/TestSupport.h"
#include "ui/DataActions.h"
#include "ui/ExportDialog.h"
#include "ui/MainWindow.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/ScriptTab.h"

#include <unistd.h>

using namespace bazashi;

namespace {

db::ScriptResult resultOf(qint64 line,
                          qint64 ordinal,
                          const QList<QPair<QString, QString>>& rows,
                          bool truncated = false) {
    db::ScriptResult result;
    result.line = line;
    result.ordinal = ordinal;
    result.columns = {db::ColumnMeta{.name = QStringLiteral("id")},
                      db::ColumnMeta{.name = QStringLiteral("name")}};
    auto chunk = std::make_shared<db::ResultChunk>(2);
    for (const auto& row : rows) {
        const QByteArray id = row.first.toUtf8();
        chunk->appendValue(id.constData(), static_cast<int>(id.size()), false);
        if (row.second.isNull()) {
            chunk->appendNull();
        } else {
            const QByteArray name = row.second.toUtf8();
            chunk->appendValue(name.constData(), static_cast<int>(name.size()), false);
        }
    }
    result.chunks.push_back(chunk);
    result.rowsKept = static_cast<quint64>(rows.size());
    result.truncated = truncated;
    return result;
}

QString contentsOf(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QStringLiteral("<<unreadable: %1>>").arg(file.errorString());
    }
    return QString::fromUtf8(file.readAll());
}

bool isOwnerOnly(const QString& path) {
    const QFileDevice::Permissions permissions = QFile::permissions(path);
    return permissions.testFlag(QFileDevice::ReadOwner) &&
           !permissions.testFlag(QFileDevice::ReadGroup) &&
           !permissions.testFlag(QFileDevice::ReadOther) &&
           !permissions.testFlag(QFileDevice::WriteGroup) &&
           !permissions.testFlag(QFileDevice::WriteOther);
}

/// Calls `then` with the first visible top-level widget of type T, as soon as
/// there is one. Polls, because the dialogs here open from inside event loops
/// the test does not own; gives up after a few seconds so a dialog that never
/// appears fails the test instead of hanging it.
template<typename T>
void whenShown(QObject* context, std::function<void(T&)> then) {
    auto* timer = new QTimer(context);
    timer->setInterval(5);
    auto tries = std::make_shared<int>(0);
    QObject::connect(timer, &QTimer::timeout, context, [timer, tries, then = std::move(then)] {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (auto* found = qobject_cast<T*>(widget); found != nullptr && found->isVisible()) {
                timer->stop();
                timer->deleteLater();
                then(*found);
                return;
            }
        }
        if (++*tries > 1000) {
            timer->stop();
            timer->deleteLater();
        }
    });
    timer->start();
}

/// Answers the next message box with `button`, keeping what it said.
void answerNextMessageBox(QObject* context, QMessageBox::StandardButton button, QString* text) {
    whenShown<QMessageBox>(context, [button, text](QMessageBox& box) {
        *text = box.text();
        box.button(button)->click();
    });
}

QStringList formatsOffered(const ui::ExportDialog& dialog) {
    for (const QComboBox* box : dialog.findChildren<QComboBox*>()) {
        if (box->findText(QStringLiteral("CSV")) >= 0) {
            QStringList names;
            for (int index = 0; index < box->count(); ++index) {
                names.append(box->itemText(index));
            }
            return names;
        }
    }
    return {};
}

QPushButton* copyButton(const ui::ExportDialog& dialog) {
    for (auto* button : dialog.findChildren<QPushButton*>()) {
        if (button->text() == QStringLiteral("Copy")) {
            return button;
        }
    }
    return nullptr;
}

/// One way of filling in the dialog: a format and the choices that go with it.
struct Choices {
    db::ExportFormat format = db::ExportFormat::Csv;
    /// CSV's separator, as the dialog stores it. Empty leaves the default.
    QString delimiter;
    bool header = true;
    /// Leave the first column out.
    bool onlyName = false;
};

void choose(ui::ExportDialog& dialog, const Choices& choices) {
    dialog.setFormat(choices.format);
    for (auto* combo : dialog.findChildren<QComboBox*>()) {
        if (!choices.delimiter.isEmpty() &&
            combo->itemText(0).startsWith(QStringLiteral("Comma"))) {
            combo->setCurrentIndex(combo->findData(choices.delimiter));
        }
    }
    dialog.findChild<QCheckBox*>()->setChecked(choices.header);
    for (auto* edit : dialog.findChildren<QLineEdit*>()) {
        if (edit->placeholderText() == QStringLiteral("schema.table")) {
            edit->setText(QStringLiteral("public.report"));
        }
    }
    if (choices.onlyName) {
        dialog.findChild<QListWidget*>()->item(0)->setCheckState(Qt::Unchecked);
    }
}

/// The window a DataActions reports to, without a MainWindow around it.
struct Surface {
    QWidget window;
    QTabWidget* tabs = new QTabWidget(&window);
    QStatusBar* status = new QStatusBar(&window);
    ui::DataActions actions{*tabs, *status, window};
};

} // namespace

class TestScriptExport : public QObject {
    Q_OBJECT

private slots:
    void init();

    void theResultInFrontIsTheOneExported();
    void aScriptResultIsNamedForItsLineAndSaysItWasCut();
    void aScriptResultTabIsTitledByWhatItReads();
    void theRightClickMenuOffersExport();
    void theButtonsByTheResultsAskForExport();

    void exportAllWritesOneOwnerOnlyFilePerResult();
    void exportAllAsksOnceBeforeReplacingAndNoWritesNothing();
    void exportAllAsksOnceBeforeReplacingAndYesReplaces();
    void aFailurePartwayKeepsTheFilesWrittenBeforeIt();
    void exportAllIsEnabledOnlyForAScriptWithResults();

    void copyPutsTheExportOnTheClipboard_data();
    void copyPutsTheExportOnTheClipboard();
    void copyAllPutsEveryResultUnderItsName_data();
    void copyAllPutsEveryResultUnderItsName();
    void copyAllAsJsonIsOneObjectKeyedByName();

private:
    std::unique_ptr<QTemporaryDir> m_directory;
    std::unique_ptr<test::IsolatedHome> m_home;
    QString m_script;

    [[nodiscard]] ui::ScriptTab* addScriptTab(Surface& surface) const;
    /// A tab holding three results: lines 3 and 7, and a second one on 7.
    [[nodiscard]] ui::ScriptTab* addThreeResults(Surface& surface) const;
    /// Runs Export all results into `folder`, answering the dialog in CSV.
    static void exportAllTo(Surface& surface, const QString& folder, QString* notes = nullptr);
    /// Runs Export all results in `format` and presses Copy, with no folder.
    /// Returns whether Copy was enabled.
    static bool copyAll(Surface& surface, db::ExportFormat format, QString* notes = nullptr);
    /// Runs Export all results in `format` into `folder`, answering every
    /// question with Yes.
    static void exportAllAs(Surface& surface, db::ExportFormat format, const QString& folder);
};

void TestScriptExport::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    m_home = std::make_unique<test::IsolatedHome>();
    QVERIFY(m_home->isValid());
    m_directory = std::make_unique<QTemporaryDir>();
    QVERIFY(m_directory->isValid());
    m_script = m_directory->filePath(QStringLiteral("report.v2.sql"));
    QFile file(m_script);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("SELECT 1;\n") > 0);
}

ui::ScriptTab* TestScriptExport::addScriptTab(Surface& surface) const {
    auto* tab = new ui::ScriptTab(
        nullptr,
        m_script,
        [](const db::ConnectionConfig&, QObject*, const std::function<void(const QString&)>&) {},
        surface.tabs);
    surface.tabs->addTab(tab, QStringLiteral("report.v2.sql"));
    surface.tabs->setCurrentWidget(tab);
    return tab;
}

void TestScriptExport::theResultInFrontIsTheOneExported() {
    Surface surface;
    ui::ScriptTab* tab = addScriptTab(surface);
    QVERIFY(!tab->currentResult().has_value());
    QVERIFY(surface.actions.currentResultModel() == nullptr);

    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("1"), QStringLiteral("one")}}));
    progress.results.push_back(resultOf(7, 2, {{QStringLiteral("2"), QStringLiteral("two")}}));
    tab->onProgress(progress);

    auto* results = tab->findChild<QTabWidget*>();
    QVERIFY(results != nullptr);
    QCOMPARE(results->count(), 2);
    results->setCurrentIndex(0);
    QVERIFY(tab->currentResult().has_value());
    QCOMPARE(tab->currentResult()->line, 3);
    QCOMPARE(surface.actions.currentResultModel(), tab->currentResult()->model);
    results->setCurrentIndex(1);
    QCOMPARE(tab->currentResult()->line, 7);
    QCOMPARE(tab->currentResult()->ordinal, 2);
    QCOMPARE(surface.actions.currentResultModel(), tab->currentResult()->model);
}

void TestScriptExport::aScriptResultIsNamedForItsLineAndSaysItWasCut() {
    if (::geteuid() == 0) {
        QSKIP("running as root, where file permissions do not restrain anything");
    }
    Surface surface;
    ui::ScriptTab* tab = addScriptTab(surface);
    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("1"), QStringLiteral("one")}}));
    progress.results.push_back(
        resultOf(12,
                 4,
                 {{QStringLiteral("2"), QStringLiteral("two")}, {QStringLiteral("3"), QString()}},
                 true));
    tab->onProgress(progress);
    tab->findChild<QTabWidget*>()->setCurrentIndex(1);

    const QString target = m_directory->filePath(QStringLiteral("out.csv"));
    QString suggested;
    QString notes;
    bool tableOffered = true;
    whenShown<ui::ExportDialog>(&surface.window, [&](ui::ExportDialog& dialog) {
        suggested = QFileInfo(dialog.filePath()).fileName();
        notes = dialog.summaryText();
        // No relation behind it, so no whole-table choice: only loaded rows.
        tableOffered = dialog.exportsWholeTable();
        dialog.setFilePath(target);
        dialog.accept();
    });
    surface.actions.exportResult();

    QCOMPARE(suggested, QStringLiteral("report.v2-line-12.csv"));
    QVERIFY2(notes.contains(QStringLiteral("kept only the first 2 rows")), qPrintable(notes));
    QVERIFY(!tableOffered);
    QCOMPARE(contentsOf(target), QStringLiteral("id,name\n2,two\n3,\n"));
    QVERIFY(isOwnerOnly(target));
    QVERIFY2(surface.status->currentMessage().contains(target),
             qPrintable(surface.status->currentMessage()));

    // A result that was not cut says nothing about it.
    tab->findChild<QTabWidget*>()->setCurrentIndex(0);
    whenShown<ui::ExportDialog>(&surface.window, [&](ui::ExportDialog& dialog) {
        suggested = QFileInfo(dialog.filePath()).fileName();
        notes = dialog.summaryText();
        dialog.reject();
    });
    surface.actions.exportResult();
    QCOMPARE(suggested, QStringLiteral("report.v2-line-3.csv"));
    QVERIFY2(!notes.contains(QStringLiteral("kept only")), qPrintable(notes));
}

void TestScriptExport::aScriptResultTabIsTitledByWhatItReads() {
    Surface surface;
    ui::ScriptTab* tab = addScriptTab(surface);
    db::ScriptProgress progress;
    db::ScriptResult joined =
        resultOf(7, 4, {{QStringLiteral("1"), QStringLiteral("one")}}, /*truncated=*/true);
    joined.statementHead = "SELECT * FROM app.\"R&D\" r JOIN users u ON u.id = r.owner";
    progress.results.push_back(joined);
    db::ScriptResult cut = resultOf(9, 5, {{QStringLiteral("2"), QStringLiteral("two")}});
    cut.statementHead = "SELECT '<img src=\"http://elsewhere/x\">' FROM changes WHERE";
    cut.statementCut = true;
    progress.results.push_back(cut);
    // A result without its statement still has its line.
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("3"), QStringLiteral("three")}}));
    tab->onProgress(progress);

    auto* results = tab->findChild<QTabWidget*>();
    QVERIFY(results != nullptr);
    QCOMPARE(results->count(), 3);
    // The statement's number and what it reads. An ampersand in a name is
    // doubled, or the tab would show "RD" with the D underlined.
    QCOMPARE(results->tabText(0), QStringLiteral("4 \u00b7 R&&D + users"));
    QCOMPARE(results->tabText(1), QStringLiteral("5 \u00b7 changes"));
    QCOMPARE(results->tabText(2), QStringLiteral("Line 3"));

    // The tooltip keeps the line, says when rows were cut, and quotes the
    // statement -- escaped, so markup in it is shown rather than fetched.
    const QString first = results->tabToolTip(0);
    QVERIFY2(first.startsWith(QStringLiteral("Line 7, statement 4\nOnly the first 1 rows are "
                                             "kept.\nSELECT * FROM app.")),
             qPrintable(first));
    const QString second = results->tabToolTip(1);
    QVERIFY2(second.startsWith(QStringLiteral("Line 9, statement 5\nSELECT '")),
             qPrintable(second));
    QVERIFY2(!second.contains(QStringLiteral("<img")), qPrintable(second));
    QVERIFY2(second.contains(QStringLiteral("&lt;img")), qPrintable(second));
    QVERIFY2(second.endsWith(QStringLiteral("WHERE\u2026")), qPrintable(second));
    QCOMPARE(results->tabToolTip(2), QStringLiteral("Line 3, statement 1"));
}

void TestScriptExport::theRightClickMenuOffersExport() {
    Surface surface;
    ui::ScriptTab* tab = addScriptTab(surface);
    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("1"), QStringLiteral("one")}}));
    tab->onProgress(progress);
    auto* grid = tab->findChild<ui::ResultGrid*>();
    QVERIFY(grid != nullptr);

    int requested = 0;
    int requestedAll = 0;
    connect(tab, &ui::ScriptTab::exportRequested, this, [&requested] { ++requested; });
    connect(tab, &ui::ScriptTab::exportAllRequested, this, [&requestedAll] { ++requestedAll; });
    QStringList titles;
    whenShown<QMenu>(&surface.window, [&](QMenu& menu) {
        for (const QAction* action : menu.actions()) {
            if (!action->isSeparator()) {
                titles.append(action->text());
            }
        }
        menu.actions().front()->trigger();
        menu.close();
    });
    emit grid->customContextMenuRequested(QPoint(5, 5));
    QCOMPARE(titles.value(0), QStringLiteral("Export result\u2026"));
    QCOMPARE(requested, 1);

    // Export all sits next to it.
    QCOMPARE(titles.value(1), QStringLiteral("Export all results\u2026"));
    whenShown<QMenu>(&surface.window, [&](QMenu& menu) {
        menu.actions().at(1)->trigger();
        menu.close();
    });
    emit grid->customContextMenuRequested(QPoint(5, 5));
    QCOMPARE(requestedAll, 1);
    QCOMPARE(requested, 1);
}

ui::ScriptTab* TestScriptExport::addThreeResults(Surface& surface) const {
    ui::ScriptTab* tab = addScriptTab(surface);
    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("1"), QStringLiteral("one")}}));
    progress.results.push_back(
        resultOf(7,
                 2,
                 {{QStringLiteral("2"), QStringLiteral("two")}, {QStringLiteral("3"), QString()}},
                 true));
    progress.results.push_back(resultOf(7, 3, {{QStringLiteral("4"), QString()}}));
    tab->onProgress(progress);
    return tab;
}

void TestScriptExport::exportAllTo(Surface& surface, const QString& folder, QString* notes) {
    whenShown<ui::ExportDialog>(&surface.window, [folder, notes](ui::ExportDialog& dialog) {
        if (notes != nullptr) {
            *notes = dialog.summaryText();
        }
        dialog.setFormat(db::ExportFormat::Csv);
        dialog.setFilePath(folder);
        dialog.accept();
    });
    surface.actions.exportAllResults();
}

void TestScriptExport::theButtonsByTheResultsAskForExport() {
    Surface surface;
    surface.window.show();
    ui::ScriptTab* tab = addScriptTab(surface);
    auto* exportOne = tab->findChild<QToolButton*>(QStringLiteral("resultExport"));
    auto* exportAll = tab->findChild<QToolButton*>(QStringLiteral("resultExportAll"));
    QVERIFY(exportOne != nullptr);
    QVERIFY(exportAll != nullptr);
    QVERIFY(exportOne->toolTip().contains(QStringLiteral("Ctrl+Shift+E")));
    QVERIFY(exportAll->toolTip().contains(QStringLiteral("Ctrl+Alt+E")));
    // Before the run has kept anything there is nothing to export, and the
    // buttons are not there at all.
    QVERIFY(!exportOne->isVisible());
    QVERIFY(!exportAll->isVisible());
    QVERIFY(!exportOne->isEnabled());
    QVERIFY(!exportAll->isEnabled());

    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("1"), QStringLiteral("one")}}));
    progress.results.push_back(resultOf(7, 2, {{QStringLiteral("2"), QStringLiteral("two")}}));
    tab->onProgress(progress);
    QVERIFY(exportOne->isVisible());
    QVERIFY(exportAll->isVisible());
    QVERIFY(exportOne->isEnabled());
    QVERIFY(exportAll->isEnabled());

    // The same signals as the menu, so the window's one route does the rest.
    int requested = 0;
    int requestedAll = 0;
    connect(tab, &ui::ScriptTab::exportRequested, this, [&requested] { ++requested; });
    connect(tab, &ui::ScriptTab::exportAllRequested, this, [&requestedAll] { ++requestedAll; });
    exportOne->click();
    QCOMPARE(requested, 1);
    QCOMPARE(requestedAll, 0);
    exportAll->click();
    QCOMPARE(requested, 1);
    QCOMPARE(requestedAll, 1);
}

void TestScriptExport::exportAllWritesOneOwnerOnlyFilePerResult() {
    if (::geteuid() == 0) {
        QSKIP("running as root, where file permissions do not restrain anything");
    }
    Surface surface;
    ui::ScriptTab* tab = addScriptTab(surface);
    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("1"), QStringLiteral("one")}}));
    progress.results.push_back(
        resultOf(7,
                 2,
                 {{QStringLiteral("2"), QStringLiteral("two")}, {QStringLiteral("3"), QString()}},
                 true));
    progress.results.push_back(resultOf(7, 3, {{QStringLiteral("4"), QString()}}));
    // Four more finished in the run and were dropped before this report.
    progress.resultsNotKept = 4;
    tab->onProgress(progress);
    QCOMPARE(tab->resultsNotKept(), 4);

    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    QString notes;
    QStringList formats;
    QString title;
    bool columnsShown = true;
    whenShown<ui::ExportDialog>(&surface.window, [&](ui::ExportDialog& dialog) {
        notes = dialog.summaryText();
        formats = formatsOffered(dialog);
        title = dialog.windowTitle();
        columnsShown = dialog.findChild<QListWidget*>()->isVisibleTo(&dialog);
        dialog.setFilePath(folder.path());
        dialog.accept();
    });
    surface.actions.exportAllResults();

    QCOMPARE(title, QStringLiteral("Export all results"));
    // One table name cannot fit every result, so there are no INSERTs.
    QVERIFY2(!formats.isEmpty() && !formats.contains(QStringLiteral("SQL INSERT statements")),
             qPrintable(formats.join(QLatin1Char(','))));
    QVERIFY(formats.contains(QStringLiteral("JSON")));
    // Every format the single export offers but SQL INSERT, the pretty one included.
    QVERIFY(formats.contains(QStringLiteral("Pretty (text table)")));
    QVERIFY(!columnsShown);
    QVERIFY2(notes.contains(QStringLiteral("3 results will be written")), qPrintable(notes));
    QVERIFY2(notes.contains(QStringLiteral("1 of them was cut to its first rows")),
             qPrintable(notes));
    QVERIFY2(notes.contains(QStringLiteral("4 more that are not written")), qPrintable(notes));

    const QDir directory(folder.path());
    QCOMPARE(directory.entryList(QDir::Files, QDir::Name),
             QStringList({QStringLiteral("report.v2-line-3.csv"),
                          QStringLiteral("report.v2-line-7-statement-2.csv"),
                          QStringLiteral("report.v2-line-7-statement-3.csv")}));
    QCOMPARE(contentsOf(directory.filePath(QStringLiteral("report.v2-line-3.csv"))),
             QStringLiteral("id,name\n1,one\n"));
    QCOMPARE(contentsOf(directory.filePath(QStringLiteral("report.v2-line-7-statement-2.csv"))),
             QStringLiteral("id,name\n2,two\n3,\n"));
    QCOMPARE(contentsOf(directory.filePath(QStringLiteral("report.v2-line-7-statement-3.csv"))),
             QStringLiteral("id,name\n4,\n"));
    for (const QString& name : directory.entryList(QDir::Files)) {
        QVERIFY2(isOwnerOnly(directory.filePath(name)), qPrintable(name));
    }
    QCOMPARE(surface.status->currentMessage(),
             QStringLiteral("Wrote 3 results (4 rows) to %1").arg(folder.path()));

    // JSON names the files for JSON.
    QTemporaryDir json;
    QVERIFY(json.isValid());
    whenShown<ui::ExportDialog>(&surface.window, [&](ui::ExportDialog& dialog) {
        dialog.setFormat(db::ExportFormat::Json);
        dialog.setFilePath(json.path());
        dialog.accept();
    });
    surface.actions.exportAllResults();
    QCOMPARE(QDir(json.path()).entryList(QDir::Files, QDir::Name).value(0),
             QStringLiteral("report.v2-line-3.json"));
}

void TestScriptExport::exportAllAsksOnceBeforeReplacingAndNoWritesNothing() {
    Surface surface;
    static_cast<void>(addThreeResults(surface));
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QDir directory(folder.path());
    const QString old = directory.filePath(QStringLiteral("report.v2-line-3.csv"));
    {
        QFile file(old);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("old\n") > 0);
    }

    QString asked;
    answerNextMessageBox(&surface.window, QMessageBox::No, &asked);
    exportAllTo(surface, folder.path());

    QVERIFY2(asked.contains(QStringLiteral("1 of the 3 files already exists")), qPrintable(asked));
    QCOMPARE(contentsOf(old), QStringLiteral("old\n"));
    // No writes nothing: not the file that exists, and not the others either.
    QCOMPARE(directory.entryList(QDir::Files), QStringList{QStringLiteral("report.v2-line-3.csv")});
    QVERIFY(surface.status->currentMessage().isEmpty());
}

void TestScriptExport::exportAllAsksOnceBeforeReplacingAndYesReplaces() {
    if (::geteuid() == 0) {
        QSKIP("running as root, where file permissions do not restrain anything");
    }
    Surface surface;
    static_cast<void>(addThreeResults(surface));
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QDir directory(folder.path());
    for (const QString& name : {QStringLiteral("report.v2-line-3.csv"),
                                QStringLiteral("report.v2-line-7-statement-3.csv")}) {
        QFile file(directory.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("old\n") > 0);
        // Readable by everyone, as an old file may well be. Replacing it must
        // not keep that.
        QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                    QFileDevice::ReadGroup | QFileDevice::ReadOther));
    }

    int asked = 0;
    QString text;
    whenShown<QMessageBox>(&surface.window, [&](QMessageBox& box) {
        ++asked;
        text = box.text();
        box.button(QMessageBox::Yes)->click();
    });
    exportAllTo(surface, folder.path());

    QCOMPARE(asked, 1);
    QVERIFY2(text.contains(QStringLiteral("2 of the 3 files already exist")), qPrintable(text));
    QCOMPARE(directory.entryList(QDir::Files).size(), 3);
    QCOMPARE(contentsOf(directory.filePath(QStringLiteral("report.v2-line-3.csv"))),
             QStringLiteral("id,name\n1,one\n"));
    for (const QString& name : directory.entryList(QDir::Files)) {
        QVERIFY2(isOwnerOnly(directory.filePath(name)), qPrintable(name));
    }
    QVERIFY(surface.status->currentMessage().startsWith(QStringLiteral("Wrote 3 results")));
}

void TestScriptExport::aFailurePartwayKeepsTheFilesWrittenBeforeIt() {
    Surface surface;
    static_cast<void>(addThreeResults(surface));
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QDir directory(folder.path());
    // A folder where the second file should go: QSaveFile refuses to write
    // over a directory, which is a failure no permission bit can fake away
    // when the tests run as root.
    QVERIFY(directory.mkdir(QStringLiteral("report.v2-line-7-statement-2.csv")));

    QString asked;
    QString reported;
    whenShown<QMessageBox>(&surface.window, [&](QMessageBox& question) {
        asked = question.text();
        question.button(QMessageBox::Yes)->click();
        answerNextMessageBox(&surface.window, QMessageBox::Ok, &reported);
    });
    exportAllTo(surface, folder.path());

    QVERIFY2(asked.contains(QStringLiteral("1 of the 3 files")), qPrintable(asked));
    QVERIFY2(reported.contains(QStringLiteral("line 7 (statement 2)")), qPrintable(reported));
    QVERIFY2(reported.contains(QStringLiteral("1 file was written before it")),
             qPrintable(reported));
    // The first stays, whole; the third was never started.
    QCOMPARE(contentsOf(directory.filePath(QStringLiteral("report.v2-line-3.csv"))),
             QStringLiteral("id,name\n1,one\n"));
    QVERIFY(
        !QFileInfo::exists(directory.filePath(QStringLiteral("report.v2-line-7-statement-3.csv"))));
    QVERIFY(!surface.status->currentMessage().startsWith(QStringLiteral("Wrote")));
}

void TestScriptExport::exportAllIsEnabledOnlyForAScriptWithResults() {
    ui::MainWindow window;
    const QString id = QStringLiteral("data.exportAll");
    const app::Command* command = window.commands().find(id);
    QVERIFY(command != nullptr);
    QCOMPARE(command->defaultShortcut, QStringLiteral("Ctrl+Alt+E"));
    QVERIFY(!window.commands().isEnabled(id));

    auto* tabs = window.findChild<QTabWidget*>();
    QVERIFY(tabs != nullptr);
    auto* script = new ui::ScriptTab(
        nullptr,
        m_script,
        [](const db::ConnectionConfig&, QObject*, const std::function<void(const QString&)>&) {},
        tabs);
    tabs->setCurrentIndex(tabs->addTab(script, QStringLiteral("report.v2.sql")));
    // A script with no results yet has nothing to export.
    QVERIFY(!window.commands().isEnabled(id));

    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("1"), QStringLiteral("one")}}));
    script->onProgress(progress);
    QVERIFY(window.commands().isEnabled(id));
    QVERIFY(window.commands().isEnabled(QStringLiteral("data.export")));

    // A console holds one result; there is no "all" to export there.
    window.addQueryTab(nullptr);
    QVERIFY(qobject_cast<ui::ScriptTab*>(tabs->currentWidget()) == nullptr);
    QVERIFY(!window.commands().isEnabled(id));
    QVERIFY(!window.commands().invoke(id));
}

void TestScriptExport::copyPutsTheExportOnTheClipboard_data() {
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("delimiter");
    QTest::addColumn<bool>("header");
    QTest::addColumn<bool>("onlyName");

    const auto csv = static_cast<int>(db::ExportFormat::Csv);
    QTest::newRow("csv") << csv << QString() << true << false;
    QTest::newRow("csv, semicolon, no header") << csv << QStringLiteral(";") << false << false;
    QTest::newRow("csv, tab, one column") << csv << QStringLiteral("\t") << true << true;
    QTest::newRow("json") << static_cast<int>(db::ExportFormat::Json) << QString() << true << false;
    QTest::newRow("json, one column")
        << static_cast<int>(db::ExportFormat::Json) << QString() << true << true;
    QTest::newRow("sql") << static_cast<int>(db::ExportFormat::SqlInsert) << QString() << true
                         << false;
    QTest::newRow("pretty") << static_cast<int>(db::ExportFormat::Pretty) << QString() << true
                            << false;
}

void TestScriptExport::copyPutsTheExportOnTheClipboard() {
    // Export to a file and Copy with the same choices, through DataActions
    // both times, and the clipboard must hold the file's text exactly.
    QFETCH(int, format);
    QFETCH(QString, delimiter);
    QFETCH(bool, header);
    QFETCH(bool, onlyName);
    const Choices choices{.format = static_cast<db::ExportFormat>(format),
                          .delimiter = delimiter,
                          .header = header,
                          .onlyName = onlyName};

    Surface surface;
    ui::ScriptTab* tab = addScriptTab(surface);
    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3,
                                        1,
                                        {{QStringLiteral("1"), QStringLiteral("one, \"quoted\"")},
                                         {QStringLiteral("2"), QString()}}));
    tab->onProgress(progress);

    const QString target = m_directory->filePath(QStringLiteral("out"));
    whenShown<ui::ExportDialog>(&surface.window, [&](ui::ExportDialog& dialog) {
        choose(dialog, choices);
        dialog.setFilePath(target);
        dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
    });
    surface.actions.exportResult();
    const QString file = contentsOf(target);
    QVERIFY(!file.isEmpty());
    QVERIFY2(surface.status->currentMessage().startsWith(QStringLiteral("Wrote")),
             qPrintable(surface.status->currentMessage()));

    QApplication::clipboard()->setText(QStringLiteral("untouched"));
    bool copyEnabled = false;
    whenShown<ui::ExportDialog>(&surface.window, [&](ui::ExportDialog& dialog) {
        choose(dialog, choices);
        // No file is needed for the clipboard.
        dialog.setFilePath(QString());
        copyEnabled = copyButton(dialog)->isEnabled();
        copyButton(dialog)->click();
    });
    surface.actions.exportResult();

    QVERIFY(copyEnabled);
    QCOMPARE(QApplication::clipboard()->text(), file);
    QCOMPARE(surface.status->currentMessage(), QStringLiteral("Copied 2 rows to the clipboard"));
    // Nothing went to disk on the way.
    QCOMPARE(QDir(m_directory->path()).entryList(QDir::Files).size(), 2);
}

bool TestScriptExport::copyAll(Surface& surface, db::ExportFormat format, QString* notes) {
    bool enabled = false;
    whenShown<ui::ExportDialog>(&surface.window,
                                [format, notes, &enabled](ui::ExportDialog& dialog) {
                                    if (notes != nullptr) {
                                        *notes = dialog.summaryText();
                                    }
                                    dialog.setFormat(format);
                                    // The clipboard needs no folder.
                                    dialog.setFilePath(QString());
                                    enabled = copyButton(dialog)->isEnabled();
                                    copyButton(dialog)->click();
                                });
    surface.actions.exportAllResults();
    return enabled;
}

void TestScriptExport::exportAllAs(Surface& surface,
                                   db::ExportFormat format,
                                   const QString& folder) {
    whenShown<ui::ExportDialog>(&surface.window, [format, folder](ui::ExportDialog& dialog) {
        dialog.setFormat(format);
        dialog.setFilePath(folder);
        dialog.accept();
    });
    surface.actions.exportAllResults();
}

void TestScriptExport::copyAllPutsEveryResultUnderItsName_data() {
    QTest::addColumn<int>("format");
    QTest::newRow("csv") << static_cast<int>(db::ExportFormat::Csv);
    QTest::newRow("pretty") << static_cast<int>(db::ExportFormat::Pretty);
}

void TestScriptExport::copyAllPutsEveryResultUnderItsName() {
    QFETCH(int, format);
    const auto chosen = static_cast<db::ExportFormat>(format);
    Surface surface;
    static_cast<void>(addThreeResults(surface));

    // The files first, to compare against: the clipboard must hold each of
    // them, in the same order, under the name it was written to.
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    exportAllAs(surface, chosen, folder.path());
    const QDir directory(folder.path());
    const QString extension = QString::fromLatin1(db::fileExtension(chosen));
    const QStringList names = {QStringLiteral("report.v2-line-3"),
                               QStringLiteral("report.v2-line-7-statement-2"),
                               QStringLiteral("report.v2-line-7-statement-3")};
    QStringList blocks;
    for (const QString& name : names) {
        const QString file = contentsOf(directory.filePath(name + QLatin1Char('.') + extension));
        QVERIFY2(file.endsWith(QLatin1Char('\n')), qPrintable(file));
        blocks.append(QStringLiteral("-- %1\n%2").arg(name, file));
    }

    QApplication::clipboard()->setText(QStringLiteral("untouched"));
    QString notes;
    QVERIFY(copyAll(surface, chosen, &notes));
    QVERIFY2(notes.contains(QStringLiteral("Copy puts them all on the clipboard")),
             qPrintable(notes));
    QCOMPARE(QApplication::clipboard()->text(), blocks.join(QLatin1Char('\n')));
    if (chosen == db::ExportFormat::Csv) {
        QCOMPARE(QApplication::clipboard()->text(),
                 QStringLiteral("-- report.v2-line-3\n"
                                "id,name\n1,one\n"
                                "\n"
                                "-- report.v2-line-7-statement-2\n"
                                "id,name\n2,two\n3,\n"
                                "\n"
                                "-- report.v2-line-7-statement-3\n"
                                "id,name\n4,\n"));
    }
    QCOMPARE(surface.status->currentMessage(),
             QStringLiteral("Copied 3 results (4 rows) to the clipboard"));
    // Copy wrote no file: the folder holds only what Export put there.
    QCOMPARE(directory.entryList(QDir::Files).size(), 3);
}

void TestScriptExport::copyAllAsJsonIsOneObjectKeyedByName() {
    Surface surface;
    static_cast<void>(addThreeResults(surface));
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    exportAllAs(surface, db::ExportFormat::Json, folder.path());
    const QDir directory(folder.path());

    QVERIFY(copyAll(surface, db::ExportFormat::Json));
    const QString copied = QApplication::clipboard()->text();
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(copied.toUtf8(), &error);
    QVERIFY2(error.error == QJsonParseError::NoError, qPrintable(error.errorString() + copied));
    QVERIFY(document.isObject());

    const QStringList names = {QStringLiteral("report.v2-line-3"),
                               QStringLiteral("report.v2-line-7-statement-2"),
                               QStringLiteral("report.v2-line-7-statement-3")};
    const QJsonObject object = document.object();
    QCOMPARE(object.size(), names.size());
    qsizetype previous = -1;
    for (const QString& name : names) {
        QVERIFY2(object.contains(name), qPrintable(name));
        // Each value is that result's file, parsed the same way.
        const QJsonDocument file = QJsonDocument::fromJson(
            contentsOf(directory.filePath(name + QStringLiteral(".json"))).toUtf8());
        QVERIFY(file.isArray());
        QCOMPARE(object.value(name).toArray(), file.array());
        // QJsonObject sorts its keys; the text keeps the files' order.
        const qsizetype at = copied.indexOf(QLatin1Char('"') + name + QLatin1Char('"'));
        QVERIFY2(at > previous, qPrintable(copied));
        previous = at;
    }
    QCOMPARE(object.value(names.at(2)).toArray(),
             QJsonArray({QJsonObject{{QStringLiteral("id"), QStringLiteral("4")},
                                     {QStringLiteral("name"), QJsonValue::Null}}}));
    QVERIFY(copied.startsWith(QStringLiteral("{\n\"report.v2-line-3\": [\n")));
    QCOMPARE(surface.status->currentMessage(),
             QStringLiteral("Copied 3 results (4 rows) to the clipboard"));
}

QTEST_MAIN(TestScriptExport)
#include "tst_scriptexport.moc"
