// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/CommandRegistry.h"

#include <algorithm>

namespace bazashi::app {

QString toString(CommandCategory category) {
    switch (category) {
    case CommandCategory::Connection:
        return QStringLiteral("Connection");
    case CommandCategory::Query:
        return QStringLiteral("Query");
    case CommandCategory::View:
        return QStringLiteral("View");
    }
    return QStringLiteral("View");
}

CommandRegistry::CommandRegistry(QObject* parent)
    : QObject(parent) {}

bool CommandRegistry::add(Command command) {
    if (command.id.isEmpty() || !command.invoke) {
        return false;
    }
    if (find(command.id) != nullptr) {
        return false;
    }
    m_commands.push_back(std::move(command));
    return true;
}

const Command* CommandRegistry::find(const QString& id) const {
    const auto it =
        std::ranges::find_if(m_commands, [&id](const Command& c) { return c.id == id; });
    return it == m_commands.end() ? nullptr : &*it;
}

bool CommandRegistry::isEnabled(const QString& id) const {
    const Command* command = find(id);
    if (command == nullptr) {
        return false;
    }
    return !command->isEnabled || command->isEnabled();
}

bool CommandRegistry::invoke(const QString& id) const {
    const Command* command = find(id);
    if (command == nullptr || (command->isEnabled && !command->isEnabled())) {
        return false;
    }
    // Copied before the call: invoking a command may open a dialog that
    // registers further commands, and a vector that reallocates would leave
    // this reference dangling mid-invocation.
    const std::function<void()> action = command->invoke;
    action();
    return true;
}

void CommandRegistry::contextChanged() {
    emit contextInvalidated();
}

} // namespace bazashi::app
