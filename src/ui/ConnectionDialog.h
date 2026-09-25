// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>

#include "db/api/ConnectionConfig.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace bazashi::ui {

/// Create or edit a connection, and test it before saving.
class ConnectionDialog : public QDialog {
    Q_OBJECT

public:
    explicit ConnectionDialog(QWidget* parent = nullptr);

    void setConfig(const db::ConnectionConfig& config);
    [[nodiscard]] db::ConnectionConfig config() const;

    /// The password typed in this dialog. Never written to the workspace file;
    /// the caller hands it to the Secret Service.
    [[nodiscard]] QString password() const;
    void setPasswordPlaceholder(const QString& text);

signals:
    /// Asks the owner to test the current settings. The dialog does not open
    /// connections itself: that belongs to the layer that owns sessions.
    void testRequested(bazashi::db::ConnectionConfig config, QString password);

public slots:
    void showTestResult(bool success, const QString& message, const QString& detail = QString());
    void showTestInProgress();

private:
    void updateEnvironmentHint();
    /// Redraws the icon choices in the accent of the selected environment.
    void refreshIconChoices();
    void updateReadOnlyHint();

    QLineEdit* m_name = nullptr;
    QLineEdit* m_host = nullptr;
    QSpinBox* m_port = nullptr;
    QLineEdit* m_database = nullptr;
    QLineEdit* m_user = nullptr;
    QLineEdit* m_password = nullptr;
    QComboBox* m_sslMode = nullptr;
    /// Set once the user picks an SSL mode themselves. Until then the mode
    /// follows the host, so typing a remote address raises it -- and after,
    /// their choice is never overwritten.
    bool m_sslModeChosenByUser = false;
    QComboBox* m_environment = nullptr;
    QComboBox* m_icon = nullptr;
    QComboBox* m_passwordPolicy = nullptr;
    QCheckBox* m_readOnly = nullptr;

    QCheckBox* m_sshEnabled = nullptr;
    QLineEdit* m_sshHost = nullptr;
    QSpinBox* m_sshPort = nullptr;
    QLineEdit* m_sshUser = nullptr;
    QLineEdit* m_sshKeyFile = nullptr;
    QWidget* m_sshRows = nullptr;
    QLabel* m_sshHint = nullptr;
    QLabel* m_environmentHint = nullptr;
    QLabel* m_readOnlyHint = nullptr;
    QLabel* m_testResult = nullptr;
    QPushButton* m_testButton = nullptr;

    QString m_id;
};

} // namespace bazashi::ui
