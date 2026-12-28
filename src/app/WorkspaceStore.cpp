// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/WorkspaceStore.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRegularExpression>
#include <QStandardPaths>

#include <sqlite3.h>

#include "core/sql/Redact.h"

namespace bazashi::app {
namespace {

/// The advice that goes with an outcome.
///
/// Derived from *what went wrong*, not from where it was noticed. An earlier
/// version built the message at each detection site, so a corrupt file found
/// while setting PRAGMAs was reported with the advice for a permissions
/// problem.
QString nextActionFor(WorkspaceOutcome outcome, const QString& backupPath) {
    switch (outcome) {
    case WorkspaceOutcome::Corrupt:
        return QStringLiteral("The workspace file is damaged. bazashi can move it aside and "
                              "start a new one; the damaged file is kept.");
    case WorkspaceOutcome::TooNew:
        return QStringLiteral("Update bazashi, or start it with a different workspace file.");
    case WorkspaceOutcome::Unusable:
        return backupPath.isEmpty()
                   ? QStringLiteral("Check that the directory is writable and that the disk is "
                                    "not full.")
                   : QStringLiteral("A backup was kept at %1.").arg(backupPath);
    case WorkspaceOutcome::Opened:
    case WorkspaceOutcome::CreatedNew:
        return {};
    }
    return {};
}

/// The visible-schema list, as JSON.
///
/// A schema name is a PostgreSQL identifier and a quoted one can hold a comma,
/// a newline, or whatever else a delimited format would have chosen as its
/// separator. Anything that is not a JSON array of strings decodes to an empty
/// list, which means "show them all" -- the safe reading of a corrupt value.
QString encodeSchemaList(const QStringList& schemas) {
    if (schemas.isEmpty()) {
        return {};
    }
    QJsonArray array;
    for (const QString& schema : schemas) {
        array.append(schema);
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QStringList decodeSchemaList(const QString& text) {
    if (text.isEmpty()) {
        return {};
    }
    const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8());
    if (!document.isArray()) {
        return {};
    }
    QStringList schemas;
    for (const auto& value : document.array()) {
        if (value.isString()) {
            schemas.append(value.toString());
        }
    }
    return schemas;
}

QString nowIso() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

/// Migration 1: the initial schema.
///
/// Note what is absent: there is no password column, anywhere. That is not an
/// omission to be filled in later -- credentials live in the Secret Service,
/// and this file is meant to be safe to copy, back up and paste into a bug
/// report.
/// Where a connection tunnels through, when it does.
///
/// No SSH password column, deliberately and permanently: authentication is the
/// agent or a key file. A password field here would be a credential this
/// application has to store, and there is no version of that better than the
/// agent the user already runs.
constexpr const char* kMigration6 = R"SQL(
ALTER TABLE connections ADD COLUMN ssh_enabled INTEGER NOT NULL DEFAULT 0;
ALTER TABLE connections ADD COLUMN ssh_host TEXT NOT NULL DEFAULT '';
ALTER TABLE connections ADD COLUMN ssh_port INTEGER NOT NULL DEFAULT 22;
ALTER TABLE connections ADD COLUMN ssh_user TEXT NOT NULL DEFAULT '';
ALTER TABLE connections ADD COLUMN ssh_key_file TEXT NOT NULL DEFAULT '';
)SQL";

/// Remembers which file an editor tab was opened from.
constexpr const char* kMigration7 = R"SQL(
ALTER TABLE tabs ADD COLUMN file_path TEXT NOT NULL DEFAULT '';
)SQL";

/// The statement history.
///
/// Redacted before it is written, never after: a secret that reaches the file
/// has reached the file, and deleting it later leaves it in the WAL and in
/// whatever backup ran in between.
constexpr const char* kMigration5 = R"SQL(
CREATE TABLE history (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    connection_id TEXT,
    connection    TEXT NOT NULL DEFAULT '',
    statement     TEXT NOT NULL,
    ran_at        TEXT NOT NULL,
    duration_ms   INTEGER NOT NULL DEFAULT 0,
    succeeded     INTEGER NOT NULL DEFAULT 1
);

CREATE INDEX history_ran_at_idx ON history (ran_at DESC);
)SQL";

/// Which schemas a connection shows, and whether the system ones are listed.
///
/// The list is JSON rather than a delimited string: a schema name is a
/// PostgreSQL identifier, and a quoted one may contain a comma, a newline or
/// anything else that would have been picked as a separator.
constexpr const char* kMigration4 = R"SQL(
ALTER TABLE connections ADD COLUMN visible_schemas TEXT NOT NULL DEFAULT '';
ALTER TABLE connections ADD COLUMN show_system_schemas INTEGER NOT NULL DEFAULT 0;
)SQL";

/// Records how long each connection's password is kept.
constexpr const char* kMigration3 = R"SQL(
ALTER TABLE connections ADD COLUMN password_policy TEXT NOT NULL DEFAULT 'forever';
)SQL";

/// Adds the optional per-connection icon.
///
/// A separate migration rather than an edit to kMigration1: an existing
/// workspace has already run migration 1 and will never run it again, so
/// changing it would leave every installed copy without the column.
constexpr const char* kMigration2 = R"SQL(
ALTER TABLE connections ADD COLUMN icon TEXT NOT NULL DEFAULT '';
)SQL";

constexpr const char* kMigration1 = R"SQL(
CREATE TABLE connections (
    id                 TEXT PRIMARY KEY,
    name               TEXT NOT NULL,
    host               TEXT NOT NULL,
    port               INTEGER NOT NULL,
    database_name      TEXT NOT NULL,
    username           TEXT NOT NULL,
    ssl_mode           TEXT NOT NULL,
    environment        TEXT NOT NULL,
    read_only          INTEGER NOT NULL DEFAULT 0,
    connect_timeout_ms INTEGER NOT NULL DEFAULT 10000,
    sort_order         INTEGER NOT NULL DEFAULT 0,
    created_at         TEXT NOT NULL
);

CREATE TABLE tabs (
    id              INTEGER PRIMARY KEY AUTOINCREMENT,
    connection_id   TEXT REFERENCES connections(id) ON DELETE CASCADE,
    position        INTEGER NOT NULL,
    sql_text        TEXT NOT NULL DEFAULT '',
    cursor_position INTEGER NOT NULL DEFAULT 0,
    splitter_state  BLOB,
    is_current      INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX tabs_position_idx ON tabs (position);

CREATE TABLE layout_state (
    key            TEXT PRIMARY KEY,
    value          BLOB NOT NULL,
    format_version INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE settings (
    key            TEXT PRIMARY KEY,
    value          TEXT NOT NULL,
    format_version INTEGER NOT NULL DEFAULT 1
);
)SQL";

} // namespace

WorkspaceStore::WorkspaceStore() = default;

WorkspaceStore::~WorkspaceStore() = default;

QString WorkspaceStore::defaultPath() {
    // QStandardPaths honours XDG_DATA_HOME, which is what lets tests redirect
    // it and what lets people with unusual setups keep working.
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(directory);
    return directory + QStringLiteral("/workspace.db");
}

bool WorkspaceStore::restrictOne(const QString& path) {
    if (!QFileInfo::exists(path)) {
        return true;
    }

    constexpr QFileDevice::Permissions kOthers = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                                 QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                                 QFileDevice::WriteOther | QFileDevice::ExeOther;

    const QFileDevice::Permissions current = QFile::permissions(path);
    const QFileDevice::Permissions wanted = current & ~kOthers;
    if (wanted == current) {
        return true;
    }
    if (!QFile::setPermissions(path, wanted)) {
        return false;
    }
    // Verified rather than assumed: setPermissions can report success on a
    // filesystem that silently ignores the request, and "we asked" is not the
    // same claim as "it is owner-only".
    return (QFile::permissions(path) & kOthers) == QFileDevice::Permissions{};
}

QStringList WorkspaceStore::restrictWorkspaceArtifacts(const QString& path) {
    // Every file that holds workspace rows, not just the database. The WAL
    // holds commits the database has not absorbed; the migration backup is a
    // whole copy of it; the damaged-file backup is the copy kept when a
    // workspace is moved aside.
    QStringList unsecured;

    QStringList targets{path, path + QStringLiteral("-wal"), path + QStringLiteral("-shm")};

    const QFileInfo info(path);
    const QDir directory = info.absoluteDir();
    const QString prefix = info.fileName();
    for (const QFileInfo& sibling :
         directory.entryInfoList(QDir::Files | QDir::Hidden, QDir::Name)) {
        // `.bak-vN`, `.damaged-<stamp>` and that backup's own sidecars.
        if (sibling.fileName().startsWith(prefix) &&
            !targets.contains(sibling.absoluteFilePath())) {
            targets.append(sibling.absoluteFilePath());
        }
    }

    // The containing directory is tightened only when it is this application's
    // own data directory. A caller can name any path -- tests do -- and
    // changing the permissions of somebody's home directory because they
    // pointed us at a file inside it is not ours to do.
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!appData.isEmpty() && QFileInfo(appData).absoluteFilePath() == directory.absolutePath()) {
        targets.prepend(directory.absolutePath());
    }

    for (const QString& target : targets) {
        if (!restrictOne(target)) {
            unsecured.append(target);
        }
    }
    return unsecured;
}

void WorkspaceStore::close() {
    m_database.reset();
    m_path.clear();
}

bool WorkspaceStore::configure(QString* error) {
    // WAL so a crash mid-write leaves a recoverable database, and a busy
    // timeout so a second bazashi window waits rather than failing outright.
    return sqlite::exec(m_database.get(), QStringLiteral("PRAGMA journal_mode = WAL;"), error) &&
           sqlite::exec(m_database.get(), QStringLiteral("PRAGMA foreign_keys = ON;"), error) &&
           sqlite::exec(m_database.get(), QStringLiteral("PRAGMA busy_timeout = 5000;"), error) &&
           sqlite::exec(m_database.get(), QStringLiteral("PRAGMA synchronous = NORMAL;"), error) &&
           // A deleted row is otherwise only marked free, and its text stays in
           // the file until something happens to reuse the page.
           sqlite::exec(m_database.get(), QStringLiteral("PRAGMA secure_delete = ON;"), error);
}

int WorkspaceStore::schemaVersion() const {
    if (!m_database) {
        return -1;
    }
    sqlite::Statement statement(m_database.get(), QStringLiteral("PRAGMA user_version;"));
    if (!statement.isValid() || !statement.step()) {
        return -1;
    }
    return statement.columnInt(0);
}

bool WorkspaceStore::takeBackup(QString* backupPath, QString* error) {
    const QString target = m_path + QStringLiteral(".bak-v%1").arg(schemaVersion());

    // VACUUM INTO, never a filesystem copy. The database runs in WAL mode, so
    // copying the file while it is open captures one whose recent commits live
    // in the -wal sidecar: a backup that looks fine right up until it is
    // needed.
    QFile::remove(target);
    const QString sql = QStringLiteral("VACUUM INTO '%1';")
                            .arg(QString(target).replace(QLatin1Char('\''), QLatin1String("''")));
    if (!sqlite::exec(m_database.get(), sql, error)) {
        return false;
    }

    // Restricted the moment it exists. A whole copy of the workspace left at
    // the process umask is the same disclosure as the workspace itself, and it
    // is created after the pass that ran when the store was opened.
    if (!restrictOne(target)) {
        // Not fatal: the migration it is protecting still has to run, and the
        // open result carries the confidentiality warning for the user.
        m_unsecuredArtifacts.append(target);
    }

    if (backupPath != nullptr) {
        *backupPath = target;
    }
    return true;
}

bool WorkspaceStore::applyMigrations(QString* error) {
    const int current = schemaVersion();
    if (current >= kSchemaVersion) {
        return true;
    }

    // Each migration in its own transaction, so a failure leaves the database
    // at the last version that fully applied rather than half-way through one.
    for (int version = current + 1; version <= kSchemaVersion; ++version) {
        if (!sqlite::exec(m_database.get(), QStringLiteral("BEGIN IMMEDIATE;"), error)) {
            return false;
        }

        bool ok = true;
        switch (version) {
        case 1:
            ok = sqlite::exec(m_database.get(), QString::fromUtf8(kMigration1), error);
            break;
        case 2:
            ok = sqlite::exec(m_database.get(), QString::fromUtf8(kMigration2), error);
            break;
        case 3:
            ok = sqlite::exec(m_database.get(), QString::fromUtf8(kMigration3), error);
            break;
        case 4:
            ok = sqlite::exec(m_database.get(), QString::fromUtf8(kMigration4), error);
            break;
        case 5:
            ok = sqlite::exec(m_database.get(), QString::fromUtf8(kMigration5), error);
            break;
        case 6:
            ok = sqlite::exec(m_database.get(), QString::fromUtf8(kMigration6), error);
            break;
        case 7:
            ok = sqlite::exec(m_database.get(), QString::fromUtf8(kMigration7), error);
            break;
        default:
            ok = false;
            if (error != nullptr) {
                *error = QStringLiteral("no migration for schema version %1").arg(version);
            }
            break;
        }

        if (ok) {
            ok = sqlite::exec(
                m_database.get(), QStringLiteral("PRAGMA user_version = %1;").arg(version), error);
        }

        if (!ok) {
            sqlite::rollbackQuietly(m_database.get());
            return false;
        }

        if (!sqlite::exec(m_database.get(), QStringLiteral("COMMIT;"), error)) {
            return false;
        }
    }

    return true;
}

WorkspaceOpenResult WorkspaceStore::openInternal(const QString& path) {
    WorkspaceOpenResult result;
    m_path = path;

    const bool existed = QFileInfo::exists(path);
    static_cast<void>(restrictWorkspaceArtifacts(path));

    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(
        path.toUtf8().constData(), &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    m_database.reset(raw);

    if (rc != SQLITE_OK || !m_database) {
        const QString message = m_database
                                    ? sqlite::errorMessage(m_database.get())
                                    : QStringLiteral("could not open the workspace database");
        // Only genuine corruption gets the destructive treatment. A read-only
        // filesystem or a full disk is a different problem with a different
        // answer.
        result.outcome =
            sqlite::isCorruption(rc) ? WorkspaceOutcome::Corrupt : WorkspaceOutcome::Unusable;
        result.error = core::Error(core::ErrorKind::LocalState, message)
                           .withDetail(path)
                           .withNextAction(nextActionFor(result.outcome, result.backupPath));
        m_database.reset();
        return result;
    }

    QString error;
    if (!configure(&error)) {
        const int extended = sqlite::extendedErrorCode(m_database.get());
        result.outcome =
            sqlite::isCorruption(extended) ? WorkspaceOutcome::Corrupt : WorkspaceOutcome::Unusable;
        result.error = core::Error(core::ErrorKind::LocalState, error)
                           .withDetail(path)
                           .withNextAction(nextActionFor(result.outcome, result.backupPath));
        m_database.reset();
        return result;
    }

    const int version = schemaVersion();

    // Refused, not opened. A newer bazashi may have added columns this build
    // would silently ignore, and writing to it would quietly lose the user's
    // newer settings.
    if (version > kSchemaVersion) {
        result.outcome = WorkspaceOutcome::TooNew;
        result.error =
            core::Error(core::ErrorKind::LocalState,
                        QStringLiteral("This workspace was written by a newer version of "
                                       "bazashi (format %1; this build understands %2).")
                            .arg(version)
                            .arg(kSchemaVersion))
                .withDetail(path)
                .withNextAction(nextActionFor(WorkspaceOutcome::TooNew, QString()));
        m_database.reset();
        return result;
    }

    // Applied again now the files exist: on a first run there was nothing to
    // restrict before sqlite3_open created them. Between those two passes the
    // database inherits the process umask, which the directory restriction
    // above is what actually covers -- and if that failed, the warning below
    // is how the user finds out.
    m_unsecuredArtifacts.clear();
    QStringList unsecured = restrictWorkspaceArtifacts(m_path);

    if (existed && version > 0 && version < kSchemaVersion) {
        // Backed up before the schema is touched, so a failed migration is
        // recoverable rather than merely reported.
        QString backupError;
        if (takeBackup(&result.backupPath, &backupError)) {
            // Best effort: a failed backup is reported through the migration
            // path below if the migration itself then fails.
        }
    }

    if (!applyMigrations(&error)) {
        const int extended = sqlite::extendedErrorCode(m_database.get());
        result.outcome =
            sqlite::isCorruption(extended) ? WorkspaceOutcome::Corrupt : WorkspaceOutcome::Unusable;
        result.error = core::Error(core::ErrorKind::LocalState,
                                   QStringLiteral("Could not update the workspace: %1").arg(error))
                           .withDetail(path)
                           .withNextAction(nextActionFor(result.outcome, result.backupPath));
        m_database.reset();
        return result;
    }

    // The migration backup is created after the pass above, so whatever it
    // could not secure is collected separately and joined here.
    unsecured += m_unsecuredArtifacts;

    if (!unsecured.isEmpty()) {
        // Reported, not fatal. A filesystem without Unix permissions is a real
        // place to keep a workspace; documentation claiming a confidentiality
        // this build could not establish is not acceptable either way.
        result.confidentialityWarning =
            QObject::tr("The workspace could not be made readable only by you: %1. Anyone "
                        "with an account on this machine can read your connection details "
                        "and the SQL in your tabs.")
                .arg(unsecured.join(QStringLiteral(", ")));
    }

    result.outcome = existed ? WorkspaceOutcome::Opened : WorkspaceOutcome::CreatedNew;
    return result;
}

WorkspaceOpenResult WorkspaceStore::open(const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    return openInternal(path);
}

WorkspaceOpenResult WorkspaceStore::moveAsideAndRecreate(const QString& path) {
    close();

    const QString stamp =
        QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-hhmmss"));
    const QString aside = QStringLiteral("%1.damaged-%2").arg(path, stamp);

    // The sidecars go too. Leaving a -wal behind next to a fresh database is
    // how a "clean start" turns into a second corrupt one.
    QFile::rename(path, aside);
    QFile::rename(path + QStringLiteral("-wal"), aside + QStringLiteral("-wal"));
    QFile::rename(path + QStringLiteral("-shm"), aside + QStringLiteral("-shm"));

    WorkspaceOpenResult result = openInternal(path);
    result.backupPath = aside;

    // The moved-aside copy is a whole workspace as well.
    for (const QString& suffix : {QString(), QStringLiteral("-wal"), QStringLiteral("-shm")}) {
        if (!restrictOne(aside + suffix)) {
            result.confidentialityWarning =
                QObject::tr("The damaged workspace kept at %1 could not be made readable "
                            "only by you.")
                    .arg(aside);
        }
    }
    return result;
}

// --- connections -----------------------------------------------------------

bool WorkspaceStore::saveConnection(const db::ConnectionConfig& config, int sortOrder) {
    if (!m_database) {
        return false;
    }

    sqlite::Statement statement(
        m_database.get(),
        QStringLiteral("INSERT INTO connections (id, name, host, port, database_name, username, "
                       "ssl_mode, environment, read_only, connect_timeout_ms, sort_order, "
                       "created_at, icon, password_policy, visible_schemas, show_system_schemas, "
                       "ssh_enabled, ssh_host, ssh_port, ssh_user, ssh_key_file) "
                       "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, "
                       "?16, ?17, ?18, ?19, ?20, ?21) "
                       "ON CONFLICT(id) DO UPDATE SET name = excluded.name, host = excluded.host, "
                       "port = excluded.port, database_name = excluded.database_name, "
                       "username = excluded.username, ssl_mode = excluded.ssl_mode, "
                       "environment = excluded.environment, read_only = excluded.read_only, "
                       "connect_timeout_ms = excluded.connect_timeout_ms, "
                       "sort_order = excluded.sort_order, icon = excluded.icon, "
                       "password_policy = excluded.password_policy, "
                       "visible_schemas = excluded.visible_schemas, "
                       "show_system_schemas = excluded.show_system_schemas, "
                       "ssh_enabled = excluded.ssh_enabled, ssh_host = excluded.ssh_host, "
                       "ssh_port = excluded.ssh_port, ssh_user = excluded.ssh_user, "
                       "ssh_key_file = excluded.ssh_key_file"));
    if (!statement.isValid()) {
        return false;
    }

    statement.bind(1, config.id)
        .bind(2, config.name)
        .bind(3, config.host)
        .bind(4, config.port)
        .bind(5, config.database)
        .bind(6, config.user)
        .bind(7, QString::fromUtf8(db::toLibpqValue(config.sslMode)))
        .bind(8, QString::fromUtf8(db::toString(config.environment)))
        .bind(9, config.readOnly)
        .bind(10, static_cast<qint64>(config.connectTimeout.count()))
        .bind(11, sortOrder)
        .bind(12, nowIso())
        .bind(13, config.icon)
        .bind(14, QString::fromUtf8(db::toString(config.passwordPolicy)))
        .bind(15, encodeSchemaList(config.visibleSchemas))
        .bind(16, config.showSystemSchemas)
        .bind(17, config.sshEnabled)
        .bind(18, config.sshHost)
        .bind(19, config.sshPort)
        .bind(20, config.sshUser)
        .bind(21, config.sshKeyFile);

    return statement.execute();
}

bool WorkspaceStore::recordHistory(const HistoryEntry& entry) {
    if (!m_database || entry.statement.trimmed().isEmpty()) {
        return false;
    }

    sqlite::Statement statement(
        m_database.get(),
        QStringLiteral("INSERT INTO history (connection_id, connection, statement, ran_at, "
                       "duration_ms, succeeded) VALUES (?1, ?2, ?3, ?4, ?5, ?6)"));
    if (!statement.isValid()) {
        return false;
    }

    // Redacted here, on the way in. Writing the statement and cleaning it up
    // afterwards would leave the secret in the file, in the WAL, and in
    // whatever backup ran in between.
    statement.bind(1, entry.connectionId)
        .bind(2, entry.connectionName)
        .bind(3, core::sql::redactSecrets(entry.statement))
        .bind(4, nowIso())
        .bind(5, static_cast<qint64>(entry.durationMs))
        .bind(6, entry.succeeded);
    return statement.execute();
}

QList<HistoryEntry> WorkspaceStore::history(int limit) const {
    QList<HistoryEntry> result;
    if (!m_database) {
        return result;
    }

    sqlite::Statement statement(
        m_database.get(),
        QStringLiteral("SELECT connection_id, connection, statement, ran_at, duration_ms, "
                       "succeeded FROM history ORDER BY id DESC LIMIT ?1"));
    if (!statement.isValid()) {
        return result;
    }
    statement.bind(1, limit);

    while (statement.step()) {
        result.append(HistoryEntry{.connectionId = statement.columnText(0),
                                   .connectionName = statement.columnText(1),
                                   .statement = statement.columnText(2),
                                   .ranAt = statement.columnText(3),
                                   .durationMs = statement.columnInt64(4),
                                   .succeeded = statement.columnBool(5)});
    }
    return result;
}

bool WorkspaceStore::clearHistory() {
    if (!m_database) {
        return false;
    }
    // Named plainly because it is a promise: the product says history can be
    // cleared, and redaction is admitted to be incomplete, so this has to
    // actually remove it rather than mark it hidden.
    //
    // From everywhere it is, in this order: the rows, the free pages an older
    // build left behind, the write-ahead log that still holds both, and the
    // copies taken before a migration.
    if (!sqlite::exec(m_database.get(), QStringLiteral("DELETE FROM history;"), &m_clearError) ||
        !sqlite::exec(m_database.get(), QStringLiteral("VACUUM;"), &m_clearError)) {
        return false;
    }
    sqlite::Statement checkpoint(m_database.get(),
                                 QStringLiteral("PRAGMA wal_checkpoint(TRUNCATE);"));
    // Its first column says whether another connection kept it from finishing.
    if (!checkpoint.isValid() || !checkpoint.step() || checkpoint.columnInt(0) != 0) {
        m_clearError = QStringLiteral("another bazashi window is using the workspace");
        return false;
    }
    return removeMigrationBackups();
}

bool WorkspaceStore::removeMigrationBackups() {
    const QFileInfo workspace(m_path);
    static const QRegularExpression kBackup(QStringLiteral("\\.bak-v[0-9]+\\z"));
    bool removed = true;
    for (const QFileInfo& file :
         workspace.absoluteDir().entryInfoList(QDir::Files | QDir::Hidden)) {
        const QString name = file.fileName();
        if (name.startsWith(workspace.fileName()) &&
            kBackup.match(name).capturedStart() == workspace.fileName().size() &&
            !QFile::remove(file.absoluteFilePath())) {
            m_clearError = QStringLiteral("%1 could not be deleted").arg(name);
            removed = false;
        }
    }
    return removed;
}

QList<db::ConnectionConfig> WorkspaceStore::connections() const {
    QList<db::ConnectionConfig> result;
    if (!m_database) {
        return result;
    }

    sqlite::Statement statement(
        m_database.get(),
        QStringLiteral("SELECT id, name, host, port, database_name, username, ssl_mode, "
                       "environment, read_only, connect_timeout_ms, icon, password_policy, "
                       "visible_schemas, show_system_schemas, ssh_enabled, ssh_host, ssh_port, "
                       "ssh_user, ssh_key_file "
                       "FROM connections ORDER BY sort_order, name"));
    if (!statement.isValid()) {
        return result;
    }

    while (statement.step()) {
        db::ConnectionConfig config;
        config.id = statement.columnText(0);
        config.name = statement.columnText(1);
        config.host = statement.columnText(2);
        config.port = statement.columnInt(3);
        config.database = statement.columnText(4);
        config.user = statement.columnText(5);
        config.sslMode = db::sslModeFromString(statement.columnText(6));
        config.environment = db::environmentFromString(statement.columnText(7));
        config.readOnly = statement.columnBool(8);
        config.connectTimeout = std::chrono::milliseconds(statement.columnInt64(9));
        config.icon = statement.columnText(10);
        config.passwordPolicy = db::passwordPolicyFromString(statement.columnText(11));
        config.visibleSchemas = decodeSchemaList(statement.columnText(12));
        config.showSystemSchemas = statement.columnBool(13);
        config.sshEnabled = statement.columnBool(14);
        config.sshHost = statement.columnText(15);
        config.sshPort = statement.columnInt(16);
        config.sshUser = statement.columnText(17);
        config.sshKeyFile = statement.columnText(18);
        result.append(config);
    }
    return result;
}

bool WorkspaceStore::removeConnection(const QString& id) {
    if (!m_database) {
        return false;
    }
    sqlite::Statement statement(m_database.get(),
                                QStringLiteral("DELETE FROM connections WHERE id = ?1"));
    if (!statement.isValid()) {
        return false;
    }
    statement.bind(1, id);
    return statement.execute();
}

// --- tabs ------------------------------------------------------------------

bool WorkspaceStore::replaceTabs(const QList<TabState>& tabs) {
    if (!m_database) {
        return false;
    }

    // One transaction: tabs are only meaningful together, and a half-written
    // set would restore a workspace the user never had.
    QString error;
    if (!sqlite::exec(m_database.get(), QStringLiteral("BEGIN IMMEDIATE;"), &error)) {
        return false;
    }

    const auto fail = [this] {
        sqlite::rollbackQuietly(m_database.get());
        return false;
    };

    if (!sqlite::exec(m_database.get(), QStringLiteral("DELETE FROM tabs;"), &error)) {
        return fail();
    }

    for (const TabState& tab : tabs) {
        sqlite::Statement statement(
            m_database.get(),
            QStringLiteral("INSERT INTO tabs (connection_id, position, sql_text, "
                           "cursor_position, splitter_state, is_current, file_path) "
                           "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7)"));
        if (!statement.isValid()) {
            return fail();
        }

        if (tab.connectionId.isEmpty()) {
            statement.bindNull(1);
        } else {
            statement.bind(1, tab.connectionId);
        }
        statement.bind(2, tab.position)
            .bind(3, tab.sql)
            .bind(4, tab.cursorPosition)
            .bind(5, tab.splitterState)
            .bind(6, tab.isCurrent)
            .bind(7, tab.filePath);

        if (!statement.execute()) {
            return fail();
        }
    }

    return sqlite::exec(m_database.get(), QStringLiteral("COMMIT;"), &error);
}

QList<TabState> WorkspaceStore::tabs() const {
    QList<TabState> result;
    if (!m_database) {
        return result;
    }

    sqlite::Statement statement(
        m_database.get(),
        QStringLiteral("SELECT connection_id, position, sql_text, cursor_position, "
                       "splitter_state, is_current, file_path FROM tabs ORDER BY position"));
    if (!statement.isValid()) {
        return result;
    }

    while (statement.step()) {
        TabState tab;
        tab.connectionId = statement.columnIsNull(0) ? QString() : statement.columnText(0);
        tab.position = statement.columnInt(1);
        tab.sql = statement.columnText(2);
        tab.cursorPosition = statement.columnInt(3);
        tab.splitterState = statement.columnBlob(4);
        tab.isCurrent = statement.columnBool(5);
        tab.filePath = statement.columnText(6);
        result.append(tab);
    }
    return result;
}

// --- layout and settings ---------------------------------------------------

bool WorkspaceStore::setLayoutState(const QString& key, const QByteArray& value) {
    if (!m_database) {
        return false;
    }
    sqlite::Statement statement(
        m_database.get(),
        QStringLiteral("INSERT INTO layout_state (key, value, format_version) VALUES (?1, ?2, ?3) "
                       "ON CONFLICT(key) DO UPDATE SET value = excluded.value, "
                       "format_version = excluded.format_version"));
    if (!statement.isValid()) {
        return false;
    }
    statement.bind(1, key).bind(2, value).bind(3, kBlobFormatVersion);
    return statement.execute();
}

QByteArray WorkspaceStore::layoutState(const QString& key) const {
    if (!m_database) {
        return {};
    }
    sqlite::Statement statement(
        m_database.get(),
        QStringLiteral("SELECT value, format_version FROM layout_state WHERE key = ?1"));
    if (!statement.isValid()) {
        return {};
    }
    statement.bind(1, key);
    if (!statement.step()) {
        return {};
    }

    // A blob written by a newer format is ignored rather than fed to
    // restoreState(), which would silently produce a layout nobody chose.
    if (statement.columnInt(1) > kBlobFormatVersion) {
        return {};
    }
    return statement.columnBlob(0);
}

bool WorkspaceStore::setSetting(const QString& key, const QString& value) {
    if (!m_database) {
        return false;
    }
    sqlite::Statement statement(
        m_database.get(),
        QStringLiteral("INSERT INTO settings (key, value, format_version) VALUES (?1, ?2, ?3) "
                       "ON CONFLICT(key) DO UPDATE SET value = excluded.value, "
                       "format_version = excluded.format_version"));
    if (!statement.isValid()) {
        return false;
    }
    statement.bind(1, key).bind(2, value).bind(3, kBlobFormatVersion);
    return statement.execute();
}

QString WorkspaceStore::lastError() const {
    if (!m_database) {
        return QStringLiteral("the workspace database is not open");
    }
    return sqlite::errorMessage(m_database.get());
}

QString WorkspaceStore::setting(const QString& key, const QString& fallback) const {
    if (!m_database) {
        return fallback;
    }
    sqlite::Statement statement(m_database.get(),
                                QStringLiteral("SELECT value FROM settings WHERE key = ?1"));
    if (!statement.isValid()) {
        return fallback;
    }
    statement.bind(1, key);
    return statement.step() ? statement.columnText(0) : fallback;
}

} // namespace bazashi::app
