// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/csv/CsvReader.h"

#include <QIODevice>

namespace bazashi::core {
namespace {

constexpr int kBlockSize = 64 * 1024;

} // namespace

CsvReader::CsvReader(QIODevice& device, char delimiter, CsvLimits limits)
    : m_device(device),
      m_delimiter(delimiter),
      m_limits(limits),
      m_decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless) {
    if (delimiter == '"' || delimiter == '\n' || delimiter == '\r' || delimiter == '\0' ||
        static_cast<unsigned char>(delimiter) > 0x7F) {
        m_error = QStringLiteral("'%1' cannot separate fields.").arg(QLatin1Char(delimiter));
    }
}

bool CsvReader::refill() {
    if (m_position < m_buffer.size()) {
        return true;
    }
    if (m_atEnd) {
        return false;
    }
    m_buffer = m_device.read(kBlockSize);
    m_position = 0;
    if (m_buffer.isEmpty()) {
        m_atEnd = true;
        return false;
    }

    // Spreadsheets write a UTF-8 byte order mark. Left in place it becomes
    // part of the first header name, and the column mapping then fails to
    // match a column whose name looks identical on screen.
    if (m_startOfFile) {
        m_startOfFile = false;
        if (m_buffer.startsWith(QByteArrayView("\xEF\xBB\xBF", 3))) {
            m_position = 3;
            return m_position < m_buffer.size() || refill();
        }
    }
    return true;
}

int CsvReader::nextByte() {
    if (m_pushedBack >= 0) {
        const int byte = m_pushedBack;
        m_pushedBack = -1;
        return byte;
    }
    if (!refill()) {
        return -1;
    }
    return static_cast<unsigned char>(m_buffer.at(m_position++));
}

void CsvReader::pushBack(int byte) {
    m_pushedBack = byte;
}

bool CsvReader::append(QByteArray& bytes, char byte) {
    if (bytes.size() >= m_limits.fieldBytes) {
        m_error = QStringLiteral("A value in the record on line %1 is larger than %2 bytes. A "
                                 "quote that is never closed does this.")
                      .arg(m_recordLine)
                      .arg(m_limits.fieldBytes);
        return false;
    }
    if (++m_recordBytes > m_limits.recordBytes) {
        m_error = QStringLiteral("The record on line %1 is larger than %2 bytes.")
                      .arg(m_recordLine)
                      .arg(m_limits.recordBytes);
        return false;
    }
    bytes.append(byte);
    return true;
}

bool CsvReader::decode(const QByteArray& bytes, QString& out) {
    m_decoder.resetState();
    out = m_decoder(bytes);
    if (m_decoder.hasError()) {
        // Reported rather than replaced with U+FFFD: a replacement character
        // written into a table is a value nobody asked for, and it is
        // indistinguishable from one that was in the file.
        m_error = QStringLiteral("Line %1 is not valid UTF-8.").arg(m_line);
        return false;
    }
    return true;
}

bool CsvReader::readTerminatorAfterQuote(Terminator& terminator) {
    const int byte = nextByte();
    if (byte < 0) {
        terminator = Terminator::EndOfFile;
        return true;
    }
    if (byte == m_delimiter) {
        terminator = Terminator::Delimiter;
        return true;
    }
    if (byte == '\n') {
        ++m_line;
        terminator = Terminator::RecordEnd;
        return true;
    }
    if (byte == '\r') {
        const int following = nextByte();
        if (following == '\n') {
            ++m_line;
            terminator = Terminator::RecordEnd;
            return true;
        }
        pushBack(following);
    }
    m_error = QStringLiteral("Line %1 has text after a closing quote.").arg(m_line);
    return false;
}

bool CsvReader::readField(std::optional<QString>& field, Terminator& terminator) {
    QByteArray bytes;
    int byte = nextByte();

    if (byte < 0) {
        field = std::nullopt;
        terminator = Terminator::EndOfFile;
        return true;
    }

    if (byte == '"') {
        while (true) {
            byte = nextByte();
            if (byte < 0) {
                m_error = QStringLiteral("The file ends inside a quoted value opened on line %1.")
                              .arg(m_line);
                return false;
            }
            if (byte == '"') {
                const int following = nextByte();
                if (following == '"') {
                    if (!append(bytes, '"')) {
                        return false;
                    }
                    continue;
                }
                pushBack(following);
                break;
            }
            if (byte == '\n') {
                // A newline inside quotes belongs to the value. The line
                // counter still moves, so a later error names the right line.
                ++m_line;
            }
            if (!append(bytes, static_cast<char>(byte))) {
                return false;
            }
        }

        QString text;
        if (!decode(bytes, text)) {
            return false;
        }
        // Quoted, so this is the empty string rather than NULL even when empty.
        field = text;
        return readTerminatorAfterQuote(terminator);
    }

    pushBack(byte);
    while (true) {
        byte = nextByte();
        if (byte < 0) {
            terminator = Terminator::EndOfFile;
            break;
        }
        if (byte == m_delimiter) {
            terminator = Terminator::Delimiter;
            break;
        }
        if (byte == '\n') {
            ++m_line;
            terminator = Terminator::RecordEnd;
            break;
        }
        if (byte == '\r') {
            const int following = nextByte();
            if (following == '\n') {
                ++m_line;
                terminator = Terminator::RecordEnd;
                break;
            }
            pushBack(following);
        }
        if (!append(bytes, static_cast<char>(byte))) {
            return false;
        }
    }

    if (bytes.isEmpty()) {
        field = std::nullopt;
        return true;
    }
    QString text;
    if (!decode(bytes, text)) {
        return false;
    }
    field = text;
    return true;
}

bool CsvReader::next(CsvRow& row) {
    if (hasError()) {
        return false;
    }

    row.fields.clear();
    row.line = m_line;
    m_recordLine = m_line;
    m_recordBytes = 0;

    // A record with nothing in it at all is the end of the file, not a row of
    // one NULL: files end with a newline, and importing a phantom last row is
    // the classic off-by-one that inserts an empty record every time.
    const int first = nextByte();
    if (first < 0) {
        return false;
    }
    pushBack(first);

    Terminator terminator = Terminator::EndOfFile;
    while (true) {
        std::optional<QString> field;
        if (!readField(field, terminator)) {
            row.fields.clear();
            return false;
        }
        row.fields.append(field);
        m_recordBytes += static_cast<qint64>(sizeof(field));
        if (m_recordBytes > m_limits.recordBytes) {
            m_error = QStringLiteral("The record on line %1 has too many fields.").arg(row.line);
            row.fields.clear();
            return false;
        }
        if (terminator != Terminator::Delimiter) {
            break;
        }
    }

    return true;
}

} // namespace bazashi::core
