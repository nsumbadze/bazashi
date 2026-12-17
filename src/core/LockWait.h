// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QLocale>
#include <QString>

namespace bazashi::core {

/// A session another one is waiting for, as pg_stat_activity describes it.
struct LockBlocker {
    qint64 pid = 0;
    /// Empty when the server does not say: background workers have no user.
    QString user;
    /// "active", "idle in transaction", ... Empty when not visible.
    QString state;
    /// How long it has been in that state. -1 when unknown.
    qint64 stateSeconds = -1;
    /// What it is running or last ran. Empty unless this user may see it:
    /// PostgreSQL shows other users' queries only to privileged roles.
    QString query;
};

/// "Waiting on pid 4821 (alice, idle in transaction for 3 min): UPDATE accounts
/// SET …", for a statement stuck behind a lock. Empty for an empty list. A
/// second blocker and beyond are counted rather than listed: one line is what
/// fits under a status, and the first is the one to go and ask about.
[[nodiscard]] QString describeBlockers(const QList<LockBlocker>& blockers,
                                       const QLocale& locale = QLocale());

/// "12 s", "3 min", "2 h 5 min".
[[nodiscard]] QString describeDuration(qint64 seconds, const QLocale& locale = QLocale());

} // namespace bazashi::core
