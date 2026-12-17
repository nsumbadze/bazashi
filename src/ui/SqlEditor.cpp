// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SqlEditor.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>
#include <QTextBlock>

#include "core/sql/Splitter.h"
#include "ui/SqlHighlighter.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// The gutter. A separate widget rather than a margin so it can be painted
/// independently of the document.
class LineNumberArea : public QWidget {
public:
    explicit LineNumberArea(SqlEditor* editor)
        : QWidget(editor),
          m_editor(editor) {}

    [[nodiscard]] QSize sizeHint() const override { return {m_editor->lineNumberAreaWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent* event) override { m_editor->paintLineNumbers(event); }

private:
    SqlEditor* m_editor;
};

} // namespace

SqlEditor::SqlEditor(QWidget* parent)
    : QPlainTextEdit(parent) {
    setObjectName(QStringLiteral("sqlEditor"));
    m_lineNumberArea = new LineNumberArea(this);
    m_lineNumberArea->setObjectName(QStringLiteral("lineNumberArea"));
    m_highlighter = new SqlHighlighter(document());

    setFont(QFont(Typography::shared().monoFamily));
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setPlaceholderText(tr("Write SQL here. Ctrl+Return runs the statement under the cursor."));

    connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) {
        updateLineNumberAreaWidth();
    });
    connect(this, &QPlainTextEdit::updateRequest, this, &SqlEditor::updateLineNumberArea);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &SqlEditor::updateExtraSelections);
    connect(this, &QPlainTextEdit::textChanged, this, [this] {
        // An error marker describes text that no longer exists once the user
        // edits. Leaving it would point at the wrong token.
        if (m_errorLocation.has_value()) {
            clearErrorMarker();
        }
    });

    updateLineNumberAreaWidth();
    applyTheme();
}

void SqlEditor::applyTheme() {
    updateFontMetrics();
    m_highlighter->refreshFormats();
    updateExtraSelections();
    m_lineNumberArea->update();
}

void SqlEditor::changeEvent(QEvent* event) {
    QPlainTextEdit::changeEvent(event);
    if (m_lineNumberArea != nullptr &&
        (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)) {
        updateFontMetrics();
    }
}

void SqlEditor::updateFontMetrics() {
    setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
    updateLineNumberAreaWidth();
    m_lineNumberArea->update();
}

int SqlEditor::lineNumberAreaWidth() const {
    int digits = 2;
    for (int lines = qMax(1, blockCount()); lines >= 100; lines /= 10) {
        ++digits;
    }
    return 12 + (fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits);
}

void SqlEditor::updateLineNumberAreaWidth() {
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
    const QRect area = contentsRect();
    m_lineNumberArea->setGeometry(
        QRect(area.left(), area.top(), lineNumberAreaWidth(), area.height()));
}

void SqlEditor::updateLineNumberArea(const QRect& rect, int dy) {
    if (dy != 0) {
        m_lineNumberArea->scroll(0, dy);
    } else {
        m_lineNumberArea->update(0, rect.y(), m_lineNumberArea->width(), rect.height());
    }
    if (rect.contains(viewport()->rect())) {
        updateLineNumberAreaWidth();
    }
}

void SqlEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    updateLineNumberAreaWidth();
}

void SqlEditor::paintLineNumbers(QPaintEvent* event) {
    const Palette& palette = ThemeManager::shared().palette();

    QPainter painter(m_lineNumberArea);
    painter.setFont(font());
    painter.fillRect(event->rect(), palette.surfaceAlt);

    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());

    const int currentLine = textCursor().blockNumber();

    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            painter.setPen(blockNumber == currentLine ? palette.foreground : palette.muted);
            painter.drawText(0,
                             top,
                             m_lineNumberArea->width() - 6,
                             fontMetrics().height(),
                             Qt::AlignRight,
                             QString::number(blockNumber + 1));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++blockNumber;
    }
}

void SqlEditor::updateExtraSelections() {
    const Palette& palette = ThemeManager::shared().palette();
    QList<QTextEdit::ExtraSelection> selections;

    if (!isReadOnly()) {
        QTextEdit::ExtraSelection currentLine;
        currentLine.format.setBackground(palette.surfaceAlt);
        currentLine.format.setProperty(QTextFormat::FullWidthSelection, true);
        currentLine.cursor = textCursor();
        currentLine.cursor.clearSelection();
        selections.append(currentLine);
    }

    if (m_errorLocation.has_value()) {
        // A wavy underline on the token rather than a whole-line background:
        // the point is to say *where*, and PostgreSQL told us exactly where.
        QTextEdit::ExtraSelection error;
        error.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        error.format.setUnderlineColor(palette.error);
        error.cursor = QTextCursor(document());
        error.cursor.setPosition(m_errorLocation->offsetUtf16);
        error.cursor.movePosition(QTextCursor::EndOfWord, QTextCursor::KeepAnchor);
        if (!error.cursor.hasSelection()) {
            error.cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor);
        }
        selections.append(error);
    }

    setExtraSelections(selections);
    m_lineNumberArea->update();
}

void SqlEditor::showErrorAt(const core::SourceLocation& location) {
    m_errorLocation = location;

    QTextCursor cursor = textCursor();
    cursor.setPosition(qBound(0, location.offsetUtf16, document()->characterCount() - 1));
    setTextCursor(cursor);
    ensureCursorVisible();

    updateExtraSelections();
}

void SqlEditor::clearErrorMarker() {
    m_errorLocation.reset();
    updateExtraSelections();
}

std::optional<core::QuerySourceSpan> SqlEditor::statementToRun() const {
    // Normalised before anything is measured against it: PostgreSQL counts
    // characters in exactly the bytes we send, so the text we keep for mapping
    // error positions has to be the same text.
    const QString text = core::QuerySourceSpan::normalizeNewlines(toPlainText());
    const QTextCursor cursor = textCursor();

    core::QuerySourceSpan span;

    if (cursor.hasSelection()) {
        const int start = cursor.selectionStart();
        const int end = cursor.selectionEnd();
        span.editorOffsetUtf16 = start;
        span.editorLengthUtf16 = end - start;
        span.submittedText = text.mid(start, end - start);
        span.editorFirstLineOneBased =
            static_cast<int>(text.left(start).count(QLatin1Char('\n'))) + 1;
        return span.submittedText.trimmed().isEmpty() ? std::nullopt : std::optional(span);
    }

    const auto statement = core::sql::statementAt(text, cursor.position());
    if (!statement.has_value()) {
        return std::nullopt;
    }

    span.editorOffsetUtf16 = statement->offsetUtf16;
    span.editorLengthUtf16 = statement->lengthUtf16;
    span.editorFirstLineOneBased = statement->firstLineOneBased;
    span.submittedText = statement->view(text).toString();
    return span;
}

void SqlEditor::setHighlighting(bool on) {
    m_highlighter->setDocument(on ? document() : nullptr);
}

bool SqlEditor::isHighlighting() const {
    return m_highlighter->document() != nullptr;
}

void SqlEditor::setCompleter(QCompleter* completer) {
    m_completer = completer;
}

void SqlEditor::keyPressEvent(QKeyEvent* event) {
    const bool isReturn = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;

    // While a suggestion list is open these keys belong to it. Handling them
    // here as well would run the statement on the Return that was meant to
    // accept a table name.
    if (m_completer != nullptr && m_completer->popup() != nullptr &&
        m_completer->popup()->isVisible()) {
        switch (event->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Tab:
        case Qt::Key_Backtab:
            event->ignore();
            return;
        case Qt::Key_Escape:
            // Closes the list and leaves the text alone -- it does not also
            // cancel whatever the tab is running.
            m_completer->popup()->hide();
            event->accept();
            return;
        default:
            break;
        }
    }

    if (isReturn && (event->modifiers() & Qt::ControlModifier) != 0) {
        emit runRequested();
        event->accept();
        return;
    }

    if (event->key() == Qt::Key_Escape) {
        // Emitted unconditionally; the tab decides whether there is anything to
        // cancel and lets the key fall through to the editor when there is not.
        emit cancelRequested();
        event->accept();
        return;
    }

    QPlainTextEdit::keyPressEvent(event);
}

} // namespace bazashi::ui
