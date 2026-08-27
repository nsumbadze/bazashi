// SPDX-License-Identifier: GPL-3.0-or-later
#include "support/TestSupport.h"

#include <QCoreApplication>
#include <QDir>
#include <QRandomGenerator>

namespace bazashi::test {
namespace {

std::optional<QString> takeEnv(const char* name) {
    if (!qEnvironmentVariableIsSet(name)) {
        return std::nullopt;
    }
    return qEnvironmentVariable(name);
}

void restoreEnv(const char* name, const std::optional<QString>& value) {
    if (value.has_value()) {
        qputenv(name, value->toUtf8());
    } else {
        qunsetenv(name);
    }
}

} // namespace

IsolatedHome::IsolatedHome()
    : m_dir(std::make_unique<QTemporaryDir>()),
      m_previousConfigHome(takeEnv("XDG_CONFIG_HOME")),
      m_previousDataHome(takeEnv("XDG_DATA_HOME")) {
    if (!m_dir->isValid()) {
        return;
    }

    const QString root = m_dir->path();
    QDir().mkpath(root + QStringLiteral("/config"));
    QDir().mkpath(root + QStringLiteral("/data"));

    qputenv("XDG_CONFIG_HOME", (root + QStringLiteral("/config")).toUtf8());
    qputenv("XDG_DATA_HOME", (root + QStringLiteral("/data")).toUtf8());

    // Constructed before QCoreApplication in the test mains, so that nothing
    // has resolved a standard path from the developer's real environment before
    // the redirection is in place.
}

IsolatedHome::~IsolatedHome() {
    restoreEnv("XDG_CONFIG_HOME", m_previousConfigHome);
    restoreEnv("XDG_DATA_HOME", m_previousDataHome);
}

QString IsolatedHome::path() const {
    return m_dir ? m_dir->path() : QString();
}

bool IsolatedHome::isValid() const {
    return m_dir && m_dir->isValid();
}

QString postgresDsn() {
    return qEnvironmentVariable("BAZASHI_TEST_PG_DSN");
}

bool hasPostgres() {
    return !postgresDsn().isEmpty();
}

QString uniqueTestPassword() {
    // 128 bits of randomness, prefixed so a hit in a hexdump is unmistakably
    // ours rather than an unrelated blob of the right shape.
    auto* rng = QRandomGenerator::global();
    return QStringLiteral("bazashi-secret-%1%2")
        .arg(rng->generate64(), 16, 16, QLatin1Char('0'))
        .arg(rng->generate64(), 16, 16, QLatin1Char('0'));
}

} // namespace bazashi::test
