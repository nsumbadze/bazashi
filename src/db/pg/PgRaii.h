// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <libpq-fe.h>

#include <memory>

namespace bazashi::db::pg {

/// Owning handles for the three libpq types that leak if you look away.
///
/// Every libpq object in this project is held by one of these. A raw PGconn* or
/// PGresult* in a member or a local is a bug, not a style choice: the reactor
/// has enough early-return paths that manual PQclear calls would be missed.

struct PgConnDeleter {
    void operator()(PGconn* conn) const noexcept { PQfinish(conn); }
};

struct PgResultDeleter {
    void operator()(PGresult* result) const noexcept { PQclear(result); }
};

using PgConnPtr = std::unique_ptr<PGconn, PgConnDeleter>;
using PgResultPtr = std::unique_ptr<PGresult, PgResultDeleter>;

#if BAZASHI_LIBPQ_ASYNC_CANCEL
struct PgCancelConnDeleter {
    void operator()(PGcancelConn* cancelConn) const noexcept { PQcancelFinish(cancelConn); }
};

using PgCancelConnPtr = std::unique_ptr<PGcancelConn, PgCancelConnDeleter>;
#endif

struct PgCancelDeleter {
    void operator()(PGcancel* cancel) const noexcept { PQfreeCancel(cancel); }
};

/// The pre-17 cancellation token. Snapshot of what is needed to send a cancel
/// request, safe to use from a thread other than the one owning the connection
/// -- which is the whole reason the legacy path can work at all.
using PgCancelPtr = std::unique_ptr<PGcancel, PgCancelDeleter>;

} // namespace bazashi::db::pg
