// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exporting a result from the interface.
//
// The exporter itself is covered by tst_resultexport; what is checked here is
// everything between the grid and the file: that the rows written are the rows
// on show, that a failure does not replace a good file with a broken one, that
// the file is not left readable by the rest of the machine, and that the two
// things a user cannot see -- a result that stopped early, and edits that are
// not in the database yet -- are said out loud before a file name is chosen.

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

#include "app/Connection.h"
#include "support/TestSupport.h"
#include "ui/DataActions.h"
#include "ui/DumpDialog.h"
#include "ui/ExportDialog.h"
#include "ui/ExportRunner.h"
#include "ui/ResultTableModel.h"

#include <sys/stat.h>
#include <unistd.h>

using namespace bazashi;

namespace {

db::ResultChunkPtr chunkOf(const QList<QPair<QString, QString>>& rows) {
    auto chunk = std::make_shared<db::ResultChunk>(2);
    for (const auto& row : rows) {
        const QByteArray id = row.first.toUtf8();
        chunk->appendValue(id.constData(), static_cast<int>(id.size()), false);
        if (row.second.isNull()) {
            chunk->appendNull();
        } else {
            const QByteArray name = row.second.toUtf8();
            chunk->appendValue(name.constData(), static_cast<int>(name.size()), false);
        }
    }
    return chunk;
}

QList<db::ColumnMeta> columns() {
    return {db::ColumnMeta{.name = QStringLiteral("id")},
            db::ColumnMeta{.name = QStringLiteral("name")}};
}

QString contentsOf(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QStringLiteral("<<unreadable: %1>>").arg(file.errorString());
    }
    return QString::fromUtf8(file.readAll());
}

struct FileObservation {
    int writeCalls = 0;
    qint64 bytesWritten = 0;
    bool everyWriteWasPrivate = true;
    bool refusePermissions = false;
    bool failAfterHeader = false;
};

/// A real QSaveFile: observe the kernel descriptor at every write, and inject
/// failures at the same virtual boundary a filesystem error would reach.
class ObservedSaveFile : public QSaveFile {
public:
    ObservedSaveFile(const QString& path, FileObservation& observation)
        : QSaveFile(path),
          m_observation(observation) {}

    bool setPermissions(Permissions permissions) override {
        if (m_observation.refusePermissions) {
            setErrorString(QStringLiteral("test filesystem refused chmod"));
            return false;
        }
        return QSaveFile::setPermissions(permissions);
    }

protected:
    qint64 writeData(const char* data, qint64 length) override {
        struct stat status = {};
        m_observation.everyWriteWasPrivate &=
            ::fstat(handle(), &status) == 0 && (status.st_mode & 0777) == 0600;
        ++m_observation.writeCalls;
        if (m_observation.failAfterHeader && m_observation.writeCalls > 1) {
            setErrorString(QStringLiteral("test filesystem is full"));
            return -1;
        }
        const qint64 written = QSaveFile::writeData(data, length);
        if (written > 0) {
            m_observation.bytesWritten += written;
        }
        return written;
    }

private:
    FileObservation& m_observation;
};

/// Records every window shown, application-wide, while it is installed: a
/// widget that becomes a window of its own is mapped by the window manager,
/// which is something the user sees even when it is gone a moment later.
class WindowShowRecorder : public QObject {
public:
    WindowShowRecorder() { qApp->installEventFilter(this); }
    ~WindowShowRecorder() override { qApp->removeEventFilter(this); }
    WindowShowRecorder(const WindowShowRecorder&) = delete;
    WindowShowRecorder& operator=(const WindowShowRecorder&) = delete;
    WindowShowRecorder(WindowShowRecorder&&) = delete;
    WindowShowRecorder& operator=(WindowShowRecorder&&) = delete;

    [[nodiscard]] const QStringList& shown() const { return m_shown; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            if (const auto* widget = qobject_cast<QWidget*>(watched);
                widget != nullptr && widget->isWindow()) {
                const auto* label = qobject_cast<const QLabel*>(widget);
                m_shown.append(QStringLiteral("%1 \"%2\"")
                                   .arg(QString::fromLatin1(widget->metaObject()->className()),
                                        label != nullptr ? label->text() : widget->windowTitle()));
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QStringList m_shown;
};

QPushButton* copyButton(const ui::ExportDialog& dialog) {
    for (auto* button : dialog.findChildren<QPushButton*>()) {
        if (button->text() == QStringLiteral("Copy")) {
            return button;
        }
    }
    return nullptr;
}

ui::ExportSubject subjectOf(int rowsLoaded, long long totalRows) {
    return ui::ExportSubject{.rowsLoaded = rowsLoaded,
                             .complete = true,
                             .pendingEdits = 0,
                             .qualifiedTable = QStringLiteral("\"public\".\"t\""),
                             .baseName = QStringLiteral("t"),
                             .columnNames = {QStringLiteral("id"), QStringLiteral("name")},
                             .totalRows = totalRows};
}

void addExportPaths() {
    QTest::addColumn<bool>("streaming");
    QTest::newRow("loaded rows") << false;
    QTest::newRow("streamed rows") << true;
}

} // namespace

class TestExportUi : public QObject {
    Q_OBJECT

private slots:
    void aDumpGoesWhereTheSessionsGo();
    void theDumpPreviewCanBePasted();
    void init();

    void quoteTableIdentifierHandlesWhatBreaksSql();
    void quoteTableIdentifierHandlesWhatBreaksSql_data();

    void everyLoadedChunkReachesTheFile();
    void theFileIsReadableByItsOwnerOnly();
    void anOverwriteIsPrivateBeforeTheFirstByte_data();
    void anOverwriteIsPrivateBeforeTheFirstByte();
    void permissionFailurePreservesTheGoodFile_data();
    void permissionFailurePreservesTheGoodFile();
    void aFailedWritePreservesTheGoodFile_data();
    void aFailedWritePreservesTheGoodFile();
    void anIncompleteStreamPreservesTheGoodFile_data();
    void anIncompleteStreamPreservesTheGoodFile();
    void aFailedExportLeavesTheGoodFileAlone();
    void aFailureIsReportedRatherThanReturningSuccess();

    void switchingFormatChangesOnlyTheExtension();
    void sqlInsertCannotBeStartedWithoutATable();
    void aPartialResultIsSaidBeforeAFileIsChosen();
    void unsavedEditsAreLeftOutAndSaidSo();
    void copyingASelectionKeepsRowsAndNulls();
    void copyingAsInsertQuotesValuesAndNames();
    void sparseSelectionsKeepColumnAlignment();
    void aCopiedValueStaysInItsCell();
    void theDialogGuardsFormulasUnlessToldNotTo();

    void aPrettyExportThroughTheDialogIsAPrivateTextTable_data();
    void aPrettyExportThroughTheDialogIsAPrivateTextTable();
    void prettyHidesWhatItIgnoresAndSaysItIsForReading();
    void prettyOverTheRowCapIsRefusedBeforeAFileIsChosen();
    void aStreamedPrettyOverTheMemoryLimitSaysUseCsv();
    void onlyAPrettyWholeTableReadIsLimited();

    void copyNeedsNoPathAndIsNotTheDefault();
    void copyIsRefusedForTheWholeTableAndSaysWhy();
    void eachButtonSaysWhichClosedTheDialog();
    void copiedTextIsTheExportedFile_data();
    void copiedTextIsTheExportedFile();

    void theDialogIsTheOnlyWindowItOpens_data();
    void theDialogIsTheOnlyWindowItOpens();

private:
    static void createPublicFile(const QString& path);
    static void runObservedExport(bool streaming,
                                  const QString& path,
                                  FileObservation& observation,
                                  bool expectSuccess);
    /// A three-row, two-chunk result. Chunks are separate on purpose: the
    /// export walks a list of them, and a writer that only handled the first
    /// would pass every single-chunk test.
    static void fill(ui::ResultTableModel& model, bool finished = true);
};

void TestExportUi::aDumpGoesWhereTheSessionsGo() {
    db::ConnectionConfig config;
    config.host = QStringLiteral("db.internal");
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    const app::Connection direct(config);
    const std::optional<db::ConnectionConfig> target = ui::DataActions::toolTarget(direct);
    QVERIFY(target.has_value());
    QCOMPARE(target->host, config.host);

    // Closed, a tunnelled connection has nowhere to dump from. Its saved
    // address means something only on the far side of the jump host, and here
    // it could name a different server altogether.
    config.sshEnabled = true;
    config.sshHost = QStringLiteral("jump.example");
    const app::Connection tunnelled(config);
    QVERIFY(!ui::DataActions::toolTarget(tunnelled).has_value());
}

void TestExportUi::theDumpPreviewCanBePasted() {
    db::ConnectionConfig config;
    config.host = QStringLiteral("db.internal");
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    config.sslMode = db::SslMode::VerifyFull;
    const ui::DumpDialog dialog(config, QString(), ui::DumpDialog::Mode::Dump);

    // The conninfo is one argument holding spaces and quotes.
    const QString preview = dialog.commandPreview();
    QVERIFY2(preview.contains(QStringLiteral("'--dbname=host='\\''db.internal'\\''")),
             qPrintable(preview));
    QVERIFY2(preview.contains(QStringLiteral("verify-full")), qPrintable(preview));
}

void TestExportUi::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestExportUi::fill(ui::ResultTableModel& model, bool finished) {
    model.beginResult(columns());
    model.appendChunk(chunkOf({{QStringLiteral("1"), QStringLiteral("one")}}));
    model.appendChunk(
        chunkOf({{QStringLiteral("2"), QStringLiteral("two")}, {QStringLiteral("3"), QString()}}));
    if (finished) {
        model.endResult(db::CommandSummary{});
    }
}

void TestExportUi::quoteTableIdentifierHandlesWhatBreaksSql_data() {
    QTest::addColumn<QString>("typed");
    QTest::addColumn<QString>("expected");

    QTest::newRow("bare") << QStringLiteral("customer") << QStringLiteral("\"customer\"");
    QTest::newRow("qualified") << QStringLiteral("public.customer")
                               << QStringLiteral("\"public\".\"customer\"");
    QTest::newRow("spaces around")
        << QStringLiteral("  public.customer  ") << QStringLiteral("\"public\".\"customer\"");
    QTest::newRow("mixed case keeps its case")
        << QStringLiteral("Public.Customer") << QStringLiteral("\"Public\".\"Customer\"");
    // Somebody who typed a quote is spelling the identifier out; "my.table" is
    // one name with a dot in it, and splitting it would name a table that does
    // not exist.
    QTest::newRow("already quoted is left alone")
        << QStringLiteral("\"my.table\"") << QStringLiteral("\"my.table\"");
    QTest::newRow("empty") << QString() << QString();
}

void TestExportUi::quoteTableIdentifierHandlesWhatBreaksSql() {
    QFETCH(QString, typed);
    QFETCH(QString, expected);
    QCOMPARE(ui::quoteTableIdentifier(typed), expected);
}

void TestExportUi::everyLoadedChunkReachesTheFile() {
    ui::ResultTableModel model;
    fill(model);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("out.csv"));

    const ui::ExportOutcome outcome = ui::exportResult(model, path, db::ExportOptions{});
    QVERIFY2(outcome.ok, qPrintable(outcome.error));
    QCOMPARE(outcome.rows, quint64{3});

    // Row 3's name is NULL, and comes out as an empty unquoted field -- the
    // one thing that distinguishes it from the empty string on the way back.
    QCOMPARE(contentsOf(path), QStringLiteral("id,name\n1,one\n2,two\n3,\n"));
}

void TestExportUi::theFileIsReadableByItsOwnerOnly() {
    if (::geteuid() == 0) {
        QSKIP("running as root, where file permissions do not restrain anything");
    }

    ui::ResultTableModel model;
    fill(model);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("secret.csv"));
    QVERIFY(ui::exportResult(model, path, db::ExportOptions{}).ok);

    // A result set is usually the most confidential thing on the machine, and
    // the default umask on most Linux systems would have made this file
    // readable by every account on it.
    const QFileDevice::Permissions permissions = QFile::permissions(path);
    QVERIFY2(!permissions.testFlag(QFileDevice::ReadGroup) &&
                 !permissions.testFlag(QFileDevice::ReadOther),
             qPrintable(QStringLiteral("permissions were %1")
                            .arg(static_cast<int>(permissions.toInt()), 4, 16, QLatin1Char('0'))));
    QVERIFY(permissions.testFlag(QFileDevice::ReadOwner));
}

void TestExportUi::createPublicFile(const QString& path) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("previous export\n") > 0);
    file.close();
    QVERIFY(QFile::setPermissions(path,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ReadGroup | QFileDevice::ReadOther));
}

void TestExportUi::runObservedExport(bool streaming,
                                     const QString& path,
                                     FileObservation& observation,
                                     bool expectSuccess) {
    auto file = std::make_unique<ObservedSaveFile>(path, observation);
    // Even a caller-supplied QSaveFile must not permit direct writes.
    file->setDirectWriteFallback(true);
    if (!streaming) {
        ui::ResultTableModel model;
        fill(model);
        const auto result = ui::exportResult(model, *file, db::ExportOptions{});
        QCOMPARE(result.ok, expectSuccess);
        QCOMPARE(result.error.isEmpty(), expectSuccess);
        QVERIFY(!file->directWriteFallback());
        return;
    }

    app::Connection connection(db::ConnectionConfig{});
    auto* writer = new ui::StreamingExport(connection, 17, std::move(file), db::ExportOptions{});
    QSignalSpy finished(writer, &ui::StreamingExport::finished);
    QSignalSpy failed(writer, &ui::StreamingExport::failed);
    emit connection.resultStarted(18, columns());
    QCOMPARE(observation.writeCalls, 0);
    emit connection.resultStarted(17, columns());
    emit connection.rowsChunk(17, chunkOf({{QStringLiteral("1"), QStringLiteral("one")}}));
    // The old, intentionally public file still contains only the old data
    // until a complete export replaces it atomically.
    QCOMPARE(contentsOf(path), QStringLiteral("previous export\n"));
    emit connection.resultFinished(18, db::CommandSummary{});
    QCOMPARE(finished.count(), 0);
    emit connection.resultFinished(17, db::CommandSummary{});
    QCOMPARE(finished.count(), expectSuccess ? 1 : 0);
    QCOMPARE(failed.count(), expectSuccess ? 0 : 1);
    if (!expectSuccess) {
        QVERIFY(!failed.at(0).at(0).toString().isEmpty());
    }

    // Deferred deletion leaves a short window for queued/duplicate results.
    // A completed writer must never report a second terminal outcome.
    emit connection.resultStarted(17, columns());
    emit connection.rowsChunk(17, chunkOf({{QStringLiteral("2"), QStringLiteral("two")}}));
    emit connection.resultFinished(17, db::CommandSummary{});
    QCOMPARE(finished.count(), expectSuccess ? 1 : 0);
    QCOMPARE(failed.count(), expectSuccess ? 0 : 1);
    QCoreApplication::sendPostedEvents(writer, QEvent::DeferredDelete);
}

void TestExportUi::anOverwriteIsPrivateBeforeTheFirstByte_data() {
    addExportPaths();
}

void TestExportUi::anOverwriteIsPrivateBeforeTheFirstByte() {
    QFETCH(bool, streaming);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("existing.csv"));
    createPublicFile(path);

    FileObservation observation;
    runObservedExport(streaming, path, observation, true);
    QVERIFY(observation.bytesWritten > 0);
    QVERIFY2(observation.everyWriteWasPrivate,
             "the temporary file must already be 0600 before the first export byte");
    QCOMPARE(contentsOf(path),
             streaming ? QStringLiteral("id,name\n1,one\n")
                       : QStringLiteral("id,name\n1,one\n2,two\n3,\n"));
    struct stat status = {};
    QCOMPARE(::stat(QFile::encodeName(path).constData(), &status), 0);
    QCOMPARE(status.st_mode & 0777, mode_t{0600});
}

void TestExportUi::permissionFailurePreservesTheGoodFile_data() {
    addExportPaths();
}

void TestExportUi::permissionFailurePreservesTheGoodFile() {
    QFETCH(bool, streaming);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("existing.csv"));
    createPublicFile(path);

    FileObservation observation;
    observation.refusePermissions = true;
    runObservedExport(streaming, path, observation, false);
    QCOMPARE(observation.writeCalls, 0);
    QCOMPARE(contentsOf(path), QStringLiteral("previous export\n"));
    struct stat status = {};
    QCOMPARE(::stat(QFile::encodeName(path).constData(), &status), 0);
    QCOMPARE(status.st_mode & 0777, mode_t{0644});
}

void TestExportUi::aFailedWritePreservesTheGoodFile_data() {
    addExportPaths();
}

void TestExportUi::aFailedWritePreservesTheGoodFile() {
    QFETCH(bool, streaming);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("existing.csv"));
    createPublicFile(path);

    FileObservation observation;
    observation.failAfterHeader = true;
    runObservedExport(streaming, path, observation, false);
    QVERIFY(observation.bytesWritten > 0);
    QVERIFY(observation.writeCalls > 1);
    QCOMPARE(contentsOf(path), QStringLiteral("previous export\n"));
}

void TestExportUi::anIncompleteStreamPreservesTheGoodFile_data() {
    QTest::addColumn<db::ResultState>("state");
    QTest::newRow("partial") << db::ResultState::Partial;
    QTest::newRow("cancelled") << db::ResultState::Cancelled;
    QTest::newRow("failed") << db::ResultState::Failed;
}

void TestExportUi::anIncompleteStreamPreservesTheGoodFile() {
    QFETCH(db::ResultState, state);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("existing.csv"));
    createPublicFile(path);

    app::Connection connection(db::ConnectionConfig{});
    auto* writer = new ui::StreamingExport(connection, 17, path, db::ExportOptions{});
    QSignalSpy finished(writer, &ui::StreamingExport::finished);
    QSignalSpy failed(writer, &ui::StreamingExport::failed);
    emit connection.resultStarted(17, columns());
    emit connection.rowsChunk(17, chunkOf({{QStringLiteral("1"), QStringLiteral("one")}}));
    db::CommandSummary summary;
    summary.state = state;
    // A non-complete state is sufficient: a missing error message must never
    // make a partial table look like a successfully completed export.
    QVERIFY(!summary.error.isError());
    emit connection.resultFinished(17, summary);
    QCOMPARE(finished.count(), 0);
    QCOMPARE(failed.count(), 1);
    QVERIFY(!failed.at(0).at(0).toString().isEmpty());
    QCOMPARE(contentsOf(path), QStringLiteral("previous export\n"));
    QCoreApplication::sendPostedEvents(writer, QEvent::DeferredDelete);
}

void TestExportUi::aFailedExportLeavesTheGoodFileAlone() {
    if (::geteuid() == 0) {
        QSKIP("running as root, where a read-only directory is still writable");
    }

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("previous.csv"));

    QFile existing(path);
    QVERIFY(existing.open(QIODevice::WriteOnly));
    QCOMPARE(existing.write("the export before this one\n"), qint64{27});
    existing.close();

    // Nothing can be created in the directory, so the export cannot get as far
    // as replacing what is there.
    QVERIFY(
        QFile::setPermissions(directory.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));

    ui::ResultTableModel model;
    fill(model);
    const ui::ExportOutcome outcome = ui::exportResult(model, path, db::ExportOptions{});

    QVERIFY(QFile::setPermissions(directory.path(),
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));

    QVERIFY2(!outcome.ok, "writing into a directory with no write permission should have failed");
    // The point of the whole QSaveFile arrangement: a failed export must not
    // leave a truncated file that reads like a complete one.
    QCOMPARE(contentsOf(path), QStringLiteral("the export before this one\n"));
}

void TestExportUi::aFailureIsReportedRatherThanReturningSuccess() {
    ui::ResultTableModel model;
    fill(model);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    // A directory is not a file that can be opened for writing.
    const ui::ExportOutcome outcome =
        ui::exportResult(model, directory.path(), db::ExportOptions{});

    QVERIFY(!outcome.ok);
    QVERIFY2(!outcome.error.isEmpty(), "a failed export must say why");
    QCOMPARE(outcome.rows, quint64{0});
}

void TestExportUi::switchingFormatChangesOnlyTheExtension() {
    ui::ExportDialog dialog(ui::ExportSubject{.rowsLoaded = 3,
                                              .complete = true,
                                              .pendingEdits = 0,
                                              .qualifiedTable = {},
                                              .baseName = QStringLiteral("customer"),
                                              .columnNames = {},
                                              .totalRows = -1});
    dialog.setFilePath(QStringLiteral("/home/somebody/exports/my report.csv"));

    dialog.setFormat(db::ExportFormat::Json);
    QCOMPARE(dialog.filePath(), QStringLiteral("/home/somebody/exports/my report.json"));

    // Directory and chosen name survive; only the suffix moves.
    dialog.setFormat(db::ExportFormat::SqlInsert);
    QCOMPARE(dialog.filePath(), QStringLiteral("/home/somebody/exports/my report.sql"));

    dialog.setFormat(db::ExportFormat::Pretty);
    QCOMPARE(dialog.filePath(), QStringLiteral("/home/somebody/exports/my report.txt"));
}

void TestExportUi::sqlInsertCannotBeStartedWithoutATable() {
    ui::ExportDialog dialog(ui::ExportSubject{.rowsLoaded = 3,
                                              .complete = true,
                                              .pendingEdits = 0,
                                              .qualifiedTable = {},
                                              .baseName = QStringLiteral("query-result"),
                                              .columnNames = {},
                                              .totalRows = -1});
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    QVERIFY(buttons != nullptr);
    QPushButton* save = buttons->button(QDialogButtonBox::Save);
    QVERIFY(save != nullptr);

    QVERIFY2(save->isEnabled(), "CSV needs no table name");

    // INSERT INTO <nothing> is not a statement. Refused here rather than
    // written into a file that fails when it is replayed.
    dialog.setFormat(db::ExportFormat::SqlInsert);
    QVERIFY(!save->isEnabled());

    dialog.setFormat(db::ExportFormat::Csv);
    QVERIFY(save->isEnabled());
}

void TestExportUi::aPartialResultIsSaidBeforeAFileIsChosen() {
    ui::ExportDialog complete(ui::ExportSubject{.rowsLoaded = 3,
                                                .complete = true,
                                                .pendingEdits = 0,
                                                .qualifiedTable = {},
                                                .baseName = QStringLiteral("t"),
                                                .columnNames = {},
                                                .totalRows = -1});
    QVERIFY2(!complete.summaryText().contains(QStringLiteral("did not finish")),
             qPrintable(complete.summaryText()));

    // Cancelled and failed results keep the rows that did arrive. Exporting
    // them is legitimate; believing the file is the whole table is not.
    ui::ExportDialog partial(ui::ExportSubject{.rowsLoaded = 3,
                                               .complete = false,
                                               .pendingEdits = 0,
                                               .qualifiedTable = {},
                                               .baseName = QStringLiteral("t"),
                                               .columnNames = {},
                                               .totalRows = -1});
    QVERIFY2(partial.summaryText().contains(QStringLiteral("did not finish")),
             qPrintable(partial.summaryText()));
}

void TestExportUi::unsavedEditsAreLeftOutAndSaidSo() {
    ui::ResultTableModel model;
    fill(model);
    model.setEditable(true, {QStringLiteral("id")});
    QVERIFY(model.setData(model.index(0, 1), QStringLiteral("EDITED"), Qt::EditRole));
    QCOMPARE(model.pendingCount(), 1);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("out.csv"));
    QVERIFY(ui::exportResult(model, path, db::ExportOptions{}).ok);

    // The export is of the database, and the edit is not in the database yet.
    // Writing it would produce a file that disagrees with the server.
    QCOMPARE(contentsOf(path), QStringLiteral("id,name\n1,one\n2,two\n3,\n"));

    // Which is defensible only because the user is told. Silently dropping the
    // value they just typed would not be.
    ui::ExportDialog dialog(ui::ExportSubject{.rowsLoaded = 3,
                                              .complete = true,
                                              .pendingEdits = model.pendingCount(),
                                              .qualifiedTable = {},
                                              .baseName = QStringLiteral("t"),
                                              .columnNames = {},
                                              .totalRows = -1});
    QVERIFY2(dialog.summaryText().contains(QStringLiteral("unsaved edit")),
             qPrintable(dialog.summaryText()));
}

void TestExportUi::copyingASelectionKeepsRowsAndNulls() {
    ui::ResultTableModel model;
    fill(model);

    // Built out of order on purpose: a selection arrives in the order the user
    // shift-clicked it, and pasting that unsorted gives rows in whatever
    // sequence they happened to build.
    const QModelIndexList selected = {
        model.index(2, 1), model.index(0, 0), model.index(2, 0), model.index(0, 1)};

    const QString copied = ui::copySelection(model, selected, {}, true);
    // Tabs, not commas: this is going into a spreadsheet or another grid, and
    // both split on tabs. Row 3's name is NULL and copies as nothing -- the
    // word would paste as four characters of text.
    QCOMPARE(copied, QStringLiteral("id\tname\n1\tone\n3\t"));

    QCOMPARE(ui::copySelection(model, selected, {}, false), QStringLiteral("1\tone\n3\t"));
    QVERIFY(ui::copySelection(model, {}, {}, true).isEmpty());
}

void TestExportUi::sparseSelectionsKeepColumnAlignment() {
    ui::ResultTableModel model;
    fill(model);
    QCOMPARE(ui::copySelection(model, {model.index(1, 1), model.index(0, 0)}, {}, true),
             QStringLiteral("id\tname\n1\t\n\ttwo"));
}

void TestExportUi::aCopiedValueStaysInItsCell() {
    ui::ResultTableModel model;
    model.beginResult(columns());
    const QString value = QStringLiteral("=1\tx\r\n=2");
    model.appendChunk(chunkOf({{QStringLiteral("-1"), value}}));
    model.endResult(db::CommandSummary{});

    QCOMPARE(ui::copySelection(model, {model.index(0, 0), model.index(0, 1)}, {}, false),
             QStringLiteral("-1\t'=1\\tx\\r\\n=2"));
    // Alone it is the value, exactly.
    QCOMPARE(ui::copySelection(model, {model.index(0, 1)}, {}, false), value);
}

void TestExportUi::theDialogGuardsFormulasUnlessToldNotTo() {
    ui::ExportDialog dialog(ui::ExportSubject{.rowsLoaded = 1,
                                              .complete = true,
                                              .pendingEdits = 0,
                                              .qualifiedTable = {},
                                              .baseName = QStringLiteral("t"),
                                              .columnNames = {},
                                              .totalRows = -1});
    auto* guard = dialog.findChild<QCheckBox*>(QStringLiteral("guardFormulas"));
    QVERIFY(guard != nullptr);
    QVERIFY(dialog.options().guardFormulas);
    guard->setChecked(false);
    QVERIFY(!dialog.options().guardFormulas);
}

void TestExportUi::copyingAsInsertQuotesValuesAndNames() {
    ui::ResultTableModel model;
    model.beginResult(columns());
    model.appendChunk(chunkOf({{QStringLiteral("1"), QStringLiteral("it's here")}}));
    model.endResult(db::CommandSummary{});

    const QString copied = ui::copySelection(model,
                                             {model.index(0, 0), model.index(0, 1)},
                                             QStringLiteral("\"app\".\"customer\""),
                                             false);

    QVERIFY2(copied.startsWith(QStringLiteral("SET standard_conforming_strings = on;\n")),
             qPrintable(copied));
    QVERIFY2(copied.contains(QStringLiteral("INSERT INTO \"app\".\"customer\" (\"id\", \"name\")")),
             qPrintable(copied));
    // Doubled, not backslash-escaped: with standard_conforming_strings on a
    // backslash is an ordinary character.
    QVERIFY2(copied.contains(QStringLiteral("'it''s here'")), qPrintable(copied));
    QVERIFY(copied.endsWith(QStringLiteral(");")));

    // And a NULL is the keyword, not a quoted empty string.
    ui::ResultTableModel withNull;
    fill(withNull);
    const QString nulled = ui::copySelection(
        withNull, {withNull.index(2, 0), withNull.index(2, 1)}, QStringLiteral("t"), false);
    QVERIFY2(nulled.contains(QStringLiteral("VALUES ('3', NULL)")), qPrintable(nulled));
}

void TestExportUi::aPrettyExportThroughTheDialogIsAPrivateTextTable_data() {
    addExportPaths();
}

void TestExportUi::aPrettyExportThroughTheDialogIsAPrivateTextTable() {
    // The route DataActions takes: the dialog decides format and path, the
    // runner writes. Pretty differs from the other formats in holding chunks
    // until the end, and that must not change where or how the file lands.
    QFETCH(bool, streaming);
    if (::geteuid() == 0) {
        QSKIP("running as root, where file permissions do not restrain anything");
    }

    ui::ResultTableModel model;
    fill(model);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ui::ExportDialog dialog(
        ui::ExportSubject{.rowsLoaded = model.rowCount(),
                          .complete = true,
                          .pendingEdits = 0,
                          .qualifiedTable = {},
                          .baseName = QStringLiteral("t"),
                          .columnNames = {QStringLiteral("id"), QStringLiteral("name")},
                          .totalRows = -1});
    dialog.setFilePath(directory.filePath(QStringLiteral("result.csv")));
    dialog.setFormat(db::ExportFormat::Pretty);
    const QString path = dialog.filePath();
    QCOMPARE(QFileInfo(path).fileName(), QStringLiteral("result.txt"));

    if (streaming) {
        app::Connection connection(db::ConnectionConfig{});
        auto* writer = new ui::StreamingExport(connection, 17, path, dialog.options());
        QSignalSpy finished(writer, &ui::StreamingExport::finished);
        emit connection.resultStarted(17, columns());
        emit connection.rowsChunk(17, chunkOf({{QStringLiteral("1"), QStringLiteral("one")}}));
        emit connection.rowsChunk(17,
                                  chunkOf({{QStringLiteral("2"), QStringLiteral("two")},
                                           {QStringLiteral("3"), QString()}}));
        emit connection.resultFinished(17, db::CommandSummary{});
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).value<quint64>(), quint64{3});
        QCoreApplication::sendPostedEvents(writer, QEvent::DeferredDelete);
    } else {
        const ui::ExportOutcome outcome = ui::exportResult(model, path, dialog.options());
        QVERIFY2(outcome.ok, qPrintable(outcome.error));
        QCOMPARE(outcome.rows, quint64{3});
    }

    QCOMPARE(contentsOf(path),
             QStringLiteral("+----+--------+\n"
                            "| id | name   |\n"
                            "+----+--------+\n"
                            "| 1  | one    |\n"
                            "| 2  | two    |\n"
                            "| 3  | <null> |\n"
                            "+----+--------+\n"));
    struct stat status = {};
    QCOMPARE(::stat(QFile::encodeName(path).constData(), &status), 0);
    QCOMPARE(status.st_mode & 0777, mode_t{0600});
}

void TestExportUi::prettyHidesWhatItIgnoresAndSaysItIsForReading() {
    ui::ExportDialog dialog(ui::ExportSubject{.rowsLoaded = 3,
                                              .complete = true,
                                              .pendingEdits = 0,
                                              .qualifiedTable = QStringLiteral("\"t\""),
                                              .baseName = QStringLiteral("t"),
                                              .columnNames = {},
                                              .totalRows = -1});
    QComboBox* separator = nullptr;
    for (auto* combo : dialog.findChildren<QComboBox*>()) {
        if (combo->itemText(0).startsWith(QStringLiteral("Comma"))) {
            separator = combo;
        }
    }
    auto* header = dialog.findChild<QCheckBox*>();
    QLineEdit* table = nullptr;
    for (auto* edit : dialog.findChildren<QLineEdit*>()) {
        if (edit->placeholderText() == QStringLiteral("schema.table")) {
            table = edit;
        }
    }
    QVERIFY(separator != nullptr && header != nullptr && table != nullptr);
    QVERIFY(separator->isVisibleTo(&dialog));
    QVERIFY(header->isVisibleTo(&dialog));

    // A separator and a header switch that did nothing would be controls
    // that lie, and Pretty has no table to name.
    dialog.setFormat(db::ExportFormat::Pretty);
    QVERIFY(!separator->isVisibleTo(&dialog));
    QVERIFY(!header->isVisibleTo(&dialog));
    QVERIFY(!table->isVisibleTo(&dialog));
    QVERIFY2(dialog.summaryText().contains(QStringLiteral("not meant to be imported back")),
             qPrintable(dialog.summaryText()));

    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    QVERIFY(buttons != nullptr);
    QVERIFY(buttons->button(QDialogButtonBox::Save)->isEnabled());
}

void TestExportUi::prettyOverTheRowCapIsRefusedBeforeAFileIsChosen() {
    const auto overTheCap = static_cast<int>(db::ResultExporter::kPrettyMaxRows) + 1;

    // Loaded rows: the count is exact, and the export would certainly fail.
    ui::ExportDialog loaded(ui::ExportSubject{.rowsLoaded = overTheCap,
                                              .complete = true,
                                              .pendingEdits = 0,
                                              .qualifiedTable = {},
                                              .baseName = QStringLiteral("t"),
                                              .columnNames = {},
                                              .totalRows = -1});
    QPushButton* save = loaded.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save);
    loaded.setFormat(db::ExportFormat::Pretty);
    QVERIFY2(loaded.summaryText().contains(QStringLiteral("too many rows for Pretty")),
             qPrintable(loaded.summaryText()));
    QVERIFY2(loaded.summaryText().contains(QStringLiteral("CSV")),
             qPrintable(loaded.summaryText()));
    QVERIFY(!save->isEnabled());
    loaded.setFormat(db::ExportFormat::Csv);
    QVERIFY(save->isEnabled());

    // The whole table: a page fits, the table does not. Only the choice that
    // would read the table again is refused.
    ui::ExportDialog whole(ui::ExportSubject{.rowsLoaded = 500,
                                             .complete = true,
                                             .pendingEdits = 0,
                                             .qualifiedTable = QStringLiteral("\"t\""),
                                             .baseName = QStringLiteral("t"),
                                             .columnNames = {},
                                             .totalRows = overTheCap});
    save = whole.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save);
    QComboBox* rows = nullptr;
    for (auto* combo : whole.findChildren<QComboBox*>()) {
        if (combo->count() == 2 && combo->itemData(1).toBool()) {
            rows = combo;
        }
    }
    QVERIFY(rows != nullptr);
    whole.setFormat(db::ExportFormat::Pretty);
    QVERIFY(save->isEnabled());
    rows->setCurrentIndex(1);
    QVERIFY(whole.exportsWholeTable());
    QVERIFY2(whole.summaryText().contains(QStringLiteral("too many rows for Pretty")),
             qPrintable(whole.summaryText()));
    QVERIFY(!save->isEnabled());

    // The clipboard gets the same cap: Copy is what Export would write.
    loaded.setFormat(db::ExportFormat::Pretty);
    QVERIFY(!copyButton(loaded)->isEnabled());
    loaded.setFormat(db::ExportFormat::Csv);
    QVERIFY(copyButton(loaded)->isEnabled());
}

void TestExportUi::aStreamedPrettyOverTheMemoryLimitSaysUseCsv() {
    // A whole-table Pretty read runs under the per-result memory limit. The
    // session's message for reaching it recommends a whole-table export,
    // which is advice to do what just failed; Pretty says to use CSV instead.
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    for (const db::ExportFormat format : {db::ExportFormat::Pretty, db::ExportFormat::Csv}) {
        app::Connection connection(db::ConnectionConfig{});
        db::ExportOptions options;
        options.format = format;
        const QString path = directory.filePath(
            QStringLiteral("big.%1").arg(QString::fromLatin1(db::fileExtension(format))));
        auto* writer = new ui::StreamingExport(connection, 17, path, options);
        QSignalSpy failed(writer, &ui::StreamingExport::failed);
        emit connection.resultStarted(17, columns());
        emit connection.rowsChunk(17, chunkOf({{QStringLiteral("1"), QStringLiteral("one")}}));
        db::CommandSummary summary;
        summary.state = db::ResultState::Partial;
        summary.error = core::Error(core::ErrorKind::ResourceLimit,
                                    QStringLiteral("Result memory limit reached."));
        emit connection.resultFinished(17, summary);

        QCOMPARE(failed.count(), 1);
        const QString message = failed.at(0).at(0).toString();
        if (format == db::ExportFormat::Pretty) {
            QCOMPARE(message, db::ResultExporter::prettyTooLargeError());
        } else {
            QVERIFY2(message.contains(QStringLiteral("Result memory limit reached")),
                     qPrintable(message));
        }
        QVERIFY(!QFile::exists(path));
        QCoreApplication::sendPostedEvents(writer, QEvent::DeferredDelete);
    }
}

void TestExportUi::onlyAPrettyWholeTableReadIsLimited() {
    // The streaming formats release each chunk as they write it, so their
    // read must not stop at a query's limits: that is the point of a
    // whole-table export.
    for (const db::ExportFormat format :
         {db::ExportFormat::Csv, db::ExportFormat::Json, db::ExportFormat::SqlInsert}) {
        db::ExportOptions options;
        options.format = format;
        const db::ResultLimits limits = ui::wholeTableLimits(options);
        QCOMPARE(limits.maxRows, std::size_t{0});
        QCOMPARE(limits.maxBytes, std::size_t{0});
    }

    // Pretty holds every chunk. One row past its cap is enough for the
    // exporter to refuse, and the byte limit stands in case the rows are wide.
    db::ExportOptions options;
    options.format = db::ExportFormat::Pretty;
    const db::ResultLimits limits = ui::wholeTableLimits(options);
    QCOMPARE(limits.maxRows, std::size_t{db::ResultExporter::kPrettyMaxRows + 1});
    QCOMPARE(limits.maxBytes, db::ResultLimits{}.maxBytes);
    QVERIFY(limits.maxBytes > 0);
}

void TestExportUi::copyNeedsNoPathAndIsNotTheDefault() {
    ui::ExportDialog dialog(subjectOf(3, -1));
    QPushButton* copy = copyButton(dialog);
    QPushButton* save = dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save);
    QVERIFY(copy != nullptr && save != nullptr);

    // Export is the action the dialog exists for; Copy is not, and must not
    // take Enter or the accent outline when it has focus.
    QVERIFY(save->property("primary").toBool());
    QVERIFY(!copy->property("primary").toBool());
    QVERIFY(!copy->autoDefault());
    QVERIFY(!copy->isDefault());

    // The clipboard needs no file name.
    dialog.setFilePath(QString());
    QVERIFY(!save->isEnabled());
    QVERIFY(copy->isEnabled());

    // Choices Export would refuse, Copy refuses too.
    auto* columns = dialog.findChild<QListWidget*>();
    QVERIFY(columns != nullptr);
    columns->item(0)->setCheckState(Qt::Unchecked);
    columns->item(1)->setCheckState(Qt::Unchecked);
    QVERIFY(!copy->isEnabled());
    columns->item(1)->setCheckState(Qt::Checked);
    QVERIFY(copy->isEnabled());
    dialog.setFormat(db::ExportFormat::SqlInsert);
    QLineEdit* table = nullptr;
    for (auto* edit : dialog.findChildren<QLineEdit*>()) {
        if (edit->placeholderText() == QStringLiteral("schema.table")) {
            table = edit;
        }
    }
    QVERIFY(table != nullptr);
    table->clear();
    QVERIFY(!copy->isEnabled());
}

void TestExportUi::copyIsRefusedForTheWholeTableAndSaysWhy() {
    ui::ExportDialog dialog(subjectOf(500, 20000));
    QPushButton* copy = copyButton(dialog);
    QPushButton* save = dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save);
    QComboBox* rows = nullptr;
    for (auto* combo : dialog.findChildren<QComboBox*>()) {
        if (combo->count() == 2 && combo->itemData(1).toBool()) {
            rows = combo;
        }
    }
    QVERIFY(copy != nullptr && rows != nullptr);
    QVERIFY(copy->isEnabled());
    QVERIFY(!dialog.summaryText().contains(QStringLiteral("Copy takes")));

    rows->setCurrentIndex(1);
    QVERIFY(dialog.exportsWholeTable());
    QVERIFY(!copy->isEnabled());
    QVERIFY(save->isEnabled());
    QVERIFY2(dialog.summaryText().contains(
                 QStringLiteral("Copy takes the loaded rows; export the whole table to a file")),
             qPrintable(dialog.summaryText()));

    rows->setCurrentIndex(0);
    QVERIFY(copy->isEnabled());
}

void TestExportUi::eachButtonSaysWhichClosedTheDialog() {
    ui::ExportDialog copied(subjectOf(3, -1));
    QCOMPARE(copied.action(), ui::ExportDialog::Action::Export);
    copyButton(copied)->click();
    QCOMPARE(copied.result(), int{QDialog::Accepted});
    QCOMPARE(copied.action(), ui::ExportDialog::Action::Copy);

    ui::ExportDialog exported(subjectOf(3, -1));
    exported.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
    QCOMPARE(exported.result(), int{QDialog::Accepted});
    QCOMPARE(exported.action(), ui::ExportDialog::Action::Export);
}

void TestExportUi::copiedTextIsTheExportedFile_data() {
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("delimiter");
    QTest::addColumn<bool>("header");
    QTest::addColumn<bool>("onlyName");

    const auto csv = static_cast<int>(db::ExportFormat::Csv);
    QTest::newRow("csv") << csv << QStringLiteral(",") << true << false;
    QTest::newRow("csv, semicolon, no header") << csv << QStringLiteral(";") << false << false;
    QTest::newRow("csv, one column") << csv << QStringLiteral("\t") << true << true;
    QTest::newRow("json") << static_cast<int>(db::ExportFormat::Json) << QString() << true << false;
    QTest::newRow("sql") << static_cast<int>(db::ExportFormat::SqlInsert) << QString() << true
                         << false;
    QTest::newRow("pretty") << static_cast<int>(db::ExportFormat::Pretty) << QString() << true
                            << false;
    QTest::newRow("pretty, one column")
        << static_cast<int>(db::ExportFormat::Pretty) << QString() << true << true;
}

void TestExportUi::copiedTextIsTheExportedFile() {
    // The same dialog choices through both routes: a file, and the text that
    // goes on the clipboard. A second formatter would drift from the first;
    // this is what catches it.
    QFETCH(int, format);
    QFETCH(QString, delimiter);
    QFETCH(bool, header);
    QFETCH(bool, onlyName);

    ui::ResultTableModel model;
    fill(model);
    ui::ExportDialog dialog(subjectOf(model.rowCount(), -1));
    dialog.setFormat(static_cast<db::ExportFormat>(format));
    for (auto* combo : dialog.findChildren<QComboBox*>()) {
        if (!delimiter.isEmpty() && combo->itemText(0).startsWith(QStringLiteral("Comma"))) {
            combo->setCurrentIndex(combo->findData(delimiter));
        }
    }
    dialog.findChild<QCheckBox*>()->setChecked(header);
    if (onlyName) {
        dialog.findChild<QListWidget*>()->item(0)->setCheckState(Qt::Unchecked);
    }

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("out"));
    const ui::ExportOutcome written = ui::exportResult(model, path, dialog.options());
    QVERIFY2(written.ok, qPrintable(written.error));

    const ui::TextExport copied = ui::exportResultToText(model, dialog.options());
    QVERIFY2(copied.ok, qPrintable(copied.error));
    QCOMPARE(copied.rows, written.rows);
    QVERIFY(!copied.text.isEmpty());
    QCOMPARE(copied.text, contentsOf(path));
}

QTEST_MAIN(TestExportUi)
void TestExportUi::theDialogIsTheOnlyWindowItOpens_data() {
    QTest::addColumn<bool>("batch");
    QTest::newRow("one result") << false;
    QTest::newRow("every result") << true;
}

void TestExportUi::theDialogIsTheOnlyWindowItOpens() {
    // A row label made visible before the form belongs to the dialog has no
    // parent, so showing it maps a window of its own -- briefly, until the
    // layout adopts it, which on a tiling window manager re-tiles the screen
    // and reads as the whole screen blinking before the dialog opens.
    QFETCH(bool, batch);
    ui::ExportSubject subject = subjectOf(3, 10);
    if (batch) {
        subject.batch = ui::ExportBatch{.results = 2, .cut = 0, .notKept = 0};
    }

    const WindowShowRecorder recorder;
    ui::ExportDialog dialog(subject);
    QVERIFY2(recorder.shown().isEmpty(), qPrintable(recorder.shown().join(QStringLiteral(", "))));

    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCOMPARE(recorder.shown(),
             QStringList{QStringLiteral("bazashi::ui::ExportDialog \"%1\"")
                             .arg(batch ? QStringLiteral("Export all results")
                                        : QStringLiteral("Export result"))});
    // Built whole before it was shown: nothing moves once it is on screen.
    const QSize size = dialog.size();
    QTest::qWait(50);
    QCOMPARE(dialog.size(), size);
}

#include "tst_exportui.moc"
