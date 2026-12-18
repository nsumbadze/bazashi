// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/ScriptRun.h"

#include <algorithm>

namespace bazashi::db {

QByteArray statementHead(QByteArrayView text, qsizetype maxBytes) {
    if (text.size() <= maxBytes) {
        return text.toByteArray();
    }
    // A UTF-8 continuation byte is 10xxxxxx. While the first byte left out is
    // one, the cut is inside a character: back up to where it starts.
    qsizetype cut = std::max<qsizetype>(maxBytes, 0);
    while (cut > 0 && (static_cast<unsigned char>(text.at(cut)) & 0xC0U) == 0x80U) {
        --cut;
    }
    return {text.data(), cut};
}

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
