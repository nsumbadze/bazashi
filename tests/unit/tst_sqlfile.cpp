// SPDX-License-Identifier: GPL-3.0-or-later

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include "app/SqlFile.h"

#include <sys/stat.h>
#include <unistd.h>

using bazashi::app::SqlFile;
using bazashi::app::SqlFileFormat;

namespace {

void writeBytes(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(bytes), bytes.size());
}

QByteArray readBytes(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class TestSqlFile : public QObject {
    Q_OBJECT

private slots:
    void init();

    void utf8TextRoundTripsByteForByte();
    void crlfAndTheByteOrderMarkSurviveASave();
    void textThatIsNotUtf8IsRefusedNotMangled();
    void aFileTooLargeForTheEditorIsRefusedBeforeItIsRead();
    void largeIsAboveTheThreshold();
    void aNewFileIsOwnerOnlyAndAnExistingOneKeepsItsMode();
    void aFailedSaveLeavesThePreviousFileIntact();
    void aMissingFileIsNamed();
    void onlyARegularFileIsOpened();

private:
    std::unique_ptr<QTemporaryDir> m_directory;
    QString path(const QString& name) const { return m_directory->filePath(name); }
};

void TestSqlFile::init() {
    m_directory = std::make_unique<QTemporaryDir>();
    QVERIFY(m_directory->isValid());
}

void TestSqlFile::utf8TextRoundTripsByteForByte() {
    const QByteArray original = "SELECT 'Привет 🐘';\nSELECT 2;\n";
    const QString file = path(QStringLiteral("a.sql"));
    writeBytes(file, original);

    const auto read = SqlFile::read(file);
    QVERIFY2(read.ok(), qPrintable(read.error));
    QCOMPARE(read.text, QString::fromUtf8(original));
    QCOMPARE(read.bytes, original.size());
    QVERIFY(!read.format.crlf);
    QVERIFY(!read.format.byteOrderMark);

    QVERIFY(SqlFile::write(file, read.text, read.format).isEmpty());
    QCOMPARE(readBytes(file), original);
}

void TestSqlFile::crlfAndTheByteOrderMarkSurviveASave() {
    // The editor speaks "\n" and no BOM. Saving that over a Windows file
    // would make every line of it a change.
    const QByteArray original = "\xEF\xBB\xBFSELECT 1;\r\nSELECT 2;\r\n";
    const QString file = path(QStringLiteral("windows.sql"));
    writeBytes(file, original);

    const auto read = SqlFile::read(file);
    QVERIFY2(read.ok(), qPrintable(read.error));
    QVERIFY(read.format.crlf);
    QVERIFY(read.format.byteOrderMark);
    QCOMPARE(read.text, QStringLiteral("SELECT 1;\nSELECT 2;\n"));

    QVERIFY(SqlFile::write(file, read.text + QStringLiteral("SELECT 3;\n"), read.format).isEmpty());
    QCOMPARE(readBytes(file), original + "SELECT 3;\r\n");
}

void TestSqlFile::textThatIsNotUtf8IsRefusedNotMangled() {
    // Latin-1 "café": decoded as UTF-8 it becomes a replacement character,
    // and a save would write that back over the real byte.
    const QString file = path(QStringLiteral("latin1.sql"));
    writeBytes(file, QByteArray("SELECT 'caf\xE9';\n"));
    const auto read = SqlFile::read(file);
    QVERIFY(!read.ok());
    QVERIFY2(read.error.contains(QStringLiteral("UTF-8")), qPrintable(read.error));
    QVERIFY(read.text.isEmpty());
}

void TestSqlFile::aFileTooLargeForTheEditorIsRefusedBeforeItIsRead() {
    const QString file = path(QStringLiteral("huge.sql"));
    {
        QFile sparse(file);
        QVERIFY(sparse.open(QIODevice::WriteOnly));
        // Sparse: the size is what is checked, so nothing needs writing.
        QVERIFY(sparse.resize(SqlFile::kMaxEditorBytes + 1));
    }
    const auto read = SqlFile::read(file);
    QVERIFY(!read.ok());
    QVERIFY2(read.error.contains(QStringLiteral("Run SQL file")), qPrintable(read.error));
    QCOMPARE(read.bytes, SqlFile::kMaxEditorBytes + 1);
}

void TestSqlFile::largeIsAboveTheThreshold() {
    QVERIFY(!SqlFile::isLarge(SqlFile::kLargeBytes));
    QVERIFY(SqlFile::isLarge(SqlFile::kLargeBytes + 1));
    QVERIFY(SqlFile::kLargeBytes < SqlFile::kMaxEditorBytes);
}

void TestSqlFile::aNewFileIsOwnerOnlyAndAnExistingOneKeepsItsMode() {
    if (::geteuid() == 0) {
        QSKIP("running as root, which can change the permissions of any file");
    }
    constexpr QFileDevice::Permissions kOthers = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                                 QFileDevice::ReadOther | QFileDevice::WriteOther;

    const QString fresh = path(QStringLiteral("new.sql"));
    QVERIFY(SqlFile::write(fresh, QStringLiteral("SELECT 1;\n"), {}).isEmpty());
    QCOMPARE(QFile::permissions(fresh) & kOthers, QFileDevice::Permissions{});

    // Someone else's checked-out script: saving it is not a reason to change
    // who can read it.
    const QString shared = path(QStringLiteral("shared.sql"));
    writeBytes(shared, "SELECT 0;\n");
    QVERIFY(QFile::setPermissions(shared,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ReadGroup | QFileDevice::ReadOther));
    QVERIFY(SqlFile::write(shared, QStringLiteral("SELECT 1;\n"), {}).isEmpty());
    QVERIFY(QFile::permissions(shared).testFlag(QFileDevice::ReadOther));
    QVERIFY(QFile::permissions(shared).testFlag(QFileDevice::ReadGroup));
}

void TestSqlFile::aFailedSaveLeavesThePreviousFileIntact() {
    if (::geteuid() == 0) {
        QSKIP("running as root, which can write into a read-only directory");
    }
    const QString file = path(QStringLiteral("keep.sql"));
    writeBytes(file, "SELECT 'previous';\n");
    // QSaveFile writes beside the target; a directory it cannot write to
    // makes the save fail before the old file is touched.
    QVERIFY(
        QFile::setPermissions(m_directory->path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const QString error = SqlFile::write(file, QStringLiteral("SELECT 'next';\n"), {});
    QVERIFY(QFile::setPermissions(m_directory->path(),
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));
    QVERIFY(!error.isEmpty());
    QCOMPARE(readBytes(file), QByteArray("SELECT 'previous';\n"));
}

void TestSqlFile::aMissingFileIsNamed() {
    const QString file = path(QStringLiteral("absent.sql"));
    const auto read = SqlFile::read(file);
    QVERIFY(!read.ok());
    QVERIFY(read.error.contains(file));
}

void TestSqlFile::onlyARegularFileIsOpened() {
    // Opening a pipe with no writer never returns, so without the check this
    // hangs rather than fails.
    const QString pipe = path(QStringLiteral("pipe.sql"));
    QCOMPARE(::mkfifo(QFile::encodeName(pipe).constData(), 0600), 0);
    for (const QString& file : {pipe, m_directory->path(), QStringLiteral("/dev/zero")}) {
        const auto read = SqlFile::read(file);
        QVERIFY2(read.error.contains(QStringLiteral("not a regular file")), qPrintable(read.error));
        QVERIFY(read.text.isEmpty());
    }
}

QTEST_GUILESS_MAIN(TestSqlFile)
#include "tst_sqlfile.moc"
