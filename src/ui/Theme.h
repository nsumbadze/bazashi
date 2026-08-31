// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QObject>
#include <QString>

#include <memory>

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

/// Loads the Omarchy theme, watches it, and falls back to a built-in dark
/// palette everywhere else.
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

    // --- exposed for tests ------------------------------------------------

    /// Parses one Omarchy colours file. Returns false when the file is missing
    /// or has no usable colours, leaving the palette untouched.
    [[nodiscard]] static bool parseOmarchyColors(const QString& path, Palette& palette);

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

    Palette m_palette;
    bool m_usingSystemTheme = false;
    QString m_sourcePath;
    std::unique_ptr<QFileSystemWatcher> m_watcher;
};

} // namespace bazashi::ui
