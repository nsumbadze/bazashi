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
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <functional>
#include <memory>

#include "db/api/ScriptRun.h"
#include "support/TestSupport.h"
#include "ui/DataActions.h"
#include "ui/ExportDialog.h"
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
    void theRightClickMenuOffersExport();

private:
    std::unique_ptr<QTemporaryDir> m_directory;
    std::unique_ptr<test::IsolatedHome> m_home;
    QString m_script;

    [[nodiscard]] ui::ScriptTab* addScriptTab(Surface& surface) const;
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

void TestScriptExport::theRightClickMenuOffersExport() {
    Surface surface;
    ui::ScriptTab* tab = addScriptTab(surface);
    db::ScriptProgress progress;
    progress.results.push_back(resultOf(3, 1, {{QStringLiteral("1"), QStringLiteral("one")}}));
    tab->onProgress(progress);
    auto* grid = tab->findChild<ui::ResultGrid*>();
    QVERIFY(grid != nullptr);

    int requested = 0;
    connect(tab, &ui::ScriptTab::exportRequested, this, [&requested] { ++requested; });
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
}

QTEST_MAIN(TestScriptExport)
#include "tst_scriptexport.moc"
