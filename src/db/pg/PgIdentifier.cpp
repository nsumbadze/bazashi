// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgIdentifier.h"

namespace bazashi::db::pg {

QString quoteIdentifier(QStringView value) {
    QString quoted;
    quoted.reserve(value.size() + 2);
    quoted.append(QLatin1Char('"'));
    for (const QChar c : value) {
        if (c == QLatin1Char('"')) {
            quoted.append(QLatin1Char('"'));
        }
        quoted.append(c);
    }
    quoted.append(QLatin1Char('"'));
    return quoted;
}

QString qualifiedName(QStringView schema, QStringView relation) {
    return quoteIdentifier(schema) + QLatin1Char('.') + quoteIdentifier(relation);
}

} // namespace bazashi::db::pg
