// SPDX-License-Identifier: GPL-3.0-or-later
#include "PgTestFixture.h"

#include <QUrlQuery>

#include "support/TestSupport.h"

namespace bazashi::test {

db::ConnectionConfig configFromDsn() {
    const QUrl url(postgresDsn());

    db::ConnectionConfig config;
    config.id = QStringLiteral("integration-test");
    config.name = QStringLiteral("integration");
    config.host = url.host().isEmpty() ? QStringLiteral("127.0.0.1") : url.host();
    config.port = url.port(5432);
    config.user = url.userName();
    config.database = url.path().mid(1);
    config.sslMode = db::SslMode::Prefer;
    // Deliberately short. A test that hangs for the default ten seconds on a
    // misconfigured runner wastes far more time than it saves.
    config.connectTimeout = std::chrono::seconds(5);
    return config;
}

QString passwordFromDsn() {
    return QUrl(postgresDsn()).password();
}

} // namespace bazashi::test
