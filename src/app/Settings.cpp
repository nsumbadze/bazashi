// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Settings.h"

#include "app/WorkspaceStore.h"

namespace bazashi::app {
namespace {

constexpr auto kThemeSource = "appearance.themeSource";
constexpr auto kThemeName = "appearance.themeName";
constexpr auto kFontPointSize = "appearance.fontPointSize";
constexpr auto kBrowsePageSize = "data.browsePageSize";
constexpr auto kConfirmEveryWrite = "safety.confirmEveryWrite";
constexpr auto kRestoreTabs = "workspace.restoreTabs";
constexpr auto kRememberSqlEditorContents = "workspace.rememberSqlEditorContents";
constexpr auto kKeepHistory = "workspace.keepHistory";

int clamp(int value, int low, int high) {
    return qBound(low, value, high);
}

} // namespace

const char* toString(ThemeSource source) noexcept {
    switch (source) {
    case ThemeSource::System:
        return "system";
    case ThemeSource::Dark:
        return "dark";
    case ThemeSource::Light:
        return "light";
    case ThemeSource::Named:
        return "named";
    }
    return "system";
}

ThemeSource themeSourceFromString(QStringView text) noexcept {
    if (text.compare(QLatin1StringView("dark"), Qt::CaseInsensitive) == 0) {
        return ThemeSource::Dark;
    }
    if (text.compare(QLatin1StringView("light"), Qt::CaseInsensitive) == 0) {
        return ThemeSource::Light;
    }
    if (text.compare(QLatin1StringView("named"), Qt::CaseInsensitive) == 0) {
        return ThemeSource::Named;
    }
    // Anything unrecognised -- including a value written by a newer release --
    // falls back to following the system rather than to an arbitrary choice.
    return ThemeSource::System;
}

Settings::Settings(WorkspaceStore& store, QObject* parent)
    : QObject(parent),
      m_store(store) {
    m_themeSource = themeSourceFromString(m_store.setting(
        QString::fromUtf8(kThemeSource), QString::fromUtf8(toString(ThemeSource::System))));

    m_themeName = m_store.setting(QString::fromUtf8(kThemeName));
    if (m_themeSource == ThemeSource::Named && m_themeName.isEmpty()) {
        // A pinned theme with no name pins nothing. Following the system is
        // the answer that always works.
        m_themeSource = ThemeSource::System;
    }

    bool ok = false;
    const int points = m_store.setting(QString::fromUtf8(kFontPointSize)).toInt(&ok);
    // A stored value that is not a number is not a reason to fail; it is a
    // reason to use the default, which is what an unset preference does too.
    m_fontPointSize = ok && points > 0 ? clamp(points, kMinFontPointSize, kMaxFontPointSize) : 0;

    // Clamped rather than discarded: a workspace from a release whose floor
    // was lower can hold 200, and that reads back as the new floor -- not as
    // the default, which would be a surprise if the default ever moved.
    const int rows = m_store.setting(QString::fromUtf8(kBrowsePageSize)).toInt(&ok);
    if (ok && rows > 0) {
        m_browsePageSize = clamp(rows, kMinBrowsePageSize, kMaxBrowsePageSize);
    }

    m_confirmEveryWrite =
        m_store.setting(QString::fromUtf8(kConfirmEveryWrite)) == QStringLiteral("1");
    m_keepHistory = m_store.setting(QString::fromUtf8(kKeepHistory), QStringLiteral("1")) ==
                    QStringLiteral("1");
    m_restoreTabs = m_store.setting(QString::fromUtf8(kRestoreTabs), QStringLiteral("1")) ==
                    QStringLiteral("1");
    m_rememberSqlEditorContents = m_store.setting(QString::fromUtf8(kRememberSqlEditorContents),
                                                  QStringLiteral("1")) == QStringLiteral("1");
}

void Settings::store(const QString& key, const QString& value) {
    // A failed write is not worth interrupting anyone for: the preference
    // holds for this session and the workspace already reports its own
    // problems loudly when it has them.
    static_cast<void>(m_store.setSetting(key, value));
}

void Settings::setThemeSource(ThemeSource source) {
    if (source == m_themeSource) {
        return;
    }
    m_themeSource = source;
    store(QString::fromUtf8(kThemeSource), QString::fromUtf8(toString(source)));
    emit changed();
}

void Settings::setThemeName(const QString& name) {
    if (name == m_themeName && m_themeSource == ThemeSource::Named) {
        return;
    }
    m_themeName = name;
    m_themeSource = name.isEmpty() ? ThemeSource::System : ThemeSource::Named;
    store(QString::fromUtf8(kThemeName), m_themeName);
    store(QString::fromUtf8(kThemeSource), QString::fromUtf8(toString(m_themeSource)));
    emit changed();
}

void Settings::setFontPointSize(int points) {
    const int resolved = points <= 0 ? 0 : clamp(points, kMinFontPointSize, kMaxFontPointSize);
    if (resolved == m_fontPointSize) {
        return;
    }
    m_fontPointSize = resolved;
    store(QString::fromUtf8(kFontPointSize), QString::number(resolved));
    emit changed();
}

void Settings::setBrowsePageSize(int rows) {
    const int resolved = clamp(rows, kMinBrowsePageSize, kMaxBrowsePageSize);
    if (resolved == m_browsePageSize) {
        return;
    }
    m_browsePageSize = resolved;
    store(QString::fromUtf8(kBrowsePageSize), QString::number(resolved));
    emit changed();
}

void Settings::setConfirmEveryWrite(bool confirm) {
    if (confirm == m_confirmEveryWrite) {
        return;
    }
    m_confirmEveryWrite = confirm;
    store(QString::fromUtf8(kConfirmEveryWrite),
          confirm ? QStringLiteral("1") : QStringLiteral("0"));
    emit changed();
}

void Settings::setRestoreTabs(bool restore) {
    if (restore == m_restoreTabs) {
        return;
    }
    m_restoreTabs = restore;
    store(QString::fromUtf8(kRestoreTabs), restore ? QStringLiteral("1") : QStringLiteral("0"));
    emit changed();
}

void Settings::setKeepHistory(bool keep) {
    if (keep == m_keepHistory) {
        return;
    }
    m_keepHistory = keep;
    store(QString::fromUtf8(kKeepHistory), keep ? QStringLiteral("1") : QStringLiteral("0"));
    emit changed();
}

void Settings::setRememberSqlEditorContents(bool remember) {
    if (remember == m_rememberSqlEditorContents) {
        return;
    }
    m_rememberSqlEditorContents = remember;
    const bool saved = m_store.setSetting(QString::fromUtf8(kRememberSqlEditorContents),
                                          remember ? QStringLiteral("1") : QStringLiteral("0"));
    emit changed();
    if (!saved) {
        emit editorPersistenceSaveFailed();
    }
}

} // namespace bazashi::app
