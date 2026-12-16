// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Error.h"

namespace bazashi::core {

const char* toString(ErrorKind kind) noexcept {
    switch (kind) {
    case ErrorKind::None:
        return "none";
    case ErrorKind::Connection:
        return "connection";
    case ErrorKind::Protocol:
        return "protocol";
    case ErrorKind::Server:
        return "server";
    case ErrorKind::Cancelled:
        return "cancelled";
    case ErrorKind::LocalState:
        return "local-state";
    case ErrorKind::ResourceLimit:
        return "resource-limit";
    case ErrorKind::Secret:
        return "secret";
    case ErrorKind::Config:
        return "config";
    case ErrorKind::Input:
        return "input";
    case ErrorKind::Internal:
        return "internal";
    }
    return "unknown";
}

QString Error::toDisplayString() const {
    if (!isError()) {
        return {};
    }
    if (m_sqlState.isEmpty()) {
        return m_message;
    }
    return QStringLiteral("[%1] %2").arg(m_sqlState, m_message);
}

Error Error::cancelled() {
    return {ErrorKind::Cancelled, QStringLiteral("Query cancelled.")};
}

} // namespace bazashi::core
