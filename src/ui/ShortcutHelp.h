// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>

class QLineEdit;
class QScrollArea;
class QVBoxLayout;

namespace bazashi::app {
class CommandRegistry;
}

namespace bazashi::ui {

/// Every key the application answers to, on one page.
///
/// Built from the command registry rather than written by hand, so it cannot
/// advertise a binding that does not exist or miss one that does -- which is
/// the failure mode of every hand-maintained cheat sheet.
///
/// Commands that cannot run right now are still listed, greyed: a reference
/// that hides half of itself depending on what is in focus is a reference
/// nobody trusts.
class ShortcutHelp : public QDialog {
    Q_OBJECT

public:
    explicit ShortcutHelp(const app::CommandRegistry& registry, QWidget* parent = nullptr);

    /// Narrows the list, for people who came looking for one key.
    void setFilter(const QString& text);
    /// The command ids on show, in order. For tests.
    [[nodiscard]] QStringList visibleCommandIds() const;

private:
    void rebuild();

    const app::CommandRegistry& m_registry;
    QLineEdit* m_filter = nullptr;
    QWidget* m_body = nullptr;
    QVBoxLayout* m_bodyLayout = nullptr;
    QStringList m_visible;
};

} // namespace bazashi::ui
