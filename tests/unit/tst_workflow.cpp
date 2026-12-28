// SPDX-License-Identifier: GPL-3.0-or-later
//
// The parts of the packaging and the CI that nothing else would miss. A
// workflow with a loose permission or a movable tag runs exactly as well.

#include <QDirIterator>
#include <QFile>
#include <QRegularExpression>
#include <QTest>

namespace {

QString contentsOf(const QString& path) {
    QFile file(QStringLiteral(BAZASHI_SOURCE_DIR "/") + path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

QStringList workflows() {
    QStringList found;
    QDirIterator walk(QStringLiteral(BAZASHI_SOURCE_DIR "/.github/workflows"),
                      {QStringLiteral("*.yml"), QStringLiteral("*.yaml")});
    while (walk.hasNext()) {
        walk.next();
        found.append(contentsOf(QStringLiteral(".github/workflows/") + walk.fileName()));
    }
    return found;
}

} // namespace

class TestWorkflow : public QObject {
    Q_OBJECT

private slots:
    void theTokenCanOnlyRead();
    void everyActionIsPinnedToACommit();
    void noCheckoutLeavesTheTokenBehind();
    void theSanitizersRun();
    void theLauncherOffersNoFilesOrUrls();
};

void TestWorkflow::theTokenCanOnlyRead() {
    QVERIFY(!workflows().isEmpty());
    static const QRegularExpression topLevel(
        QStringLiteral("^permissions:\\n  contents: read\\n(?! )"),
        QRegularExpression::MultilineOption);
    for (const QString& workflow : workflows()) {
        QVERIFY(topLevel.match(workflow).hasMatch());
        // A job can ask for more, and would not be noticed asking.
        QCOMPARE(workflow.count(QStringLiteral("permissions:")), 1);
    }
}

void TestWorkflow::everyActionIsPinnedToACommit() {
    static const QRegularExpression uses(QStringLiteral("uses:\\s*(\\S+)([^\\n]*)"));
    static const QRegularExpression pinned(QStringLiteral("\\A[\\w./-]+@[0-9a-f]{40}\\z"));
    static const QRegularExpression version(QStringLiteral("\\A # v[0-9.]+\\z"));
    int seen = 0;
    for (const QString& workflow : workflows()) {
        for (auto it = uses.globalMatch(workflow); it.hasNext(); ++seen) {
            const QRegularExpressionMatch match = it.next();
            QVERIFY2(pinned.match(match.captured(1)).hasMatch(), qPrintable(match.captured(0)));
            QVERIFY2(version.match(match.captured(2)).hasMatch(), qPrintable(match.captured(0)));
        }
    }
    QVERIFY(seen > 0);
}

void TestWorkflow::noCheckoutLeavesTheTokenBehind() {
    static const QRegularExpression kept(QStringLiteral(
        "actions/checkout@[^\\n]*\\n(?!        with:\\n          persist-credentials: false\\n)"));
    for (const QString& workflow : workflows()) {
        QVERIFY(workflow.contains(QStringLiteral("actions/checkout@")));
        QVERIFY(!kept.match(workflow).hasMatch());
    }
}

void TestWorkflow::theSanitizersRun() {
    const QString all = workflows().join(QLatin1Char('\n'));
    QVERIFY(all.contains(QStringLiteral("cmake --build --preset asan")));
    QVERIFY(all.contains(QStringLiteral("ctest --preset asan")));
}

void TestWorkflow::theLauncherOffersNoFilesOrUrls() {
    // main() parses no arguments. A launcher that passes URLs invites the
    // desktop to hand over ones the application never looks at.
    const QString entry = contentsOf(QStringLiteral("packaging/application.desktop.in"));
    static const QRegularExpression exec(QStringLiteral("^Exec=([^\\n]*)$"),
                                         QRegularExpression::MultilineOption);
    const QRegularExpressionMatch match = exec.match(entry);
    QVERIFY(match.hasMatch());
    QVERIFY2(!match.captured(1).contains(QLatin1Char('%')), qPrintable(match.captured(1)));
}

QTEST_GUILESS_MAIN(TestWorkflow)
#include "tst_workflow.moc"
