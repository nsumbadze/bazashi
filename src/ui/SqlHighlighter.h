// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>

#include <cstdint>
#include <vector>

namespace bazashi::ui {

/// PostgreSQL syntax highlighting.
///
/// Colours come from the theme palette rather than being named here, so the
/// editor follows an Omarchy theme switch along with everything else.
class SqlHighlighter : public QSyntaxHighlighter {
    Q_OBJECT

public:
    explicit SqlHighlighter(QTextDocument* document);

    /// Rebuilds the formats from the current palette. Called on theme change.
    void refreshFormats();

protected:
    void highlightBlock(const QString& text) override;

private:
    /// Multi-line constructs the highlighter has to remember across blocks.
    /// Dollar quoting needs the tag itself, not just "inside a string", because
    /// only the matching tag closes it.
    enum BlockState : std::uint8_t { StateNone = 0, StateBlockComment = 1, StateDollarQuote = 2 };

    /// QSyntaxHighlighter::setFormat takes int while every Qt string offset is
    /// qsizetype, so every call site would otherwise narrow. Converted once,
    /// here, with the range clamped rather than wrapped.
    void applyFormat(qsizetype start, qsizetype count, const QTextCharFormat& format);

    void highlightSingleLineConstructs(const QString& text);
    [[nodiscard]] qsizetype handleContinuation(const QString& text);

    QTextCharFormat m_keyword;
    QTextCharFormat m_type;
    QTextCharFormat m_string;
    QTextCharFormat m_number;
    QTextCharFormat m_comment;
    QTextCharFormat m_function;
    QTextCharFormat m_identifier;
    QTextCharFormat m_operator;

    QRegularExpression m_keywordPattern;
    QRegularExpression m_typePattern;
    QRegularExpression m_functionPattern;
    QRegularExpression m_numberPattern;
};

} // namespace bazashi::ui
