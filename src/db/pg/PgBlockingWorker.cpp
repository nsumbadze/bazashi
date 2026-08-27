// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgBlockingWorker.h"

#include <QCoreApplication>
#include <QThread>

#include <array>
#include <memory>

namespace bazashi::db::pg {

class PgBlockingWorker::Thread : public QThread {
public:
    using QThread::QThread;
};

namespace {

std::unique_ptr<PgBlockingWorker>& workerStorage() {
    static std::unique_ptr<PgBlockingWorker> storage;
    return storage;
}

} // namespace

PgBlockingWorker::PgBlockingWorker()
    : m_thread(new Thread) {
    m_thread->setObjectName(QStringLiteral("bazashi-blocking"));
    moveToThread(m_thread);
    m_thread->start();
}

PgBlockingWorker::~PgBlockingWorker() {
    if (m_thread != nullptr) {
        m_thread->quit();
        // A bounded wait: PQcancel talks to the server over a fresh socket and
        // can in principle hang on an unreachable host. Waiting forever would
        // turn "quit the application" into "hang the application", which is
        // exactly the outcome the worker exists to prevent.
        if (!m_thread->wait(2000)) {
            m_thread->terminate();
            m_thread->wait(500);
        }
        delete m_thread;
        m_thread = nullptr;
    }
}

PgBlockingWorker& PgBlockingWorker::shared() {
    std::unique_ptr<PgBlockingWorker>& storage = workerStorage();
    if (!storage) {
        storage.reset(new PgBlockingWorker);
        // Torn down while Qt is still alive, rather than at static destruction
        // time when the event dispatcher has already gone.
        qAddPostRoutine([] { workerStorage().reset(); });
    }
    return *storage;
}

void PgBlockingWorker::requestCancel(quint64 executionId, PgCancelPtr cancel) {
    if (!cancel) {
        emit cancelDispatched(
            executionId, false, QStringLiteral("Could not create a cancellation token."));
        return;
    }

    // Hand the token to the worker thread. A raw pointer crosses the queued
    // connection because unique_ptr is not a registered metatype; ownership is
    // taken back immediately on the other side.
    PGcancel* raw = cancel.release();
    QMetaObject::invokeMethod(
        this,
        [this, executionId, raw] { performCancel(executionId, PgCancelPtr(raw)); },
        Qt::QueuedConnection);
}

void PgBlockingWorker::performCancel(quint64 executionId, PgCancelPtr cancel) {
    std::array<char, 256> errorBuffer{};

    // This is the blocking call. It is the entire reason this class exists.
    const int result =
        PQcancel(cancel.get(), errorBuffer.data(), static_cast<int>(errorBuffer.size()));

    const bool delivered = result == 1;
    emit cancelDispatched(
        executionId, delivered, delivered ? QString() : QString::fromUtf8(errorBuffer.data()));
}

} // namespace bazashi::db::pg
