// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgRowEdit.h"

#include <QStringList>

#include "db/pg/PgIdentifier.h"

namespace bazashi::db::pg {
namespace {

/// Binds a value and returns its placeholder. NULL is bound as NULL rather
/// than as the string "NULL", which would write four characters into a text
/// column and look like it had worked.
QString bind(const std::optional<QString>& value, QList<std::optional<QByteArray>>& parameters) {
    parameters.append(value.has_value() ? std::optional<QByteArray>(value->toUtf8())
                                        : std::nullopt);
    return QStringLiteral("$%1").arg(parameters.size());
}

/// `pk = $1 AND other = $2`, with an IS NULL for a null identity: `x = NULL`
/// is never true, so a row whose key column is null would silently match
/// nothing and the whole set would be rolled back for no reason.
QString identityClause(const QList<CellValueEdit>& identity,
                       QList<std::optional<QByteArray>>& parameters) {
    QStringList clauses;
    clauses.reserve(identity.size());
    for (const CellValueEdit& cell : identity) {
        const QString column = quoteIdentifier(cell.column);
        if (!cell.value.has_value()) {
            clauses.append(column + QStringLiteral(" IS NULL"));
            continue;
        }
        clauses.append(QStringLiteral("%1 = %2").arg(column, bind(cell.value, parameters)));
    }
    return clauses.join(QStringLiteral(" AND "));
}

} // namespace

EditPlan planEdits(const ChangeSet& changes) {
    EditPlan plan;

    if (changes.schema.isEmpty() || changes.relation.isEmpty()) {
        plan.refusal = EditRefusal::NoTarget;
        return plan;
    }
    if (changes.isEmpty()) {
        return plan;
    }

    const QString target = qualifiedName(changes.schema, changes.relation);

    for (const RowChange& change : changes.changes) {
        BoundStatement statement;

        switch (change.kind) {
        case RowChangeKind::Update: {
            if (change.identity.isEmpty()) {
                plan.refusal = EditRefusal::UnidentifiedRow;
                return plan;
            }
            if (change.values.isEmpty()) {
                plan.refusal = EditRefusal::NothingToWrite;
                return plan;
            }

            QStringList assignments;
            assignments.reserve(change.values.size());
            for (const CellValueEdit& cell : change.values) {
                assignments.append(QStringLiteral("%1 = %2").arg(
                    quoteIdentifier(cell.column), bind(cell.value, statement.parameters)));
            }

            statement.sql = QStringLiteral("UPDATE %1\n   SET %2\n WHERE %3")
                                .arg(target,
                                     assignments.join(QStringLiteral(",\n       ")),
                                     identityClause(change.identity, statement.parameters));
            break;
        }

        case RowChangeKind::Delete: {
            if (change.identity.isEmpty()) {
                plan.refusal = EditRefusal::UnidentifiedRow;
                return plan;
            }
            statement.sql = QStringLiteral("DELETE FROM %1\n WHERE %2")
                                .arg(target, identityClause(change.identity, statement.parameters));
            break;
        }

        case RowChangeKind::Insert: {
            if (change.values.isEmpty()) {
                plan.refusal = EditRefusal::NothingToWrite;
                return plan;
            }

            QStringList columns;
            QStringList placeholders;
            columns.reserve(change.values.size());
            placeholders.reserve(change.values.size());
            for (const CellValueEdit& cell : change.values) {
                columns.append(quoteIdentifier(cell.column));
                placeholders.append(bind(cell.value, statement.parameters));
            }

            statement.sql = QStringLiteral("INSERT INTO %1 (%2)\nVALUES (%3)")
                                .arg(target,
                                     columns.join(QStringLiteral(", ")),
                                     placeholders.join(QStringLiteral(", ")));
            break;
        }
        }

        plan.statements.append(statement);
    }

    return plan;
}

} // namespace bazashi::db::pg
