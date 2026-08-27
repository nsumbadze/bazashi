// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QWidget>

#include "core/Error.h"
#include "db/api/ResultChunk.h"

class QLabel;

namespace bazashi::ui {

/// The line under the grid that says what happened.
///
/// It reports three durations rather than one, because a single figure would
/// hide time spent queued behind what looks like server time.
class StatusStrip : public QWidget {
    Q_OBJECT

public:
    explicit StatusStrip(QWidget* parent = nullptr);

    void showIdle();
    void showQueued(int position);
    void showRunning();
    void showCancelling();
    void showResult(const db::CommandSummary& summary, int rowsShown);

    void applyTheme();

signals:
    /// The user clicked the error message and wants the caret moved there.
    void errorLocationRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setMessage(const QString& text, const QColor& color);

    QLabel* m_state = nullptr;
    QLabel* m_timings = nullptr;
    QLabel* m_rows = nullptr;
    QLabel* m_message = nullptr;
    bool m_messageIsClickableError = false;
};

} // namespace bazashi::ui
