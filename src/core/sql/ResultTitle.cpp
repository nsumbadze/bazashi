// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/ResultTitle.h"

#include <QStringList>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include "core/sql/Lexer.h"

namespace bazashi::core::sql {
namespace {

enum class TokenKind : std::uint8_t { End, Word, QuotedName, Open, Close, Comma, Dot, Other };

struct Token {
    QStringView text;
    /// Parenthesis depth. A `(` carries the depth it opens from and a `)` the
    /// depth it returns to, so a bracket pair and the words around it agree.
    int depth = 0;
    TokenKind kind = TokenKind::End;
};

/// Splits a statement into the tokens a title needs: words, quoted names and
/// punctuation. Strings, dollar-quoted bodies and comments are skipped with
/// the splitter's own rules, so a keyword inside one is never seen.
class Tokenizer {
public:
    explicit Tokenizer(QStringView sql)
        : m_lexer{.sql = sql} {}

    Token next() {
        while (!m_done && !m_lexer.atEnd()) {
            const QChar c = m_lexer.current();
            if (c.isSpace()) {
                m_lexer.advance();
                continue;
            }
            if (m_lexer.atLineComment()) {
                m_lexer.skipLineComment();
                continue;
            }
            if (m_lexer.atBlockComment()) {
                m_lexer.skipBlockComment();
                continue;
            }

            const int start = m_lexer.index;
            if (c == QLatin1Char('\'')) {
                m_lexer.skipQuoted(QLatin1Char('\''), m_lexer.opensEscapeString());
                return make(TokenKind::Other, start);
            }
            if (c == QLatin1Char('"')) {
                m_lexer.skipQuoted(QLatin1Char('"'), false);
                return make(TokenKind::QuotedName, start);
            }
            if (c == QLatin1Char('$')) {
                const QString tag = m_lexer.readDollarTag();
                if (!tag.isEmpty()) {
                    m_lexer.skipDollarQuoted(tag);
                    return make(TokenKind::Other, start);
                }
                // A parameter such as $1.
                m_lexer.advance();
                while (!m_lexer.atEnd() && m_lexer.current().isDigit()) {
                    m_lexer.advance();
                }
                return make(TokenKind::Other, start);
            }
            if (c.isLetter() || c == QLatin1Char('_')) {
                while (!m_lexer.atEnd() && Lexer::isIdentifierChar(m_lexer.current())) {
                    m_lexer.advance();
                }
                // E'...', B'...', X'...' and N'...' are one string, not a
                // word and a string.
                if (!m_lexer.atEnd() && m_lexer.current() == QLatin1Char('\'') &&
                    m_lexer.index - start == 1 &&
                    QStringLiteral("EeBbXxNn").contains(m_lexer.sql.at(start))) {
                    m_lexer.skipQuoted(QLatin1Char('\''), m_lexer.opensEscapeString());
                    return make(TokenKind::Other, start);
                }
                return make(TokenKind::Word, start);
            }
            if (c.isDigit()) {
                while (!m_lexer.atEnd() && (m_lexer.current().isLetterOrNumber() ||
                                            m_lexer.current() == QLatin1Char('.') ||
                                            m_lexer.current() == QLatin1Char('_'))) {
                    m_lexer.advance();
                }
                return make(TokenKind::Other, start);
            }

            m_lexer.advance();
            switch (c.unicode()) {
            case u'(': {
                Token token = make(TokenKind::Open, start);
                ++m_depth;
                return token;
            }
            case u')':
                m_depth = std::max(0, m_depth - 1);
                return make(TokenKind::Close, start);
            case u',':
                return make(TokenKind::Comma, start);
            case u'.':
                return make(TokenKind::Dot, start);
            case u';':
                if (m_depth == 0) {
                    m_done = true;
                    return {};
                }
                return make(TokenKind::Other, start);
            default:
                return make(TokenKind::Other, start);
            }
        }
        return {};
    }

private:
    [[nodiscard]] Token make(TokenKind kind, int start) const {
        return Token{
            .text = m_lexer.sql.mid(start, m_lexer.index - start), .depth = m_depth, .kind = kind};
    }

    Lexer m_lexer;
    int m_depth = 0;
    bool m_done = false;
};

bool isKeyword(const Token& token, const char* keyword) {
    return token.kind == TokenKind::Word &&
           token.text.compare(QLatin1StringView(keyword), Qt::CaseInsensitive) == 0;
}

bool isAnyKeyword(const Token& token, std::span<const char* const> keywords) {
    return std::any_of(keywords.begin(), keywords.end(), [&](const char* keyword) {
        return isKeyword(token, keyword);
    });
}

/// The words that end a select list or a FROM list at its own depth.
constexpr std::array<const char*, 12> kClauseEnds = {"WHERE",
                                                     "GROUP",
                                                     "HAVING",
                                                     "WINDOW",
                                                     "ORDER",
                                                     "LIMIT",
                                                     "OFFSET",
                                                     "FETCH",
                                                     "FOR",
                                                     "UNION",
                                                     "INTERSECT",
                                                     "EXCEPT"};
constexpr std::array<const char*, 3> kSetOperators = {"UNION", "INTERSECT", "EXCEPT"};
/// What follows a WITH clause.
constexpr std::array<const char*, 7> kMainVerbs = {
    "SELECT", "VALUES", "TABLE", "INSERT", "UPDATE", "DELETE", "MERGE"};
constexpr std::array<const char*, 4> kTargetVerbs = {"INSERT", "UPDATE", "DELETE", "MERGE"};
constexpr std::array<const char*, 4> kQueryStarts = {"SELECT", "WITH", "VALUES", "TABLE"};

/// Reads the relations a statement names, in the order written.
///
/// A recursive descent over a one-token lookahead. Every loop either consumes
/// a token or returns, so text that is not SQL at all ends in a short list
/// rather than a hang.
class Parser {
public:
    explicit Parser(QStringView sql)
        : m_tokens(sql) {
        advance();
    }

    QStringList relations() {
        if (isKeyword(m_current, "WITH")) {
            skipWith(0);
        }
        if (isAnyKeyword(m_current, kTargetVerbs)) {
            parseTarget();
        } else if (startsQuery(m_current)) {
            parseSetExpression(0);
        }
        return m_names;
    }

private:
    void advance() { m_current = m_tokens.next(); }

    /// The first token after the run of `(` at the cursor, without consuming
    /// anything: `((select ...))` is a subquery, `((a JOIN b) JOIN c)` a join.
    [[nodiscard]] Token pastBrackets() const {
        Tokenizer ahead = m_tokens;
        Token token = m_current;
        while (token.kind == TokenKind::Open) {
            token = ahead.next();
        }
        return token;
    }

    /// The end of the statement, or the `)` that closes the level at `depth`.
    [[nodiscard]] bool atLevelEnd(int depth) const {
        return m_current.kind == TokenKind::End ||
               (m_current.kind == TokenKind::Close && m_current.depth < depth);
    }

    [[nodiscard]] bool at(int depth, const char* keyword) const {
        return m_current.depth == depth && isKeyword(m_current, keyword);
    }

    [[nodiscard]] bool atSetOperator(int depth) const {
        return m_current.depth == depth && isAnyKeyword(m_current, kSetOperators);
    }

    [[nodiscard]] bool atComma(int depth) const {
        return m_current.kind == TokenKind::Comma && m_current.depth == depth;
    }

    [[nodiscard]] static bool startsQuery(const Token& token) {
        return token.kind == TokenKind::Open || isAnyKeyword(token, kQueryStarts);
    }

    void addName(const QString& name) {
        if (!name.isEmpty() && !m_names.contains(name)) {
            m_names.append(name);
        }
    }

    [[nodiscard]] static bool isNamePart(const Token& token) {
        return token.kind == TokenKind::QuotedName ||
               (token.kind == TokenKind::Word && !isAnyKeyword(token, kClauseEnds));
    }

    [[nodiscard]] static QString namePart(const Token& token) {
        if (token.kind != TokenKind::QuotedName) {
            return token.text.toString();
        }
        QStringView inside = token.text.mid(1);
        if (inside.endsWith(QLatin1Char('"'))) {
            inside.chop(1);
        }
        return inside.toString().replace(QStringLiteral("\"\""), QStringLiteral("\""));
    }

    /// A possibly qualified name; only its last part, the schema dropped.
    QString readName() {
        if (!isNamePart(m_current)) {
            return {};
        }
        const QString first = namePart(m_current);
        advance();
        return continueName(first);
    }

    QString continueName(QString last) {
        while (m_current.kind == TokenKind::Dot) {
            advance();
            if (!isNamePart(m_current)) {
                break;
            }
            last = namePart(m_current);
            advance();
        }
        return last;
    }

    /// Steps past `WITH` and its CTEs to the statement they belong to: the
    /// first verb back at this depth, since every CTE body is in brackets.
    void skipWith(int depth) {
        advance();
        while (!atLevelEnd(depth)) {
            if (m_current.depth == depth && isAnyKeyword(m_current, kMainVerbs)) {
                return;
            }
            advance();
        }
    }

    /// INSERT INTO t, UPDATE t, DELETE FROM t, MERGE INTO t.
    void parseTarget() {
        advance();
        if (at(0, "INTO") || at(0, "FROM")) {
            advance();
        }
        if (at(0, "ONLY")) {
            advance();
        }
        addName(readName());
    }

    /// Branches joined by UNION, INTERSECT or EXCEPT; each one is read.
    void parseSetExpression(int depth) {
        for (;;) {
            parseBranch(depth);
            while (!atLevelEnd(depth) && !atSetOperator(depth)) {
                advance();
            }
            if (atLevelEnd(depth)) {
                return;
            }
            advance();
            if (at(depth, "ALL") || at(depth, "DISTINCT")) {
                advance();
            }
        }
    }

    void parseBranch(int depth) {
        if (m_current.kind == TokenKind::Open && m_current.depth == depth) {
            advance();
            parseSetExpression(depth + 1);
            return;
        }
        if (at(depth, "WITH")) {
            skipWith(depth);
        }
        if (at(depth, "SELECT")) {
            advance();
            parseSelectList(depth);
            return;
        }
        if (at(depth, "TABLE")) {
            advance();
            if (at(depth, "ONLY")) {
                advance();
            }
            addName(readName());
        }
        // VALUES, and anything else, names no relation.
    }

    /// Scans a select list for its FROM. Only words at this depth count, so
    /// `extract(year from d)` and a subquery among the columns are passed by.
    void parseSelectList(int depth) {
        Token previous;
        Token beforePrevious;
        while (!atLevelEnd(depth)) {
            if (m_current.depth == depth && m_current.kind == TokenKind::Word) {
                // `a IS [NOT] DISTINCT FROM b` is a comparison, not a clause.
                const bool comparison =
                    isKeyword(previous, "DISTINCT") &&
                    (isKeyword(beforePrevious, "IS") || isKeyword(beforePrevious, "NOT"));
                if (isKeyword(m_current, "FROM") && !comparison) {
                    advance();
                    parseFromList(depth);
                    return;
                }
                if (isAnyKeyword(m_current, kClauseEnds)) {
                    return;
                }
                beforePrevious = previous;
                previous = m_current;
            }
            advance();
        }
    }

    /// Items separated by commas or JOINs, up to the clause that ends them.
    void parseFromList(int depth) {
        for (;;) {
            parseFromItem(depth);
            // The rest of the item: alias, column list, TABLESAMPLE, the ON or
            // USING of a join, and the NATURAL or LEFT OUTER before the next.
            while (!atLevelEnd(depth)) {
                if (m_current.depth == depth) {
                    if (m_current.kind == TokenKind::Comma || isKeyword(m_current, "JOIN")) {
                        break;
                    }
                    if (isAnyKeyword(m_current, kClauseEnds)) {
                        return;
                    }
                }
                advance();
            }
            if (atLevelEnd(depth)) {
                return;
            }
            advance();
        }
    }

    void parseFromItem(int depth) {
        if (at(depth, "LATERAL")) {
            advance();
        }
        if (at(depth, "ONLY")) {
            advance();
        }
        if (m_current.kind == TokenKind::Open && m_current.depth == depth) {
            const bool subquery = isAnyKeyword(pastBrackets(), kQueryStarts);
            advance();
            if (subquery) {
                parseSetExpression(depth + 1);
            } else {
                // A bracketed join: (a JOIN b ON ...).
                parseFromList(depth + 1);
            }
            return;
        }
        if (at(depth, "ROWS")) {
            const Token rows = m_current;
            advance();
            if (at(depth, "FROM")) {
                advance();
                parseRowsFrom(depth);
            } else {
                addName(continueName(namePart(rows)));
            }
            return;
        }
        // A table, a view, a CTE, or a function: `generate_series(1, 3)`.
        addName(readName());
    }

    /// ROWS FROM (f(...), g(...)): each function, by name.
    void parseRowsFrom(int depth) {
        if (m_current.kind != TokenKind::Open || m_current.depth != depth) {
            return;
        }
        advance();
        const int inner = depth + 1;
        while (!atLevelEnd(inner)) {
            const QString name = readName();
            if (m_current.kind == TokenKind::Open) {
                addName(name);
            }
            while (!atLevelEnd(inner) && !atComma(inner)) {
                advance();
            }
            if (atComma(inner)) {
                advance();
            }
        }
    }

    Tokenizer m_tokens;
    Token m_current;
    QStringList m_names;
};

/// Cut to `limit` characters, the last of them an ellipsis.
QString elided(QString text, int limit) {
    if (text.size() <= limit) {
        return text;
    }
    qsizetype cut = limit - 1;
    if (cut > 0 && text.at(cut - 1).isHighSurrogate()) {
        --cut;
    }
    text.truncate(cut);
    while (!text.isEmpty() && text.back().isSpace()) {
        text.chop(1);
    }
    return text + QChar(0x2026);
}

/// Appends `piece` with every run of whitespace made one space, stopping once
/// `out` is past `limit`.
void appendCollapsed(QString& out, QStringView piece, int limit) {
    for (const QChar c : piece) {
        if (out.size() > limit) {
            return;
        }
        if (c.isSpace()) {
            if (!out.isEmpty() && !out.endsWith(QLatin1Char(' '))) {
                out += QLatin1Char(' ');
            }
        } else {
            out += c;
        }
    }
}

/// The statement's opening words, comments dropped and whitespace collapsed.
QString firstWords(QStringView sql) {
    Lexer lexer{.sql = sql};
    QString out;
    bool gap = false;
    while (!lexer.atEnd() && out.size() <= kResultTitleWordsLength) {
        const QChar c = lexer.current();
        if (c.isSpace()) {
            gap = true;
            lexer.advance();
            continue;
        }
        if (lexer.atLineComment()) {
            lexer.skipLineComment();
            gap = true;
            continue;
        }
        if (lexer.atBlockComment()) {
            lexer.skipBlockComment();
            gap = true;
            continue;
        }
        if (gap && !out.isEmpty() && !out.endsWith(QLatin1Char(' '))) {
            out += QLatin1Char(' ');
        }
        gap = false;

        const int start = lexer.index;
        if (c == QLatin1Char('\'')) {
            lexer.skipQuoted(QLatin1Char('\''), lexer.opensEscapeString());
        } else if (c == QLatin1Char('"')) {
            lexer.skipQuoted(QLatin1Char('"'), false);
        } else if (c == QLatin1Char('$') && !lexer.continuesIdentifier()) {
            const QString tag = lexer.readDollarTag();
            if (tag.isEmpty()) {
                lexer.advance();
            } else {
                lexer.skipDollarQuoted(tag);
            }
        } else {
            lexer.advance();
        }
        appendCollapsed(out, sql.mid(start, lexer.index - start), kResultTitleWordsLength);
    }
    // Past the limit means there was more: cut, and say so.
    if (out.size() > kResultTitleWordsLength) {
        return elided(out, kResultTitleWordsLength);
    }
    while (out.endsWith(QLatin1Char(' '))) {
        out.chop(1);
    }
    return out;
}

} // namespace

QString resultTitle(QStringView statement) {
    const QStringList names = Parser(statement).relations();

    QString title;
    if (names.size() == 1) {
        title = names.front();
    } else if (names.size() == 2) {
        title = names.at(0) + QStringLiteral(" + ") + names.at(1);
    } else if (names.size() > 2) {
        title = names.front() + QStringLiteral(" + ") + QString::number(names.size() - 1) +
                QStringLiteral(" more");
    }
    // A quoted name may hold a line break; a tab label may not.
    for (QChar& c : title) {
        if (c.isSpace()) {
            c = QLatin1Char(' ');
        }
    }

    if (title.trimmed().isEmpty()) {
        title = firstWords(statement);
    }
    if (title.isEmpty()) {
        title = QStringLiteral("(empty)");
    }
    return elided(title, kResultTitleMaxLength);
}

} // namespace bazashi::core::sql
