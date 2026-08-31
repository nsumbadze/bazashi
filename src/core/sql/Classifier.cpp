// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/Classifier.h"

#include <QHash>

namespace bazashi::core::sql {
namespace {

bool isWordCharacter(QChar c) {
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('$');
}

/// A cursor over one statement that steps past everything the leading keyword
/// could be hiding behind: whitespace, line comments, nested block comments,
/// string and identifier quoting, and dollar-quoted bodies.
///
/// It duplicates a little of Splitter's lexing on purpose. The splitter answers
/// "where does this statement end"; this answers "what are its words, and how
/// deep in parentheses is each one". Merging them would give one function two
/// jobs and two reasons to change.
class Scanner {
public:
    explicit Scanner(QStringView sql)
        : m_sql(sql) {}

    /// The next word, or an empty view at the end. Punctuation is skipped, but
    /// parenthesis depth is tracked so callers can ignore words in subqueries.
    QStringView nextWord() {
        while (m_index < m_sql.size()) {
            const QChar c = m_sql[m_index];

            if (c.isSpace()) {
                ++m_index;
                continue;
            }
            if (skipComment() || skipQuoted()) {
                continue;
            }
            if (c == QLatin1Char('(')) {
                ++m_depth;
                ++m_index;
                continue;
            }
            if (c == QLatin1Char(')')) {
                if (m_depth > 0) {
                    --m_depth;
                }
                ++m_index;
                continue;
            }
            if (isWordCharacter(c) && !c.isDigit()) {
                const qsizetype start = m_index;
                while (m_index < m_sql.size() && isWordCharacter(m_sql[m_index])) {
                    ++m_index;
                }
                m_lastWordDepth = m_depth;
                return m_sql.mid(start, m_index - start);
            }
            ++m_index;
        }
        return {};
    }

    [[nodiscard]] int lastWordDepth() const noexcept { return m_lastWordDepth; }

private:
    bool skipComment() {
        if (m_index + 1 >= m_sql.size()) {
            return false;
        }
        if (m_sql[m_index] == QLatin1Char('-') && m_sql[m_index + 1] == QLatin1Char('-')) {
            while (m_index < m_sql.size() && m_sql[m_index] != QLatin1Char('\n')) {
                ++m_index;
            }
            return true;
        }
        if (m_sql[m_index] == QLatin1Char('/') && m_sql[m_index + 1] == QLatin1Char('*')) {
            int nesting = 0;
            while (m_index < m_sql.size()) {
                if (m_index + 1 < m_sql.size() && m_sql[m_index] == QLatin1Char('/') &&
                    m_sql[m_index + 1] == QLatin1Char('*')) {
                    ++nesting;
                    m_index += 2;
                    continue;
                }
                if (m_index + 1 < m_sql.size() && m_sql[m_index] == QLatin1Char('*') &&
                    m_sql[m_index + 1] == QLatin1Char('/')) {
                    --nesting;
                    m_index += 2;
                    if (nesting == 0) {
                        return true;
                    }
                    continue;
                }
                ++m_index;
            }
            return true;
        }
        return false;
    }

    bool skipQuoted() {
        const QChar c = m_sql[m_index];

        // E'...' and e'...', where a backslash escapes the next character.
        if ((c == QLatin1Char('E') || c == QLatin1Char('e')) && m_index + 1 < m_sql.size() &&
            m_sql[m_index + 1] == QLatin1Char('\'')) {
            m_index += 2;
            while (m_index < m_sql.size()) {
                if (m_sql[m_index] == QLatin1Char('\\')) {
                    m_index += 2;
                    continue;
                }
                if (m_sql[m_index] == QLatin1Char('\'')) {
                    ++m_index;
                    return true;
                }
                ++m_index;
            }
            return true;
        }

        if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            const QChar quote = c;
            ++m_index;
            while (m_index < m_sql.size()) {
                if (m_sql[m_index] == quote) {
                    // A doubled quote is an escaped one, not the end.
                    if (m_index + 1 < m_sql.size() && m_sql[m_index + 1] == quote) {
                        m_index += 2;
                        continue;
                    }
                    ++m_index;
                    return true;
                }
                ++m_index;
            }
            return true;
        }

        if (c == QLatin1Char('$')) {
            const qsizetype tagEnd = dollarTagEnd(m_index);
            if (tagEnd < 0) {
                return false;
            }
            const QStringView tag = m_sql.mid(m_index, tagEnd - m_index);
            m_index = tagEnd;
            const qsizetype close = m_sql.indexOf(tag, m_index);
            m_index = close < 0 ? m_sql.size() : close + tag.size();
            return true;
        }

        return false;
    }

    /// One past the closing `$` of a dollar-quote tag starting at `start`, or
    /// -1 when this `$` is not a tag at all.
    [[nodiscard]] qsizetype dollarTagEnd(qsizetype start) const {
        qsizetype index = start + 1;
        while (index < m_sql.size() && isWordCharacter(m_sql[index]) &&
               m_sql[index] != QLatin1Char('$')) {
            ++index;
        }
        if (index < m_sql.size() && m_sql[index] == QLatin1Char('$')) {
            return index + 1;
        }
        return -1;
    }

    QStringView m_sql;
    qsizetype m_index = 0;
    int m_depth = 0;
    int m_lastWordDepth = 0;
};

StatementKind kindForVerb(QStringView verb) {
    static const QHash<QString, StatementKind> table = {
        {QStringLiteral("SELECT"), StatementKind::Read},
        {QStringLiteral("TABLE"), StatementKind::Read},
        {QStringLiteral("VALUES"), StatementKind::Read},
        {QStringLiteral("SHOW"), StatementKind::Read},
        {QStringLiteral("FETCH"), StatementKind::Read},

        {QStringLiteral("INSERT"), StatementKind::Write},
        {QStringLiteral("UPDATE"), StatementKind::Write},
        {QStringLiteral("DELETE"), StatementKind::Write},
        {QStringLiteral("MERGE"), StatementKind::Write},
        {QStringLiteral("REFRESH"), StatementKind::Write},

        {QStringLiteral("CREATE"), StatementKind::Structure},
        {QStringLiteral("ALTER"), StatementKind::Structure},
        {QStringLiteral("COMMENT"), StatementKind::Structure},
        {QStringLiteral("REINDEX"), StatementKind::Structure},

        {QStringLiteral("DROP"), StatementKind::Destructive},
        {QStringLiteral("TRUNCATE"), StatementKind::Destructive},

        {QStringLiteral("GRANT"), StatementKind::Permission},
        {QStringLiteral("REVOKE"), StatementKind::Permission},

        {QStringLiteral("BEGIN"), StatementKind::Session},
        {QStringLiteral("START"), StatementKind::Session},
        {QStringLiteral("COMMIT"), StatementKind::Session},
        {QStringLiteral("END"), StatementKind::Session},
        {QStringLiteral("ROLLBACK"), StatementKind::Session},
        {QStringLiteral("SAVEPOINT"), StatementKind::Session},
        {QStringLiteral("RELEASE"), StatementKind::Session},
        {QStringLiteral("SET"), StatementKind::Session},
        {QStringLiteral("RESET"), StatementKind::Session},

        {QStringLiteral("VACUUM"), StatementKind::Utility},
        {QStringLiteral("ANALYZE"), StatementKind::Utility},
        {QStringLiteral("CLUSTER"), StatementKind::Utility},
        {QStringLiteral("CHECKPOINT"), StatementKind::Utility},
        {QStringLiteral("LOCK"), StatementKind::Utility},
        {QStringLiteral("CALL"), StatementKind::Utility},
        {QStringLiteral("DO"), StatementKind::Utility},
        {QStringLiteral("PREPARE"), StatementKind::Utility},
        {QStringLiteral("EXECUTE"), StatementKind::Utility},
        {QStringLiteral("DEALLOCATE"), StatementKind::Utility},
        {QStringLiteral("DECLARE"), StatementKind::Utility},
        {QStringLiteral("CLOSE"), StatementKind::Utility},
        {QStringLiteral("MOVE"), StatementKind::Utility},
        {QStringLiteral("LISTEN"), StatementKind::Utility},
        {QStringLiteral("UNLISTEN"), StatementKind::Utility},
        {QStringLiteral("NOTIFY"), StatementKind::Utility},
        {QStringLiteral("DISCARD"), StatementKind::Utility},
    };

    const auto it = table.constFind(verb.toString().toUpper());
    return it == table.constEnd() ? StatementKind::Unknown : *it;
}

bool equalsKeyword(QStringView word, const char* keyword) {
    return word.compare(QLatin1StringView(keyword), Qt::CaseInsensitive) == 0;
}

/// True when an UPDATE or DELETE has no top-level WHERE. Only depth 0 counts:
/// the WHERE inside `USING (SELECT ... WHERE ...)` qualifies the subquery, not
/// the delete. Consumes the scanner, so it is the last thing a caller does.
bool lacksTopLevelWhere(Scanner& scanner) {
    QStringView next;
    while (!(next = scanner.nextWord()).isEmpty()) {
        if (scanner.lastWordDepth() == 0 && equalsKeyword(next, "WHERE")) {
            return false;
        }
    }
    return true;
}

} // namespace

const char* toString(StatementKind kind) noexcept {
    switch (kind) {
    case StatementKind::Read:
        return "read";
    case StatementKind::Write:
        return "write";
    case StatementKind::Structure:
        return "structure";
    case StatementKind::Destructive:
        return "destructive";
    case StatementKind::Permission:
        return "permission";
    case StatementKind::Session:
        return "session";
    case StatementKind::Utility:
        return "utility";
    case StatementKind::Unknown:
        return "unknown";
    }
    return "unknown";
}

Classification classify(QStringView sql) {
    Classification result;

    Scanner scanner(sql);
    QStringView word = scanner.nextWord();
    if (word.isEmpty()) {
        // Nothing to run is nothing to warn about.
        result.kind = StatementKind::Read;
        return result;
    }

    // A leading CTE hides the real verb: `WITH x AS (...) DELETE FROM t` is a
    // delete. The scanner already tracks depth, so the verb is simply the next
    // word back at depth 0 that is a verb we know.
    if (equalsKeyword(word, "WITH")) {
        while (!(word = scanner.nextWord()).isEmpty()) {
            if (scanner.lastWordDepth() != 0) {
                continue;
            }
            const StatementKind candidate = kindForVerb(word);
            if (candidate != StatementKind::Unknown && !equalsKeyword(word, "AS")) {
                break;
            }
        }
        if (word.isEmpty()) {
            result.kind = StatementKind::Unknown;
            result.verb = QStringLiteral("WITH");
            return result;
        }
    }

    // `EXPLAIN DELETE ...` plans. `EXPLAIN ANALYZE DELETE ...` *runs* the
    // delete and then reports on it. Treating every EXPLAIN as a read would be
    // wrong about precisely the case that destroys data.
    if (equalsKeyword(word, "EXPLAIN")) {
        bool analyze = false;
        QStringView next;
        while (!(next = scanner.nextWord()).isEmpty()) {
            if (equalsKeyword(next, "ANALYZE") || equalsKeyword(next, "ANALYSE")) {
                analyze = true;
                continue;
            }
            // Option words appear inside parentheses; the statement itself
            // starts with the first verb back at depth 0.
            if (scanner.lastWordDepth() == 0 && kindForVerb(next) != StatementKind::Unknown) {
                break;
            }
            if (scanner.lastWordDepth() == 0 && equalsKeyword(next, "VERBOSE")) {
                continue;
            }
        }

        if (next.isEmpty()) {
            result.kind = StatementKind::Read;
            result.verb = QStringLiteral("EXPLAIN");
            return result;
        }

        const StatementKind inner = kindForVerb(next);
        result.verb = next.toString();
        if (!analyze) {
            // A plan is a plan, whatever it is a plan of.
            result.kind = StatementKind::Read;
            return result;
        }
        result.kind = inner;
        result.executesDespiteExplain = result.changesAnything();
        if (equalsKeyword(next, "UPDATE") || equalsKeyword(next, "DELETE")) {
            // The inner statement is the one that runs, so its missing WHERE
            // is just as missing as it would be without the EXPLAIN.
            result.unqualifiedWrite = lacksTopLevelWhere(scanner);
        }
        return result;
    }

    result.verb = word.toString();
    result.kind = kindForVerb(word);

    // COPY moves data in both directions, and only one of them writes.
    if (equalsKeyword(word, "COPY")) {
        result.kind = StatementKind::Read;
        QStringView next;
        while (!(next = scanner.nextWord()).isEmpty()) {
            if (scanner.lastWordDepth() == 0 && equalsKeyword(next, "FROM")) {
                result.kind = StatementKind::Write;
                break;
            }
            if (scanner.lastWordDepth() == 0 && equalsKeyword(next, "TO")) {
                break;
            }
        }
        return result;
    }

    // An UPDATE or DELETE with no WHERE is the statement that empties a table
    // when a row was meant.
    if (equalsKeyword(word, "UPDATE") || equalsKeyword(word, "DELETE")) {
        result.unqualifiedWrite = lacksTopLevelWhere(scanner);
    }

    return result;
}

} // namespace bazashi::core::sql
