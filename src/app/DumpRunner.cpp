// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/DumpRunner.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThread>

#include "app/ScriptRun.h"
#include "core/sql/PsqlScan.h"

namespace bazashi::app {
namespace {

/// Escapes a field for a .pgpass line, where `:` and `\` are the two
/// characters with meaning.
QString pgpassField(const QString& value) {
    QString escaped = value;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char(':'), QStringLiteral("\\:"));
    return escaped;
}

QStringList connectionArguments(const db::ConnectionConfig& config) {
    // One conninfo rather than --host, --port and --username: the tools have
    // no flag for the SSL mode, and without it they fall back to libpq's
    // `prefer`, which carries on in the clear when a server declines TLS.
    return {QStringLiteral("--dbname=%1").arg(db::ConnectionParameters::conninfo(config)),
            // Never prompt. A tool that stops on a terminal prompt inside a
            // GUI is a tool that hangs with no visible reason.
            QStringLiteral("--no-password")};
}

} // namespace

DumpRunner::DumpRunner(QObject* parent)
    : QObject(parent) {}

DumpRunner::~DumpRunner() {
    stopScan();
    if (m_process != nullptr && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
        m_process->waitForFinished(2000);
    }
    clearPasswordFile();
}

QString DumpRunner::findTool(const QString& name) {
    return QStandardPaths::findExecutable(name);
}

QStringList DumpRunner::argumentsFor(const DumpRequest& request) {
    QStringList arguments = connectionArguments(request.connection);

    switch (request.format) {
    case DumpFormat::Plain:
        arguments.append(QStringLiteral("--format=plain"));
        break;
    case DumpFormat::Custom:
        arguments.append(QStringLiteral("--format=custom"));
        break;
    }

    switch (request.contents) {
    case DumpContents::SchemaAndData:
        break;
    case DumpContents::SchemaOnly:
        arguments.append(QStringLiteral("--schema-only"));
        break;
    case DumpContents::DataOnly:
        arguments.append(QStringLiteral("--data-only"));
        break;
    }

    if (request.cleanFirst) {
        // --if-exists as well: without it a clean restore fails on the first
        // object that was not there, which is most of them on a fresh database.
        arguments.append(QStringLiteral("--clean"));
        arguments.append(QStringLiteral("--if-exists"));
    }

    for (const QString& table : request.tables) {
        arguments.append(QStringLiteral("--table=%1").arg(table));
    }

    arguments.append(QStringLiteral("--file=%1").arg(request.outputPath));
    arguments.append(QStringLiteral("--verbose"));
    return arguments;
}

QString DumpRunner::pgpassLine(const DumpRequest& request) {
    return QStringLiteral("%1:%2:%3:%4:%5\n")
        .arg(pgpassField(request.connection.host),
             QString::number(request.connection.port),
             pgpassField(request.connection.database),
             pgpassField(request.connection.user),
             pgpassField(request.password));
}

std::unique_ptr<QTemporaryFile> DumpRunner::createPasswordFile(const DumpRequest& request,
                                                               QString* error) {
    auto file = std::make_unique<QTemporaryFile>();
    file->setAutoRemove(true);
    if (!file->open()) {
        *error =
            tr("A password file for the dump could not be created: %1").arg(file->errorString());
        return nullptr;
    }

    // Before a byte of the password is written. QTemporaryFile already creates
    // 0600, but this is the file whose permissions matter most in the whole
    // application, so it is asserted rather than assumed.
    if (!file->setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        *error = tr("A password file for the dump could not be made private.");
        return nullptr;
    }

    if (file->write(pgpassLine(request).toUtf8()) < 0 || !file->flush()) {
        *error = tr("A password file for the dump could not be written.");
        return nullptr;
    }
    return file;
}

bool DumpRunner::writePasswordFile(const DumpRequest& request, QString* error) {
    clearPasswordFile();
    if (request.password.isEmpty()) {
        // Peer, trust, or a .pgpass the user already keeps. Nothing to pass.
        return true;
    }
    m_passwordFile = createPasswordFile(request, error);
    return m_passwordFile != nullptr;
}

void DumpRunner::clearPasswordFile() {
    if (m_passwordFile == nullptr) {
        return;
    }
    // Overwritten before it is unlinked. Best effort against a copy left in
    // the filesystem's free space -- not a guarantee, and the class comment
    // does not claim one.
    if (m_passwordFile->isOpen()) {
        const qint64 size = m_passwordFile->size();
        m_passwordFile->seek(0);
        m_passwordFile->write(QByteArray(static_cast<int>(size), '\0'));
        m_passwordFile->flush();
    }
    m_passwordFile = nullptr;
}

void DumpRunner::stopScan() {
    if (m_scan == nullptr) {
        return;
    }
    // It polls the flag between reads, so this waits for one read at most.
    m_scanCancelled->store(true);
    m_scan->wait();
    m_scan.reset();
}

bool DumpRunner::isRunning() const {
    if (m_scan != nullptr) {
        return true;
    }
    return m_process != nullptr && m_process->state() != QProcess::NotRunning;
}

void DumpRunner::cancel() {
    if (m_scan != nullptr) {
        m_scanCancelled->store(true);
        return;
    }
    if (isRunning()) {
        m_process->terminate();
    }
}

bool DumpRunner::start(const QString& tool,
                       const QStringList& arguments,
                       const DumpRequest& request,
                       QString outputPath) {
    if (isRunning()) {
        emit failed(tr("Another dump is already running on this connection."));
        return false;
    }

    const QString executable = findTool(tool);
    if (executable.isEmpty()) {
        emit failed(tr("%1 was not found. It comes with the PostgreSQL client tools — install "
                       "postgresql-client (Debian, Ubuntu) or postgresql (Arch, Fedora).")
                        .arg(tool));
        return false;
    }

    QString error;
    if (!writePasswordFile(request, &error)) {
        emit failed(error);
        return false;
    }

    m_outputPath = std::move(outputPath);
    m_errorLines.clear();

    delete m_process;
    m_process = new QProcess(this);

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    if (m_passwordFile != nullptr) {
        environment.insert(QStringLiteral("PGPASSFILE"), m_passwordFile->fileName());
    }
    // The dump is bytes we are going to read back; anything else and a value
    // round-trips through a different encoding than it was stored in.
    environment.insert(QStringLiteral("PGCLIENTENCODING"), QStringLiteral("UTF8"));
    m_process->setProcessEnvironment(environment);

    connect(m_process, &QProcess::readyReadStandardError, this, [this] {
        const QString text = QString::fromUtf8(m_process->readAllStandardError());
        for (const QString& line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            m_errorLines.append(line);
            emit progress(line);
        }
    });

    connect(
        m_process, &QProcess::finished, this, [this, tool](int code, QProcess::ExitStatus status) {
            clearPasswordFile();
            if (status == QProcess::CrashExit) {
                emit failed(tr("%1 stopped unexpectedly.").arg(tool));
                return;
            }
            if (code != 0) {
                // The tool's own last words, which say far more than an
                // exit code: a version mismatch, a missing table, a denied
                // permission.
                const QString detail =
                    m_errorLines.isEmpty() ? tr("exit code %1").arg(code) : m_errorLines.last();
                emit failed(tr("%1 failed: %2").arg(tool, detail));
                return;
            }
            emit finished(m_outputPath);
        });

    connect(m_process, &QProcess::errorOccurred, this, [this, tool](QProcess::ProcessError) {
        clearPasswordFile();
        emit failed(tr("%1 could not be run: %2").arg(tool, m_process->errorString()));
    });

    m_process->start(executable, arguments);
    return true;
}

bool DumpRunner::dump(const DumpRequest& request) {
    if (request.outputPath.isEmpty()) {
        emit failed(tr("Choose where the dump should be written."));
        return false;
    }
    return start(QStringLiteral("pg_dump"), argumentsFor(request), request, request.outputPath);
}

bool DumpRunner::restore(const DumpRequest& request, const QString& path) {
    if (!QFileInfo::exists(path)) {
        emit failed(tr("%1 does not exist.").arg(path));
        return false;
    }
    // A pipe or a device can say one thing to the check below and another to
    // the tool that reads it next.
    if (!QFileInfo(path).isFile()) {
        emit failed(tr("%1 is not a regular file.").arg(path));
        return false;
    }
    if (isRunning()) {
        emit failed(tr("Another dump is already running on this connection."));
        return false;
    }

    // Chosen from the file, not from a radio button the user has to get right:
    // feeding an archive to psql produces pages of parse errors that read like
    // a corrupt dump rather than like the wrong tool.
    QFile probe(path);
    bool isArchive = false;
    if (probe.open(QIODevice::ReadOnly)) {
        isArchive = probe.read(5) == QByteArray("PGDMP");
    }

    if (isArchive) {
        return start(
            QStringLiteral("pg_restore"), archiveArgumentsFor(request, path), request, path);
    }
    restoreScript(request, path);
    return true;
}

void DumpRunner::restoreScript(const DumpRequest& request, const QString& path) {
    emit progress(tr("Checking the file for psql commands…"));

    // Off this thread: a dump can be many gigabytes, and all of it is read.
    const ScriptFileStamp stamp = ScriptFileStamp::of(path);
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    auto result = std::make_shared<core::sql::PsqlScan>();
    m_scanCancelled = cancelled;
    m_scan.reset(QThread::create([path, cancelled, result] {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            result->readError = file.errorString();
            return;
        }
        *result = core::sql::scanForPsqlCommands(file, cancelled.get());
    }));
    connect(m_scan.get(), &QThread::finished, this, [this, request, path, stamp, result] {
        m_scan->wait();
        // Not deleted from inside its own signal.
        m_scan.release()->deleteLater();

        if (result->cancelled) {
            emit failed(tr("Cancelled before anything was sent."));
        } else if (!result->readError.isEmpty()) {
            emit failed(tr("%1 could not be read: %2").arg(path, result->readError));
        } else if (result->refusal) {
            emit failed(core::sql::refusalError(*result->refusal).toDisplayString());
        } else if (!(ScriptFileStamp::of(path) == stamp)) {
            emit failed(tr("The file changed while it was being checked. Restore it again."));
        } else {
            static_cast<void>(
                start(QStringLiteral("psql"), scriptArgumentsFor(request, path), request, path));
        }
    });
    m_scan->start();
}

QStringList DumpRunner::archiveArgumentsFor(const DumpRequest& request, const QString& path) {
    QStringList arguments = connectionArguments(request.connection);
    if (request.cleanFirst) {
        arguments.append(QStringLiteral("--clean"));
        arguments.append(QStringLiteral("--if-exists"));
    }
    arguments.append(QStringLiteral("--verbose"));
    arguments.append(path);
    return arguments;
}

QStringList DumpRunner::scriptArgumentsFor(const DumpRequest& request, const QString& path) {
    QStringList arguments = connectionArguments(request.connection);
    // The user's ~/.psqlrc is written for an interactive prompt. Here it could
    // change what the script does before its first line runs.
    arguments.append(QStringLiteral("--no-psqlrc"));
    // Stop at the first error rather than plough on: a script that half
    // applied is worse than one that did not start, and the message that
    // matters is the first one.
    arguments.append(QStringLiteral("--set=ON_ERROR_STOP=1"));
    arguments.append(QStringLiteral("--single-transaction"));
    arguments.append(QStringLiteral("--quiet"));
    arguments.append(QStringLiteral("--file=%1").arg(path));
    return arguments;
}

} // namespace bazashi::app
