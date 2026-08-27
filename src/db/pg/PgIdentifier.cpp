// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgIdentifier.h"

namespace bazashi::db::pg {

QString quoteLiteral(QStringView value) {
    QString escaped;
    escaped.reserve(value.size() + 2);
    escaped.append(QLatin1Char('\''));

    for (const QChar c : value) {
        if (c == QLatin1Char('\'')) {
            // Doubled, which is the standard-conforming escape and does not
            // depend on standard_conforming_strings being on.
            escaped.append(QLatin1Char('\''));
        }
        if (c == QLatin1Char('\\')) {
            // A backslash is only special in an E'' literal, which this never
            // produces -- but doubling it keeps the value identical under both
            // settings of standard_conforming_strings.
            escaped.append(QLatin1Char('\\'));
        }
        escaped.append(c);
    }

    escaped.append(QLatin1Char('\''));
    return escaped;
}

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
