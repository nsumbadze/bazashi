// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <vector>

namespace bazashi::app {

/// Where a command appears in the menu bar, and how the palette groups it.
enum class CommandCategory : std::uint8_t {
    Connection,
    Query,
    View,
};

[[nodiscard]] QString toString(CommandCategory category);

/// One user-invocable action, described once.
///
/// Menus, context menus, the palette and the shortcut editor that Phase 6 will
/// add are all generated from these entries. A command wired straight to a
/// QAction would be invisible to the palette, and one wired only to the palette
/// would be undiscoverable -- the registry exists so that neither can happen by
/// omission.
struct Command {
    /// Stable across releases: shortcuts are persisted against it. Renaming an
    /// id silently drops the user's binding, so ids are not display text.
    QString id;
    QString title;
    CommandCategory category = CommandCategory::View;

    /// Portable text, e.g. "Ctrl+Shift+P". Text rather than a QKeySequence
    /// because this layer links no Qt GUI, and because a shortcut editor has
    /// to write this exact form into the workspace anyway.
    QString defaultShortcut;

    /// Further bindings that invoke the same command. Menus and the palette
    /// show `defaultShortcut` only; these exist so a habit from another client
    /// keeps working without a second command doing the same thing.
    QStringList alternateShortcuts;

    /// Whether the command can run right now. An empty function means always.
    std::function<bool()> isEnabled;

    /// What the command does. A command without one is a bug, and add()
    /// refuses it rather than presenting a menu entry that does nothing.
    std::function<void()> invoke;
};

/// The single list of commands, and the signal that says re-ask enablement.
///
/// Enablement is a function rather than a stored flag on purpose: a flag has to
/// be updated from every place that could change it, and the one place that
/// forgets is the one that leaves Run greyed out with a connection open.
class CommandRegistry : public QObject {
    Q_OBJECT

public:
    explicit CommandRegistry(QObject* parent = nullptr);

    /// Registers a command. False when the id is empty, already taken, or the
    /// command has nothing to invoke.
    bool add(Command command);

    [[nodiscard]] const std::vector<Command>& commands() const noexcept { return m_commands; }
    [[nodiscard]] const Command* find(const QString& id) const;

    /// Unknown ids are disabled rather than enabled: a typo in an id should
    /// present a dead menu entry, not one that crashes when clicked.
    [[nodiscard]] bool isEnabled(const QString& id) const;

    /// Runs the command if it exists and is enabled. False otherwise, having
    /// done nothing -- the palette and the menus both rely on this being the
    /// only gate, so a disabled command cannot be reached by any route.
    ///
    /// const because invoking changes the application, not the registry. The
    /// list of commands is the same before and after.
    [[nodiscard]] bool invoke(const QString& id) const;

public slots:
    /// Announces that focus, connections or execution state moved, so every
    /// generated menu item and palette row re-asks isEnabled().
    void contextChanged();

signals:
    void contextInvalidated();

private:
    std::vector<Command> m_commands;
};

} // namespace bazashi::app
