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
#include <QDir>
#include <QFile>
#include <QIcon>
#include <QStyle>
#include <QTemporaryDir>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/AppStyle.h"
#include "ui/Theme.h"

using namespace bazashi::ui;

class TestPlatformTheme : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void theStyleUnderneathIsFusion();
    void everyPaletteRoleIsTheApplicationsOwn();
    void theApplicationFontIsTheInterfaceFont();
    void theIconThemeIsAdwaitaWhenItIsInstalled();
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

void TestPlatformTheme::everyPaletteRoleIsTheApplicationsOwn() {
    // A role the application does not set is filled from the platform
    // theme's palette, so it differs between GNOME, Omarchy and i3. Every
    // role in every group has to be ours.
    ThemeManager& manager = ThemeManager::shared();
    manager.apply();
    const QPalette expected = ThemeManager::qtPaletteFor(manager.palette());
    const QPalette actual = QApplication::palette();

    QStringList unset;
    for (const QPalette::ColorGroup group :
         {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        for (int index = 0; index < QPalette::NColorRoles; ++index) {
            const auto role = static_cast<QPalette::ColorRole>(index);
            if (role == QPalette::NoRole) {
                continue;
            }
            if (!expected.isBrushSet(group, role) || !actual.isBrushSet(group, role) ||
                actual.color(group, role) != expected.color(group, role)) {
                unset.append(
                    QStringLiteral("group %1 role %2").arg(static_cast<int>(group)).arg(index));
            }
        }
    }
    QVERIFY2(unset.isEmpty(), qPrintable(unset.join(QStringLiteral(", "))));
}

void TestPlatformTheme::theApplicationFontIsTheInterfaceFont() {
    // The font a widget starts from, and the one anything the stylesheet
    // does not reach is drawn in. Left alone it is the platform theme's.
    ThemeManager::shared().apply();
    const Typography& type = Typography::shared();
    QCOMPARE(QApplication::font().family(), type.uiFamily);
    QCOMPARE(QApplication::font().pointSize(), type.basePointSize);
}

void TestPlatformTheme::theIconThemeIsAdwaitaWhenItIsInstalled() {
    // Omarchy gives Qt applications the Adwaita icons whatever the theme, and
    // QMessageBox draws its icon from the icon theme.
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QStringList previousPaths = QIcon::themeSearchPaths();
    const QString previousTheme = QIcon::themeName();

    // Not installed: left alone, because naming a missing theme leaves no
    // icons at all.
    QIcon::setThemeSearchPaths({root.path()});
    QIcon::setThemeName(QStringLiteral("hicolor"));
    ThemeManager::shared().apply();
    QCOMPARE(QIcon::themeName(), QStringLiteral("hicolor"));

    // Installed: used.
    QVERIFY(QDir().mkpath(root.path() + QStringLiteral("/Adwaita")));
    QFile index(root.path() + QStringLiteral("/Adwaita/index.theme"));
    QVERIFY(index.open(QIODevice::WriteOnly));
    index.write("[Icon Theme]\nName=Adwaita\nDirectories=\n");
    index.close();
    ThemeManager::shared().apply();
    QCOMPARE(QIcon::themeName(), QStringLiteral("Adwaita"));

    QIcon::setThemeSearchPaths(previousPaths);
    QIcon::setThemeName(previousTheme);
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
