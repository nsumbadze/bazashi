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
    case FilterOperator::OneOf:
        return "is one of";
    case FilterOperator::NotOneOf:
        return "is none of";
    }
    return "=";
}

QStringList splitValueList(const QString& value) {
    QStringList elements;
    QString current;
    bool quoted = false;

    for (int index = 0; index < value.size(); ++index) {
        const QChar character = value.at(index);
        if (quoted) {
            if (character == QLatin1Char('"')) {
                // A doubled quote is one quote, as in CSV. Anything else ends
                // the quoted run.
                if (index + 1 < value.size() && value.at(index + 1) == QLatin1Char('"')) {
                    current.append(QLatin1Char('"'));
                    ++index;
                    continue;
                }
                quoted = false;
                continue;
            }
            current.append(character);
            continue;
        }
        if (character == QLatin1Char('"')) {
            quoted = true;
            continue;
        }
        if (character == QLatin1Char(',')) {
            elements.append(current);
            current.clear();
            continue;
        }
        current.append(character);
    }
    elements.append(current);

    QStringList cleaned;
    for (const QString& element : elements) {
        const QString trimmed = element.trimmed();
        if (!trimmed.isEmpty()) {
            cleaned.append(trimmed);
        }
    }
    return cleaned;
}

bool takesValue(FilterOperator op) noexcept {
    return op != FilterOperator::IsNull && op != FilterOperator::IsNotNull;
}

} // namespace bazashi::db
