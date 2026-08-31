// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which statements are worth interrupting someone for.
//
// The failure mode a policy like this has is not being too lax -- it is being
// too noisy. A prompt that fires on every write in development teaches people
// to dismiss it unread, and then the one that mattered goes the same way. So
// the tests that matter most here are the ones asserting silence.

#include <QTest>

#include "app/SafetyPolicy.h"
#include "support/TestSupport.h"

using namespace bazashi;
using bazashi::app::SafetyPolicy;

namespace {

db::ConnectionConfig connectionIn(db::Environment environment, bool readOnly = false) {
    db::ConnectionConfig config;
    config.id = QStringLiteral("id");
    config.name = QStringLiteral("orders");
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("app");
    config.environment = environment;
    config.readOnly = readOnly;
    return config;
}

bool asks(db::Environment environment, const QString& sql, bool readOnly = false) {
    return SafetyPolicy::evaluate(connectionIn(environment, readOnly), sql).requiresConfirmation;
}

} // namespace

class TestSafetyPolicy : public QObject {
    Q_OBJECT

private slots:
    void init();

    void readsNeverPrompt();
    void developmentStaysQuietForOrdinaryWrites();
    void theTwoAccidentsPromptEverywhere();
    void productionPromptsForAnythingThatIsNotARead();
    void stagingSitsBetweenTheTwo();
    void aReadOnlyConnectionDoesNotPromptBecauseTheServerRefuses();
    void unrecognisedStatementsPrompt();
    void explainAnalyzeOfADeletePrompts();
    void theMessageSaysWhichConnectionAndWhy();
    void theConfirmButtonSaysWhatItWillDo();
    void theConfirmEveryWritePreferenceWidensTheNetButNotOntoReads();
};

void TestSafetyPolicy::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestSafetyPolicy::readsNeverPrompt() {
    for (const db::Environment environment :
         {db::Environment::Development, db::Environment::Staging, db::Environment::Production}) {
        QVERIFY(!asks(environment, QStringLiteral("SELECT * FROM app.customer")));
        QVERIFY(!asks(environment, QStringLiteral("EXPLAIN DELETE FROM t")));
        QVERIFY(!asks(environment, QStringLiteral("BEGIN")));
        QVERIFY(!asks(environment, QStringLiteral("COMMIT")));
        QVERIFY(!asks(environment, QStringLiteral("SET search_path = app")));
    }
}

void TestSafetyPolicy::developmentStaysQuietForOrdinaryWrites() {
    // The whole value of the prompt is that it is rare.
    QVERIFY(!asks(db::Environment::Development, QStringLiteral("INSERT INTO t VALUES (1)")));
    QVERIFY(!asks(db::Environment::Development, QStringLiteral("UPDATE t SET n = 1 WHERE id = 1")));
    QVERIFY(!asks(db::Environment::Development, QStringLiteral("DELETE FROM t WHERE id = 1")));
    QVERIFY(!asks(db::Environment::Development, QStringLiteral("CREATE TABLE t (n int)")));
    QVERIFY(!asks(db::Environment::Development, QStringLiteral("ALTER TABLE t ADD COLUMN m int")));
}

void TestSafetyPolicy::theTwoAccidentsPromptEverywhere() {
    // An unqualified write and a DROP are what people type by accident, and
    // neither is undoable outside a transaction -- including in development.
    QVERIFY(asks(db::Environment::Development, QStringLiteral("DELETE FROM t")));
    QVERIFY(asks(db::Environment::Development, QStringLiteral("UPDATE t SET n = 1")));
    QVERIFY(asks(db::Environment::Development, QStringLiteral("DROP TABLE t")));
    QVERIFY(asks(db::Environment::Development, QStringLiteral("TRUNCATE t")));
}

void TestSafetyPolicy::productionPromptsForAnythingThatIsNotARead() {
    // This is exactly what the connection dialog promises a production
    // connection does, which is why the promise needed keeping.
    for (const QString& sql : {QStringLiteral("INSERT INTO t VALUES (1)"),
                               QStringLiteral("UPDATE t SET n = 1 WHERE id = 1"),
                               QStringLiteral("DELETE FROM t WHERE id = 1"),
                               QStringLiteral("CREATE TABLE t (n int)"),
                               QStringLiteral("ALTER TABLE t ADD COLUMN m int"),
                               QStringLiteral("GRANT SELECT ON t TO bob"),
                               QStringLiteral("VACUUM"),
                               QStringLiteral("DO $$ BEGIN END $$")}) {
        QVERIFY2(asks(db::Environment::Production, sql), qPrintable(sql));
    }
}

void TestSafetyPolicy::stagingSitsBetweenTheTwo() {
    // Louder than development, quieter than production.
    QVERIFY(!asks(db::Environment::Staging, QStringLiteral("INSERT INTO t VALUES (1)")));
    QVERIFY(!asks(db::Environment::Staging, QStringLiteral("UPDATE t SET n = 1 WHERE id = 1")));
    QVERIFY(asks(db::Environment::Staging, QStringLiteral("DROP TABLE t")));
    QVERIFY(asks(db::Environment::Staging, QStringLiteral("DELETE FROM t")));
}

void TestSafetyPolicy::aReadOnlyConnectionDoesNotPromptBecauseTheServerRefuses() {
    // The session is read-only at the server, so the write fails whether or
    // not the user confirms. A prompt with one possible outcome is noise.
    QVERIFY(!asks(db::Environment::Production, QStringLiteral("DROP TABLE t"), true));
    QVERIFY(!asks(db::Environment::Production, QStringLiteral("DELETE FROM t"), true));
}

void TestSafetyPolicy::unrecognisedStatementsPrompt() {
    // Failing closed is the point: what we could not read, we do not wave
    // through.
    QVERIFY(asks(db::Environment::Development, QStringLiteral("FROBNICATE THE WIDGETS")));
    QVERIFY(asks(db::Environment::Production, QStringLiteral("FROBNICATE THE WIDGETS")));

    const auto decision = SafetyPolicy::evaluate(connectionIn(db::Environment::Development),
                                                 QStringLiteral("FROBNICATE THE WIDGETS"));
    QVERIFY(decision.message.contains(QStringLiteral("could not tell")));
}

void TestSafetyPolicy::explainAnalyzeOfADeletePrompts() {
    // Plain EXPLAIN is silent; EXPLAIN ANALYZE runs the delete, so it is not.
    QVERIFY(!asks(db::Environment::Development, QStringLiteral("EXPLAIN DELETE FROM t")));
    QVERIFY(asks(db::Environment::Development, QStringLiteral("EXPLAIN ANALYZE DELETE FROM t")));

    const auto decision = SafetyPolicy::evaluate(connectionIn(db::Environment::Development),
                                                 QStringLiteral("EXPLAIN ANALYZE DELETE FROM t"));
    QVERIFY2(decision.message.contains(QStringLiteral("EXPLAIN ANALYZE runs")),
             qPrintable(decision.message));
}

void TestSafetyPolicy::theMessageSaysWhichConnectionAndWhy() {
    // "Are you sure?" is not a warning. The connection's own name is what
    // tells the user which database they are about to change.
    const auto decision = SafetyPolicy::evaluate(connectionIn(db::Environment::Production),
                                                 QStringLiteral("DELETE FROM t WHERE id = 1"));
    QVERIFY(decision.requiresConfirmation);
    QVERIFY2(decision.message.contains(QStringLiteral("orders")), qPrintable(decision.message));
    QVERIFY2(decision.message.contains(QStringLiteral("production")), qPrintable(decision.message));
    QVERIFY(decision.title.contains(QStringLiteral("production")));
}

void TestSafetyPolicy::theConfirmButtonSaysWhatItWillDo() {
    // Buttons labelled OK and Cancel are buttons people press without reading.
    const auto everyRow = SafetyPolicy::evaluate(connectionIn(db::Environment::Development),
                                                 QStringLiteral("DELETE FROM t"));
    QCOMPARE(everyRow.confirmLabel, QStringLiteral("Run on every row"));
    QVERIFY(everyRow.message.contains(QStringLiteral("no WHERE clause")));

    const auto dropped = SafetyPolicy::evaluate(connectionIn(db::Environment::Development),
                                                QStringLiteral("DROP TABLE t"));
    QCOMPARE(dropped.confirmLabel, QStringLiteral("Run DROP"));
}

void TestSafetyPolicy::theConfirmEveryWritePreferenceWidensTheNetButNotOntoReads() {
    // For people who keep production open beside development. It must not
    // start prompting for reads: a prompt on SELECT would fire constantly and
    // train the user to dismiss every prompt, including the ones that matter.
    const auto asksWith = [](const QString& sql) {
        return SafetyPolicy::evaluate(connectionIn(db::Environment::Development), sql, true)
            .requiresConfirmation;
    };

    QVERIFY(asksWith(QStringLiteral("INSERT INTO t VALUES (1)")));
    QVERIFY(asksWith(QStringLiteral("UPDATE t SET n = 1 WHERE id = 1")));
    QVERIFY(asksWith(QStringLiteral("CREATE TABLE t (n int)")));

    QVERIFY(!asksWith(QStringLiteral("SELECT * FROM t")));
    QVERIFY(!asksWith(QStringLiteral("BEGIN")));
    QVERIFY(!asksWith(QStringLiteral("EXPLAIN DELETE FROM t")));

    // And a read-only connection still asks nothing, because the server
    // refuses the write either way.
    QVERIFY(!SafetyPolicy::evaluate(connectionIn(db::Environment::Development, true),
                                    QStringLiteral("INSERT INTO t VALUES (1)"),
                                    true)
                 .requiresConfirmation);
}

QTEST_GUILESS_MAIN(TestSafetyPolicy)
#include "tst_safetypolicy.moc"
