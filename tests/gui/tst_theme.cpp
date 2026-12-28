// SPDX-License-Identifier: GPL-3.0-or-later
//
// Theme parsing against vendored fixtures. Reading the developer's live
// Omarchy installation would make these unreproducible in CI and would break
// every time somebody switched theme.

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontInfo>
#include <QHash>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <cstdio>

#include "app/CommandRegistry.h"
#include "support/TestSupport.h"
#include "ui/AppStyle.h"
#include "ui/EmptyState.h"
#include "ui/ResultGrid.h"
#include "ui/Sidebar.h"
#include "ui/SqlEditor.h"
#include "ui/StyleAssets.h"
#include "ui/Theme.h"

#include <sys/stat.h>

using namespace bazashi::ui;

namespace {

QString fixture(const QString& name) {
    return QStringLiteral(BAZASHI_FIXTURE_DIR) + QStringLiteral("/theme/") + name;
}

class RestoreApplicationSheet {
public:
    RestoreApplicationSheet()
        : m_previous(qApp->styleSheet()) {}
    ~RestoreApplicationSheet() { qApp->setStyleSheet(m_previous); }

private:
    QString m_previous;
};

} // namespace

class TestTheme : public QObject {
    Q_OBJECT

private slots:
    void parsesAVendoredOmarchyTheme();
    void detectsALightThemeFromItsBackground();
    void missingFileLeavesTheFallbackAlone();
    void aFileWithoutBackgroundOrForegroundIsRejected();
    void onlyAShortRegularFileIsATheme();
    void surfacesAreDerivedFromTheThemesOwnBackground();
    void productionAccentDoesNotComeFromTheTheme();
    void themeDirectoryHonoursStateAndLegacyConfigHomes();
    void styleSheetContainsThePaletteColours();
    void everyImageTheStyleSheetPointsAtExists();
    void theUncheckedCheckboxIsActuallyVisible();
    void anInPlaceEditReThemesARunningApplication();
    void switchingTheOmarchyThemeReThemesARunningApplication();
    void switchingTheOmarchyThemeReThemesARunningApplication_data();
    void shippedThemesWorkWithNoOmarchyInstalled();
    void aShippedPaletteMatchesTheThemeItIsNamedAfter();
    void aShippedPaletteMatchesTheThemeItIsNamedAfter_data();
    void everyStyleSheetPlaceholderIsFilledIn();
    void theStyleSheetParses();
    void theEditorIsNotWhiteOnADarkTheme();
    void theEditorKeepsItsMonospaceFontUnderTheApplicationSheet();
    void editorMetricsFollowThemeFontSizeChanges();
    void editorMetricsFollowDirectFontChanges();
    void sidebarEmptyStateFollowsThemeChangesWithoutLabelBlocks();
    void aTickedRowInAListShowsATickNotACross();
    void gridSelectionStaysSubtleAfterRepainting_data();
    void gridSelectionStaysSubtleAfterRepainting();
    void everyOmarchyThemeInTheSourceTreeShips();
    void everyBundledThemeIsOmarchysOwnFile_data();
    void everyBundledThemeIsOmarchysOwnFile();
    void theModeKeyDecidesLightOrDark();
    void anOlderThemeIsResolvedTheWayOmarchyResolvesIt();
    void withNoOmarchyThemeTheFallbackIsOmarchysDefault();
    void theOldSettingNamesStillLoadTheirTheme_data();
    void theOldSettingNamesStillLoadTheirTheme();
    void themeNamesAreTheOnesOmarchyShows();
};

void TestTheme::gridSelectionStaysSubtleAfterRepainting_data() {
    QTest::addColumn<QString>("theme");
    QTest::addColumn<bool>("bulk");
    for (const QString& theme :
         {QStringLiteral(":hackerman"), QStringLiteral(":osaka-jade"), QStringLiteral("light")}) {
        QTest::newRow(qPrintable(theme + QStringLiteral(" single"))) << theme << false;
        QTest::newRow(qPrintable(theme + QStringLiteral(" bulk"))) << theme << true;
    }
}

void TestTheme::gridSelectionStaysSubtleAfterRepainting() {
    QFETCH(QString, theme);
    QFETCH(bool, bulk);
    auto& manager = ThemeManager::shared();
    manager.setThemeName(theme == QStringLiteral("light") ? QStringLiteral(":hackerman") : theme);
    manager.setForcedPalette(theme == QStringLiteral("light") ? std::optional(false)
                                                              : std::nullopt);
    manager.apply(); // The real application palette, style and application-wide sheet.
    const Palette palette = manager.palette();
    QStandardItemModel model(12, 3);
    for (int row = 0; row < model.rowCount(); ++row) {
        model.setData(model.index(row, 0), QStringLiteral("Selected value"));
    }
    ResultGrid grid;
    grid.setModel(&model);
    grid.applyTheme(); // Includes the grid's own stylesheet, just like a real tab.
    grid.resize(640, 430);
    grid.setColumnWidth(0, 220);
    grid.show();
    grid.activateWindow();
    grid.setFocus();
    grid.setCurrentIndex(model.index(0, 0));
    if (bulk) {
        grid.selectAll();
    }
    QApplication::processEvents();
    const QPoint sample = grid.visualRect(model.index(0, 0)).topRight() + QPoint(-12, 8);
    QColor first;
    for (int pass = 0; pass < 12; ++pass) {
        if (pass == 3) {
            QTest::mouseMove(grid.viewport(), sample);
        } else if (pass == 6) {
            grid.clearFocus();
        }
        grid.viewport()->repaint();
        const QImage image = grid.viewport()->grab().toImage();
        const qreal scale = image.devicePixelRatio();
        const QColor selected =
            image.pixelColor(qRound(sample.x() * scale), qRound(sample.y() * scale));
        // A selected background stays near the canvas, not the full bright accent.
        const auto distance = [](const QColor& a, const QColor& b) {
            return qMax(qAbs(a.red() - b.red()),
                        qMax(qAbs(a.green() - b.green()), qAbs(a.blue() - b.blue())));
        };
        QVERIFY2(distance(selected, palette.background) < 90,
                 qPrintable(QStringLiteral("selection became %1 on %2, repaint %3")
                                .arg(selected.name(), palette.background.name())
                                .arg(pass)));
        QVERIFY(distance(selected, palette.background) > 10);
        if (bulk) {
            const QPoint alternate = grid.visualRect(model.index(1, 0)).topRight() + QPoint(-12, 8);
            const QColor alternateColour =
                image.pixelColor(qRound(alternate.x() * scale), qRound(alternate.y() * scale));
            QVERIFY(alternateColour != selected);
            QVERIFY(distance(alternateColour, palette.background) < 90);
        }
        if (pass == 0) {
            first = selected;
        } else {
            QCOMPARE(selected, first);
        }
    }
    manager.setForcedPalette(std::nullopt);
}

void TestTheme::sidebarEmptyStateFollowsThemeChangesWithoutLabelBlocks() {
    auto& manager = ThemeManager::shared();
    manager.setForcedPalette(std::nullopt);
    manager.setThemeName(QStringLiteral(":osaka-jade"));
    bazashi::app::CommandRegistry commands;
    Sidebar sidebar(commands);
    sidebar.setHasConnections(false);
    sidebar.resize(260, 600);
    sidebar.show();
    auto* empty = sidebar.findChild<EmptyState*>();
    QVERIFY(empty);

    for (const bool dark : {true, false}) {
        manager.setForcedPalette(dark);
        QApplication::processEvents();
        const Palette palette = manager.palette();
        const QImage pixels = sidebar.grab().toImage();
        const qreal scale = pixels.devicePixelRatio();
        const auto pixelAt = [&](QPoint point) {
            return pixels.pixelColor(qRound(point.x() * scale), qRound(point.y() * scale)).rgba();
        };
        QCOMPARE(pixelAt(QPoint(10, sidebar.height() - 10)), palette.surface.rgba());
        int labels = 0;
        for (QLabel* label : empty->findChildren<QLabel*>()) {
            if (!label->isVisible() || label->text().isEmpty()) {
                continue;
            }
            ++labels;
            const QColor text = label->text() == QStringLiteral("No connections")
                                    ? palette.foreground
                                    : palette.muted;
            QCOMPARE(label->palette().color(QPalette::WindowText).rgba(), text.rgba());
            // Sample blank corners inside each label, where the old local
            // stylesheet painted rectangles from the previous theme.
            QCOMPARE(pixelAt(label->mapTo(&sidebar, QPoint(1, 1))), palette.surface.rgba());
            QCOMPARE(pixelAt(label->mapTo(&sidebar, QPoint(label->width() - 2, 1))),
                     palette.surface.rgba());
            QVERIFY(label->alignment().testFlag(Qt::AlignLeft));
        }
        QCOMPARE(labels, 2);
    }
    manager.setForcedPalette(std::nullopt);
    manager.setThemeName({});
}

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

void TestTheme::onlyAShortRegularFileIsATheme() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Palette palette = ThemeManager::builtInDark();

    // Without the check this hangs: a pipe with no writer never opens.
    const QString pipe = dir.filePath(QStringLiteral("pipe.toml"));
    QCOMPARE(::mkfifo(QFile::encodeName(pipe).constData(), 0600), 0);
    QVERIFY(!ThemeManager::parseOmarchyColors(pipe, palette));

    const QByteArray good = "background = \"#101010\"\nforeground = \"#eeeeee\"\n";
    const auto parses = [&](const QByteArray& extra) {
        const QString path = dir.filePath(QStringLiteral("colors.toml"));
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(good + extra) > 0 && file.flush() &&
               ThemeManager::parseOmarchyColors(path, palette);
    };
    QVERIFY(parses("# a comment\n"));
    QVERIFY(!parses("# " + QByteArray(8192, 'x')));
    QVERIFY(!parses(QByteArray("# a comment\n").repeated(40000)));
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

void TestTheme::themeDirectoryHonoursStateAndLegacyConfigHomes() {
    bazashi::test::IsolatedHome home;
    const QString suffix = QStringLiteral("/omarchy/current/theme");
    const QString current = qEnvironmentVariable("XDG_STATE_HOME") + suffix;
    const QString legacy = qEnvironmentVariable("XDG_CONFIG_HOME") + suffix;
    QCOMPARE(ThemeManager::omarchyThemeDirectory(), current);
    QVERIFY(QDir().mkpath(legacy));
    QCOMPARE(ThemeManager::omarchyThemeDirectory(), legacy);
    QVERIFY(QDir().mkpath(current));
    QCOMPARE(ThemeManager::omarchyThemeDirectory(), current);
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

void TestTheme::switchingTheOmarchyThemeReThemesARunningApplication_data() {
    QTest::addColumn<QString>("homeVariable");
    QTest::newRow("current-state") << QStringLiteral("XDG_STATE_HOME");
    QTest::newRow("legacy-config") << QStringLiteral("XDG_CONFIG_HOME");
}

void TestTheme::switchingTheOmarchyThemeReThemesARunningApplication() {
    bazashi::test::IsolatedHome home;
    QFETCH(QString, homeVariable);
    const QString expected = qEnvironmentVariable(homeVariable.toUtf8().constData()) +
                             QStringLiteral("/omarchy/current/theme");
    QVERIFY(QDir().mkpath(expected));
    // How Omarchy actually switches theme: current/theme is a symlink and the
    // switch re-points it. That changes the *parent* directory, not the theme
    // directory itself, so watching only the theme directory sees nothing.
    const QString directory = ThemeManager::omarchyThemeDirectory();
    QCOMPARE(directory, expected);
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

void TestTheme::shippedThemesWorkWithNoOmarchyInstalled() {
    // Most Linux desktops are not Omarchy. On one of them availableThemes() is
    // empty, and before these existed the whole theme preference amounted to
    // "dark or light" -- so the palettes that ship with the application must
    // resolve with nothing whatsoever on disk.
    const QList<ThemeManager::ThemeChoice> shipped = ThemeManager::builtInThemes();
    QVERIFY2(shipped.size() >= 20, "Omarchy's stock themes ship with the application");

    for (const ThemeManager::ThemeChoice& choice : shipped) {
        QVERIFY2(choice.name.startsWith(QLatin1Char(':')),
                 "a shipped name must not be able to collide with a theme directory");
        QVERIFY(!choice.label.isEmpty());
        QVERIFY2(choice.directory.isEmpty(), "a shipped palette reads no files");

        const std::optional<Palette> palette = ThemeManager::builtInPalette(choice.name);
        QVERIFY2(palette.has_value(), qPrintable(choice.name));

        // Every colour set, and the surfaces derived. A palette with a default
        // QColor in it renders as black on black rather than as an obvious
        // mistake.
        QVERIFY(palette->background.isValid());
        QVERIFY(palette->foreground.isValid());
        QVERIFY(palette->accent.isValid());
        QVERIFY(palette->surface.isValid());
        QVERIFY(palette->muted.isValid());
        QVERIFY(palette->border.isValid());

        // Readable: the thing that makes a theme usable rather than pretty.
        const int contrast =
            qAbs(palette->foreground.lightness() - palette->background.lightness());
        QVERIFY2(contrast > 80,
                 qPrintable(QStringLiteral("%1 has only %2 lightness between text and background")
                                .arg(choice.name)
                                .arg(contrast)));
    }

    // And an unknown name is not one of them, so a typo falls through to the
    // desktop's theme rather than silently picking a palette.
    QVERIFY(!ThemeManager::builtInPalette(QStringLiteral("nord")).has_value());
    QVERIFY(!ThemeManager::builtInPalette(QString()).has_value());
}

void TestTheme::everyStyleSheetPlaceholderIsFilledIn() {
    // A stylesheet is not compiled, and Qt does not complain about a rule it
    // cannot parse: it silently drops the property and paints the widget from
    // the default palette. One leftover %N in a background colour is how a SQL
    // editor ends up white on a dark theme, with nothing in the build or the
    // test output to say so.
    const QString sheet = ThemeManager::shared().styleSheet();
    QVERIFY(!sheet.isEmpty());

    static const QRegularExpression marker(QStringLiteral("\\$\\{"));
    const QRegularExpressionMatch found = marker.match(sheet);
    QVERIFY2(!found.hasMatch(),
             qPrintable(
                 QStringLiteral("%1 was never substituted, near: %2")
                     .arg(found.captured(0), sheet.mid(qMax(0, found.capturedStart() - 80), 160))));
}

void TestTheme::theStyleSheetParses() {
    // Qt does not reject a bad stylesheet loudly: it writes one line to stderr
    // and then applies *nothing*, so every widget falls back to the platform
    // palette. On a dark theme that shows up as a white SQL editor in the
    // middle of a green window, with a green build and a green test run.
    //
    // So the warning is the assertion. Nothing else in the API reports it.
    static QStringList complaints;
    complaints.clear();
    QtMessageHandler previous =
        qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& text) {
            if (type == QtWarningMsg &&
                text.contains(QStringLiteral("stylesheet"), Qt::CaseInsensitive)) {
                complaints.append(text);
            }
        });

    for (const ThemeManager::ThemeChoice& choice : ThemeManager::builtInThemes()) {
        QWidget host;
        host.setStyleSheet(ThemeManager::shared().styleSheet());
        // Realised, because Qt parses lazily: an unpolished widget never asks.
        auto* editor = new QPlainTextEdit(&host);
        auto* button = new QPushButton(QStringLiteral("x"), &host);
        auto* combo = new QComboBox(&host);
        auto* tree = new QTreeWidget(&host);
        host.ensurePolished();
        editor->ensurePolished();
        button->ensurePolished();
        combo->ensurePolished();
        tree->ensurePolished();
        static_cast<void>(choice);
    }

    qInstallMessageHandler(previous);
    QVERIFY2(complaints.isEmpty(), qPrintable(complaints.join(QLatin1Char('\n'))));
}

void TestTheme::theEditorIsNotWhiteOnADarkTheme() {
    // The bug this exists for: a stylesheet that parses, a build with no
    // warnings, a green test run -- and a SQL editor painted white in the
    // middle of a dark green window, because a chain of QString::arg calls
    // shifted every value after a placeholder number that had stopped being
    // used, and the editor's background became the colour meant for text on
    // the accent.
    //
    // Set on qApp, not on a parent widget. An earlier version of this test set
    // it on the parent, the editor came out dark, and the test passed for
    // several commits while the application was visibly broken -- the
    // application sets it on qApp, so that is the only path worth asserting.
    const QString previous = qApp->styleSheet();

    int dark = 0;
    for (const ThemeManager::ThemeChoice& choice : ThemeManager::builtInThemes()) {
        const std::optional<Palette> palette = ThemeManager::builtInPalette(choice.name);
        QVERIFY(palette.has_value());
        // Omarchy ships light themes too, and white is right on those.
        if (!palette->isDark) {
            continue;
        }
        ++dark;

        qApp->setStyleSheet(ThemeManager::styleSheetFor(*palette));

        QWidget host;
        auto* editor = new SqlEditor(&host);
        editor->setGeometry(0, 0, 240, 80);
        host.resize(240, 80);
        host.ensurePolished();
        editor->ensurePolished();

        QImage shot(240, 80, QImage::Format_ARGB32);
        shot.fill(Qt::magenta);
        editor->render(&shot);

        // Past the gutter and below the first line, so neither the line
        // numbers nor the current-line highlight is being sampled.
        const QColor sampled = shot.pixelColor(180, 60);
        QVERIFY2(sampled.lightness() < 110,
                 qPrintable(QStringLiteral("%1: the editor rendered %2 (lightness %3)")
                                .arg(choice.name, sampled.name())
                                .arg(sampled.lightness())));
    }
    QVERIFY2(dark >= 15, qPrintable(QStringLiteral("only %1 dark themes were checked").arg(dark)));

    qApp->setStyleSheet(previous);
}

void TestTheme::theEditorKeepsItsMonospaceFontUnderTheApplicationSheet() {
    const RestoreApplicationSheet restore;
    const QString family = Typography::shared().monoFamily;
    QVERIFY(QFontDatabase::families().contains(family, Qt::CaseInsensitive));
    const QString resolvedFamily = QFontInfo(QFont(family)).family();

    // Exercise both an editor that already exists when the application is
    // re-themed and one created while the application sheet is active.
    SqlEditor existing;
    existing.ensurePolished();
    QList<Palette> palettes{ThemeManager::builtInLight()};
    for (const QString& name :
         {QStringLiteral(":osaka-jade"), QStringLiteral(":hackerman"), QStringLiteral(":white")}) {
        const std::optional<Palette> palette = ThemeManager::builtInPalette(name);
        QVERIFY2(palette.has_value(), qPrintable(name));
        palettes.append(*palette);
    }
    for (const Palette& palette : palettes) {
        qApp->setStyleSheet(ThemeManager::styleSheetFor(palette));
        SqlEditor fresh;
        fresh.ensurePolished();
        for (const SqlEditor* editor : {&existing, &fresh}) {
            QCOMPARE(QFontInfo(editor->font()).family(), resolvedFamily);
            QCOMPARE(QFontInfo(editor->document()->defaultFont()).family(), resolvedFamily);
            QCOMPARE(editor->fontMetrics().horizontalAdvance(QLatin1Char('i')),
                     editor->fontMetrics().horizontalAdvance(QLatin1Char('W')));
        }
    }
}

void TestTheme::editorMetricsFollowThemeFontSizeChanges() {
    const RestoreApplicationSheet restore;
    qApp->setStyleSheet(ThemeManager::styleSheetFor(ThemeManager::builtInDark(), 9));
    SqlEditor editor;
    editor.resize(500, 240);
    editor.show();
    auto* gutter = editor.findChild<QWidget*>(QStringLiteral("lineNumberArea"));
    QVERIFY(gutter != nullptr);
    const qreal smallTab = editor.tabStopDistance();
    const int smallGutter = gutter->width();
    const int smallViewportLeft = editor.viewport()->geometry().left();
    QCOMPARE(QFontInfo(editor.font()).pointSize(), 9);
    QCOMPARE(smallTab, editor.fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
    QCOMPARE(smallGutter, editor.lineNumberAreaWidth());

    // No explicit applyTheme() or resize: Qt's font/style change notification
    // must keep an already-open console's tabs and line numbers aligned.
    qApp->setStyleSheet(ThemeManager::styleSheetFor(ThemeManager::builtInLight(), 18));
    QCOMPARE(QFontInfo(editor.font()).pointSize(), 18);
    QCOMPARE(editor.tabStopDistance(),
             editor.fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
    QVERIFY(editor.tabStopDistance() > smallTab);
    QCOMPARE(gutter->width(), editor.lineNumberAreaWidth());
    QVERIFY(gutter->width() > smallGutter);
    QCOMPARE(editor.viewport()->geometry().left() - smallViewportLeft,
             gutter->width() - smallGutter);
}

void TestTheme::editorMetricsFollowDirectFontChanges() {
    const RestoreApplicationSheet restore;
    qApp->setStyleSheet(QString());
    SqlEditor editor;
    editor.resize(500, 240);
    editor.show();
    auto* gutter = editor.findChild<QWidget*>(QStringLiteral("lineNumberArea"));
    QVERIFY(gutter != nullptr);
    const qreal initialTab = editor.tabStopDistance();
    const int initialGutter = gutter->width();
    const int initialViewportLeft = editor.viewport()->geometry().left();

    QFont enlarged = editor.font();
    enlarged.setPointSize(QFontInfo(enlarged).pointSize() + 8);
    editor.setFont(enlarged);
    QCOMPARE(editor.tabStopDistance(),
             editor.fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
    QVERIFY(editor.tabStopDistance() > initialTab);
    QCOMPARE(gutter->width(), editor.lineNumberAreaWidth());
    QVERIFY(gutter->width() > initialGutter);
    QCOMPARE(editor.viewport()->geometry().left() - initialViewportLeft,
             gutter->width() - initialGutter);
}

void TestTheme::aShippedPaletteMatchesTheThemeItIsNamedAfter_data() {
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("fixture");
    QTest::newRow("osaka jade") << QStringLiteral(":osaka-jade") << QStringLiteral("osaka-jade");
    QTest::newRow("hackerman") << QStringLiteral(":hackerman") << QStringLiteral("hackerman");
}

void TestTheme::aShippedPaletteMatchesTheThemeItIsNamedAfter() {
    // A shipped palette called Osaka Jade that is a shade off the theme of the
    // same name is worse than not shipping one: the user picks it expecting
    // what their desktop looks like and gets something almost right.
    QFETCH(QString, name);
    QFETCH(QString, fixture);

    const QString path = QStringLiteral(BAZASHI_FIXTURE_DIR "/themes/%1/colors.toml").arg(fixture);
    if (!QFileInfo::exists(path)) {
        QSKIP(qPrintable(QStringLiteral("no vendored fixture at %1").arg(path)));
    }

    Palette reference;
    QVERIFY(ThemeManager::parseOmarchyColors(path, reference));

    const std::optional<Palette> shipped = ThemeManager::builtInPalette(name);
    QVERIFY(shipped.has_value());

    QCOMPARE(shipped->background.name(), reference.background.name());
    QCOMPARE(shipped->foreground.name(), reference.foreground.name());
    QCOMPARE(shipped->accent.name(), reference.accent.name());
}

void TestTheme::aTickedRowInAListShowsATickNotACross() {
    // Reported as "this checkbox and x and tick is confusing": in the database
    // picker a ticked row drew a tick and an unticked one drew a crossed box.
    //
    // Two things caused it, and both are pinned here.
    //
    // First, an item view does not draw PE_IndicatorCheckBox; it draws
    // PE_IndicatorItemViewItemCheck. AppStyle handled only the former, so
    // every real QCheckBox got our mark and every list row got the platform's.
    //
    // Second -- and this is what made the mark wrong rather than merely
    // different -- the stylesheet carried a `QTreeView::indicator` rule.  Any
    // ::indicator rule hands the whole indicator to QStyleSheetStyle, which
    // then draws its own for any state the rules do not cover.
    //
    // There is no screenshot here: an offscreen QTreeWidget lays out its rows
    // but never paints an item-view indicator at all, so a rendered comparison
    // shows two identical images and passes whatever the style does. That was
    // the first version of this test, and it passed with the bug present.
    AppStyle style;

    const auto draw = [&style](QStyle::State state) {
        QImage image(20, 20, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QStyleOptionViewItem option;
        option.rect = QRect(0, 0, 20, 20);
        option.state = state;
        QPainter painter(&image);
        style.drawPrimitive(QStyle::PE_IndicatorItemViewItemCheck, &option, &painter, nullptr);
        painter.end();
        return image;
    };

    const auto inkPixels = [](const QImage& image) {
        int count = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                count += qAlpha(image.pixel(x, y)) > 60 ? 1 : 0;
            }
        }
        return count;
    };

    const QImage off = draw(QStyle::State_Enabled);
    const QImage on = draw(QStyle::State_Enabled | QStyle::State_On);

    QVERIFY2(inkPixels(off) > 0, "an unticked box must still be visible");
    QVERIFY2(inkPixels(on) > inkPixels(off) * 3,
             qPrintable(QStringLiteral("ticked drew %1 pixels, unticked %2 — the two states are "
                                       "not distinguishable")
                            .arg(inkPixels(on))
                            .arg(inkPixels(off))));

    // Filled with the theme's accent, not with whatever the platform reaches
    // for. This is the assertion that fails if the primitive goes back to
    // being delegated.
    const QRgb accent = ThemeManager::shared().palette().accent.rgb() | 0xFF000000U;
    int accentPixels = 0;
    for (int y = 0; y < on.height(); ++y) {
        for (int x = 0; x < on.width(); ++x) {
            accentPixels +=
                (qAlpha(on.pixel(x, y)) > 60 && (on.pixel(x, y) | 0xFF000000U) == accent) ? 1 : 0;
        }
    }
    QVERIFY2(accentPixels > 40, "a ticked row should be a box filled with the accent");

    // An unticked box is empty. A cross has ink through the middle; a tick
    // does not.
    QVERIFY2(qAlpha(off.pixel(off.width() / 2, off.height() / 2)) < 60,
             "an unticked box must be empty, not crossed through");

    // And the stylesheet must not claim the indicator back. One ::indicator
    // rule for an item view is enough to hand the drawing to QStyleSheetStyle
    // again, which is where the wrong mark came from.
    const QString sheet = ThemeManager::shared().styleSheet();
    for (const QString& selector : {QStringLiteral("QTreeView::indicator"),
                                    QStringLiteral("QTableView::indicator"),
                                    QStringLiteral("QListView::indicator")}) {
        QVERIFY2(!sheet.contains(selector),
                 qPrintable(QStringLiteral("%1 takes the mark away from AppStyle").arg(selector)));
    }
}

namespace {

/// The directory holding the copies of Omarchy's theme files.
QString vendoredThemes() {
    return QStringLiteral(BAZASHI_SOURCE_DIR "/src/ui/resources/themes");
}

QStringList vendoredThemeNames() {
    return QDir(vendoredThemes()).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
}

/// The raw `key = "value"` pairs of a colours file, read independently of the
/// parser under test so that the two cannot share a mistake.
QHash<QString, QString> rawKeys(const QString& path) {
    QHash<QString, QString> keys;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return keys;
    }
    static const QRegularExpression line(QStringLiteral(R"RX(^([a-z_0-9]+) = "([^"]*)"$)RX"));
    for (const QByteArray& raw : file.readAll().split('\n')) {
        const QRegularExpressionMatch match = line.match(QString::fromUtf8(raw));
        if (match.hasMatch()) {
            keys.insert(match.captured(1), match.captured(2).toLower());
        }
    }
    return keys;
}

QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

void TestTheme::everyOmarchyThemeInTheSourceTreeShips() {
    // A theme copied into the tree but missing from the resource list in
    // src/ui/CMakeLists.txt would be a file nobody ever sees.
    QStringList shipped;
    for (const ThemeManager::ThemeChoice& choice : ThemeManager::builtInThemes()) {
        shipped.append(choice.name.mid(1));
    }
    const QStringList vendored = vendoredThemeNames();
    QVERIFY2(vendored.size() >= 20, qPrintable(vendored.join(QLatin1Char(' '))));
    QCOMPARE(shipped, vendored);
}

void TestTheme::everyBundledThemeIsOmarchysOwnFile_data() {
    QTest::addColumn<QString>("name");
    for (const QString& name : vendoredThemeNames()) {
        QTest::newRow(qPrintable(name)) << name;
    }
}

void TestTheme::everyBundledThemeIsOmarchysOwnFile() {
    // The point of bundling the files is that they are Omarchy's, so this
    // checks the two things that could make them not be: a resource that is
    // not the vendored file, and a parser that reads a key differently from
    // the way Omarchy does. The mapping is the one Omarchy documents in
    // docs/theming.md: selection_background is `selection`,
    // selection_foreground is `bright_foreground`, `muted` is ANSI color8.
    QFETCH(QString, name);
    const QString source =
        vendoredThemes() + QLatin1Char('/') + name + QStringLiteral("/colors.toml");
    const QByteArray original = readAll(source);
    QVERIFY(!original.isEmpty());
    QCOMPARE(readAll(ThemeManager::bundledThemePath(name)), original);

    const std::optional<Palette> palette = ThemeManager::builtInPalette(QLatin1Char(':') + name);
    QVERIFY(palette.has_value());

    const QHash<QString, QString> keys = rawKeys(source);
    QStringList failures;
    const auto expect = [&keys, &failures](const QColor& actual, const char* key) {
        const QString wanted = keys.value(QString::fromLatin1(key));
        if (wanted.isEmpty()) {
            failures.append(QStringLiteral("%1 is missing from the file").arg(QLatin1String(key)));
        } else if (actual.name() != wanted) {
            failures.append(
                QStringLiteral("%1: %2, not %3").arg(QLatin1String(key), actual.name(), wanted));
        }
    };
    expect(palette->background, "background");
    expect(palette->foreground, "foreground");
    expect(palette->accent, "accent");
    expect(palette->selectionBackground, "selection");
    expect(palette->selectionForeground, "bright_foreground");
    expect(palette->error, "red");
    expect(palette->success, "green");
    expect(palette->string, "green");
    expect(palette->warning, "yellow");
    expect(palette->number, "yellow");
    expect(palette->keyword, "blue");
    expect(palette->function, "cyan");
    expect(palette->operatorColor, "magenta");
    expect(palette->comment, "muted");
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QStringLiteral("; "))));

    QVERIFY(keys.contains(QStringLiteral("mode")));
    QCOMPARE(palette->isDark, keys.value(QStringLiteral("mode")) != QStringLiteral("light"));
}

void TestTheme::theModeKeyDecidesLightOrDark() {
    // Omarchy's order: the `mode` key wins over what the background looks
    // like. A light theme with a dark-ish background is still light.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/colors.toml");
    QVERIFY(writeFile(path,
                      "mode = \"light\"\n"
                      "background = \"#303030\"\n"
                      "foreground = \"#f0f0f0\"\n"));
    Palette palette;
    QVERIFY(ThemeManager::parseOmarchyColors(path, palette));
    QVERIFY2(!palette.isDark, "mode = \"light\" must make the theme light");

    // A light.mode file beside an older file without the key does the same.
    QVERIFY(writeFile(path, "background = \"#303030\"\nforeground = \"#f0f0f0\"\n"));
    QVERIFY(ThemeManager::parseOmarchyColors(path, palette));
    QVERIFY(palette.isDark);
    QVERIFY(writeFile(dir.path() + QStringLiteral("/light.mode"), QByteArray()));
    QVERIFY(ThemeManager::parseOmarchyColors(path, palette));
    QVERIFY(!palette.isDark);
}

void TestTheme::anOlderThemeIsResolvedTheWayOmarchyResolvesIt() {
    // Before Omarchy 4 a theme was ANSI slots. Omarchy still reads those, with
    // its own fallbacks: no `accent` means color4, no selection colours means
    // color8 behind bright_foreground (color15).
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/colors.toml");
    QVERIFY(writeFile(path,
                      "background = \"#101010\"\n"
                      "foreground = \"#d0d0d0\"\n"
                      "color1 = \"#aa0000\"\n"
                      "color4 = \"#0000aa\"\n"
                      "color8 = \"#555555\"\n"
                      "color15 = \"#ffffff\"\n"));
    Palette palette;
    QVERIFY(ThemeManager::parseOmarchyColors(path, palette));
    QCOMPARE(palette.accent.name(), QStringLiteral("#0000aa"));
    QCOMPARE(palette.keyword.name(), QStringLiteral("#0000aa"));
    QCOMPARE(palette.error.name(), QStringLiteral("#aa0000"));
    QCOMPARE(palette.selectionBackground.name(), QStringLiteral("#555555"));
    QCOMPARE(palette.selectionForeground.name(), QStringLiteral("#ffffff"));
    QCOMPARE(palette.comment.name(), QStringLiteral("#555555"));
}

void TestTheme::withNoOmarchyThemeTheFallbackIsOmarchysDefault() {
    // On Ubuntu there is no Omarchy theme on disk, and following the system
    // theme used to mean a generic blue palette of our own. It has to mean
    // what a fresh Omarchy install looks like: Tokyo Night.
    bazashi::test::IsolatedHome home;
    QVERIFY(!QFileInfo::exists(ThemeManager::omarchyThemeDirectory()));

    QCOMPARE(ThemeManager::defaultThemeName(), QStringLiteral(":tokyo-night"));
    const std::optional<Palette> expected =
        ThemeManager::builtInPalette(ThemeManager::defaultThemeName());
    QVERIFY(expected.has_value());

    ThemeManager& manager = ThemeManager::shared();
    manager.setForcedPalette(std::nullopt);
    manager.setThemeName({});
    manager.reload();
    QVERIFY(!manager.usingSystemTheme());
    QCOMPARE(manager.palette().background.name(), QStringLiteral("#1a1b26"));
    QCOMPARE(manager.palette().background, expected->background);
    QCOMPARE(manager.palette().foreground, expected->foreground);
    QCOMPARE(manager.palette().accent, expected->accent);
    QCOMPARE(manager.palette().keyword, expected->keyword);

    // A pinned theme that is not installed falls through to the same place.
    manager.setThemeName(QStringLiteral("not-installed-here"));
    QCOMPARE(manager.palette().background, expected->background);
    manager.setThemeName({});

    // "Always dark" is still the application's own dark palette.
    manager.setForcedPalette(true);
    QCOMPARE(manager.palette().background, ThemeManager::builtInDark().background);
    manager.setForcedPalette(std::nullopt);
}

void TestTheme::theOldSettingNamesStillLoadTheirTheme_data() {
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("background");
    QTest::addColumn<QString>("foreground");
    QTest::addColumn<QString>("accent");
    // The colours the hand-typed palettes these names used to mean had.
    QTest::newRow("osaka jade") << QStringLiteral(":osaka-jade") << QStringLiteral("#111c18")
                                << QStringLiteral("#c1c497") << QStringLiteral("#509475");
    QTest::newRow("hackerman") << QStringLiteral(":hackerman") << QStringLiteral("#0b0c16")
                               << QStringLiteral("#ddf7ff") << QStringLiteral("#82fb9c");
}

void TestTheme::theOldSettingNamesStillLoadTheirTheme() {
    // A workspace that stored one of these must open in the same theme. If a
    // name stopped resolving, the manager would quietly fall through to the
    // default theme and the user's choice would be gone.
    QFETCH(QString, name);
    QFETCH(QString, background);
    QFETCH(QString, foreground);
    QFETCH(QString, accent);
    bazashi::test::IsolatedHome home;

    const std::optional<Palette> bundled = ThemeManager::builtInPalette(name);
    QVERIFY(bundled.has_value());

    ThemeManager& manager = ThemeManager::shared();
    manager.setForcedPalette(std::nullopt);
    manager.setThemeName({});
    manager.setThemeName(name);
    QCOMPARE(manager.palette().background.name(), background);
    QCOMPARE(manager.palette().foreground.name(), foreground);
    QCOMPARE(manager.palette().accent.name(), accent);
    QCOMPARE(manager.palette().selectionBackground, bundled->selectionBackground);
    QCOMPARE(manager.palette().comment, bundled->comment);
    QVERIFY(manager.palette().background !=
            ThemeManager::builtInPalette(ThemeManager::defaultThemeName())->background);
    manager.setThemeName({});
}

void TestTheme::themeNamesAreTheOnesOmarchyShows() {
    // omarchy-theme-list's own spelling, so the picker here and Omarchy's
    // agree on what a theme is called.
    QCOMPARE(ThemeManager::displayName(QStringLiteral("tokyo-night")),
             QStringLiteral("Tokyo Night"));
    QCOMPARE(ThemeManager::displayName(QStringLiteral("catppuccin-latte")),
             QStringLiteral("Catppuccin Latte"));
    QCOMPARE(ThemeManager::displayName(QStringLiteral("retro-82")), QStringLiteral("Retro 82"));
    QCOMPARE(ThemeManager::displayName(QStringLiteral("nord")), QStringLiteral("Nord"));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestTheme testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_theme.moc"
