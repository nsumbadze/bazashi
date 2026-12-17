// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QListView>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include "app/BlockerProbe.h"
#include "app/Connection.h"
#include "core/ScriptLog.h"
#include "core/ScriptNotices.h"
#include "db/api/ConnectionConfig.h"
#include "support/TestSupport.h"
#include "ui/ScriptLogModel.h"
#include "ui/ScriptNoticeModel.h"
#include "ui/ScriptTab.h"

#include <unistd.h>

using bazashi::app::Connection;
using bazashi::core::ScriptLog;
using bazashi::core::ScriptNotices;
using bazashi::ui::ScriptLogModel;
using bazashi::ui::ScriptNoticeModel;
using bazashi::ui::ScriptTab;

namespace {

/// Never opened: nothing here may reach a server. A run started against it
/// stops at "open the connection first", which is itself under test.
bazashi::db::ConnectionConfig closedConfig() {
    bazashi::db::ConnectionConfig config;
    config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    config.name = QStringLiteral("nowhere");
    config.host = QStringLiteral("127.0.0.1");
    config.port = 1;
    config.database = QStringLiteral("nothing");
    config.user = QStringLiteral("nobody");
    config.passwordPolicy = bazashi::db::PasswordPolicy::UntilRestart;
    return config;
}

ScriptTab::PasswordRequest noPasswords(int* asked) {
    return [asked](const bazashi::db::ConnectionConfig&,
                   QObject*,
                   const std::function<void(const QString&)>&) { ++*asked; };
}

QString writeFile(const QTemporaryDir& directory, const QString& name, const QByteArray& text) {
    const QString path = directory.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size()) {
        return {};
    }
    return path;
}

QPushButton* button(const ScriptTab& tab, const char* name) {
    return tab.findChild<QPushButton*>(QString::fromLatin1(name));
}

bool waitForChecked(const ScriptTab& tab) {
    // Checked means Check again is offered once more.
    return QTest::qWaitFor([&] { return button(tab, "scriptRecheck")->isEnabled(); }, 10000);
}

} // namespace

class TestScriptTab : public QObject {
    Q_OBJECT

private slots:
    void init();

    void logRowsContinueAcrossDeltas();
    void logKeepsOnlyTheNewestRows();
    void noticeRowsGrowInPlace();
    void aNoticeIsShownAsTextNeverAsMarkup();
    void noticesAppearOnlyWhenThereAreSomeAndWarningsReachTheStatus();
    void waitingOnIsShownOnlyWhileTheRunIsStalled();
    void aProbeWithoutAnOpenConnectionAsksNothing();
    void aCleanFileIsCheckedAsSoonAsItOpens();
    void aRefusedFileNamesItsLineAndCannotRun();
    void aReadOnlyConnectionCanOnlyCheck();
    void productionCommitAsksOnceWithWhatTheFileContains();
    void aClosedConnectionIsNamedRatherThanAskedForAPassword();
    void theSavedLogIsOwnerOnly();
    void aFailedSaveLeavesThePreviousLogIntact();

private:
    bazashi::test::IsolatedHome m_home;
    QTemporaryDir m_directory;
};

void TestScriptTab::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral(".*")));
    QVERIFY(m_directory.isValid());
}

void TestScriptTab::logRowsContinueAcrossDeltas() {
    ScriptLogModel model;
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);

    ScriptLog first;
    first.append(QStringLiteral("INSERT"), 1, 1);
    first.append(QStringLiteral("INSERT"), 1, 2);
    model.merge(first);
    ScriptLog second;
    second.append(QStringLiteral("INSERT"), 1, 3);
    second.append(QStringLiteral("UPDATE"), 4, 4);
    model.merge(second);

    // The tick split INSERT in two; the panel shows it once.
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.entries().front().statements, 3);
    QCOMPARE(model.entries().front().rows, 3);
    QCOMPARE(model.entries().front().lastLine, 3);
    QVERIFY(model.index(0).data().toString().contains(QStringLiteral("INSERT")));
    QVERIFY(model.index(0).data().toString().startsWith(QStringLiteral("1–3")));
    // One insert per delta, and the grown row reported as a change -- not a reset.
    QCOMPARE(inserted.count(), 2);
    QCOMPARE(changed.count(), 1);
}

void TestScriptTab::logKeepsOnlyTheNewestRows() {
    ScriptLogModel model;
    constexpr qint64 kExtra = 5;
    // Alternating verbs, so nothing collapses. Fed in two deltas so that both
    // the incoming-batch cap and the existing-rows cap are exercised.
    for (int batch = 0; batch < 2; ++batch) {
        ScriptLog delta;
        const qint64 count = static_cast<qint64>(ScriptLogModel::kMaxRows / 2) + (batch * kExtra);
        for (qint64 i = 0; i < count; ++i) {
            const qint64 line = (batch * 100000) + i + 1;
            delta.append(
                (line % 2) != 0 ? QStringLiteral("INSERT") : QStringLiteral("UPDATE"), 1, line);
        }
        model.merge(delta);
    }
    QCOMPARE(static_cast<std::size_t>(model.rowCount()), ScriptLogModel::kMaxRows);
    QCOMPARE(model.droppedEntries(), kExtra);
    QCOMPARE(model.entries().back().lastLine,
             100000 + static_cast<qint64>(ScriptLogModel::kMaxRows / 2) + kExtra);
}

void TestScriptTab::noticeRowsGrowInPlace() {
    ScriptNoticeModel model;
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);

    ScriptNotices first;
    first.append(QStringLiteral("NOTICE"), QStringLiteral("skipping"), 2);
    first.append(QStringLiteral("WARNING"), QStringLiteral("careful"), 3);
    model.merge(first);
    ScriptNotices second;
    second.append(QStringLiteral("NOTICE"), QStringLiteral("skipping"), 9);
    second.append(QStringLiteral("NOTICE"), QStringLiteral("new"), 10);
    model.merge(second);

    QCOMPARE(model.rowCount(), 3);
    // The repeat grew its row where it was, rather than adding one.
    QVERIFY2(model.index(0).data().toString().startsWith(QStringLiteral("2–9 · NOTICE ×2")),
             qPrintable(model.index(0).data().toString()));
    QCOMPARE(model.notices().total(), 4);
    QCOMPARE(model.notices().warnings(), 1);
    QCOMPARE(inserted.count(), 2);
    QCOMPARE(reset.count(), 0);
    // A warning stands out without a colour of its own: it is bold.
    QVERIFY(model.index(1).data(Qt::FontRole).value<QFont>().bold());
    QVERIFY(!model.index(0).data(Qt::FontRole).isValid());
}

void TestScriptTab::aNoticeIsShownAsTextNeverAsMarkup() {
    ScriptNoticeModel model;
    ScriptNotices delta;
    delta.append(QStringLiteral("NOTICE"), QStringLiteral("<img src=\"http://elsewhere/x\">"), 1);
    model.merge(delta);
    // Tooltips are rich text whatever the model says; the message is escaped.
    const QString tooltip = model.index(0).data(Qt::ToolTipRole).toString();
    QVERIFY2(!tooltip.contains(QStringLiteral("<img")), qPrintable(tooltip));
    QVERIFY(tooltip.contains(QStringLiteral("elsewhere")));
}

void TestScriptTab::noticesAppearOnlyWhenThereAreSomeAndWarningsReachTheStatus() {
    const QString path = writeFile(m_directory, QStringLiteral("noisy.sql"), "SELECT 1;\n");
    int asked = 0;
    ScriptTab tab(nullptr, path, noPasswords(&asked));
    QVERIFY(waitForChecked(tab));
    auto* view = tab.findChild<QListView*>(QStringLiteral("scriptNotices"));
    auto* title = tab.findChild<QLabel*>(QStringLiteral("scriptNoticesTitle"));
    QVERIFY(view != nullptr);
    QVERIFY(title != nullptr);

    bazashi::db::ScriptProgress quiet;
    quiet.sent = 1;
    tab.onProgress(quiet);
    QVERIFY(view->isHidden());

    bazashi::db::ScriptProgress noisy;
    noisy.sent = 3;
    noisy.done = 3;
    noisy.notices.append(QStringLiteral("WARNING"), QStringLiteral("careful here"), 2);
    noisy.notices.append(QStringLiteral("WARNING"), QStringLiteral("careful here"), 3);
    noisy.notices.append(QStringLiteral("NOTICE"), QStringLiteral("skipping"), 1);
    tab.onProgress(noisy);
    QVERIFY(!view->isHidden());
    QCOMPARE(tab.notices().rowCount(), 2);
    QVERIFY2(title->text().contains(QStringLiteral("3 messages")), qPrintable(title->text()));
    QVERIFY2(title->text().contains(QStringLiteral("2 warnings")), qPrintable(title->text()));

    bazashi::db::ScriptSummary summary;
    summary.outcome = bazashi::db::ScriptOutcome::Checked;
    summary.sent = 3;
    summary.done = 3;
    tab.onFinished(summary);
    QVERIFY2(tab.statusText().startsWith(QStringLiteral("Checked, nothing saved")),
             qPrintable(tab.statusText()));
    QVERIFY2(tab.statusText().endsWith(QStringLiteral("2 warnings")), qPrintable(tab.statusText()));

    const QString log = tab.logText();
    QVERIFY2(log.contains(QStringLiteral("Notices: 3, warnings: 2")), qPrintable(log));
    QVERIFY(log.contains(QStringLiteral("2–3 · WARNING ×2 · careful here")));
    QVERIFY(log.contains(QStringLiteral("1 · NOTICE · skipping")));
}

void TestScriptTab::waitingOnIsShownOnlyWhileTheRunIsStalled() {
    const QString path = writeFile(m_directory, QStringLiteral("stuck.sql"), "SELECT 1;\n");
    int asked = 0;
    ScriptTab tab(nullptr, path, noPasswords(&asked));
    QVERIFY(waitForChecked(tab));
    auto* waiting = tab.findChild<QLabel*>(QStringLiteral("scriptWaiting"));
    QVERIFY(waiting != nullptr);

    const QList<bazashi::core::LockBlocker> blockers{
        bazashi::core::LockBlocker{.pid = 4821,
                                   .user = QStringLiteral("alice"),
                                   .state = QStringLiteral("idle in transaction"),
                                   .stateSeconds = 200,
                                   .query = QStringLiteral("<b>UPDATE</b> accounts")}};

    bazashi::db::ScriptProgress progress;
    progress.backendPid = 77;
    progress.sent = 5;
    progress.done = 2;
    tab.onProgress(progress);
    // Moving a moment ago: an answer now is stale and is not shown.
    tab.onBlockers(77, blockers);
    QVERIFY(waiting->isHidden());

    QTest::qWait(static_cast<int>(ScriptTab::kStallMs) + 100);
    // Another backend's answer is not this run's.
    tab.onBlockers(99, blockers);
    QVERIFY(waiting->isHidden());
    tab.onBlockers(77, blockers);
    QVERIFY(!waiting->isHidden());
    QVERIFY2(waiting->text().startsWith(QStringLiteral("Waiting on pid 4821 (alice")),
             qPrintable(waiting->text()));
    // The query is the server's text: shown as text, never as markup.
    QCOMPARE(waiting->textFormat(), Qt::PlainText);

    // Nothing blocks it any more: merely slow, and nothing to name.
    tab.onBlockers(77, {});
    QVERIFY(waiting->isHidden());
    tab.onBlockers(77, blockers);
    QVERIFY(!waiting->isHidden());

    // The run moves on, and the line goes.
    progress.done = 3;
    tab.onProgress(progress);
    QVERIFY(waiting->isHidden());

    QTest::qWait(static_cast<int>(ScriptTab::kStallMs) + 100);
    tab.onBlockers(77, blockers);
    QVERIFY(!waiting->isHidden());
    bazashi::db::ScriptSummary summary;
    summary.outcome = bazashi::db::ScriptOutcome::Cancelled;
    tab.onFinished(summary);
    QVERIFY(waiting->isHidden());
    // An answer after the end is about a run that is over.
    tab.onBlockers(77, blockers);
    QVERIFY(waiting->isHidden());
}

void TestScriptTab::aProbeWithoutAnOpenConnectionAsksNothing() {
    // The signal's argument types must be known to Qt, or a spy -- and a
    // queued connection -- cannot carry them; init() fails on that warning.
    Connection closed(closedConfig());
    bazashi::app::BlockerProbe probe(&closed);
    QSignalSpy found(&probe, &bazashi::app::BlockerProbe::blockersFound);
    QVERIFY(found.isValid());
    QVERIFY(!probe.probe(77));
    QVERIFY(!probe.isProbing());
    bazashi::app::BlockerProbe orphan(nullptr);
    QVERIFY(!orphan.probe(77));
}

void TestScriptTab::aCleanFileIsCheckedAsSoonAsItOpens() {
    const QString path = writeFile(m_directory,
                                   QStringLiteral("clean.sql"),
                                   "CREATE TABLE t (id int);\nINSERT INTO t VALUES (1);\n");
    Connection connection(closedConfig());
    int asked = 0;
    ScriptTab tab(&connection, path, noPasswords(&asked));
    QVERIFY(waitForChecked(tab));
    QVERIFY(button(tab, "scriptRunCheck")->isEnabled());
    QVERIFY(button(tab, "scriptCommit")->isEnabled());
    QVERIFY(!button(tab, "scriptCancel")->isEnabled());
    QVERIFY2(tab.statusText().contains(QStringLiteral("2 statements")),
             qPrintable(tab.statusText()));
    QVERIFY(!tab.isRunning());
    QCOMPARE(asked, 0);
}

void TestScriptTab::aRefusedFileNamesItsLineAndCannotRun() {
    const QString path =
        writeFile(m_directory, QStringLiteral("refused.sql"), "SELECT 1;\n\nCOMMIT;\nSELECT 2;\n");
    Connection connection(closedConfig());
    int asked = 0;
    ScriptTab tab(&connection, path, noPasswords(&asked));
    QVERIFY(waitForChecked(tab));
    QVERIFY2(tab.statusText().contains(QStringLiteral("3")), qPrintable(tab.statusText()));
    QVERIFY(!button(tab, "scriptRunCheck")->isEnabled());
    QVERIFY(!button(tab, "scriptCommit")->isEnabled());
    // Clicking anyway does nothing: enablement is not the only gate.
    tab.runAsCheck();
    tab.commit();
    QVERIFY(!tab.isRunning());
    QCOMPARE(asked, 0);
}

void TestScriptTab::aReadOnlyConnectionCanOnlyCheck() {
    const QString path = writeFile(
        m_directory, QStringLiteral("read-only.sql"), "UPDATE t SET id = 2 WHERE id = 1;\n");
    bazashi::db::ConnectionConfig config = closedConfig();
    config.readOnly = true;
    Connection connection(config);
    int asked = 0;
    ScriptTab tab(&connection, path, noPasswords(&asked));
    QVERIFY(waitForChecked(tab));
    QVERIFY(button(tab, "scriptRunCheck")->isEnabled());
    QVERIFY(!button(tab, "scriptCommit")->isEnabled());
    tab.commit();
    QVERIFY(!tab.isRunning());
    QCOMPARE(asked, 0);
}

void TestScriptTab::productionCommitAsksOnceWithWhatTheFileContains() {
    const QString path = writeFile(m_directory,
                                   QStringLiteral("production.sql"),
                                   "INSERT INTO t VALUES (1);\n"
                                   "INSERT INTO t VALUES (2);\n"
                                   "DELETE FROM t;\n"
                                   "DROP TABLE u;\n"
                                   "SELECT 1;\n");
    bazashi::db::ConnectionConfig config = closedConfig();
    config.environment = bazashi::db::Environment::Production;
    Connection connection(config);
    int asked = 0;
    ScriptTab tab(&connection, path, noPasswords(&asked));
    QStringList questions;
    tab.setConfirmation([&questions](const QString& text) {
        questions << text;
        return false;
    });
    QVERIFY(waitForChecked(tab));

    tab.runAsCheck(); // A check saves nothing, so it asks nothing.
    QVERIFY(questions.isEmpty());

    tab.commit();
    QCOMPARE(questions.size(), 1);
    const QString& text = questions.front();
    QVERIFY2(text.contains(QStringLiteral("3 write")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("1 drop or truncate")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("1 read")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("without a WHERE")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("nothing")), qPrintable(text)); // the database
    // Declined: nothing started, no password was asked for.
    QVERIFY(!tab.isRunning());
    QCOMPARE(asked, 0);
}

void TestScriptTab::aClosedConnectionIsNamedRatherThanAskedForAPassword() {
    const QString path = writeFile(m_directory, QStringLiteral("closed.sql"), "SELECT 1;\n");
    Connection connection(closedConfig());
    int asked = 0;
    ScriptTab tab(&connection, path, noPasswords(&asked));
    QVERIFY(waitForChecked(tab));
    tab.runAsCheck();
    QVERIFY(!tab.isRunning());
    QCOMPARE(asked, 0);
    QVERIFY2(tab.statusText().contains(QStringLiteral("Open the connection")),
             qPrintable(tab.statusText()));
}

void TestScriptTab::theSavedLogIsOwnerOnly() {
    const QString path = writeFile(m_directory, QStringLiteral("logged.sql"), "SELECT 1;\n");
    int asked = 0;
    ScriptTab tab(nullptr, path, noPasswords(&asked));
    QVERIFY(waitForChecked(tab));

    // An existing, world-readable file: QSaveFile would keep its mode.
    const QString target = m_directory.filePath(QStringLiteral("run.log"));
    QVERIFY(!writeFile(m_directory, QStringLiteral("run.log"), "old\n").isEmpty());
    QVERIFY(QFile::setPermissions(target,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ReadGroup | QFileDevice::ReadOther));

    QString error;
    QVERIFY2(tab.saveLogTo(target, &error), qPrintable(error));
    QCOMPARE(QFile::permissions(target) &
                 (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                  QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther),
             QFileDevice::Permissions());
    QFile saved(target);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(saved.readAll());
    QVERIFY(text.contains(path));
    QVERIFY(text.contains(QStringLiteral("Log:")));
}

void TestScriptTab::aFailedSaveLeavesThePreviousLogIntact() {
    if (::geteuid() == 0) {
        QSKIP("root ignores directory permissions");
    }
    const QString path = writeFile(m_directory, QStringLiteral("kept.sql"), "SELECT 1;\n");
    int asked = 0;
    ScriptTab tab(nullptr, path, noPasswords(&asked));
    QVERIFY(waitForChecked(tab));

    const QString folder = m_directory.filePath(QStringLiteral("locked"));
    QVERIFY(QDir().mkpath(folder));
    const QString target = folder + QStringLiteral("/run.log");
    {
        QFile previous(target);
        QVERIFY(previous.open(QIODevice::WriteOnly));
        previous.write("previous log\n");
    }
    // The temporary file QSaveFile needs cannot be created here.
    QVERIFY(QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::ExeOwner));

    QString error;
    const bool saved = tab.saveLogTo(target, &error);
    QVERIFY(QFile::setPermissions(
        folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    QVERIFY(!saved);
    QVERIFY(!error.isEmpty());
    QFile previous(target);
    QVERIFY(previous.open(QIODevice::ReadOnly));
    QCOMPARE(previous.readAll(), QByteArray("previous log\n"));
}

QTEST_MAIN(TestScriptTab)
#include "tst_scripttab.moc"
