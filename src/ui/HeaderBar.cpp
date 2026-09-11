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
    m_paletteButton = addCommandButton(QStringLiteral("view.commandPalette"), tr("Commands"));
    m_paletteButton->setObjectName(QStringLiteral("headerPaletteButton"));
    m_buttons.append(m_paletteButton);
    for (QToolButton* button : m_buttons) {
        layout->addWidget(button);
    }

    connect(&m_commands,
            &app::CommandRegistry::contextInvalidated,
            this,
            &HeaderBar::refreshCommandStates);

    setConnection(nullptr);
    applyTheme();
}

QToolButton* HeaderBar::addCommandButton(const QString& id, const QString& text) {
    auto* button = new QToolButton(this);
    button->setObjectName(QStringLiteral("headerButton"));
    button->setText(text);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setProperty("commandId", id);

    if (const app::Command* command = m_commands.find(id)) {
        button->setAccessibleName(command->title);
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

    QString sheet = QStringLiteral(
        "QWidget#headerBar { background: ${surface}; border-bottom: 1px solid ${border}; }"
        "QLabel#headerName { color: ${foreground}; font-weight: 600; }"
        "QLabel#headerTarget { color: ${muted}; font-family: \"${monoFamily}\"; }"
        "QLabel#headerEnvironment { color: ${environment}; border: 1px solid ${environment}; "
        "padding: 0 5px; font-size: ${badgeSize}pt; font-weight: 700; }"
        "QToolButton#headerPaletteButton { color: ${muted}; border: 1px solid ${border}; "
        "padding: 2px 6px; }"
        "QToolButton#headerButton { color: ${muted}; border: none; padding: 2px 7px; "
        "font-family: \"${monoFamily}\"; }"
        "QToolButton#headerButton:hover, QToolButton#headerPaletteButton:hover { "
        "color: ${accent}; background: ${border}; }"
        "QToolButton#headerPaletteButton:focus { border: 1px solid ${accent}; }"
        "QToolButton#headerButton:disabled, QToolButton#headerPaletteButton:disabled { "
        "color: ${disabled}; }");
    const QList<QPair<QString, QString>> tokens{
        {QStringLiteral("surface"), palette.surface.name()},
        {QStringLiteral("border"), palette.border.name()},
        {QStringLiteral("foreground"), palette.foreground.name()},
        {QStringLiteral("muted"), palette.muted.name()},
        {QStringLiteral("environment"), accent.name()},
        {QStringLiteral("accent"), palette.accent.name()},
        {QStringLiteral("monoFamily"), type.monoFamily},
        {QStringLiteral("badgeSize"), QString::number(std::max(7, type.basePointSize - 2))},
        {QStringLiteral("disabled"), dimmed(palette.muted, palette.surface).name()}};
    for (const auto& [name, value] : tokens) {
        sheet.replace(QStringLiteral("${") + name + QLatin1Char('}'), value);
    }
    setStyleSheet(sheet);

    const app::Command* palette_command = m_commands.find(QStringLiteral("view.commandPalette"));
    const QString shortcut =
        palette_command == nullptr
            ? QString()
            : QKeySequence::fromString(palette_command->defaultShortcut, QKeySequence::PortableText)
                  .toString(QKeySequence::NativeText);
    m_paletteButton->setText(shortcut.isEmpty() ? tr("Commands")
                                                : tr("Commands  %1").arg(shortcut));
    refreshCommandStates();
}

} // namespace bazashi::ui
