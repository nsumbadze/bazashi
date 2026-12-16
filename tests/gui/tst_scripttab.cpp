// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include "app/Connection.h"
#include "core/ScriptLog.h"
#include "db/api/ConnectionConfig.h"
#include "support/TestSupport.h"
#include "ui/ScriptLogModel.h"
#include "ui/ScriptTab.h"

#include <unistd.h>

using bazashi::app::Connection;
using bazashi::core::ScriptLog;
using bazashi::ui::ScriptLogModel;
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
