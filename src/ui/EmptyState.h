// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QWidget>

class QGridLayout;
class QVBoxLayout;
class QLabel;
class QPixmap;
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

    /// A mark above the title. The empty state is the first thing anyone sees,
    /// and a page of small grey text in a large dark window reads as a failure
    /// to load rather than as a place to start.
    void setMark(const QPixmap& mark);

    /// A key and what it does. Several of these turn the empty space into a
    /// short reference instead of a void -- the keyboard paths are the ones
    /// worth learning, and this is the moment there is room to show them.
    void addHint(const QKeySequence& shortcut, const QString& description);

    /// Compact form: no mark, smaller title, tighter spacing. For the sidebar,
    /// where a full composition would compete with the one beside it.
    void setCompact(bool compact);

    void applyTheme();

protected:
    void resizeEvent(QResizeEvent* event) override;

signals:
    void actionTriggered();

private:
    struct Hint {
        QLabel* key = nullptr;
        QLabel* description = nullptr;
    };

    QLabel* m_mark = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_explanation = nullptr;
    QLabel* m_shortcut = nullptr;
    QPushButton* m_action = nullptr;
    QVBoxLayout* m_layout = nullptr;
    QGridLayout* m_hints = nullptr;
    QWidget* m_hintHolder = nullptr;
    QList<Hint> m_hintRows;
    bool m_compact = false;
};

} // namespace bazashi::ui
