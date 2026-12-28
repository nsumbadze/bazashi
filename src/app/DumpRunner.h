// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstdint>
#include <memory>

#include "db/api/ConnectionConfig.h"

class QTemporaryFile;
class QThread;

namespace bazashi::app {

enum class DumpFormat : std::uint8_t {
    /// A SQL script. Readable, editable, and restored with psql.
    Plain,
    /// pg_dump's own compressed format. Restored with pg_restore, which can
    /// pick out individual tables and run in parallel.
    Custom,
};

enum class DumpContents : std::uint8_t {
    SchemaAndData,
    SchemaOnly,
    DataOnly,
};

struct DumpRequest {
    /// Where the tool connects: `Connection::sessionTarget()`, not the saved
    /// config, so a tunnelled connection is dumped through its tunnel.
    db::ConnectionConfig connection;
    QString password;
    QString outputPath;
    DumpFormat format = DumpFormat::Plain;
    DumpContents contents = DumpContents::SchemaAndData;
    /// Empty means the whole database. Otherwise `schema.table` entries.
    QStringList tables;
    /// `DROP` before each `CREATE`, so a restore over an existing database
    /// replaces rather than collides.
    bool cleanFirst = false;
};

/// Runs pg_dump, pg_restore or psql against a connection.
///
/// Shelling out rather than reimplementing: pg_dump knows about every object
/// type, every version's quirks, and the ordering that makes a restore work.
/// A hand-written dump is wrong the first time somebody uses a domain, an
/// extension, or a partitioned table.
///
/// **The password is never an argument and never an environment variable.** It
/// goes into a PGPASSFILE created with owner-only permissions and unlinked
/// when the process ends, so it is not visible in `ps`, in a shell history, or
/// to anything reading another user's environment. The command line this
/// reports for display is the real one, which is safe precisely because the
/// secret is not in it.
class DumpRunner : public QObject {
    Q_OBJECT

public:
    explicit DumpRunner(QObject* parent = nullptr);
    ~DumpRunner() override;

    /// The pg_dump on PATH, or empty when there is none.
    [[nodiscard]] static QString findTool(const QString& name);
    /// What a request would run, for the user to read before agreeing to it.
    [[nodiscard]] static QStringList argumentsFor(const DumpRequest& request);
    /// What restoring `path` would run: pg_restore for an archive, psql for a
    /// plain SQL script.
    [[nodiscard]] static QStringList archiveArgumentsFor(const DumpRequest& request,
                                                         const QString& path);
    [[nodiscard]] static QStringList scriptArgumentsFor(const DumpRequest& request,
                                                        const QString& path);

    /// The single .pgpass line this run needs, with `:` and `\` escaped.
    /// Public so a test can check the escaping without starting a process.
    [[nodiscard]] static QString pgpassLine(const DumpRequest& request);

    /// Creates the 0600 password file for a request, or nothing when there is
    /// no password to pass. Public for the test that checks the permissions:
    /// this is the one file in the application whose mode matters most, and a
    /// test that could not see it would be testing nothing.
    [[nodiscard]] static std::unique_ptr<QTemporaryFile>
    createPasswordFile(const DumpRequest& request, QString* error);

    /// Starts a dump. False when it could not be started at all; the reason
    /// arrives through failed().
    bool dump(const DumpRequest& request);

    /// Restores `path` into the request's connection. A plain SQL script goes
    /// through psql, a custom-format archive through pg_restore -- chosen from
    /// the file, because getting it wrong produces an error that reads like a
    /// corrupt dump.
    ///
    /// A script is read through first, off this thread, and refused through
    /// failed() if psql would find a command of its own in it: those can run
    /// any program as this user. See core::sql::scanForPsqlCommands.
    bool restore(const DumpRequest& request, const QString& path);

    void cancel();
    [[nodiscard]] bool isRunning() const;

signals:
    /// A line the tool wrote to stderr: pg_dump's progress, or the reason it
    /// stopped. Passed through rather than summarised.
    void progress(QString line);
    void finished(QString outputPath);
    void failed(QString message);

private:
    [[nodiscard]] bool start(const QString& tool,
                             const QStringList& arguments,
                             const DumpRequest& request,
                             QString outputPath);
    /// Writes a 0600 PGPASSFILE for this run. Empty when there is no password
    /// to pass, which is the ordinary case for peer or trust authentication.
    [[nodiscard]] bool writePasswordFile(const DumpRequest& request, QString* error);
    void clearPasswordFile();
    void restoreScript(const DumpRequest& request, const QString& path);
    void stopScan();

    /// Checking a script before psql gets it. Not a child, so that it is
    /// always waited for before it is deleted.
    std::unique_ptr<QThread> m_scan;
    std::shared_ptr<std::atomic<bool>> m_scanCancelled;

    QProcess* m_process = nullptr;
    std::unique_ptr<QTemporaryFile> m_passwordFile;
    QString m_outputPath;
    QStringList m_errorLines;
};

} // namespace bazashi::app
