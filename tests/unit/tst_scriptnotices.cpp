// SPDX-License-Identifier: GPL-3.0-or-later

#include <QTest>

#include "core/ScriptNotices.h"

using bazashi::core::ScriptNotice;
using bazashi::core::ScriptNotices;

class TestScriptNotices : public QObject {
    Q_OBJECT

private slots:
    void aRepeatedMessageIsOneEntryAcrossTheRun();
    void severityAndMessageTogetherMakeAnEntry();
    void aNoticeWithoutALineDoesNotNarrowTheRange();
    void warningsAreCounted();
    void mergingDeltasEqualsAppendingDirectly();
    void takeHandsOverAndEmpties();
    void distinctMessagesAreBoundedAndEveryNoticeStillCounts();
    void boundedOnTheReceivingSideToo();
    void newEntriesInPredictsWhatMergeAdds();
    void messagesAreOneLineAndCut();
    void describe_data();
    void describe();
};

void TestScriptNotices::aRepeatedMessageIsOneEntryAcrossTheRun() {
    ScriptNotices notices;
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("skipping"), 4);
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("other"), 5);
    // Not adjacent, and still the same entry: notices interleave with
    // statements, so only collapsing by message collapses anything.
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("skipping"), 90);
    QCOMPARE(notices.entries().size(), 2U);
    const ScriptNotice& first = notices.entries().front();
    QCOMPARE(first.message, QStringLiteral("skipping"));
    QCOMPARE(first.count, 2);
    QCOMPARE(first.firstLine, 4);
    QCOMPARE(first.lastLine, 90);
    QCOMPARE(notices.total(), 3);
}

void TestScriptNotices::severityAndMessageTogetherMakeAnEntry() {
    ScriptNotices notices;
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("same"), 1);
    notices.append(QStringLiteral("WARNING"), QStringLiteral("same"), 2);
    QCOMPARE(notices.entries().size(), 2U);
}

void TestScriptNotices::aNoticeWithoutALineDoesNotNarrowTheRange() {
    ScriptNotices notices;
    // Raised at COMMIT, by a deferred trigger: no statement to name.
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("x"), 0);
    QCOMPARE(notices.entries().front().firstLine, 0);
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("x"), 12);
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("x"), 0);
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("x"), 7);
    QCOMPARE(notices.entries().front().firstLine, 7);
    QCOMPARE(notices.entries().front().lastLine, 12);
    QCOMPARE(notices.entries().front().count, 4);
}

void TestScriptNotices::warningsAreCounted() {
    ScriptNotices notices;
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("a"), 1);
    notices.append(QStringLiteral("WARNING"), QStringLiteral("b"), 2);
    notices.append(QStringLiteral("WARNING"), QStringLiteral("b"), 3);
    notices.append(QStringLiteral("INFO"), QStringLiteral("c"), 4);
    QCOMPARE(notices.warnings(), 2);
    QCOMPARE(notices.total(), 4);
    QVERIFY(ScriptNotices::isWarning(QStringLiteral("WARNING")));
    QVERIFY(!ScriptNotices::isWarning(QStringLiteral("NOTICE")));
}

void TestScriptNotices::mergingDeltasEqualsAppendingDirectly() {
    const struct {
        const char* severity;
        const char* message;
        qint64 line;
    } stream[] = {
        {.severity = "NOTICE", .message = "a", .line = 1},
        {.severity = "WARNING", .message = "w", .line = 2},
        {.severity = "NOTICE", .message = "a", .line = 3},
        {.severity = "NOTICE", .message = "b", .line = 4},
        {.severity = "NOTICE", .message = "a", .line = 5},
        {.severity = "WARNING", .message = "w", .line = 6},
    };

    ScriptNotices direct;
    ScriptNotices merged;
    ScriptNotices delta;
    int index = 0;
    for (const auto& notice : stream) {
        direct.append(
            QString::fromLatin1(notice.severity), QString::fromLatin1(notice.message), notice.line);
        delta.append(
            QString::fromLatin1(notice.severity), QString::fromLatin1(notice.message), notice.line);
        // Deltas of two, the way the I/O thread's tick cuts a run.
        if (++index % 2 == 0) {
            merged.merge(delta.take());
        }
    }
    QCOMPARE(merged.total(), direct.total());
    QCOMPARE(merged.warnings(), direct.warnings());
    QCOMPARE(merged.entries().size(), direct.entries().size());
    for (std::size_t i = 0; i < direct.entries().size(); ++i) {
        const ScriptNotice& expected = direct.entries().at(i);
        const ScriptNotice& actual = merged.entries().at(i);
        QCOMPARE(actual.severity, expected.severity);
        QCOMPARE(actual.message, expected.message);
        QCOMPARE(actual.count, expected.count);
        QCOMPARE(actual.firstLine, expected.firstLine);
        QCOMPARE(actual.lastLine, expected.lastLine);
    }
}

void TestScriptNotices::takeHandsOverAndEmpties() {
    ScriptNotices notices;
    notices.append(QStringLiteral("WARNING"), QStringLiteral("a"), 1);
    const ScriptNotices taken = notices.take();
    QCOMPARE(taken.total(), 1);
    QCOMPARE(taken.warnings(), 1);
    QVERIFY(notices.isEmpty());
    QCOMPARE(notices.total(), 0);
    QCOMPARE(notices.warnings(), 0);
    QVERIFY(notices.entries().empty());
    // The index went with the entries: the same message is new again.
    notices.append(QStringLiteral("WARNING"), QStringLiteral("a"), 2);
    QCOMPARE(notices.entries().size(), 1U);
    QCOMPARE(notices.entries().front().count, 1);
}

void TestScriptNotices::distinctMessagesAreBoundedAndEveryNoticeStillCounts() {
    ScriptNotices notices;
    constexpr qint64 kExtra = 3;
    const auto distinct = static_cast<qint64>(ScriptNotices::kMaxDistinct) + kExtra;
    for (qint64 i = 0; i < distinct; ++i) {
        notices.append(QStringLiteral("WARNING"), QStringLiteral("message %1").arg(i), i + 1);
    }
    // One that is already kept is still counted on its entry, past the cap.
    notices.append(QStringLiteral("WARNING"), QStringLiteral("message 0"), distinct + 1);

    QCOMPARE(notices.entries().size(), ScriptNotices::kMaxDistinct);
    QCOMPARE(notices.entries().front().count, 2);
    QCOMPARE(notices.dropped(), kExtra);
    QCOMPARE(notices.total(), distinct + 1);
    QCOMPARE(notices.warnings(), distinct + 1);
}

void TestScriptNotices::boundedOnTheReceivingSideToo() {
    ScriptNotices received;
    constexpr qint64 kExtra = 2;
    const auto distinct = static_cast<qint64>(ScriptNotices::kMaxDistinct) + kExtra;
    for (qint64 i = 0; i < distinct; ++i) {
        ScriptNotices delta;
        delta.append(QStringLiteral("NOTICE"), QStringLiteral("message %1").arg(i), i + 1);
        received.merge(delta);
    }
    QCOMPARE(received.entries().size(), ScriptNotices::kMaxDistinct);
    QCOMPARE(received.dropped(), kExtra);
    QCOMPARE(received.total(), distinct);
}

void TestScriptNotices::newEntriesInPredictsWhatMergeAdds() {
    ScriptNotices shown;
    shown.append(QStringLiteral("NOTICE"), QStringLiteral("old"), 1);
    ScriptNotices delta;
    delta.append(QStringLiteral("NOTICE"), QStringLiteral("old"), 2);
    delta.append(QStringLiteral("NOTICE"), QStringLiteral("new"), 3);
    delta.append(QStringLiteral("WARNING"), QStringLiteral("newer"), 4);
    QCOMPARE(shown.newEntriesIn(delta), 2U);
    const std::size_t before = shown.entries().size();
    shown.merge(delta);
    QCOMPARE(shown.entries().size(), before + 2);

    // At the cap it predicts nothing new, because nothing new is kept.
    ScriptNotices full;
    for (std::size_t i = 0; i < ScriptNotices::kMaxDistinct; ++i) {
        full.append(QStringLiteral("NOTICE"), QStringLiteral("m%1").arg(i), 1);
    }
    QCOMPARE(full.newEntriesIn(delta), 0U);
}

void TestScriptNotices::messagesAreOneLineAndCut() {
    ScriptNotices notices;
    notices.append(QStringLiteral("NOTICE"), QStringLiteral("first\nsecond\r\n\tthird\n"), 1);
    QCOMPARE(notices.entries().front().message, QStringLiteral("first second   third"));

    const QString huge(ScriptNotices::kMaxMessageLength * 3, QLatin1Char('x'));
    notices.append(QStringLiteral("NOTICE"), huge, 2);
    const QString& kept = notices.entries().back().message;
    QCOMPARE(kept.size(), ScriptNotices::kMaxMessageLength + 1);
    QVERIFY(kept.endsWith(QChar(0x2026)));

    // A notice with no severity -- one libpq made itself -- is still shown.
    notices.append(QString(), QStringLiteral("from libpq"), 3);
    QCOMPARE(notices.entries().back().severity, QStringLiteral("NOTICE"));
}

void TestScriptNotices::describe_data() {
    QTest::addColumn<qint64>("count");
    QTest::addColumn<qint64>("firstLine");
    QTest::addColumn<qint64>("lastLine");
    QTest::addColumn<QString>("expected");

    QTest::newRow("once") << qint64{1} << qint64{12} << qint64{12}
                          << QStringLiteral("12 · NOTICE · skipping");
    QTest::newRow("repeated") << qint64{4210} << qint64{3} << qint64{9001}
                              << QStringLiteral("3–9,001 · NOTICE ×4,210 · skipping");
    QTest::newRow("no line") << qint64{2} << qint64{0} << qint64{0}
                             << QStringLiteral("NOTICE ×2 · skipping");
}

void TestScriptNotices::describe() {
    QFETCH(qint64, count);
    QFETCH(qint64, firstLine);
    QFETCH(qint64, lastLine);
    QFETCH(QString, expected);
    const ScriptNotice notice{.severity = QStringLiteral("NOTICE"),
                              .message = QStringLiteral("skipping"),
                              .count = count,
                              .firstLine = firstLine,
                              .lastLine = lastLine};
    QCOMPARE(ScriptNotices::describe(notice, QLocale(QLocale::English, QLocale::UnitedStates)),
             expected);
}

QTEST_GUILESS_MAIN(TestScriptNotices)
#include "tst_scriptnotices.moc"
