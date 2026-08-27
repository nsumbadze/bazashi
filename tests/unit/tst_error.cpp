// SPDX-License-Identifier: GPL-3.0-or-later
#include <QTest>

#include "core/Error.h"
#include "support/TestSupport.h"

using namespace bazashi::core;

class TestError : public QObject {
    Q_OBJECT

private slots:
    void defaultConstructedIsNotAnError();
    void displayStringOmitsAbsentSqlState();
    void displayStringIncludesSqlStateWhenPresent();
    void builderCarriesEveryField();
    void kindNamesAreStable();
};

void TestError::defaultConstructedIsNotAnError() {
    const Error error;
    QVERIFY(!error.isError());
    QCOMPARE(error.kind(), ErrorKind::None);
    QVERIFY(error.toDisplayString().isEmpty());
}

void TestError::displayStringOmitsAbsentSqlState() {
    // Connection failures frequently have no SQLSTATE at all, so the display
    // string must not render an empty pair of brackets in front of the message.
    const Error error(ErrorKind::Connection, QStringLiteral("Connection refused."));
    QCOMPARE(error.toDisplayString(), QStringLiteral("Connection refused."));
}

void TestError::displayStringIncludesSqlStateWhenPresent() {
    const Error error =
        Error(ErrorKind::Server, QStringLiteral("syntax error at or near \"slect\""))
            .withSqlState(QStringLiteral("42601"));
    QCOMPARE(error.toDisplayString(), QStringLiteral("[42601] syntax error at or near \"slect\""));
}

void TestError::builderCarriesEveryField() {
    const Error error = Error(ErrorKind::Server, QStringLiteral("permission denied"))
                            .withSqlState(QStringLiteral("42501"))
                            .withDetail(QStringLiteral("relation app.customer"))
                            .withHint(QStringLiteral("Grant SELECT to this role."))
                            .withNextAction(QStringLiteral("Connect as a role with SELECT."))
                            .withLocation(SourceLocation{
                                .offsetUtf16 = 14, .lineOneBased = 2, .columnOneBased = 5});

    QVERIFY(error.isError());
    QCOMPARE(error.sqlState(), QStringLiteral("42501"));
    QCOMPARE(error.detail(), QStringLiteral("relation app.customer"));
    QCOMPARE(error.hint(), QStringLiteral("Grant SELECT to this role."));
    QCOMPARE(error.nextAction(), QStringLiteral("Connect as a role with SELECT."));
    QVERIFY(error.location().has_value());
    QCOMPARE(error.location()->offsetUtf16, 14);
    QCOMPARE(error.location()->lineOneBased, 2);
    QCOMPARE(error.location()->columnOneBased, 5);
}

void TestError::kindNamesAreStable() {
    // These names reach logs and telemetry-free diagnostics; renaming one is a
    // decision, not a refactor.
    QCOMPARE(QString::fromUtf8(toString(ErrorKind::Cancelled)), QStringLiteral("cancelled"));
    QCOMPARE(QString::fromUtf8(toString(ErrorKind::Connection)), QStringLiteral("connection"));
    QCOMPARE(QString::fromUtf8(toString(ErrorKind::LocalState)), QStringLiteral("local-state"));
}

QTEST_GUILESS_MAIN(TestError)
#include "tst_error.moc"
