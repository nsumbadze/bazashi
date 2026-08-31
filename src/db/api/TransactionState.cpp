// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/TransactionState.h"

namespace bazashi::db {

const char* toString(TransactionState state) noexcept {
    switch (state) {
    case TransactionState::Idle:
        return "idle";
    case TransactionState::Active:
        return "active";
    case TransactionState::Failed:
        return "failed";
    case TransactionState::Unknown:
        return "unknown";
    }
    return "unknown";
}

} // namespace bazashi::db
