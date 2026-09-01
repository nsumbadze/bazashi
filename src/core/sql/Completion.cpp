// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/Completion.h"

#include <QStringList>

namespace bazashi::core::sql {
namespace {

bool isIdentifierChar(QChar c) {
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('$');
}

/// The clause keywords after which a relation is what comes next.
bool namesARelation(QStringView word) {
    static const QStringList kKeywords = {QStringLiteral("from"),
                                          QStringLiteral("join"),
                                          QStringLiteral("update"),
                                          QStringLiteral("into"),
                                          QStringLiteral("table")};
    return kKeywords.contains(word.toString().toLower());
}

/// Walks the text once, tracking whether each offset is inside a string, a
/// quoted identifier, a line comment or a block comment.
///
/// One pass rather than a search backwards for the nearest quote: an apostrophe
/// earlier in the statement -- `'it''s'` -- would make every guess after it
/// wrong, and dollar quoting has no closing character to search for at all.
struct Lexical {
    bool inString = false;
    bool inQuotedIdentifier = false;
    bool inLineComment = false;
    int blockCommentDepth = 0;
    QString dollarTag;

    [[nodiscard]] bool inert() const {
        return inString || inLineComment || blockCommentDepth > 0 || !dollarTag.isEmpty();
    }
};

Lexical lexicalStateAt(QStringView text, int offset) {
    Lexical state;
    for (int index = 0; index < offset && index < text.size(); ++index) {
        const QChar c = text.at(index);
        const QChar next = index + 1 < text.size() ? text.at(index + 1) : QChar();

        if (!state.dollarTag.isEmpty()) {
            if (c == QLatin1Char('$')) {
                const auto end = static_cast<int>(text.indexOf(QLatin1Char('$'), index + 1));
                if (end > index && text.mid(index, end - index + 1).toString() == state.dollarTag) {
                    state.dollarTag.clear();
                    index = end;
                }
            }
            continue;
        }
        if (state.inLineComment) {
            if (c == QLatin1Char('\n')) {
                state.inLineComment = false;
            }
            continue;
        }
        if (state.blockCommentDepth > 0) {
            if (c == QLatin1Char('*') && next == QLatin1Char('/')) {
                --state.blockCommentDepth;
                ++index;
            } else if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
                ++state.blockCommentDepth;
                ++index;
            }
            continue;
        }
        if (state.inString) {
            if (c == QLatin1Char('\'')) {
                // A doubled quote is an escaped one and the string continues.
                if (next == QLatin1Char('\'')) {
                    ++index;
                } else {
                    state.inString = false;
                }
            }
            continue;
        }
        if (state.inQuotedIdentifier) {
            if (c == QLatin1Char('"')) {
                if (next == QLatin1Char('"')) {
                    ++index;
                } else {
                    state.inQuotedIdentifier = false;
                }
            }
            continue;
        }

        if (c == QLatin1Char('\'')) {
            state.inString = true;
        } else if (c == QLatin1Char('"')) {
            state.inQuotedIdentifier = true;
        } else if (c == QLatin1Char('-') && next == QLatin1Char('-')) {
            state.inLineComment = true;
            ++index;
        } else if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
            state.blockCommentDepth = 1;
            ++index;
        } else if (c == QLatin1Char('$')) {
            const auto end = static_cast<int>(text.indexOf(QLatin1Char('$'), index + 1));
            if (end > index) {
                const QStringView tag = text.mid(index, end - index + 1);
                bool plausible = true;
                for (int i = 1; i < tag.size() - 1; ++i) {
                    if (!isIdentifierChar(tag.at(i))) {
                        plausible = false;
                        break;
                    }
                }
                if (plausible) {
                    state.dollarTag = tag.toString();
                    index = end;
                }
            }
        }
    }
    return state;
}

/// The identifier ending at `end`, and where it starts. Handles a quoted one.
QString identifierBefore(QStringView text, int end, int* start) {
    int index = end;
    if (index > 0 && text.at(index - 1) == QLatin1Char('"')) {
        int open = index - 2;
        while (open >= 0 && text.at(open) != QLatin1Char('"')) {
            --open;
        }
        if (open >= 0) {
            *start = open;
            return text.mid(open + 1, index - open - 2).toString();
        }
    }
    while (index > 0 && isIdentifierChar(text.at(index - 1))) {
        --index;
    }
    *start = index;
    return text.mid(index, end - index).toString();
}

} // namespace

CompletionContext completionAt(QStringView text, int cursorUtf16) {
    CompletionContext context;
    const int cursor = qBound(0, cursorUtf16, static_cast<int>(text.size()));

    const Lexical state = lexicalStateAt(text, cursor);
    if (state.inert()) {
        // Inside a literal or a comment. A list here is noise, and accepting
        // one would rewrite text that is not an identifier.
        context.suppressed = true;
        return context;
    }

    int prefixStart = cursor;
    context.prefix = identifierBefore(text, cursor, &prefixStart);
    context.prefixOffset = prefixStart;

    // `something.` -- the columns of whatever it names.
    int beforePrefix = prefixStart;
    while (beforePrefix > 0 && text.at(beforePrefix - 1).isSpace()) {
        --beforePrefix;
    }
    if (beforePrefix > 0 && text.at(beforePrefix - 1) == QLatin1Char('.')) {
        int qualifierStart = 0;
        context.qualifier = identifierBefore(text, beforePrefix - 1, &qualifierStart);
        if (!context.qualifier.isEmpty()) {
            context.kind = CompletionKind::Columns;
            return context;
        }
    }

    // Otherwise: the last word before the prefix decides. FROM, JOIN and the
    // rest are followed by a relation; everything else could be anything.
    int wordEnd = prefixStart;
    while (wordEnd > 0 && text.at(wordEnd - 1).isSpace()) {
        --wordEnd;
    }
    if (wordEnd > 0) {
        int wordStart = 0;
        const QString word = identifierBefore(text, wordEnd, &wordStart);
        if (namesARelation(word)) {
            context.kind = CompletionKind::Relations;
        }
    }
    return context;
}

QHash<QString, QString> aliasesIn(QStringView text) {
    QHash<QString, QString> aliases;

    int index = 0;
    while (index < text.size()) {
        if (!isIdentifierChar(text.at(index))) {
            ++index;
            continue;
        }
        const int start = index;
        while (index < text.size() && isIdentifierChar(text.at(index))) {
            ++index;
        }
        const QString word = text.mid(start, index - start).toString().toLower();
        if (word != QStringLiteral("from") && word != QStringLiteral("join") &&
            word != QStringLiteral("update")) {
            continue;
        }

        // The relation, then optionally AS, then the alias.
        const auto readIdentifier = [&text](int& at) {
            while (at < text.size() && text.at(at).isSpace()) {
                ++at;
            }
            const int from = at;
            while (at < text.size() &&
                   (isIdentifierChar(text.at(at)) || text.at(at) == QLatin1Char('.'))) {
                ++at;
            }
            return text.mid(from, at - from).toString();
        };

        int at = index;
        const QString relation = readIdentifier(at);
        if (relation.isEmpty()) {
            continue;
        }
        QString alias = readIdentifier(at);
        if (alias.compare(QStringLiteral("as"), Qt::CaseInsensitive) == 0) {
            alias = readIdentifier(at);
        }
        // A word that is really the next clause is not an alias. Without this,
        // `FROM customer WHERE ...` would register `WHERE` as an alias for
        // `customer`, and `where.` would then offer its columns.
        static const QStringList kClauses = {QStringLiteral("where"),
                                             QStringLiteral("join"),
                                             QStringLiteral("inner"),
                                             QStringLiteral("left"),
                                             QStringLiteral("right"),
                                             QStringLiteral("full"),
                                             QStringLiteral("cross"),
                                             QStringLiteral("on"),
                                             QStringLiteral("group"),
                                             QStringLiteral("order"),
                                             QStringLiteral("limit"),
                                             QStringLiteral("having"),
                                             QStringLiteral("union"),
                                             QStringLiteral("set"),
                                             QStringLiteral("using"),
                                             QStringLiteral("returning"),
                                             QStringLiteral("offset"),
                                             QStringLiteral("window")};
        if (!alias.isEmpty() && !kClauses.contains(alias.toLower())) {
            aliases.insert(alias, relation);
        }
        index = at;
    }
    return aliases;
}

} // namespace bazashi::core::sql
