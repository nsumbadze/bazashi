// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/RowEdit.h"

namespace bazashi::db {

const char* toString(EditRefusal refusal) noexcept {
    switch (refusal) {
    case EditRefusal::None:
        return "none";
    case EditRefusal::NoPrimaryKey:
        return "the table has no primary key";
    case EditRefusal::UnidentifiedRow:
        return "a row could not be identified";
    case EditRefusal::NothingToWrite:
        return "there is nothing to write";
    case EditRefusal::NoTarget:
        return "no table was named";
    }
    return "none";
}

} // namespace bazashi::db
