// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QPlainTextEdit>

#include <optional>

#include "core/Error.h"
#include "core/QuerySourceSpan.h"

class QCompleter;
class QPaintEvent;
class QResizeEvent;

namespace bazashi::ui {

class SqlHighlighter;

/// The SQL editor: a plain text edit with line numbers, a current-line
/// highlight, and the two keystrokes that matter.
class SqlEditor : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit SqlEditor(QWidget* parent = nullptr);

    /// The statement to run, per the rule in docs/02-interaction-model.md:
    /// the selection if there is one, otherwise the statement under the cursor.
    /// The span it returns carries everything needed to map a server error
    /// position back to a caret.
    [[nodiscard]] std::optional<core::QuerySourceSpan> statementToRun() const;

    /// Marks the position an error points at, and puts the caret there.
    void showErrorAt(const core::SourceLocation& location);
    void clearErrorMarker();

    void applyTheme();

    /// Lets the editor stand aside while a completion popup is open: Enter,
    /// Tab and Escape belong to the list then, not to the text.
    void setCompleter(QCompleter* completer);
    /// The highlighter re-scans every block it touches; on a file of tens of
    /// megabytes that is seconds of frozen window on open and on every paste.
    void setHighlighting(bool on);
    [[nodiscard]] bool isHighlighting() const;

    [[nodiscard]] int lineNumberAreaWidth() const;
    void paintLineNumbers(QPaintEvent* event);

signals:
    void runRequested();
    void cancelRequested();

protected:
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateFontMetrics();
    void updateLineNumberAreaWidth();
    void updateLineNumberArea(const QRect& rect, int dy);
    void updateExtraSelections();

    QWidget* m_lineNumberArea = nullptr;
    SqlHighlighter* m_highlighter = nullptr;
    QCompleter* m_completer = nullptr;
    std::optional<core::SourceLocation> m_errorLocation;
};

} // namespace bazashi::ui
