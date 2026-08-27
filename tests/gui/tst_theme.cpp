// SPDX-License-Identifier: GPL-3.0-or-later
//
// Theme parsing against vendored fixtures. Reading the developer's live
// Omarchy installation would make these unreproducible in CI and would break
// every time somebody switched theme.

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/Theme.h"

using namespace bazashi::ui;

namespace {

QString fixture(const QString& name) {
    return QStringLiteral(BAZASHI_FIXTURE_DIR) + QStringLiteral("/theme/") + name;
}

} // namespace

class TestTheme : public QObject {
    Q_OBJECT

private slots:
    void parsesAVendoredOmarchyTheme();
    void detectsALightThemeFromItsBackground();
    void missingFileLeavesTheFallbackAlone();
    void aFileWithoutBackgroundOrForegroundIsRejected();
    void surfacesAreDerivedFromTheThemesOwnBackground();
    void productionAccentDoesNotComeFromTheTheme();
    void themeDirectoryHonoursXdgConfigHome();
    void styleSheetContainsThePaletteColours();
};

void TestTheme::parsesAVendoredOmarchyTheme() {
    Palette palette;
    QVERIFY(
        ThemeManager::parseOmarchyColors(fixture(QStringLiteral("aether-colors.toml")), palette));

    QCOMPARE(palette.background.name(), QStringLiteral("#111c18"));
    QCOMPARE(palette.foreground.name(), QStringLiteral("#c1c497"));
    QCOMPARE(palette.accent.name(), QStringLiteral("#509475"));
    QCOMPARE(palette.selectionBackground.name(), QStringLiteral("#c1c497"));

    // ANSI slots used the way terminal themes intend them.
    QCOMPARE(palette.error.name(), QStringLiteral("#ff5345"));   // color1
    QCOMPARE(palette.string.name(), QStringLiteral("#549e6a"));  // color2
    QCOMPARE(palette.keyword.name(), QStringLiteral("#509475")); // color4
    QCOMPARE(palette.comment.name(), QStringLiteral("#53685b")); // color8

    QVERIFY(palette.isDark);
}

void TestTheme::detectsALightThemeFromItsBackground() {
    Palette palette;
    QVERIFY(ThemeManager::parseOmarchyColors(fixture(QStringLiteral("light-mode-colors.toml")),
                                             palette));
    QVERIFY2(!palette.isDark, "a theme with a light background is a light theme");
    QCOMPARE(palette.background.name(), QStringLiteral("#fdf6e3"));
}

void TestTheme::missingFileLeavesTheFallbackAlone() {
    Palette palette = ThemeManager::builtInDark();
    const QColor before = palette.background;

    QVERIFY(!ThemeManager::parseOmarchyColors(QStringLiteral("/nonexistent/bazashi/colors.toml"),
                                              palette));
    QCOMPARE(palette.background, before);
}

void TestTheme::aFileWithoutBackgroundOrForegroundIsRejected() {
    // Half a theme looks worse than the fallback, so a file that cannot supply
    // the two colours everything else is derived from is refused outright.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/colors.toml");

    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("accent = \"#ff0000\"\ncolor1 = \"#00ff00\"\n");
    file.close();

    Palette palette = ThemeManager::builtInDark();
    QVERIFY(!ThemeManager::parseOmarchyColors(path, palette));
}

void TestTheme::surfacesAreDerivedFromTheThemesOwnBackground() {
    // Derived rather than fixed, so a theme keeps its own contrast
    // relationships instead of having ours imposed on top.
    Palette palette;
    QVERIFY(
        ThemeManager::parseOmarchyColors(fixture(QStringLiteral("aether-colors.toml")), palette));

    QVERIFY(palette.surface.lightness() > palette.background.lightness());
    QVERIFY(palette.border.lightness() > palette.surface.lightness());
    // Muted text sits between background and foreground, so it stays readable.
    QVERIFY(palette.muted.lightness() > palette.background.lightness());
    QVERIFY(palette.muted.lightness() < palette.foreground.lightness());
}

void TestTheme::productionAccentDoesNotComeFromTheTheme() {
    // A theme whose red happens to be muted would quietly remove the warning
    // that matters most, so the environment accents are fixed.
    Palette aether;
    QVERIFY(
        ThemeManager::parseOmarchyColors(fixture(QStringLiteral("aether-colors.toml")), aether));

    Palette light;
    QVERIFY(
        ThemeManager::parseOmarchyColors(fixture(QStringLiteral("light-mode-colors.toml")), light));

    QCOMPARE(Palette::productionAccent(), QColor(0xD0, 0x3A, 0x3A));
    QVERIFY(Palette::productionAccent() != aether.error);
    QVERIFY(Palette::productionAccent() != light.error);
    QVERIFY(Palette::productionAccent() != Palette::stagingAccent());
    QVERIFY(Palette::productionAccent() != Palette::developmentAccent());
}

void TestTheme::themeDirectoryHonoursXdgConfigHome() {
    // Not a hardcoded ~/.config: the tests redirect it, and so do people with
    // unusual setups.
    const QString directory = ThemeManager::omarchyThemeDirectory();
    QVERIFY(directory.endsWith(QStringLiteral("/omarchy/current/theme")));
    QVERIFY2(directory.startsWith(qEnvironmentVariable("XDG_CONFIG_HOME")), qPrintable(directory));
}

void TestTheme::styleSheetContainsThePaletteColours() {
    const QString sheet = ThemeManager::shared().styleSheet();
    QVERIFY(!sheet.isEmpty());
    const Palette& palette = ThemeManager::shared().palette();
    QVERIFY(sheet.contains(palette.background.name(QColor::HexRgb)));
    QVERIFY(sheet.contains(palette.accent.name(QColor::HexRgb)));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestTheme testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_theme.moc"
