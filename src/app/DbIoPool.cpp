// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/DbIoPool.h"

#include <QCoreApplication>

#include <algorithm>
#include <thread>

namespace bazashi::app {
namespace {

/// Two threads by default, clamped to at least one.
///
/// Small on purpose. The work these threads do is waiting on sockets and
/// copying bounded blocks of rows; more of them would add context switching
/// without adding throughput. The clamp matters because hardware_concurrency()
/// is allowed to return 0.
int defaultThreadCount() {
    const unsigned int hardware = std::thread::hardware_concurrency();
    return static_cast<int>(std::max(1U, std::min(2U, hardware)));
}

std::unique_ptr<DbIoPool>& poolStorage() {
    static std::unique_ptr<DbIoPool> storage;
    return storage;
}

} // namespace

DbIoPool::DbIoPool()
    : m_requestedCount(defaultThreadCount()) {}

DbIoPool::~DbIoPool() {
    shutdown();
}

DbIoPool& DbIoPool::shared() {
    std::unique_ptr<DbIoPool>& storage = poolStorage();
    if (!storage) {
        storage.reset(new DbIoPool);
        // Torn down while Qt is still alive rather than at static destruction
        // time, when the event dispatcher has already gone.
        qAddPostRoutine([] { poolStorage().reset(); });
    }
    return *storage;
}

void DbIoPool::ensureStarted() {
    if (!m_threads.empty()) {
        return;
    }
    for (int i = 0; i < m_requestedCount; ++i) {
        auto thread = std::make_unique<QThread>();
        thread->setObjectName(QStringLiteral("bazashi-db-io-%1").arg(i));
        thread->start();
        m_threads.push_back(std::move(thread));
    }
}

QThread* DbIoPool::nextThread() {
    ensureStarted();
    if (m_threads.empty()) {
        return nullptr;
    }
    QThread* thread = m_threads[m_next % m_threads.size()].get();
    ++m_next;
    return thread;
}

int DbIoPool::threadCount() const {
    return m_threads.empty() ? m_requestedCount : static_cast<int>(m_threads.size());
}

void DbIoPool::setThreadCount(int count) {
    m_requestedCount = std::max(1, count);
}

void DbIoPool::shutdown() {
    for (const std::unique_ptr<QThread>& thread : m_threads) {
        thread->quit();
    }
    for (const std::unique_ptr<QThread>& thread : m_threads) {
        // Bounded. A session that somehow refuses to finish must not turn
        // "quit the application" into "hang the application".
        if (!thread->wait(3000)) {
            thread->terminate();
            thread->wait(500);
        }
    }
    m_threads.clear();
}

} // namespace bazashi::app
