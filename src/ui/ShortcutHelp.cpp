// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ShortcutHelp.h"

#include <QDialogButtonBox>
#include <QGridLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <map>

#include "app/CommandRegistry.h"
#include "ui/ModalDismiss.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

QString nativeShortcut(const QString& portable) {
    if (portable.isEmpty()) {
        return {};
    }
    return QKeySequence::fromString(portable, QKeySequence::PortableText)
        .toString(QKeySequence::NativeText);
}

} // namespace

ShortcutHelp::ShortcutHelp(const app::CommandRegistry& registry, QWidget* parent)
    : QDialog(parent),
      m_registry(registry) {
    setWindowTitle(tr("Keys"));

    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter…"));
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString&) { rebuild(); });

    m_body = new QWidget(this);
    m_bodyLayout = new QVBoxLayout(m_body);
    m_bodyLayout->setContentsMargins(0, 0, 0, 0);
    m_bodyLayout->setSpacing(14);

    auto* scroll = new QScrollArea(this);
    scroll->setWidget(m_body);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 12);
    layout->setSpacing(10);
    layout->addWidget(m_filter);
    layout->addWidget(scroll, 1);
    layout->addWidget(buttons);

    rebuild();
    resize(560, 560);
    dismissOnOutsideClick(this);
}

void ShortcutHelp::setFilter(const QString& text) {
    m_filter->setText(text);
}

QStringList ShortcutHelp::visibleCommandIds() const {
    return m_visible;
}

void ShortcutHelp::rebuild() {
    while (QLayoutItem* item = m_bodyLayout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_visible.clear();

    const QString query = m_filter->text().trimmed();
    const Palette& palette = ThemeManager::shared().palette();

    // Grouped by the registry's own categories, in their declared order, so
    // the page reads the way the menus and the palette do.
    std::map<int, QList<const app::Command*>> grouped;
    for (const app::Command& command : m_registry.commands()) {
        const QString keys = nativeShortcut(command.defaultShortcut);
        if (!query.isEmpty() && !command.title.contains(query, Qt::CaseInsensitive) &&
            !keys.contains(query, Qt::CaseInsensitive)) {
            continue;
        }
        grouped[static_cast<int>(command.category)].append(&command);
    }

    for (const auto& [category, commands] : grouped) {
        auto* heading =
            new QLabel(app::toString(static_cast<app::CommandCategory>(category)), m_body);
        heading->setObjectName(QStringLiteral("panelTitle"));
        m_bodyLayout->addWidget(heading);

        auto* grid = new QGridLayout;
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(16);
        grid->setVerticalSpacing(4);
        grid->setColumnStretch(0, 1);

        int row = 0;
        for (const app::Command* command : commands) {
            const bool enabled = m_registry.isEnabled(command->id);

            auto* title = new QLabel(command->title, m_body);
            // Listed but dimmed rather than hidden. A reference that shows
            // half of itself depending on what happens to be in focus is one
            // nobody trusts to be complete.
            title->setStyleSheet(QStringLiteral("color: %1;")
                                     .arg((enabled ? palette.foreground : palette.muted).name()));

            QStringList keys;
            const QString primary = nativeShortcut(command->defaultShortcut);
            if (!primary.isEmpty()) {
                keys.append(primary);
            }
            for (const QString& alternate : command->alternateShortcuts) {
                const QString native = nativeShortcut(alternate);
                if (!native.isEmpty()) {
                    keys.append(native);
                }
            }

            auto* binding =
                new QLabel(keys.isEmpty() ? tr("—") : keys.join(QStringLiteral("   ")), m_body);
            binding->setObjectName(QStringLiteral("shortcutKeys"));
            binding->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            binding->setTextInteractionFlags(Qt::TextSelectableByMouse);

            grid->addWidget(title, row, 0);
            grid->addWidget(binding, row, 1);
            ++row;
            m_visible.append(command->id);
        }

        auto* block = new QWidget(m_body);
        block->setLayout(grid);
        m_bodyLayout->addWidget(block);
    }

    if (m_visible.isEmpty()) {
        m_bodyLayout->addWidget(new QLabel(tr("No command matches that."), m_body));
    }
    m_bodyLayout->addStretch(1);
}

} // namespace bazashi::ui
