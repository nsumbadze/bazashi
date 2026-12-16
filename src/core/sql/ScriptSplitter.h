// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QByteArrayView>

#include <array>
#include <cstdint>
#include <deque>
#include <optional>

namespace bazashi::core::sql {

/// One statement from a SQL file.
struct ScriptStatement {
    /// The statement's UTF-8 bytes, without the terminating `;` and without
    /// trailing whitespace. Comments *inside* the statement are kept; comments
    /// between statements are not.
    QByteArray text;
    /// 1-based line of the statement's first token, so an error can name the
    /// line in the user's file rather than in the fragment that was sent.
    qint64 firstLine = 0;
    /// Byte offset of that token in the file, a BOM included.
    qint64 byteOffset = 0;
    /// 1-based position of the statement in the file.
    qint64 ordinal = 0;
};

/// The file line a server error points at.
///
/// PostgreSQL reports a 1-based position counted in *characters* of the
/// statement it was sent, not bytes, so a multibyte character before the error
/// counts once. A position of zero means the server gave none, and names the
/// statement's first line; one past the end names its last.
[[nodiscard]] qint64 lineOfPosition(const ScriptStatement& statement, int characterPosition);

/// Why a file cannot be run. A refusal always names a line.
struct ScriptRefusal {
    enum class Reason : std::uint8_t {
        /// BEGIN, COMMIT, ROLLBACK and friends. The runner owns the
        /// transaction; a file that ends it early would commit half a check.
        TransactionControl,
        /// A psql backslash command such as `\copy` or `\set`. The server has
        /// no idea what they mean, and emulating psql is not on offer.
        MetaCommand,
        /// A quote, dollar-quote or block comment still open at end of file.
        Unterminated,
        /// One statement grew past the limit, which in practice means a quote
        /// opened and never closed and the rest of the file became its body.
        StatementTooLarge,
        /// A statement PostgreSQL refuses inside a transaction block, such as
        /// VACUUM or CREATE INDEX CONCURRENTLY. The whole file runs as one
        /// transaction, so it would fail when reached; saying so up front saves
        /// the wait. A convenience, not a boundary: the list is the common
        /// forms, and the server rejects the rest with 25001 when they come.
        NeedsOwnTransaction,
        /// A NUL byte inside a statement. libpq takes statement text as a C
        /// string, so everything after it would be silently cut off -- and
        /// `DELETE FROM t<NUL> WHERE id = 5` would be sent as `DELETE FROM t`.
        NulByte,
    };

    Reason reason = Reason::TransactionControl;
    /// For TransactionControl and NeedsOwnTransaction, the line of the keyword.
    /// For NulByte, the line of the byte. For MetaCommand,
    /// the line of the backslash. For Unterminated, the line the construct opened on. For
    /// StatementTooLarge, the line of an open quote if there is one, otherwise the line the
    /// statement started on.
    qint64 line = 0;
    /// What was found, as written or normalised: "COMMIT", "START TRANSACTION",
    /// "CREATE INDEX CONCURRENTLY",
    /// "\copy", "'", "$body$", "/*". Never longer than a few dozen bytes.
    QByteArray what;
};

/// Splits a SQL file into statements, fed in chunks of any size.
///
/// This is the file-sized twin of `split(QStringView)`. It works on UTF-8
/// bytes rather than UTF-16, because a 50 MB file must never become a QString,
/// and it carries every piece of lexer state -- open quotes, E-strings,
/// dollar tags, nested comment depth, a `-` that might start `--` -- across
/// chunk borders, so a border can fall anywhere, inside a multibyte
/// character included. Every delimiter it looks for is ASCII and every byte of
/// a multibyte UTF-8 sequence is >= 0x80, so nothing is ever decoded.
///
/// Memory is the statement in progress plus statements not yet taken with
/// next(). Whitespace and comments between statements are never buffered.
///
/// Differences from `split(QStringView)`, both deliberate: whitespace is
/// PostgreSQL's ASCII set, and every byte >= 0x80 counts as an identifier
/// character, which is what PostgreSQL's own lexer does.
///
/// Like `split`, this is not a security boundary: each statement is sent with
/// the extended protocol, which refuses multi-statement text (ADR-0009). And
/// the refusals are not a sandbox: a `DO` block or a procedure can still try
/// to end the transaction, and the server, not this class, says no.
class ScriptSplitter {
public:
    struct Limits {
        qsizetype maxStatementBytes = qsizetype{32} * 1024 * 1024;
    };

    ScriptSplitter() = default;
    explicit ScriptSplitter(Limits limits)
        : m_limits(limits) {}

    /// Consumes `bytes`. Does nothing after finish() or a refusal.
    void feed(QByteArrayView bytes);

    /// Marks the end of the file: flushes a final statement that has no `;`,
    /// and refuses a quote or comment that never closed.
    void finish();

    /// The next complete statement, in file order. Nothing once refused: a
    /// file that is refused is refused whole, and the caller must not have to
    /// remember to check.
    [[nodiscard]] std::optional<ScriptStatement> next();

    [[nodiscard]] const std::optional<ScriptRefusal>& refusal() const noexcept { return m_refusal; }

    /// Bytes held for the statement in progress. For tests that check memory
    /// stays bounded by one statement rather than one file.
    [[nodiscard]] qsizetype bufferedBytes() const noexcept { return m_current.size(); }

private:
    enum class Mode : std::uint8_t {
        Normal,
        Dash,  // `-` seen; a second one starts a line comment
        Slash, // `/` seen; a `*` starts a block comment
        LineComment,
        BlockComment,
        BlockSlash, // `/` inside a block comment; a `*` nests one deeper
        BlockStar,  // `*` inside a block comment; a `/` closes one level
        Quote,
        QuoteBackslash, // backslash inside an E-string; the next byte is literal
        QuoteEnd,       // closing quote seen; a doubled quote continues the string
        DollarTag,      // `$` seen; collecting what may be a tag
        DollarBody,
        MetaCommand, // collecting the name after a backslash, for the message
    };

    /// The first few tokens of a statement, enough to recognise the
    /// transaction-control forms. `keyword` is false for anything that cannot
    /// be one: a quoted identifier, a number, punctuation, a long word.
    struct Token {
        std::array<char, 15> text{};
        std::uint8_t length = 0;
        bool keyword = false;
    };
    static constexpr int kTrackedTokens = 4;

    void process(QByteArrayView bytes);
    void step(unsigned char byte, qsizetype index);
    /// Where the next byte the state machine cares about is, counting the
    /// newlines on the way. Returns `from` when there is no run to skip.
    [[nodiscard]] qsizetype skipInert(qsizetype from, qsizetype size);
    void open(qsizetype index);
    void openWithPending(qsizetype index);
    void close(qsizetype index);
    void appendSpan(qsizetype end);
    void refuse(ScriptRefusal::Reason reason, qint64 line, QByteArray what);
    void startToken(bool keywordCandidate);
    void extendWord(unsigned char byte);
    [[nodiscard]] bool tokenIs(int index, const char* keyword) const;
    [[nodiscard]] std::optional<QByteArray> transactionControlVerb() const;
    [[nodiscard]] std::optional<QByteArray> ownTransactionVerb() const;
    [[nodiscard]] qint64 lineForOversize() const;

    Limits m_limits;
    Mode m_mode = Mode::Normal;
    bool m_finished = false;
    std::deque<ScriptStatement> m_ready;
    std::optional<ScriptRefusal> m_refusal;

    // Where we are in the file.
    qint64 m_line = 1;
    qint64 m_offset = 0;
    int m_bomMatched = 0; // -1 once the start of the file is behind us
    unsigned char m_prev1 = 0;
    unsigned char m_prev2 = 0;

    // The chunk being processed, valid only inside process().
    const char* m_chunk = nullptr;
    qsizetype m_spanStart = 0;

    // The statement in progress.
    bool m_open = false;
    QByteArray m_current;
    qint64 m_statementLine = 0;
    qint64 m_statementOffset = 0;
    qint64 m_ordinal = 0;
    std::array<Token, kTrackedTokens> m_tokens{};
    int m_tokenCount = 0;
    bool m_inWord = false;

    // Lexer detail.
    unsigned char m_pendingByte = 0;
    qint64 m_pendingLine = 0;
    qint64 m_pendingOffset = 0;
    qint64 m_openerLine = 0;
    int m_commentDepth = 0;
    char m_quote = 0;
    bool m_escapes = false;
    QByteArray m_tag;
    qsizetype m_tagMatched = 0;
    QByteArray m_metaName;
};

} // namespace bazashi::core::sql
