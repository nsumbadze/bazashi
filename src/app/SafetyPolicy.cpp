// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SafetyPolicy.h"

#include <QCoreApplication>
#include <QStringList>

namespace bazashi::app {
namespace {

using core::sql::Classification;
using core::sql::StatementKind;

QString describe(const Classification& classification) {
    const QString verb = classification.verb.isEmpty() ? QStringLiteral("This statement")
                                                       : classification.verb.toUpper();
    if (classification.kind == StatementKind::Unknown) {
        return QObject::tr("bazashi could not tell what “%1” does.").arg(verb);
    }
    return QObject::tr("This is a %1 statement (%2).")
        .arg(QString::fromUtf8(core::sql::toString(classification.kind)), verb);
}

} // namespace

SafetyDecision SafetyPolicy::evaluate(const db::ConnectionConfig& connection,
                                      const QString& sql,
                                      bool confirmEveryWrite) {
    SafetyDecision decision;
    const Classification classification = core::sql::classify(sql);

    if (!classification.changesAnything()) {
        return decision;
    }

    // A read-only connection is enforced at the session level, so the server
    // refuses the write whether or not the user confirms. Asking first would
    // be a prompt whose only possible outcome is an error either way.
    if (connection.readOnly) {
        return decision;
    }

    const bool production = connection.environment == db::Environment::Production;
    const bool staging = connection.environment == db::Environment::Staging;
    const bool destructive = classification.kind == StatementKind::Destructive ||
                             classification.kind == StatementKind::Unknown;

    // The two statements people write by accident. Neither is undoable outside
    // a transaction, so both are worth interrupting for even in development --
    // and `EXPLAIN ANALYZE <write>` joins them, because the user asked for a
    // plan and is about to get an execution.
    const bool anAccident =
        classification.unqualifiedWrite || destructive || classification.executesDespiteExplain;

    QStringList reasons;
    decision.requiresConfirmation =
        production || confirmEveryWrite || anAccident || (staging && anAccident);

    if (production) {
        // Everything that is not a read, because that is exactly what the
        // connection dialog promises a production connection will do.
        reasons.append(QObject::tr("%1 is marked as production.").arg(connection.name));
    } else if (staging && anAccident) {
        reasons.append(QObject::tr("%1 is marked as staging.").arg(connection.name));
    }

    if (!decision.requiresConfirmation) {
        return decision;
    }

    reasons.append(describe(classification));

    if (classification.unqualifiedWrite) {
        reasons.append(QObject::tr("It has no WHERE clause, so it applies to every row."));
    }
    if (classification.executesDespiteExplain) {
        // The one people are genuinely surprised by.
        reasons.append(QObject::tr(
            "EXPLAIN ANALYZE runs the statement it is explaining — this is not a plan."));
    }
    if (classification.kind == StatementKind::Unknown) {
        reasons.append(
            QObject::tr("Unrecognised statements are treated as destructive on purpose."));
    }

    decision.title =
        production ? QObject::tr("Run this on production?") : QObject::tr("Run this statement?");
    decision.message = reasons.join(QStringLiteral("\n\n"));
    decision.confirmLabel = classification.unqualifiedWrite
                                ? QObject::tr("Run on every row")
                                : QObject::tr("Run %1").arg(classification.verb.toUpper());
    return decision;
}

} // namespace bazashi::app
