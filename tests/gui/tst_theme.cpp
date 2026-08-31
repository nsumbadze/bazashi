// SPDX-License-Identifier: GPL-3.0-or-later
//
// Theme parsing against vendored fixtures. Reading the developer's live
// Omarchy installation would make these unreproducible in CI and would break
// every time somebody switched theme.

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <cstdio>

#include "support/TestSupport.h"
#include "ui/StyleAssets.h"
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
    void everyImageTheStyleSheetPointsAtExists();
    void theUncheckedCheckboxIsActuallyVisible();
    void anInPlaceEditReThemesARunningApplication();
    void switchingTheOmarchyThemeReThemesARunningApplication();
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

void TestTheme::everyImageTheStyleSheetPointsAtExists() {
    // A stylesheet `url()` that points nowhere draws *nothing*, silently. That
    // is how the combo arrows and the Read-only checkbox went missing: the
    // rules were there, the images were not. Qt reports neither.
    ThemeManager& manager = ThemeManager::shared();
    manager.apply();
    const QString sheet = manager.styleSheet();

    static const QRegularExpression url(QStringLiteral("url\\(\"([^\"]+)\"\\)"));
    auto matches = url.globalMatch(sheet);

    int checked = 0;
    while (matches.hasNext()) {
        const QString path = matches.next().captured(1);
        QVERIFY2(QFileInfo::exists(path), qPrintable(path));

        // And it has to have something in it: a fully transparent PNG exists
        // and is exactly as invisible as a missing one.
        const QImage image(path);
        QVERIFY2(!image.isNull(), qPrintable(path));
        bool inked = false;
        for (int y = 0; y < image.height() && !inked; ++y) {
            for (int x = 0; x < image.width(); ++x) {
                if (qAlpha(image.pixel(x, y)) > 0) {
                    inked = true;
                    break;
                }
            }
        }
        QVERIFY2(inked, qPrintable(QStringLiteral("%1 is blank").arg(path)));
        ++checked;
    }

    // The sheet is supposed to reference these; finding none would mean the
    // generation quietly failed and this test passed by inspecting nothing.
    QVERIFY2(checked >= 5, qPrintable(QStringLiteral("only %1 images referenced").arg(checked)));
}

void TestTheme::theUncheckedCheckboxIsActuallyVisible() {
    // It was drawn in the border colour, which is chosen to disappear into the
    // background -- correct for a hairline between panels, and invisible for
    // the only thing telling the user a checkbox is there.
    ThemeManager& manager = ThemeManager::shared();
    const Palette& palette = manager.palette();
    const QString directory = StyleAssets::ensureFor(palette);
    QVERIFY(!directory.isEmpty());

    const QImage unchecked(StyleAssets::path(directory, QStringLiteral("check-off.png")));
    QVERIFY(!unchecked.isNull());

    // Against the surface it sits on, some pixel has to stand out.
    const QColor surface = palette.surface;
    int contrasting = 0;
    for (int y = 0; y < unchecked.height(); ++y) {
        for (int x = 0; x < unchecked.width(); ++x) {
            const QRgb pixel = unchecked.pixel(x, y);
            if (qAlpha(pixel) < 128) {
                continue;
            }
            const int distance = std::abs(qRed(pixel) - surface.red()) +
                                 std::abs(qGreen(pixel) - surface.green()) +
                                 std::abs(qBlue(pixel) - surface.blue());
            if (distance > 60) {
                ++contrasting;
            }
        }
    }
    QVERIFY2(
        contrasting > 20,
        qPrintable(QStringLiteral("only %1 pixels stand out from the surface").arg(contrasting)));
}

namespace {

/// A minimal Omarchy colours file with the given background.
QByteArray colorsToml(const QByteArray& background) {
    return "background = \"" + background +
           "\"\n"
           "foreground = \"#e6e6e6\"\n"
           "accent = \"#7aa2f7\"\n";
}

bool writeFile(const QString& path, const QByteArray& contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

} // namespace

void TestTheme::anInPlaceEditReThemesARunningApplication() {
    // Editing the current theme's colours must re-theme a running bazashi.
    // Without this the watcher can be wired up and still watch nothing, which
    // no other test would notice.
    const QString directory = ThemeManager::omarchyThemeDirectory();
    QVERIFY(QDir().mkpath(directory));
    QVERIFY(writeFile(directory + QStringLiteral("/colors.toml"), colorsToml("#101010")));

    // The manager was constructed by an earlier test, before this file
    // existed, so the first read has to be asked for explicitly.
    ThemeManager& manager = ThemeManager::shared();
    manager.reload();
    manager.apply();
    manager.startWatching();
    QCOMPARE(manager.palette().background.name(), QStringLiteral("#101010"));

    QSignalSpy spy(&manager, &ThemeManager::themeChanged);
    QVERIFY(spy.isValid());
    QVERIFY(writeFile(directory + QStringLiteral("/colors.toml"), colorsToml("#202020")));

    QVERIFY(spy.wait(5000));
    QCOMPARE(manager.palette().background.name(), QStringLiteral("#202020"));
}

void TestTheme::switchingTheOmarchyThemeReThemesARunningApplication() {
    // How Omarchy actually switches theme: current/theme is a symlink and the
    // switch re-points it. That changes the *parent* directory, not the theme
    // directory itself, so watching only the theme directory sees nothing.
    const QString directory = ThemeManager::omarchyThemeDirectory();
    const QString current = QFileInfo(directory).absolutePath();
    const QString themes = QFileInfo(current).absolutePath() + QStringLiteral("/themes");

    // The previous test left a real directory at `directory`; the symlink can
    // only be created once it is gone.
    QVERIFY(!QFileInfo::exists(directory) || QDir(directory).removeRecursively());
    QFile::remove(directory);

    QVERIFY(QDir().mkpath(themes + QStringLiteral("/one")));
    QVERIFY(QDir().mkpath(themes + QStringLiteral("/two")));
    QVERIFY(writeFile(themes + QStringLiteral("/one/colors.toml"), colorsToml("#010101")));
    QVERIFY(writeFile(themes + QStringLiteral("/two/colors.toml"), colorsToml("#020202")));
    QVERIFY(QDir().mkpath(current));
    QVERIFY(QFile::link(themes + QStringLiteral("/one"), directory));

    // The manager was constructed by an earlier test, before this file
    // existed, so the first read has to be asked for explicitly.
    ThemeManager& manager = ThemeManager::shared();
    manager.reload();
    manager.apply();
    manager.startWatching();
    QCOMPARE(manager.palette().background.name(), QStringLiteral("#010101"));

    QSignalSpy spy(&manager, &ThemeManager::themeChanged);
    QVERIFY(spy.isValid());

    // Replace the symlink the way a theme switcher does: new link, atomic
    // rename over the old one.
    // std::rename rather than QFile::rename: this is what `ln -sfn` does, and
    // QFile::rename refuses to replace an existing target, so it would test a
    // sequence no theme switcher performs.
    const QString staging = current + QStringLiteral("/theme.new");
    QVERIFY(QFile::link(themes + QStringLiteral("/two"), staging));
    QCOMPARE(std::rename(QFile::encodeName(staging).constData(),
                         QFile::encodeName(directory).constData()),
             0);

    QVERIFY2(spy.wait(5000), "switching the Omarchy theme did not re-theme the application");
    QCOMPARE(manager.palette().background.name(), QStringLiteral("#020202"));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestTheme testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_theme.moc"
