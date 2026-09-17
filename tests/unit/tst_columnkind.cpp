// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a column holds, from the type OID that came off the wire with it.
//
// The classification decides the words a menu uses for the two sort
// directions, so the test that matters is not "every OID is mapped" -- it is
// that the kinds do not blur into each other. A column of amounts described as
// "A → Z" is a menu telling the user something that is not true about the
// click they are about to make.

#include <QTest>

#include "db/api/ColumnKind.h"
#include "support/TestSupport.h"

using bazashi::db::ColumnKind;
using bazashi::db::columnKind;

class TestColumnKind : public QObject {
    Q_OBJECT

private slots:
    void init();

    void numbersAreNumbers();
    void textIsText();
    void datesAndTimesAreTemporal();
    void booleanIsItsOwnKind();
    void anUnknownTypeIsNeitherGuessedNorRefused();
};

void TestColumnKind::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestColumnKind::numbersAreNumbers() {
    for (const unsigned int oid : {21U, 23U, 20U, 26U, 700U, 701U, 790U, 1700U}) {
        QVERIFY2(columnKind(oid) == ColumnKind::Number, qPrintable(QString::number(oid)));
    }
}

void TestColumnKind::textIsText() {
    for (const unsigned int oid : {18U, 19U, 25U, 1042U, 1043U, 2950U}) {
        QVERIFY2(columnKind(oid) == ColumnKind::Text, qPrintable(QString::number(oid)));
    }
}

void TestColumnKind::datesAndTimesAreTemporal() {
    for (const unsigned int oid : {1082U, 1083U, 1114U, 1184U, 1186U, 1266U}) {
        QVERIFY2(columnKind(oid) == ColumnKind::Temporal, qPrintable(QString::number(oid)));
    }
}

void TestColumnKind::booleanIsItsOwnKind() {
    // Not a number, although PostgreSQL will happily order it like one:
    // "lowest first" over true and false is a sentence nobody reads twice.
    QVERIFY(columnKind(16U) == ColumnKind::Boolean);
}

void TestColumnKind::anUnknownTypeIsNeitherGuessedNorRefused() {
    // An enum, a domain, a PostGIS geometry: the OID is assigned per database
    // and cannot be listed here. Other is the answer, and the menu describes
    // it in words that are true of any type -- ascending and descending.
    QVERIFY(columnKind(0U) == ColumnKind::Other);
    QVERIFY(columnKind(16385U) == ColumnKind::Other);
    QVERIFY(columnKind(114U) == ColumnKind::Other); // json, which has no order
}

QTEST_GUILESS_MAIN(TestColumnKind)
#include "tst_columnkind.moc"
