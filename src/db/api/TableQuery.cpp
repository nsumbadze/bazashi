// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/TableQuery.h"

namespace bazashi::db {

const char* toString(FilterOperator op) noexcept {
    switch (op) {
    case FilterOperator::Equals:
        return "=";
    case FilterOperator::NotEquals:
        return "≠";
    case FilterOperator::LessThan:
        return "<";
    case FilterOperator::LessOrEqual:
        return "≤";
    case FilterOperator::GreaterThan:
        return ">";
    case FilterOperator::GreaterOrEqual:
        return "≥";
    case FilterOperator::Contains:
        return "contains";
    case FilterOperator::StartsWith:
        return "starts with";
    case FilterOperator::IsNull:
        return "is null";
    case FilterOperator::IsNotNull:
        return "is not null";
    }
    return "=";
}

bool takesValue(FilterOperator op) noexcept {
    return op != FilterOperator::IsNull && op != FilterOperator::IsNotNull;
}

} // namespace bazashi::db
