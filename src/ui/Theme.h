// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QObject>
#include <QPalette>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

#include "db/api/ConnectionConfig.h"

class QFileSystemWatcher;
class QApplication;

namespace bazashi::ui {

/// Every colour the interface uses, in one struct.
///
/// Widgets never name a colour. They ask the palette, so that switching theme
/// is one reload rather than a hunt through stylesheets -- and so the built-in
/// fallback and the Omarchy theme are genuinely the same code path.
struct Palette {
    bool isDark = true;

    QColor background;
    QColor surface;    ///< Panels, headers, the status strip.
    QColor surfaceAlt; ///< Alternating rows, hover.
    QColor foreground;
    QColor muted; ///< Secondary text, NULL cells, line numbers.
    QColor border;
    QColor accent;
    QColor selectionBackground;
    QColor selectionForeground;

    QColor error;
    QColor warning;
    QColor success;

    // Syntax.
    QColor keyword;
    QColor string;
    QColor number;
    QColor comment;
    QColor function;
    QColor operatorColor;

    /// Environment accents. A production connection must be unmistakable before
    /// the user types, so these do not come from the theme -- a theme whose red
    /// happened to be muted would quietly remove the warning.
    [[nodiscard]] static QColor developmentAccent();
    [[nodiscard]] static QColor stagingAccent();
    [[nodiscard]] static QColor productionAccent();

    /// The accent for an environment. One function rather than a switch in
    /// each widget, because the sidebar icon, the tab text and the dialog
    /// preview disagreeing about which red production is would be worse than
    /// having no colour at all.
    [[nodiscard]] static QColor environmentAccent(db::Environment environment);
};

/// The two typefaces the interface uses, resolved against what is installed.
///
/// Hybrid on purpose. SQL, identifiers and cell values are monospaced, because
/// alignment carries meaning there: a column of numbers that does not line up
/// is harder to read, and an identifier in a proportional face hides the
/// difference between `l` and `1`. Everything else -- labels, buttons, dialog
/// text -- is proportional, because prose set in a monospace face is slower to
/// read and this is a desktop application, not a terminal.
struct Typography {
    /// Proportional, for chrome and prose.
    QString uiFamily;
    /// Monospaced, for SQL, identifiers and data.
    QString monoFamily;
    /// True when `monoFamily` is a Nerd Font, so glyphs may be used as icons.
    /// Checked rather than assumed: drawing U+F1C0 in a font without it gives
    /// the user a box, which is worse than no icon at all.
    bool monoHasNerdGlyphs = false;

    /// Whether this exact code point is in the resolved monospace font.
    ///
    /// The family check above is necessary and not sufficient: Nerd Font
    /// patches differ, and a glyph missing from one of them renders as a
    /// tofu box. Every glyph the interface draws is asked about individually.
    [[nodiscard]] bool hasGlyph(char32_t codePoint) const;

    /// `glyph` when the font has it, `fallback` otherwise.
    [[nodiscard]] QString glyphOr(char32_t codePoint, const QString& fallback) const;

    /// Point size for chrome. The editor and grid follow it.
    int basePointSize = 10;

    /// Resolves against the installed font list, once. The first family that
    /// exists wins; the platform default is the last resort, so a machine with
    /// none of the preferred fonts still gets something legible.
    ///
    /// When no installed Nerd Font is found, the copy of Omarchy's own that is
    /// compiled into the application is registered first and used instead.
    [[nodiscard]] static const Typography& shared();

    /// The monospace family Omarchy installs, and the one bundled here.
    static constexpr const char* kBundledMonoFamily = "JetBrainsMono Nerd Font";

    /// The Nerd Font to use, or empty when none of `installed` is one.
    ///
    /// `systemMonospace` is what fontconfig resolves `monospace` to. On
    /// Omarchy that is the font chosen under Appearance > Font -- Omarchy's own
    /// `omarchy-font-current` asks the same question -- so it comes first.
    [[nodiscard]] static QString pickNerdMonospace(const QStringList& installed,
                                                   const QString& systemMonospace);

    /// The proportional family for the interface, or empty when none of the
    /// preferred ones is installed.
    [[nodiscard]] static QString pickInterface(const QStringList& installed);

    /// Registers the bundled monospace font with Qt. Returns the families that
    /// were added, which is empty when registration failed.
    static QStringList registerBundledFonts();
};

/// Loads the Omarchy theme, watches it, and falls back to Omarchy's default
/// theme, bundled with the application, everywhere else.
///
/// Omarchy publishes a flat `key = "#rrggbb"` file, so this parses it directly
/// rather than taking a TOML dependency for sixteen lines of key-value pairs.
class ThemeManager : public QObject {
    Q_OBJECT

public:
    [[nodiscard]] static ThemeManager& shared();

    [[nodiscard]] const Palette& palette() const noexcept { return m_palette; }

    /// True when the palette came from an Omarchy theme rather than the
    /// built-in fallback.
    [[nodiscard]] bool usingSystemTheme() const noexcept { return m_usingSystemTheme; }

    [[nodiscard]] QString sourcePath() const { return m_sourcePath; }

    /// One installed Omarchy theme.
    struct ThemeChoice {
        QString name;      ///< Directory name, e.g. "nord". Stored in settings.
        QString label;     ///< Shown to the user.
        QString directory; ///< Where its colors.toml lives.
    };

    /// The themes that ship with the application: Omarchy's stock themes.
    ///
    /// Omarchy is where this started, and most Linux desktops are not it. A
    /// user on plain Arch, Fedora or Ubuntu should get the same palettes an
    /// Omarchy user picks from. Each is Omarchy's own colors.toml, compiled in
    /// as a resource and read by parseOmarchyColors, so it cannot drift from
    /// the theme it is named after. Their names begin with a colon so that
    /// they cannot collide with an Omarchy theme directory; `:osaka-jade` and
    /// `:hackerman` are the names earlier versions stored, and still resolve.
    [[nodiscard]] static QList<ThemeChoice> builtInThemes();
    /// The palette behind a built-in name, or nothing when the name is not one.
    [[nodiscard]] static std::optional<Palette> builtInPalette(const QString& name);

    /// The built-in name of Omarchy's default theme, used whenever no Omarchy
    /// theme is installed.
    [[nodiscard]] static QString defaultThemeName();

    /// The resource a bundled theme's colors.toml is compiled to.
    [[nodiscard]] static QString bundledThemePath(const QString& directoryName);

    /// Omarchy's name for a theme directory: "tokyo-night" is "Tokyo Night".
    [[nodiscard]] static QString displayName(const QString& directoryName);

    /// The full Qt palette for one of ours: every role, in every group.
    ///
    /// A role left unset is filled from the platform theme's palette, which is
    /// a different colour under GNOME's gtk3 theme than anywhere else -- so
    /// nothing is left unset.
    [[nodiscard]] static QPalette qtPaletteFor(const Palette& palette);

    /// Every Omarchy theme installed on this machine, by name.
    ///
    /// Both the shipped set and anything the user dropped in their own themes
    /// directory. A directory without a colors.toml is not a theme and is not
    /// listed, because picking it would silently fall back to the built-in
    /// palette and look like a bug.
    [[nodiscard]] static QList<ThemeChoice> availableThemes();

    /// Uses one installed theme by name, ignoring whichever is current. Empty
    /// goes back to following the current one.
    void setThemeName(const QString& name);
    [[nodiscard]] QString themeName() const { return m_themeName; }

    /// Forces a palette regardless of what the system theme says. An empty
    /// optional goes back to following it. Set from preferences.
    void setForcedPalette(std::optional<bool> forceDark);

    /// Point size for the interface, overriding the resolved default. 0 goes
    /// back to it.
    void setFontPointSizeOverride(int points);

    /// Applies the palette and the generated stylesheet to the application.
    void apply();

    /// Re-reads the theme from disk into the palette. Called on construction
    /// and by the watcher; public because a theme that appeared after startup
    /// is otherwise unreachable without restarting.
    void reload();

    /// Watches the Omarchy theme for changes, so switching theme re-themes a
    /// running bazashi rather than requiring a restart.
    void startWatching();

    [[nodiscard]] QString styleSheet() const;
    /// The same sheet for a palette that is not the current one. Exposed so a
    /// test can render a widget under each shipped theme without switching the
    /// application over to it.
    [[nodiscard]] static QString styleSheetFor(const Palette& palette,
                                               int fontPointSizeOverride = 0);

    // --- exposed for tests ------------------------------------------------

    /// Parses one Omarchy colours file. Returns false when the file is missing
    /// or has no usable colours, leaving the palette untouched.
    ///
    /// Both formats: Omarchy 4's named keys (`red`, `selection`, `mode`) and
    /// the ANSI `color0`..`color15` of earlier releases, resolved the way
    /// Omarchy's own `omarchy-theme-color` resolves them.
    [[nodiscard]] static bool parseOmarchyColors(const QString& path, Palette& palette);

    /// The two palettes behind "Always dark" and "Always light". Not Omarchy
    /// themes; every other shipped palette is.
    [[nodiscard]] static Palette builtInDark();
    [[nodiscard]] static Palette builtInLight();

    /// Where the Omarchy theme lives, honouring XDG_CONFIG_HOME.
    [[nodiscard]] static QString omarchyThemeDirectory();

    // Destroyed by the unique_ptr held in shared(). The constructor stays
    // private because there is exactly one manager.
    ~ThemeManager() override;

signals:
    void themeChanged();

private:
    ThemeManager();

    /// Syncs the watcher with the paths that currently matter: the theme
    /// directory, what it resolves to, its colours file, and the parent the
    /// theme symlink lives in.
    void refreshWatchPaths();

    std::optional<bool> m_forcedDark;
    QString m_themeName;
    int m_fontPointSizeOverride = 0;

    Palette m_palette;
    bool m_usingSystemTheme = false;
    QString m_sourcePath;
    std::unique_ptr<QFileSystemWatcher> m_watcher;
};

} // namespace bazashi::ui
