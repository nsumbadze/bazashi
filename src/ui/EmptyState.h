// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QWidget>

class QLabel;
class QPushButton;

namespace bazashi::ui {

/// A centred "there is nothing here yet, and here is what to do" panel.
///
/// Product principle 7: an empty state that merely looks empty makes the user
/// guess. Every one of these says what is missing, what to do about it, and
/// which key does it -- so the keyboard path is discoverable without a manual.
class EmptyState : public QWidget {
    Q_OBJECT

public:
    EmptyState(const QString& title, const QString& explanation, QWidget* parent = nullptr);

    /// Adds the primary action, with its shortcut shown next to it.
    void setAction(const QString& text, const QKeySequence& shortcut);

    void applyTheme();

protected:
    void resizeEvent(QResizeEvent* event) override;

signals:
    void actionTriggered();

private:
    QLabel* m_title = nullptr;
    QLabel* m_explanation = nullptr;
    QLabel* m_shortcut = nullptr;
    QPushButton* m_action = nullptr;
};

} // namespace bazashi::ui
