// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>

#include <cstdint>

namespace bazashi::app {

class WorkspaceStore;

/// Which palette the interface uses.
enum class ThemeSource : std::uint8_t {
    /// Follow the Omarchy theme, falling back to Omarchy's default theme
    /// (bundled with the application) when there is not one. The default,
    /// because matching the desktop the user already configured beats any
    /// opinion of ours.
    System,
    Dark,
    Light,
    /// One installed Omarchy theme, pinned by name regardless of which the
    /// desktop is currently using.
    Named,
};

[[nodiscard]] const char* toString(ThemeSource source) noexcept;
[[nodiscard]] ThemeSource themeSourceFromString(QStringView text) noexcept;

/// The preferences, typed, with their defaults in one place.
///
/// A settings *object* rather than scattered `setting("key")` calls: a typo in
/// a key string is a preference that silently reverts to its default, and a
/// default written at each call site is several defaults that drift apart.
///
/// Deliberately short. Every preference is a decision the product declined to
/// make, so each one has to earn its place by being something reasonable
/// people genuinely disagree about — not by being easier than choosing.
class Settings : public QObject {
    Q_OBJECT

public:
    /// Reads from the store. The store may be unusable, in which case the
    /// defaults apply and nothing is written — the application still works, it
    /// just will not remember.
    explicit Settings(WorkspaceStore& store, QObject* parent = nullptr);

    [[nodiscard]] ThemeSource themeSource() const noexcept { return m_themeSource; }
    void setThemeSource(ThemeSource source);

    /// The pinned theme's directory name. Meaningful only for `Named`.
    [[nodiscard]] QString themeName() const { return m_themeName; }
    /// Sets the pinned theme and switches the source to `Named` in one step:
    /// a name without the source that uses it is a setting that does nothing.
    void setThemeName(const QString& name);

    /// Point size for the interface. 0 means "whatever the typography
    /// resolved", which is what most people should leave it at.
    [[nodiscard]] int fontPointSize() const noexcept { return m_fontPointSize; }
    void setFontPointSize(int points);

    /// Rows fetched per page when browsing a table.
    [[nodiscard]] int browsePageSize() const noexcept { return m_browsePageSize; }
    void setBrowsePageSize(int rows);

    /// Ask before every write on a development connection, not just before the
    /// two accidents. Off by default: a prompt people see constantly is a
    /// prompt they stop reading, and then it protects nothing.
    [[nodiscard]] bool confirmEveryWrite() const noexcept { return m_confirmEveryWrite; }
    void setConfirmEveryWrite(bool confirm);

    /// Restore the previous session's tabs on launch.
    [[nodiscard]] bool restoreTabs() const noexcept { return m_restoreTabs; }
    void setRestoreTabs(bool restore);

    /// Persist SQL editor contents as written. Independent of reopening tabs
    /// and of statement history; switching this off forgets saved editor tabs.
    [[nodiscard]] bool rememberSqlEditorContents() const noexcept {
        return m_rememberSqlEditorContents;
    }
    void setRememberSqlEditorContents(bool remember);

    /// Whether statements are kept in the history at all.
    ///
    /// Off is a supported answer, not a degraded one. Redaction is
    /// deliberately incomplete, so anyone who cannot accept "these known forms
    /// are removed" has to be able to say no rather than trust it.
    [[nodiscard]] bool keepHistory() const noexcept { return m_keepHistory; }
    void setKeepHistory(bool keep);

    /// Lowest and highest values the interface should offer.
    static constexpr int kMinFontPointSize = 7;
    static constexpr int kMaxFontPointSize = 20;
    /// A browse page never holds fewer than 500 rows: a smaller page is more
    /// clicking for no saving worth having. A workspace written by an older
    /// release can hold 50, 100 or 200; those read back as this floor.
    static constexpr int kMinBrowsePageSize = 500;
    static constexpr int kMaxBrowsePageSize = 5000;
    static constexpr int kDefaultBrowsePageSize = 500;

signals:
    /// Something changed. One signal rather than one per preference: every
    /// listener re-reads what it cares about, and a new preference does not
    /// mean a new signal nobody connects to.
    void changed();

    /// This session honors the choice, but restarting may lose it. A privacy
    /// preference must not silently revert after a failed workspace write.
    void editorPersistenceSaveFailed();

private:
    void store(const QString& key, const QString& value);

    WorkspaceStore& m_store;

    ThemeSource m_themeSource = ThemeSource::System;
    QString m_themeName;
    int m_fontPointSize = 0;
    int m_browsePageSize = kDefaultBrowsePageSize;
    bool m_confirmEveryWrite = false;
    bool m_restoreTabs = true;
    bool m_rememberSqlEditorContents = true;
    bool m_keepHistory = true;
};

} // namespace bazashi::app
