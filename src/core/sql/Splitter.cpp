// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/Splitter.h"

#include "core/sql/Lexer.h"

namespace bazashi::core::sql {

std::vector<Statement> split(QStringView sql) {
    std::vector<Statement> statements;
    Lexer scanner{.sql = sql};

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

        if (scanner.atLineComment()) {
            scanner.skipLineComment();
            continue;
        }

        if (scanner.atBlockComment()) {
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
            scanner.skipQuoted(QLatin1Char('\''), scanner.opensEscapeString());
            continue;
        }

        if (c == QLatin1Char('"')) {
            scanner.skipQuoted(QLatin1Char('"'), false);
            continue;
        }

        // A `$` that continues an identifier belongs to it: PostgreSQL allows
        // `$` in identifiers, so `a$b$` is a name, not the start of a quote.
        if (c == QLatin1Char('$') && !scanner.continuesIdentifier()) {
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
