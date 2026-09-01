// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgRowImport.h"

#include <QSet>
#include <QStringList>

#include "db/pg/PgIdentifier.h"

namespace bazashi::db::pg {

ImportPlan planImport(const ImportTarget& target, const QList<ImportRow>& rows) {
    ImportPlan plan;

    if (target.schema.isEmpty() || target.relation.isEmpty()) {
        plan.refusal = ImportRefusal::NoTarget;
        return plan;
    }
    if (target.columns.isEmpty()) {
        plan.refusal = ImportRefusal::NoColumns;
        return plan;
    }

    const QSet<QString> distinct(target.columns.begin(), target.columns.end());
    if (distinct.size() != target.columns.size()) {
        plan.refusal = ImportRefusal::DuplicateColumn;
        return plan;
    }
    if (rows.isEmpty()) {
        return plan;
    }

    const qsizetype columns = target.columns.size();
    if (rows.size() * columns > kMaxBoundParameters) {
        plan.refusal = ImportRefusal::TooManyParameters;
        return plan;
    }

    QStringList quotedColumns;
    quotedColumns.reserve(columns);
    for (const QString& column : target.columns) {
        quotedColumns.append(quoteIdentifier(column));
    }

    QStringList tuples;
    tuples.reserve(rows.size());
    for (const ImportRow& row : rows) {
        if (row.size() != columns) {
            plan.refusal = ImportRefusal::RowLengthMismatch;
            plan.statement = {};
            return plan;
        }

        QStringList placeholders;
        placeholders.reserve(columns);
        for (const std::optional<QString>& value : row) {
            // NULL is bound as NULL, not as the four characters "NULL", which
            // would go into a text column and look like it had worked.
            plan.statement.parameters.append(
                value.has_value() ? std::optional<QByteArray>(value->toUtf8()) : std::nullopt);
            placeholders.append(QStringLiteral("$%1").arg(plan.statement.parameters.size()));
        }
        tuples.append(QLatin1Char('(') + placeholders.join(QStringLiteral(", ")) +
                      QLatin1Char(')'));
    }

    plan.statement.sql = QStringLiteral("INSERT INTO %1 (%2) VALUES %3")
                             .arg(qualifiedName(target.schema, target.relation),
                                  quotedColumns.join(QStringLiteral(", ")),
                                  tuples.join(QStringLiteral(", ")));
    plan.expectedRows = static_cast<int>(rows.size());
    return plan;
}

} // namespace bazashi::db::pg
