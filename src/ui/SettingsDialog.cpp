// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SettingsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>
#include <QVBoxLayout>

#include "app/Settings.h"
#include "ui/Theme.h"

namespace bazashi::ui {

SettingsDialog::SettingsDialog(app::Settings& settings, QWidget* parent)
    : QDialog(parent),
      m_settings(settings) {
    setWindowTitle(tr("Preferences"));

    m_themeSource = new QComboBox(this);
    m_themeSource->addItem(tr("Follow the system theme"),
                           static_cast<int>(app::ThemeSource::System));
    m_themeSource->addItem(tr("Always dark"), static_cast<int>(app::ThemeSource::Dark));
    m_themeSource->addItem(tr("Always light"), static_cast<int>(app::ThemeSource::Light));

    m_themeHint = new QLabel(this);
    m_themeHint->setWordWrap(true);

    m_fontPointSize = new QSpinBox(this);
    // 0 is a real value here, not a missing one: it means "whatever the
    // typography resolved", which is where most people should stay.
    m_fontPointSize->setRange(0, app::Settings::kMaxFontPointSize);
    m_fontPointSize->setSpecialValueText(tr("Automatic"));
    m_fontPointSize->setSuffix(tr(" pt"));
    m_fontPointSize->setMaximumWidth(140);

    m_browsePageSize = new QSpinBox(this);
    m_browsePageSize->setRange(app::Settings::kMinBrowsePageSize,
                               app::Settings::kMaxBrowsePageSize);
    m_browsePageSize->setSuffix(tr(" rows"));
    m_browsePageSize->setMaximumWidth(140);

    m_confirmEveryWrite = new QCheckBox(tr("Confirm every write, not only the risky ones"), this);
    m_confirmEveryWrite->setToolTip(
        tr("Production always confirms. This adds the same prompt to ordinary writes "
           "everywhere else — useful if you keep two connections side by side, and "
           "noise if you do not."));

    m_restoreTabs = new QCheckBox(tr("Reopen the previous session's tabs on launch"), this);

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(7);
    form->addRow(tr("Theme"), m_themeSource);
    form->addRow(QString(), m_themeHint);
    form->addRow(tr("Interface size"), m_fontPointSize);
    form->addRow(tr("Rows per page"), m_browsePageSize);
    form->addRow(QString(), m_confirmEveryWrite);
    form->addRow(QString(), m_restoreTabs);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 12);
    layout->setSpacing(10);
    layout->addLayout(form);
    layout->addStretch(1);
    layout->addWidget(buttons);

    // Applied on change. m_loading guards the initial population, which would
    // otherwise write every default straight back and announce five changes.
    connect(m_themeSource, &QComboBox::currentIndexChanged, this, [this](int) {
        if (m_loading) {
            return;
        }
        m_settings.setThemeSource(
            static_cast<app::ThemeSource>(m_themeSource->currentData().toInt()));
        applyTheme();
    });
    connect(m_fontPointSize, &QSpinBox::valueChanged, this, [this](int value) {
        if (!m_loading) {
            m_settings.setFontPointSize(value);
        }
    });
    connect(m_browsePageSize, &QSpinBox::valueChanged, this, [this](int value) {
        if (!m_loading) {
            m_settings.setBrowsePageSize(value);
        }
    });
    connect(m_confirmEveryWrite, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loading) {
            m_settings.setConfirmEveryWrite(on);
        }
    });
    connect(m_restoreTabs, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loading) {
            m_settings.setRestoreTabs(on);
        }
    });

    load();
    applyTheme();
    resize(480, sizeHint().height());
}

void SettingsDialog::load() {
    m_loading = true;
    m_themeSource->setCurrentIndex(
        m_themeSource->findData(static_cast<int>(m_settings.themeSource())));
    m_fontPointSize->setValue(m_settings.fontPointSize());
    m_browsePageSize->setValue(m_settings.browsePageSize());
    m_confirmEveryWrite->setChecked(m_settings.confirmEveryWrite());
    m_restoreTabs->setChecked(m_settings.restoreTabs());
    m_loading = false;
}

void SettingsDialog::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();

    // The hint says what following the system currently resolves to, so the
    // choice is not an abstraction: it names the theme actually in use.
    const ThemeManager& manager = ThemeManager::shared();
    if (m_settings.themeSource() == app::ThemeSource::System) {
        m_themeHint->setText(manager.usingSystemTheme()
                                 ? tr("Using %1").arg(manager.sourcePath())
                                 : tr("No system theme found — using the built-in dark palette."));
    } else {
        m_themeHint->setText(tr("The system theme is ignored while this is set."));
    }
    m_themeHint->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
}

} // namespace bazashi::ui
