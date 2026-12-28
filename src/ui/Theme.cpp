// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Theme.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QHash>
#include <QIcon>
#include <QMap>
#include <QPalette>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QResource>
#include <QTimer>

#include <algorithm>
#include <initializer_list>
#include <memory>

#include "ui/AppStyle.h"
#include "ui/StyleAssets.h"

namespace bazashi::ui {
namespace {

/// Nudges a colour towards or away from black, for surfaces derived from the
/// background. Deriving them keeps a theme's own contrast relationships instead
/// of imposing ours on top of it.
QColor shift(const QColor& base, int amount, bool isDark) {
    return isDark ? base.lighter(100 + amount) : base.darker(100 + amount);
}

/// Blends towards the foreground, for muted text that still belongs to the
/// theme rather than being a fixed grey.
QColor blend(const QColor& from, const QColor& to, float ratio) {
    // float throughout: QColor's F accessors are float, and round-tripping
    // through double only adds conversions.
    const float inverse = 1.0F - ratio;
    return QColor::fromRgbF((from.redF() * inverse) + (to.redF() * ratio),
                            (from.greenF() * inverse) + (to.greenF() * ratio),
                            (from.blueF() * inverse) + (to.blueF() * ratio));
}

void deriveSurfaces(Palette& palette) {
    palette.surface = shift(palette.background, 8, palette.isDark);
    palette.surfaceAlt = shift(palette.background, 4, palette.isDark);
    palette.border = shift(palette.background, 22, palette.isDark);
    palette.muted = blend(palette.background, palette.foreground, 0.55F);
}

/// Fills ${name} placeholders in a stylesheet.
///
/// Named rather than QString::arg's %1, %2, ... on purpose. Chained arg calls
/// assign to the lowest-numbered markers *present in the text*, so deleting
/// the last use of one number silently shifts every later value up by one --
/// which is how the SQL editor came to be painted with the colour meant for
/// text on the accent. A name cannot slide.
QString substituteTokens(QString text, const QList<QPair<QString, QString>>& tokens) {
    for (const auto& [name, value] : tokens) {
        text.replace(QStringLiteral("${") + name + QLatin1Char('}'), value);
    }
    return text;
}

std::unique_ptr<ThemeManager>& managerStorage() {
    static std::unique_ptr<ThemeManager> storage;
    return storage;
}

} // namespace

QColor Palette::developmentAccent() {
    return {0x5E, 0x9C, 0x6E};
}

QColor Palette::stagingAccent() {
    return {0xD8, 0x9E, 0x2B};
}

QColor Palette::productionAccent() {
    // Fixed, not taken from the theme. A production connection has to be
    // unmistakable, and a theme whose red happens to be muted would quietly
    // remove the warning that matters most.
    return {0xD0, 0x3A, 0x3A};
}

QColor Palette::environmentAccent(db::Environment environment) {
    switch (environment) {
    case db::Environment::Development:
        return developmentAccent();
    case db::Environment::Staging:
        return stagingAccent();
    case db::Environment::Production:
        return productionAccent();
    }
    return developmentAccent();
}

Palette ThemeManager::builtInDark() {
    Palette palette;
    palette.isDark = true;
    palette.background = QColor(0x14, 0x16, 0x1A);
    palette.foreground = QColor(0xD6, 0xDA, 0xE0);
    palette.accent = QColor(0x62, 0xA0, 0xEA);
    palette.selectionBackground = QColor(0x2C, 0x44, 0x64);
    palette.selectionForeground = QColor(0xEE, 0xF2, 0xF7);
    palette.error = QColor(0xE0, 0x6C, 0x75);
    palette.warning = QColor(0xE5, 0xC0, 0x7B);
    palette.success = QColor(0x98, 0xC3, 0x79);
    palette.keyword = QColor(0x81, 0xA2, 0xE0);
    palette.string = QColor(0x98, 0xC3, 0x79);
    palette.number = QColor(0xD1, 0x9A, 0x66);
    palette.comment = QColor(0x6B, 0x74, 0x84);
    palette.function = QColor(0x56, 0xB6, 0xC2);
    palette.operatorColor = QColor(0xC6, 0x78, 0xDD);
    deriveSurfaces(palette);
    return palette;
}

Palette ThemeManager::builtInLight() {
    Palette palette;
    palette.isDark = false;
    palette.background = QColor(0xFC, 0xFC, 0xFA);
    palette.foreground = QColor(0x25, 0x2A, 0x31);
    palette.accent = QColor(0x1E, 0x66, 0xC4);
    palette.selectionBackground = QColor(0xCB, 0xDD, 0xF6);
    palette.selectionForeground = QColor(0x14, 0x1A, 0x22);
    palette.error = QColor(0xB3, 0x2A, 0x2A);
    palette.warning = QColor(0x9A, 0x6B, 0x00);
    palette.success = QColor(0x2F, 0x7A, 0x2F);
    palette.keyword = QColor(0x1E, 0x66, 0xC4);
    palette.string = QColor(0x2F, 0x7A, 0x2F);
    palette.number = QColor(0xA1, 0x5C, 0x00);
    palette.comment = QColor(0x84, 0x8B, 0x96);
    palette.function = QColor(0x0F, 0x74, 0x80);
    palette.operatorColor = QColor(0x8A, 0x3F, 0xA0);
    deriveSurfaces(palette);
    return palette;
}

QString ThemeManager::bundledThemePath(const QString& directoryName) {
    return QStringLiteral(":/bazashi/themes/") + directoryName + QStringLiteral("/colors.toml");
}

QString ThemeManager::defaultThemeName() {
    // Omarchy's default/regions/global/theme. Omarchy seeds a new user with
    // the region's theme, and global is the region everywhere but China.
    return QStringLiteral(":tokyo-night");
}

QString ThemeManager::displayName(const QString& directoryName) {
    // omarchy-theme-list's `s/(^|-)([a-z])/\1\u\2/g; s/-/ /g`, so a theme is
    // called the same thing here as in Omarchy's own picker.
    QString label = directoryName;
    bool wordStart = true;
    for (QChar& character : label) {
        if (wordStart && character >= QLatin1Char('a') && character <= QLatin1Char('z')) {
            character = character.toUpper();
        }
        wordStart = character == QLatin1Char('-');
    }
    label.replace(QLatin1Char('-'), QLatin1Char(' '));
    return label;
}

QList<ThemeManager::ThemeChoice> ThemeManager::builtInThemes() {
    // Whatever the build compiled in, in Omarchy's own order (alphabetical,
    // as omarchy-theme-list sorts). The colon prefix keeps these out of the
    // namespace of Omarchy theme directory names, so a theme called
    // "hackerman" on disk stays reachable.
    QList<ThemeChoice> themes;
    const QStringList directories = QDir(QStringLiteral(":/bazashi/themes"))
                                        .entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& directory : directories) {
        themes.append(ThemeChoice{.name = QLatin1Char(':') + directory,
                                  .label = QObject::tr("%1 (built in)").arg(displayName(directory)),
                                  .directory = {}});
    }
    return themes;
}

std::optional<Palette> ThemeManager::builtInPalette(const QString& name) {
    if (name == QStringLiteral(":dark")) {
        return builtInDark();
    }
    if (name == QStringLiteral(":light")) {
        return builtInLight();
    }
    // Everything else is a bundled Omarchy theme, read from its own file.
    // `:osaka-jade` and `:hackerman`, the names earlier versions stored, are
    // simply two of them.
    if (name.size() < 2 || !name.startsWith(QLatin1Char(':')) || name.contains(QLatin1Char('/'))) {
        return std::nullopt;
    }
    Palette palette;
    if (!parseOmarchyColors(bundledThemePath(name.mid(1)), palette)) {
        return std::nullopt;
    }
    return palette;
}

QString ThemeManager::omarchyThemeDirectory() {
    // Current Omarchy stores generated theme state in XDG_STATE_HOME. Keep
    // the config location for installations predating that move.
    QString stateHome = qEnvironmentVariable("XDG_STATE_HOME");
    if (stateHome.isEmpty()) {
        stateHome = QDir::homePath() + QStringLiteral("/.local/state");
    }
    const QString current = stateHome + QStringLiteral("/omarchy/current/theme");
    QString configHome = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (configHome.isEmpty()) {
        configHome = QDir::homePath() + QStringLiteral("/.config");
    }
    const QString legacy = configHome + QStringLiteral("/omarchy/current/theme");
    return QFileInfo::exists(current) || !QFileInfo::exists(legacy) ? current : legacy;
}

bool ThemeManager::parseOmarchyColors(const QString& path, Palette& palette) {
    // A theme is somebody else's directory. Opening a pipe would hang the
    // window before it is shown, and a real one is a few kilobytes of short
    // lines.
    constexpr qint64 kMaxFileBytes = 256LL * 1024;
    constexpr qsizetype kMaxLineBytes = 4096;
    if (!QFileInfo(path).isFile()) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }
    const QByteArray content = file.read(kMaxFileBytes + 1);
    if (content.size() > kMaxFileBytes) {
        return false;
    }

    // The file is flat `key = "value"` and nothing else, so a short reader
    // beats a TOML dependency. The value is what sits between the quotes;
    // anything after them, an inline comment included, is ignored, as
    // omarchy-theme-color ignores it.
    static const QRegularExpression entry(
        // Custom raw-string delimiter: the pattern itself contains )" which
        // would otherwise close a plain R"( ... )".
        QStringLiteral(R"RX(^\s*([A-Za-z0-9_-]+)\s*=\s*["']([^"']*)["'])RX"));

    QHash<QString, QString> keys;
    for (const QByteArray& line : content.split('\n')) {
        if (line.size() > kMaxLineBytes) {
            return false;
        }
        const QRegularExpressionMatch match = entry.match(QString::fromUtf8(line));
        if (match.hasMatch()) {
            keys.insert(match.captured(1), match.captured(2).trimmed());
        }
    }

    // Resolution, ported from Omarchy's bin/omarchy-theme-color, which every
    // Omarchy consumer -- the templates, the terminal, Qt -- goes through. Two
    // formats reach it: Omarchy 4's named palette (`red`, `selection`,
    // `muted`, `mode`) and the ANSI `color0`..`color15` of earlier releases.
    // Only the keys read below are resolved, in Omarchy's order.
    const auto has = [&keys](const char* key) {
        return !keys.value(QString::fromLatin1(key)).isEmpty();
    };
    const auto value = [&keys](const char* key) { return keys.value(QString::fromLatin1(key)); };
    const auto fillFrom = [&](const char* key, std::initializer_list<const char*> sources) {
        if (has(key)) {
            return;
        }
        for (const char* source : sources) {
            if (has(source)) {
                keys.insert(QString::fromLatin1(key), value(source));
                return;
            }
        }
    };

    fillFrom("background", {"bg", "color0"});
    fillFrom("foreground", {"fg", "color7"});
    fillFrom("dark_foreground", {"dark_fg"});
    fillFrom("bright_foreground", {"bright_fg"});
    fillFrom("red", {"color1"});
    fillFrom("green", {"color2"});
    fillFrom("yellow", {"color3"});
    fillFrom("blue", {"color4"});
    fillFrom("magenta", {"color5", "purple"});
    fillFrom("cyan", {"color6"});
    fillFrom("bright_foreground", {"color15", "foreground"});
    fillFrom("dark_foreground", {"color8", "foreground"});
    fillFrom("muted", {"color8", "dark_foreground"});
    // color0 is overwritten with the resolved background before this runs.
    fillFrom("selection", {"selection_background", "color8", "background"});
    fillFrom("selection_background", {"selection"});
    fillFrom("selection_foreground", {"bright_foreground"});
    fillFrom("accent", {"color4", "blue"});

    const QColor background(value("background"));
    const QColor foreground(value("foreground"));
    if (!background.isValid() || !foreground.isValid()) {
        // Without these two nothing else can be derived, and half a theme looks
        // worse than the fallback.
        return false;
    }

    // Omarchy's precedence for light or dark: the `mode` key, the older
    // `theme_type`, a light.mode file beside the colours, and only then the
    // background itself -- light when its channels sum past 382.
    fillFrom("mode", {"theme_type"});
    bool light = false;
    if (has("mode")) {
        light = value("mode") == QStringLiteral("light");
    } else if (QFileInfo::exists(QFileInfo(path).absolutePath() + QStringLiteral("/light.mode"))) {
        light = true;
    } else {
        light = background.red() + background.green() + background.blue() > 382;
    }

    const auto colorOr = [&value](const char* key, const QColor& fallback) {
        const QColor color(value(key));
        return color.isValid() ? color : fallback;
    };

    palette.background = background;
    palette.foreground = foreground;
    palette.isDark = !light;

    palette.accent = colorOr("accent", palette.foreground);
    palette.selectionBackground = colorOr("selection_background", palette.accent);
    palette.selectionForeground = colorOr("selection_foreground", palette.background);

    // The ANSI slots, used the way terminal themes intend them.
    palette.error = colorOr("red", QColor(0xD0, 0x3A, 0x3A));
    palette.success = colorOr("green", palette.accent);
    palette.warning = colorOr("yellow", palette.accent);
    palette.keyword = colorOr("blue", palette.accent);
    palette.function = colorOr("cyan", palette.accent);
    palette.string = colorOr("green", palette.foreground);
    palette.number = colorOr("yellow", palette.foreground);
    palette.comment = colorOr("muted", palette.foreground);
    palette.operatorColor = colorOr("magenta", palette.foreground);

    deriveSurfaces(palette);
    return true;
}

ThemeManager::ThemeManager() {
    reload();
}

ThemeManager::~ThemeManager() = default;

ThemeManager& ThemeManager::shared() {
    std::unique_ptr<ThemeManager>& storage = managerStorage();
    if (!storage) {
        storage.reset(new ThemeManager);
        qAddPostRoutine([] { managerStorage().reset(); });
    }
    return *storage;
}

QList<ThemeManager::ThemeChoice> ThemeManager::availableThemes() {
    // Both roots: the shipped set and the user's own. A theme in the user's
    // directory with the same name as a shipped one wins, because that is
    // what overriding it means.
    QString configHome = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (configHome.isEmpty()) {
        configHome = QDir::homePath() + QStringLiteral("/.config");
    }
    QString dataHome = qEnvironmentVariable("XDG_DATA_HOME");
    if (dataHome.isEmpty()) {
        dataHome = QDir::homePath() + QStringLiteral("/.local/share");
    }

    QMap<QString, ThemeChoice> found;
    for (const QString& root : {dataHome + QStringLiteral("/omarchy/themes"),
                                configHome + QStringLiteral("/omarchy/themes")}) {
        const QDir directory(root);
        if (!directory.exists()) {
            continue;
        }
        for (const QFileInfo& entry :
             directory.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            // A directory without colours is not a theme. Listing it would let
            // the user pick something that silently falls back to the built-in
            // palette, which reads as a bug rather than as an empty theme.
            if (!QFileInfo::exists(entry.absoluteFilePath() + QStringLiteral("/colors.toml"))) {
                continue;
            }
            found.insert(entry.fileName(),
                         ThemeChoice{.name = entry.fileName(),
                                     .label = displayName(entry.fileName()),
                                     .directory = entry.absoluteFilePath()});
        }
    }
    return found.values();
}

void ThemeManager::setThemeName(const QString& name) {
    if (name == m_themeName) {
        return;
    }
    m_themeName = name;
    reload();
    apply();
    emit themeChanged();
}

void ThemeManager::setForcedPalette(std::optional<bool> forceDark) {
    if (forceDark == m_forcedDark) {
        return;
    }
    m_forcedDark = forceDark;
    reload();
    apply();
    emit themeChanged();
}

void ThemeManager::setFontPointSizeOverride(int points) {
    if (points == m_fontPointSizeOverride) {
        return;
    }
    m_fontPointSizeOverride = points;
    apply();
    emit themeChanged();
}

void ThemeManager::reload() {
    // An explicit choice wins over the system theme, and says so by not
    // reading it at all: a forced palette that still followed the file would
    // change under the user the next time they switched Omarchy theme.
    if (m_forcedDark.has_value()) {
        m_palette = *m_forcedDark ? builtInDark() : builtInLight();
        m_usingSystemTheme = false;
        m_sourcePath.clear();
        return;
    }

    // A named theme is read from its own directory rather than from the
    // `current` symlink, so switching the desktop's theme leaves the choice
    // alone -- which is the whole reason someone would pin one.
    if (!m_themeName.isEmpty()) {
        // A shipped palette first: it needs no files on disk, which is the
        // whole point of having them on a desktop that is not Omarchy.
        if (const std::optional<Palette> shipped = builtInPalette(m_themeName)) {
            m_palette = *shipped;
            m_usingSystemTheme = false;
            m_sourcePath.clear();
            return;
        }

        for (const ThemeChoice& choice : availableThemes()) {
            if (choice.name != m_themeName) {
                continue;
            }
            const QString colours = choice.directory + QStringLiteral("/colors.toml");
            Palette named;
            // A light.mode marker beside the colours is read by the parser.
            if (parseOmarchyColors(colours, named)) {
                m_palette = named;
                m_usingSystemTheme = false;
                m_sourcePath = colours;
                return;
            }
            break;
        }
        // Named but not found, or unreadable: fall through to the current
        // theme rather than to the built-in palette, so a theme uninstalled
        // since it was chosen leaves the desktop's own look in place.
    }

    const QString directory = omarchyThemeDirectory();
    const QString colorsPath = directory + QStringLiteral("/colors.toml");

    Palette parsed;
    if (parseOmarchyColors(colorsPath, parsed)) {
        m_palette = parsed;
        m_usingSystemTheme = true;
        m_sourcePath = colorsPath;
        return;
    }

    // No Omarchy theme on this machine: use the one Omarchy itself starts a
    // new user on, so a desktop without Omarchy looks like a fresh Omarchy
    // install rather than like nothing in particular. builtInDark() only if
    // the bundled file is somehow unreadable, which a test rules out.
    m_palette = builtInPalette(defaultThemeName()).value_or(builtInDark());
    m_usingSystemTheme = false;
    m_sourcePath.clear();
}

void ThemeManager::refreshWatchPaths() {
    if (!m_watcher) {
        return;
    }

    // The theme directory itself, the directory it resolves to, the colours
    // file, and -- the one that is easy to miss -- the parent of the symlink.
    // Omarchy switches theme by replacing `current/theme`, which modifies
    // `current/` and leaves the old target untouched, so watching only the
    // theme directory sees nothing at all. A test proves this rather than the
    // comment being the only record of it.
    const QString directory = omarchyThemeDirectory();
    QStringList wanted{QFileInfo(directory).absolutePath()};
    if (QFileInfo::exists(directory)) {
        wanted.append(directory);
        const QString resolved = QFileInfo(directory).canonicalFilePath();
        if (!resolved.isEmpty()) {
            wanted.append(resolved);
        }
        const QString colorsPath = directory + QStringLiteral("/colors.toml");
        if (QFileInfo::exists(colorsPath)) {
            wanted.append(colorsPath);
        }
    }

    const QStringList watched = m_watcher->directories() + m_watcher->files();
    for (const QString& path : watched) {
        if (!wanted.contains(path)) {
            m_watcher->removePath(path);
        }
    }
    for (const QString& path : wanted) {
        if (!watched.contains(path) && QFileInfo::exists(path)) {
            m_watcher->addPath(path);
        }
    }
}

void ThemeManager::startWatching() {
    const QString directory = omarchyThemeDirectory();
    if (!QFileInfo::exists(QFileInfo(directory).absolutePath())) {
        // Not an Omarchy machine. There is nothing to watch, and creating a
        // watcher on a path that does not exist would watch nothing anyway.
        return;
    }

    m_watcher = std::make_unique<QFileSystemWatcher>();
    refreshWatchPaths();

    const auto onChanged = [this](const QString&) {
        // Editors and theme switchers replace files rather than writing in
        // place, which drops the watch. A short delay lets the new file settle
        // before it is read, and the watched set is recomputed afterwards.
        QTimer::singleShot(120, this, [this] {
            reload();
            refreshWatchPaths();
            apply();
            emit themeChanged();
        });
    };

    connect(m_watcher.get(), &QFileSystemWatcher::fileChanged, this, onChanged);
    connect(m_watcher.get(), &QFileSystemWatcher::directoryChanged, this, onChanged);
}

bool Typography::hasGlyph(char32_t codePoint) const {
    if (!monoHasNerdGlyphs) {
        return false;
    }
    // QFontMetrics::inFont answers for the family that was actually loaded,
    // which is the only answer that matters: Qt will happily substitute a
    // different font for a missing code point and report nothing.
    static QHash<char32_t, bool> cache;
    const auto it = cache.constFind(codePoint);
    if (it != cache.constEnd()) {
        return *it;
    }
    const bool present = QFontMetrics(QFont(monoFamily)).inFontUcs4(codePoint);
    cache.insert(codePoint, present);
    return present;
}

QString Typography::glyphOr(char32_t codePoint, const QString& fallback) const {
    return hasGlyph(codePoint) ? QString::fromUcs4(&codePoint, 1) : fallback;
}

namespace {

QString firstInstalled(const QStringList& installed, const QStringList& wanted) {
    for (const QString& family : wanted) {
        if (installed.contains(family, Qt::CaseInsensitive)) {
            return family;
        }
    }
    return {};
}

/// A Nerd Font patch of a text face. "Symbols Nerd Font" carries only the
/// icons, and would set SQL in whatever Qt substitutes for the letters.
bool isNerdTextFont(const QString& family) {
    return family.contains(QStringLiteral("Nerd Font"), Qt::CaseInsensitive) &&
           !family.startsWith(QStringLiteral("Symbols Nerd Font"), Qt::CaseInsensitive);
}

} // namespace

QString Typography::pickNerdMonospace(const QStringList& installed,
                                      const QString& systemMonospace) {
    // The font the user chose on Omarchy (Appearance > Font sets fontconfig's
    // `monospace`), so that the grid matches the terminal beside it.
    if (isNerdTextFont(systemMonospace) &&
        installed.contains(systemMonospace, Qt::CaseInsensitive)) {
        return systemMonospace;
    }
    // Otherwise Omarchy's default first, then the ones it offers to install.
    return firstInstalled(installed,
                          {QString::fromLatin1(kBundledMonoFamily),
                           QStringLiteral("CaskaydiaMono Nerd Font"),
                           QStringLiteral("CaskaydiaCove Nerd Font"),
                           QStringLiteral("FiraCode Nerd Font")});
}

QString Typography::pickInterface(const QStringList& installed) {
    // Adwaita Sans first because it is what Omarchy hands every Qt
    // application (config/qtengine/config.json). Ubuntu packages it as
    // fonts-adwaita-sans.
    return firstInstalled(installed,
                          {QStringLiteral("Adwaita Sans"),
                           QStringLiteral("Inter"),
                           QStringLiteral("Cantarell"),
                           QStringLiteral("Noto Sans"),
                           QStringLiteral("DejaVu Sans")});
}

QStringList Typography::registerBundledFonts() {
    QStringList families;
    for (const char* style : {"Regular", "Bold", "Italic", "BoldItalic"}) {
        const QResource resource(QStringLiteral(":/bazashi/fonts/JetBrainsMonoNerdFont-%1.ttf")
                                     .arg(QLatin1String(style)));
        if (!resource.isValid() || resource.data() == nullptr) {
            continue;
        }
        // Handed to Qt in place: the fonts are stored uncompressed (see
        // src/ui/CMakeLists.txt), so the ten megabytes stay in the binary's
        // read-only pages rather than being copied to the heap.
        // addApplicationFont(path) would read the whole file into memory.
        const QByteArray data =
            resource.compressionAlgorithm() == QResource::NoCompression
                ? QByteArray::fromRawData(reinterpret_cast<const char*>(resource.data()),
                                          static_cast<qsizetype>(resource.size()))
                : resource.uncompressedData();
        const int id = QFontDatabase::addApplicationFontFromData(data);
        if (id < 0) {
            continue;
        }
        for (const QString& family : QFontDatabase::applicationFontFamilies(id)) {
            if (!families.contains(family)) {
                families.append(family);
            }
        }
    }
    return families;
}

const Typography& Typography::shared() {
    static const Typography resolved = [] {
        Typography typography;

        // What fontconfig calls `monospace`, asked of fontconfig itself rather
        // than of the platform theme: under GNOME's gtk3 theme
        // QFontDatabase::systemFont would answer with GNOME's setting instead.
        const QString systemMonospace = QFontInfo(QFont(QStringLiteral("monospace"))).family();

        // An installed Nerd Font wins. The bundled copy of Omarchy's is only
        // registered when there is none, so it can never shadow the user's
        // and costs nothing on a machine that does not need it.
        QStringList installed = QFontDatabase::families();
        typography.monoFamily = pickNerdMonospace(installed, systemMonospace);
        if (typography.monoFamily.isEmpty() && !registerBundledFonts().isEmpty()) {
            installed = QFontDatabase::families();
            typography.monoFamily = pickNerdMonospace(installed, systemMonospace);
        }
        if (typography.monoFamily.isEmpty()) {
            typography.monoFamily = firstInstalled(installed,
                                                   {QStringLiteral("JetBrains Mono"),
                                                    QStringLiteral("iA Writer Mono S"),
                                                    QStringLiteral("Fira Code"),
                                                    QStringLiteral("DejaVu Sans Mono")});
        }
        if (typography.monoFamily.isEmpty()) {
            typography.monoFamily = systemMonospace;
        }
        typography.monoHasNerdGlyphs = isNerdTextFont(typography.monoFamily);

        typography.uiFamily = pickInterface(installed);
        if (typography.uiFamily.isEmpty()) {
            typography.uiFamily = QApplication::font().family();
        }

        return typography;
    }();
    return resolved;
}

QString ThemeManager::styleSheet() const {
    return styleSheetFor(m_palette, m_fontPointSizeOverride);
}

QString ThemeManager::styleSheetFor(const Palette& palette, int fontPointSizeOverride) {
    const Palette& p = palette;
    const Typography& type = Typography::shared();
    const auto hex = [](const QColor& color) { return color.name(QColor::HexRgb); };

    // Derived shades.
    //
    // An Omarchy theme gives a background and a surface a few percent apart.
    // That is right for large panels and far too little for a text box: an
    // input the same colour as the dialog behind it does not read as somewhere
    // to type, and a button the same colour as both does not read as a button.
    // These push the small controls away from the panel they sit on, in
    // whichever direction the theme is going.
    const auto mix = [](const QColor& from, const QColor& to, qreal amount) {
        const auto channel = [amount](float start, float end) {
            const qreal blended =
                static_cast<qreal>(start) + (static_cast<qreal>(end - start) * amount);
            return static_cast<float>(blended);
        };
        return QColor::fromRgbF(channel(from.redF(), to.redF()),
                                channel(from.greenF(), to.greenF()),
                                channel(from.blueF(), to.blueF()));
    };
    const bool dark = p.isDark;
    const QColor inputBackground = dark ? p.surface.darker(150) : p.surface.lighter(112);
    const QColor buttonBackground = dark ? p.surface.lighter(145) : p.surface.darker(107);
    const QColor strongBorder = mix(p.border, p.foreground, 0.35);
    const QColor scrollHandle = mix(p.border, p.foreground, 0.5);
    // Enough separation to follow a row across a wide grid, not so much that
    // the table looks striped.
    const QColor stripe = mix(p.background, p.foreground, dark ? 0.06 : 0.05);

    const auto wash = [](const QColor& colour, int alpha) {
        return QStringLiteral("rgba(%1, %2, %3, %4)")
            .arg(colour.red())
            .arg(colour.green())
            .arg(colour.blue())
            .arg(alpha);
    };

    // Selection is the accent mixed towards the background -- mixed here, and
    // handed to the sheet as one opaque colour.
    //
    // It used to be `rgba(accent, 70)`, on the reasoning that a translucent
    // fill keeps the alternating rows underneath visible. What a translucent
    // fill actually does is composite against whatever is beneath it, and
    // what is beneath it is the same fill from the last repaint: a selected
    // cell is 27% accent once, 47% twice, and in a window that repaints while
    // the pointer crosses it, the accent flat out. A selected column came out
    // as a block of the brightest colour in the palette with the text -- which
    // is correctly `${foreground}` -- washed into it. An opaque fill covers
    // what is under it and converges on nothing.
    //
    // Hover in a view is opaque for the same reason, and it has to be: a
    // translucent hover over an opaque selection composites with it on every
    // repaint, so hovering a selected row walked it back up to the accent --
    // the same defect, one layer higher. A selected list row that is also hovered
    // therefore gets a colour of its own rather than one fill over another.
    //
    // `hoverWash` stays translucent for `QToolButton#tabClose`, which sits on
    // the tab bar rather than on the window background: an opaque fill mixed
    // towards the background would be a dark patch on a lighter strip. It is
    // a button, so it is hovered for a moment and never left that way.
    const QString selectionWash = hex(mix(p.background, p.accent, dark ? 0.30 : 0.22));
    const QString selectionHoverFill = hex(mix(p.background, p.accent, dark ? 0.38 : 0.29));
    const QString hoverFill = hex(mix(p.background, p.accent, dark ? 0.12 : 0.09));
    const QString hoverWash = wash(p.accent, 22);

    // Item-view styles can paint the selection more than once, including over
    // the platform highlight. An alpha fill then grows towards the full accent.
    // Pre-blend grid colours against each row's canvas so repainting is stable.
    const qreal gridSelectionOpacity = dark ? 0.20 : 0.16;
    const QColor gridSelection = mix(p.background, p.accent, gridSelectionOpacity);
    const QColor gridSelectionAlt = mix(stripe, p.accent, gridSelectionOpacity);
    const QColor gridHover = mix(p.background, p.accent, 0.07);
    const QColor gridHoverAlt = mix(stripe, p.accent, 0.07);

    // The subcontrols a stylesheet can only fill with an image. Styling
    // `QComboBox::drop-down` or `QCheckBox::indicator` stops the base style
    // drawing them, and `image: url(...)` is the only way to put something
    // back -- there is no colour property for an arrow. These are generated in
    // the theme's own colours; when generation fails the rules are omitted and
    // Qt draws its own, which is plainer but never invisible.
    const QString assets = StyleAssets::ensureFor(p);
    const auto asset = [&assets](const char* name) {
        return StyleAssets::path(assets, QString::fromUtf8(name));
    };
    QString images;
    if (!assets.isEmpty()) {
        images = QStringLiteral(R"(
QComboBox::down-arrow { image: url("${arrowDown}"); width: 16px; height: 16px; }
QComboBox::down-arrow:on, QComboBox::down-arrow:hover { image: url("${arrowDownHover}"); }
QSpinBox::up-arrow { image: url("${arrowUp}"); width: 16px; height: 16px; }
QSpinBox::down-arrow { image: url("${arrowDown}"); width: 16px; height: 16px; }
QSpinBox::up-arrow:hover { image: url("${arrowUpHover}"); }
QSpinBox::down-arrow:hover { image: url("${arrowDownHover}"); }
QCheckBox::indicator:unchecked { image: url("${checkOff}"); }
QCheckBox::indicator:checked { image: url("${checkOn}"); }
QTreeView::branch:has-children:!has-siblings:closed,
QTreeView::branch:closed:has-children:has-siblings { image: url("${arrowRight}"); }
QTreeView::branch:open:has-children:!has-siblings,
QTreeView::branch:open:has-children:has-siblings { image: url("${arrowDown}"); }
)");
        images =
            substituteTokens(images,
                             {{QStringLiteral("arrowDown"), asset("arrow-down.png")},
                              {QStringLiteral("arrowDownHover"), asset("arrow-down-hover.png")},
                              {QStringLiteral("arrowUp"), asset("arrow-up.png")},
                              {QStringLiteral("arrowUpHover"), asset("arrow-up-hover.png")},
                              {QStringLiteral("checkOff"), asset("check-off.png")},
                              {QStringLiteral("checkOn"), asset("check-on.png")},
                              {QStringLiteral("arrowRight"), asset("arrow-right.png")}});
    }

    // Flat and dense on purpose: no rounded corners, no gradients, 1px
    // hairlines, and padding measured in single-digit pixels. The theme
    // supplies every colour, so this sheet names none of its own.
    const QString sheet = QStringLiteral(R"(
QWidget { background-color: ${background}; color: ${foreground}; font-family: "${uiFamily}"; font-size: ${fontSize}pt; }

QSplitter::handle { background: ${border}; }
QSplitter::handle:hover { background: ${accent}; }

QMenu {
    background: ${surface}; border: 1px solid ${border}; padding: 2px;
}
QMenu::item { padding: 4px 20px 4px 12px; }
QMenu::item:selected { background: ${selectionBackground}; color: ${selectionForeground}; }
QMenu::item:disabled { color: ${muted}; }
QMenu::separator { height: 1px; background: ${border}; margin: 3px 0; }

/* Tabs read as an underline, not as a raised card: the accent bar under the
   active tab is the only decoration, and it doubles as the environment
   colour when a connection has one. */
QTabBar { background: ${surface}; }
QTabBar::tab {
    background: ${surface}; color: ${muted}; border: none;
    border-bottom: 2px solid transparent; padding: 5px 14px; margin: 0;
}
QTabBar::tab:selected { background: ${background}; color: ${foreground}; border-bottom: 2px solid ${accent}; }
QTabBar::tab:hover:!selected { background: ${surfaceAlt}; color: ${foreground}; }
QTabWidget::pane { border: none; }

QHeaderView::section {
    background: ${surface}; color: ${muted}; padding: 3px 8px; font-family: "${monoFamily}";
    border: none; border-right: 1px solid ${border}; border-bottom: 1px solid ${border};
}
QHeaderView::section:hover { color: ${foreground}; }

/* Regions.
   Everything below draws the boundaries between the parts of the window. Left
   flat, the sidebar, the toolbars and the grid are one expanse of the same
   colour with nothing to tell the eye where one ends and the next begins --
   which is not minimalism, it is a missing layout. The rule throughout is a
   surface a shade off the background plus a one-pixel hairline, never a box
   and never a gradient. */
QWidget#sidebarPanel { background: ${surface}; border-right: 1px solid ${border}; }
QWidget#sidebarPanel QTreeView { background: ${surface}; }
QWidget#panelHeader { background: ${surface}; border-bottom: 1px solid ${border}; }

QLineEdit#panelFilter {
    background: ${background}; color: ${foreground}; border: none; border-bottom: 1px solid ${border};
    padding: 5px 10px;
}
QLineEdit#panelFilter:focus { border: none; border-bottom: 1px solid ${accent}; }

QToolButton#panelButton {
    background: transparent; color: ${muted}; border: none; padding: 3px 7px;
}
QToolButton#panelButton:hover { color: ${accent}; }
/* Border colour was effectively invisible: a disabled Refresh looked like a
   button that had gone missing rather than one that is not available yet. */
QToolButton#panelButton:disabled { color: ${muted}; }

/* The two rows above a browse grid. They are chrome, and they have to look
   like it, or the paging controls read as data. */
QWidget#browseHeader { background: ${surface}; border-bottom: 1px solid ${border}; }
QWidget#browseFilterBar { background: ${surface}; border-bottom: 1px solid ${border}; }

/* A key binding, in the monospace face so that Ctrl+Shift+P lines up with
   Ctrl+W underneath it and the column can be read down. */
QLabel#shortcutKeys {
    color: ${accent}; font-family: "${monoFamily}"; background: ${surface};
    border: 1px solid ${border}; padding: 1px 6px;
}

/* A panel's own title: small caps, muted, with the hairline that separates it
   from the content doing the work a heavier heading would do badly. */
QLabel#panelTitle {
    color: ${muted}; background: transparent; padding: 7px 10px 6px 10px;
    letter-spacing: 1px; font-size: 8pt; font-weight: 700;
}

QTableView, QTreeView { border: none; alternate-background-color: ${stripe}; outline: none; }
/* The sidebar's rows are painted by SchemaTreeDelegate; these cover the parts
   of the view it does not draw, so a selected row never falls back to the
   system highlight -- a blue block on a green theme.
   Scoped to the sidebar: unscoped, they blanked selection in every other tree
   in the application -- the database and schema pickers among them -- which
   have no delegate and were left with a row that did not look selected. */
QWidget#sidebarPanel QTreeView::item:selected,
QWidget#sidebarPanel QTreeView::item:selected:active,
QWidget#sidebarPanel QTreeView::item:selected:!active { background: transparent; color: ${foreground}; }
QWidget#sidebarPanel QTreeView::branch:selected { background: transparent; }

/* Every other list: the same accent wash the grid and the sidebar use, so
   "this row is selected" looks like one thing across the application. */
QTreeView::item:selected, QListView::item:selected { background: ${selectionWash}; color: ${foreground}; }
QTreeView::item:hover, QListView::item:hover { background: ${hoverFill}; }
QTreeView::item:selected:hover,
QListView::item:selected:hover { background: ${selectionHoverFill}; color: ${foreground}; }
QTreeView::branch:selected { background: ${selectionWash}; }

/* No ::indicator rule for item views, on purpose. Adding one hands the whole
   indicator to QStyleSheetStyle, which then draws its own mark for any state
   the rules do not cover -- which is how a checked row came out as a tick and
   an unchecked one as a crossed box. AppStyle draws
   PE_IndicatorItemViewItemCheck instead, so both states come from one place. */
QTableView::item:selected { background: ${gridSelection}; color: ${foreground}; }
QTableView::item:alternate:selected { background: ${gridSelectionAlt}; }
QTableView::item:hover:!selected { background: ${gridHover}; }
QTableView::item:alternate:hover:!selected { background: ${gridHoverAlt}; }
QTableView {
    font-family: "${monoFamily}"; gridline-color: ${border};
    selection-background-color: ${gridSelection}; selection-color: ${foreground};
}
/* The corner above the row numbers is a button, and an unstyled one shows up
   as a pale rectangle in the middle of a dark grid. */
QTableView QTableCornerButton::section {
    background: ${surface}; border: none; border-right: 1px solid ${border}; border-bottom: 1px solid ${border};
}
/* The close mark is a real QToolButton, so it is styled like everything else
   rather than being a generated image squeezed into a subcontrol. Muted until
   the pointer is on it, then the colour that means "this removes something". */
QToolButton#tabClose {
    background: transparent; color: ${muted}; border: none;
    font-size: 13pt; padding: 0; margin-left: 4px;
}
QToolButton#tabClose:hover { color: ${error}; background: ${hoverWash}; }
QTreeView::item { padding: 2px 0; }

QLineEdit, QSpinBox, QComboBox, QPlainTextEdit {
    background: ${inputBackground}; color: ${foreground}; border: 1px solid ${strongBorder}; padding: 4px 6px;
    selection-background-color: ${selectionBackground}; selection-color: ${selectionForeground};
}
/* The application-wide QWidget rule overrides setFont(), so the editor's
   resolved monospace family must be selected here as well. */
QPlainTextEdit#sqlEditor { font-family: "${monoFamily}"; }
QLineEdit:hover, QSpinBox:hover, QComboBox:hover { border: 1px solid ${accent}; }
QLineEdit:focus, QSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus {
    border: 1px solid ${accent};
}
QLineEdit:disabled, QSpinBox:disabled, QComboBox:disabled { color: ${muted}; }

/* A combo box's popup is its own window with its own view, and none of the
   rules above reach it: left alone it came up in the platform's own colours --
   a bright blue bar on a dark green theme, which is the one thing the whole
   palette exists to avoid. selection-background-color is the property that
   works here; ::item:selected is not. */
QComboBox QAbstractItemView {
    background: ${inputBackground}; color: ${foreground}; border: 1px solid ${strongBorder}; outline: none;
    selection-background-color: ${accent}; selection-color: ${onAccent};
}
QComboBox QAbstractItemView::item { padding: 4px 8px; min-height: 20px; }

/* The arrows themselves are drawn by AppStyle; this only gives them room. */
QComboBox::drop-down {
    subcontrol-origin: padding; subcontrol-position: center right;
    width: 20px; border: none; border-left: 1px solid ${border};
}
QSpinBox::up-button, QSpinBox::down-button {
    subcontrol-origin: border; width: 18px; border: none; background: transparent;
}
QSpinBox::up-button { subcontrol-position: top right; }
QSpinBox::down-button { subcontrol-position: bottom right; }
QSpinBox::up-button:hover, QSpinBox::down-button:hover { background: ${surfaceAlt}; }

QCheckBox, QRadioButton { spacing: 7px; }
QCheckBox::indicator, QRadioButton::indicator { width: 14px; height: 14px; }

QLabel:disabled { color: ${muted}; }
QGroupBox { border: 1px solid ${border}; margin-top: 8px; padding-top: 8px; }
QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; color: ${muted}; }

QPushButton {
    background: ${buttonBackground}; color: ${foreground}; border: 1px solid ${strongBorder}; padding: 5px 14px; outline: none;
}
QPushButton:hover { background: ${surfaceAlt}; border: 1px solid ${accent}; }
QPushButton:pressed { background: ${selectionBackground}; color: ${selectionForeground}; }
QPushButton:disabled { color: ${muted}; border: 1px solid ${border}; }
/* Keyboard focus, wherever it happens to be. Deliberately not the accent
   outline that used to mark the default button: the two looked identical, so
   tabbing to Cancel made Cancel look like the action the dialog was for. */
QPushButton:focus { border: 1px dashed ${accent}; }
/* The action the dialog exists to perform. Filled rather than outlined, so it
   is the button the eye lands on no matter where focus is. */
QPushButton[primary="true"] {
    background: ${accent}; color: ${onAccent}; border: 1px solid ${accent}; font-weight: 600;
}
QPushButton[primary="true"]:hover { background: ${accent}; border: 1px solid ${foreground}; }
QPushButton[primary="true"]:focus { border: 1px solid ${foreground}; }
QPushButton[primary="true"]:disabled { background: ${surfaceAlt}; color: ${muted}; border: 1px solid ${border}; }

/* The handle used to be the border colour, which on most themes is a couple of
   percent off the track it sits in: the bar was invisible until the pointer
   was over it, and a scrollbar you cannot see is a page you do not know
   scrolls. It now sits at half the distance to the foreground, on a track that
   is itself distinct from the view. */
QScrollBar:vertical { background: ${surface}; width: 12px; margin: 0; border: none; }
QScrollBar:horizontal { background: ${surface}; height: 12px; margin: 0; border: none; }
QScrollBar::handle {
    background: ${scrollHandle}; min-height: 32px; min-width: 32px; border: 2px solid ${surface};
}
QScrollBar::handle:hover { background: ${accent}; }
QScrollBar::handle:pressed { background: ${accent}; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QToolTip {
    background: ${surface}; color: ${foreground}; border: 1px solid ${border}; padding: 4px 6px;
}

/* Dialogs get the surface colour so they read as a panel lifted off the
   window rather than a hole cut through it. */
QDialog { background: ${surface}; }
QDialogButtonBox { button-layout: 3; }
QStatusBar { background: ${surface}; border-top: 1px solid ${border}; }
QStatusBar::item { border: none; }
)");
    return substituteTokens(sheet,
                            {{QStringLiteral("background"), hex(p.background)},
                             {QStringLiteral("foreground"), hex(p.foreground)},
                             {QStringLiteral("surface"), hex(p.surface)},
                             {QStringLiteral("accent"), hex(p.accent)},
                             {QStringLiteral("border"), hex(p.border)},
                             {QStringLiteral("selectionBackground"), hex(p.selectionBackground)},
                             {QStringLiteral("selectionForeground"), hex(p.selectionForeground)},
                             {QStringLiteral("muted"), hex(p.muted)},
                             {QStringLiteral("surfaceAlt"), hex(p.surfaceAlt)},
                             {QStringLiteral("monoFamily"), type.monoFamily},
                             {QStringLiteral("uiFamily"), type.uiFamily},
                             {QStringLiteral("fontSize"),
                              QString::number(fontPointSizeOverride > 0 ? fontPointSizeOverride
                                                                        : type.basePointSize)},
                             // Text on the filled accent. Chosen from the accent's own
                             // lightness rather than from the theme: a theme's foreground is
                             // picked to sit on the background, and on a bright accent it
                             // can be unreadable.
                             {QStringLiteral("onAccent"),
                              p.accent.lightnessF() > 0.55F ? QStringLiteral("#101010")
                                                            : QStringLiteral("#f5f5f5")},
                             {QStringLiteral("inputBackground"), hex(inputBackground)},
                             {QStringLiteral("strongBorder"), hex(strongBorder)},
                             {QStringLiteral("buttonBackground"), hex(buttonBackground)},
                             {QStringLiteral("stripe"), hex(stripe)},
                             {QStringLiteral("gridSelection"), hex(gridSelection)},
                             {QStringLiteral("gridSelectionAlt"), hex(gridSelectionAlt)},
                             {QStringLiteral("gridHover"), hex(gridHover)},
                             {QStringLiteral("gridHoverAlt"), hex(gridHoverAlt)},
                             {QStringLiteral("selectionWash"), selectionWash},
                             {QStringLiteral("selectionHoverFill"), selectionHoverFill},
                             {QStringLiteral("hoverFill"), hoverFill},
                             {QStringLiteral("hoverWash"), hoverWash},
                             {QStringLiteral("scrollHandle"), hex(scrollHandle)},
                             {QStringLiteral("error"), hex(p.error)}}) +
           images;
}

QPalette ThemeManager::qtPaletteFor(const Palette& palette) {
    const Palette& p = palette;
    QPalette qtPalette;

    // Every role in every group first, so that none is left for
    // QApplication::setPalette to fill from the platform theme. Those used to
    // be Light, Midlight, Dark, Mid, Shadow, BrightText and LinkVisited --
    // the bevel colours Fusion draws frame lines with -- and they came out as
    // GTK's colours under the gtk3 platform theme and as Fusion's light greys
    // everywhere else.
    for (const QPalette::ColorGroup group :
         {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        for (int role = 0; role < QPalette::NColorRoles; ++role) {
            qtPalette.setColor(group, static_cast<QPalette::ColorRole>(role), p.foreground);
        }
    }

    qtPalette.setColor(QPalette::Window, p.background);
    qtPalette.setColor(QPalette::WindowText, p.foreground);
    qtPalette.setColor(QPalette::Base, p.background);
    qtPalette.setColor(QPalette::AlternateBase, p.surfaceAlt);
    qtPalette.setColor(QPalette::Text, p.foreground);
    qtPalette.setColor(QPalette::BrightText, p.selectionForeground);
    qtPalette.setColor(QPalette::PlaceholderText, p.muted);
    qtPalette.setColor(QPalette::Button, p.surface);
    qtPalette.setColor(QPalette::ButtonText, p.foreground);
    // Bevels from the surface, the way QPalette(const QColor&) derives them
    // from a button colour, so a sunken line is a shade of the panel it is
    // drawn on.
    qtPalette.setColor(QPalette::Light, p.surface.lighter(150));
    qtPalette.setColor(QPalette::Midlight, p.surface.lighter(125));
    qtPalette.setColor(QPalette::Mid, p.border);
    qtPalette.setColor(QPalette::Dark, p.surface.darker(150));
    qtPalette.setColor(QPalette::Shadow, p.surface.darker(300));
    qtPalette.setColor(QPalette::Highlight, p.selectionBackground);
    qtPalette.setColor(QPalette::HighlightedText, p.selectionForeground);
    qtPalette.setColor(QPalette::ToolTipBase, p.surface);
    qtPalette.setColor(QPalette::ToolTipText, p.foreground);
    qtPalette.setColor(QPalette::Link, p.accent);
    // Omarchy's Qt colour scheme uses magenta for visited links.
    qtPalette.setColor(QPalette::LinkVisited, p.operatorColor);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    // The role only exists from 6.6; the loop above already covered it there,
    // and this gives it the colour it means.
    qtPalette.setColor(QPalette::Accent, p.accent);
#endif
    qtPalette.setColor(QPalette::Disabled, QPalette::WindowText, p.muted);
    qtPalette.setColor(QPalette::Disabled, QPalette::Text, p.muted);
    qtPalette.setColor(QPalette::Disabled, QPalette::ButtonText, p.muted);
    return qtPalette;
}

namespace {

/// Whether an icon theme of this name is on any of Qt's search paths.
bool iconThemeInstalled(const QString& name) {
    const QStringList roots = QIcon::themeSearchPaths();
    return std::ranges::any_of(roots, [&name](const QString& root) {
        return QFileInfo::exists(root + QLatin1Char('/') + name + QStringLiteral("/index.theme"));
    });
}

} // namespace

void ThemeManager::apply() {
    auto* application = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (application == nullptr) {
        return;
    }

    QApplication::setPalette(qtPaletteFor(m_palette));

    // The font every widget starts from before the sheet reaches it, and the
    // one anything that never sees the sheet uses. Left alone it is the
    // platform theme's: GNOME's interface font under gtk3, something else
    // everywhere else.
    const Typography& type = Typography::shared();
    const QFont font(type.uiFamily,
                     m_fontPointSizeOverride > 0 ? m_fontPointSizeOverride : type.basePointSize);
    if (QApplication::font() != font) {
        QApplication::setFont(font);
    }

    // Omarchy gives every Qt application the Adwaita icons, whatever the
    // theme (bin/omarchy-theme-set-qt). QMessageBox takes its icons from the
    // icon theme, so without this they are Yaru under GNOME's gtk3 platform
    // theme and Qt's own bitmaps elsewhere. Only when it is installed: naming
    // a theme that is not there leaves no icons at all.
    const QString iconTheme = QStringLiteral("Adwaita");
    if (QIcon::themeName() != iconTheme && iconThemeInstalled(iconTheme)) {
        QIcon::setThemeName(iconTheme);
    }

    // Installed once. The style draws the arrows, ticks and branches the
    // stylesheet cannot reach; the stylesheet does colours and geometry.
    static AppStyle* style = nullptr;
    if (style == nullptr) {
        style = new AppStyle;
        QApplication::setStyle(style);
    }

    application->setStyleSheet(styleSheet());
}

} // namespace bazashi::ui
