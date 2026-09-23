// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ConnectionDialog.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>

#include "app/SecretStore.h"
#include "ui/ConnectionIcons.h"
#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {

using app::SecretStore;

ConnectionDialog::ConnectionDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Connection"));
    setModal(true);

    m_name = new QLineEdit(this);
    m_name->setPlaceholderText(tr("Local development"));

    m_host = new QLineEdit(QStringLiteral("127.0.0.1"), this);

    m_port = new QSpinBox(this);
    m_port->setRange(1, 65535);
    m_port->setValue(5432);

    m_database = new QLineEdit(this);
    m_user = new QLineEdit(this);

    m_password = new QLineEdit(this);
    // NoEcho, not Password. A row of dots is a live readout of how long the
    // password is, which is exactly the thing a shoulder-surfer wants and the
    // one piece of it we can withhold for free. The reveal action below is how
    // the user checks what they typed -- a deliberate act, rather than a leak
    // that happens whether they want it or not.
    m_password->setEchoMode(QLineEdit::NoEcho);

    auto* reveal = new QAction(this);
    reveal->setCheckable(true);
    reveal->setToolTip(tr("Show the password"));
    const Typography& type = Typography::shared();
    const QString hiddenGlyph = type.glyphOr(U'\uf070', tr("show")); // nf-fa-eye_slash
    const QString shownGlyph = type.glyphOr(U'\uf06e', tr("hide"));  // nf-fa-eye
    reveal->setText(hiddenGlyph);
    m_password->addAction(reveal, QLineEdit::TrailingPosition);

    connect(reveal, &QAction::toggled, this, [this, reveal, hiddenGlyph, shownGlyph](bool shown) {
        m_password->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::NoEcho);
        reveal->setText(shown ? shownGlyph : hiddenGlyph);
        reveal->setToolTip(shown ? tr("Hide the password") : tr("Show the password"));
    });
    // Says where the password actually goes, including when that is nowhere.
    // A dialog that promises a keyring on a machine without one would be
    // lying, and the user would only find out when it stopped remembering.
    m_password->setPlaceholderText(
        SecretStore::shared().isAvailable()
            ? tr("Stored in your system keyring, outside the bazashi workspace")
            : tr("No system keyring found — you will be asked each session"));

    m_sslMode = new QComboBox(this);
    m_sslMode->addItem(tr("disable"), static_cast<int>(db::SslMode::Disable));
    m_sslMode->addItem(tr("allow"), static_cast<int>(db::SslMode::Allow));
    m_sslMode->addItem(tr("prefer"), static_cast<int>(db::SslMode::Prefer));
    m_sslMode->addItem(tr("require"), static_cast<int>(db::SslMode::Require));
    m_sslMode->addItem(tr("verify-ca"), static_cast<int>(db::SslMode::VerifyCa));
    m_sslMode->addItem(tr("verify-full"), static_cast<int>(db::SslMode::VerifyFull));
    m_sslMode->setCurrentIndex(2);

    m_environment = new QComboBox(this);
    m_environment->addItem(tr("Development"), static_cast<int>(db::Environment::Development));
    m_environment->addItem(tr("Staging"), static_cast<int>(db::Environment::Staging));
    m_environment->addItem(tr("Production"), static_cast<int>(db::Environment::Production));

    // Optional by design: a connection with no icon chosen still gets the
    // default one, so the sidebar never has a row that is missing something
    // its neighbours have.
    m_icon = new QComboBox(this);
    for (const QString& name : icons::connectionIconNames()) {
        m_icon->addItem(icons::connectionIconLabel(name), name);
    }

    // Where the password is kept is the user's call, not ours. A keyring entry
    // on a laptop you own is convenient; on a shared machine it is a
    // liability, and "never" is a legitimate answer.
    m_passwordPolicy = new QComboBox(this);
    m_passwordPolicy->addItem(tr("In the system keyring"),
                              static_cast<int>(db::PasswordPolicy::Forever));
    m_passwordPolicy->addItem(tr("Until bazashi quits"),
                              static_cast<int>(db::PasswordPolicy::UntilRestart));
    m_passwordPolicy->addItem(tr("Never — ask every time"),
                              static_cast<int>(db::PasswordPolicy::Never));
    m_passwordPolicy->setToolTip(
        tr("“Until bazashi quits” keeps it in memory only and writes it nowhere."));

    m_environmentHint = new QLabel(this);
    m_environmentHint->setWordWrap(true);
    m_environmentHint->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);

    m_readOnly = new QCheckBox(tr("Read-only"), this);
    m_readOnlyHint = new QLabel(this);
    m_readOnlyHint->setWordWrap(true);
    // A word-wrapped label reports a height-for-width that a form layout
    // routinely under-allocates, which clipped the last line of this hint.
    m_readOnlyHint->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);

    m_testResult = new QLabel(this);
    m_testResult->setWordWrap(true);
    m_testResult->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // This label shows a failed connection's message, which is partly the
    // server's own text. Qt::AutoText would render markup in it, and an
    // <img src="http://elsewhere/x"> in a server's error is an outbound
    // request from this machine to a host the server chose.
    makePlain(m_testResult);

    auto* form = new QFormLayout;
    form->addRow(tr("Name"), m_name);
    form->addRow(tr("Host"), m_host);
    // The port is four characters wide; a field stretched to the dialog's full
    // width tells the user to expect something longer.
    m_port->setMaximumWidth(110);
    form->addRow(tr("Port"), m_port);
    form->addRow(tr("Database"), m_database);
    form->addRow(tr("User"), m_user);
    form->addRow(tr("Password"), m_password);
    form->addRow(tr("Remember it"), m_passwordPolicy);
    form->addRow(tr("SSL mode"), m_sslMode);
    form->addRow(tr("Environment"), m_environment);
    form->addRow(tr("Icon"), m_icon);
    form->addRow(QString(), m_environmentHint);
    form->addRow(QString(), m_readOnly);
    form->addRow(QString(), m_readOnlyHint);

    m_sshEnabled = new QCheckBox(tr("Reach the database through an SSH tunnel"), this);

    m_sshHost = new QLineEdit(this);
    m_sshHost->setPlaceholderText(tr("jump host"));
    m_sshPort = new QSpinBox(this);
    m_sshPort->setRange(1, 65535);
    m_sshPort->setValue(22);
    m_sshPort->setMaximumWidth(120);
    m_sshUser = new QLineEdit(this);
    m_sshUser->setPlaceholderText(tr("your account on the jump host"));
    m_sshKeyFile = new QLineEdit(this);
    m_sshKeyFile->setPlaceholderText(tr("leave empty to use your SSH agent"));

    // Said in the dialog, because it is the question everyone asks next and
    // because the absence of a password box is a decision, not an oversight.
    m_sshHint =
        new QLabel(tr("Your SSH agent, or a key file. There is no password box on purpose: a "
                      "password on an ssh command line is readable by every account on this "
                      "machine. Host keys are checked, so the jump host must already be in "
                      "your known_hosts."),
                   this);
    m_sshHint->setWordWrap(true);

    auto* sshForm = new QFormLayout;
    sshForm->setContentsMargins(0, 0, 0, 0);
    sshForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    sshForm->setHorizontalSpacing(12);
    sshForm->setVerticalSpacing(7);
    sshForm->addRow(tr("SSH host"), m_sshHost);
    sshForm->addRow(tr("SSH port"), m_sshPort);
    sshForm->addRow(tr("SSH user"), m_sshUser);
    sshForm->addRow(tr("Key file"), m_sshKeyFile);
    sshForm->addRow(QString(), m_sshHint);

    m_sshRows = new QWidget(this);
    m_sshRows->setLayout(sshForm);
    m_sshRows->setVisible(false);
    connect(m_sshEnabled, &QCheckBox::toggled, this, [this](bool on) {
        m_sshRows->setVisible(on);
        adjustSize();
    });

    form->addRow(QString(), m_sshEnabled);
    form->addRow(QString(), m_sshRows);
    // An empty hint takes no space. Reserving a row for text that is not
    // there leaves a gap the user reads as a missing field.
    m_readOnlyHint->setVisible(false);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    m_testButton = buttons->addButton(tr("Test connection"), QDialogButtonBox::ActionRole);

    // Three buttons that looked identical, with an accent outline that moved
    // to whichever one had focus. Saving is what the dialog is for, so it is
    // filled and it is the default; the other two stop claiming to be the
    // default the moment they are tabbed to.
    QPushButton* save = buttons->button(QDialogButtonBox::Save);
    save->setProperty("primary", true);
    save->setDefault(true);
    save->setAutoDefault(true);
    buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    m_testButton->setAutoDefault(false);

    // Fields keep a comfortable rhythm; the hints sit directly under what they
    // describe rather than being pushed to the bottom of the dialog by a
    // stretch, which left a hand's width of empty green in the middle of it.
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(7);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 12);
    layout->setSpacing(10);
    layout->addLayout(form);
    layout->addWidget(m_testResult);
    layout->addStretch(1);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_testButton, &QPushButton::clicked, this, [this] {
        emit testRequested(config(), password());
    });

    // The icons are tinted with the environment accent, so changing the
    // environment repaints them: what the picker shows is what the sidebar
    // will show, including the production red.
    connect(m_environment, &QComboBox::currentIndexChanged, this, [this](int) {
        refreshIconChoices();
    });
    connect(m_environment, &QComboBox::currentIndexChanged, this, [this](int) {
        updateEnvironmentHint();
        // Production defaults to read-only. The user can untick it, but they
        // have to do so deliberately.
        if (config().environment == db::Environment::Production) {
            m_readOnly->setChecked(true);
        }
    });
    connect(m_readOnly, &QCheckBox::toggled, this, [this](bool) { updateReadOnlyHint(); });
    connect(
        m_sslMode, &QComboBox::currentIndexChanged, this, [this](int) { updateEnvironmentHint(); });
    // Any *user* interaction with the combo pins it. currentIndexChanged also
    // fires when the host field moves it, which must not count as a choice.
    connect(m_sslMode, &QComboBox::activated, this, [this](int) { m_sslModeChosenByUser = true; });

    // A new connection to somewhere off this machine starts on `require`.
    // libpq's `prefer` tries TLS and then silently continues without it, so a
    // downgrade needs no more than a server that declines.
    connect(m_host, &QLineEdit::textChanged, this, [this](const QString& host) {
        if (m_sslModeChosenByUser) {
            return;
        }
        const int index = m_sslMode->findData(static_cast<int>(db::defaultSslModeFor(host)));
        if (index >= 0) {
            m_sslMode->setCurrentIndex(index);
        }
    });

    // Drawn once at construction as well as on every environment change: a
    // fresh dialog was showing the icon names with no icons beside them.
    refreshIconChoices();
    updateEnvironmentHint();
    updateReadOnlyHint();
    m_testResult->setVisible(false);
    // Sized to the form rather than to a guess: a dialog with eight fields and
    // 200px of nothing under them reads as unfinished.
    setSizeGripEnabled(false);
    resize(560, sizeHint().height() + 40);
}

void ConnectionDialog::refreshIconChoices() {
    const auto environment = static_cast<db::Environment>(m_environment->currentData().toInt());
    QColor tint = Palette::developmentAccent();
    if (environment == db::Environment::Staging) {
        tint = Palette::stagingAccent();
    } else if (environment == db::Environment::Production) {
        tint = Palette::productionAccent();
    }

    for (int row = 0; row < m_icon->count(); ++row) {
        m_icon->setItemIcon(row, icons::connectionIcon(m_icon->itemData(row).toString(), tint));
    }
}

void ConnectionDialog::updateEnvironmentHint() {
    const Palette& palette = ThemeManager::shared().palette();
    const db::Environment environment = config().environment;

    QColor color = Palette::developmentAccent();
    QString text = tr("Ordinary development database.");

    if (environment == db::Environment::Staging) {
        color = Palette::stagingAccent();
        text = tr("Staging. Tabs on this connection are tinted amber.");
    } else if (environment == db::Environment::Production) {
        color = Palette::productionAccent();
        text = tr("Production. Tabs are tinted red, the window title says so, and "
                  "destructive statements always ask first.");
    }

    // Three distinct states, said precisely, because "use SSL" is not one
    // decision:
    //
    //   disable/allow/prefer  may end up unencrypted, and say nothing when
    //                         they do.
    //   require               encrypted, but the server is not authenticated:
    //                         anyone who can redirect the connection can
    //                         present a certificate of their own.
    //   verify-ca/verify-full checked against a CA, and for verify-full the
    //                         hostname as well.
    //
    // Note what is deliberately *not* claimed: with SCRAM the password itself
    // is not sent in the clear even without TLS. What an unencrypted
    // connection exposes is the authentication exchange and every row after
    // it, which is quite bad enough without overstating it.
    const db::SslMode ssl = config().sslMode;
    if (environment != db::Environment::Development) {
        const bool mayBeUnencrypted =
            ssl == db::SslMode::Disable || ssl == db::SslMode::Allow || ssl == db::SslMode::Prefer;
        if (mayBeUnencrypted) {
            color = palette.warning;
            text += QStringLiteral("\n") +
                    tr("SSL mode “%1” may connect without encryption, and will not say so when "
                       "it does. The authentication exchange and every row are then readable "
                       "by anyone on the network.")
                        .arg(QString::fromUtf8(db::toLibpqValue(ssl)));
        } else if (ssl == db::SslMode::Require) {
            text += QStringLiteral("\n") +
                    tr("“require” encrypts but does not check who answered. Use “verify-full” "
                       "to authenticate the server as well.");
        }
    }

    m_environmentHint->setText(text);
    m_environmentHint->setStyleSheet(QStringLiteral("color: %1;").arg(color.name()));
}

void ConnectionDialog::updateReadOnlyHint() {
    const Palette& palette = ThemeManager::shared().palette();

    if (!m_readOnly->isChecked()) {
        m_readOnlyHint->clear();
        m_readOnlyHint->setVisible(false);
        return;
    }
    m_readOnlyHint->setVisible(true);

    // Said plainly, because overstated safety is worse than none. This is the
    // same claim ADR-0008 makes, in the place the user decides.
    m_readOnlyHint->setText(
        tr("Writes are refused by the server for this session, and the setting is "
           "re-applied before every statement. It is not absolute: a statement can "
           "turn it off for its own session. Only a read-only database role is a "
           "guarantee."));
    m_readOnlyHint->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
}

void ConnectionDialog::setConfig(const db::ConnectionConfig& config) {
    m_id = config.id;
    m_name->setText(config.name);
    m_host->setText(config.host);
    m_port->setValue(config.port);
    m_database->setText(config.database);
    m_user->setText(config.user);
    m_sslMode->setCurrentIndex(m_sslMode->findData(static_cast<int>(config.sslMode)));
    // An existing connection keeps the mode it was saved with, whatever the
    // host now says: silently raising it on load would change what a saved
    // connection does without anyone asking.
    m_sslModeChosenByUser = true;
    m_environment->setCurrentIndex(m_environment->findData(static_cast<int>(config.environment)));
    // An unknown name -- from a workspace written by a newer release -- falls
    // back to the default rather than clearing the user's choice silently.
    m_passwordPolicy->setCurrentIndex(
        m_passwordPolicy->findData(static_cast<int>(config.passwordPolicy)));

    const int iconRow = m_icon->findData(config.icon);
    m_icon->setCurrentIndex(iconRow >= 0 ? iconRow : 0);
    refreshIconChoices();
    m_readOnly->setChecked(config.readOnly);
    m_sshEnabled->setChecked(config.sshEnabled);
    m_sshRows->setVisible(config.sshEnabled);
    m_sshHost->setText(config.sshHost);
    m_sshPort->setValue(config.sshPort);
    m_sshUser->setText(config.sshUser);
    m_sshKeyFile->setText(config.sshKeyFile);
    updateEnvironmentHint();
    updateReadOnlyHint();
}

db::ConnectionConfig ConnectionDialog::config() const {
    db::ConnectionConfig config;
    config.id = m_id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : m_id;
    config.name = m_name->text().trimmed().isEmpty()
                      ? QStringLiteral("%1/%2").arg(m_host->text(), m_database->text())
                      : m_name->text().trimmed();
    config.host = m_host->text().trimmed();
    config.port = m_port->value();
    config.database = m_database->text().trimmed();
    config.user = m_user->text().trimmed();
    config.sslMode = static_cast<db::SslMode>(m_sslMode->currentData().toInt());
    config.environment = static_cast<db::Environment>(m_environment->currentData().toInt());
    config.icon = m_icon->currentData().toString();
    config.passwordPolicy =
        static_cast<db::PasswordPolicy>(m_passwordPolicy->currentData().toInt());
    config.readOnly = m_readOnly->isChecked();
    config.sshEnabled = m_sshEnabled->isChecked();
    config.sshHost = m_sshHost->text().trimmed();
    config.sshPort = m_sshPort->value();
    config.sshUser = m_sshUser->text().trimmed();
    config.sshKeyFile = m_sshKeyFile->text().trimmed();
    return config;
}

QString ConnectionDialog::password() const {
    return m_password->text();
}

void ConnectionDialog::setPasswordPlaceholder(const QString& text) {
    m_password->setPlaceholderText(text);
}

void ConnectionDialog::showTestInProgress() {
    const Palette& palette = ThemeManager::shared().palette();
    m_testButton->setEnabled(false);
    m_testResult->setText(tr("Connecting…"));
    m_testResult->setToolTip(QString());
    m_testResult->setVisible(true);
    m_testResult->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
}

void ConnectionDialog::showTestResult(bool success, const QString& message, const QString& detail) {
    const Palette& palette = ThemeManager::shared().palette();
    m_testButton->setEnabled(true);
    m_testResult->setText(message);
    // Tooltips are always rich text, so the server's own words are escaped on
    // the way in; the label itself was made plain when it was built.
    m_testResult->setToolTip(detail.isEmpty() ? QString() : escapeForTooltip(detail));
    m_testResult->setVisible(true);
    m_testResult->setStyleSheet(
        QStringLiteral("color: %1;").arg(success ? palette.success.name() : palette.error.name()));
}

} // namespace bazashi::ui
