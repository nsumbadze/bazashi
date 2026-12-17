// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgRowImport.h"

#include <QSet>
#include <QStringList>

#include <algorithm>

#include "db/pg/PgIdentifier.h"

namespace bazashi::db::pg {

namespace {

ImportRefusal checkTarget(const ImportTarget& target) {
    if (target.schema.isEmpty() || target.relation.isEmpty()) {
        return ImportRefusal::NoTarget;
    }
    if (target.columns.isEmpty()) {
        return ImportRefusal::NoColumns;
    }
    const QSet<QString> distinct(target.columns.begin(), target.columns.end());
    if (distinct.size() != target.columns.size()) {
        return ImportRefusal::DuplicateColumn;
    }
    return ImportRefusal::None;
}

QString columnList(const ImportTarget& target) {
    QStringList quoted;
    quoted.reserve(target.columns.size());
    for (const QString& column : target.columns) {
        quoted.append(quoteIdentifier(column));
    }
    return quoted.join(QStringLiteral(", "));
}

bool needsEscaping(char c) {
    return c == '\\' || c == '\t' || c == '\n' || c == '\r';
}

void appendCopyValue(const QByteArray& value, QByteArray& out) {
    // Most values need nothing; appending them whole is what keeps encoding a
    // large file from costing more than reading it.
    if (std::ranges::none_of(value, needsEscaping)) {
        out += value;
        return;
    }
    for (const char c : value) {
        switch (c) {
        case '\\':
            out += "\\\\";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            out += c;
            break;
        }
    }
}

} // namespace

ImportPlan planImport(const ImportTarget& target, const QList<ImportRow>& rows) {
    ImportPlan plan;
    plan.refusal = checkTarget(target);
    if (plan.refusal != ImportRefusal::None) {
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
                                  columnList(target),
                                  tuples.join(QStringLiteral(", ")));
    plan.expectedRows = static_cast<int>(rows.size());
    return plan;
}

ImportPlan planCopy(const ImportTarget& target) {
    ImportPlan plan;
    plan.refusal = checkTarget(target);
    if (plan.refusal != ImportRefusal::None) {
        return plan;
    }
    // Text format, the default: the server parses each value with the column
    // type's input function, exactly as it does a bound text parameter.
    plan.statement.sql =
        QStringLiteral("COPY %1 (%2) FROM STDIN")
            .arg(qualifiedName(target.schema, target.relation), columnList(target));
    return plan;
}

ImportRefusal
encodeCopyRows(const ImportTarget& target, const QList<ImportRow>& rows, QByteArray& out) {
    const qsizetype columns = target.columns.size();
    for (const ImportRow& row : rows) {
        if (row.size() != columns) {
            return ImportRefusal::RowLengthMismatch;
        }
    }
    for (const ImportRow& row : rows) {
        bool first = true;
        for (const std::optional<QString>& value : row) {
            if (!first) {
                out += '\t';
            }
            first = false;
            // NULL is \N; the empty string is nothing at all. The two stay
            // distinct, which is the whole point of carrying optionals.
            if (value.has_value()) {
                appendCopyValue(value->toUtf8(), out);
            } else {
                out += "\\N";
            }
        }
        out += '\n';
    }
    return ImportRefusal::None;
}

} // namespace bazashi::db::pg
