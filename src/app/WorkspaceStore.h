// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>

#include "app/Sqlite.h"
#include "core/Error.h"
#include "db/api/ConnectionConfig.h"

namespace bazashi::app {

/// One editor tab, as it is remembered between sessions.
struct TabState {
    QString connectionId;
    int position = 0;
    QString sql;
    /// The file the tab edits, or empty for a console. A file tab stores its
    /// text only while it has unsaved changes; otherwise the file is the record,
    /// and a twenty-megabyte script is not copied into the workspace each time
    /// it is saved.
    QString filePath;
    int cursorPosition = 0;
    QByteArray splitterState;
    bool isCurrent = false;
};

enum class WorkspaceOutcome : std::uint8_t {
    Opened,
    /// There was no workspace yet; an empty one was created.
    CreatedNew,
    /// Written by a newer version of bazashi than this one understands.
    TooNew,
    /// SQLITE_CORRUPT or SQLITE_NOTADB, and nothing else.
    Corrupt,
    /// Everything else: permissions, a full disk, a lock, an I/O error.
    Unusable,
};

struct WorkspaceOpenResult {
    WorkspaceOutcome outcome = WorkspaceOutcome::Unusable;
    core::Error error;
    /// Where the pre-migration backup was written, when one was taken.
    QString backupPath;

    /// Set when the workspace could not be made owner-only.
    ///
    /// Not a failure to open: a filesystem that does not carry Unix
    /// permissions is a real place to keep a workspace. It *is* something the
    /// user has to be told, because the alternative is documentation claiming
    /// a confidentiality this build could not establish.
    QString confidentialityWarning;

    [[nodiscard]] bool isUsable() const noexcept {
        return outcome == WorkspaceOutcome::Opened || outcome == WorkspaceOutcome::CreatedNew;
    }
};

/// Connections, tabs, layout and settings, in SQLite.
///
/// A database rather than a config file because the data is relational, needs
/// atomic multi-row updates on quit, and has to survive a crash mid-write. The
/// C API rather than a Qt driver because the difference between SQLITE_CORRUPT
/// and SQLITE_IOERR decides whether a user's workspace gets moved aside or
/// whether they are told their disk is full. See docs/adr/0003.
///
/// **No password is stored here, in any column.** Credentials live in the
/// Secret Service; this file holds only a connection id to look them up by.
/// One statement that was run, as history keeps it.
struct HistoryEntry {
    QString connectionId;
    QString connectionName;
    /// Already redacted when it comes back: see WorkspaceStore::recordHistory.
    QString statement;
    QString ranAt;
    qint64 durationMs = 0;
    bool succeeded = true;
};

class WorkspaceStore {
public:
    /// The schema this build writes. Bumping it means adding a migration.
    static constexpr int kSchemaVersion = 7;

    /// Format version for the opaque blobs the schema cannot describe --
    /// layout state and settings values. The schema version governs tables;
    /// this governs payloads, which is a different problem.
    static constexpr int kBlobFormatVersion = 1;

    WorkspaceStore();
    ~WorkspaceStore();

    WorkspaceStore(const WorkspaceStore&) = delete;
    WorkspaceStore& operator=(const WorkspaceStore&) = delete;

    /// The workspace path for this user, honouring XDG_DATA_HOME.
    [[nodiscard]] static QString defaultPath();

    [[nodiscard]] WorkspaceOpenResult open(const QString& path);
    void close();

    [[nodiscard]] bool isOpen() const noexcept { return m_database != nullptr; }
    [[nodiscard]] int schemaVersion() const;
    [[nodiscard]] QString path() const { return m_path; }

    /// Renames a corrupt or unreadable file aside and starts fresh. Only ever
    /// called after the user has agreed: doing it automatically would destroy
    /// their state in response to a transient failure.
    [[nodiscard]] WorkspaceOpenResult moveAsideAndRecreate(const QString& path);

    // --- connections -------------------------------------------------------

    [[nodiscard]] bool saveConnection(const db::ConnectionConfig& config, int sortOrder);
    [[nodiscard]] QList<db::ConnectionConfig> connections() const;

    // --- history -----------------------------------------------------------
    //
    // Redaction happens on the way in and is deliberately incomplete, so the
    // history is also clearable. See core::sql::redactSecrets.

    bool recordHistory(const HistoryEntry& entry);
    [[nodiscard]] QList<HistoryEntry> history(int limit = 500) const;
    /// Every recorded statement, and every copy of one this application made:
    /// free pages, the write-ahead log and the backups taken before a
    /// migration. False when any of that is left, with the reason in
    /// clearHistoryError().
    [[nodiscard]] bool clearHistory();
    [[nodiscard]] const QString& clearHistoryError() const noexcept { return m_clearError; }
    [[nodiscard]] bool removeConnection(const QString& id);

    // --- tabs --------------------------------------------------------------

    /// Replaces the whole set atomically. Tabs are only meaningful together --
    /// a half-written set would restore a workspace nobody had.
    [[nodiscard]] bool replaceTabs(const QList<TabState>& tabs);
    [[nodiscard]] QList<TabState> tabs() const;

    // --- layout and settings ----------------------------------------------

    [[nodiscard]] bool setLayoutState(const QString& key, const QByteArray& value);
    [[nodiscard]] QByteArray layoutState(const QString& key) const;

    [[nodiscard]] bool setSetting(const QString& key, const QString& value);
    [[nodiscard]] QString setting(const QString& key, const QString& fallback = {}) const;

    /// The database's most recent error message, for reporting a failed write.
    ///
    /// sqlite3_errmsg() is per-connection and describes the last failing call,
    /// so this is meaningful only immediately after a method above returns
    /// false. A caller that wants to keep the text must copy it.
    [[nodiscard]] QString lastError() const;

    /// Removes group and world access from one file. False when the file
    /// exists and the permissions could not be changed. Public because the
    /// "only ever subtracts" property is worth a test of its own.
    [[nodiscard]] static bool restrictOne(const QString& path);

    /// Restricts the database and every artifact beside it, returning the
    /// paths it could not secure.
    [[nodiscard]] static QStringList restrictWorkspaceArtifacts(const QString& path);

private:
    [[nodiscard]] WorkspaceOpenResult openInternal(const QString& path);
    [[nodiscard]] bool applyMigrations(QString* error);
    [[nodiscard]] bool removeMigrationBackups();
    [[nodiscard]] bool takeBackup(QString* backupPath, QString* error);
    [[nodiscard]] bool configure(QString* error);

    sqlite::DatabasePtr m_database;
    /// Artifacts created after the open-time pass that could not be secured.
    QStringList m_unsecuredArtifacts;
    QString m_clearError;
    QString m_path;
};

} // namespace bazashi::app
