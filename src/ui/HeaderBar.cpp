// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/HeaderBar.h"

#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QToolButton>

#include "app/CommandRegistry.h"
#include "ui/ConnectionIcons.h"
#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// Nerd Font code points, each checked against the resolved font before it is
/// drawn. Nerd Font patches differ from one another, and one of these came
/// back as a tofu box on a machine whose family check had already passed.
constexpr char32_t kGlyphNewConsole = U'\uf15c';    // nf-fa-file_text
constexpr char32_t kGlyphNewConnection = U'\uf0c1'; // nf-fa-link
constexpr char32_t kGlyphPalette = U'\uf002';       // nf-fa-search

QString glyphOr(char32_t codePoint, const QString& fallback) {
    return Typography::shared().glyphOr(codePoint, fallback);
}

/// Halfway between a colour and the surface behind it. Used for disabled
/// controls, which have to read as *present but unavailable* -- an unavailable
/// control the user cannot see is one they cannot ask about.
QColor dimmed(const QColor& color, const QColor& surface) {
    // Integer channels: QColor's float accessors are float, and mixing them
    // through double round-trips for no benefit on a 0-255 value.
    const auto mix = [](int a, int b) { return (a + b) / 2; };
    return {mix(color.red(), surface.red()),
            mix(color.green(), surface.green()),
            mix(color.blue(), surface.blue())};
}

} // namespace

HeaderBar::HeaderBar(app::CommandRegistry& commands, QWidget* parent)
    : QWidget(parent),
      m_commands(commands) {
    setObjectName(QStringLiteral("headerBar"));

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 5, 8, 5);
    layout->setSpacing(8);

    m_icon = new QLabel(this);
    m_icon->setObjectName(QStringLiteral("headerIcon"));

    m_name = new QLabel(this);
    makePlain(m_name);
    m_name->setObjectName(QStringLiteral("headerName"));

    m_environment = new QLabel(this);
    m_environment->setObjectName(QStringLiteral("headerEnvironment"));

    m_target = new QLabel(this);
    makePlain(m_target);
    m_target->setObjectName(QStringLiteral("headerTarget"));

    layout->addWidget(m_icon);
    layout->addWidget(m_name);
    layout->addWidget(m_environment);
    layout->addWidget(m_target);
    layout->addStretch(1);

    m_buttons.append(addCommandButton(QStringLiteral("query.newConsole"),
                                      glyphOr(kGlyphNewConsole, tr("+ SQL"))));
    m_buttons.append(addCommandButton(QStringLiteral("connection.new"),
                                      glyphOr(kGlyphNewConnection, tr("+ DB"))));
    for (QToolButton* button : m_buttons) {
        layout->addWidget(button);
    }

    m_paletteHint = new QLabel(this);
    m_paletteHint->setObjectName(QStringLiteral("headerPaletteHint"));
    layout->addWidget(m_paletteHint);

    connect(&m_commands,
            &app::CommandRegistry::contextInvalidated,
            this,
            &HeaderBar::refreshCommandStates);

    setConnection(nullptr);
    applyTheme();
}

QToolButton* HeaderBar::addCommandButton(const QString& id, const QString& glyph) {
    auto* button = new QToolButton(this);
    button->setObjectName(QStringLiteral("headerButton"));
    button->setText(glyph);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setProperty("commandId", id);

    if (const app::Command* command = m_commands.find(id)) {
        const QString shortcut =
            QKeySequence::fromString(command->defaultShortcut, QKeySequence::PortableText)
                .toString(QKeySequence::NativeText);
        button->setToolTip(shortcut.isEmpty()
                               ? command->title
                               : QStringLiteral("%1  (%2)").arg(command->title, shortcut));
    }

    connect(button, &QToolButton::clicked, this, [this, id] {
        static_cast<void>(m_commands.invoke(id));
    });
    return button;
}

void HeaderBar::refreshCommandStates() {
    for (QToolButton* button : m_buttons) {
        button->setEnabled(m_commands.isEnabled(button->property("commandId").toString()));
    }
}

void HeaderBar::setConnection(const db::ConnectionConfig* config) {
    m_hasConnection = config != nullptr;
    if (m_hasConnection) {
        m_config = *config;
    }

    if (!m_hasConnection) {
        m_icon->clear();
        m_name->setText(tr("No connection"));
        m_environment->hide();
        m_target->clear();
        applyTheme();
        return;
    }

    const QColor accent = Palette::environmentAccent(m_config.environment);
    m_icon->setPixmap(icons::connectionIcon(m_config.icon, accent).pixmap(14, 14));
    m_name->setText(m_config.name);
    m_target->setText(m_config.displayTarget());

    // Only staging and production get a badge. Labelling development too would
    // make the badge ordinary, and an ordinary badge stops being a warning.
    if (m_config.environment == db::Environment::Development) {
        m_environment->hide();
    } else {
        m_environment->setText(QString::fromUtf8(db::toString(m_config.environment)).toUpper());
        m_environment->show();
    }

    applyTheme();
}

void HeaderBar::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();
    const Typography& type = Typography::shared();

    const QColor accent =
        m_hasConnection ? Palette::environmentAccent(m_config.environment) : palette.muted;

    setStyleSheet(
        QStringLiteral(
            "QWidget#headerBar { background: %1; border-bottom: 1px solid %2; }"
            "QLabel#headerName { color: %3; font-weight: 600; }"
            "QLabel#headerTarget { color: %4; font-family: \"%7\"; }"
            "QLabel#headerEnvironment { color: %5; border: 1px solid %5; padding: 0 5px; "
            "font-size: %8pt; font-weight: 700; }"
            "QLabel#headerPaletteHint { color: %4; border: 1px solid %2; padding: 1px 6px; }"
            "QToolButton#headerButton { color: %4; border: none; padding: 2px 7px; "
            "font-family: \"%7\"; }"
            "QToolButton#headerButton:hover { color: %6; background: %2; }"
            // Dimmed, not erased. %2 is the border colour, which is chosen to
            // disappear into the background: a disabled button drawn in it is
            // an empty gap the user cannot ask about.
            "QToolButton#headerButton:disabled { color: %9; }")
            .arg(palette.surface.name(),
                 palette.border.name(),
                 palette.foreground.name(),
                 palette.muted.name(),
                 accent.name(),
                 palette.accent.name(),
                 type.monoFamily)
            .arg(std::max(7, type.basePointSize - 2))
            .arg(dimmed(palette.muted, palette.surface).name()));

    const app::Command* palette_command = m_commands.find(QStringLiteral("view.commandPalette"));
    const QString shortcut =
        palette_command == nullptr
            ? QString()
            : QKeySequence::fromString(palette_command->defaultShortcut, QKeySequence::PortableText)
                  .toString(QKeySequence::NativeText);
    // The hint is the replacement for the menu bar's discoverability, so it
    // names the real binding rather than a generic "search" affordance.
    m_paletteHint->setText(
        shortcut.isEmpty()
            ? tr("Commands")
            : QStringLiteral("%1  %2").arg(glyphOr(kGlyphPalette, tr("Commands")), shortcut));
    refreshCommandStates();
}

} // namespace bazashi::ui
