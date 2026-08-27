// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/Capabilities.h"

namespace bazashi::db {

QString Capabilities::serverVersionString() const {
    if (serverVersionNum <= 0) {
        return QStringLiteral("unknown");
    }
    // PostgreSQL 10 changed the scheme: before it, 90624 meant 9.6.24; from 10
    // onward 130023 means 13.23. Rendering the old form as "9.6" rather than
    // "9.06" is the only reason this is not a two-line function.
    const int major = serverVersionNum / 10000;
    if (major >= 10) {
        return QStringLiteral("%1.%2").arg(major).arg(serverVersionNum % 10000);
    }
    const int minor = (serverVersionNum / 100) % 100;
    const int patch = serverVersionNum % 100;
    return QStringLiteral("%1.%2.%3").arg(major).arg(minor).arg(patch);
}

Capabilities Capabilities::forCompiledLibpq() {
    Capabilities capabilities;
    capabilities.asyncCancel = BAZASHI_LIBPQ_ASYNC_CANCEL != 0;
    capabilities.chunkedRows = BAZASHI_LIBPQ_CHUNK_MODE != 0;
    return capabilities;
}

} // namespace bazashi::db
