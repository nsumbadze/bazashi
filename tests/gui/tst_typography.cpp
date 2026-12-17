// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which fonts the interface picks out of the ones that are installed.

#include <QApplication>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/Theme.h"

using namespace bazashi::ui;

class TestTypography : public QObject {
    Q_OBJECT

private slots:
    void anInstalledNerdFontWins();
    void theInterfaceFontIsTheOneOmarchyGivesQt();
};

void TestTypography::anInstalledNerdFontWins() {
    const QString jetbrains = QStringLiteral("JetBrainsMono Nerd Font");
    const QString caskaydia = QStringLiteral("CaskaydiaMono Nerd Font");

    // On Omarchy, fontconfig's `monospace` is the font the user chose, and the
    // grid follows the terminal.
    QCOMPARE(Typography::pickNerdMonospace(
                 {QStringLiteral("DejaVu Sans Mono"), jetbrains, caskaydia}, caskaydia),
             caskaydia);
    // Any installed Nerd Font, even when fontconfig does not name it.
    QCOMPARE(Typography::pickNerdMonospace({caskaydia}, QStringLiteral("DejaVu Sans Mono")),
             caskaydia);
    // Omarchy's default before the others it offers.
    QCOMPARE(
        Typography::pickNerdMonospace({caskaydia, jetbrains}, QStringLiteral("DejaVu Sans Mono")),
        jetbrains);
    // A symbols-only patch is not a text face.
    QCOMPARE(Typography::pickNerdMonospace({QStringLiteral("Symbols Nerd Font Mono")},
                                           QStringLiteral("Symbols Nerd Font Mono")),
             QString());
    // None installed is for the caller to deal with, not a reason to guess.
    QCOMPARE(Typography::pickNerdMonospace({QStringLiteral("DejaVu Sans Mono")},
                                           QStringLiteral("DejaVu Sans Mono")),
             QString());
}

void TestTypography::theInterfaceFontIsTheOneOmarchyGivesQt() {
    // Omarchy's qtengine config names Adwaita Sans for every Qt application.
    QCOMPARE(
        Typography::pickInterface(
            {QStringLiteral("Inter"), QStringLiteral("Noto Sans"), QStringLiteral("Adwaita Sans")}),
        QStringLiteral("Adwaita Sans"));
    QCOMPARE(
        Typography::pickInterface({QStringLiteral("Noto Sans"), QStringLiteral("DejaVu Sans")}),
        QStringLiteral("Noto Sans"));
    QCOMPARE(Typography::pickInterface({}), QString());
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestTypography testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_typography.moc"
