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
#include <QDirIterator>
#include <QFile>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTest>
#include <QTextDocumentFragment>
#include <QTimer>

#include <memory>

#include "app/Connection.h"
#include "support/TestSupport.h"
#include "ui/ConnectionDialog.h"
#include "ui/DatabasePicker.h"
#include "ui/ImportDialog.h"
#include "ui/PlainText.h"
#include "ui/SchemaPicker.h"
#include "ui/StatusStrip.h"
#include "ui/StructureDialog.h"

using namespace bazashi;

namespace {

/// What a hostile or compromised server could put in any string we display.
QString hostile() {
    return QStringLiteral("<img src=\"http://attacker.example/beacon.png\">ok");
}

/// Every label under `parent` showing the hostile text shows it as text.
/// Returns how many there were, or -1 for one that would obey it.
int plainLabelsShowingIt(const QWidget& parent) {
    int found = 0;
    for (const QLabel* label : parent.findChildren<QLabel*>()) {
        if (label->text().contains(QStringLiteral("attacker.example"))) {
            if (label->textFormat() != Qt::PlainText) {
                return -1;
            }
            ++found;
        }
    }
    return found;
}

/// Answers everything a dialog has asked a connection that was never opened,
/// so what comes back is whatever the test says it is.
void answerAll(app::Connection& connection,
               const db::CommandSummary& summary,
               const db::ResultChunkPtr& rows = nullptr) {
    for (quint64 id = 1; id <= 4; ++id) {
        if (rows != nullptr) {
            emit connection.rowsChunk(id, rows);
        }
        emit connection.resultFinished(id, summary);
    }
}

db::CommandSummary refused() {
    db::CommandSummary summary;
    summary.state = db::ResultState::Failed;
    summary.error = core::Error(core::ErrorKind::Server, hostile());
    return summary;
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
    void messageBoxesDoNotObeyTheirText();
    void theInformativeTextIsPlainToo();
    void noMessageBoxIsShownAnyOtherWay();
    void dialogsDoNotObeyARefusedCatalogQuery_data();
    void dialogsDoNotObeyARefusedCatalogQuery();
    void theCopyDdlTooltipDoesNotObeyATableName();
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

void TestServerText::messageBoxesDoNotObeyTheirText() {
    int seen = 0;
    const auto answerNext = [&seen] {
        QTimer::singleShot(0, qApp, [&seen] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            QVERIFY(box != nullptr);
            seen += plainLabelsShowingIt(*box);
            QTest::keyClick(box, Qt::Key_Return);
        });
    };
    answerNext();
    QCOMPARE(ui::warnPlain(nullptr, QStringLiteral("t"), hostile()), QMessageBox::Ok);
    answerNext();
    QCOMPARE(ui::askPlain(nullptr,
                          QStringLiteral("t"),
                          hostile(),
                          QMessageBox::Yes | QMessageBox::No,
                          QMessageBox::No),
             QMessageBox::No);
    QCOMPARE(seen, 2);
}

void TestServerText::theInformativeTextIsPlainToo() {
    QMessageBox box;
    box.setText(hostile());
    box.setInformativeText(hostile());
    ui::makePlain(box);
    QCOMPARE(plainLabelsShowingIt(box), 2);
}

void TestServerText::noMessageBoxIsShownAnyOtherWay() {
    // The static functions guess at the format, and the next call written will
    // be one of them unless something says no.
    QStringList offenders;
    int read = 0;
    QDirIterator walk(QStringLiteral(BAZASHI_SOURCE_DIR "/src/ui"), {QStringLiteral("*.cpp")});
    while (walk.hasNext()) {
        QFile file(walk.next());
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray text = file.readAll();
        ++read;
        for (const char* name : {"warning(", "question(", "information(", "critical(", "about("}) {
            if (text.contains(QByteArray("QMessageBox::") + name)) {
                offenders.append(file.fileName());
            }
        }
        // Tab tooltips are always rich text, and a tab is named after a table,
        // a file or a connection.
        for (qsizetype at = 0; (at = text.indexOf("setTabToolTip(", at)) >= 0; ++at) {
            if (!text.mid(at, text.indexOf(';', at) - at).contains("escapeForTooltip(")) {
                offenders.append(file.fileName());
            }
        }
        if ((text.contains("QMessageBox box(") || text.contains("new QMessageBox(")) &&
            !text.contains("makePlain(box)") && !text.contains("makePlain(*box)")) {
            offenders.append(file.fileName());
        }
    }
    QVERIFY(read > 10);
    QCOMPARE(offenders, QStringList());
}

void TestServerText::dialogsDoNotObeyARefusedCatalogQuery_data() {
    QTest::addColumn<int>("which");
    QTest::newRow("databases") << 0;
    QTest::newRow("schemas") << 1;
    QTest::newRow("import") << 2;
}

void TestServerText::dialogsDoNotObeyARefusedCatalogQuery() {
    QFETCH(const int, which);
    app::Connection connection{db::ConnectionConfig{}};
    const QString name = QStringLiteral("t");
    std::unique_ptr<QDialog> dialog;
    switch (which) {
    case 0:
        dialog = std::make_unique<ui::DatabasePicker>(connection);
        break;
    case 1:
        dialog = std::make_unique<ui::SchemaPicker>(connection);
        break;
    default:
        dialog = std::make_unique<ui::ImportDialog>(connection, name, name);
        break;
    }
    answerAll(connection, refused());
    QCOMPARE(plainLabelsShowingIt(*dialog), 1);
}

void TestServerText::theCopyDdlTooltipDoesNotObeyATableName() {
    app::Connection connection{db::ConnectionConfig{}};
    const ui::StructureDialog dialog(connection, QStringLiteral("public"), hostile());
    const QByteArray json = R"JSON({
        "kind": "r", "persistence": "p", "name": "t",
        "partition_key": null, "partition_of": null, "partition_bound": null,
        "inherits": [], "view_definition": null, "comment": null,
        "columns": [
            {"name": "id", "type": "bigint", "collation": null, "default": null,
             "not_null": true, "identity": "", "generated": "", "local": true, "comment": null}
        ],
        "constraints": [], "indexes": []
    })JSON";
    auto chunk = std::make_shared<db::ResultChunk>(1);
    chunk->appendValue(json.constData(), static_cast<int>(json.size()), false);
    answerAll(connection, {}, chunk);
    QVERIFY(dialog.copyDdlButton()->isEnabled());
    const QString tip = dialog.copyDdlButton()->toolTip();
    QVERIFY(tip.contains(QStringLiteral("attacker.example")));
    QVERIFY2(!tip.contains(QLatin1Char('<')), qPrintable(tip));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestServerText testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_servertext.moc"
