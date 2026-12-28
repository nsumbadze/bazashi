// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/Classifier.h"

#include <QHash>
#include <QList>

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
                m_afterDot = start > 0 && m_sql[start - 1] == QLatin1Char('.');
                return m_sql.mid(start, m_index - start);
            }
            ++m_index;
        }
        return {};
    }

    [[nodiscard]] int lastWordDepth() const noexcept { return m_lastWordDepth; }
    /// `t.delete` is a column, whatever its name.
    [[nodiscard]] bool lastWordFollowsADot() const noexcept { return m_afterDot; }

private:
    bool skipComment() {
        if (m_index + 1 >= m_sql.size()) {
            return false;
        }
        if (m_sql[m_index] == QLatin1Char('-') && m_sql[m_index + 1] == QLatin1Char('-')) {
            // The server ends one at a carriage return as well.
            while (m_index < m_sql.size() && m_sql[m_index] != QLatin1Char('\n') &&
                   m_sql[m_index] != QLatin1Char('\r')) {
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
    bool m_afterDot = false;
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

struct Word {
    QStringView text;
    int depth = 0;
    bool afterDot = false;

    [[nodiscard]] bool is(const char* keyword) const {
        return !afterDot && equalsKeyword(text, keyword);
    }
    template<typename... Keywords>
    [[nodiscard]] bool isAny(Keywords... keywords) const {
        return (is(keywords) || ...);
    }
};

using Words = QList<Word>;

Words wordsOf(QStringView sql) {
    Words words;
    Scanner scanner(sql);
    for (QStringView text = scanner.nextWord(); !text.isEmpty(); text = scanner.nextWord()) {
        words.append(Word{.text = text,
                          .depth = scanner.lastWordDepth(),
                          .afterDot = scanner.lastWordFollowsADot()});
    }
    return words;
}

/// Whether the word at `at` starts a data-modifying statement, rather than
/// being the same word inside another one: `FOR UPDATE` takes a lock, and
/// `ON CONFLICT DO UPDATE` and `WHEN MATCHED THEN DELETE` belong to an INSERT
/// or a MERGE that has been counted already.
///
/// A column called `delete` counts, which costs a prompt nobody needed. The
/// other way round costs a write nobody was asked about.
bool startsAWrite(const Words& words, qsizetype at) {
    if (!words.at(at).isAny("INSERT", "UPDATE", "DELETE", "MERGE")) {
        return false;
    }
    if (at == 0) {
        return true;
    }
    const Word& before = words.at(at - 1);
    const bool lock =
        words.at(at).is("UPDATE") &&
        (before.is("FOR") || (before.is("KEY") && at > 1 && words.at(at - 2).is("NO")));
    return !lock && !before.isAny("DO", "THEN");
}

/// True when the UPDATE or DELETE at `at` has no WHERE of its own. Only the
/// same depth counts: the WHERE inside `USING (SELECT ... WHERE ...)`
/// qualifies the subquery, not the delete, and once the depth drops below it
/// the statement is over.
bool lacksWhere(const Words& words, qsizetype at) {
    const int depth = words.at(at).depth;
    if (!words.at(at).isAny("UPDATE", "DELETE")) {
        return false;
    }
    for (qsizetype i = at + 1; i < words.size() && words.at(i).depth >= depth; ++i) {
        if (words.at(i).depth == depth && words.at(i).is("WHERE")) {
            return false;
        }
    }
    return true;
}

/// Marks `result` as a write if any statement nested from `from` on is one.
void lookForNestedWrites(const Words& words, qsizetype from, Classification& result) {
    for (qsizetype i = from; i < words.size(); ++i) {
        if (!startsAWrite(words, i)) {
            continue;
        }
        if (result.kind != StatementKind::Write) {
            result.kind = StatementKind::Write;
            result.verb = words.at(i).text.toString();
        }
        result.unqualifiedWrite = result.unqualifiedWrite || lacksWhere(words, i);
    }
}

/// `SELECT ... INTO t` creates a table and fills it. INTO is reserved, so in a
/// query it means nothing else.
void lookForInto(const Words& words, qsizetype from, Classification& result) {
    for (qsizetype i = from; result.kind == StatementKind::Read && i < words.size(); ++i) {
        if (words.at(i).is("INTO")) {
            result.kind = StatementKind::Write;
            result.verb = QStringLiteral("SELECT INTO");
        }
    }
}

Classification classifyFrom(const Words& words, qsizetype at);

/// A leading CTE hides the real verb: `WITH x AS (...) DELETE FROM t` is a
/// delete, and so is `WITH x AS (DELETE ...) SELECT`.
Classification classifyWith(const Words& words, qsizetype at) {
    Classification result;
    result.verb = QStringLiteral("WITH");
    for (qsizetype i = at + 1; i < words.size(); ++i) {
        if (words.at(i).depth == words.at(at).depth &&
            words.at(i).isAny("SELECT", "VALUES", "TABLE", "INSERT", "UPDATE", "DELETE", "MERGE")) {
            result.verb = words.at(i).text.toString();
            result.kind = kindForVerb(words.at(i).text);
            break;
        }
    }
    lookForNestedWrites(words, at + 1, result);
    lookForInto(words, at + 1, result);
    return result;
}

/// `EXPLAIN DELETE ...` plans. `EXPLAIN ANALYZE DELETE ...` *runs* the delete
/// and then reports on it. Treating every EXPLAIN as a read would be wrong
/// about precisely the case that destroys data.
Classification classifyExplain(const Words& words, qsizetype at) {
    bool analyze = false;
    qsizetype inner = at + 1;
    // At any depth, since the statement may be in parentheses as the options
    // are. No option shares a name with one of these.
    while (inner < words.size() && !words.at(inner).isAny("SELECT",
                                                          "VALUES",
                                                          "TABLE",
                                                          "WITH",
                                                          "INSERT",
                                                          "UPDATE",
                                                          "DELETE",
                                                          "MERGE",
                                                          "CREATE",
                                                          "REFRESH",
                                                          "DECLARE",
                                                          "EXECUTE")) {
        analyze = analyze || words.at(inner).isAny("ANALYZE", "ANALYSE");
        ++inner;
    }

    Classification result;
    result.kind = StatementKind::Read;
    result.verb = QStringLiteral("EXPLAIN");
    if (inner == words.size()) {
        return result;
    }
    const Classification explained = classifyFrom(words, inner);
    if (!analyze) {
        // A plan is a plan, whatever it is a plan of.
        result.verb = explained.verb;
        return result;
    }
    result = explained;
    result.executesDespiteExplain = result.changesAnything();
    return result;
}

/// COPY moves data in both directions. Reading a table out is a read; loading
/// one, running a program, or copying out the rows a write returns is not.
Classification classifyCopy(const Words& words, qsizetype at) {
    Classification result;
    result.kind = StatementKind::Read;
    result.verb = words.at(at).text.toString();
    lookForNestedWrites(words, at + 1, result);
    for (qsizetype i = at + 1; i < words.size(); ++i) {
        if (words.at(i).depth != words.at(at).depth || !words.at(i).isAny("FROM", "TO")) {
            continue;
        }
        const bool program = i + 1 < words.size() && words.at(i + 1).is("PROGRAM");
        if (words.at(i).is("FROM") || program) {
            result.kind = StatementKind::Write;
        }
        break;
    }
    return result;
}

Classification classifyFrom(const Words& words, qsizetype at) {
    const Word& word = words.at(at);
    if (word.is("WITH")) {
        return classifyWith(words, at);
    }
    if (word.is("EXPLAIN")) {
        return classifyExplain(words, at);
    }
    if (word.is("COPY")) {
        return classifyCopy(words, at);
    }

    Classification result;
    result.verb = word.text.toString();
    result.kind = kindForVerb(word.text);
    if (word.is("SELECT")) {
        lookForInto(words, at + 1, result);
    }
    // An UPDATE or DELETE with no WHERE is the statement that empties a table
    // when a row was meant.
    result.unqualifiedWrite = lacksWhere(words, at);
    return result;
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
    const Words words = wordsOf(sql);
    if (words.isEmpty()) {
        // Nothing to run is nothing to warn about.
        Classification nothing;
        nothing.kind = StatementKind::Read;
        return nothing;
    }
    return classifyFrom(words, 0);
}

} // namespace bazashi::core::sql
