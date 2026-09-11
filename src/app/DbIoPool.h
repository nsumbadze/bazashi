// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QThread>

#include <memory>
#include <vector>

#include "db/api/ResultMemory.h"

namespace bazashi::app {

/// The threads that database sessions live on.
///
/// Sessions are event-driven objects, not threads. Giving each one a QThread --
/// two per connection, so forty threads for twenty connections -- buys nothing
/// for I/O that is already non-blocking and spends essentially all its time
/// idle in an event loop. Sockets are the unit of work here, not threads.
///
/// The pool is bounded and small by default. Sharing a thread is only safe
/// because nothing in PgSession blocks and the reactor bounds the work it does
/// per wake-up; see docs/adr/0007 and docs/adr/0012.
class DbIoPool {
public:
    [[nodiscard]] static DbIoPool& shared();

    /// The next thread to host a session, round-robin.
    [[nodiscard]] QThread* nextThread();

    [[nodiscard]] int threadCount() const;

    /// One budget across every connection and queued result delivery.
    [[nodiscard]] std::shared_ptr<db::ResultMemoryBudget> resultMemoryBudget() const {
        return m_resultMemoryBudget;
    }

    /// Resizes the pool. Only meaningful before any session has been created;
    /// existing sessions stay pinned to the thread they were given.
    void setThreadCount(int count);

    /// Stops every thread. Called before Qt tears itself down.
    void shutdown();

    DbIoPool(const DbIoPool&) = delete;
    DbIoPool& operator=(const DbIoPool&) = delete;

    ~DbIoPool();

private:
    DbIoPool();

    void ensureStarted();

    std::vector<std::unique_ptr<QThread>> m_threads;
    std::shared_ptr<db::ResultMemoryBudget> m_resultMemoryBudget =
        std::make_shared<db::ResultMemoryBudget>();
    int m_requestedCount = 0;
    std::size_t m_next = 0;
};

} // namespace bazashi::app
