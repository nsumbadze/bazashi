// SPDX-License-Identifier: GPL-3.0-or-later
//
// Keeping credentials out of the history.
//
// The point of these tests is as much what redaction does *not* promise as
// what it does. No redactor can find every way a secret reaches a statement,
// so the guarantee is "these forms are removed", not "this line is now safe to
// publish" — and the last test here pins a case it deliberately misses, so
// nobody reads the others as a completeness claim.

#include <QTest>

#include "core/sql/Redact.h"
#include "support/TestSupport.h"

using namespace bazashi::core::sql;

class TestRedact : public QObject {
    Q_OBJECT

private slots:
    void aRolePasswordIsRemoved();
    void anEncryptedPasswordIsRemoved();
    void aConnectionUrlKeepsItsUserAndLosesItsPassword();
    void anOptionListPasswordIsRemoved();
    void anOrdinaryStatementIsUntouched();
    void aValueThatMerelyMentionsPasswordIsNotMangled();
    void theSecretIsRemovedHoweverItIsQuoted_data();
    void theSecretIsRemovedHoweverItIsQuoted();
    void everythingElseIsKeptExactly_data();
    void everythingElseIsKeptExactly();
    void whatCannotBeReadIsNotRecorded();
    void whatThisDoesNotCatch();
};

void TestRedact::aRolePasswordIsRemoved() {
    const QString out = redactSecrets(QStringLiteral("CREATE ROLE app LOGIN PASSWORD 'hunter2'"));
    QVERIFY2(!out.contains(QStringLiteral("hunter2")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("CREATE ROLE app LOGIN PASSWORD")), qPrintable(out));
}

void TestRedact::anEncryptedPasswordIsRemoved() {
    const QString out =
        redactSecrets(QStringLiteral("ALTER ROLE app ENCRYPTED PASSWORD 'it''s secret'"));
    QVERIFY2(!out.contains(QStringLiteral("secret")), qPrintable(out));
}

void TestRedact::aConnectionUrlKeepsItsUserAndLosesItsPassword() {
    const QString out = redactSecrets(
        QStringLiteral("SELECT dblink_connect('postgresql://reader:s3cret@db.internal/orders')"));
    QVERIFY2(!out.contains(QStringLiteral("s3cret")), qPrintable(out));
    // The user and host are what make the line worth keeping at all.
    QVERIFY2(out.contains(QStringLiteral("reader")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("db.internal")), qPrintable(out));
}

void TestRedact::anOptionListPasswordIsRemoved() {
    const QString out = redactSecrets(QStringLiteral(
        "CREATE USER MAPPING FOR app SERVER remote OPTIONS (user 'app', password 'letmein')"));
    QVERIFY2(!out.contains(QStringLiteral("letmein")), qPrintable(out));

    const QString equals = redactSecrets(
        QStringLiteral("SELECT dblink('host=db password=letmein dbname=x', 'select 1')"));
    QVERIFY2(!equals.contains(QStringLiteral("letmein")), qPrintable(equals));
}

void TestRedact::anOrdinaryStatementIsUntouched() {
    // The common case by far. A redactor that rewrites ordinary SQL makes the
    // history useless, which is worse than the risk it was guarding against.
    const QString sql = QStringLiteral("SELECT id, email FROM app.customer WHERE id = 42");
    QCOMPARE(redactSecrets(sql), sql);
}

void TestRedact::aValueThatMerelyMentionsPasswordIsNotMangled() {
    // A column called password_hash is not a password, and neither is a
    // comparison against one.
    const QString sql = QStringLiteral("SELECT password_hash FROM users WHERE id = 1");
    QCOMPARE(redactSecrets(sql), sql);
}

void TestRedact::theSecretIsRemovedHoweverItIsQuoted_data() {
    // Every row holds the word SECRET, and nothing of it may be left. Where it
    // has several parts, each part says so.
    QTest::addColumn<QString>("sql");
    const auto row = [](const char* sql) { QTest::newRow(sql) << QString::fromUtf8(sql); };

    row("ALTER ROLE a PASSWORD E'it\\'s SECRET'");
    row("ALTER ROLE a PASSWORD U&'\\0053SECRET'");
    row("ALTER ROLE a PASSWORD U&'!0053SECRET' UESCAPE '!'");
    row("ALTER ROLE a PASSWORD $$SECRET$$");
    row("ALTER ROLE a PASSWORD $tag$SECRET $$ SECRET$tag$");
    row("ALTER ROLE a PASSWORD'SECRET'");
    row("ALTER ROLE a PASSWORD$$SECRET$$");
    row("ALTER ROLE a PASSWORD /* new */ -- one\n 'SECRET'");
    row("ALTER ROLE a PASSWORD 'SECRET'\n  'SECRET'");
    row("ALTER ROLE a password 'a\\'SECRET' VALID UNTIL 'x'");
    row("ALTER ROLE a PASSWORD 'SECRET");
    row("ALTER ROLE a PASSWORD E'SECRET\\'");

    row("CREATE USER MAPPING FOR a SERVER s OPTIONS (user 'a', \"password\" 'SECRET')");
    row("CREATE USER MAPPING FOR a SERVER s OPTIONS (\"password\"$$SECRET$$, sslpassword "
        "'SECRET')");
    row("SELECT dblink_connect('host=h password=''SEC SECRET'' user=u')");
    row("SELECT dblink_connect('host=h password = ''a\\''SECRET'' user=u')");
    row("SELECT dblink_connect($$host=h password=SECRET,SECRET$$)");
    row("SELECT dblink_connect('host=h password=SECRET')");
    row("SELECT dblink_connect(E'host=h password=\\'SEC SECRET\\'')");
    row("CREATE SUBSCRIPTION s CONNECTION 'password=!SECRET' PUBLICATION p");
    row("host=h password=SECRET user=u");

    row("SELECT dblink_connect('mysql://u:SECRET@h/db')");
    row("SELECT 'https://u:SEC/SECRET@SECRET@h/db'");
    row("SELECT $$redis://:SECRET@h$$");
    row("SELECT 'postgres://u:it''sSECRET@h/db'");
    row("psql postgres://u:SECRET@h/db");
    row("-- postgres://u:SECRET@h/db\nSELECT 1");

    row("DO $$ BEGIN ALTER ROLE a PASSWORD 'SECRET'; END $$");
    row("DO $$ BEGIN EXECUTE 'ALTER ROLE a PASSWORD ''SECRET'''; END $$");
    row("DO $a$ BEGIN EXECUTE $b$ALTER ROLE a PASSWORD $c$SECRET$c$ $b$; END $a$");
    row("/* ALTER ROLE a PASSWORD 'SECRET' */ SELECT 1");
    row("UPDATE u SET password = 'SECRET' WHERE id = 1");
    row("UPDATE u SET password = crypt('SEC SECRET', gen_salt('bf')) WHERE id = 1");
    row("UPDATE u SET password = 'SECRET' || 'SECRET' WHERE id = 1");
    row("UPDATE u SET password = old || 'SECRET' WHERE id = 1");
    row("SELECT dblink_connect('host=h password=(SECRET user=u')");
    row("SELECT dblink_connect('host=h password=?SECRET user=u')");
    row("SELECT dblink_connect('host=h password=$1SECRET user=u')");
    row("SELECT '{\"password\": \"SEC SECRET\"}'::json");
}

void TestRedact::theSecretIsRemovedHoweverItIsQuoted() {
    QFETCH(const QString, sql);
    const QString out = redactSecrets(sql);
    QVERIFY2(!out.contains(QStringLiteral("SECRET")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("<redacted>")), qPrintable(out));
    // Written once and read many times: a second pass has nothing left to do.
    QVERIFY2(!redactSecrets(out).contains(QStringLiteral("SECRET")), qPrintable(out));
}

void TestRedact::everythingElseIsKeptExactly_data() {
    QTest::addColumn<QString>("sql");
    const auto row = [](const char* sql) { QTest::newRow(sql) << QString::fromUtf8(sql); };
    row("SELECT E'a\\'b\\\\', 'it''s', $q$ '' $q$, U&'d\\0061t', B'01', \"a\"\"b\" -- it's\n");
    row("SELECT 'unterminated ''");
    row("SELECT E'unterminated \\'");
    row("SELECT $tag$ unterminated");
    row("SELECT /* unterminated");
    row("COMMENT ON COLUMN u.password IS 'the hash'");
    row("CREATE TABLE u (password text NOT NULL DEFAULT 'x', note text)");
    row("SELECT password, 'x' FROM u WHERE password IS NOT NULL AND note = 'y'");
    row("ALTER ROLE a PASSWORD NULL VALID UNTIL 'infinity'");
    row("UPDATE u SET password = $1, note = 'y' WHERE id = $2");
    row("SELECT 'https://host:8080/path?q=a:b', 'mail a:b@c'");
    row("SELECT a$$b FROM t");
    row("");
}

void TestRedact::everythingElseIsKeptExactly() {
    QFETCH(const QString, sql);
    QCOMPARE(redactSecrets(sql), sql);
}

void TestRedact::whatCannotBeReadIsNotRecorded() {
    // Failing closed: when this gives up, the statement goes with it.
    QString sql = QStringLiteral("ALTER ROLE a PASSWORD 'hunter2'");
    for (int level = 0; level < 20; ++level) {
        sql = QStringLiteral("DO $t%1$ %2 $t%1$").arg(level).arg(sql);
    }
    const QString out = redactSecrets(sql);
    QVERIFY(!out.contains(QStringLiteral("hunter2")));
    QVERIFY2(out.contains(QStringLiteral("not recorded")), qPrintable(out));
}

void TestRedact::whatThisDoesNotCatch() {
    // Deliberately pinned. A secret assembled at run time, or one typed into a
    // column that happens to hold credentials, goes through untouched -- and
    // the product says so rather than implying the list above is exhaustive.
    // See docs/03-architecture.md: history can be disabled and cleared, which
    // is the real answer.
    const QString assembled = QStringLiteral("SELECT set_config('x', 'hunter2' || '!', false)");
    QVERIFY2(redactSecrets(assembled).contains(QStringLiteral("hunter2")),
             "if this ever starts passing, the claim in the docs needs widening too");
}

QTEST_GUILESS_MAIN(TestRedact)
#include "tst_redact.moc"
