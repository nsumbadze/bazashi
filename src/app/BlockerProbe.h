// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QObject>
#include <QPointer>

#include "core/LockWait.h"

namespace bazashi::app {

class Connection;

/// Asks the server which sessions a backend is waiting for.
///
/// Runs on the connection's metadata session, never on the one that is stuck:
/// a session waiting on a lock cannot answer anything until the lock goes.
/// One question at a time; a probe asked while one is out is ignored, which
/// is what a caller polling a stalled run wants.
class BlockerProbe : public QObject {
    Q_OBJECT

public:
    explicit BlockerProbe(Connection* connection, QObject* parent = nullptr);

    /// False when nothing was asked: no connection, not open, or busy.
    bool probe(int backendPid);
    [[nodiscard]] bool isProbing() const noexcept { return m_execution != 0; }

signals:
    /// Empty when nothing blocks it -- the statement is merely slow -- and
    /// also when the question failed: either way there is nothing to name.
    void blockersFound(int backendPid, QList<bazashi::core::LockBlocker> blockers);

private:
    QPointer<Connection> m_connection;
    quint64 m_execution = 0;
    int m_pid = 0;
    QList<core::LockBlocker> m_rows;
};

} // namespace bazashi::app
