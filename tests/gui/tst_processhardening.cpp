// SPDX-License-Identifier: GPL-3.0-or-later
//
// Asked of the built application rather than of the function: a function
// nobody calls would pass every test of its own.

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "app/DumpRunner.h"
#include "app/ProcessHardening.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

QString procFile(qint64 pid, const char* name) {
    QFile file(QStringLiteral("/proc/%1/%2").arg(pid).arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

} // namespace

class TestProcessHardening : public QObject {
    Q_OBJECT

private slots:
    void theRunningApplicationIsHardened();
    void whatPgDumpWritesIsPrivate();
};

void TestProcessHardening::theRunningApplicationIsHardened() {
    QProcess application;
    application.start(QStringLiteral(BAZASHI_BINARY), {});
    QVERIFY2(application.waitForStarted(), qPrintable(application.errorString()));
    const qint64 pid = application.processId();

    const QRegularExpression umask(QStringLiteral("Umask:\\s*0077"));
    QTRY_VERIFY(procFile(pid, "status").contains(umask));
    const QRegularExpression noCore(QStringLiteral("Max core file size\\s+0\\s+0\\s"));
    QTRY_VERIFY(procFile(pid, "limits").contains(noCore));
    // The kernel hands a process that may not be dumped to root, which is also
    // what stops this user's other processes reading its memory.
    QTRY_COMPARE(QFileInfo(QStringLiteral("/proc/%1/mem").arg(pid)).ownerId(), 0U);

    application.kill();
    application.waitForFinished();
}

void TestProcessHardening::whatPgDumpWritesIsPrivate() {
    // pg_dump creates its own output, so nothing here can set the mode. This
    // stand-in creates a file the way pg_dump does: with the umask it was given.
    const QTemporaryDir dir;
    QFile tool(dir.filePath(QStringLiteral("pg_dump")));
    QVERIFY(tool.open(QIODevice::WriteOnly));
    tool.write("#!/bin/sh\n"
               "for a in \"$@\"; do case \"$a\" in --file=*) echo rows > \"${a#--file=}\";; esac; "
               "done\n");
    tool.close();
    QVERIFY(tool.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    qputenv("PATH", dir.path().toUtf8() + ':' + qgetenv("PATH"));

    app::hardenProcess();

    app::DumpRequest request;
    request.connection.host = QStringLiteral("127.0.0.1");
    request.connection.database = QStringLiteral("shop");
    request.connection.user = QStringLiteral("someone");
    request.outputPath = dir.filePath(QStringLiteral("shop.sql"));
    app::DumpRunner runner;
    QSignalSpy finished(&runner, &app::DumpRunner::finished);
    QVERIFY(runner.dump(request));
    QVERIFY(test::waitForCount(finished, 1));

    const QFileDevice::Permissions others = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                            QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                            QFileDevice::WriteOther | QFileDevice::ExeOther;
    QVERIFY(QFileInfo::exists(request.outputPath));
    QVERIFY((QFile::permissions(request.outputPath) & others) == QFileDevice::Permissions());
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QCoreApplication app(argc, argv);
    TestProcessHardening testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_processhardening.moc"
