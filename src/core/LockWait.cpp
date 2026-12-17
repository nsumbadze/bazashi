// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/LockWait.h"

#include <QStringList>

namespace bazashi::core {
namespace {

/// Long enough to recognise the statement, short enough for one line.
constexpr qsizetype kQueryPreview = 120;

QString oneLine(const QString& text) {
    QString flat = text.simplified();
    if (flat.size() > kQueryPreview) {
        flat = flat.left(kQueryPreview).trimmed() + QChar(0x2026);
    }
    return flat;
}

} // namespace

QString describeDuration(qint64 seconds, const QLocale& locale) {
    if (seconds < 60) {
        return QStringLiteral("%1 s").arg(locale.toString(seconds));
    }
    if (seconds < 3600) {
        return QStringLiteral("%1 min").arg(locale.toString(seconds / 60));
    }
    const qint64 minutes = (seconds % 3600) / 60;
    QString text = QStringLiteral("%1 h").arg(locale.toString(seconds / 3600));
    if (minutes > 0) {
        text += QStringLiteral(" %1 min").arg(locale.toString(minutes));
    }
    return text;
}

QString describeBlockers(const QList<LockBlocker>& blockers, const QLocale& locale) {
    if (blockers.isEmpty()) {
        return {};
    }
    const LockBlocker& first = blockers.front();

    QStringList facts;
    if (!first.user.isEmpty()) {
        facts << first.user;
    }
    if (!first.state.isEmpty()) {
        facts << (first.stateSeconds >= 0
                      ? QStringLiteral("%1 for %2")
                            .arg(first.state, describeDuration(first.stateSeconds, locale))
                      : first.state);
    }

    QString text = QStringLiteral("Waiting on pid %1").arg(first.pid);
    if (!facts.isEmpty()) {
        text += QStringLiteral(" (%1)").arg(facts.join(QStringLiteral(", ")));
    }
    if (blockers.size() > 1) {
        text += QStringLiteral(" and %1 more").arg(locale.toString(blockers.size() - 1));
    }
    const QString query = oneLine(first.query);
    if (!query.isEmpty()) {
        text += QStringLiteral(": ") + query;
    }
    return text;
}

} // namespace bazashi::core
