// SPDX-License-Identifier: GPL-3.0-or-later
//
// The check pass over the 50 MB, 200,000-statement fixture, with and without
// the statement-kind summary. No database: this is the part of Run SQL file a
// user waits for before anything is sent.

#include <QBuffer>
#include <QElapsedTimer>
#include <QTest>

#include "core/sql/ScriptCheck.h"

using namespace bazashi::core::sql;

class TestScriptCheckSpeed : public QObject {
    Q_OBJECT

private slots:
    void fiftyMegabytes();
};

void TestScriptCheckSpeed::fiftyMegabytes() {
    QByteArray sql;
    sql.reserve(qsizetype{200000} * 260);
    const QByteArray pad(200, 'x');
    for (int i = 1; i <= 200000; ++i) {
        sql +=
            "INSERT INTO app.script_perf VALUES (" + QByteArray::number(i) + ", '" + pad + "');\n";
    }

    for (const bool countKinds : {false, true}) {
        QBuffer buffer(&sql);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        QElapsedTimer clock;
        clock.start();
        const ScriptCheck check = checkScript(
            buffer, {.countKinds = countKinds, .chunkBytes = qsizetype{1} << 20, .limits = {}});
        const qint64 ms = clock.elapsed();
        QVERIFY(check.ok());
        QCOMPARE(check.statements, 200000);
        qInfo("check pass, %lld MB%s: %lld ms",
              static_cast<long long>(sql.size() >> 20),
              countKinds ? ", counting kinds" : "",
              static_cast<long long>(ms));
        // Egregious only: a Debug build on a loaded runner is far slower than
        // the recorded Release number.
        QVERIFY2(ms < 60000, qPrintable(QStringLiteral("%1 ms").arg(ms)));
    }
}

QTEST_GUILESS_MAIN(TestScriptCheckSpeed)
#include "tst_scriptcheckspeed.moc"
