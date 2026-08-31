// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Theme.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFontDatabase>
#include <QPalette>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTextStream>
#include <QTimer>

#include <memory>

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

QString ThemeManager::omarchyThemeDirectory() {
    // XDG_CONFIG_HOME, not a hardcoded ~/.config -- tests redirect it, and so
    // do people with unusual setups.
    QString configHome = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (configHome.isEmpty()) {
        configHome = QDir::homePath() + QStringLiteral("/.config");
    }
    return configHome + QStringLiteral("/omarchy/current/theme");
}

bool ThemeManager::parseOmarchyColors(const QString& path, Palette& palette) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }

    // The file is flat `key = "#rrggbb"` and nothing else, so a forty-line
    // reader beats a TOML dependency for sixteen key-value pairs.
    static const QRegularExpression entry(
        // Custom raw-string delimiter: the pattern itself contains )" which
        // would otherwise close a plain R"( ... )".
        QStringLiteral(R"RX(^\s*([A-Za-z0-9_]+)\s*=\s*"([^"]*)"\s*$)RX"));

    QHash<QString, QColor> colors;
    QTextStream stream(&file);
    while (!stream.atEnd()) {
        const QString line = stream.readLine();
        const QRegularExpressionMatch match = entry.match(line);
        if (!match.hasMatch()) {
            continue;
        }
        const QColor color(match.captured(2));
        if (color.isValid()) {
            colors.insert(match.captured(1), color);
        }
    }

    if (!colors.contains(QStringLiteral("background")) ||
        !colors.contains(QStringLiteral("foreground"))) {
        // Without these two nothing else can be derived, and half a theme looks
        // worse than the fallback.
        return false;
    }

    const auto colorOr = [&colors](const QString& key, const QColor& fallback) {
        const auto it = colors.constFind(key);
        return it != colors.constEnd() ? *it : fallback;
    };

    palette.background = colors.value(QStringLiteral("background"));
    palette.foreground = colors.value(QStringLiteral("foreground"));

    // Light or dark is decided by the theme's own background, not by the
    // marker file alone: a theme is light if its background is light.
    palette.isDark = palette.background.lightnessF() < 0.5F;

    palette.accent = colorOr(QStringLiteral("accent"), palette.foreground);
    palette.selectionBackground = colorOr(QStringLiteral("selection_background"), palette.accent);
    palette.selectionForeground =
        colorOr(QStringLiteral("selection_foreground"), palette.background);

    // The ANSI slots, used the way terminal themes intend them.
    palette.error = colorOr(QStringLiteral("color1"), QColor(0xD0, 0x3A, 0x3A));
    palette.success = colorOr(QStringLiteral("color2"), palette.accent);
    palette.warning = colorOr(QStringLiteral("color3"), palette.accent);
    palette.keyword = colorOr(QStringLiteral("color4"), palette.accent);
    palette.function = colorOr(QStringLiteral("color6"), palette.accent);
    palette.string = colorOr(QStringLiteral("color2"), palette.foreground);
    palette.number = colorOr(QStringLiteral("color3"), palette.foreground);
    palette.comment = colorOr(QStringLiteral("color8"), palette.foreground);
    palette.operatorColor = colorOr(QStringLiteral("color5"), palette.foreground);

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

void ThemeManager::reload() {
    const QString directory = omarchyThemeDirectory();
    const QString colorsPath = directory + QStringLiteral("/colors.toml");

    Palette parsed;
    if (parseOmarchyColors(colorsPath, parsed)) {
        // The marker file is authoritative when present; the background
        // lightness is the fallback signal.
        if (QFileInfo::exists(directory + QStringLiteral("/light.mode"))) {
            parsed.isDark = false;
            deriveSurfaces(parsed);
        }
        m_palette = parsed;
        m_usingSystemTheme = true;
        m_sourcePath = colorsPath;
        return;
    }

    m_palette = builtInDark();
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

const Typography& Typography::shared() {
    static const Typography resolved = [] {
        const QStringList installed = QFontDatabase::families();
        const auto firstInstalled = [&installed](const QStringList& wanted) {
            for (const QString& family : wanted) {
                if (installed.contains(family, Qt::CaseInsensitive)) {
                    return family;
                }
            }
            return QString();
        };

        Typography typography;

        // CaskaydiaMono first because Omarchy ships it as the terminal font:
        // matching the terminal the user already has open is worth more than
        // any opinion of ours about typefaces.
        typography.monoFamily = firstInstalled({QStringLiteral("CaskaydiaMono Nerd Font"),
                                                QStringLiteral("CaskaydiaCove Nerd Font"),
                                                QStringLiteral("JetBrainsMono Nerd Font"),
                                                QStringLiteral("FiraCode Nerd Font"),
                                                QStringLiteral("JetBrains Mono"),
                                                QStringLiteral("iA Writer Mono S"),
                                                QStringLiteral("Fira Code"),
                                                QStringLiteral("DejaVu Sans Mono")});
        if (typography.monoFamily.isEmpty()) {
            typography.monoFamily = QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
        }
        typography.monoHasNerdGlyphs =
            typography.monoFamily.contains(QStringLiteral("Nerd Font"), Qt::CaseInsensitive);

        typography.uiFamily = firstInstalled({QStringLiteral("Inter"),
                                              QStringLiteral("Adwaita Sans"),
                                              QStringLiteral("Cantarell"),
                                              QStringLiteral("Noto Sans"),
                                              QStringLiteral("DejaVu Sans")});
        if (typography.uiFamily.isEmpty()) {
            typography.uiFamily = QApplication::font().family();
        }

        return typography;
    }();
    return resolved;
}

QString ThemeManager::styleSheet() const {
    const Palette& p = m_palette;
    const Typography& type = Typography::shared();
    const auto hex = [](const QColor& color) { return color.name(QColor::HexRgb); };

    // Flat and dense on purpose: no rounded corners, no gradients, 1px
    // hairlines, and padding measured in single-digit pixels. The theme
    // supplies every colour, so this sheet names none of its own.
    return QStringLiteral(R"(
QWidget { background-color: %1; color: %2; font-family: "%12"; font-size: %13pt; }

QSplitter::handle { background: %5; }
QSplitter::handle:hover { background: %4; }

QMenu {
    background: %3; border: 1px solid %5; padding: 2px;
}
QMenu::item { padding: 4px 20px 4px 12px; }
QMenu::item:selected { background: %6; color: %7; }
QMenu::item:disabled { color: %8; }
QMenu::separator { height: 1px; background: %5; margin: 3px 0; }

/* Tabs read as an underline, not as a raised card: the accent bar under the
   active tab is the only decoration, and it doubles as the environment
   colour when a connection has one. */
QTabBar { background: %3; }
QTabBar::tab {
    background: %3; color: %8; border: none;
    border-bottom: 2px solid transparent; padding: 5px 14px; margin: 0;
}
QTabBar::tab:selected { background: %1; color: %2; border-bottom: 2px solid %4; }
QTabBar::tab:hover:!selected { background: %9; color: %2; }
QTabWidget::pane { border: none; }

QHeaderView::section {
    background: %3; color: %8; padding: 3px 8px; font-family: "%11";
    border: none; border-right: 1px solid %5; border-bottom: 1px solid %5;
}
QHeaderView::section:hover { color: %2; }

QTableView, QTreeView { border: none; alternate-background-color: %10; }
QTableView { font-family: "%11"; gridline-color: %5; }
/* The corner above the row numbers is a button, and an unstyled one shows up
   as a pale rectangle in the middle of a dark grid. */
QTableView QTableCornerButton::section {
    background: %3; border: none; border-right: 1px solid %5; border-bottom: 1px solid %5;
}
QTabBar::close-button { subcontrol-position: right; margin-left: 4px; }
QTreeView::item { padding: 2px 0; }

QLineEdit, QSpinBox, QComboBox, QPlainTextEdit {
    background: %1; color: %2; border: 1px solid %5; padding: 4px 6px;
}
QLineEdit:focus, QSpinBox:focus, QComboBox:focus { border: 1px solid %4; }
QComboBox::drop-down { border: none; width: 18px; }

QPushButton {
    background: %3; color: %2; border: 1px solid %5; padding: 5px 14px;
}
QPushButton:hover { background: %9; border: 1px solid %4; }
QPushButton:pressed { background: %6; color: %7; }
QPushButton:disabled { color: %8; border: 1px solid %5; }
QPushButton:default { border: 1px solid %4; }

QScrollBar:vertical { background: %1; width: 10px; margin: 0; border: none; }
QScrollBar:horizontal { background: %1; height: 10px; margin: 0; border: none; }
QScrollBar::handle { background: %5; min-height: 24px; min-width: 24px; }
QScrollBar::handle:hover { background: %4; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QToolTip {
    background: %3; color: %2; border: 1px solid %5; padding: 4px 6px;
}
)")
        .arg(hex(p.background),
             hex(p.foreground),
             hex(p.surface),
             hex(p.accent),
             hex(p.border),
             hex(p.selectionBackground),
             hex(p.selectionForeground),
             hex(p.muted),
             hex(p.surfaceAlt))
        .arg(
            hex(p.surfaceAlt), type.monoFamily, type.uiFamily, QString::number(type.basePointSize));
}

void ThemeManager::apply() {
    auto* application = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (application == nullptr) {
        return;
    }

    const Palette& p = m_palette;
    QPalette qtPalette;
    qtPalette.setColor(QPalette::Window, p.background);
    qtPalette.setColor(QPalette::WindowText, p.foreground);
    qtPalette.setColor(QPalette::Base, p.background);
    qtPalette.setColor(QPalette::AlternateBase, p.surfaceAlt);
    qtPalette.setColor(QPalette::Text, p.foreground);
    qtPalette.setColor(QPalette::PlaceholderText, p.muted);
    qtPalette.setColor(QPalette::Button, p.surface);
    qtPalette.setColor(QPalette::ButtonText, p.foreground);
    qtPalette.setColor(QPalette::Highlight, p.selectionBackground);
    qtPalette.setColor(QPalette::HighlightedText, p.selectionForeground);
    qtPalette.setColor(QPalette::ToolTipBase, p.surface);
    qtPalette.setColor(QPalette::ToolTipText, p.foreground);
    qtPalette.setColor(QPalette::Link, p.accent);
    qtPalette.setColor(QPalette::Disabled, QPalette::Text, p.muted);
    qtPalette.setColor(QPalette::Disabled, QPalette::ButtonText, p.muted);

    QApplication::setPalette(qtPalette);
    application->setStyleSheet(styleSheet());
}

} // namespace bazashi::ui
