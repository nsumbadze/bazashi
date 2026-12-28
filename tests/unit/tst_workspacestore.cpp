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

#include <sys/stat.h>
#include <unistd.h>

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
    void connectionSerialisationCarriesNoCredential();
    void aCredentialInExtraParametersIsRefusedAtTheBoundary();
    void everyWorkspaceArtifactIsOwnerOnly();
    void tighteningNeverGrantsPermissionItDidNotFind();
    void aPermissiveUmaskDoesNotLeakTheWorkspace();
    void anUnsecurableArtifactIsReportedRatherThanIgnored();
    void onlyOurOwnDataDirectoryHasItsPermissionsChanged();
    void tabsRoundTripAndAreReplacedAtomically();
    void deletingAConnectionDetachesItsTabs();
    void layoutStateRoundTrips();
    void layoutBlobsFromANewerFormatAreIgnored();
    void aWorkspaceFromTheFutureIsRefusedNotOpened();
    void aNonDatabaseFileIsReportedAsCorrupt();
    void anUnwritableDirectoryIsNotTreatedAsCorruption();
    void moveAsideKeepsTheOldFileAndItsSidecars();
    void theConnectionIconRoundTrips();
    void thePasswordPolicyRoundTripsAndDefaultsSafely();
    void theVisibleSchemaChoiceRoundTrips();
    void theTunnelSettingsRoundTripAndCarryNoSecret();
    void historyIsRedactedOnTheWayInAndCanBeCleared();
    void clearedHistoryIsGoneFromEveryFile();
    void aClearThatCouldNotFinishSaysSo();
    void aVersionOneWorkspaceIsMigratedWithoutLosingItsConnections();
    void aVersionSixWorkspaceKeepsItsTabsAsConsoles();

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

void TestWorkspaceStore::connectionSerialisationCarriesNoCredential() {
    // The previous version of this scanned the file for the words "password",
    // "secret" and so on. That proved nothing in either direction: `settings`
    // and `tabs.sql_text` are TEXT columns holding arbitrary strings, so no
    // column *name* has ever been what keeps credentials out -- and a user who
    // saves `CREATE ROLE x PASSWORD 'y'` in a tab would have failed it.
    //
    // The real boundary is that ConnectionConfig has no field for a password
    // and no route for one. That is what is checked here.
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    const QString secret = test::uniqueTestPassword();

    db::ConnectionConfig config;
    config.id = QStringLiteral("boundary");
    config.name = QStringLiteral("Boundary");
    config.host = QStringLiteral("db.internal");
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    // Every field a caller could try to smuggle one through. None of them is
    // an authentication credential, and all of them come back verbatim.
    config.extraParameters.insert(QStringLiteral("password"), secret);
    config.extraParameters.insert(QStringLiteral("application_name"), QStringLiteral("bazashi"));

    QVERIFY(store.saveConnection(config, 0));

    const QList<db::ConnectionConfig> loaded = store.connections();
    QCOMPARE(loaded.size(), 1);

    // extraParameters is not persisted at all today. If that changes, this
    // fails and whoever changed it has to decide what to do about the
    // credential-bearing keys before shipping it.
    QVERIFY2(loaded.first().extraParameters.isEmpty(),
             "extra parameters are now persisted -- decide about credential keys first");

    store.close();
    QFile file(path());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY2(!file.readAll().contains(secret.toUtf8()),
             "a value passed through extraParameters reached the workspace file");
}

void TestWorkspaceStore::aCredentialInExtraParametersIsRefusedAtTheBoundary() {
    // The other half: even in memory, a caller-supplied "password" must not
    // reach libpq's parameter array, because that is the path that would make
    // it a credential this application accepted responsibility for.
    const QString secret = test::uniqueTestPassword();

    db::ConnectionConfig config;
    config.id = QStringLiteral("boundary");
    config.host = QStringLiteral("db.internal");
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    config.extraParameters.insert(QStringLiteral("password"), secret);
    config.extraParameters.insert(QStringLiteral("options"),
                                  QStringLiteral("-c default_transaction_read_only=off"));

    const db::ConnectionParameters parameters = db::ConnectionParameters::build(config, QString());

    bool sawSecret = false;
    bool sawOptions = false;
    for (int i = 0; parameters.keywords()[i] != nullptr; ++i) {
        const QByteArray keyword(parameters.keywords()[i]);
        const QByteArray value(parameters.values()[i] == nullptr ? "" : parameters.values()[i]);
        if (value.contains(secret.toUtf8())) {
            sawSecret = true;
        }
        if (keyword == "options") {
            sawOptions = true;
        }
    }
    QVERIFY2(!sawSecret, "a password in extraParameters reached the libpq parameter array");
    QVERIFY2(!sawOptions, "a caller-supplied options would have replaced read-only enforcement");
}

void TestWorkspaceStore::everyWorkspaceArtifactIsOwnerOnly() {
    // The confidentiality claim covers every file that holds workspace rows,
    // not only the database: the WAL holds commits it has not absorbed, and
    // the migration backup is a whole copy of it. An earlier version of this
    // checked the database alone.
    const QString file = path();

    // Written at schema 1 so opening it takes a migration, which is what
    // creates the backup.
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

    // Group- and world-readable to begin with, the way the process umask
    // leaves it. If the pass does nothing, this test fails.
    QVERIFY(QFile::setPermissions(file,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ReadGroup | QFileDevice::ReadOther));

    WorkspaceStore store;
    const app::WorkspaceOpenResult result = store.open(file);
    QVERIFY(result.isUsable());
    QVERIFY2(result.confidentialityWarning.isEmpty(), qPrintable(result.confidentialityWarning));
    QVERIFY2(!result.backupPath.isEmpty(), "the migration should have taken a backup");

    QVERIFY(store.setSetting(QStringLiteral("k"), QStringLiteral("v")));
    store.close();

    if (::geteuid() == 0) {
        QSKIP("running as root, which can change the permissions of any file");
    }

    constexpr QFileDevice::Permissions kOthers = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                                 QFileDevice::ReadOther | QFileDevice::WriteOther;

    QStringList checked;
    for (const QString& candidate :
         {file, file + QStringLiteral("-wal"), file + QStringLiteral("-shm"), result.backupPath}) {
        if (!QFileInfo::exists(candidate)) {
            continue;
        }
        const QFileDevice::Permissions permissions = QFile::permissions(candidate);
        QVERIFY2((permissions & kOthers) == QFileDevice::Permissions{},
                 qPrintable(QStringLiteral("%1 is %2")
                                .arg(candidate)
                                .arg(static_cast<int>(permissions), 0, 8)));
        QVERIFY(permissions.testFlag(QFileDevice::ReadOwner));
        checked.append(candidate);
    }

    // The backup is the one that used to be missed, so its presence in the
    // list is part of what this asserts.
    QVERIFY2(checked.contains(result.backupPath), "the migration backup was never checked");
    QVERIFY(checked.size() >= 2);
}

void TestWorkspaceStore::tighteningNeverGrantsPermissionItDidNotFind() {
    // An earlier version set an explicit owner-rwx mask, which handed write
    // access back to a file whose owner permission had deliberately been
    // removed. Restricting must only ever subtract.
    const QString file = path();
    {
        WorkspaceStore store;
        QVERIFY(store.open(file).isUsable());
    }

    // Owner-read only: no write, for anyone.
    QVERIFY(QFile::setPermissions(file, QFileDevice::ReadOwner));
    QVERIFY(WorkspaceStore::restrictOne(file));
    const QFileDevice::Permissions after = QFile::permissions(file);
    QVERIFY2(!after.testFlag(QFileDevice::WriteOwner),
             "restricting granted a write permission that was deliberately removed");
    QVERIFY(after.testFlag(QFileDevice::ReadOwner));

    QVERIFY(QFile::setPermissions(file, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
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
                      .filePath = {},
                      .cursorPosition = 12,
                      .splitterState = QByteArray("\x01\x02\x00\x03", 4),
                      .isCurrent = false},
        app::TabState{.connectionId = config.id,
                      .position = 1,
                      .sql = {},
                      .filePath = QStringLiteral("/srv/sql/Отчёт report.sql"),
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
    // A file tab keeps its path, and a console has none.
    QVERIFY(loaded.at(0).filePath.isEmpty());
    QCOMPARE(loaded.at(1).filePath, QStringLiteral("/srv/sql/Отчёт report.sql"));
    QVERIFY(loaded.at(1).sql.isEmpty());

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
                                             .filePath = {},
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
    if (::geteuid() == 0) {
        // root ignores directory permissions, so there is no unwritable
        // directory to test against. Skipped rather than silently passing --
        // a great many CI containers run as root, and a permission test that
        // quietly does nothing there is worse than one that says so.
        QSKIP("running as root, where a read-only directory is still writable");
    }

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

void TestWorkspaceStore::aPermissiveUmaskDoesNotLeakTheWorkspace() {
    // 0022 is the common default, and it is what makes a freshly created
    // SQLite file world-readable. The window between creation and the
    // restricting pass is real; this asserts the state the user is left in.
    const mode_t previous = ::umask(022);

    const QString file = path();
    WorkspaceStore store;
    const app::WorkspaceOpenResult result = store.open(file);
    ::umask(previous);

    QVERIFY(result.isUsable());
    QVERIFY2(result.confidentialityWarning.isEmpty(), qPrintable(result.confidentialityWarning));
    QVERIFY(store.setSetting(QStringLiteral("k"), QStringLiteral("v")));
    store.close();

    constexpr QFileDevice::Permissions kOthers = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                                 QFileDevice::ReadOther | QFileDevice::WriteOther;
    for (const QString& candidate :
         {file, file + QStringLiteral("-wal"), file + QStringLiteral("-shm")}) {
        if (!QFileInfo::exists(candidate)) {
            continue;
        }
        QVERIFY2((QFile::permissions(candidate) & kOthers) == QFileDevice::Permissions{},
                 qPrintable(candidate));
    }
}

void TestWorkspaceStore::anUnsecurableArtifactIsReportedRatherThanIgnored() {
    // Failing to secure a file must be reported, not swallowed: documentation
    // claiming a confidentiality this build could not establish is the thing
    // to avoid.
    //
    // A file we do not own is the only unsecurable case a test can create
    // without root. It is reached through a symlink named like one of our
    // artifacts, because setPermissions follows symlinks -- which also means
    // this covers the collection logic that decides what counts as ours.
    // Guarded: on a system where this file is already owner-only there is
    // nothing to change, restrictOne correctly returns true, and the check
    // would be testing the wrong thing rather than failing honestly.
    //
    // And skipped under root, which can chmod anything it likes. Many CI
    // containers run as root, and a security test that quietly succeeds there
    // because the protection was never exercised is worse than none.
    constexpr QFileDevice::Permissions kOthers = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                                 QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                                 QFileDevice::WriteOther | QFileDevice::ExeOther;
    const QString foreign = QStringLiteral("/etc/hostname");
    const bool foreignIsPermissive =
        QFileInfo::exists(foreign) &&
        (QFile::permissions(foreign) & kOthers) != QFileDevice::Permissions{};
    if (foreignIsPermissive) {
        QVERIFY2(!WorkspaceStore::restrictOne(foreign),
                 "chmod on a file owned by root should not have succeeded");
    }

    // A path that does not exist is not a failure: there is nothing to secure.
    QVERIFY(WorkspaceStore::restrictOne(path() + QStringLiteral(".absent")));

    const QString file = path();
    {
        WorkspaceStore store;
        QVERIFY(store.open(file).isUsable());
    }
    if (!foreignIsPermissive) {
        QSKIP("no world-readable root-owned file to stand in for an unsecurable artifact");
    }

    QVERIFY(QFile::link(foreign, file + QStringLiteral(".bak-vFake")));
    const QStringList unsecured = WorkspaceStore::restrictWorkspaceArtifacts(file);
    QFile::remove(file + QStringLiteral(".bak-vFake"));

    QVERIFY2(unsecured.contains(file + QStringLiteral(".bak-vFake")),
             qPrintable(QStringLiteral("unsecured: %1").arg(unsecured.join(QStringLiteral(", ")))));
}

void TestWorkspaceStore::onlyOurOwnDataDirectoryHasItsPermissionsChanged() {
    // A caller can name any path. Changing the permissions of a directory
    // because somebody pointed us at a file inside it is not ours to do --
    // the tests themselves pass temporary directories, and a user could
    // reasonably point the workspace at one they share.
    const QString file = path();
    const QString directory = QFileInfo(file).absolutePath();

    QVERIFY(QFile::setPermissions(directory,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                      QFileDevice::ExeGroup));
    const QFileDevice::Permissions before = QFile::permissions(directory);

    WorkspaceStore store;
    QVERIFY(store.open(file).isUsable());
    store.close();

    QCOMPARE(QFile::permissions(directory), before);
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

void TestWorkspaceStore::thePasswordPolicyRoundTripsAndDefaultsSafely() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig session;
    session.id = QStringLiteral("session");
    session.name = QStringLiteral("Session only");
    session.database = QStringLiteral("app");
    session.user = QStringLiteral("app");
    session.passwordPolicy = db::PasswordPolicy::UntilRestart;
    QVERIFY(store.saveConnection(session, 0));

    db::ConnectionConfig asked;
    asked.id = QStringLiteral("asked");
    asked.name = QStringLiteral("Ask me");
    asked.database = QStringLiteral("app");
    asked.user = QStringLiteral("app");
    asked.passwordPolicy = db::PasswordPolicy::Never;
    QVERIFY(store.saveConnection(asked, 1));

    const QList<db::ConnectionConfig> loaded = store.connections();
    QCOMPARE(loaded.size(), 2);
    QCOMPARE(loaded.at(0).passwordPolicy, db::PasswordPolicy::UntilRestart);
    QCOMPARE(loaded.at(1).passwordPolicy, db::PasswordPolicy::Never);

    // A value this build does not recognise keeps the connection working
    // rather than silently forgetting a password the user asked to be kept.
    QCOMPARE(db::passwordPolicyFromString(QStringLiteral("from-the-future")),
             db::PasswordPolicy::Forever);
    QCOMPARE(db::passwordPolicyFromString(QString()), db::PasswordPolicy::Forever);
}

void TestWorkspaceStore::theVisibleSchemaChoiceRoundTrips() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig narrowed;
    narrowed.id = QStringLiteral("narrowed");
    narrowed.name = QStringLiteral("Narrowed");
    narrowed.database = QStringLiteral("app");
    narrowed.user = QStringLiteral("app");
    // A name with a comma and one with a newline: the reason this column is
    // JSON rather than a delimited string, since a quoted PostgreSQL
    // identifier can contain either and a separator would corrupt both.
    narrowed.visibleSchemas = {
        QStringLiteral("app"), QStringLiteral("odd,name"), QStringLiteral("two\nlines")};
    narrowed.showSystemSchemas = true;
    QVERIFY(store.saveConnection(narrowed, 0));

    db::ConnectionConfig everything;
    everything.id = QStringLiteral("everything");
    everything.name = QStringLiteral("Everything");
    everything.database = QStringLiteral("app");
    everything.user = QStringLiteral("app");
    QVERIFY(store.saveConnection(everything, 1));

    const QList<db::ConnectionConfig> loaded = store.connections();
    QCOMPARE(loaded.size(), 2);
    QCOMPARE(loaded.at(0).visibleSchemas, narrowed.visibleSchemas);
    QVERIFY(loaded.at(0).showSystemSchemas);

    // Empty means "all of them", and it has to survive as empty rather than
    // coming back as a list containing one blank name -- which would match no
    // schema at all and leave the sidebar empty.
    QVERIFY(loaded.at(1).visibleSchemas.isEmpty());
    QVERIFY(!loaded.at(1).showSystemSchemas);
}

void TestWorkspaceStore::theTunnelSettingsRoundTripAndCarryNoSecret() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    db::ConnectionConfig config;
    config.id = QStringLiteral("tunnelled");
    config.name = QStringLiteral("Behind a jump host");
    config.host = QStringLiteral("db.internal");
    config.port = 5432;
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    config.sshEnabled = true;
    config.sshHost = QStringLiteral("jump.example");
    config.sshPort = 2222;
    config.sshUser = QStringLiteral("deploy");
    config.sshKeyFile = QStringLiteral("/home/someone/.ssh/id_ed25519");
    QVERIFY(store.saveConnection(config, 0));

    const QList<db::ConnectionConfig> loaded = store.connections();
    QCOMPARE(loaded.size(), 1);
    QVERIFY(loaded.first().sshEnabled);
    QCOMPARE(loaded.first().sshHost, QStringLiteral("jump.example"));
    QCOMPARE(loaded.first().sshPort, 2222);
    QCOMPARE(loaded.first().sshUser, QStringLiteral("deploy"));
    QCOMPARE(loaded.first().sshKeyFile, config.sshKeyFile);
    // The database's own address is untouched: turning the tunnel off must not
    // require editing it back to where the server actually is.
    QCOMPARE(loaded.first().host, QStringLiteral("db.internal"));

    // And there is no SSH password column to hold one. Authentication is the
    // agent or a key file, permanently -- a column here would be a credential
    // this application has to store, and there is no version of that better
    // than the agent the user already runs.
    sqlite3* handle = nullptr;
    QCOMPARE(sqlite3_open(path().toUtf8().constData(), &handle), SQLITE_OK);
    sqlite3_stmt* statement = nullptr;
    QCOMPARE(sqlite3_prepare_v2(handle, "PRAGMA table_info(connections)", -1, &statement, nullptr),
             SQLITE_OK);
    QStringList columns;
    while (sqlite3_step(statement) == SQLITE_ROW) {
        columns.append(
            QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(statement, 1))));
    }
    sqlite3_finalize(statement);
    sqlite3_close(handle);

    QVERIFY2(columns.contains(QStringLiteral("ssh_host")), qPrintable(columns.join(u',')));
    for (const QString& column : columns) {
        QVERIFY2(!column.contains(QStringLiteral("password"), Qt::CaseInsensitive) ||
                     column == QStringLiteral("password_policy"),
                 qPrintable(QStringLiteral("unexpected credential column: %1").arg(column)));
    }
}

void TestWorkspaceStore::historyIsRedactedOnTheWayInAndCanBeCleared() {
    WorkspaceStore store;
    QVERIFY(store.open(path()).isUsable());

    app::HistoryEntry ordinary;
    ordinary.connectionName = QStringLiteral("local");
    ordinary.statement = QStringLiteral("SELECT id FROM app.customer");
    ordinary.durationMs = 12;
    QVERIFY(store.recordHistory(ordinary));

    app::HistoryEntry secret;
    secret.connectionName = QStringLiteral("local");
    secret.statement = QStringLiteral("CREATE ROLE app LOGIN PASSWORD 'hunter2'");
    secret.succeeded = false;
    QVERIFY(store.recordHistory(secret));

    // Blank statements are not history.
    app::HistoryEntry empty;
    empty.statement = QStringLiteral("   ");
    QVERIFY(!store.recordHistory(empty));

    const QList<app::HistoryEntry> entries = store.history();
    QCOMPARE(entries.size(), 2);
    // Newest first, which is the only order anyone reads a history in.
    QVERIFY2(entries.at(0).statement.contains(QStringLiteral("CREATE ROLE")),
             qPrintable(entries.at(0).statement));
    QVERIFY(!entries.at(0).succeeded);

    // Redacted before it was written, not on the way out: the file itself must
    // never have held it, because the WAL and any backup would have it too.
    QVERIFY2(!entries.at(0).statement.contains(QStringLiteral("hunter2")),
             qPrintable(entries.at(0).statement));

    QString raw;
    {
        sqlite3* handle = nullptr;
        QCOMPARE(sqlite3_open(path().toUtf8().constData(), &handle), SQLITE_OK);
        sqlite3_stmt* statement = nullptr;
        QCOMPARE(
            sqlite3_prepare_v2(handle, "SELECT statement FROM history", -1, &statement, nullptr),
            SQLITE_OK);
        while (sqlite3_step(statement) == SQLITE_ROW) {
            raw +=
                QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(statement, 0)));
        }
        sqlite3_finalize(statement);
        sqlite3_close(handle);
    }
    QVERIFY2(!raw.contains(QStringLiteral("hunter2")),
             "the secret reached the file itself, which redaction on read would not fix");

    QCOMPARE(entries.at(1).durationMs, qint64{12});

    // Clearing is a promise the product makes, because redaction is admitted
    // to be incomplete. It has to actually delete.
    QVERIFY(store.clearHistory());
    QVERIFY(store.history().isEmpty());
}

namespace {

app::HistoryEntry historyOf(const QString& statement) {
    app::HistoryEntry entry;
    entry.connectionName = QStringLiteral("local");
    entry.statement = statement;
    return entry;
}

} // namespace

void TestWorkspaceStore::clearedHistoryIsGoneFromEveryFile() {
    // SQLite deletes a row by forgetting where it is. What the user was told
    // is that it is gone, so the question is asked of the bytes on disk --
    // while the workspace is open, since that is when they clear it.
    const QString file = path();
    const QString secret = test::uniqueTestPassword();
    {
        // Written the way an older build did: without secure_delete, and with
        // rows already deleted that way.
        WorkspaceStore store;
        QVERIFY(store.open(file).isUsable());
    }
    {
        sqlite3* handle = nullptr;
        QCOMPARE(sqlite3_open(file.toUtf8().constData(), &handle), SQLITE_OK);
        const QByteArray sql = "PRAGMA secure_delete = OFF;"
                               "INSERT INTO history (connection_id, connection, statement, ran_at, "
                               "duration_ms, succeeded) VALUES ('', '', 'old " +
                               secret.toUtf8() + "', '', 0, 1); DELETE FROM history;";
        QCOMPARE(sqlite3_exec(handle, sql.constData(), nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(handle);
    }
    const auto filesHolding = [&](const QString& text) {
        QStringList found;
        const QFileInfo info(file);
        for (const QFileInfo& each : info.absoluteDir().entryInfoList(QDir::Files)) {
            QFile raw(each.absoluteFilePath());
            if (raw.open(QIODevice::ReadOnly) && raw.readAll().contains(text.toUtf8())) {
                found.append(each.fileName());
            }
        }
        return found;
    };

    WorkspaceStore store;
    QVERIFY(store.open(file).isUsable());
    QVERIFY(store.recordHistory(historyOf(QStringLiteral("SELECT '%1'").arg(secret))));
    QFile backup(file + QStringLiteral(".bak-v3"));
    QVERIFY(backup.open(QIODevice::WriteOnly));
    backup.write(secret.toUtf8());
    backup.close();
    // Not a backup of ours, whatever it looks like.
    QFile other(file + QStringLiteral(".bak-v3.mine"));
    QVERIFY(other.open(QIODevice::WriteOnly));
    other.close();
    QVERIFY2(filesHolding(secret).size() >= 2, "the scan has to be able to find it");

    QVERIFY2(store.clearHistory(), qPrintable(store.clearHistoryError()));
    QCOMPARE(filesHolding(secret), QStringList());
    QVERIFY(!QFile::exists(backup.fileName()));
    QVERIFY(QFile::exists(other.fileName()));
}

void TestWorkspaceStore::aClearThatCouldNotFinishSaysSo() {
    // Another window reading the workspace pins the write-ahead log, with the
    // deleted statements still in it.
    const QString file = path();
    WorkspaceStore store;
    QVERIFY(store.open(file).isUsable());
    QVERIFY(store.recordHistory(historyOf(QStringLiteral("SELECT 1"))));

    sqlite3* reader = nullptr;
    QCOMPARE(sqlite3_open(file.toUtf8().constData(), &reader), SQLITE_OK);
    QCOMPARE(
        sqlite3_exec(reader, "BEGIN; SELECT count(*) FROM history;", nullptr, nullptr, nullptr),
        SQLITE_OK);
    QVERIFY(!store.clearHistory());
    QVERIFY(!store.clearHistoryError().isEmpty());
    sqlite3_close(reader);
    QVERIFY2(store.clearHistory(), qPrintable(store.clearHistoryError()));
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
    // an error. The password policy defaults to the one that keeps saved
    // connections working.
    QVERIFY(loaded.first().icon.isEmpty());
    QCOMPARE(loaded.first().passwordPolicy, db::PasswordPolicy::Forever);
    // And it shows every schema, which is the only safe reading of a row that
    // predates the column: a migrated connection with an empty sidebar looks
    // exactly like a broken one.
    QVERIFY(loaded.first().visibleSchemas.isEmpty());
    QVERIFY(!loaded.first().showSystemSchemas);

    // And the migrated file accepts an icon from here on.
    db::ConnectionConfig updated = loaded.first();
    updated.icon = QStringLiteral("star");
    QVERIFY(store.saveConnection(updated, 0));
    QCOMPARE(store.connections().first().icon, QStringLiteral("star"));
}

void TestWorkspaceStore::aVersionSixWorkspaceKeepsItsTabsAsConsoles() {
    // Built through the store at the current version, then wound back by
    // hand to what a schema-6 build wrote: no file_path column.
    const QString file = path();
    {
        WorkspaceStore store;
        QVERIFY(store.open(file).isUsable());
        store.close();
    }
    {
        sqlite3* raw = nullptr;
        QCOMPARE(sqlite3_open(file.toUtf8().constData(), &raw), SQLITE_OK);
        const char* backToSix = "ALTER TABLE tabs DROP COLUMN file_path;"
                                "INSERT INTO tabs (connection_id, position, sql_text) "
                                "VALUES (NULL, 0, 'SELECT 6');"
                                "PRAGMA user_version = 6;";
        char* message = nullptr;
        const int rc = sqlite3_exec(raw, backToSix, nullptr, nullptr, &message);
        const QString why = message != nullptr ? QString::fromUtf8(message) : QString();
        sqlite3_free(message);
        sqlite3_close(raw);
        QVERIFY2(rc == SQLITE_OK, qPrintable(why));
    }

    WorkspaceStore store;
    QVERIFY(store.open(file).isUsable());
    QCOMPARE(store.schemaVersion(), WorkspaceStore::kSchemaVersion);
    const QList<app::TabState> loaded = store.tabs();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.first().sql, QStringLiteral("SELECT 6"));
    // A tab from before files existed is a console, not a file with no name.
    QVERIFY(loaded.first().filePath.isEmpty());
}

QTEST_GUILESS_MAIN(TestWorkspaceStore)
#include "tst_workspacestore.moc"
