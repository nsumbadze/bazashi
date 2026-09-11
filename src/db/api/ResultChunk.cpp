// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/ResultChunk.h"

#include <QStringDecoder>

#include <algorithm>
#include <cstring>

namespace bazashi::db {
namespace {

/// Renders binary data the way psql does, so a bytea column looks like what a
/// user would paste back into a query.
QString toHexLiteral(QByteArrayView bytes) {
    constexpr qsizetype kPreviewBytes = 64;
    // Constructed rather than sliced: QByteArrayView::left() does not exist in
    // Qt 6.4, which is this project's declared minimum and what Ubuntu 24.04
    // ships. It compiled locally against a much newer Qt and broke every CI
    // job. A constructor is available in every version we support.
    const QByteArrayView preview(bytes.data(), qMin(kPreviewBytes, bytes.size()));

    QString rendered = QStringLiteral("\\x") + QString::fromLatin1(preview.toByteArray().toHex());
    if (bytes.size() > kPreviewBytes) {
        rendered += QStringLiteral("… (%1 bytes)").arg(bytes.size());
    }
    return rendered;
}

} // namespace

const char* toString(ResultState state) noexcept {
    switch (state) {
    case ResultState::Complete:
        return "complete";
    case ResultState::Partial:
        return "partial";
    case ResultState::Cancelled:
        return "cancelled";
    case ResultState::Failed:
        return "failed";
    }
    return "unknown";
}

ResultChunk::ResultChunk(int columnCount, ResultMemoryReservation reservation)
    : m_reservation(std::move(reservation)),
      m_columnCount(std::max(0, columnCount)) {}

void ResultChunk::reserve(int rowCount, std::size_t byteEstimate) {
    if (rowCount > 0 && m_columnCount > 0) {
        m_cells.reserve(static_cast<std::size_t>(rowCount) *
                        static_cast<std::size_t>(m_columnCount));
    }
    if (byteEstimate > 0) {
        m_bytes.reserve(byteEstimate);
    }
}

int ResultChunk::rowCount() const noexcept {
    if (m_columnCount <= 0) {
        return 0;
    }
    return static_cast<int>(m_cells.size() / static_cast<std::size_t>(m_columnCount));
}

void ResultChunk::appendNull() {
    // A null and an empty string are different values, and a client that
    // conflates them is unusable for debugging data. The distinction is a flag,
    // not a zero length.
    m_cells.push_back(Cell{.offset = m_bytes.size(),
                           .length = 0,
                           .flags = static_cast<std::uint32_t>(CellFlag::IsNull)});
}

void ResultChunk::appendValue(const char* data, int length, bool binary) {
    if (data == nullptr || length <= 0) {
        // An empty, non-null value. Still distinct from null.
        m_cells.push_back(
            Cell{.offset = m_bytes.size(),
                 .length = 0,
                 .flags = binary ? static_cast<std::uint32_t>(CellFlag::Binary) : 0U});
        return;
    }

    const auto unsignedLength = static_cast<std::uint64_t>(length);
    if (unsignedLength > kMaxCellLength) {
        // Unreachable with PostgreSQL, whose field limit is 1 GiB, but a
        // narrowing conversion here would silently corrupt the cell rather than
        // fail, so it is checked.
        m_cells.push_back(Cell{.offset = m_bytes.size(),
                               .length = 0,
                               .flags = static_cast<std::uint32_t>(CellFlag::IsNull)});
        return;
    }

    const std::size_t offset = m_bytes.size();
    m_bytes.resize(offset + static_cast<std::size_t>(length));
    std::memcpy(m_bytes.data() + offset, data, static_cast<std::size_t>(length));

    m_cells.push_back(Cell{.offset = offset,
                           .length = static_cast<std::uint32_t>(length),
                           .flags = binary ? static_cast<std::uint32_t>(CellFlag::Binary) : 0U});
}

const Cell* ResultChunk::cellAt(int row, int column) const {
    if (row < 0 || column < 0 || column >= m_columnCount) {
        return nullptr;
    }
    const std::size_t index =
        (static_cast<std::size_t>(row) * static_cast<std::size_t>(m_columnCount)) +
        static_cast<std::size_t>(column);
    if (index >= m_cells.size()) {
        return nullptr;
    }
    return &m_cells[index];
}

bool ResultChunk::isNull(int row, int column) const {
    const Cell* cell = cellAt(row, column);
    return cell == nullptr || (cell->flags & static_cast<std::uint32_t>(CellFlag::IsNull)) != 0U;
}

QByteArrayView ResultChunk::rawValue(int row, int column) const {
    const Cell* cell = cellAt(row, column);
    if (cell == nullptr || cell->length == 0) {
        return {};
    }
    return {reinterpret_cast<const char*>(m_bytes.data() + cell->offset),
            static_cast<qsizetype>(cell->length)};
}

CellValue ResultChunk::value(int row, int column) const {
    const Cell* cell = cellAt(row, column);
    if (cell == nullptr) {
        return CellValue{.text = {}, .isNull = true, .isBinary = false, .invalidEncoding = false};
    }

    CellValue result;
    result.isNull = (cell->flags & static_cast<std::uint32_t>(CellFlag::IsNull)) != 0U;
    result.isBinary = (cell->flags & static_cast<std::uint32_t>(CellFlag::Binary)) != 0U;

    if (result.isNull) {
        return result;
    }

    const QByteArrayView bytes = rawValue(row, column);
    if (result.isBinary) {
        result.text = toHexLiteral(bytes);
        return result;
    }

    // Decoded rather than assumed. The connection refuses to open unless the
    // server agreed to UTF8, but a bytea rendered as text, or a corrupt row,
    // can still produce invalid sequences -- and QString::fromUtf8 would
    // silently substitute replacement characters without saying so.
    QStringDecoder decoder(QStringDecoder::Utf8);
    result.text = decoder.decode(bytes);
    result.invalidEncoding = decoder.hasError();
    return result;
}

} // namespace bazashi::db
