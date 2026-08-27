// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SqlHighlighter.h"

#include <QStringList>

#include <algorithm>
#include <limits>

#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// Reserved words and the statement vocabulary a developer actually types.
/// Deliberately not the full PostgreSQL keyword list: highlighting every
/// reserved word turns the editor into confetti.
QString keywordAlternation() {
    static const QStringList keywords = {
        QStringLiteral("ABORT"),      QStringLiteral("ALL"),          QStringLiteral("ALTER"),
        QStringLiteral("ANALYZE"),    QStringLiteral("AND"),          QStringLiteral("ANY"),
        QStringLiteral("AS"),         QStringLiteral("ASC"),          QStringLiteral("BEGIN"),
        QStringLiteral("BETWEEN"),    QStringLiteral("BY"),           QStringLiteral("CASCADE"),
        QStringLiteral("CASE"),       QStringLiteral("CAST"),         QStringLiteral("CHECK"),
        QStringLiteral("COLUMN"),     QStringLiteral("COMMIT"),       QStringLiteral("CONFLICT"),
        QStringLiteral("CONSTRAINT"), QStringLiteral("CREATE"),       QStringLiteral("CROSS"),
        QStringLiteral("DEFAULT"),    QStringLiteral("DELETE"),       QStringLiteral("DESC"),
        QStringLiteral("DISTINCT"),   QStringLiteral("DO"),           QStringLiteral("DROP"),
        QStringLiteral("ELSE"),       QStringLiteral("END"),          QStringLiteral("EXCEPT"),
        QStringLiteral("EXISTS"),     QStringLiteral("EXPLAIN"),      QStringLiteral("FALSE"),
        QStringLiteral("FOR"),        QStringLiteral("FOREIGN"),      QStringLiteral("FROM"),
        QStringLiteral("FULL"),       QStringLiteral("GRANT"),        QStringLiteral("GROUP"),
        QStringLiteral("HAVING"),     QStringLiteral("IF"),           QStringLiteral("ILIKE"),
        QStringLiteral("IN"),         QStringLiteral("INDEX"),        QStringLiteral("INNER"),
        QStringLiteral("INSERT"),     QStringLiteral("INTERSECT"),    QStringLiteral("INTO"),
        QStringLiteral("IS"),         QStringLiteral("JOIN"),         QStringLiteral("KEY"),
        QStringLiteral("LATERAL"),    QStringLiteral("LEFT"),         QStringLiteral("LIKE"),
        QStringLiteral("LIMIT"),      QStringLiteral("MATERIALIZED"), QStringLiteral("NOT"),
        QStringLiteral("NULL"),       QStringLiteral("NULLS"),        QStringLiteral("OFFSET"),
        QStringLiteral("ON"),         QStringLiteral("OR"),           QStringLiteral("ORDER"),
        QStringLiteral("OUTER"),      QStringLiteral("OVER"),         QStringLiteral("PARTITION"),
        QStringLiteral("PRIMARY"),    QStringLiteral("REFERENCES"),   QStringLiteral("REFRESH"),
        QStringLiteral("RETURNING"),  QStringLiteral("REVOKE"),       QStringLiteral("RIGHT"),
        QStringLiteral("ROLLBACK"),   QStringLiteral("SCHEMA"),       QStringLiteral("SELECT"),
        QStringLiteral("SET"),        QStringLiteral("TABLE"),        QStringLiteral("THEN"),
        QStringLiteral("TRUE"),       QStringLiteral("TRUNCATE"),     QStringLiteral("UNION"),
        QStringLiteral("UNIQUE"),     QStringLiteral("UPDATE"),       QStringLiteral("USING"),
        QStringLiteral("VACUUM"),     QStringLiteral("VALUES"),       QStringLiteral("VIEW"),
        QStringLiteral("WHEN"),       QStringLiteral("WHERE"),        QStringLiteral("WITH"),
    };
    static const QString pattern =
        QStringLiteral("\\b(?:") + keywords.join(QLatin1Char('|')) + QStringLiteral(")\\b");
    return pattern;
}

QString typeAlternation() {
    static const QStringList types = {
        QStringLiteral("BIGINT"),   QStringLiteral("BIGSERIAL"),   QStringLiteral("BOOLEAN"),
        QStringLiteral("BOOL"),     QStringLiteral("BYTEA"),       QStringLiteral("CHAR"),
        QStringLiteral("DATE"),     QStringLiteral("DECIMAL"),     QStringLiteral("DOUBLE"),
        QStringLiteral("FLOAT"),    QStringLiteral("INET"),        QStringLiteral("INTEGER"),
        QStringLiteral("INTERVAL"), QStringLiteral("INT"),         QStringLiteral("JSONB"),
        QStringLiteral("JSON"),     QStringLiteral("NUMERIC"),     QStringLiteral("PRECISION"),
        QStringLiteral("REAL"),     QStringLiteral("SERIAL"),      QStringLiteral("SMALLINT"),
        QStringLiteral("TEXT"),     QStringLiteral("TIMESTAMPTZ"), QStringLiteral("TIMESTAMP"),
        QStringLiteral("TIMETZ"),   QStringLiteral("TIME"),        QStringLiteral("UUID"),
        QStringLiteral("VARCHAR"),  QStringLiteral("XML"),
    };
    static const QString pattern =
        QStringLiteral("\\b(?:") + types.join(QLatin1Char('|')) + QStringLiteral(")\\b");
    return pattern;
}

} // namespace

SqlHighlighter::SqlHighlighter(QTextDocument* document)
    : QSyntaxHighlighter(document) {
    m_keywordPattern =
        QRegularExpression(keywordAlternation(), QRegularExpression::CaseInsensitiveOption);
    m_typePattern =
        QRegularExpression(typeAlternation(), QRegularExpression::CaseInsensitiveOption);
    m_functionPattern = QRegularExpression(QStringLiteral("\\b([A-Za-z_][A-Za-z0-9_]*)\\s*\\("));
    m_numberPattern =
        QRegularExpression(QStringLiteral("\\b\\d+(?:\\.\\d+)?(?:[eE][+-]?\\d+)?\\b"));

    refreshFormats();
}

void SqlHighlighter::refreshFormats() {
    const Palette& palette = ThemeManager::shared().palette();

    m_keyword.setForeground(palette.keyword);
    m_keyword.setFontWeight(QFont::DemiBold);
    m_type.setForeground(palette.function);
    m_string.setForeground(palette.string);
    m_number.setForeground(palette.number);
    m_comment.setForeground(palette.comment);
    m_comment.setFontItalic(true);
    m_function.setForeground(palette.function);
    m_identifier.setForeground(palette.foreground);
    m_operator.setForeground(palette.operatorColor);

    rehighlight();
}

void SqlHighlighter::applyFormat(qsizetype start, qsizetype count, const QTextCharFormat& format) {
    if (count <= 0 || start < 0) {
        return;
    }
    // A text block longer than INT_MAX is not something a person typed, but
    // clamping is still cheaper than an implementation-defined conversion.
    constexpr qsizetype kMax = std::numeric_limits<int>::max();
    setFormat(
        static_cast<int>(std::min(start, kMax)), static_cast<int>(std::min(count, kMax)), format);
}

qsizetype SqlHighlighter::handleContinuation(const QString& text) {
    // Returns where ordinary highlighting may start, after closing whatever
    // multi-line construct the previous block left open.
    const int state = previousBlockState();

    if (state == StateBlockComment) {
        const qsizetype end = text.indexOf(QStringLiteral("*/"));
        if (end < 0) {
            applyFormat(0, text.length(), m_comment);
            setCurrentBlockState(StateBlockComment);
            return text.length();
        }
        applyFormat(0, end + 2, m_comment);
        return end + 2;
    }

    if (state == StateDollarQuote) {
        // Any $...$ closes it here. Tracking the exact tag across blocks would
        // need per-block user data; the editor is forgiving about this in a way
        // the statement splitter is not, and the splitter is what decides what
        // actually gets executed.
        static const QRegularExpression closing(
            QStringLiteral("\\$[A-Za-z_][A-Za-z0-9_]*\\$|\\$\\$"));
        const QRegularExpressionMatch match = closing.match(text);
        if (!match.hasMatch()) {
            applyFormat(0, text.length(), m_string);
            setCurrentBlockState(StateDollarQuote);
            return text.length();
        }
        applyFormat(0, match.capturedEnd(), m_string);
        return match.capturedEnd();
    }

    return 0;
}

void SqlHighlighter::highlightBlock(const QString& text) {
    setCurrentBlockState(StateNone);

    const qsizetype resume = handleContinuation(text);
    if (resume >= text.length()) {
        return;
    }

    // Words first, then quoted spans and comments paint over them. Doing it the
    // other way round would leave keyword colouring inside string literals.
    for (auto it = m_keywordPattern.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        applyFormat(match.capturedStart(), match.capturedLength(), m_keyword);
    }
    for (auto it = m_typePattern.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        applyFormat(match.capturedStart(), match.capturedLength(), m_type);
    }
    for (auto it = m_functionPattern.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        applyFormat(match.capturedStart(1), match.capturedLength(1), m_function);
    }
    for (auto it = m_numberPattern.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        applyFormat(match.capturedStart(), match.capturedLength(), m_number);
    }

    highlightSingleLineConstructs(text);
}

void SqlHighlighter::highlightSingleLineConstructs(const QString& text) {
    const qsizetype length = text.length();
    qsizetype i = 0;

    while (i < length) {
        const QChar c = text.at(i);

        if (c == QLatin1Char('-') && i + 1 < length && text.at(i + 1) == QLatin1Char('-')) {
            applyFormat(i, length - i, m_comment);
            return;
        }

        if (c == QLatin1Char('/') && i + 1 < length && text.at(i + 1) == QLatin1Char('*')) {
            const qsizetype end = text.indexOf(QStringLiteral("*/"), i + 2);
            if (end < 0) {
                applyFormat(i, length - i, m_comment);
                setCurrentBlockState(StateBlockComment);
                return;
            }
            applyFormat(i, end + 2 - i, m_comment);
            i = end + 2;
            continue;
        }

        if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            const QChar quote = c;
            const bool isIdentifier = quote == QLatin1Char('"');
            qsizetype j = i + 1;
            while (j < length) {
                if (text.at(j) == quote) {
                    if (j + 1 < length && text.at(j + 1) == quote) {
                        j += 2;
                        continue;
                    }
                    ++j;
                    break;
                }
                ++j;
            }
            applyFormat(i, j - i, isIdentifier ? m_identifier : m_string);
            i = j;
            continue;
        }

        if (c == QLatin1Char('$')) {
            static const QRegularExpression tag(
                QStringLiteral("^\\$[A-Za-z_][A-Za-z0-9_]*\\$|^\\$\\$"));
            const QRegularExpressionMatch opener = tag.match(text.mid(i));
            if (opener.hasMatch()) {
                const QString tagText = opener.captured();
                const qsizetype close = text.indexOf(tagText, i + tagText.length());
                if (close < 0) {
                    applyFormat(i, length - i, m_string);
                    setCurrentBlockState(StateDollarQuote);
                    return;
                }
                applyFormat(i, close + tagText.length() - i, m_string);
                i = close + tagText.length();
                continue;
            }
        }

        ++i;
    }
}

} // namespace bazashi::ui
