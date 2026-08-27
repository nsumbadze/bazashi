// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "app/SecretStore.h"

#if BAZASHI_WITH_LIBSECRET

#    include <QHash>

namespace bazashi::app {

/// SecretStore backed by libsecret, using its asynchronous API.
///
/// libsecret dispatches its callbacks on the default GMainContext. Qt's Unix
/// event dispatcher is built on that same context, so callbacks arrive as part
/// of the normal event loop -- no extra thread and no manual pumping. If Qt
/// were ever built without glib support this would stop working silently, so
/// every operation carries a deadline that reports the failure rather than
/// hanging.
class LibsecretStore final : public SecretStore {
    Q_OBJECT

public:
    LibsecretStore();
    ~LibsecretStore() override;

    [[nodiscard]] bool isAvailable() const override { return true; }
    [[nodiscard]] QString backendName() const override;

    void store(const QString& connectionId, const QString& label, const QString& password) override;
    void lookup(const QString& connectionId) override;
    void clear(const QString& connectionId) override;

    /// How long an operation may take before it is reported as unavailable.
    /// A prompt the user never answers must not leave the caller waiting
    /// forever.
    void setTimeout(int milliseconds) { m_timeoutMs = milliseconds; }

    /// Called from the libsecret callbacks, which are plain C functions with
    /// only a void* to go on.
    class Operation;
    void finishOperation(quint64 operationId, const SecretResult& result);

private:
    /// Cancels every operation still in flight. Called on destruction, which is
    /// what makes abandoning a blocked keyring at shutdown safe.
    void cancelAll();
    void armDeadline(quint64 operationId);

    QHash<quint64, Operation*> m_operations;
    quint64 m_nextOperationId = 1;
    int m_timeoutMs = 15000;
};

} // namespace bazashi::app

#endif // BAZASHI_WITH_LIBSECRET
