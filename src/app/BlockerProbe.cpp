// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/BlockerProbe.h"

#include <utility>

#include "app/Connection.h"
#include "db/pg/PgIntrospect.h"

namespace bazashi::app {

BlockerProbe::BlockerProbe(Connection* connection, QObject* parent)
    : QObject(parent),
      m_connection(connection) {
    if (connection == nullptr) {
        return;
    }
    // Every result on the connection passes through here; only the probe's
    // own execution id is read.
    connect(connection,
            &Connection::rowsChunk,
            this,
            [this](quint64 executionId, const db::ResultChunkPtr& chunk) {
                if (executionId != m_execution || !chunk || chunk->columnCount() < 5) {
                    return;
                }
                for (int row = 0; row < chunk->rowCount(); ++row) {
                    const auto text = [&](int column) {
                        return chunk->isNull(row, column) ? QString()
                                                          : chunk->value(row, column).text;
                    };
                    bool ok = false;
                    const qint64 seconds = text(3).toLongLong(&ok);
                    m_rows.append(core::LockBlocker{.pid = text(0).toLongLong(),
                                                    .user = text(1),
                                                    .state = text(2),
                                                    .stateSeconds = ok ? seconds : -1,
                                                    .query = text(4)});
                }
            });
    connect(connection,
            &Connection::resultFinished,
            this,
            [this](quint64 executionId, const db::CommandSummary& summary) {
                if (executionId != m_execution) {
                    return;
                }
                m_execution = 0;
                QList<core::LockBlocker> found = std::exchange(m_rows, {});
                if (summary.error.isError()) {
                    found.clear();
                }
                emit blockersFound(m_pid, found);
            });
}

bool BlockerProbe::probe(int backendPid) {
    if (m_connection == nullptr || !m_connection->isOpen() || m_execution != 0 || backendPid <= 0) {
        return false;
    }
    m_pid = backendPid;
    m_rows.clear();
    m_execution = m_connection->executeMetadataBound(db::pg::introspect::blockersQuery(),
                                                     {QByteArray::number(backendPid)});
    return true;
}

} // namespace bazashi::app
