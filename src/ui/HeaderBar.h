// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QWidget>

#include "db/api/ConnectionConfig.h"

class QLabel;
class QToolButton;

namespace bazashi::app {
class CommandRegistry;
}

namespace bazashi::ui {

/// The one strip of chrome at the top of the window.
///
/// It replaces the menu bar. A menu bar spends a row of pixels on a list of
/// verbs that the palette already enumerates and searches, so what sits there
/// instead is the thing a menu bar never told you: which database you are
/// about to type into, and whether it is production.
///
/// Discoverability is not sacrificed to do it. Every action is still a
/// registry entry with a shortcut and a place in the palette; the buttons here
/// invoke registry commands by id rather than calling into the window, so a
/// command cannot exist here and be missing from the palette.
class HeaderBar : public QWidget {
    Q_OBJECT

public:
    explicit HeaderBar(app::CommandRegistry& commands, QWidget* parent = nullptr);

    /// Shows the connection in front. Pass nothing to show the idle state.
    void setConnection(const db::ConnectionConfig* config);

    void applyTheme();

private:
    /// A flat glyph button bound to a command id. Its tooltip carries the
    /// command's own title and shortcut, so the strip stays legible without
    /// labels while remaining explainable on hover.
    QToolButton* addCommandButton(const QString& id, const QString& glyph);
    void refreshCommandStates();

    app::CommandRegistry& m_commands;
    QLabel* m_icon = nullptr;
    QLabel* m_name = nullptr;
    QLabel* m_environment = nullptr;
    QLabel* m_target = nullptr;
    QLabel* m_paletteHint = nullptr;
    QList<QToolButton*> m_buttons;
    db::ConnectionConfig m_config;
    bool m_hasConnection = false;
};

} // namespace bazashi::ui
