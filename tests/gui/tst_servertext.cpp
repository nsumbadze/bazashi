// SPDX-License-Identifier: GPL-3.0-or-later
//
// Text the server chose, displayed by a client with a filesystem.
//
// Qt's default text format is Qt::AutoText: a string that *looks* like markup
// is rendered as rich text, and tooltips are rich text unconditionally. So a
// table comment, a column value, an error message or a version string
// containing `<img src="http://elsewhere/x">` becomes an outbound request from
// the user's machine to a host the server picked. That is the same defect as
// "XSS via a rogue server version string" in other clients, minus the browser
// -- and the reason none of this text is ever handed to Qt as-is.

#include <QApplication>
#include <QLabel>
#include <QTest>
#include <QTextDocumentFragment>

#include "support/TestSupport.h"
#include "ui/ConnectionDialog.h"
#include "ui/PlainText.h"
#include "ui/StatusStrip.h"

using namespace bazashi;

namespace {

/// What a hostile or compromised server could put in any string we display.
QString hostile() {
    return QStringLiteral("<img src=\"http://attacker.example/beacon.png\">ok");
}

} // namespace

class TestServerText : public QObject {
    Q_OBJECT

private slots:
    void qtWouldTreatAServerStringAsMarkup();
    void escapingLeavesNothingThatLooksLikeATag();
    void aPlainLabelShowsMarkupRatherThanObeyingIt();
    void theStatusStripDoesNotObeyAServersError();
    void theConnectionTestResultDoesNotObeyAServersError();
};

void TestServerText::qtWouldTreatAServerStringAsMarkup() {
    // The premise, asserted rather than assumed. If a future Qt stops doing
    // this, the escaping below becomes belt-and-braces rather than load
    // bearing -- and that is worth knowing rather than discovering.
    QVERIFY2(Qt::mightBeRichText(hostile()),
             "Qt no longer treats this as rich text; re-read what the escaping is for");

    QLabel bare;
    QCOMPARE(bare.textFormat(), Qt::AutoText);
}

void TestServerText::escapingLeavesNothingThatLooksLikeATag() {
    const QString escaped = ui::escapeForTooltip(hostile());
    QVERIFY2(!escaped.contains(QLatin1Char('<')), qPrintable(escaped));
    QVERIFY2(escaped.contains(QStringLiteral("&lt;img")), qPrintable(escaped));
    // The text is still readable; escaping is not redaction.
    QVERIFY(escaped.contains(QStringLiteral("attacker.example")));

    // Qt still calls the escaped string rich text -- `&lt;` is an entity, and
    // mightBeRichText says yes to those. That is fine and is not the property
    // worth asserting. What matters is that interpreting it as rich text
    // yields exactly the characters the server sent: no tag survives to be
    // obeyed, so nothing is fetched.
    QCOMPARE(QTextDocumentFragment::fromHtml(escaped).toPlainText(), hostile());
}

void TestServerText::aPlainLabelShowsMarkupRatherThanObeyingIt() {
    QLabel label;
    ui::makePlain(&label);
    label.setText(hostile());

    QCOMPARE(label.textFormat(), Qt::PlainText);
    // The whole string survives, tag and all, because it is being shown rather
    // than interpreted. A label that quietly rendered it would have made the
    // request before anyone read the text.
    QCOMPARE(label.text(), hostile());
}

void TestServerText::theStatusStripDoesNotObeyAServersError() {
    // The one that matters most: an error message is entirely the server's
    // words, and it goes on screen the instant a statement fails.
    ui::StatusStrip strip;

    db::CommandSummary summary;
    summary.state = db::ResultState::Failed;
    summary.error = core::Error(core::ErrorKind::Server, hostile());
    strip.showResult(summary, 0);

    const QList<QLabel*> labels = strip.findChildren<QLabel*>();
    QVERIFY(!labels.isEmpty());

    for (const QLabel* label : labels) {
        if (!label->text().contains(QStringLiteral("attacker.example"))) {
            continue;
        }
        QVERIFY2(label->textFormat() == Qt::PlainText,
                 "a label showing a server error must not interpret it as markup");
        QVERIFY2(!label->toolTip().contains(QLatin1Char('<')),
                 qPrintable(QStringLiteral("the tooltip kept a tag: %1").arg(label->toolTip())));
        return;
    }
    QFAIL("the error never reached a label, so this checked nothing");
}

void TestServerText::theConnectionTestResultDoesNotObeyAServersError() {
    // "Test connection" is the one place a person deliberately points this
    // client at a server they have not connected to before, and the result
    // label is where that server's refusal lands. It also carries libpq's own
    // sentence as a tooltip, and tooltips are rich text unconditionally.
    ui::ConnectionDialog dialog;
    dialog.showTestResult(false, hostile(), hostile());

    const QList<QLabel*> labels = dialog.findChildren<QLabel*>();
    for (const QLabel* label : labels) {
        if (!label->text().contains(QStringLiteral("attacker.example"))) {
            continue;
        }
        QVERIFY2(label->textFormat() == Qt::PlainText,
                 "a label showing a failed connection must not interpret it as markup");
        QVERIFY2(!label->toolTip().contains(QLatin1Char('<')),
                 qPrintable(QStringLiteral("the tooltip kept a tag: %1").arg(label->toolTip())));
        QVERIFY2(label->toolTip().contains(QStringLiteral("attacker.example")),
                 "the server's own words were dropped rather than escaped");
        return;
    }
    QFAIL("the message never reached a label, so this checked nothing");
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestServerText testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_servertext.moc"
