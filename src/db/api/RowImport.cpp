// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/RowImport.h"

#include <algorithm>

namespace bazashi::db {

const char* toString(ImportRefusal refusal) noexcept {
    switch (refusal) {
    case ImportRefusal::None:
        return "none";
    case ImportRefusal::NoTarget:
        return "no table was chosen";
    case ImportRefusal::NoColumns:
        return "no column was mapped, so there is nothing to write";
    case ImportRefusal::DuplicateColumn:
        return "two source columns were mapped to the same target column";
    case ImportRefusal::RowLengthMismatch:
        return "a row has a different number of values than there are columns";
    case ImportRefusal::TooManyParameters:
        return "the batch is too large to send";
    }
    return "unknown";
}

int rowsPerBatch(int columns, int requested) {
    if (columns <= 0) {
        return 0;
    }
    const int ceiling = std::max(1, kMaxBoundParameters / columns);
    return std::clamp(requested, 1, ceiling);
}

} // namespace bazashi::db
