// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/Redact.h"

#include <QRegularExpression>

namespace bazashi::core::sql {
namespace {

const QString& marker() {
    static const QString kMarker = QStringLiteral("'<redacted>'");
    return kMarker;
}

} // namespace

QString redactSecrets(QStringView statement) {
    QString text = statement.toString();

    // CREATE/ALTER ROLE ... PASSWORD 'x', and ENCRYPTED PASSWORD 'x'.
    static const QRegularExpression kPassword(
        QStringLiteral(R"((\bpassword\s+)('(?:[^']|'')*'|\$\w*\$.*?\$\w*\$))"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    text.replace(kPassword, QStringLiteral("\\1") + marker());

    // A connection URL with credentials in it. Only the password is removed:
    // the user and host are what make the line worth keeping at all.
    static const QRegularExpression kUrl(
        QStringLiteral(R"((\bpostgres(?:ql)?://[^\s:'"]+:)([^@\s'"]+)(@))"),
        QRegularExpression::CaseInsensitiveOption);
    text.replace(kUrl, QStringLiteral("\\1<redacted>\\3"));

    // dblink and postgres_fdw carry their credentials in an option list.
    static const QRegularExpression kOption(QStringLiteral(R"((\bpassword\s+)('[^']*'))"),
                                            QRegularExpression::CaseInsensitiveOption);
    text.replace(kOption, QStringLiteral("\\1") + marker());

    static const QRegularExpression kOptionEquals(
        QStringLiteral(R"((\bpassword\s*=\s*)('(?:[^']|'')*'|\S+))"),
        QRegularExpression::CaseInsensitiveOption);
    text.replace(kOptionEquals, QStringLiteral("\\1") + marker());

    return text;
}

} // namespace bazashi::core::sql
