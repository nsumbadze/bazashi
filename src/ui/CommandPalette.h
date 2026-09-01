// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QRect>
#include <QString>
#include <QStringList>

class QLineEdit;
class QListWidget;
class QLabel;

namespace bazashi::app {
class CommandRegistry;
}

namespace bazashi::ui {

/// Fuzzy search over the command registry, opened with Ctrl+Shift+P.
///
/// The palette is generated from the registry rather than from a second list,
/// so a command cannot be reachable from the menu bar and missing here. It
/// shows disabled commands, dimmed and unselectable: hiding them would make an
/// existing command look as though it does not exist, which is the one thing a
/// search over every command must never do.
class CommandPalette : public QDialog {
    Q_OBJECT

public:
    explicit CommandPalette(app::CommandRegistry& registry, QWidget* parent = nullptr);

    /// Clears the filter, re-reads enablement and shows the palette centred on
    /// the parent window.
    void openPalette();

    /// The filter text. Exposed so tests can drive the palette without
    /// simulating keystrokes into a modal dialog.
    void setFilter(const QString& text);

    [[nodiscard]] QStringList visibleCommandIds() const;

    /// The list area, in palette coordinates. Exposed so a test can look at
    /// what the row delegate painted without also picking up the search field.
    [[nodiscard]] QRect rowsRect() const;
    [[nodiscard]] QString currentCommandId() const;

    /// Invokes the highlighted command and closes. False when nothing is
    /// highlighted or the command turned out to be disabled.
    bool acceptCurrent();

    void applyTheme();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void rebuild();
    void applySearchColours();
    void selectFirstEnabled();
    /// Moves the highlight by `delta` rows, skipping commands that cannot run
    /// and stopping at the ends.
    void moveSelection(int delta);

    app::CommandRegistry& m_registry;
    QLineEdit* m_search = nullptr;
    QListWidget* m_list = nullptr;
    QLabel* m_empty = nullptr;
};

} // namespace bazashi::ui
