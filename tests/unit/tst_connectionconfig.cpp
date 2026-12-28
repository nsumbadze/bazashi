// SPDX-License-Identifier: GPL-3.0-or-later
#include <QFile>
#include <QTest>

#include <functional>
#include <vector>

#include "db/api/Capabilities.h"
#include "db/api/ConnectionConfig.h"
#include "support/TestSupport.h"

using namespace bazashi::db;

namespace {

ConnectionConfig validConfig() {
    ConnectionConfig config;
    config.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    config.name = QStringLiteral("local");
    config.host = QStringLiteral("127.0.0.1");
    config.port = 5432;
    config.database = QStringLiteral("bazashi_test");
    config.user = QStringLiteral("bazashi");
    return config;
}

/// The value libpq would receive for a keyword, by walking the arrays exactly
/// as libpq does.
QString valueFor(const ConnectionParameters& parameters, const char* keyword) {
    const char* const* keywords = parameters.keywords();
    const char* const* values = parameters.values();
    for (int i = 0; keywords[i] != nullptr; ++i) {
        if (qstrcmp(keywords[i], keyword) == 0) {
            return QString::fromUtf8(values[i]);
        }
    }
    return {};
}

bool hasKeyword(const ConnectionParameters& parameters, const char* keyword) {
    const char* const* keywords = parameters.keywords();
    for (int i = 0; keywords[i] != nullptr; ++i) {
        if (qstrcmp(keywords[i], keyword) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

class TestConnectionConfig : public QObject {
    Q_OBJECT

private slots:
    void theDocumentedTlsDefaultIsTheOneInTheCode();
    void validationRejectsIncompleteConfigurations();
    void aDatabaseNameCannotBeAConnectionString();
    void theConninfoCarriesTheSessionsTermsAndNoPassword();
    void aConninfoValueCannotIntroduceAKeyword();
    void displayTargetContainsNoCredential();
    void arraysAreNullTerminatedForLibpq();
    void coreParametersAreCarried();
    void thePasswordIsNeverOfferedInCleartext();
    void anUnreadableSslModeFailsClosed();
    void clientEncodingIsAlwaysUtf8();
    void readOnlyIsAppliedAtConnectTime();
    void readOnlyIsAbsentForWritableConnections();
    void emptyPasswordIsOmittedEntirely();
    void passwordIsPresentButNeverInADisplayString();
    void extraParametersCannotSmuggleCredentialsOrOverrideReadOnly();
    void movedParametersRemainUsable();
    void serverVersionRenderingHandlesBothSchemes();
    void compiledCapabilitiesMatchTheBuild();
    void onlySessionPropertiesRequireAReconnect();
    void onlyTuningParametersAreAccepted();
    void aRefusedParameterIsNamedNotDropped();
    void aRemoteHostDefaultsToRequiringTls();
    void loopbackIsRecognisedInEveryFormItComesIn();
};

void TestConnectionConfig::validationRejectsIncompleteConfigurations() {
    QVERIFY(validConfig().isValid());

    ConnectionConfig noHost = validConfig();
    noHost.host = QStringLiteral("   ");
    QVERIFY(!noHost.isValid());

    ConnectionConfig badPort = validConfig();
    badPort.port = 0;
    QVERIFY(!badPort.isValid());
    badPort.port = 70000;
    QVERIFY(!badPort.isValid());

    ConnectionConfig noDatabase = validConfig();
    noDatabase.database.clear();
    QVERIFY(!noDatabase.isValid());

    ConnectionConfig noUser = validConfig();
    noUser.user.clear();
    QVERIFY(!noUser.isValid());

    ConnectionConfig noTimeout = validConfig();
    noTimeout.connectTimeout = std::chrono::milliseconds::zero();
    QVERIFY(!noTimeout.isValid());
}

void TestConnectionConfig::aDatabaseNameCannotBeAConnectionString() {
    for (const QString& name : {QStringLiteral("host=elsewhere"),
                                QStringLiteral("orders sslmode=disable"),
                                QStringLiteral("postgresql://elsewhere/orders")}) {
        ConnectionConfig config = validConfig();
        config.database = name;
        QVERIFY2(!config.isValid(), qPrintable(name));
    }

    ConnectionConfig odd = validConfig();
    odd.database = QStringLiteral("o'brien: 2024/q1");
    QVERIFY2(odd.isValid(), qPrintable(odd.validationError()));
}

void TestConnectionConfig::theConninfoCarriesTheSessionsTermsAndNoPassword() {
    ConnectionConfig config = validConfig();
    config.sslMode = SslMode::VerifyFull;
    config.readOnly = true;

    // Compared against the arrays rather than a fixed list: a keyword added
    // for sessions has to reach the client tools too.
    const QString conninfo = ConnectionParameters::conninfo(config);
    const ConnectionParameters session = ConnectionParameters::build(config, QString());
    for (const QString& keyword : session.keywordList()) {
        const QString expected =
            QStringLiteral("%1='%2'").arg(keyword, valueFor(session, keyword.toUtf8().constData()));
        QVERIFY2(conninfo.contains(expected), qPrintable(conninfo));
    }
    QVERIFY2(!conninfo.contains(QStringLiteral("password=")), qPrintable(conninfo));
}

void TestConnectionConfig::aConninfoValueCannotIntroduceAKeyword() {
    ConnectionConfig config = validConfig();
    config.user = QStringLiteral("x' sslmode='disable");
    config.database = QStringLiteral("back\\slash");

    const QString conninfo = ConnectionParameters::conninfo(config);
    QVERIFY2(conninfo.contains(QStringLiteral("user='x\\' sslmode=\\'disable'")),
             qPrintable(conninfo));
    QVERIFY2(conninfo.contains(QStringLiteral("dbname='back\\\\slash'")), qPrintable(conninfo));
}

void TestConnectionConfig::displayTargetContainsNoCredential() {
    QCOMPARE(validConfig().displayTarget(), QStringLiteral("bazashi@127.0.0.1:5432/bazashi_test"));
}

void TestConnectionConfig::arraysAreNullTerminatedForLibpq() {
    // libpq walks the keyword array until it finds a null. A missing terminator
    // is a read past the end of our storage, in a library we do not control.
    const ConnectionParameters parameters =
        ConnectionParameters::build(validConfig(), QStringLiteral("secret"));

    const char* const* keywords = parameters.keywords();
    const char* const* values = parameters.values();

    int count = 0;
    while (keywords[count] != nullptr) {
        QVERIFY(values[count] != nullptr);
        ++count;
        QVERIFY2(count < 100, "keyword array is not null-terminated");
    }
    QVERIFY(count > 0);
    QCOMPARE(values[count], nullptr);
    QCOMPARE(count, parameters.keywordList().size());
}

void TestConnectionConfig::coreParametersAreCarried() {
    ConnectionConfig config = validConfig();
    config.sslMode = SslMode::VerifyFull;
    const ConnectionParameters parameters = ConnectionParameters::build(config, QString());

    QCOMPARE(valueFor(parameters, "host"), QStringLiteral("127.0.0.1"));
    QCOMPARE(valueFor(parameters, "port"), QStringLiteral("5432"));
    QCOMPARE(valueFor(parameters, "dbname"), QStringLiteral("bazashi_test"));
    QCOMPARE(valueFor(parameters, "user"), QStringLiteral("bazashi"));
    QCOMPARE(valueFor(parameters, "sslmode"), QStringLiteral("verify-full"));
}

void TestConnectionConfig::thePasswordIsNeverOfferedInCleartext() {
    const ConnectionParameters parameters = ConnectionParameters::build(validConfig(), QString());
    if (Capabilities::forCompiledLibpq().requireAuth) {
        QCOMPARE(valueFor(parameters, "require_auth"), QStringLiteral("!password"));
    } else {
        // An option libpq does not know fails the connection outright.
        QVERIFY(!hasKeyword(parameters, "require_auth"));
    }
    QVERIFY(!isTuningParameter(QStringLiteral("require_auth")));
}

void TestConnectionConfig::anUnreadableSslModeFailsClosed() {
    for (const SslMode mode : {SslMode::Disable,
                               SslMode::Allow,
                               SslMode::Prefer,
                               SslMode::Require,
                               SslMode::VerifyCa,
                               SslMode::VerifyFull}) {
        QCOMPARE(sslModeFromString(QString::fromLatin1(toLibpqValue(mode))), mode);
    }
    // A corrupt row, or a mode written by a later version.
    for (const QString& unknown :
         {QString(), QStringLiteral("verify"), QStringLiteral("verify-full ")}) {
        QCOMPARE(sslModeFromString(unknown), SslMode::Require);
    }
}

void TestConnectionConfig::clientEncodingIsAlwaysUtf8() {
    // The entire result pipeline treats cell bytes as UTF-8, and PostgreSQL
    // counts error positions in characters. Neither assumption survives a
    // different client encoding.
    const ConnectionParameters parameters = ConnectionParameters::build(validConfig(), QString());
    QCOMPARE(valueFor(parameters, "client_encoding"), QStringLiteral("UTF8"));
}

void TestConnectionConfig::readOnlyIsAppliedAtConnectTime() {
    // Applied as a connect parameter, not only after connect, so there is no
    // window in which a write could be issued on a connection the user marked
    // read-only.
    ConnectionConfig config = validConfig();
    config.readOnly = true;
    const ConnectionParameters parameters = ConnectionParameters::build(config, QString());

    QCOMPARE(valueFor(parameters, "options"),
             QStringLiteral("-c default_transaction_read_only=on"));
}

void TestConnectionConfig::readOnlyIsAbsentForWritableConnections() {
    const ConnectionParameters parameters = ConnectionParameters::build(validConfig(), QString());
    QVERIFY(!hasKeyword(parameters, "options"));
}

void TestConnectionConfig::emptyPasswordIsOmittedEntirely() {
    // Passing an empty string would break .pgpass, peer and trust
    // authentication, all of which are normal ways to reach a local database.
    const ConnectionParameters parameters = ConnectionParameters::build(validConfig(), QString());
    QVERIFY(!hasKeyword(parameters, "password"));
}

void TestConnectionConfig::passwordIsPresentButNeverInADisplayString() {
    const QString password = bazashi::test::uniqueTestPassword();
    const ConnectionParameters parameters = ConnectionParameters::build(validConfig(), password);

    QCOMPARE(valueFor(parameters, "password"), password);

    const QString rendered = parameters.toRedactedString();
    QVERIFY2(!rendered.contains(password), qPrintable(rendered));
    QVERIFY(rendered.contains(QStringLiteral("password=<redacted>")));
    // Everything else is still legible, or the redacted form would be useless
    // for diagnosing a connection problem.
    QVERIFY(rendered.contains(QStringLiteral("host=127.0.0.1")));
    QVERIFY(rendered.contains(QStringLiteral("dbname=bazashi_test")));
}

void TestConnectionConfig::extraParametersCannotSmuggleCredentialsOrOverrideReadOnly() {
    ConnectionConfig config = validConfig();
    config.readOnly = true;
    config.extraParameters.insert(QStringLiteral("password"), QStringLiteral("from-extras"));
    config.extraParameters.insert(QStringLiteral("options"), QStringLiteral("-c foo=bar"));
    config.extraParameters.insert(QStringLiteral("application_name"), QStringLiteral("bazashi"));

    const ConnectionParameters parameters = ConnectionParameters::build(config, QString());

    // A password in extraParameters would be persisted to the workspace file,
    // which is the exact thing ADR-0004 forbids.
    QVERIFY(!hasKeyword(parameters, "password"));
    // A second "options" would silently replace the read-only enforcement.
    QCOMPARE(valueFor(parameters, "options"),
             QStringLiteral("-c default_transaction_read_only=on"));
    // Harmless extras still pass through.
    QCOMPARE(valueFor(parameters, "application_name"), QStringLiteral("bazashi"));
}

void TestConnectionConfig::movedParametersRemainUsable() {
    // The pointer arrays index into the object's own storage, so a move has to
    // rebuild them. Handing libpq pointers into a moved-from vector would be a
    // use-after-free that only shows up under load.
    const QString password = bazashi::test::uniqueTestPassword();
    ConnectionParameters source = ConnectionParameters::build(validConfig(), password);
    const ConnectionParameters moved = std::move(source);

    QCOMPARE(valueFor(moved, "host"), QStringLiteral("127.0.0.1"));
    QCOMPARE(valueFor(moved, "password"), password);
    QVERIFY(!moved.toRedactedString().contains(password));
}

void TestConnectionConfig::serverVersionRenderingHandlesBothSchemes() {
    Capabilities modern;
    modern.serverVersionNum = 180006;
    QCOMPARE(modern.serverVersionString(), QStringLiteral("18.6"));

    Capabilities minimum;
    minimum.serverVersionNum = 130023;
    QCOMPARE(minimum.serverVersionString(), QStringLiteral("13.23"));

    // PostgreSQL changed its versioning scheme at 10; 90624 is 9.6.24, not 9.624.
    Capabilities legacy;
    legacy.serverVersionNum = 90624;
    QCOMPARE(legacy.serverVersionString(), QStringLiteral("9.6.24"));

    Capabilities unknown;
    QCOMPARE(unknown.serverVersionString(), QStringLiteral("unknown"));
}

void TestConnectionConfig::compiledCapabilitiesMatchTheBuild() {
    const Capabilities capabilities = Capabilities::forCompiledLibpq();
    QCOMPARE(capabilities.asyncCancel, BAZASHI_LIBPQ_ASYNC_CANCEL != 0);
    QCOMPARE(capabilities.chunkedRows, BAZASHI_LIBPQ_CHUNK_MODE != 0);
}

void TestConnectionConfig::onlySessionPropertiesRequireAReconnect() {
    // The point of this function is that editing a connection tells the truth:
    // renaming it takes effect at once, moving it to another host does not,
    // and the user is told which of the two they just did.
    ConnectionConfig base;
    base.id = QStringLiteral("id");
    base.name = QStringLiteral("Orders");
    base.host = QStringLiteral("db.internal");
    base.port = 5432;
    base.database = QStringLiteral("orders");
    base.user = QStringLiteral("reader");

    QVERIFY(!requiresReconnect(base, base));

    // Descriptions: adopted by the live session.
    ConnectionConfig renamed = base;
    renamed.name = QStringLiteral("Orders (EU)");
    QVERIFY(!requiresReconnect(base, renamed));

    ConnectionConfig recoloured = base;
    recoloured.environment = Environment::Production;
    QVERIFY(!requiresReconnect(base, recoloured));

    ConnectionConfig marked = base;
    marked.icon = QStringLiteral("shield");
    QVERIFY(!requiresReconnect(base, marked));

    // Session properties: the open session keeps what it was opened with.
    const auto changes = std::vector<std::function<void(ConnectionConfig&)>>{
        [](ConnectionConfig& c) { c.host = QStringLiteral("elsewhere"); },
        [](ConnectionConfig& c) { c.port = 6432; },
        [](ConnectionConfig& c) { c.database = QStringLiteral("other"); },
        [](ConnectionConfig& c) { c.user = QStringLiteral("writer"); },
        [](ConnectionConfig& c) { c.sslMode = SslMode::VerifyFull; },
        [](ConnectionConfig& c) { c.readOnly = true; },
        [](ConnectionConfig& c) { c.connectTimeout = std::chrono::milliseconds(1); },
        [](ConnectionConfig& c) {
            c.extraParameters.insert(QStringLiteral("application_name"), QStringLiteral("x"));
        },
    };
    for (const auto& change : changes) {
        ConnectionConfig edited = base;
        change(edited);
        QVERIFY(requiresReconnect(base, edited));
    }
}

void TestConnectionConfig::onlyTuningParametersAreAccepted() {
    // An allowlist, because a blocklist is a list of the redirections somebody
    // has thought of. Every keyword below turns a saved connection into
    // somewhere else, or into one that verifies nothing -- which is the shape
    // of the DSN-injection advisories other clients have had.
    for (const QString& dangerous : {QStringLiteral("hostaddr"),
                                     QStringLiteral("host"),
                                     QStringLiteral("port"),
                                     QStringLiteral("user"),
                                     QStringLiteral("dbname"),
                                     QStringLiteral("password"),
                                     QStringLiteral("passfile"),
                                     QStringLiteral("service"),
                                     QStringLiteral("servicefile"),
                                     QStringLiteral("sslmode"),
                                     QStringLiteral("sslrootcert"),
                                     QStringLiteral("sslcert"),
                                     QStringLiteral("sslkey"),
                                     QStringLiteral("sslpassword"),
                                     QStringLiteral("requiressl"),
                                     QStringLiteral("gssencmode"),
                                     QStringLiteral("channel_binding"),
                                     QStringLiteral("options"),
                                     QStringLiteral("client_encoding"),
                                     QStringLiteral("SSLMODE")}) {
        QVERIFY2(!isTuningParameter(dangerous), qPrintable(dangerous));
    }

    // And the ones that can only affect timing and labelling are allowed.
    for (const QString& harmless : {QStringLiteral("application_name"),
                                    QStringLiteral("keepalives_idle"),
                                    QStringLiteral("tcp_user_timeout"),
                                    QStringLiteral("target_session_attrs")}) {
        QVERIFY2(isTuningParameter(harmless), qPrintable(harmless));
    }
}

void TestConnectionConfig::aRefusedParameterIsNamedNotDropped() {
    ConnectionConfig config;
    config.host = QStringLiteral("db.internal");
    config.port = 5432;
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    config.sslMode = SslMode::VerifyFull;

    QVERIFY(config.validationError().isEmpty());

    // The one that matters most: sslmode=disable would silently downgrade a
    // connection the user set to verify-full.
    config.extraParameters.insert(QStringLiteral("sslmode"), QStringLiteral("disable"));
    const QString refusal = config.validationError();
    QVERIFY2(!refusal.isEmpty(), "a refused keyword must be reported, not dropped in silence");
    QVERIFY2(refusal.contains(QStringLiteral("sslmode")), qPrintable(refusal));

    // And it never reaches libpq even if the configuration is used anyway.
    const ConnectionParameters parameters = ConnectionParameters::build(config, QString());
    const QStringList keywords = parameters.keywordList();
    QCOMPARE(keywords.count(QStringLiteral("sslmode")), 1);

    config.extraParameters.clear();
    config.extraParameters.insert(QStringLiteral("application_name"), QStringLiteral("bazashi"));
    QVERIFY(config.validationError().isEmpty());
    QVERIFY(ConnectionParameters::build(config, QString())
                .keywordList()
                .contains(QStringLiteral("application_name")));
}

void TestConnectionConfig::aRemoteHostDefaultsToRequiringTls() {
    // libpq's `prefer` -- the historical default -- tries TLS and then
    // silently continues without it when the server declines. A downgrade
    // therefore needs no more than a server that says no, which is not a
    // default to arrive at by not choosing.
    QCOMPARE(defaultSslModeFor(QStringLiteral("db.internal")), SslMode::Require);
    QCOMPARE(defaultSslModeFor(QStringLiteral("10.0.0.9")), SslMode::Require);
    QCOMPARE(defaultSslModeFor(QStringLiteral("2001:db8::1")), SslMode::Require);

    // And not verify-full, which is stronger and needs a CA the user has to
    // configure. A default that fails for everyone teaches people to reach
    // for `disable`, which is worse than where they started.
    QVERIFY(defaultSslModeFor(QStringLiteral("db.internal")) != SslMode::VerifyFull);
}

void TestConnectionConfig::loopbackIsRecognisedInEveryFormItComesIn() {
    // Traffic that never reaches a network. Insisting on TLS here breaks a
    // working local setup for no gain, and that is how people learn to turn
    // the setting off everywhere.
    for (const QString& local : {QStringLiteral("127.0.0.1"),
                                 QStringLiteral("::1"),
                                 QStringLiteral("localhost"),
                                 QStringLiteral("LOCALHOST"),
                                 QStringLiteral("127.0.1.1"),
                                 QStringLiteral("/var/run/postgresql"),
                                 QString()}) {
        QVERIFY2(isLocalHost(local), qPrintable(local));
        QCOMPARE(defaultSslModeFor(local), SslMode::Prefer);
    }

    for (const QString& remote : {QStringLiteral("db.internal"),
                                  QStringLiteral("10.0.0.9"),
                                  QStringLiteral("192.168.1.4"),
                                  QStringLiteral("localhost.evil.example")}) {
        QVERIFY2(!isLocalHost(remote), qPrintable(remote));
    }
}

void TestConnectionConfig::theDocumentedTlsDefaultIsTheOneInTheCode() {
    // ADR-0004 said `prefer` long after the code stopped, and somebody deciding
    // whether to trust the default reads the document.
    QFile adr(QStringLiteral(BAZASHI_SOURCE_DIR "/docs/adr/0004-secrets-secret-service.md"));
    QVERIFY(adr.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(adr.readAll()).simplified();
    const auto nameFor = [](const char* host) {
        return QString::fromUtf8(toLibpqValue(defaultSslModeFor(QString::fromLatin1(host))));
    };
    const QString sentence =
        QStringLiteral("starts at `%1` for a server elsewhere and at `%2` on this machine")
            .arg(nameFor("db.example.com"), nameFor("127.0.0.1"));
    QVERIFY2(text.contains(sentence), qPrintable(sentence));
    QVERIFY(!text.contains(QStringLiteral("the default is libpq's")));
}

QTEST_GUILESS_MAIN(TestConnectionConfig)
#include "tst_connectionconfig.moc"
