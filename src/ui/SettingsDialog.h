// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QSpinBox;

namespace bazashi::app {
class Settings;
}

namespace bazashi::ui {

/// Preferences.
///
/// Applied as they are changed rather than on an OK button: every setting here
/// is visible immediately, so a preview and a commit would be the same thing
/// twice. Close is the only button, because there is nothing to cancel.
class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(app::Settings& settings, QWidget* parent = nullptr);

    void applyTheme();

private:
    void load();

    app::Settings& m_settings;
    QComboBox* m_themeSource = nullptr;
    QSpinBox* m_fontPointSize = nullptr;
    QSpinBox* m_browsePageSize = nullptr;
    QCheckBox* m_confirmEveryWrite = nullptr;
    QCheckBox* m_restoreTabs = nullptr;
    QCheckBox* m_rememberSqlEditorContents = nullptr;
    QCheckBox* m_keepHistory = nullptr;
    QLabel* m_themeHint = nullptr;
    QLabel* m_editorContentsHint = nullptr;
    bool m_loading = false;
};

} // namespace bazashi::ui
