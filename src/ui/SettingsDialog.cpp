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
#include "bazashi/branding.h"
#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {

SettingsDialog::SettingsDialog(app::Settings& settings, QWidget* parent)
    : QDialog(parent),
      m_settings(settings) {
    setWindowTitle(tr("Preferences"));

    // One list rather than a source combo plus a theme combo: "which theme" is
    // a single decision, and splitting it into two controls where one only
    // matters given the other is two controls to reason about.
    m_themeSource = new QComboBox(this);
    m_themeSource->addItem(tr("Follow the system theme"), QString());
    m_themeSource->addItem(tr("Always dark"), QStringLiteral(":dark"));
    m_themeSource->addItem(tr("Always light"), QStringLiteral(":light"));

    // Shipped palettes come first and are always there. Most Linux desktops
    // are not Omarchy, and a preferences dialog whose theme list is empty
    // everywhere else is a preference the user cannot exercise.
    m_themeSource->insertSeparator(m_themeSource->count());
    for (const ThemeManager::ThemeChoice& choice : ThemeManager::builtInThemes()) {
        m_themeSource->addItem(choice.label, choice.name);
    }

    const QList<ThemeManager::ThemeChoice> installed = ThemeManager::availableThemes();
    if (!installed.isEmpty()) {
        m_themeSource->insertSeparator(m_themeSource->count());
        for (const ThemeManager::ThemeChoice& choice : installed) {
            // Stored by directory name, not by position: the list changes when
            // a theme is installed, and an index would then mean a different
            // theme than the one that was chosen.
            m_themeSource->addItem(choice.label, choice.name);
        }
    }

    m_themeHint = new QLabel(this);
    makePlain(m_themeHint);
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
    m_restoreTabs->setObjectName(QStringLiteral("restoreTabs"));
    m_restoreTabs->setToolTip(tr("Requires remembering SQL editor contents."));

    m_rememberSqlEditorContents = new QCheckBox(tr("Remember SQL editor contents"), this);
    m_rememberSqlEditorContents->setObjectName(QStringLiteral("rememberSqlEditorContents"));
    m_editorContentsHint =
        new QLabel(tr("Editor text is saved as written. Turning this off removes saved tabs. "
                      "History is separate. Previously saved text may remain in workspace journals "
                      "or backups; this does not erase those copies."),
                   this);
    m_editorContentsHint->setWordWrap(true);

    m_keepHistory = new QCheckBox(tr("Keep a history of statements"), this);
    m_keepHistory->setObjectName(QStringLiteral("keepHistory"));
    m_keepHistory->setToolTip(
        tr("Passwords in known forms are removed before anything is written, but no such "
           "filter is complete. Off is a supported answer, and the history can be cleared."));

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(7);
    form->addRow(tr("Theme"), m_themeSource);
    form->addRow(QString(), m_themeHint);
    form->addRow(tr("Interface size"), m_fontPointSize);
    form->addRow(tr("Rows per page"), m_browsePageSize);
    form->addRow(QString(), m_confirmEveryWrite);
    form->addRow(QString(), m_rememberSqlEditorContents);
    form->addRow(QString(), m_editorContentsHint);
    form->addRow(QString(), m_restoreTabs);
    form->addRow(QString(), m_keepHistory);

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
        const QString choice = m_themeSource->currentData().toString();
        if (choice == QStringLiteral(":dark")) {
            m_settings.setThemeName({});
            m_settings.setThemeSource(app::ThemeSource::Dark);
        } else if (choice == QStringLiteral(":light")) {
            m_settings.setThemeName({});
            m_settings.setThemeSource(app::ThemeSource::Light);
        } else if (choice.isEmpty()) {
            m_settings.setThemeName({});
            m_settings.setThemeSource(app::ThemeSource::System);
        } else {
            m_settings.setThemeName(choice);
        }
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
    connect(m_rememberSqlEditorContents, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_loading) {
            m_settings.setRememberSqlEditorContents(on);
            m_restoreTabs->setEnabled(on);
        }
    });

    connect(m_keepHistory, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading) {
            return;
        }
        m_settings.setKeepHistory(on);
    });

    load();
    applyTheme();
    resize(480, sizeHint().height());
}

void SettingsDialog::load() {
    m_loading = true;
    QString selected;
    switch (m_settings.themeSource()) {
    case app::ThemeSource::Dark:
        selected = QStringLiteral(":dark");
        break;
    case app::ThemeSource::Light:
        selected = QStringLiteral(":light");
        break;
    case app::ThemeSource::Named:
        selected = m_settings.themeName();
        break;
    case app::ThemeSource::System:
        break;
    }
    const int index = m_themeSource->findData(selected);
    // A theme that has been uninstalled since it was chosen is no longer in
    // the list; following the system is the honest fallback.
    m_themeSource->setCurrentIndex(index >= 0 ? index : 0);
    m_fontPointSize->setValue(m_settings.fontPointSize());
    m_browsePageSize->setValue(m_settings.browsePageSize());
    m_confirmEveryWrite->setChecked(m_settings.confirmEveryWrite());
    m_restoreTabs->setChecked(m_settings.restoreTabs());
    m_restoreTabs->setEnabled(m_settings.rememberSqlEditorContents());
    m_rememberSqlEditorContents->setChecked(m_settings.rememberSqlEditorContents());
    m_keepHistory->setChecked(m_settings.keepHistory());
    m_loading = false;
}

void SettingsDialog::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();

    // The hint says what following the system currently resolves to, so the
    // choice is not an abstraction: it names the theme actually in use.
    const ThemeManager& manager = ThemeManager::shared();
    switch (m_settings.themeSource()) {
    case app::ThemeSource::System:
        // Without Omarchy the fallback is Omarchy's own default theme, and
        // the hint names it, so the choice reads as what it is.
        m_themeHint->setText(
            manager.usingSystemTheme()
                ? tr("Using %1").arg(manager.sourcePath())
                : tr("No Omarchy theme found — using %1, Omarchy's default.")
                      .arg(ThemeManager::displayName(ThemeManager::defaultThemeName().mid(1))));
        break;
    case app::ThemeSource::Named: {
        // A shipped palette needs no files, so "switching your desktop's
        // theme" is not the right sentence for one.
        const QString name = m_settings.themeName();
        const bool shipped = name.startsWith(QLatin1Char(':'));
        m_themeHint->setText(
            shipped ? tr("A palette that ships with %1, so it looks the same on any desktop.")
                          .arg(QString::fromUtf8(branding::kDisplayName))
                    : tr("Pinned to “%1”. Switching your desktop's theme will not change it.")
                          .arg(name));
        break;
    }
    case app::ThemeSource::Dark:
    case app::ThemeSource::Light:
        m_themeHint->setText(tr("The system theme is ignored while this is set."));
        break;
    }
    m_themeHint->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
    m_editorContentsHint->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
}

} // namespace bazashi::ui
