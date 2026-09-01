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
