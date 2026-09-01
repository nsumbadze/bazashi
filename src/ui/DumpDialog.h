// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>

#include "app/DumpRunner.h"

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QRadioButton;

namespace bazashi::ui {

/// Dumping a database, or restoring one.
///
/// pg_dump and pg_restore do the work. This chooses the arguments and shows
/// them: a dump is a long operation against a real database, and a user who
/// can read the command can tell at a glance whether it is going to do what
/// they meant -- and can run the same thing from a shell later.
class DumpDialog : public QDialog {
    Q_OBJECT

public:
    enum class Mode : std::uint8_t { Dump, Restore };

    DumpDialog(const db::ConnectionConfig& config,
               QString password,
               Mode mode,
               QWidget* parent = nullptr);

    void setFilePath(const QString& path);
    [[nodiscard]] QString filePath() const;
    /// The command that will run, without the password -- which is not in it.
    [[nodiscard]] QString commandPreview() const;

private:
    void browse();
    void refreshPreview();
    void run();
    [[nodiscard]] app::DumpRequest request() const;

    db::ConnectionConfig m_config;
    QString m_password;
    Mode m_mode;
    app::DumpRunner m_runner;

    QLineEdit* m_path = nullptr;
    QComboBox* m_format = nullptr;
    QComboBox* m_contents = nullptr;
    QCheckBox* m_clean = nullptr;
    QLabel* m_command = nullptr;
    QPlainTextEdit* m_log = nullptr;
    QLabel* m_status = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
};

} // namespace bazashi::ui
