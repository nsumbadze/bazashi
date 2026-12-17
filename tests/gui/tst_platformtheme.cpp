// SPDX-License-Identifier: GPL-3.0-or-later
//
// The application's look must not depend on which Qt platform theme loaded.
// On Ubuntu GNOME that is the gtk3 one, which supplies its own palette, fonts,
// icon theme and style list; on Omarchy it is qtengine; under i3 it is Qt's
// generic one. Whatever the platform offers, the application overrides.
//
// This process starts with QT_STYLE_OVERRIDE naming the Windows style, which
// is what a desktop that wants a different style looks like to Qt.

#include <QApplication>
#include <QStyle>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/AppStyle.h"

using namespace bazashi::ui;

class TestPlatformTheme : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void theStyleUnderneathIsFusion();
};

void TestPlatformTheme::initTestCase() {
    // Otherwise the first test passes whether or not the style is pinned.
    QCOMPARE(QApplication::style()->name().toLower(), QStringLiteral("windows"));
}

void TestPlatformTheme::theStyleUnderneathIsFusion() {
    // Omarchy gives Qt applications Fusion; the frames, scroll bars and
    // focus rings AppStyle does not draw come from whatever is underneath.
    const AppStyle style;
    QVERIFY(style.baseStyle() != nullptr);
    QCOMPARE(style.baseStyle()->name().toLower(), QStringLiteral("fusion"));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    // Read when QApplication is constructed, not after.
    qputenv("QT_STYLE_OVERRIDE", "Windows");
    QApplication app(argc, argv);
    TestPlatformTheme testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_platformtheme.moc"
