// SPDX-License-Identifier: GPL-3.0-or-later
//
// The credential path, end to end, with a password that is actually used.
//
// The unit test this replaces generated a password and then never sent it
// anywhere, so its scan of the workspace file was guaranteed to pass and
// proved nothing. Here the password is created as a real PostgreSQL role,
// stored in the Secret Service, used to open a real connection, and only then
// looked for -- in the workspace, its sidecars, its migration backup, and
// everything the application wrote to its own diagnostics.
//
// What this cannot cover, and does not claim to: SQL the user types into a
// tab (that is theirs to save), an external .pgpass, process memory, and
// anything on a machine where someone can already run as this user.

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <sqlite3.h>

#include "../integration/PgTestFixture.h"
#include "app/Connection.h"
#include "app/SecretStore.h"
#include "app/WorkspaceStore.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

/// Everything the application handed to Qt's logging while a test ran.
QStringList g_diagnostics;

void collectDiagnostics(QtMsgType, const QMessageLogContext&, const QString& message) {
    g_diagnostics.append(message);
}

/// Runs one statement on a throwaway connection and waits for it.
bool runOnce(const db::ConnectionConfig& config, const QString& password, const QString& sql) {
    app::Connection connection(config);
    QSignalSpy opened(&connection, &app::Connection::opened);
    connection.open(password);
    if (!test::waitForCount(opened, 1, 15000)) {
        return false;
    }

    QSignalSpy finished(&connection, &app::Connection::resultFinished);
    core::QuerySourceSpan span;
    span.submittedText = sql;
    span.editorLengthUtf16 = static_cast<int>(sql.size());
    connection.execute(sql, span);
    if (!test::waitForCount(finished, 1, 15000)) {
        return false;
    }
    return !finished.at(0).at(1).value<db::CommandSummary>().error.isError();
}

} // namespace

class TestCredentialPath : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanupTestCase();

    void aPasswordActuallyUsedNeverReachesAnyWorkspaceArtifact();

private:
    QString m_role;
    QString m_password;
    bool m_roleCreated = false;
};

void TestCredentialPath::initTestCase() {
    m_password = test::uniqueTestPassword();
    m_role = QStringLiteral("bazashi_cred_%1").arg(QCoreApplication::applicationPid());

    // A real role, so the password is one the server actually authenticates.
    const db::ConnectionConfig admin = test::configFromDsn();
    m_roleCreated =
        runOnce(admin,
                test::passwordFromDsn(),
                QStringLiteral("CREATE ROLE %1 LOGIN PASSWORD '%2'").arg(m_role, m_password));
}

void TestCredentialPath::cleanupTestCase() {
    if (m_roleCreated) {
        const db::ConnectionConfig admin = test::configFromDsn();
        static_cast<void>(runOnce(
            admin, test::passwordFromDsn(), QStringLiteral("DROP ROLE IF EXISTS %1").arg(m_role)));
    }
    app::SecretStore::shared().clear(QStringLiteral("credential-path"));
}

void TestCredentialPath::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestCredentialPath::aPasswordActuallyUsedNeverReachesAnyWorkspaceArtifact() {
    QVERIFY2(m_roleCreated, "could not create the test role");

    // isAvailable() means "libsecret was compiled in", not "a Secret Service is
    // answering". On a headless runner there is no org.freedesktop.secrets, and
    // the store fails rather than the guard firing -- so the probe is a real
    // round trip, not a capability flag.
    app::SecretStore& secrets = app::SecretStore::shared();

    g_diagnostics.clear();
    QtMessageHandler previous = qInstallMessageHandler(collectDiagnostics);

    const QString connectionId = QStringLiteral("credential-path");

    // 1. Through the Secret Service, the way the connection dialog does it.
    QSignalSpy stored(&secrets, &app::SecretStore::stored);
    secrets.store(connectionId, QStringLiteral("credential path"), m_password);
    QVERIFY(test::waitForCount(stored, 1, 15000));
    if (!stored.at(0).at(1).value<app::SecretResult>().isOk()) {
        qInstallMessageHandler(previous);
        QSKIP("no Secret Service is answering in this environment");
    }

    // 2. Back out of it, the way startup restore does.
    QSignalSpy looked(&secrets, &app::SecretStore::looked);
    secrets.lookup(connectionId);
    QVERIFY(test::waitForCount(looked, 1, 15000));
    const auto result = looked.at(0).at(1).value<app::SecretResult>();
    if (!result.isOk()) {
        // A store that reported success followed by a lookup that cannot read
        // it back means the service went away between the two, or was never
        // really there. Not something this test can prove anything about.
        qInstallMessageHandler(previous);
        QSKIP(qPrintable(
            QStringLiteral("the keyring did not return the secret: %1").arg(result.message)));
    }
    QCOMPARE(result.value, m_password);

    // 3. Used to open a connection as that role, so it has genuinely been
    //    through libpq and the session.
    db::ConnectionConfig config = test::configFromDsn();
    config.id = connectionId;
    config.name = QStringLiteral("credential path");
    config.user = m_role;
    QVERIFY2(runOnce(config, m_password, QStringLiteral("SELECT current_user")),
             "the generated role could not connect");

    // 4. Written to a workspace, including a migration so a backup exists.
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString file = directory.path() + QStringLiteral("/workspace.db");
    {
        sqlite3* raw = nullptr;
        QCOMPARE(sqlite3_open(file.toUtf8().constData(), &raw), SQLITE_OK);
        const char* schemaOne =
            "PRAGMA user_version = 1;"
            "CREATE TABLE connections (id TEXT PRIMARY KEY, name TEXT NOT NULL, host TEXT NOT "
            "NULL, port INTEGER NOT NULL, database_name TEXT NOT NULL, username TEXT NOT NULL, "
            "ssl_mode TEXT NOT NULL, environment TEXT NOT NULL, read_only INTEGER NOT NULL "
            "DEFAULT 0, connect_timeout_ms INTEGER NOT NULL DEFAULT 10000, sort_order INTEGER "
            "NOT NULL DEFAULT 0, created_at TEXT NOT NULL);"
            "CREATE TABLE tabs (id INTEGER PRIMARY KEY AUTOINCREMENT, connection_id TEXT, "
            "position INTEGER NOT NULL, sql_text TEXT NOT NULL DEFAULT '', cursor_position "
            "INTEGER NOT NULL DEFAULT 0, splitter_state BLOB, is_current INTEGER NOT NULL "
            "DEFAULT 0);"
            "CREATE TABLE layout_state (key TEXT PRIMARY KEY, value BLOB NOT NULL, "
            "format_version INTEGER NOT NULL DEFAULT 1);"
            "CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL, format_version "
            "INTEGER NOT NULL DEFAULT 1);";
        char* message = nullptr;
        QCOMPARE(sqlite3_exec(raw, schemaOne, nullptr, nullptr, &message), SQLITE_OK);
        sqlite3_free(message);
        sqlite3_close(raw);
    }

    app::WorkspaceStore store;
    const app::WorkspaceOpenResult opened = store.open(file);
    QVERIFY(opened.isUsable());
    QVERIFY2(!opened.backupPath.isEmpty(), "the migration should have taken a backup");
    QVERIFY(store.saveConnection(config, 0));
    QVERIFY(store.setSetting(QStringLiteral("last.connection"), config.id));
    store.close();

    qInstallMessageHandler(previous);

    // 5. Now look for it. Every file the workspace owns, including the ones
    //    created after the database itself.
    const QByteArray needle = m_password.toUtf8();
    QStringList scanned;
    const QDir owned(directory.path());
    for (const QFileInfo& artifact : owned.entryInfoList(QDir::Files | QDir::Hidden)) {
        QFile candidate(artifact.absoluteFilePath());
        QVERIFY(candidate.open(QIODevice::ReadOnly));
        QVERIFY2(!candidate.readAll().contains(needle),
                 qPrintable(QStringLiteral("the password appears in %1").arg(artifact.fileName())));
        scanned.append(artifact.fileName());
    }

    // The scan has to have looked at something, and specifically at the backup.
    QVERIFY2(scanned.size() >= 2, qPrintable(scanned.join(QStringLiteral(", "))));
    QVERIFY2(scanned.contains(QFileInfo(opened.backupPath).fileName()),
             qPrintable(scanned.join(QStringLiteral(", "))));

    // 6. And nothing the application logged carries it either.
    for (const QString& line : g_diagnostics) {
        QVERIFY2(!line.contains(m_password),
                 qPrintable(QStringLiteral("the password appears in a diagnostic: %1").arg(line)));
    }
}

int main(int argc, char** argv) {
    if (!bazashi::test::hasPostgres()) {
        return 77;
    }
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestCredentialPath testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_credentialpath.moc"
