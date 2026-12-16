// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/Splitter.h"

namespace bazashi::core::sql {
namespace {

bool isIdentifierChar(QChar c) {
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('$');
}

/// Scanner state carried between the helpers below, so each one advances a
/// single cursor rather than returning positions that the caller has to thread
/// back together.
struct Scanner {
    QStringView sql;
    int index = 0;
    int line = 1;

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

} // namespace

std::vector<Statement> split(QStringView sql) {
    std::vector<Statement> statements;
    Scanner scanner{.sql = sql};

    int start = -1;
    int startLine = 1;

    const auto flush = [&](int endExclusive) {
        if (start < 0) {
            return;
        }
        int end = endExclusive;
        while (end > start && sql.at(end - 1).isSpace()) {
            --end;
        }
        if (end > start) {
            statements.push_back(Statement{
                .offsetUtf16 = start, .lengthUtf16 = end - start, .firstLineOneBased = startLine});
        }
        start = -1;
    };

    while (!scanner.atEnd()) {
        const QChar c = scanner.current();

        if (c.isSpace()) {
            scanner.advance();
            continue;
        }

        if (c == QLatin1Char('-') && scanner.peek() == QLatin1Char('-')) {
            scanner.skipLineComment();
            continue;
        }

        if (c == QLatin1Char('/') && scanner.peek() == QLatin1Char('*')) {
            scanner.skipBlockComment();
            continue;
        }

        if (start < 0) {
            start = scanner.index;
            startLine = scanner.line;
        }

        if (c == QLatin1Char(';')) {
            scanner.advance();
            flush(scanner.index - 1);
            continue;
        }

        if (c == QLatin1Char('\'')) {
            // An E-prefix turns backslashes into escapes. It only counts when
            // the E is a standalone token, not the tail of an identifier.
            const bool escapeString =
                scanner.index > 0 &&
                (sql.at(scanner.index - 1) == QLatin1Char('E') ||
                 sql.at(scanner.index - 1) == QLatin1Char('e')) &&
                (scanner.index < 2 || !isIdentifierChar(sql.at(scanner.index - 2)));
            scanner.skipQuoted(QLatin1Char('\''), escapeString);
            continue;
        }

        if (c == QLatin1Char('"')) {
            scanner.skipQuoted(QLatin1Char('"'), false);
            continue;
        }

        // A `$` that continues an identifier belongs to it: PostgreSQL allows
        // `$` in identifiers, so `a$b$` is a name, not the start of a quote.
        const bool continuesIdentifier =
            scanner.index > 0 && isIdentifierChar(sql.at(scanner.index - 1));
        if (c == QLatin1Char('$') && !continuesIdentifier) {
            const QString tag = scanner.readDollarTag();
            if (!tag.isEmpty()) {
                scanner.skipDollarQuoted(tag);
                continue;
            }
        }

        scanner.advance();
    }

    flush(scanner.index);
    return statements;
}

std::optional<Statement> statementAt(QStringView sql, int cursorUtf16) {
    const std::vector<Statement> statements = split(sql);
    if (statements.empty()) {
        return std::nullopt;
    }

    for (const Statement& statement : statements) {
        if (statement.contains(cursorUtf16)) {
            return statement;
        }
    }

    // The cursor is in whitespace or a comment. Prefer the statement just
    // before it: parking the caret on the blank line after a query and pressing
    // Run should run that query.
    const Statement* best = nullptr;
    for (const Statement& statement : statements) {
        if (statement.offsetUtf16 + statement.lengthUtf16 <= cursorUtf16) {
            best = &statement;
        }
    }
    if (best != nullptr) {
        return *best;
    }
    return statements.front();
}

} // namespace bazashi::core::sql
