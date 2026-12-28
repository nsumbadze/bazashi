// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/Redact.h"

#include <algorithm>
#include <array>
#include <optional>

#include "core/sql/Lexer.h"

namespace bazashi::core::sql {
namespace {

constexpr QLatin1StringView kHidden("<redacted>");

/// SQL inside a string inside a DO block inside a string. Deeper than anybody
/// writes by hand, and the point where this stops rather than trust itself.
constexpr int kMaxNesting = 8;

bool isSecretName(QStringView name) {
    constexpr std::array kNames{QLatin1StringView("password"),
                                QLatin1StringView("passwd"),
                                QLatin1StringView("sslpassword"),
                                QLatin1StringView("pgpassword")};
    return std::ranges::any_of(kNames, [name](QLatin1StringView secret) {
        return name.compare(secret, Qt::CaseInsensitive) == 0;
    });
}

/// `scheme://user:pass@host`, whatever the scheme. Only the password goes: the
/// user and the host are what make the line worth keeping at all.
///
/// Up to the last @ before a space, because a password pasted into a URL is
/// not always encoded the way it should be, and may hold a slash or an @.
QString redactUrls(const QString& text) {
    QString out;
    qsizetype copied = 0;
    qsizetype from = 0;
    while (true) {
        const qsizetype scheme = text.indexOf(QLatin1String("://"), from);
        if (scheme < 0) {
            break;
        }
        const qsizetype start = scheme + 3;
        qsizetype end = start;
        qsizetype at = -1;
        while (end < text.size() && !text.at(end).isSpace()) {
            if (text.at(end) == QLatin1Char('@')) {
                at = end;
            }
            ++end;
        }
        from = end;
        const qsizetype colon = text.indexOf(QLatin1Char(':'), start);
        if (at < 0 || colon < 0 || colon >= at) {
            continue;
        }
        out += QStringView(text).mid(copied, colon + 1 - copied);
        out += kHidden;
        copied = at;
    }
    out += QStringView(text).mid(copied);
    return out;
}

/// One pass over one level of quoting. What is inside a string or a comment is
/// read by another of these, since that is where dblink's connection strings
/// and the statements of a DO block are.
class Redactor {
public:
    Redactor(QStringView text, int nesting)
        : m_in{.sql = text},
          m_nesting(nesting) {}

    /// Empty when the nesting is too deep to follow.
    std::optional<QString> run() {
        while (!m_in.atEnd() && !m_failed) {
            step();
        }
        flush();
        return m_failed ? std::nullopt : std::optional(m_out);
    }

private:
    /// Where the reader stands relative to a secret's name.
    enum class Expect : quint8 {
        Nothing,
        /// Right after the name: a string here is the secret.
        Value,
        /// After the name and `=` or `:`: anything here is the secret.
        Assigned,
        /// After a secret string, which another may continue.
        More,
    };

    struct Quoted {
        qsizetype start = 0; ///< of the prefix, if there is one
        qsizetype body = 0;
        qsizetype bodyEnd = 0;
        qsizetype end = 0;
        bool escapes = false;
        bool closed = false;
    };

    [[nodiscard]] QStringView between(qsizetype from, qsizetype to) const {
        return m_in.sql.mid(from, to - from);
    }

    /// Copies up to the cursor as it stands.
    void copyFrom(qsizetype start) { m_code += between(start, m_in.index); }

    void flush() {
        m_out += redactUrls(m_code);
        m_code.clear();
    }

    void put(QStringView text) {
        flush();
        m_out += text;
    }

    void step() {
        const int start = m_in.index;
        const QChar c = m_in.current();

        if (c.isSpace()) {
            m_in.advance();
            copyFrom(start);
            return;
        }
        if (m_in.atLineComment() || m_in.atBlockComment()) {
            if (m_in.atLineComment()) {
                m_in.skipLineComment();
            } else {
                m_in.skipBlockComment();
            }
            // Commented-out SQL holds real passwords.
            nested(between(start, m_in.index).mid(0, 2),
                   between(start + 2, m_in.index).toString(),
                   {},
                   false);
            return;
        }
        if (c == QLatin1Char('\'')) {
            string(readQuoted(start, 0, false));
            return;
        }
        if (c == QLatin1Char('"')) {
            quotedName(start, 0);
            return;
        }
        if (c == QLatin1Char('$')) {
            const QString tag = m_in.readDollarTag();
            if (!tag.isEmpty()) {
                dollarString(tag);
                return;
            }
        }
        if (Lexer::isIdentifierChar(c)) {
            word();
            return;
        }
        symbol(c);
    }

    /// The quote is `prefix` characters on: E'', U&"", B''.
    Quoted readQuoted(int start, int prefix, bool escapes) {
        m_in.index = start + prefix;
        const QChar quote = m_in.current();
        m_in.skipQuoted(quote, escapes);
        m_in.index = std::min(m_in.index, static_cast<int>(m_in.sql.size()));

        Quoted quoted{.start = start, .body = start + prefix + 1, .escapes = escapes};
        quoted.end = m_in.index;
        // Closed when what is left after pairs are taken out ends in a quote.
        // An unterminated literal can end in one that is half of a pair.
        qsizetype quotes = 0;
        for (qsizetype i = quoted.end - 1; i >= quoted.body && m_in.sql.at(i) == quote; --i) {
            ++quotes;
        }
        quoted.closed = quotes % 2 == 1;
        quoted.bodyEnd = quoted.closed ? quoted.end - 1 : quoted.end;
        return quoted;
    }

    void string(const Quoted& quoted) {
        if (secretHere()) {
            put(QStringLiteral("'%1'").arg(kHidden));
            m_expect = Expect::More;
            // With standard_conforming_strings off, `'a\'b'` is one literal
            // and not the end of one. Which it was is the server's to say, so
            // nothing after it is kept.
            if (!quoted.escapes && quoted.bodyEnd > quoted.body &&
                m_in.sql.at(quoted.bodyEnd - 1) == QLatin1Char('\\')) {
                m_in.index = static_cast<int>(m_in.sql.size());
            }
            return;
        }
        m_expect = Expect::Nothing;
        QString body = between(quoted.body, quoted.bodyEnd).toString();
        QString plain = body;
        if (quoted.escapes) {
            plain.replace(QLatin1String("\\'"), QLatin1String("'"));
        }
        plain.replace(QLatin1String("''"), QLatin1String("'"));
        nested(between(quoted.start, quoted.body),
               plain,
               quoted.closed ? QStringView(u"'") : QStringView(),
               true,
               body);
    }

    void dollarString(const QString& tag) {
        const int start = m_in.index;
        m_in.skipDollarQuoted(tag);
        m_in.index = std::min(m_in.index, static_cast<int>(m_in.sql.size()));
        if (secretHere()) {
            put(QStringLiteral("'%1'").arg(kHidden));
            m_expect = Expect::More;
            return;
        }
        m_expect = Expect::Nothing;
        const bool closed =
            m_in.index - start >= 2 * tag.size() && between(start, m_in.index).endsWith(tag);
        const qsizetype bodyEnd = closed ? m_in.index - tag.size() : m_in.index;
        nested(tag,
               between(start + tag.size(), bodyEnd).toString(),
               closed ? QStringView(tag) : QStringView(),
               false);
    }

    /// Reads `plain` one level down. Written back as it was unless something
    /// in it was replaced, so ordinary text keeps its own escaping.
    void nested(QStringView open,
                const QString& plain,
                QStringView close,
                bool doubleQuotes,
                const QString& original = {}) {
        if (m_nesting == kMaxNesting) {
            m_failed = true;
            return;
        }
        std::optional<QString> inner = Redactor(redactUrls(plain), m_nesting + 1).run();
        if (!inner) {
            m_failed = true;
            return;
        }
        put(open);
        if (*inner == plain) {
            m_out += doubleQuotes ? original : plain;
        } else {
            m_out += doubleQuotes ? inner->replace(QLatin1Char('\''), QLatin1String("''")) : *inner;
        }
        m_out += close;
    }

    void quotedName(int start, int prefix) {
        const Quoted quoted = readQuoted(start, prefix, false);
        // JSON in a string: {"password": "x"}.
        if (m_expect == Expect::Assigned && m_nesting > 0) {
            put(QStringLiteral("\"%1\"").arg(kHidden));
            m_expect = Expect::Nothing;
            return;
        }
        m_expect = Expect::Nothing;
        if (isSecretName(between(quoted.body, quoted.bodyEnd))) {
            m_expect = Expect::Value;
        }
        copyFrom(start);
    }

    void word() {
        const int start = m_in.index;
        while (!m_in.atEnd() && Lexer::isIdentifierChar(m_in.current())) {
            m_in.advance();
        }
        QStringView text = between(start, m_in.index);

        if (!m_in.atEnd()) {
            const auto is = [&text](const char* prefix) {
                return text.compare(QLatin1StringView(prefix), Qt::CaseInsensitive) == 0;
            };
            if (m_in.current() == QLatin1Char('\'') && (is("E") || is("B") || is("X") || is("N"))) {
                string(readQuoted(start, 1, is("E")));
                return;
            }
            if (is("U") && m_in.current() == QLatin1Char('&') &&
                (m_in.peek() == QLatin1Char('\'') || m_in.peek() == QLatin1Char('"'))) {
                if (m_in.peek() == QLatin1Char('\'')) {
                    string(readQuoted(start, 2, false));
                } else {
                    quotedName(start, 2);
                }
                return;
            }
        }

        if (m_expect == Expect::Assigned) {
            const bool parameter = m_nesting == 0 && text.size() > 1 &&
                                   text.at(0) == QLatin1Char('$') &&
                                   std::ranges::all_of(text.mid(1), &isDigit);
            if (!parameter) {
                bareValue();
                return;
            }
        }

        // `PASSWORD$$x$$` is one identifier to PostgreSQL, and a statement
        // that failed is recorded like any other.
        const qsizetype dollar = text.indexOf(QLatin1Char('$'));
        if (dollar > 0 && isSecretName(text.left(dollar))) {
            m_in.index = start + static_cast<int>(dollar);
            text = text.left(dollar);
        }
        m_expect = Expect::Nothing;
        if (isSecretName(text)) {
            m_expect = Expect::Value;
        }
        copyFrom(start);
    }

    /// A value that is not a literal: password=letmein in a connection string,
    /// or `password = crypt('x', gen_salt('bf'))`. To the next space, or to the
    /// end of the parentheses if it has any, whose strings may hold spaces.
    void bareValue() {
        int depth = 0;
        while (!m_in.atEnd() && (depth > 0 || !m_in.current().isSpace())) {
            const QChar c = m_in.current();
            if (depth > 0 && c == QLatin1Char('\'')) {
                m_in.skipQuoted(c, m_in.opensEscapeString());
                continue;
            }
            m_in.advance();
            if (c == QLatin1Char('(')) {
                ++depth;
                continue;
            }
            if (c != QLatin1Char(')') || depth == 0) {
                continue;
            }
            --depth;
            if (depth == 0 && !m_in.atEnd() && QStringView(u",;)").contains(m_in.current())) {
                break;
            }
        }
        put(QStringLiteral("'%1'").arg(kHidden));
        m_expect = Expect::More;
    }

    void symbol(QChar c) {
        const bool assigns = c == QLatin1Char('=') || c == QLatin1Char(':');
        if (m_expect == Expect::Value && assigns) {
            m_expect = Expect::Assigned;
        } else if (m_expect == Expect::Assigned && !assigns && c != QLatin1Char('>')) {
            bareValue();
            return;
        } else if (m_expect == Expect::More && c == QLatin1Char('|')) {
            // 'half' || 'the other half'
        } else if (m_expect != Expect::Assigned) {
            m_expect = Expect::Nothing;
        }
        const int start = m_in.index;
        m_in.advance();
        copyFrom(start);
    }

    [[nodiscard]] static bool isDigit(QChar c) { return c.isDigit(); }
    [[nodiscard]] bool secretHere() const { return m_expect != Expect::Nothing; }

    Lexer m_in;
    int m_nesting = 0;
    QString m_out;
    /// Text outside quotes not yet in m_out: a URL may span several tokens.
    QString m_code;
    Expect m_expect = Expect::Nothing;
    bool m_failed = false;
};

} // namespace

QString redactSecrets(QStringView statement) {
    return Redactor(statement, 0)
        .run()
        .value_or(QStringLiteral("-- not recorded: too deeply nested to check for passwords"));
}

} // namespace bazashi::core::sql
