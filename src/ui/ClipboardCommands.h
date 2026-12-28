// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QPointer>
#include <QWidget>

#include "app/CommandRegistry.h"

class QMenu;

namespace bazashi::ui {
class ResultGrid;
class SqlEditor;

/// Clipboard commands share a focus target across shortcuts, menus and the palette.
class ClipboardCommands : public QObject {
    Q_OBJECT
public:
    ClipboardCommands(app::CommandRegistry& registry, QWidget* window);
    void bind(SqlEditor* editor);
    void bind(ResultGrid* grid, const QString& qualifiedTable = {});
    void addCopyActions(QMenu& menu, ResultGrid* grid);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setTarget(QWidget* target);
    [[nodiscard]] ResultGrid* selectedGrid() const;
    void copyGrid(bool headers, bool insert);
    QAction* addMenuAction(QMenu& menu, const QString& id, const QString& title = {});

    /// Null once the registry is going. The window owns both, and its own
    /// destruction moves the focus -- which lands here -- after its members,
    /// the registry among them, are gone.
    QPointer<app::CommandRegistry> m_registry;
    QWidget* m_window;
    QPointer<QWidget> m_target;
};
} // namespace bazashi::ui
