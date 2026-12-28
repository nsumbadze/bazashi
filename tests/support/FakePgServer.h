// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTcpServer>

#include <functional>
#include <optional>

#include "db/api/ConnectionConfig.h"

class QTcpSocket;

namespace bazashi::test {

/// Enough of a PostgreSQL server to hold a conversation with libpq.
///
/// For what a real server will not do on request: ask for a cleartext
/// password, answer a query with a COPY nobody asked for, or let a test read
/// the exact statements a session sent and in which order. It runs on the
/// test's own event loop, and it is no substitute for the integration suite --
/// it says what this file tells it to, not what PostgreSQL would.
class FakePgServer : public QTcpServer {
    Q_OBJECT

public:
    explicit FakePgServer(QObject* parent = nullptr);

    /// One backend message: a type byte, a length, a payload.
    [[nodiscard]] static QByteArray message(char type, const QByteArray& payload = {});
    [[nodiscard]] static QByteArray commandComplete(const QByteArray& tag);
    [[nodiscard]] static QByteArray errorResponse(const QByteArray& sqlState,
                                                  const QByteArray& text);
    /// Text columns, and one row of them.
    [[nodiscard]] static QByteArray oneRow(const QList<QByteArray>& columns,
                                           const QList<QByteArray>& values);
    /// One text column, one row.
    [[nodiscard]] static QByteArray singleValue(const QByteArray& column, const QByteArray& value);
    /// 'G' for COPY IN, 'H' for COPY OUT, 'W' for COPY BOTH.
    [[nodiscard]] static QByteArray copyResponse(char type);

    /// The answer to one statement, without the ReadyForQuery that ends it.
    /// Return nullopt for the default: a value for SHOW, "OK" for the rest.
    std::function<std::optional<QByteArray>(const QByteArray& sql)> onStatement;

    /// What ReadyForQuery reports after a statement: 'I' idle, 'T' in a
    /// transaction, 'E' in a failed one. Follows BEGIN, COMMIT and ROLLBACK by
    /// itself; a handler can set it.
    char transactionStatus = 'I';

    /// Ask for the password in the clear, the way `password` in pg_hba.conf
    /// does, rather than letting everyone in.
    bool demandsCleartextPassword = false;
    /// What the client sent back, if anything.
    QByteArray receivedPassword;

    /// Every statement received on every connection, in order.
    QStringList statements;

    /// A config that connects here.
    [[nodiscard]] db::ConnectionConfig config() const;

private:
    struct Client {
        QByteArray buffer;
        bool started = false;
        QByteArray parsed;
    };

    void onReadyRead(QTcpSocket* socket);
    void greet(QTcpSocket* socket);
    void readyForQuery(QTcpSocket* socket) const;
    [[nodiscard]] QByteArray answer(const QByteArray& sql);

    QHash<QTcpSocket*, Client> m_clients;
};

} // namespace bazashi::test
