// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the connection dialog tells the user about transport security, across
// every environment and every SSL mode. The warning is advice rather than
// enforcement, so its accuracy is the whole of its value: a warning that
// fires on a safe setting trains people to ignore it, and one that stays
// quiet on an unsafe one is worse than none.

#include <QApplication>
#include <QLabel>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/ConnectionDialog.h"
#include "ui/Theme.h"

using namespace bazashi;

namespace {

/// The hint text the dialog shows for one environment and SSL mode.
QString hintFor(db::Environment environment, db::SslMode ssl) {
    ui::ConnectionDialog dialog;

    db::ConnectionConfig config;
    config.id = QStringLiteral("id");
    config.name = QStringLiteral("orders");
    config.host = QStringLiteral("db.internal");
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    config.environment = environment;
    config.sslMode = ssl;
    dialog.setConfig(config);

    QStringList texts;
    for (const QLabel* label : dialog.findChildren<QLabel*>()) {
        if (!label->text().isEmpty()) {
            texts.append(label->text());
        }
    }
    return texts.join(QStringLiteral("\n"));
}

bool warnsAboutEncryption(const QString& hint) {
    return hint.contains(QStringLiteral("without encryption"));
}

bool warnsAboutIdentity(const QString& hint) {
    return hint.contains(QStringLiteral("does not check who answered"));
}

} // namespace

class TestConnectionDialog : public QObject {
    Q_OBJECT

private slots:
    void init();

    void developmentIsNeverWarnedAbout();
    void modesThatMayBeUnencryptedAreWarnedAboutOffDevelopment();
    void requireIsDistinguishedFromVerifyFull();
    void verifiedModesDrawNoWarningAtAll();
    void theWarningNamesTheModeItIsAbout();
    void escapeClosesTheDialog();
};

void TestConnectionDialog::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestConnectionDialog::developmentIsNeverWarnedAbout() {
    // A local development database over a loopback TCP connection is the most
    // common setup there is. Warning about it would make the warning noise.
    for (const db::SslMode ssl : {db::SslMode::Disable,
                                  db::SslMode::Allow,
                                  db::SslMode::Prefer,
                                  db::SslMode::Require,
                                  db::SslMode::VerifyCa,
                                  db::SslMode::VerifyFull}) {
        const QString hint = hintFor(db::Environment::Development, ssl);
        QVERIFY2(!warnsAboutEncryption(hint), qPrintable(hint));
        QVERIFY2(!warnsAboutIdentity(hint), qPrintable(hint));
    }
}

void TestConnectionDialog::modesThatMayBeUnencryptedAreWarnedAboutOffDevelopment() {
    for (const db::Environment environment :
         {db::Environment::Staging, db::Environment::Production}) {
        for (const db::SslMode ssl :
             {db::SslMode::Disable, db::SslMode::Allow, db::SslMode::Prefer}) {
            const QString hint = hintFor(environment, ssl);
            QVERIFY2(warnsAboutEncryption(hint),
                     qPrintable(QStringLiteral("%1 / %2 was not warned about: %3")
                                    .arg(QString::fromUtf8(db::toString(environment)),
                                         QString::fromUtf8(db::toLibpqValue(ssl)),
                                         hint)));
        }
    }
}

void TestConnectionDialog::requireIsDistinguishedFromVerifyFull() {
    // `require` encrypts but authenticates nobody. Treating it as equivalent
    // to verify-full is the mistake this text exists to prevent.
    for (const db::Environment environment :
         {db::Environment::Staging, db::Environment::Production}) {
        const QString hint = hintFor(environment, db::SslMode::Require);
        QVERIFY2(!warnsAboutEncryption(hint), qPrintable(hint));
        QVERIFY2(warnsAboutIdentity(hint), qPrintable(hint));
    }
}

void TestConnectionDialog::verifiedModesDrawNoWarningAtAll() {
    for (const db::Environment environment :
         {db::Environment::Staging, db::Environment::Production}) {
        for (const db::SslMode ssl : {db::SslMode::VerifyCa, db::SslMode::VerifyFull}) {
            const QString hint = hintFor(environment, ssl);
            QVERIFY2(!warnsAboutEncryption(hint), qPrintable(hint));
            QVERIFY2(!warnsAboutIdentity(hint), qPrintable(hint));
        }
    }
}

void TestConnectionDialog::theWarningNamesTheModeItIsAbout() {
    // "Your SSL settings are insecure" is a fact the user cannot act on. The
    // mode's own libpq name is what they will look for in the dropdown.
    const QString hint = hintFor(db::Environment::Production, db::SslMode::Prefer);
    QVERIFY2(hint.contains(QStringLiteral("prefer")), qPrintable(hint));
}

void TestConnectionDialog::escapeClosesTheDialog() {
    // Clicking outside was asked for and is not here. Qt discards mouse events
    // for a window blocked by a modal dialog before any application event
    // filter sees them, so a filter-based dismissal cannot work -- and the
    // test that "proved" it did only because QTest::mouseClick posts the event
    // straight to the widget, which a real click never does.
    //
    // The ways to force it are worse than the gap: a mouse grab routes every
    // press to the dialog and breaks the combo boxes inside it, and making the
    // dialogs non-modal lets two of them race on the same connection. Escape
    // is what closes a dialog here, and it works on all of them.
    QWidget behind;
    behind.resize(400, 300);
    behind.show();
    QVERIFY(QTest::qWaitForWindowExposed(&behind));

    auto* dialog = new ui::ConnectionDialog(&behind);
    dialog->setModal(true);
    dialog->show();
    QVERIFY(QTest::qWaitForWindowExposed(dialog));

    QTest::keyClick(dialog, Qt::Key_Escape);
    QTest::qWait(50);
    QVERIFY2(dialog->isHidden(), "Escape must close every dialog");
    delete dialog;
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestConnectionDialog testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_connectiondialog.moc"
