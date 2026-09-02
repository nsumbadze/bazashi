// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the connection dialog tells the user about transport security, across
// every environment and every SSL mode. The warning is advice rather than
// enforcement, so its accuracy is the whole of its value: a warning that
// fires on a safe setting trains people to ignore it, and one that stays
// quiet on an unsafe one is worse than none.

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QTest>
#include <QTimer>

#include "support/TestSupport.h"
#include "ui/ConnectionDialog.h"
#include "ui/DialogRunner.h"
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
    void aClickOutsideClosesTheDialog();
    void escapeClosesTheDialog();
    void typingARemoteHostRaisesTheSslMode();
    void aChosenSslModeIsNeverOverwritten();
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

void TestConnectionDialog::aClickOutsideClosesTheDialog() {
    // Asked for three times, and it took three attempts to get right.
    //
    // QDialog::exec() makes the dialog application-modal, and Qt discards
    // mouse events for a window a modal blocks *before* any application event
    // filter sees them -- measured, not assumed: with exec() a filter sees
    // zero presses on the window behind, with or without grabMouse(). So
    // runDialog() shows the dialog non-modally and spins its own event loop.
    QWidget behind;
    behind.resize(500, 400);
    behind.show();
    QVERIFY(QTest::qWaitForWindowExposed(&behind));

    auto* dialog = new ui::ConnectionDialog(&behind);

    // runDialog blocks, so the click has to come from the loop it is running.
    QTimer::singleShot(150, [&behind] {
        QTest::mouseClick(behind.windowHandle(), Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
    });

    const int result = ui::runDialog(*dialog);
    QCOMPARE(result, QDialog::Rejected);
    QVERIFY2(dialog->isHidden(), "a click outside must dismiss the dialog");
    delete dialog;
}

void TestConnectionDialog::escapeClosesTheDialog() {
    QWidget behind;
    behind.resize(400, 300);
    behind.show();
    QVERIFY(QTest::qWaitForWindowExposed(&behind));

    auto* dialog = new ui::ConnectionDialog(&behind);
    dialog->show();
    QVERIFY(QTest::qWaitForWindowExposed(dialog));

    QTest::keyClick(dialog, Qt::Key_Escape);
    QTest::qWait(50);
    QVERIFY2(dialog->isHidden(), "Escape must close every dialog");
    delete dialog;
}

void TestConnectionDialog::typingARemoteHostRaisesTheSslMode() {
    ui::ConnectionDialog dialog;

    auto* host = dialog.findChild<QLineEdit*>(QStringLiteral("host"));
    if (host == nullptr) {
        // The field has no object name; find it by what a fresh dialog puts
        // in it, which is the loopback default.
        for (QLineEdit* candidate : dialog.findChildren<QLineEdit*>()) {
            if (candidate->text() == QStringLiteral("127.0.0.1")) {
                host = candidate;
                break;
            }
        }
    }
    QVERIFY2(host != nullptr, "the host field was not found, so this checked nothing");

    db::ConnectionConfig fresh = dialog.config();
    QCOMPARE(fresh.sslMode, db::SslMode::Prefer);

    // Somewhere off this machine: `prefer` would let a server that declines
    // TLS downgrade the connection without anyone being told.
    host->setText(QStringLiteral("db.internal"));
    QCOMPARE(dialog.config().sslMode, db::SslMode::Require);

    // And back again, because a local database with no TLS must still work.
    host->setText(QStringLiteral("127.0.0.1"));
    QCOMPARE(dialog.config().sslMode, db::SslMode::Prefer);
}

void TestConnectionDialog::aChosenSslModeIsNeverOverwritten() {
    // Loading an existing connection keeps the mode it was saved with. Raising
    // it on load would change what a saved connection does without asking.
    ui::ConnectionDialog dialog;

    db::ConnectionConfig saved;
    saved.host = QStringLiteral("127.0.0.1");
    saved.port = 5432;
    saved.database = QStringLiteral("orders");
    saved.user = QStringLiteral("reader");
    saved.sslMode = db::SslMode::Disable;
    dialog.setConfig(saved);

    QCOMPARE(dialog.config().sslMode, db::SslMode::Disable);

    for (QLineEdit* candidate : dialog.findChildren<QLineEdit*>()) {
        if (candidate->text() == QStringLiteral("127.0.0.1")) {
            candidate->setText(QStringLiteral("db.internal"));
            break;
        }
    }
    QCOMPARE(dialog.config().sslMode, db::SslMode::Disable);
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestConnectionDialog testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_connectiondialog.moc"
