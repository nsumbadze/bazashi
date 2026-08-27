// SPDX-License-Identifier: GPL-3.0-or-later
// clang-format off
//
// libsecret pulls in glib's gdbusintrospection.h, which declares a struct
// member named `signals`. Qt defines `signals` as a macro, which turns that
// declaration into a syntax error. Including libsecret *before* any Qt header
// is the only ordering that works, so this block is exempt from include
// sorting.
#if BAZASHI_WITH_LIBSECRET
#include <libsecret/secret.h>
#endif
// clang-format on

#include "app/LibsecretStore.h"

#if BAZASHI_WITH_LIBSECRET

#    include <QPointer>
#    include <QTimer>

#    include "bazashi/branding.h"

namespace bazashi::app {
namespace {

/// The schema every bazashi secret is filed under.
///
/// One attribute, the connection id, so a stored password can be found again
/// after the connection is renamed or moved to a different host. Filing by
/// host and user would orphan the secret the moment either changed.
const SecretSchema* bazashiSchema() {
    // Zero-initialised first, then the fields we care about. glib keeps eight
    // reserved members at the end of this struct; listing them as a row of
    // zeroes would need updating if it ever grew, and naming them all just to
    // satisfy a warning would be noise.
    static const SecretSchema schema = [] {
        SecretSchema value{};
        value.name = branding::kSecretSchema;
        value.flags = SECRET_SCHEMA_NONE;
        value.attributes[0] = {.name = "connection_id", .type = SECRET_SCHEMA_ATTRIBUTE_STRING};
        return value;
    }();
    return &schema;
}

SecretStatus statusForError(const GError* error) {
    if (error == nullptr) {
        return SecretStatus::Ok;
    }
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        return SecretStatus::Cancelled;
    }
    // A dismissed prompt comes back as a D-Bus "dismissed" error rather than a
    // cancellation, and telling the user "something went wrong" when they
    // clicked Cancel would be misleading.
    const QString message = QString::fromUtf8(error->message != nullptr ? error->message : "");
    if (message.contains(QLatin1String("dismissed"), Qt::CaseInsensitive)) {
        return SecretStatus::Cancelled;
    }
    if (message.contains(QLatin1String("not provided"), Qt::CaseInsensitive) ||
        message.contains(QLatin1String("was not provided"), Qt::CaseInsensitive) ||
        message.contains(QLatin1String("ServiceUnknown"), Qt::CaseInsensitive)) {
        return SecretStatus::Unavailable;
    }
    return SecretStatus::Error;
}

QString messageForError(const GError* error) {
    if (error == nullptr || error->message == nullptr) {
        return {};
    }
    return QString::fromUtf8(error->message);
}

} // namespace

/// One in-flight libsecret call.
///
/// Heap-allocated and owned by the store, because the GAsyncReadyCallback fires
/// from the glib main loop with only a void* to go on. The QPointer is what
/// makes abandoning safe: if the store is gone by the time the callback
/// arrives, there is nothing to write through.
class LibsecretStore::Operation {
public:
    enum class Kind : std::uint8_t { Store, Lookup, Clear };

    Operation(LibsecretStore* owner, quint64 id, Kind kind, QString connectionId)
        : m_owner(owner),
          m_id(id),
          m_kind(kind),
          m_connectionId(std::move(connectionId)),
          m_cancellable(g_cancellable_new()) {}

    ~Operation() {
        if (m_cancellable != nullptr) {
            g_object_unref(m_cancellable);
        }
    }

    Operation(const Operation&) = delete;
    Operation& operator=(const Operation&) = delete;

    void cancel() { g_cancellable_cancel(m_cancellable); }

    [[nodiscard]] GCancellable* cancellable() const { return m_cancellable; }
    [[nodiscard]] quint64 id() const { return m_id; }
    [[nodiscard]] Kind kind() const { return m_kind; }
    [[nodiscard]] const QString& connectionId() const { return m_connectionId; }
    [[nodiscard]] LibsecretStore* owner() const { return m_owner.data(); }

private:
    QPointer<LibsecretStore> m_owner;
    quint64 m_id;
    Kind m_kind;
    QString m_connectionId;
    GCancellable* m_cancellable;
};

namespace {

void onStoreFinished(GObject* /*source*/, GAsyncResult* result, gpointer userData) {
    auto* operation = static_cast<LibsecretStore::Operation*>(userData);

    GError* error = nullptr;
    secret_password_store_finish(result, &error);

    SecretResult outcome;
    outcome.status = statusForError(error);
    outcome.message = messageForError(error);
    if (error != nullptr) {
        g_error_free(error);
    }

    if (LibsecretStore* owner = operation->owner()) {
        owner->finishOperation(operation->id(), outcome);
    } else {
        // The store went away while the keyring was thinking. Nothing to report
        // to, and nothing left holding this.
        delete operation;
    }
}

void onLookupFinished(GObject* /*source*/, GAsyncResult* result, gpointer userData) {
    auto* operation = static_cast<LibsecretStore::Operation*>(userData);

    GError* error = nullptr;
    gchar* password = secret_password_lookup_finish(result, &error);

    SecretResult outcome;
    if (error != nullptr) {
        outcome.status = statusForError(error);
        outcome.message = messageForError(error);
        g_error_free(error);
    } else if (password == nullptr) {
        // Not an error: the user simply has not saved a password for this
        // connection.
        outcome.status = SecretStatus::NotFound;
    } else {
        outcome.status = SecretStatus::Ok;
        outcome.value = QString::fromUtf8(password);
        // Wipes the copy libsecret allocated in non-pageable memory.
        secret_password_free(password);
    }

    if (LibsecretStore* owner = operation->owner()) {
        owner->finishOperation(operation->id(), outcome);
    } else {
        delete operation;
    }
}

void onClearFinished(GObject* /*source*/, GAsyncResult* result, gpointer userData) {
    auto* operation = static_cast<LibsecretStore::Operation*>(userData);

    GError* error = nullptr;
    const gboolean removed = secret_password_clear_finish(result, &error);

    SecretResult outcome;
    if (error != nullptr) {
        outcome.status = statusForError(error);
        outcome.message = messageForError(error);
        g_error_free(error);
    } else {
        // Removing something that was not there is still a success: "forget
        // this password" achieved what it promised, and reporting failure would
        // make a working action look broken. `removed` is therefore only
        // informational.
        Q_UNUSED(removed);
        outcome.status = SecretStatus::Ok;
    }

    if (LibsecretStore* owner = operation->owner()) {
        owner->finishOperation(operation->id(), outcome);
    } else {
        delete operation;
    }
}

} // namespace

LibsecretStore::LibsecretStore() = default;

LibsecretStore::~LibsecretStore() {
    cancelAll();
    // Operations still in flight are left to delete themselves when their
    // callback fires and finds the owner gone. Deleting them here would free
    // the GCancellable libsecret is still holding.
    for (Operation* operation : m_operations) {
        Q_UNUSED(operation);
    }
    m_operations.clear();
}

QString LibsecretStore::backendName() const {
    return QStringLiteral("system keyring (Secret Service)");
}

void LibsecretStore::cancelAll() {
    for (Operation* operation : m_operations) {
        operation->cancel();
    }
}

void LibsecretStore::finishOperation(quint64 operationId, const SecretResult& result) {
    const auto it = m_operations.find(operationId);
    if (it == m_operations.end()) {
        return;
    }

    Operation* operation = *it;
    m_operations.erase(it);

    const QString connectionId = operation->connectionId();
    const Operation::Kind kind = operation->kind();
    delete operation;

    switch (kind) {
    case Operation::Kind::Store:
        emit stored(connectionId, result);
        return;
    case Operation::Kind::Lookup:
        emit looked(connectionId, result);
        return;
    case Operation::Kind::Clear:
        emit cleared(connectionId, result);
        return;
    }
}

void LibsecretStore::armDeadline(quint64 operationId) {
    // A prompt the user never answers must not leave the caller waiting
    // forever. The operation is cancelled, which makes libsecret call our
    // callback with G_IO_ERROR_CANCELLED, so the normal path still runs.
    QTimer::singleShot(m_timeoutMs, this, [this, operationId] {
        const auto it = m_operations.constFind(operationId);
        if (it != m_operations.constEnd()) {
            (*it)->cancel();
        }
    });
}

void LibsecretStore::store(const QString& connectionId,
                           const QString& label,
                           const QString& password) {
    const quint64 operationId = m_nextOperationId++;
    auto* operation = new Operation(this, operationId, Operation::Kind::Store, connectionId);
    m_operations.insert(operationId, operation);

    const QByteArray idUtf8 = connectionId.toUtf8();
    const QByteArray labelUtf8 = label.toUtf8();
    const QByteArray passwordUtf8 = password.toUtf8();

    secret_password_store(bazashiSchema(),
                          SECRET_COLLECTION_DEFAULT,
                          labelUtf8.constData(),
                          passwordUtf8.constData(),
                          operation->cancellable(),
                          onStoreFinished,
                          operation,
                          "connection_id",
                          idUtf8.constData(),
                          nullptr);

    armDeadline(operationId);
}

void LibsecretStore::lookup(const QString& connectionId) {
    const quint64 operationId = m_nextOperationId++;
    auto* operation = new Operation(this, operationId, Operation::Kind::Lookup, connectionId);
    m_operations.insert(operationId, operation);

    const QByteArray idUtf8 = connectionId.toUtf8();
    secret_password_lookup(bazashiSchema(),
                           operation->cancellable(),
                           onLookupFinished,
                           operation,
                           "connection_id",
                           idUtf8.constData(),
                           nullptr);

    armDeadline(operationId);
}

void LibsecretStore::clear(const QString& connectionId) {
    const quint64 operationId = m_nextOperationId++;
    auto* operation = new Operation(this, operationId, Operation::Kind::Clear, connectionId);
    m_operations.insert(operationId, operation);

    const QByteArray idUtf8 = connectionId.toUtf8();
    secret_password_clear(bazashiSchema(),
                          operation->cancellable(),
                          onClearFinished,
                          operation,
                          "connection_id",
                          idUtf8.constData(),
                          nullptr);

    armDeadline(operationId);
}

} // namespace bazashi::app

#endif // BAZASHI_WITH_LIBSECRET
