// SPDX-License-Identifier: GPL-3.0-or-later
#include "support/FakePgServer.h"

#include <QHostAddress>
#include <QTcpSocket>
#include <QtEndian>

namespace bazashi::test {
namespace {

constexpr quint32 kSslRequest = 80877103;
constexpr quint32 kGssRequest = 80877104;
constexpr quint32 kCancelRequest = 80877102;

QByteArray int32(quint32 value) {
    QByteArray bytes(4, '\0');
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray int16(quint16 value) {
    QByteArray bytes(2, '\0');
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray cstring(const QByteArray& text) {
    return text + '\0';
}

} // namespace

FakePgServer::FakePgServer(QObject* parent)
    : QTcpServer(parent) {
    connect(this, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket* socket = nextPendingConnection()) {
            m_clients.insert(socket, {});
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                m_clients.remove(socket);
                socket->deleteLater();
            });
        }
    });
    listen(QHostAddress::LocalHost);
}

db::ConnectionConfig FakePgServer::config() const {
    db::ConnectionConfig config;
    config.id = QStringLiteral("fake");
    config.host = QStringLiteral("127.0.0.1");
    config.port = serverPort();
    config.database = QStringLiteral("fake");
    config.user = QStringLiteral("tester");
    config.sslMode = db::SslMode::Disable;
    return config;
}

QByteArray FakePgServer::message(char type, const QByteArray& payload) {
    return type + int32(static_cast<quint32>(payload.size()) + 4) + payload;
}

QByteArray FakePgServer::commandComplete(const QByteArray& tag) {
    return message('C', cstring(tag));
}

QByteArray FakePgServer::errorResponse(const QByteArray& sqlState, const QByteArray& text) {
    return message('E',
                   cstring("SERROR") + cstring("VERROR") + cstring('C' + sqlState) +
                       cstring('M' + text) + '\0');
}

QByteArray FakePgServer::oneRow(const QList<QByteArray>& columns, const QList<QByteArray>& values) {
    constexpr quint32 textOid = 25;
    const QByteArray count = int16(static_cast<quint16>(columns.size()));
    QByteArray description = count;
    for (const QByteArray& column : columns) {
        description += cstring(column) + int32(0) + int16(0) + int32(textOid) + int16(0xFFFF) +
                       int32(0xFFFFFFFF) + int16(0);
    }
    QByteArray row = count;
    for (const QByteArray& value : values) {
        row += int32(static_cast<quint32>(value.size())) + value;
    }
    return message('T', description) + message('D', row) + commandComplete("SELECT 1");
}

QByteArray FakePgServer::singleValue(const QByteArray& column, const QByteArray& value) {
    return oneRow({column}, {value});
}

QByteArray FakePgServer::copyResponse(char type) {
    return message(type, QByteArray(1, '\0') + int16(1) + int16(0));
}

void FakePgServer::greet(QTcpSocket* socket) {
    socket->write(message('R', int32(0)));
    for (const auto& [name, value] : {std::pair("server_version", "18.0"),
                                      std::pair("client_encoding", "UTF8"),
                                      std::pair("standard_conforming_strings", "on")}) {
        socket->write(message('S', cstring(name) + cstring(value)));
    }
    socket->write(message('K', int32(4242) + int32(1)));
    readyForQuery(socket);
}

void FakePgServer::readyForQuery(QTcpSocket* socket) const {
    socket->write(message('Z', QByteArray(1, transactionStatus)));
}

QByteArray FakePgServer::answer(const QByteArray& sql) {
    statements.append(QString::fromUtf8(sql));
    const QByteArray verb = sql.trimmed().split(' ').value(0).toUpper();
    if (onStatement) {
        if (const std::optional<QByteArray> scripted = onStatement(sql)) {
            return *scripted;
        }
    }
    if (verb == "BEGIN") {
        transactionStatus = 'T';
    } else if (verb == "COMMIT" || verb == "ROLLBACK") {
        transactionStatus = 'I';
    } else if (verb == "SHOW") {
        return singleValue("setting", "63");
    }
    return commandComplete(verb);
}

void FakePgServer::onReadyRead(QTcpSocket* socket) {
    Client& client = m_clients[socket];
    client.buffer += socket->readAll();

    for (;;) {
        if (!client.started) {
            // The start-up packets have no type byte.
            if (client.buffer.size() < 8) {
                return;
            }
            const auto length = qFromBigEndian<quint32>(client.buffer.constData());
            const auto code = qFromBigEndian<quint32>(client.buffer.constData() + 4);
            if (client.buffer.size() < static_cast<qsizetype>(length)) {
                return;
            }
            client.buffer.remove(0, static_cast<qsizetype>(length));
            if (code == kSslRequest || code == kGssRequest) {
                socket->write("N");
                continue;
            }
            if (code == kCancelRequest) {
                socket->disconnectFromHost();
                return;
            }
            client.started = true;
            if (demandsCleartextPassword) {
                socket->write(message('R', int32(3)));
            } else {
                greet(socket);
            }
            continue;
        }

        if (client.buffer.size() < 5) {
            return;
        }
        const char type = client.buffer.at(0);
        const auto length =
            static_cast<qsizetype>(qFromBigEndian<quint32>(client.buffer.constData() + 1));
        if (client.buffer.size() < length + 1) {
            return;
        }
        const QByteArray payload = client.buffer.mid(5, length - 4);
        client.buffer.remove(0, length + 1);

        switch (type) {
        case 'p':
            receivedPassword = payload.chopped(1);
            greet(socket);
            break;
        case 'Q':
            socket->write(answer(payload.chopped(1)));
            readyForQuery(socket);
            break;
        case 'P': {
            // Parse: a statement name, then the SQL. Answered at Sync.
            const qsizetype sqlAt = payload.indexOf('\0') + 1;
            client.parsed = payload.mid(sqlAt, payload.indexOf('\0', sqlAt) - sqlAt);
            break;
        }
        case 'S': {
            const QByteArray reply = answer(client.parsed);
            socket->write(message('1') + message('2') + reply);
            // A server waiting for COPY data is not ready for anything else;
            // it says so after the Sync that follows the data.
            if (!reply.startsWith('G') && !reply.startsWith('W')) {
                readyForQuery(socket);
            }
            break;
        }
        case 'X':
            socket->disconnectFromHost();
            return;
        default: // Bind, Describe, Execute, and the COPY messages
            break;
        }
    }
}

} // namespace bazashi::test
