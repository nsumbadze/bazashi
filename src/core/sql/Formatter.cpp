// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/Formatter.h"

#include <QSet>
#include <QStringList>

namespace bazashi::core::sql {
namespace {

/// Clauses that start a line of their own.
const QSet<QString>& lineStarters() {
    static const QSet<QString> kWords = {
        QStringLiteral("select"),    QStringLiteral("from"),      QStringLiteral("where"),
        QStringLiteral("group"),     QStringLiteral("having"),    QStringLiteral("order"),
        QStringLiteral("limit"),     QStringLiteral("offset"),    QStringLiteral("union"),
        QStringLiteral("intersect"), QStringLiteral("except"),    QStringLiteral("values"),
        QStringLiteral("insert"),    QStringLiteral("update"),    QStringLiteral("delete"),
        QStringLiteral("set"),       QStringLiteral("returning"), QStringLiteral("join"),
        QStringLiteral("inner"),     QStringLiteral("left"),      QStringLiteral("right"),
        QStringLiteral("full"),      QStringLiteral("cross"),     QStringLiteral("with"),
    };
    return kWords;
}

/// Words that continue the clause above them and are indented under it.
const QSet<QString>& continuations() {
    static const QSet<QString> kWords = {
        QStringLiteral("and"), QStringLiteral("or"), QStringLiteral("on")};
    return kWords;
}

const QSet<QString>& upperCased() {
    static const QSet<QString> kWords = {
        QStringLiteral("select"), QStringLiteral("from"),   QStringLiteral("where"),
        QStringLiteral("group"),  QStringLiteral("by"),     QStringLiteral("having"),
        QStringLiteral("order"),  QStringLiteral("limit"),  QStringLiteral("offset"),
        QStringLiteral("and"),    QStringLiteral("or"),     QStringLiteral("not"),
        QStringLiteral("join"),   QStringLiteral("inner"),  QStringLiteral("left"),
        QStringLiteral("right"),  QStringLiteral("full"),   QStringLiteral("cross"),
        QStringLiteral("on"),     QStringLiteral("as"),     QStringLiteral("insert"),
        QStringLiteral("into"),   QStringLiteral("values"), QStringLiteral("update"),
        QStringLiteral("set"),    QStringLiteral("delete"), QStringLiteral("returning"),
        QStringLiteral("union"),  QStringLiteral("all"),    QStringLiteral("distinct"),
        QStringLiteral("with"),   QStringLiteral("case"),   QStringLiteral("when"),
        QStringLiteral("then"),   QStringLiteral("else"),   QStringLiteral("end"),
        QStringLiteral("is"),     QStringLiteral("null"),   QStringLiteral("in"),
        QStringLiteral("like"),   QStringLiteral("ilike"),  QStringLiteral("between"),
        QStringLiteral("exists"), QStringLiteral("asc"),    QStringLiteral("desc"),
    };
    return kWords;
}

bool isWordChar(QChar c) {
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('$');
}

/// One token: a word, a literal, a comment, a bracket, or a single character.
/// Literals and comments come back whole so nothing inside them is touched.
struct Token {
    QString text;
    bool isWord = false;
    bool isOpaque = false; ///< A literal, a quoted identifier or a comment.
};

QList<Token> tokenize(QStringView text) {
    QList<Token> tokens;

    for (int index = 0; index < text.size();) {
        const QChar c = text.at(index);
        const QChar next = index + 1 < text.size() ? text.at(index + 1) : QChar();

        if (c.isSpace()) {
            ++index;
            continue;
        }

        // A line comment runs to the newline; a block comment nests.
        if (c == QLatin1Char('-') && next == QLatin1Char('-')) {
            const int end = static_cast<int>(text.indexOf(QLatin1Char('\n'), index));
            const int stop = end < 0 ? static_cast<int>(text.size()) : end;
            tokens.append({.text = text.mid(index, stop - index).toString(),
                           .isWord = false,
                           .isOpaque = true});
            index = stop;
            continue;
        }
        if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
            int depth = 1;
            int scan = index + 2;
            while (scan < text.size() && depth > 0) {
                if (text.at(scan) == QLatin1Char('/') && scan + 1 < text.size() &&
                    text.at(scan + 1) == QLatin1Char('*')) {
                    ++depth;
                    scan += 2;
                } else if (text.at(scan) == QLatin1Char('*') && scan + 1 < text.size() &&
                           text.at(scan + 1) == QLatin1Char('/')) {
                    --depth;
                    scan += 2;
                } else {
                    ++scan;
                }
            }
            tokens.append({.text = text.mid(index, scan - index).toString(),
                           .isWord = false,
                           .isOpaque = true});
            index = scan;
            continue;
        }

        if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            const QChar quote = c;
            int scan = index + 1;
            while (scan < text.size()) {
                if (text.at(scan) == quote) {
                    if (scan + 1 < text.size() && text.at(scan + 1) == quote) {
                        scan += 2;
                        continue;
                    }
                    ++scan;
                    break;
                }
                ++scan;
            }
            tokens.append({.text = text.mid(index, scan - index).toString(),
                           .isWord = false,
                           .isOpaque = true});
            index = scan;
            continue;
        }

        // Dollar quoting: $$ … $$ or $tag$ … $tag$. The body is untouchable,
        // and it is where a formatter that guesses does the most damage.
        if (c == QLatin1Char('$')) {
            const int close = static_cast<int>(text.indexOf(QLatin1Char('$'), index + 1));
            if (close > index) {
                const QString tag = text.mid(index, close - index + 1).toString();
                bool plausible = true;
                for (int i = 1; i < tag.size() - 1; ++i) {
                    if (!isWordChar(tag.at(i))) {
                        plausible = false;
                        break;
                    }
                }
                if (plausible) {
                    const int end = static_cast<int>(text.indexOf(tag, close + 1));
                    const int stop = end < 0 ? static_cast<int>(text.size())
                                             : end + static_cast<int>(tag.size());
                    tokens.append({.text = text.mid(index, stop - index).toString(),
                                   .isWord = false,
                                   .isOpaque = true});
                    index = stop;
                    continue;
                }
            }
        }

        if (isWordChar(c)) {
            int scan = index;
            while (scan < text.size() && isWordChar(text.at(scan))) {
                ++scan;
            }
            tokens.append({.text = text.mid(index, scan - index).toString(),
                           .isWord = true,
                           .isOpaque = false});
            index = scan;
            continue;
        }

        tokens.append({.text = QString(c), .isWord = false, .isOpaque = false});
        ++index;
    }
    return tokens;
}

} // namespace

QString format(QStringView statement) {
    const QList<Token> tokens = tokenize(statement);
    if (tokens.isEmpty()) {
        // Whitespace and nothing else. Handing it back unchanged would make
        // "format" the one command that leaves trailing blanks behind.
        return {};
    }

    QStringList lines;
    QString current;
    QString indent;
    int depth = 0;

    // The indent is kept beside the line rather than inside it. Building it
    // into `current` and then trimming on the way out silently removed it.
    const auto flush = [&lines, &current, &indent] {
        const QString trimmed = current.trimmed();
        if (!trimmed.isEmpty()) {
            lines.append(indent + trimmed);
        }
        current.clear();
        indent.clear();
    };

    for (int index = 0; index < tokens.size(); ++index) {
        const Token& token = tokens.at(index);
        const QString lower = token.isWord ? token.text.toLower() : token.text;

        // Only at the top level: a SELECT inside brackets is a subquery, and
        // breaking it out to column zero reads as a second statement.
        const bool starts = token.isWord && depth == 0 && lineStarters().contains(lower);
        const bool continues = token.isWord && depth == 0 && continuations().contains(lower);

        if ((starts || continues) && !current.trimmed().isEmpty()) {
            flush();
        }
        if (continues && current.trimmed().isEmpty()) {
            indent = QStringLiteral("  ");
        }

        QString piece = token.text;
        if (token.isWord && upperCased().contains(lower)) {
            // Keywords upper-cased; everything else keeps the case it was
            // written in, because an identifier's case can matter and a
            // formatter has no way to know which.
            piece = token.text.toUpper();
        }

        // No space before these.
        const bool tight =
            !token.isOpaque && piece.size() == 1 && QStringLiteral(",.);").contains(piece);
        // Nor after an opening bracket, nor after a dot: `schema.table` and
        // `count(*)` are one thing each, and a space in either is wrong rather
        // than merely untidy.
        const bool afterOpen =
            current.endsWith(QLatin1Char('(')) || current.endsWith(QLatin1Char('.'));
        // A bracket opening a call hugs the name before it; one opening a
        // grouping after a keyword does not.
        const bool afterKeyword = index > 0 && tokens.at(index - 1).isWord &&
                                  upperCased().contains(tokens.at(index - 1).text.toLower());
        const bool callBracket = piece == QStringLiteral("(") && !current.isEmpty() &&
                                 !afterKeyword &&
                                 (isWordChar(current.back()) || current.endsWith(QLatin1Char(')')));

        if (!current.isEmpty() && !current.endsWith(QLatin1Char(' ')) && !tight && !afterOpen &&
            !callBracket) {
            current += QLatin1Char(' ');
        }
        current += piece;

        if (piece == QStringLiteral("(")) {
            ++depth;
        } else if (piece == QStringLiteral(")")) {
            depth = qMax(0, depth - 1);
        } else if (piece == QStringLiteral(";")) {
            flush();
        }
    }
    flush();

    return lines.join(QLatin1Char('\n'));
}

} // namespace bazashi::core::sql
