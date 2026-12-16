// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/ScriptRun.h"

namespace bazashi::db {

const char* toString(ScriptOutcome outcome) noexcept {
    switch (outcome) {
    case ScriptOutcome::Committed:
        return "Committed";
    case ScriptOutcome::Checked:
        return "Checked";
    case ScriptOutcome::Failed:
        return "Failed";
    case ScriptOutcome::Cancelled:
        return "Cancelled";
    case ScriptOutcome::CommitUnknown:
        return "CommitUnknown";
    case ScriptOutcome::TransactionEnded:
        return "TransactionEnded";
    case ScriptOutcome::NotRun:
        return "NotRun";
    }
    return "Unknown";
}

} // namespace bazashi::db
