// SPDX-License-Identifier: GPL-3.0-or-later
//
// Migrations, versioning and -- most of all -- the difference between a corrupt
// workspace and a full disk. Getting that wrong destroys a user's state in
// response to a transient failure.

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <sqlite3.h>

#include "app/WorkspaceStore.h"
#include "support/TestSupport.h"

using namespace bazashi;
using bazashi::app::WorkspaceOutcome;
using bazashi::app::WorkspaceStore;

class TestWorkspaceStore : public QObject {
    Q_OBJECT

private slots:
    void init();

    void creatingAFreshWorkspaceReportsItAsNew();
    void reopeningAnExistingWorkspaceIsNotNew();
    void connectionsRoundTrip();
    void savingTheSameConnectionTwiceUpdatesRatherThanDuplicates();
    void noColumnAnywhereCouldHoldAPassword();
    void aPasswordNeverReachesTheFileOnDisk();
    void tabsRoundTripAndAreReplacedAtomically();
    void deletingAConnectionDetachesItsTabs();
    void layoutStateRoundTrips();
    void layoutBlobsFromANewerFormatAreIgnored();
    void aWorkspaceFromTheFutureIsRefusedNotOpened();
    void aNonDatabaseFileIsReportedAsCorrupt();
    void anUnwritableDirectoryIsNotTreatedAsCorruption();
    void moveAsideKeepsTheOldFileAndItsSidecars();
    void theWorkspaceIsNotReadableByOtherAccounts();
    void theConnectionIconRoundTrips();
    void aVersionOneWorkspaceIsMigratedWithoutLosingItsConnections();

private:
    QTemporaryDir m_dir;
    [[nodiscard]] QString path(const QString& name = QStringLiteral("workspace.db")) const;
};

void TestWorkspaceStore::init() {
    QVERIFY(m_dir.isValid());
}

QString TestWorkspaceStore::path(const QString& name) const {
    // Namespaced by test function: the temporary directory is shared across the
    // whole class, and a workspace left behind by one test was showing up as
    // extra rows in the next.
    return QStringLiteral("%1/%2-%3")
        .arg(m_dir.path(), QString::fromUtf8(QTest::currentTestFunction()), name);
}

void TestWorkspaceStore::creatingAFreshWorkspaceReportsItAsNew() {
    WorkspaceStore store;
    const auto result = store.open(path(QStringLiteral("fresh.db")));

    QCOMPARE(result.outcome, WorkspaceOutcome::CreatedNew);
    QVERIFY(result.isUsable());
    QCOMPARE(store.schemaVersion(), WorkspaceStore::kSchemaVersion);
    QVERIFY(store.connections().isEmpty());
}

void TestWorkspaceStore::reopeningAnExistingWorkspaceIsNotNew() {
    const QString file = path(QStringLiteral("again.db"));
    {
        WorkspaceStore store;
        QCOMPARE(store.open(file).outcome, WorkspaceOutcome::CreatedNew);
    }
    WorkspaceStore store;
    QCOMPARE(store.open(file).outcome, WorkspaceOutcome::Opened);
}

void TestWorkspaceStore::connectionsRoundTrip() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig config;
    config.id = QStringLiteral("abc-123");
    config.name = QStringLiteral("Production replica");
    config.host = QStringLiteral("db.internal");
    config.port = 6432;
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("readonly");
    config.sslMode = db::SslMode::VerifyFull;
    config.environment = db::Environment::Production;
    config.readOnly = true;
    config.connectTimeout = std::chrono::milliseconds(7500);
    config.icon = QStringLiteral("shield");

    QVERIFY(store.saveConnection(config, 3));

    const QList<db::ConnectionConfig> loaded = store.connections();
    QCOMPARE(loaded.size(), 1);

    const db::ConnectionConfig& back = loaded.first();
    QCOMPARE(back.id, config.id);
    QCOMPARE(back.name, config.name);
    QCOMPARE(back.host, config.host);
    QCOMPARE(back.port, config.port);
    QCOMPARE(back.database, config.database);
    QCOMPARE(back.user, config.user);
    QCOMPARE(back.sslMode, db::SslMode::VerifyFull);
    // Environment must survive: a production connection that comes back as
    // development loses every safeguard attached to it.
    QCOMPARE(back.environment, db::Environment::Production);
    QCOMPARE(back.readOnly, true);
    QCOMPARE(back.connectTimeout.count(), 7500);
    QCOMPARE(back.icon, QStringLiteral("shield"));
}

void TestWorkspaceStore::savingTheSameConnectionTwiceUpdatesRatherThanDuplicates() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig config;
    config.id = QStringLiteral("same-id");
    config.name = QStringLiteral("Before");
    config.host = QStringLiteral("h");
    config.database = QStringLiteral("d");
    config.user = QStringLiteral("u");

    QVERIFY(store.saveConnection(config, 0));
    config.name = QStringLiteral("After");
    config.port = 5555;
    QVERIFY(store.saveConnection(config, 0));

    const auto loaded = store.connections();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.first().name, QStringLiteral("After"));
    QCOMPARE(loaded.first().port, 5555);
}

void TestWorkspaceStore::noColumnAnywhereCouldHoldAPassword() {
    // A structural check, not a hopeful one. If someone adds a password column
    // in a future migration, this fails before anybody's credentials reach a
    // file that gets backed up and pasted into bug reports.
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());
    store.close();

    const QStringList forbidden = {QStringLiteral("password"),
                                   QStringLiteral("passwd"),
                                   QStringLiteral("secret"),
                                   QStringLiteral("credential")};

    // sqlite_master holds the full CREATE TABLE text for every table.
    QFile file(path());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray contents = file.readAll();
    file.close();

    for (const QString& word : forbidden) {
        QVERIFY2(!contents.toLower().contains(word.toUtf8()),
                 qPrintable(QStringLiteral("the workspace schema mentions '%1'").arg(word)));
    }
}

void TestWorkspaceStore::aPasswordNeverReachesTheFileOnDisk() {
    // Regression evidence rather than proof, and the documentation says so.
    // The password is generated at runtime so that finding it in the file
    // cannot be a false positive from this source text.
    const QString password = test::uniqueTestPassword();

    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig config;
    config.id = QStringLiteral("leak-check");
    config.name = QStringLiteral("Leak check");
    config.host = QStringLiteral("localhost");
    config.database = QStringLiteral("db");
    config.user = QStringLiteral("user");
    QVERIFY(store.saveConnection(config, 0));

    // There is no API that could store it -- which is the point -- so the
    // check is that nothing else smuggled it in either.
    QVERIFY(store.setSetting(QStringLiteral("last.connection"), config.id));
    QVERIFY(store.replaceTabs({app::TabState{.connectionId = config.id,
                                             .position = 0,
                                             .sql = QStringLiteral("SELECT 1"),
                                             .cursorPosition = 0,
                                             .splitterState = {},
                                             .isCurrent = true}}));
    store.close();

    // The sidecars too: a WAL file holds recent commits that the main database
    // has not absorbed yet.
    for (const QString& suffix : {QString(), QStringLiteral("-wal"), QStringLiteral("-shm")}) {
        QFile file(path() + suffix);
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        QVERIFY2(!file.readAll().contains(password.toUtf8()),
                 qPrintable(QStringLiteral("the password appears in %1").arg(file.fileName())));
    }
}

void TestWorkspaceStore::tabsRoundTripAndAreReplacedAtomically() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig config;
    config.id = QStringLiteral("conn");
    config.name = QStringLiteral("c");
    config.host = QStringLiteral("h");
    config.database = QStringLiteral("d");
    config.user = QStringLiteral("u");
    QVERIFY(store.saveConnection(config, 0));

    const QList<app::TabState> tabs = {
        app::TabState{.connectionId = config.id,
                      .position = 0,
                      .sql = QStringLiteral("SELECT 'Привет 🐘';"),
                      .cursorPosition = 12,
                      .splitterState = QByteArray("\x01\x02\x00\x03", 4),
                      .isCurrent = false},
        app::TabState{.connectionId = config.id,
                      .position = 1,
                      .sql = QStringLiteral("SELECT 2"),
                      .cursorPosition = 3,
                      .splitterState = {},
                      .isCurrent = true},
    };
    QVERIFY(store.replaceTabs(tabs));

    const QList<app::TabState> loaded = store.tabs();
    QCOMPARE(loaded.size(), 2);
    // Non-ASCII and supplementary-plane text survives, and so does a blob with
    // an embedded NUL -- splitter state is binary, not a string.
    QCOMPARE(loaded.at(0).sql, QStringLiteral("SELECT 'Привет 🐘';"));
    QCOMPARE(loaded.at(0).cursorPosition, 12);
    QCOMPARE(loaded.at(0).splitterState, QByteArray("\x01\x02\x00\x03", 4));
    QVERIFY(!loaded.at(0).isCurrent);
    QVERIFY(loaded.at(1).isCurrent);

    // Replacing is wholesale, not additive.
    QVERIFY(store.replaceTabs({tabs.first()}));
    QCOMPARE(store.tabs().size(), 1);
}

void TestWorkspaceStore::deletingAConnectionDetachesItsTabs() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig config;
    config.id = QStringLiteral("doomed");
    config.name = QStringLiteral("c");
    config.host = QStringLiteral("h");
    config.database = QStringLiteral("d");
    config.user = QStringLiteral("u");
    QVERIFY(store.saveConnection(config, 0));
    QVERIFY(store.replaceTabs({app::TabState{.connectionId = config.id,
                                             .position = 0,
                                             .sql = QStringLiteral("SELECT 1"),
                                             .cursorPosition = 0,
                                             .splitterState = {},
                                             .isCurrent = true}}));

    QVERIFY(store.removeConnection(config.id));
    // ON DELETE CASCADE, enforced because foreign_keys is on. Orphan tabs
    // pointing at a connection that no longer exists would fail to restore.
    QVERIFY(store.tabs().isEmpty());
}

void TestWorkspaceStore::layoutStateRoundTrips() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    const QByteArray state("\x00\xFF\x10qt-state", 12);
    QVERIFY(store.setLayoutState(QStringLiteral("main.splitter"), state));
    QCOMPARE(store.layoutState(QStringLiteral("main.splitter")), state);
    QVERIFY(store.layoutState(QStringLiteral("absent")).isEmpty());
}

void TestWorkspaceStore::layoutBlobsFromANewerFormatAreIgnored() {
    // Feeding an unknown blob to QSplitter::restoreState() would silently
    // produce a layout nobody chose. Ignoring it gives the default instead.
    const QString file = path(QStringLiteral("layout.db"));
    {
        WorkspaceStore store;
        QVERIFY(store.open(file).isUsable());
        QVERIFY(store.setLayoutState(QStringLiteral("current"), QByteArray("value")));
        QVERIFY(store.setLayoutState(QStringLiteral("future"), QByteArray("from-the-future")));
        store.close();
    }

    // Stamp one row the way a newer bazashi would have written it.
    {
        sqlite3* raw = nullptr;
        QCOMPARE(sqlite3_open(file.toUtf8().constData(), &raw), SQLITE_OK);
        const app::sqlite::DatabasePtr database(raw);
        QVERIFY(app::sqlite::exec(
            database.get(),
            QStringLiteral("UPDATE layout_state SET format_version = %1 WHERE key = 'future';")
                .arg(WorkspaceStore::kBlobFormatVersion + 1)));
    }

    WorkspaceStore store;
    QVERIFY(store.open(file).isUsable());
    QCOMPARE(store.layoutState(QStringLiteral("current")), QByteArray("value"));
    QVERIFY2(store.layoutState(QStringLiteral("future")).isEmpty(),
             "a blob from a newer format must not be handed to restoreState()");
}

void TestWorkspaceStore::aWorkspaceFromTheFutureIsRefusedNotOpened() {
    const QString file = path(QStringLiteral("future.db"));
    {
        WorkspaceStore store;
        QVERIFY(store.open(file).isUsable());
    }

    // Stamp a schema version this build does not know about, the way a future
    // bazashi would have. No public API does this on purpose.
    {
        sqlite3* raw = nullptr;
        QCOMPARE(sqlite3_open(file.toUtf8().constData(), &raw), SQLITE_OK);
        const app::sqlite::DatabasePtr database(raw);
        QVERIFY(app::sqlite::exec(
            database.get(),
            QStringLiteral("PRAGMA user_version = %1;").arg(WorkspaceStore::kSchemaVersion + 5)));
    }

    WorkspaceStore store;
    const auto result = store.open(file);
    QCOMPARE(result.outcome, WorkspaceOutcome::TooNew);
    QVERIFY(!result.isUsable());
    QVERIFY(result.error.message().contains(QStringLiteral("newer version")));
    QVERIFY(!result.error.nextAction().isEmpty());
    // Refused rather than opened: a newer build may have added columns this one
    // would silently ignore and then overwrite.
    QVERIFY(!store.isOpen());
}

void TestWorkspaceStore::aNonDatabaseFileIsReportedAsCorrupt() {
    const QString file = path(QStringLiteral("garbage.db"));
    QFile garbage(file);
    QVERIFY(garbage.open(QIODevice::WriteOnly));
    garbage.write(QByteArray(4096, '\x7F'));
    garbage.close();

    WorkspaceStore store;
    const auto result = store.open(file);
    QCOMPARE(result.outcome, WorkspaceOutcome::Corrupt);
    QVERIFY(result.error.nextAction().contains(QStringLiteral("move it aside")));
}

void TestWorkspaceStore::anUnwritableDirectoryIsNotTreatedAsCorruption() {
    // The distinction that matters most in this file. A read-only directory is
    // a recoverable condition with a real explanation; treating it as
    // corruption would move a perfectly good workspace aside.
    const QString directory = m_dir.path() + QStringLiteral("/readonly");
    QVERIFY(QDir().mkpath(directory));
    QVERIFY(QFile::setPermissions(directory, QFileDevice::ReadOwner | QFileDevice::ExeOwner));

    WorkspaceStore store;
    const auto result = store.open(directory + QStringLiteral("/workspace.db"));

    // Restore permissions before asserting, so a failure does not leave an
    // undeletable temporary directory behind.
    QFile::setPermissions(directory,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

    QVERIFY(!result.isUsable());
    QVERIFY2(result.outcome == WorkspaceOutcome::Unusable,
             "a permissions problem must never be reported as corruption");
    QVERIFY(!result.error.nextAction().contains(QStringLiteral("move it aside")));
}

void TestWorkspaceStore::moveAsideKeepsTheOldFileAndItsSidecars() {
    const QString file = path(QStringLiteral("damaged.db"));
    QFile garbage(file);
    QVERIFY(garbage.open(QIODevice::WriteOnly));
    garbage.write(QByteArray(4096, '\x7F'));
    garbage.close();

    WorkspaceStore store;
    QCOMPARE(store.open(file).outcome, WorkspaceOutcome::Corrupt);

    const auto recovered = store.moveAsideAndRecreate(file);
    QVERIFY(recovered.isUsable());
    QVERIFY(!recovered.backupPath.isEmpty());
    // Kept, not deleted: the user may want it, and destroying data to recover
    // from damaged data is not recovery.
    QVERIFY(QFile::exists(recovered.backupPath));
    QCOMPARE(store.schemaVersion(), WorkspaceStore::kSchemaVersion);
}

void TestWorkspaceStore::theWorkspaceIsNotReadableByOtherAccounts() {
    // No passwords live here, but every hostname, database name and username
    // does, along with the SQL in your open tabs. The default 0644 hands all
    // of that to every other account on a shared machine.
    const QString file = path();
    WorkspaceStore store;
    QVERIFY(store.open(file).isUsable());

    db::ConnectionConfig config;
    config.id = QStringLiteral("perm");
    config.name = QStringLiteral("prod replica");
    config.host = QStringLiteral("db.internal");
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    QVERIFY(store.saveConnection(config, 0));

    constexpr QFileDevice::Permissions kOthers = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                                 QFileDevice::ReadOther | QFileDevice::WriteOther;

    // The sidecars matter as much as the database: a WAL holds the same rows.
    for (const QString& candidate :
         {file, file + QStringLiteral("-wal"), file + QStringLiteral("-shm")}) {
        if (!QFileInfo::exists(candidate)) {
            continue;
        }
        const QFileDevice::Permissions permissions = QFile::permissions(candidate);
        QVERIFY2((permissions & kOthers) == QFileDevice::Permissions{},
                 qPrintable(QStringLiteral("%1 is %2")
                                .arg(candidate)
                                .arg(static_cast<int>(permissions), 0, 8)));
        QVERIFY(permissions.testFlag(QFileDevice::ReadOwner));
        QVERIFY(permissions.testFlag(QFileDevice::WriteOwner));
    }
}

void TestWorkspaceStore::theConnectionIconRoundTrips() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig withIcon;
    withIcon.id = QStringLiteral("with-icon");
    withIcon.name = QStringLiteral("Marked");
    withIcon.database = QStringLiteral("app");
    withIcon.user = QStringLiteral("app");
    withIcon.icon = QStringLiteral("bolt");

    db::ConnectionConfig withoutIcon;
    withoutIcon.id = QStringLiteral("no-icon");
    withoutIcon.name = QStringLiteral("Unmarked");
    withoutIcon.database = QStringLiteral("app");
    withoutIcon.user = QStringLiteral("app");

    QVERIFY(store.saveConnection(withIcon, 0));
    QVERIFY(store.saveConnection(withoutIcon, 1));

    const QList<db::ConnectionConfig> loaded = store.connections();
    QCOMPARE(loaded.size(), 2);
    QCOMPARE(loaded.at(0).icon, QStringLiteral("bolt"));
    // Not chosen is stored as not chosen, not as the default name: a later
    // change of default would otherwise be pinned to whatever it was the day
    // the connection was created.
    QVERIFY(loaded.at(1).icon.isEmpty());

    // Clearing it again is a real edit, not a no-op.
    db::ConnectionConfig cleared = withIcon;
    cleared.icon.clear();
    QVERIFY(store.saveConnection(cleared, 0));
    QVERIFY(store.connections().at(0).icon.isEmpty());
}

void TestWorkspaceStore::aVersionOneWorkspaceIsMigratedWithoutLosingItsConnections() {
    // The failure this guards against is a schema-2 build reading a schema-1
    // file: the icon column does not exist yet, and every SELECT naming it
    // fails, so the user's saved connections silently disappear.
    const QString file = path();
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
            "CREATE TABLE tabs (id INTEGER PRIMARY KEY AUTOINCREMENT, connection_id TEXT "
            "REFERENCES connections(id) ON DELETE CASCADE, position INTEGER NOT NULL, sql_text "
            "TEXT NOT NULL DEFAULT '', cursor_position INTEGER NOT NULL DEFAULT 0, "
            "splitter_state BLOB, is_current INTEGER NOT NULL DEFAULT 0);"
            "CREATE INDEX tabs_position_idx ON tabs (position);"
            "CREATE TABLE layout_state (key TEXT PRIMARY KEY, value BLOB NOT NULL, "
            "format_version INTEGER NOT NULL DEFAULT 1);"
            "CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL, format_version "
            "INTEGER NOT NULL DEFAULT 1);"
            "INSERT INTO connections VALUES ('old-1','Legacy','db.internal',5432,'orders',"
            "'reader','prefer','production',1,10000,0,'2026-01-01T00:00:00Z');";
        char* message = nullptr;
        QCOMPARE(sqlite3_exec(raw, schemaOne, nullptr, nullptr, &message), SQLITE_OK);
        sqlite3_free(message);
        sqlite3_close(raw);
    }

    WorkspaceStore store;
    const app::WorkspaceOpenResult result = store.open(file);
    QVERIFY(result.isUsable());
    QCOMPARE(result.outcome, WorkspaceOutcome::Opened);
    QCOMPARE(store.schemaVersion(), WorkspaceStore::kSchemaVersion);

    const QList<db::ConnectionConfig> loaded = store.connections();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.first().name, QStringLiteral("Legacy"));
    QCOMPARE(loaded.first().environment, db::Environment::Production);
    QVERIFY(loaded.first().readOnly);
    // Migrated rows have no icon, and that is the correct answer rather than
    // an error.
    QVERIFY(loaded.first().icon.isEmpty());

    // And the migrated file accepts an icon from here on.
    db::ConnectionConfig updated = loaded.first();
    updated.icon = QStringLiteral("star");
    QVERIFY(store.saveConnection(updated, 0));
    QCOMPARE(store.connections().first().icon, QStringLiteral("star"));
}

QTEST_GUILESS_MAIN(TestWorkspaceStore)
#include "tst_workspacestore.moc"
