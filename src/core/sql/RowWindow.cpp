// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/RowWindow.h"

#include <QStringList>

#include "core/sql/Classifier.h"

namespace bazashi::core::sql {
namespace {

bool isWordChar(QChar c) {
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('$');
}

/// The words outside quotes and comments, lower-cased, in order: only those
/// outside parentheses unless `everyDepth`. The same lexical rules as the
/// splitter: quotes with doubled-quote escapes, E-strings with backslash
/// escapes, nested block comments, dollar quoting.
QStringList wordsOf(QStringView sql, bool everyDepth) {
    QStringList words;
    int depth = 0;
    qsizetype i = 0;
    const qsizetype n = sql.size();
    while (i < n) {
        const QChar c = sql.at(i);
        const QChar next = i + 1 < n ? sql.at(i + 1) : QChar();
        if (c == QLatin1Char('-') && next == QLatin1Char('-')) {
            while (i < n && sql.at(i) != QLatin1Char('\n')) {
                ++i;
            }
            continue;
        }
        if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
            int nesting = 0;
            while (i < n) {
                if (sql.at(i) == QLatin1Char('/') && i + 1 < n &&
                    sql.at(i + 1) == QLatin1Char('*')) {
                    ++nesting;
                    i += 2;
                } else if (sql.at(i) == QLatin1Char('*') && i + 1 < n &&
                           sql.at(i + 1) == QLatin1Char('/')) {
                    i += 2;
                    if (--nesting == 0) {
                        break;
                    }
                } else {
                    ++i;
                }
            }
            continue;
        }
        if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            const bool escapes =
                c == QLatin1Char('\'') && i > 0 &&
                (sql.at(i - 1) == QLatin1Char('E') || sql.at(i - 1) == QLatin1Char('e')) &&
                (i < 2 || !isWordChar(sql.at(i - 2)));
            ++i;
            while (i < n) {
                if (escapes && sql.at(i) == QLatin1Char('\\')) {
                    i += 2;
                    continue;
                }
                if (sql.at(i) == c) {
                    if (i + 1 < n && sql.at(i + 1) == c) {
                        i += 2;
                        continue;
                    }
                    break;
                }
                ++i;
            }
            ++i;
            continue;
        }
        if (c == QLatin1Char('$') && (i == 0 || !isWordChar(sql.at(i - 1)))) {
            // $tag$ ... $tag$, the tag empty or an identifier. `$1` is a
            // parameter, not a quote.
            qsizetype end = i + 1;
            while (end < n && (sql.at(end).isLetterOrNumber() || sql.at(end) == QLatin1Char('_'))) {
                ++end;
            }
            const bool tagStartsWithDigit = end > i + 1 && sql.at(i + 1).isDigit();
            if (end < n && sql.at(end) == QLatin1Char('$') && !tagStartsWithDigit) {
                const QStringView tag = sql.mid(i, end - i + 1);
                const qsizetype close = sql.indexOf(tag, end + 1);
                i = close < 0 ? n : close + tag.size();
                continue;
            }
        }
        if (c == QLatin1Char('(')) {
            ++depth;
            ++i;
            continue;
        }
        if (c == QLatin1Char(')')) {
            depth = depth > 0 ? depth - 1 : 0;
            ++i;
            continue;
        }
        if (c.isLetter() || c == QLatin1Char('_')) {
            const qsizetype start = i;
            while (i < n && isWordChar(sql.at(i))) {
                ++i;
            }
            if (depth == 0 || everyDepth) {
                words.append(sql.mid(start, i - start).toString().toLower());
            }
            continue;
        }
        ++i;
    }
    return words;
}

} // namespace

bool isPageable(QStringView statement) {
    const QStringList words = wordsOf(statement, false);
    if (words.isEmpty()) {
        return false;
    }
    static const QStringList kStarts = {QStringLiteral("select"),
                                        QStringLiteral("with"),
                                        QStringLiteral("values"),
                                        QStringLiteral("table")};
    if (!kStarts.contains(words.front())) {
        return false;
    }
    static const QStringList kOwnWindow = {QStringLiteral("limit"),
                                           QStringLiteral("offset"),
                                           QStringLiteral("fetch"),
                                           QStringLiteral("for"),
                                           QStringLiteral("into")};
    for (const QString& word : words) {
        if (kOwnWindow.contains(word)) {
            return false;
        }
    }
    // Another page is the statement run again, so it must not write. The
    // classifier judges a WITH by its outer verb, which is right for its
    // confirmations and wrong here: `WITH d AS (DELETE ... RETURNING *) SELECT
    // * FROM d` is a SELECT that deletes. A data-modifying verb anywhere, at
    // any depth, keeps the statement as written.
    static const QStringList kWrites = {QStringLiteral("insert"),
                                        QStringLiteral("update"),
                                        QStringLiteral("delete"),
                                        QStringLiteral("merge")};
    for (const QString& word : wordsOf(statement, true)) {
        if (kWrites.contains(word)) {
            return false;
        }
    }
    return classify(statement).kind == StatementKind::Read;
}

std::optional<QString> withRowWindow(QStringView statement, RowWindow window) {
    if ((window.limit <= 0 && window.offset <= 0) || !isPageable(statement)) {
        return std::nullopt;
    }
    QString sent = statement.toString();
    if (window.limit > 0) {
        sent += QStringLiteral("\nLIMIT %1").arg(window.limit);
    }
    if (window.offset > 0) {
        sent += QStringLiteral("\nOFFSET %1").arg(window.offset);
    }
    return sent;
}

} // namespace bazashi::core::sql
