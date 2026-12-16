// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/ScriptSplitter.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace bazashi::core::sql {
namespace {

constexpr int kBomSize = 3;
constexpr std::array<unsigned char, kBomSize> kBom{0xEF, 0xBB, 0xBF};

/// PostgreSQL's whitespace, which is ASCII only.
constexpr bool isSpace(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

constexpr bool isDigit(unsigned char c) {
    return c >= '0' && c <= '9';
}

/// PostgreSQL's `ident_start`: every byte >= 0x80 qualifies, which is what lets
/// a multibyte character pass through without being decoded.
constexpr bool isIdentStart(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c >= 0x80;
}

constexpr bool isIdentChar(unsigned char c) {
    return isIdentStart(c) || isDigit(c) || c == '$';
}

/// Bytes that mean something to Normal mode once a statement's leading
/// keywords are known. Everything else -- names, numbers, spaces, commas,
/// parentheses -- just moves the cursor.
constexpr std::array<bool, 256> kNormalStops = [] {
    std::array<bool, 256> stops{};
    for (const unsigned char c : {';', '-', '/', '\\', '\'', '"', '$'}) {
        stops.at(c) = true;
    }
    return stops;
}();

constexpr unsigned char upper(unsigned char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<unsigned char>(c - 'a' + 'A') : c;
}

} // namespace

qint64 lineOfPosition(const ScriptStatement& statement, int characterPosition) {
    qint64 line = statement.firstLine;
    int characters = 0;
    const qsizetype size = statement.text.size();
    for (qsizetype i = 0; i < size; ++i) {
        const auto byte = static_cast<unsigned char>(statement.text.at(i));
        // A continuation byte belongs to the character already counted.
        if ((byte & 0xC0U) != 0x80U && ++characters >= characterPosition) {
            break;
        }
        if (byte == '\n') {
            ++line;
        }
    }
    return line;
}

void ScriptSplitter::feed(QByteArrayView bytes) {
    if (m_finished || m_refusal) {
        return;
    }
    const char* data = bytes.data();
    const qsizetype size = bytes.size();
    qsizetype start = 0;

    // A UTF-8 byte order mark is stripped. Windows editors write one, and the
    // server would read it as part of the first statement's first keyword. It
    // may itself be split across chunks, so it is matched a byte at a time and
    // replayed as ordinary input the moment it stops matching.
    while (m_bomMatched >= 0 && start < size) {
        if (static_cast<unsigned char>(data[start]) == kBom.at(m_bomMatched)) {
            ++start;
            if (++m_bomMatched == kBomSize) {
                m_bomMatched = -1;
                m_offset += kBomSize;
            }
            continue;
        }
        const int matched = m_bomMatched;
        m_bomMatched = -1;
        process(QByteArrayView(reinterpret_cast<const char*>(kBom.data()), matched));
        if (m_refusal) {
            return;
        }
    }

    if (start < size) {
        process(QByteArrayView(data + start, size - start));
    }
}

void ScriptSplitter::process(QByteArrayView bytes) {
    m_chunk = bytes.data();
    m_spanStart = 0;
    const qsizetype size = bytes.size();

    for (qsizetype i = 0; i < size; ++i) {
        // Inside a string, a dollar body or a comment almost every byte is
        // uninteresting. Skip those runs without the state machine, keeping
        // the line count and the two-byte history it would have kept.
        const qsizetype skipTo = skipInert(i, size);
        if (skipTo > i) {
            if (skipTo - i >= 2) {
                m_prev2 = static_cast<unsigned char>(m_chunk[skipTo - 2]);
            } else {
                m_prev2 = m_prev1;
            }
            m_prev1 = static_cast<unsigned char>(m_chunk[skipTo - 1]);
            m_offset += skipTo - i;
            i = skipTo;
            if (m_open && m_current.size() + (i - m_spanStart) > m_limits.maxStatementBytes) {
                refuse(ScriptRefusal::Reason::StatementTooLarge, lineForOversize(), {});
                m_chunk = nullptr;
                return;
            }
            if (i == size) {
                break;
            }
        }

        const auto byte = static_cast<unsigned char>(m_chunk[i]);
        step(byte, i);
        if (m_refusal) {
            m_chunk = nullptr;
            return;
        }
        if (m_open && m_current.size() + (i + 1 - m_spanStart) > m_limits.maxStatementBytes) {
            refuse(ScriptRefusal::Reason::StatementTooLarge, lineForOversize(), {});
            m_chunk = nullptr;
            return;
        }
        m_prev2 = m_prev1;
        m_prev1 = byte;
        if (byte == '\n') {
            ++m_line;
        }
        ++m_offset;
    }

    // The statement in progress keeps its bytes; the chunk does not outlive
    // this call.
    if (m_open) {
        appendSpan(size);
    }
    m_chunk = nullptr;
    m_spanStart = 0;
}

qsizetype ScriptSplitter::skipInert(qsizetype from, qsizetype size) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(m_chunk);
    qsizetype i = from;
    const auto run = [&](auto stops) {
        while (i < size && !stops(bytes[i])) {
            if (bytes[i] == '\n') {
                ++m_line;
            }
            ++i;
        }
    };
    switch (m_mode) {
    case Mode::Quote: {
        const auto quote = static_cast<unsigned char>(m_quote);
        if (m_escapes) {
            run([quote](unsigned char c) { return c == quote || c == '\\'; });
        } else {
            run([quote](unsigned char c) { return c == quote; });
        }
        break;
    }
    case Mode::DollarBody:
        if (m_tagMatched == 0) {
            run([](unsigned char c) { return c == '$'; });
        }
        break;
    case Mode::LineComment:
        // Stops on the newline itself, which step() handles and counts.
        while (i < size && bytes[i] != '\n') {
            ++i;
        }
        break;
    case Mode::BlockComment:
        run([](unsigned char c) { return c == '*' || c == '/'; });
        break;
    case Mode::Normal:
        // Only once the last tracked token has *ended*: skipping from its
        // first letter would record `TO` as `T`.
        if (m_open && !m_inWord && m_tokenCount >= kTrackedTokens) {
            run([](unsigned char c) { return kNormalStops.at(c); });
        }
        break;
    default:
        break;
    }
    return i;
}

// Each lookahead the editor splitter does with peek() is a state here instead,
// so that the byte after a `-`, a `*` or a closing quote may arrive in the next
// chunk. A case that ends in `continue` hands the current byte back to Normal.
void ScriptSplitter::step(unsigned char byte, qsizetype index) {
    for (;;) {
        switch (m_mode) {
        case Mode::Normal:
            if (isSpace(byte)) {
                m_inWord = false;
                return;
            }
            if (byte == ';') {
                m_inWord = false;
                if (m_open) {
                    close(index);
                }
                return;
            }
            if (byte == '-' || byte == '/') {
                m_inWord = false;
                m_pendingByte = byte;
                m_pendingLine = m_line;
                m_pendingOffset = m_offset;
                m_mode = byte == '-' ? Mode::Dash : Mode::Slash;
                return;
            }
            open(index);
            if (byte == '\\') {
                // psql reads a backslash anywhere outside quotes as the start
                // of a meta-command -- `SELECT 1 \gset` included -- and the
                // server never accepts one there, so there is nothing to lose
                // by refusing all of them.
                m_inWord = false;
                m_metaName = QByteArray(1, '\\');
                m_openerLine = m_line;
                m_mode = Mode::MetaCommand;
                return;
            }
            if (byte == '\'' || byte == '"') {
                // An E prefix makes backslashes escapes, but only when the E
                // is a token of its own rather than the tail of a name.
                m_escapes =
                    byte == '\'' && (m_prev1 == 'E' || m_prev1 == 'e') && !isIdentChar(m_prev2);
                m_inWord = false;
                startToken(false);
                m_quote = static_cast<char>(byte);
                m_openerLine = m_line;
                m_mode = Mode::Quote;
                return;
            }
            if (byte == '$' && !isIdentChar(m_prev1)) {
                m_inWord = false;
                startToken(false);
                m_tag = QByteArray(1, '$');
                m_openerLine = m_line;
                m_mode = Mode::DollarTag;
                return;
            }
            if (isIdentChar(byte)) {
                if (!m_inWord) {
                    m_inWord = true;
                    startToken(isIdentStart(byte));
                }
                extendWord(byte);
            } else {
                m_inWord = false;
                startToken(false);
            }
            return;

        case Mode::Dash:
        case Mode::Slash:
            if (m_mode == Mode::Dash && byte == '-') {
                m_mode = Mode::LineComment;
                return;
            }
            if (m_mode == Mode::Slash && byte == '*') {
                m_commentDepth = 1;
                m_openerLine = m_pendingLine;
                m_mode = Mode::BlockComment;
                return;
            }
            // It was an operator after all, and belongs to a statement.
            if (!m_open) {
                openWithPending(index);
            }
            startToken(false);
            m_mode = Mode::Normal;
            continue;

        case Mode::LineComment:
            if (byte == '\n') {
                m_mode = Mode::Normal;
            }
            return;

        case Mode::BlockComment:
            if (byte == '/') {
                m_mode = Mode::BlockSlash;
            } else if (byte == '*') {
                m_mode = Mode::BlockStar;
            }
            return;

        case Mode::BlockSlash:
            m_mode = Mode::BlockComment;
            if (byte == '*') {
                ++m_commentDepth; // PostgreSQL nests these, unlike C
                return;
            }
            continue;

        case Mode::BlockStar:
            if (byte == '/') {
                m_mode = --m_commentDepth == 0 ? Mode::Normal : Mode::BlockComment;
                return;
            }
            m_mode = Mode::BlockComment;
            continue;

        case Mode::Quote:
            if (m_escapes && byte == '\\') {
                m_mode = Mode::QuoteBackslash;
            } else if (byte == static_cast<unsigned char>(m_quote)) {
                m_mode = Mode::QuoteEnd;
            }
            return;

        case Mode::QuoteBackslash:
            m_mode = Mode::Quote;
            return;

        case Mode::QuoteEnd:
            if (byte == static_cast<unsigned char>(m_quote)) {
                m_mode = Mode::Quote; // a doubled quote is a literal quote
                return;
            }
            m_mode = Mode::Normal;
            continue;

        case Mode::DollarTag: {
            if (byte == '$') {
                m_tag.append('$');
                m_tagMatched = 0;
                m_mode = Mode::DollarBody;
                return;
            }
            const bool valid =
                m_tag.size() == 1 ? isIdentStart(byte) : (isIdentStart(byte) || isDigit(byte));
            if (valid) {
                m_tag.append(static_cast<char>(byte));
                return;
            }
            // Not a tag: `$1`, or a lone `$`. The bytes are already part of the
            // statement; only the interpretation changes.
            m_mode = Mode::Normal;
            continue;
        }

        case Mode::DollarBody:
            // A tag holds `$` only at its two ends, so after a mismatch the
            // only place a new match can begin is this byte, if it is a `$`.
            if (byte == static_cast<unsigned char>(m_tag.at(m_tagMatched))) {
                if (++m_tagMatched == m_tag.size()) {
                    m_mode = Mode::Normal;
                }
                return;
            }
            m_tagMatched = byte == '$' ? 1 : 0;
            return;

        case Mode::MetaCommand: {
            const bool partOfName = m_metaName.size() < 32 &&
                                    (isIdentStart(byte) || isDigit(byte) ||
                                     (m_metaName.size() == 1 && (byte == '!' || byte == '?')));
            if (partOfName) {
                m_metaName.append(static_cast<char>(byte));
                return;
            }
            refuse(ScriptRefusal::Reason::MetaCommand, m_openerLine, m_metaName);
            return;
        }
        }
        return;
    }
}

void ScriptSplitter::open(qsizetype index) {
    if (m_open) {
        return;
    }
    m_open = true;
    m_current = QByteArray();
    m_spanStart = index;
    m_statementLine = m_line;
    m_statementOffset = m_offset;
    m_tokenCount = 0;
    m_inWord = false;
}

void ScriptSplitter::openWithPending(qsizetype index) {
    open(index);
    // The pending byte may have arrived in the previous chunk, so it is added
    // by hand and the span starts after it.
    m_current.append(static_cast<char>(m_pendingByte));
    m_statementLine = m_pendingLine;
    m_statementOffset = m_pendingOffset;
}

void ScriptSplitter::appendSpan(qsizetype end) {
    if (m_chunk != nullptr && end > m_spanStart) {
        m_current.append(m_chunk + m_spanStart, end - m_spanStart);
    }
    m_spanStart = end;
}

void ScriptSplitter::close(qsizetype index) {
    appendSpan(index);
    while (!m_current.isEmpty() && isSpace(static_cast<unsigned char>(m_current.back()))) {
        m_current.chop(1);
    }
    if (const qsizetype nul = m_current.indexOf('\0'); nul >= 0) {
        const auto newlines = std::count(m_current.cbegin(), m_current.cbegin() + nul, '\n');
        refuse(ScriptRefusal::Reason::NulByte,
               m_statementLine + static_cast<qint64>(newlines),
               QByteArrayLiteral("NUL"));
        return;
    }
    if (std::optional<QByteArray> verb = transactionControlVerb()) {
        refuse(ScriptRefusal::Reason::TransactionControl, m_statementLine, *std::move(verb));
        return;
    }
    if (std::optional<QByteArray> verb = ownTransactionVerb()) {
        refuse(ScriptRefusal::Reason::NeedsOwnTransaction, m_statementLine, *std::move(verb));
        return;
    }
    m_ready.push_back(ScriptStatement{.text = std::exchange(m_current, QByteArray()),
                                      .firstLine = m_statementLine,
                                      .byteOffset = m_statementOffset,
                                      .ordinal = ++m_ordinal});
    m_open = false;
}

void ScriptSplitter::finish() {
    if (m_finished || m_refusal) {
        return;
    }
    if (m_bomMatched > 0) {
        const int matched = m_bomMatched;
        m_bomMatched = -1;
        process(QByteArrayView(reinterpret_cast<const char*>(kBom.data()), matched));
        if (m_refusal) {
            return;
        }
    }
    m_bomMatched = -1;

    switch (m_mode) {
    case Mode::Dash:
    case Mode::Slash:
        if (!m_open) {
            openWithPending(0);
        }
        startToken(false);
        m_mode = Mode::Normal;
        break;
    case Mode::Normal:
    case Mode::LineComment:
    case Mode::QuoteEnd:
    case Mode::DollarTag:
        break;
    case Mode::MetaCommand:
        refuse(ScriptRefusal::Reason::MetaCommand, m_openerLine, m_metaName);
        return;
    case Mode::Quote:
    case Mode::QuoteBackslash:
        refuse(ScriptRefusal::Reason::Unterminated, m_openerLine, QByteArray(1, m_quote));
        return;
    case Mode::DollarBody:
        refuse(ScriptRefusal::Reason::Unterminated, m_openerLine, m_tag);
        return;
    case Mode::BlockComment:
    case Mode::BlockSlash:
    case Mode::BlockStar:
        // Refused even when no statement is open: an unclosed comment at the
        // end of a file has usually swallowed statements somebody meant to run.
        refuse(ScriptRefusal::Reason::Unterminated, m_openerLine, QByteArrayLiteral("/*"));
        return;
    }

    if (m_open) {
        close(0);
        if (m_refusal) {
            return;
        }
    }
    m_finished = true;
}

std::optional<ScriptStatement> ScriptSplitter::next() {
    if (m_refusal || m_ready.empty()) {
        return std::nullopt;
    }
    ScriptStatement statement = std::move(m_ready.front());
    m_ready.pop_front();
    return statement;
}

void ScriptSplitter::refuse(ScriptRefusal::Reason reason, qint64 line, QByteArray what) {
    m_refusal = ScriptRefusal{.reason = reason, .line = line, .what = std::move(what)};
    m_ready.clear();
    m_current = QByteArray();
    m_open = false;
    m_finished = true;
}

void ScriptSplitter::startToken(bool keywordCandidate) {
    if (m_tokenCount < kTrackedTokens) {
        m_tokens.at(m_tokenCount) = Token{.text = {}, .length = 0, .keyword = keywordCandidate};
    }
    ++m_tokenCount;
}

void ScriptSplitter::extendWord(unsigned char byte) {
    if (m_tokenCount == 0 || m_tokenCount > kTrackedTokens) {
        return;
    }
    Token& token = m_tokens.at(m_tokenCount - 1);
    if (!token.keyword) {
        return;
    }
    // Every keyword that matters is plain ASCII letters and short.
    const bool letter = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z');
    if (!letter || token.length == token.text.size()) {
        token.keyword = false;
        return;
    }
    token.text.at(token.length++) = static_cast<char>(upper(byte));
}

bool ScriptSplitter::tokenIs(int index, const char* keyword) const {
    if (index >= m_tokenCount || index >= kTrackedTokens) {
        return false;
    }
    const Token& token = m_tokens.at(index);
    const std::size_t length = std::strlen(keyword);
    return token.keyword && token.length == length &&
           std::memcmp(token.text.data(), keyword, length) == 0;
}

// The forms that would end or replace the runner's transaction. SAVEPOINT,
// RELEASE and ROLLBACK TO stay inside it and are allowed.
std::optional<QByteArray> ScriptSplitter::transactionControlVerb() const {
    for (const char* verb : {"BEGIN", "COMMIT", "END", "ABORT"}) {
        if (tokenIs(0, verb)) {
            return QByteArray(verb); // COMMIT PREPARED and AND CHAIN included
        }
    }
    if (tokenIs(0, "START") && tokenIs(1, "TRANSACTION")) {
        return QByteArrayLiteral("START TRANSACTION");
    }
    if (tokenIs(0, "PREPARE") && tokenIs(1, "TRANSACTION")) {
        return QByteArrayLiteral("PREPARE TRANSACTION");
    }
    if (tokenIs(0, "ROLLBACK")) {
        const bool toSavepoint =
            tokenIs(1, "TO") ||
            ((tokenIs(1, "WORK") || tokenIs(1, "TRANSACTION")) && tokenIs(2, "TO"));
        if (!toSavepoint) {
            return QByteArrayLiteral("ROLLBACK");
        }
    }
    return std::nullopt;
}

// Statements PostgreSQL refuses inside a transaction block, in the forms that
// can be recognised from the leading words. A parenthesised option list moves
// the words out of reach -- `REINDEX (VERBOSE) TABLE CONCURRENTLY t` is missed
// -- and the server still refuses those when they are reached.
std::optional<QByteArray> ScriptSplitter::ownTransactionVerb() const {
    if (tokenIs(0, "VACUUM")) {
        return QByteArrayLiteral("VACUUM");
    }
    if (tokenIs(0, "CREATE") &&
        ((tokenIs(1, "INDEX") && tokenIs(2, "CONCURRENTLY")) ||
         (tokenIs(1, "UNIQUE") && tokenIs(2, "INDEX") && tokenIs(3, "CONCURRENTLY")))) {
        return QByteArrayLiteral("CREATE INDEX CONCURRENTLY");
    }
    if (tokenIs(0, "DROP") && tokenIs(1, "INDEX") && tokenIs(2, "CONCURRENTLY")) {
        return QByteArrayLiteral("DROP INDEX CONCURRENTLY");
    }
    if (tokenIs(0, "REINDEX")) {
        if (tokenIs(2, "CONCURRENTLY")) {
            return QByteArrayLiteral("REINDEX CONCURRENTLY");
        }
        for (const char* scope : {"SCHEMA", "DATABASE", "SYSTEM"}) {
            if (tokenIs(1, scope)) {
                return QByteArrayLiteral("REINDEX ") + scope;
            }
        }
    }
    for (const char* verb : {"CREATE", "DROP"}) {
        for (const char* object : {"DATABASE", "TABLESPACE"}) {
            if (tokenIs(0, verb) && tokenIs(1, object)) {
                return QByteArray(verb) + ' ' + object;
            }
        }
    }
    if (tokenIs(0, "ALTER") && tokenIs(1, "SYSTEM")) {
        return QByteArrayLiteral("ALTER SYSTEM");
    }
    if (tokenIs(0, "DISCARD") && tokenIs(1, "ALL")) {
        return QByteArrayLiteral("DISCARD ALL");
    }
    return std::nullopt;
}

qint64 ScriptSplitter::lineForOversize() const {
    switch (m_mode) {
    case Mode::Quote:
    case Mode::QuoteBackslash:
    case Mode::DollarBody:
    case Mode::BlockComment:
    case Mode::BlockSlash:
    case Mode::BlockStar:
        return m_openerLine;
    default:
        return m_statementLine;
    }
}

} // namespace bazashi::core::sql
