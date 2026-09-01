// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>

#include "app/WorkspaceStore.h"

class QLabel;
class QLineEdit;
class QTreeWidget;

namespace bazashi::app {
class Settings;
}

namespace bazashi::ui {

/// What was run, and when.
///
/// Says what it holds rather than implying it is complete or safe: redaction
/// is best-effort, so the dialog carries the switch that turns recording off
/// and the button that empties it. A history you cannot refuse or delete is a
/// log, and a log of somebody's SQL is not something to keep by default
/// without saying so.
class HistoryDialog : public QDialog {
    Q_OBJECT

public:
    HistoryDialog(app::WorkspaceStore& workspace,
                  app::Settings& settings,
                  QWidget* parent = nullptr);

    /// The statement the user chose, empty when they chose none.
    [[nodiscard]] QString chosenStatement() const { return m_chosen; }
    /// The rows on show, for tests.
    [[nodiscard]] QStringList rowsForTesting() const;

private:
    void rebuild();

    app::WorkspaceStore& m_workspace;
    app::Settings& m_settings;
    QString m_chosen;

    QLineEdit* m_filter = nullptr;
    QTreeWidget* m_list = nullptr;
    QLabel* m_note = nullptr;
};

} // namespace bazashi::ui
