// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

namespace bazashi::core::sql {

/// A cursor over SQL text that knows PostgreSQL's lexical rules for the
/// things that hide other text: line comments, nested block comments,
/// quoted strings and identifiers, E-strings and dollar quotes.
///
/// Shared by the statement splitter and the result-title reader, so the two
/// agree on where a string or a comment ends. Each helper advances the one
/// cursor rather than returning positions the caller has to thread back.
struct Lexer {
    QStringView sql;
    int index = 0;
    int line = 1;

    /// PostgreSQL allows `$` inside an identifier, so `a$b$` is a name.
    [[nodiscard]] static bool isIdentifierChar(QChar c) {
        return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('$');
    }

    [[nodiscard]] bool atEnd() const { return index >= sql.size(); }
    [[nodiscard]] QChar current() const { return sql.at(index); }
    [[nodiscard]] QChar peek(int ahead = 1) const {
        const int at = index + ahead;
        return at < sql.size() ? sql.at(at) : QChar();
    }

    void advance() {
        if (index < sql.size() && sql.at(index) == QLatin1Char('\n')) {
            ++line;
        }
        ++index;
    }

    [[nodiscard]] bool atLineComment() const {
        return !atEnd() && current() == QLatin1Char('-') && peek() == QLatin1Char('-');
    }
    [[nodiscard]] bool atBlockComment() const {
        return !atEnd() && current() == QLatin1Char('/') && peek() == QLatin1Char('*');
    }

    /// True when the `'` at the cursor opens an E-string, where a backslash
    /// escapes. The E only counts as a standalone token, not as the tail of
    /// an identifier.
    [[nodiscard]] bool opensEscapeString() const {
        return index > 0 &&
               (sql.at(index - 1) == QLatin1Char('E') || sql.at(index - 1) == QLatin1Char('e')) &&
               (index < 2 || !isIdentifierChar(sql.at(index - 2)));
    }

    /// True when the character at the cursor continues an identifier, so a
    /// `$` there is part of a name rather than the start of a dollar quote.
    [[nodiscard]] bool continuesIdentifier() const {
        return index > 0 && isIdentifierChar(sql.at(index - 1));
    }

    void skipLineComment() {
        // Stops *before* the newline so the line counter stays with advance().
        while (!atEnd() && current() != QLatin1Char('\n')) {
            advance();
        }
    }

    void skipBlockComment() {
        // PostgreSQL nests these, unlike C. An unterminated comment simply runs
        // to the end of the buffer, which is what the server would see too.
        int depth = 0;
        while (!atEnd()) {
            if (current() == QLatin1Char('/') && peek() == QLatin1Char('*')) {
                advance();
                advance();
                ++depth;
                continue;
            }
            if (current() == QLatin1Char('*') && peek() == QLatin1Char('/')) {
                advance();
                advance();
                if (--depth == 0) {
                    return;
                }
                continue;
            }
            advance();
        }
    }

    /// `escapeString` marks an E'...' literal, where a backslash escapes the
    /// next character. In a plain '...' literal a backslash means nothing and
    /// only '' escapes a quote.
    void skipQuoted(QChar quote, bool escapeString) {
        advance(); // opening quote
        while (!atEnd()) {
            const QChar c = current();
            if (escapeString && c == QLatin1Char('\\')) {
                advance();
                if (!atEnd()) {
                    advance();
                }
                continue;
            }
            if (c == quote) {
                if (peek() == quote) {
                    advance();
                    advance();
                    continue;
                }
                advance();
                return;
            }
            advance();
        }
    }

    /// Reads a dollar-quote tag at the cursor, e.g. "$$" or "$body$". Returns
    /// an empty string when this `$` is not a tag at all -- it might be part of
    /// an identifier, or a parameter placeholder like $1.
    [[nodiscard]] QString readDollarTag() const {
        int at = index + 1;
        QString tag;
        while (at < sql.size()) {
            const QChar c = sql.at(at);
            if (c == QLatin1Char('$')) {
                return QStringLiteral("$") + tag + QStringLiteral("$");
            }
            const bool validTagChar = tag.isEmpty()
                                          ? (c.isLetter() || c == QLatin1Char('_'))
                                          : (c.isLetterOrNumber() || c == QLatin1Char('_'));
            if (!validTagChar) {
                return {};
            }
            tag.append(c);
            ++at;
        }
        return {};
    }

    void skipDollarQuoted(const QString& tag) {
        for (int i = 0; i < tag.size(); ++i) {
            advance();
        }
        while (!atEnd()) {
            if (current() == QLatin1Char('$') && sql.mid(index).startsWith(tag)) {
                for (int i = 0; i < tag.size(); ++i) {
                    advance();
                }
                return;
            }
            advance();
        }
    }
};

} // namespace bazashi::core::sql
