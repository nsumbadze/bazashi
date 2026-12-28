// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dumping and restoring with the PostgreSQL client tools.
//
// pg_dump does the work; what is tested here is everything around it, and one
// thing above all: **the password is never on the command line and never in
// the environment**. It goes into a PGPASSFILE created readable by its owner
// only. A dump whose password shows up in `ps` is a dump that leaked a
// credential to every other account on the machine.

#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTest>

#include "app/DumpRunner.h"
#include "support/TestSupport.h"

#include <sys/stat.h>
#include <unistd.h>

using namespace bazashi;

namespace {

app::DumpRequest requestWith(const QString& password) {
    db::ConnectionConfig config;
    config.host = QStringLiteral("db.internal");
    config.port = 5433;
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");

    app::DumpRequest request;
    request.connection = config;
    request.password = password;
    request.outputPath = QStringLiteral("/tmp/orders.sql");
    return request;
}

/// A `psql` that only records that it was started, first on the PATH.
class StandInPsql {
public:
    StandInPsql()
        : m_path(qgetenv("PATH")) {
        QFile script(m_dir.filePath(QStringLiteral("psql")));
        if (script.open(QIODevice::WriteOnly)) {
            script.write("#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$(dirname \"$0\")/started\"\n");
            script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner);
        }
        qputenv("PATH", m_dir.path().toUtf8() + ':' + m_path);
    }
    ~StandInPsql() { qputenv("PATH", m_path); }
    StandInPsql(const StandInPsql&) = delete;
    StandInPsql& operator=(const StandInPsql&) = delete;

    [[nodiscard]] bool wasStarted() const {
        return QFile::exists(m_dir.filePath(QStringLiteral("started")));
    }
    [[nodiscard]] QString write(const QByteArray& sql) const {
        const QString path = m_dir.filePath(QStringLiteral("dump.sql"));
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(sql) == sql.size() ? path : QString();
    }
    [[nodiscard]] QString path(const QString& name) const { return m_dir.filePath(name); }

private:
    QTemporaryDir m_dir;
    QByteArray m_path;
};

} // namespace

class TestDumpRunner : public QObject {
    Q_OBJECT

private slots:
    void theCommandLineNeverCarriesThePassword();
    void theCommandLineCarriesWhereItConnects();
    void everyToolConnectsOnTheSessionsTerms();
    void aRestoreIgnoresThePsqlStartupFile();
    void aScriptWithPsqlCommandsNeverReachesPsql();
    void anOrdinaryScriptDoes();
    void aPipeIsNotRestored();
    void formatAndContentsBecomeFlags();
    void namedTablesBecomeTableFlags();
    void thePasswordFileIsReadableByItsOwnerOnly();
    void thePasswordFileEscapesTheCharactersThatDelimitIt();
    void noPasswordMeansNoPasswordFile();
};

void TestDumpRunner::theCommandLineNeverCarriesThePassword() {
    const QString secret = QStringLiteral("hunter2-not-in-argv");
    const QStringList arguments = app::DumpRunner::argumentsFor(requestWith(secret));

    for (const QString& argument : arguments) {
        QVERIFY2(!argument.contains(secret),
                 qPrintable(QStringLiteral("the password appeared in: %1").arg(argument)));
    }
    // And nothing that would make libpq prompt on a terminal the user cannot
    // see, which is how a GUI ends up hung with no explanation.
    QVERIFY(arguments.contains(QStringLiteral("--no-password")));
}

void TestDumpRunner::theCommandLineCarriesWhereItConnects() {
    const QStringList arguments = app::DumpRunner::argumentsFor(requestWith(QString()));
    const QString conninfo = arguments.filter(QStringLiteral("--dbname=")).value(0);
    QVERIFY2(conninfo.contains(QStringLiteral("host='db.internal'")), qPrintable(conninfo));
    QVERIFY2(conninfo.contains(QStringLiteral("port='5433'")), qPrintable(conninfo));
    QVERIFY2(conninfo.contains(QStringLiteral("user='reader'")), qPrintable(conninfo));
    QVERIFY2(conninfo.contains(QStringLiteral("dbname='orders'")), qPrintable(conninfo));
    QVERIFY(arguments.contains(QStringLiteral("--file=/tmp/orders.sql")));
}

void TestDumpRunner::everyToolConnectsOnTheSessionsTerms() {
    app::DumpRequest request = requestWith(QStringLiteral("hunter2-not-in-argv"));
    request.connection.sslMode = db::SslMode::VerifyFull;
    request.connection.readOnly = true;
    const QString path = QStringLiteral("/tmp/orders.sql");

    for (const QStringList& arguments : {app::DumpRunner::argumentsFor(request),
                                         app::DumpRunner::archiveArgumentsFor(request, path),
                                         app::DumpRunner::scriptArgumentsFor(request, path)}) {
        const QString joined = arguments.join(QLatin1Char('\n'));
        const QStringList targets = arguments.filter(QStringLiteral("--dbname="));
        QCOMPARE(targets.size(), 1);
        // Left out, libpq would use `prefer`: TLS if the server feels like it.
        QVERIFY2(targets.first().contains(QStringLiteral("sslmode='verify-full'")),
                 qPrintable(joined));
        QVERIFY2(targets.first().contains(QStringLiteral("default_transaction_read_only=on")),
                 qPrintable(joined));
        // A second source for any of these could disagree with the first.
        QVERIFY2(arguments.filter(QStringLiteral("--host")).isEmpty(), qPrintable(joined));
        QVERIFY2(!joined.contains(request.password), qPrintable(joined));
    }
}

void TestDumpRunner::aRestoreIgnoresThePsqlStartupFile() {
    const QStringList arguments = app::DumpRunner::scriptArgumentsFor(
        requestWith(QString()), QStringLiteral("/tmp/orders.sql"));
    QVERIFY(arguments.contains(QStringLiteral("--no-psqlrc")));
    QVERIFY(arguments.contains(QStringLiteral("--set=ON_ERROR_STOP=1")));
}

void TestDumpRunner::aScriptWithPsqlCommandsNeverReachesPsql() {
    const StandInPsql psql;
    const QString path = psql.write("SELECT 1;\n\\! touch owned\n");
    QVERIFY(!path.isEmpty());

    app::DumpRunner runner;
    QSignalSpy failed(&runner, &app::DumpRunner::failed);
    QSignalSpy finished(&runner, &app::DumpRunner::finished);
    QVERIFY(runner.restore(requestWith(QString()), path));
    QVERIFY(runner.isRunning());
    QVERIFY(test::waitForCount(failed, 1));

    const QString message = failed.at(0).at(0).toString();
    QVERIFY2(message.contains(QStringLiteral("\\!")), qPrintable(message));
    QVERIFY2(message.contains(QStringLiteral("Line 2")), qPrintable(message));
    QVERIFY(!runner.isRunning());
    QCOMPARE(finished.count(), 0);
    QVERIFY(!psql.wasStarted());
}

void TestDumpRunner::anOrdinaryScriptDoes() {
    // The other half: a check that refused everything would pass the test
    // above. This is the shape of what pg_dump writes today.
    const StandInPsql psql;
    const QString path = psql.write("\\restrict abc123\n\nCOPY t (a) FROM stdin;\n\\N\n\\.\n\n"
                                    "\\unrestrict abc123\n");
    QVERIFY(!path.isEmpty());

    app::DumpRunner runner;
    QSignalSpy failed(&runner, &app::DumpRunner::failed);
    QSignalSpy finished(&runner, &app::DumpRunner::finished);
    QVERIFY(runner.restore(requestWith(QString()), path));
    QVERIFY(test::waitForCount(finished, 1));
    QCOMPARE(failed.count(), 0);
    QVERIFY(psql.wasStarted());
}

void TestDumpRunner::aPipeIsNotRestored() {
    // A pipe gives the check one answer and psql another.
    const StandInPsql psql;
    const QString path = psql.path(QStringLiteral("pipe"));
    QCOMPARE(::mkfifo(path.toUtf8().constData(), 0600), 0);

    app::DumpRunner runner;
    QSignalSpy failed(&runner, &app::DumpRunner::failed);
    QVERIFY(!runner.restore(requestWith(QString()), path));
    QCOMPARE(failed.count(), 1);
    QVERIFY(!psql.wasStarted());
}

void TestDumpRunner::formatAndContentsBecomeFlags() {
    app::DumpRequest request = requestWith(QString());
    request.format = app::DumpFormat::Custom;
    request.contents = app::DumpContents::SchemaOnly;
    request.cleanFirst = true;

    const QStringList arguments = app::DumpRunner::argumentsFor(request);
    QVERIFY(arguments.contains(QStringLiteral("--format=custom")));
    QVERIFY(arguments.contains(QStringLiteral("--schema-only")));
    QVERIFY(arguments.contains(QStringLiteral("--clean")));
    // Without --if-exists a clean restore fails on the first object that was
    // not there, which is most of them on a fresh database.
    QVERIFY2(arguments.contains(QStringLiteral("--if-exists")),
             "--clean without --if-exists fails on every absent object");
}

void TestDumpRunner::namedTablesBecomeTableFlags() {
    app::DumpRequest request = requestWith(QString());
    request.tables = {QStringLiteral("app.customer"), QStringLiteral("app.order")};

    const QStringList arguments = app::DumpRunner::argumentsFor(request);
    QVERIFY(arguments.contains(QStringLiteral("--table=app.customer")));
    QVERIFY(arguments.contains(QStringLiteral("--table=app.order")));
}

void TestDumpRunner::thePasswordFileIsReadableByItsOwnerOnly() {
    if (::geteuid() == 0) {
        QSKIP("running as root, where file permissions do not restrain anything");
    }

    QString error;
    const auto file =
        app::DumpRunner::createPasswordFile(requestWith(QStringLiteral("s3cret")), &error);
    QVERIFY2(file != nullptr, qPrintable(error));

    // The one file in this application whose mode matters most. The default
    // umask on most Linux systems would have made it world-readable, and it
    // holds a live database password in plain text.
    const QFileDevice::Permissions permissions = QFile::permissions(file->fileName());
    QVERIFY2(!permissions.testFlag(QFileDevice::ReadGroup) &&
                 !permissions.testFlag(QFileDevice::ReadOther),
             qPrintable(QStringLiteral("permissions were %1")
                            .arg(static_cast<int>(permissions.toInt()), 4, 16, QLatin1Char('0'))));

    QFile readback(file->fileName());
    QVERIFY(readback.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(readback.readAll()),
             QStringLiteral("db.internal:5433:orders:reader:s3cret\n"));
}

void TestDumpRunner::thePasswordFileEscapesTheCharactersThatDelimitIt() {
    // A colon in a password would otherwise end the field, and libpq would
    // read a different password than the user set -- silently, as an
    // authentication failure nobody can explain.
    app::DumpRequest request = requestWith(QStringLiteral("a:b\\c"));
    QCOMPARE(app::DumpRunner::pgpassLine(request),
             QStringLiteral("db.internal:5433:orders:reader:a\\:b\\\\c\n"));

    request.connection.database = QStringLiteral("odd:name");
    QVERIFY(app::DumpRunner::pgpassLine(request).contains(QStringLiteral("odd\\:name")));
}

void TestDumpRunner::noPasswordMeansNoPasswordFile() {
    // Peer authentication, trust, or a .pgpass the user already keeps. Writing
    // an empty one would override theirs and break a working setup.
    app::DumpRequest request = requestWith(QString());
    QVERIFY(request.password.isEmpty());
    QCOMPARE(app::DumpRunner::pgpassLine(request),
             QStringLiteral("db.internal:5433:orders:reader:\n"));
}

QTEST_GUILESS_MAIN(TestDumpRunner)
#include "tst_dumprunner.moc"
