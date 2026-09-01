// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringDecoder>

#include <cstdint>
#include <optional>

class QIODevice;

namespace bazashi::core {

/// One record from a CSV file.
struct CsvRow {
    /// `std::nullopt` is SQL NULL.
    ///
    /// An empty *unquoted* field is NULL and `""` is the empty string, which
    /// is what PostgreSQL's own COPY CSV writes and what this project's
    /// exporter writes. Anything else makes an export and its re-import
    /// disagree about which rows have a value.
    QList<std::optional<QString>> fields;

    /// 1-based line the record started on. Not the record number: a quoted
    /// value may span lines, and an error message that names the wrong line
    /// sends the user to the wrong place in a file with a million rows.
    qint64 line = 0;
};

/// A streaming RFC 4180 reader.
///
/// Streaming because an import file is exactly the file too big to hold twice,
/// and a real parser because `split(',')` corrupts the first value containing
/// a comma -- which is to say, every address column in every real export.
///
/// Malformed input is an error naming a line, never a silently mangled row. An
/// import that quietly drops or merges fields writes wrong data into a table
/// with no way to tell afterwards.
class CsvReader {
public:
    /// `delimiter` must be a single ASCII character other than a quote, CR or
    /// LF. Anything else is refused at construction rather than producing
    /// nonsense records.
    CsvReader(QIODevice& device, char delimiter = ',');

    /// Reads the next record into `row`. False at end of input, and also on
    /// error -- check error() to tell the two apart.
    [[nodiscard]] bool next(CsvRow& row);

    [[nodiscard]] bool hasError() const noexcept { return !m_error.isEmpty(); }
    [[nodiscard]] QString error() const { return m_error; }

private:
    enum class Terminator : std::uint8_t { Delimiter, RecordEnd, EndOfFile };

    [[nodiscard]] int nextByte();
    void pushBack(int byte);
    [[nodiscard]] bool refill();

    /// Reads one field. False on error.
    [[nodiscard]] bool readField(std::optional<QString>& field, Terminator& terminator);
    /// Consumes a record separator or delimiter after a closing quote, and
    /// rejects anything else -- `"a"b,` is not a value, it is a mistake.
    [[nodiscard]] bool readTerminatorAfterQuote(Terminator& terminator);
    [[nodiscard]] bool decode(const QByteArray& bytes, QString& out);

    QIODevice& m_device;
    char m_delimiter;
    QByteArray m_buffer;
    int m_position = 0;
    int m_pushedBack = -1;
    qint64 m_line = 1;
    bool m_atEnd = false;
    bool m_startOfFile = true;
    QString m_error;
    QStringDecoder m_decoder;
};

} // namespace bazashi::core
