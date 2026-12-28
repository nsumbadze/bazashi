// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/PsqlScan.h"

#include <QIODevice>
#include <QObject>

#include <array>
#include <cstring>

namespace bazashi::core::sql {
namespace {

constexpr int kEnd = -1;

constexpr bool isSpace(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

constexpr bool isDigit(int c) {
    return c >= '0' && c <= '9';
}

/// A byte of a multibyte character. In UTF-8 every one of them is >= 0x80, but
/// a script can switch client_encoding to one where the second byte may be a
/// backslash, and psql then reads it as part of the character.
constexpr bool isHighByte(int c) {
    return c >= 0x80;
}

constexpr bool isIdentStart(int c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || isHighByte(c);
}

/// What may follow in a dollar-quote tag or a psql variable name: an
/// identifier character other than `$`.
constexpr bool isNameChar(int c) {
    return isIdentStart(c) || isDigit(c);
}

/// The file, a byte at a time, with lookahead.
class Reader {
public:
    Reader(QIODevice& device, const std::atomic<bool>* cancel)
        : m_device(device),
          m_cancel(cancel),
          m_buffer(kChunk, Qt::Uninitialized) {}

    [[nodiscard]] int peek(qsizetype ahead = 0) {
        if (m_at + ahead >= m_size && !fill(ahead)) {
            return kEnd;
        }
        return static_cast<unsigned char>(m_buffer.constData()[m_at + ahead]);
    }

    void advance(qsizetype count = 1) {
        for (; count > 0; --count) {
            const int c = peek();
            if (c == kEnd) {
                return;
            }
            if (c == '\n') {
                ++m_line;
            }
            m_previous = c;
            ++m_at;
        }
    }

    /// The byte before the cursor; a newline at the start of the file.
    [[nodiscard]] int previous() const noexcept { return m_previous; }
    [[nodiscard]] qint64 line() const noexcept { return m_line; }
    [[nodiscard]] qint64 nulLine() const noexcept { return m_nulLine; }
    [[nodiscard]] const QString& error() const noexcept { return m_error; }
    [[nodiscard]] bool cancelled() const noexcept { return m_cancelled; }

    void skipByteOrderMark() {
        if (peek() == 0xEF && peek(1) == 0xBB && peek(2) == 0xBF) {
            m_at += 3;
        }
    }

private:
    static constexpr qsizetype kChunk = qsizetype{1} << 20;

    /// Makes `ahead` readable. Only a handful of bytes are ever kept, so the
    /// buffer does not grow.
    bool fill(qsizetype ahead) {
        while (!m_ended && m_at + ahead >= m_size) {
            if (m_cancel != nullptr && m_cancel->load(std::memory_order_relaxed)) {
                m_cancelled = true;
                m_ended = true;
                break;
            }
            const qsizetype kept = m_size - m_at;
            std::memmove(m_buffer.data(), m_buffer.constData() + m_at, static_cast<size_t>(kept));
            m_at = 0;
            m_size = kept;
            const qint64 read = m_device.read(m_buffer.data() + kept, kChunk - kept);
            if (read < 0) {
                m_error = m_device.errorString();
            }
            if (read <= 0) {
                m_ended = true;
                break;
            }
            noteNul(kept, read);
            m_size += read;
        }
        return m_at + ahead < m_size;
    }

    void noteNul(qsizetype from, qsizetype count) {
        if (m_nulLine != 0) {
            return;
        }
        const char* start = m_buffer.constData() + from;
        const void* nul = std::memchr(start, '\0', static_cast<size_t>(count));
        if (nul == nullptr) {
            return;
        }
        m_nulLine = m_line;
        for (const char* p = m_buffer.constData(); p != nul; ++p) {
            m_nulLine += *p == '\n' ? 1 : 0;
        }
    }

    QIODevice& m_device;
    const std::atomic<bool>* m_cancel;
    QByteArray m_buffer;
    qsizetype m_at = 0;
    qsizetype m_size = 0;
    qint64 m_line = 1;
    qint64 m_nulLine = 0;
    int m_previous = '\n';
    bool m_ended = false;
    bool m_cancelled = false;
    QString m_error;
};

/// An identifier's first letters in upper case: enough to recognise the short
/// keywords that matter. A longer name is not one of them.
struct Word {
    std::array<char, 12> text{};
    std::size_t length = 0;

    void append(int c) {
        if (length < text.size()) {
            text.at(length) = static_cast<char>((c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c);
        }
        ++length;
    }
    [[nodiscard]] bool is(const char* keyword) const {
        return length == std::strlen(keyword) && length <= text.size() &&
               std::memcmp(text.data(), keyword, length) == 0;
    }
};

class Scanner {
public:
    Scanner(QIODevice& device, const std::atomic<bool>* cancel)
        : m_in(device, cancel) {}

    PsqlScan run() {
        m_in.skipByteOrderMark();
        while (!m_refusal && m_in.peek() != kEnd) {
            step();
        }

        PsqlScan scan;
        scan.readError = m_in.error();
        scan.cancelled = m_in.cancelled();
        scan.refusal = std::move(m_refusal);
        // Checked for the whole file rather than where it was met: psql loses
        // the rest of the line, so nothing after it was read as psql would.
        if (m_in.nulLine() != 0 && (!scan.refusal || scan.refusal->line >= m_in.nulLine())) {
            scan.refusal = PsqlRefusal{
                .reason = PsqlRefusal::Reason::NulByte, .line = m_in.nulLine(), .what = {}};
        }
        return scan;
    }

private:
    void refuse(PsqlRefusal::Reason reason, qint64 line, QByteArray what = {}) {
        if (!m_refusal) {
            m_refusal = PsqlRefusal{.reason = reason, .line = line, .what = std::move(what)};
        }
    }

    /// One token of SQL outside quotes and comments.
    void step() {
        const int c = m_in.peek();
        if (isSpace(c)) {
            m_in.advance();
            return;
        }
        if (c == '-' && m_in.peek(1) == '-') {
            skipLineComment();
            return;
        }
        if (c == '/' && m_in.peek(1) == '*') {
            skipBlockComment();
            return;
        }
        if (c == '\\') {
            command();
            return;
        }
        if (c == ';') {
            m_in.advance();
            // Inside parentheses, or in a function's BEGIN ... END body, psql
            // does not treat it as the end of the statement.
            if (m_parens == 0 && m_blocks == 0) {
                endStatement();
            }
            return;
        }
        if (isIdentStart(c)) {
            if ((c == 'E' || c == 'e') && m_in.peek(1) == '\'') {
                m_in.advance();
                otherToken();
                skipString(true);
                return;
            }
            word();
            return;
        }

        otherToken();
        if (c == '\'') {
            skipString(false);
        } else if (c == '"') {
            skipQuotedName();
        } else if (c == '$') {
            dollar();
        } else if (isDigit(c)) {
            number();
        } else if (c == ':') {
            colon();
        } else {
            if (c == '(') {
                ++m_parens;
            } else if (c == ')' && m_parens > 0) {
                --m_parens;
            }
            m_in.advance();
        }
    }

    void skipLineComment() {
        // A lone carriage return ends one too, for psql.
        while (m_in.peek() != kEnd && m_in.peek() != '\n' && m_in.peek() != '\r') {
            m_in.advance();
        }
    }

    void skipBlockComment() {
        int depth = 0;
        while (m_in.peek() != kEnd) {
            if (m_in.peek() == '/' && m_in.peek(1) == '*') {
                m_in.advance(2);
                ++depth;
            } else if (m_in.peek() == '*' && m_in.peek(1) == '/') {
                m_in.advance(2);
                if (--depth == 0) {
                    return;
                }
            } else {
                m_in.advance();
            }
        }
    }

    /// The quote is at the cursor. `escapes` for an E'' literal.
    ///
    /// Whether a backslash escapes in a plain literal depends on
    /// standard_conforming_strings, which the server decides and the script
    /// can change. The two readings end the literal at the same quote unless
    /// an odd run of backslashes comes right before one, so exactly that is
    /// refused. It also covers an E'' literal continued on the next line,
    /// where the second part has no E of its own.
    void skipString(bool escapes) {
        m_in.advance();
        while (m_in.peek() != kEnd) {
            if (m_in.peek() == '\\') {
                const bool afterHighByte = isHighByte(m_in.previous());
                bool odd = false;
                while (m_in.peek() == '\\') {
                    m_in.advance();
                    odd = !odd;
                }
                if (m_in.peek() != '\'') {
                    continue;
                }
                if (afterHighByte || (odd && !escapes)) {
                    refuse(PsqlRefusal::Reason::Ambiguous, m_in.line());
                    return;
                }
                if (odd) {
                    m_in.advance();
                }
                continue;
            }
            if (m_in.peek() == '\'') {
                m_in.advance();
                if (m_in.peek() != '\'') {
                    return;
                }
            }
            m_in.advance();
        }
    }

    void skipQuotedName() {
        m_in.advance();
        // A doubled quote closes and reopens, which lands in the same place.
        while (m_in.peek() != kEnd && m_in.peek() != '"') {
            m_in.advance();
        }
        m_in.advance();
    }

    void dollar() {
        QByteArray tag(1, '$');
        qsizetype ahead = 1;
        // Longer than any name PostgreSQL keeps, and shorter than the buffer.
        constexpr qsizetype kMaxTag = 4096;
        while (ahead < kMaxTag &&
               (ahead == 1 ? isIdentStart(m_in.peek(ahead)) : isNameChar(m_in.peek(ahead)))) {
            tag.append(static_cast<char>(m_in.peek(ahead)));
            ++ahead;
        }
        if (ahead == kMaxTag) {
            refuse(PsqlRefusal::Reason::Ambiguous, m_in.line());
            return;
        }
        if (m_in.peek(ahead) != '$') {
            m_in.advance(); // a parameter, or a stray sign
            return;
        }
        tag.append('$');
        m_in.advance(tag.size());
        while (m_in.peek() != kEnd) {
            if (m_in.peek() == '$' && at(tag)) {
                m_in.advance(tag.size());
                return;
            }
            m_in.advance();
        }
    }

    [[nodiscard]] bool at(const QByteArray& text) {
        for (qsizetype i = 0; i < text.size(); ++i) {
            if (m_in.peek(i) != static_cast<unsigned char>(text.at(i))) {
                return false;
            }
        }
        return true;
    }

    void number() {
        bool letters = false;
        while (isNameChar(m_in.peek()) || m_in.peek() == '.') {
            letters = letters || isIdentStart(m_in.peek());
            m_in.advance();
        }
        // `0x1$$`: a number and then a dollar quote to psql 16, a zero and
        // then the name `x1$$` to psql 15.
        if (letters && m_in.peek() == '$') {
            refuse(PsqlRefusal::Reason::Ambiguous, m_in.line());
        }
    }

    /// `::` is a cast. `:name` is a psql variable, whose name stops at a `$`
    /// or a quote where an identifier's or an E'' prefix would not.
    ///
    /// psql replaces one that is set with its value and reads that as script,
    /// backslash commands and all. Nothing here can set one, but psql sets its
    /// own, some to text the server chose. Those are all capitals, four
    /// letters or more, so the slice in `a[1:n]` is left alone.
    void colon() {
        const qint64 line = m_in.line();
        m_in.advance();
        if (m_in.peek() == ':' || m_in.peek() == '=') {
            m_in.advance();
            return;
        }
        QByteArray name(1, ':');
        qsizetype length = 0;
        bool capitals = true;
        while (isNameChar(m_in.peek())) {
            const int c = m_in.peek();
            capitals = capitals && ((c >= 'A' && c <= 'Z') || c == '_' || isDigit(c));
            if (length < 64) {
                name.append(static_cast<char>(c));
            }
            ++length;
            m_in.advance();
        }
        if (capitals && length >= 4) {
            refuse(PsqlRefusal::Reason::MetaCommand, line, std::move(name));
        }
    }

    void command() {
        const qint64 line = m_in.line();
        const bool atLineStart = m_in.previous() == '\n';
        m_in.advance();
        QByteArray name(1, '\\');
        constexpr qsizetype kMaxName = 32;
        while (name.size() < kMaxName && m_in.peek() > ' ' && m_in.peek() != '\\') {
            name.append(static_cast<char>(m_in.peek()));
            m_in.advance();
            if (name.size() == 2 && !isIdentStart(static_cast<unsigned char>(name.at(1)))) {
                break; // `\!`, `\;`, `\?`: one character, then its argument
            }
        }
        if (atLineStart && !m_started && (name == "\\restrict" || name == "\\unrestrict") &&
            restrictKeyToEndOfLine()) {
            return;
        }
        refuse(PsqlRefusal::Reason::MetaCommand, line, std::move(name));
    }

    /// ` KEY` and nothing else. The key is letters and digits by pg_dump's own
    /// rule; anything more could be a backquoted argument or a second command.
    bool restrictKeyToEndOfLine() {
        if (m_in.peek() != ' ') {
            return false;
        }
        m_in.advance();
        qsizetype length = 0;
        while (isDigit(m_in.peek()) ||
               (isIdentStart(m_in.peek()) && !isHighByte(m_in.peek()) && m_in.peek() != '_')) {
            m_in.advance();
            ++length;
        }
        if (m_in.peek() == '\r') {
            m_in.advance();
        }
        return length > 0 && (m_in.peek() == '\n' || m_in.peek() == kEnd);
    }

    void word() {
        Word text;
        while (isNameChar(m_in.peek()) || m_in.peek() == '$') {
            text.append(m_in.peek());
            m_in.advance();
        }
        trackFunctionBody(text);

        const bool first = !m_started;
        m_started = true;
        if (first) {
            m_copy = text.is("COPY");
        } else if (m_parens == 0 && text.is("TO")) {
            m_copy = false;
        }
        if (m_copy && m_afterFrom) {
            // Only the first FROM names the source; a later one is part of a
            // WHERE condition, where stdin would be a column.
            m_copyFromStdin = text.is("STDIN");
            m_copy = false;
        }
        m_afterFrom = m_parens == 0 && text.is("FROM");
    }

    /// psql's own heuristic for `CREATE FUNCTION … BEGIN ATOMIC … END`, where
    /// a semicolon does not end the statement. Followed to the letter, since
    /// what matters is where psql thinks a statement ends.
    void trackFunctionBody(const Word& text) {
        for (const char* keyword : {"CREATE", "FUNCTION", "PROCEDURE", "OR", "REPLACE"}) {
            if (m_words < m_leading.size() && text.is(keyword)) {
                m_leading.at(m_words) = keyword[0];
            }
        }
        ++m_words;

        const auto defines = [this](std::size_t index) {
            return m_leading.at(index) == 'F' || m_leading.at(index) == 'P';
        };
        const bool definition =
            m_leading.at(0) == 'C' &&
            (defines(1) || (m_leading.at(1) == 'O' && m_leading.at(2) == 'R' && defines(3)));
        if (!definition || m_parens != 0) {
            return;
        }
        if (text.is("BEGIN") || (text.is("CASE") && m_blocks > 0)) {
            ++m_blocks;
        } else if (text.is("END") && m_blocks > 0) {
            --m_blocks;
        }
    }

    void otherToken() {
        m_started = true;
        if (m_afterFrom) {
            m_copy = false; // from a file or a program
        }
        m_afterFrom = false;
    }

    void endStatement() {
        const bool dataFollows = m_copyFromStdin;
        m_started = false;
        m_copy = false;
        m_copyFromStdin = false;
        m_afterFrom = false;
        m_words = 0;
        m_leading = {};
        if (dataFollows) {
            skipCopyData();
        }
    }

    /// The data starts on the next line and ends at a line holding only `\.`.
    void skipCopyData() {
        while (m_in.peek() != '\n' && m_in.peek() != kEnd) {
            if (!isSpace(m_in.peek())) {
                refuse(PsqlRefusal::Reason::TextAfterCopy, m_in.line());
                return;
            }
            m_in.advance();
        }
        m_in.advance();
        while (m_in.peek() != kEnd) {
            if (m_in.peek() == '\\' && m_in.peek(1) == '.' &&
                (m_in.peek(2) == '\n' || (m_in.peek(2) == '\r' && m_in.peek(3) == '\n'))) {
                m_in.advance(2);
                return;
            }
            while (m_in.peek() != '\n' && m_in.peek() != kEnd) {
                m_in.advance();
            }
            m_in.advance();
        }
    }

    Reader m_in;
    std::optional<PsqlRefusal> m_refusal;

    // The statement in progress.
    bool m_started = false;
    bool m_copy = false;
    bool m_afterFrom = false;
    bool m_copyFromStdin = false;
    int m_parens = 0;
    int m_blocks = 0;
    std::size_t m_words = 0;
    std::array<char, 4> m_leading{};
};

} // namespace

PsqlScan scanForPsqlCommands(QIODevice& device, const std::atomic<bool>* cancel) {
    return Scanner(device, cancel).run();
}

Error refusalError(const PsqlRefusal& refusal) {
    const QString line = QString::number(refusal.line);
    switch (refusal.reason) {
    case PsqlRefusal::Reason::MetaCommand:
        return Error(ErrorKind::Config,
                     QObject::tr("Line %1 holds a psql command, %2, so the file was not run.")
                         .arg(line, QString::fromUtf8(refusal.what)))
            .withNextAction(QObject::tr(
                "psql commands can run programs and write files on this computer. If you trust "
                "the file, remove the line, or run it with psql in a terminal."));
    case PsqlRefusal::Reason::Ambiguous:
        return Error(ErrorKind::Config,
                     QObject::tr("Line %1 can be read in two ways, so the file was not run: it "
                                 "is not certain where a quoted value ends.")
                         .arg(line))
            .withNextAction(QObject::tr(
                "Usually this is a value ending in a backslash. Write it as E'…\\\\', or dump "
                "again in the archive format, which psql never reads."));
    case PsqlRefusal::Reason::TextAfterCopy:
        return Error(ErrorKind::Config,
                     QObject::tr("Line %1 has text after COPY … FROM stdin, so the file was not "
                                 "run.")
                         .arg(line))
            .withNextAction(QObject::tr("Move that text to a line below the COPY data."));
    case PsqlRefusal::Reason::NulByte:
        return Error(ErrorKind::Config,
                     QObject::tr("Line %1 holds a NUL byte, so the file was not run.").arg(line))
            .withNextAction(
                QObject::tr("This is not a plain SQL file, or it was damaged. Dump it again."));
    }
    return {ErrorKind::Config, QObject::tr("The file was not run.")};
}

} // namespace bazashi::core::sql
