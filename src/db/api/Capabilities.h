// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include <cstdint>

namespace bazashi::db {

/// Whether the link to the server is encrypted, as libpq reports it after
/// connecting -- which is not what the SSL mode asked for: `prefer` carries on
/// without TLS when the server declines.
enum class Encryption : std::uint8_t {
    /// Not connected yet.
    Unknown,
    None,
    Tls,
};

/// Scalar facts about a live connection.
///
/// Capabilities answer "what is true here" -- a version number, whether an API
/// exists. They deliberately do *not* answer "can this adapter do X", which is
/// what feature interfaces are for (see Feature.h and docs/adr/0005). Keeping
/// the two apart stops this struct from growing into a universal database
/// interface with a boolean per engine-specific behaviour, which is the failure
/// mode the whole adapter design exists to avoid.
struct Capabilities {
    /// Server version as PG_VERSION_NUM: 130023 is 13.23, 180006 is 18.6.
    int serverVersionNum = 0;

    /// libpq version the client was *built* against, same encoding.
    int libpqVersionNum = 0;

    /// PQcancelCreate/PQcancelStart/PQcancelPoll are available (libpq >= 17).
    /// When false the blocking PQcancel fallback is used, on a worker thread.
    bool asyncCancel = false;

    /// PQsetChunkedRowsMode is available (libpq >= 17). When false, single-row
    /// mode is used instead, which costs one PGresult per row.
    bool chunkedRows = false;

    /// The loaded libpq accepts `require_auth` (>= 16), so a server can be
    /// refused the password in cleartext.
    bool requireAuth = false;

    Encryption encryption = Encryption::Unknown;

    /// The server groups relations into schemas. Always true for PostgreSQL;
    /// present because the sidebar has to render a flat list for engines that
    /// do not, and asking is cheaper than a downcast.
    bool supportsSchemas = true;

    /// NAMEDATALEN - 1. Governs identifier truncation warnings.
    int maxIdentifierLength = 63;

    /// Server encoding as reported after connect. Anything other than UTF8 is
    /// rejected at connect time rather than tolerated: the whole result pipeline
    /// treats cell bytes as UTF-8, and PostgreSQL counts error positions in
    /// characters.
    QString clientEncoding;

    [[nodiscard]] QString serverVersionString() const;

    /// What libpq can do, for the fields that cannot be discovered from a
    /// connection.
    [[nodiscard]] static Capabilities forCompiledLibpq();
};

} // namespace bazashi::db
