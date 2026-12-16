// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/sql/ScriptCheck.h"

#include <QIODevice>

#include <algorithm>

namespace bazashi::core::sql {
namespace {

void account(ScriptCheck& check, const ScriptStatement& statement, bool countKinds) {
    ++check.statements;
    if (!countKinds) {
        return;
    }
    // A QString per statement only here, where the classifier needs one.
    const Classification classification = classify(QString::fromUtf8(statement.text));
    ++check.kinds.at(static_cast<std::size_t>(classification.kind));
    if (classification.unqualifiedWrite) {
        ++check.unqualifiedWrites;
    }
}

} // namespace

Error refusalError(const ScriptRefusal& refusal) {
    const QString line = QString::number(refusal.line);
    const QString what = QString::fromUtf8(refusal.what);
    QString message;
    QString next;
    switch (refusal.reason) {
    case ScriptRefusal::Reason::TransactionControl:
        message = QStringLiteral("Line %1: %2 would end the transaction the script runs in.")
                      .arg(line, what);
        next = QStringLiteral("Remove it. bazashi runs the whole file as one transaction and "
                              "commits or rolls back itself.");
        break;
    case ScriptRefusal::Reason::MetaCommand:
        message = QStringLiteral("Line %1: %2 is a psql command, not SQL.").arg(line, what);
        next = QStringLiteral("Remove it, or run the file with psql.");
        break;
    case ScriptRefusal::Reason::Unterminated:
        message = QStringLiteral("Line %1: %2 is never closed.").arg(line, what);
        next = QStringLiteral("Close it, or look for a stray quote above it.");
        break;
    case ScriptRefusal::Reason::StatementTooLarge:
        message = QStringLiteral("Line %1: a statement is larger than bazashi will send at once.")
                      .arg(line);
        next = QStringLiteral("This usually means a quote opened on that line and never closed.");
        break;
    case ScriptRefusal::Reason::NeedsOwnTransaction:
        message = QStringLiteral("Line %1: %2 cannot run inside a transaction.").arg(line, what);
        next = QStringLiteral("Run it on its own, outside the script.");
        break;
    case ScriptRefusal::Reason::NulByte:
        message = QStringLiteral("Line %1 contains a NUL byte.").arg(line);
        next = QStringLiteral("Remove it. PostgreSQL text cannot contain one, and the statement "
                              "would be cut off at it.");
        break;
    }
    return Error(ErrorKind::Input, message).withNextAction(next);
}

ScriptCheck checkScript(QIODevice& device,
                        const ScriptCheckOptions& options,
                        const std::function<void(qint64)>& progress,
                        const std::atomic<bool>* cancel) {
    ScriptCheck check;
    ScriptSplitter splitter(options.limits);
    // One buffer for the whole pass, rather than a fresh allocation per chunk.
    QByteArray buffer(std::max<qsizetype>(options.chunkBytes, 1), Qt::Uninitialized);

    const auto drain = [&] {
        while (std::optional<ScriptStatement> statement = splitter.next()) {
            account(check, *statement, options.countKinds);
        }
    };

    while (true) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            check.cancelled = true;
            return check;
        }
        const qint64 read = device.read(buffer.data(), buffer.size());
        if (read < 0) {
            check.readError = device.errorString();
            return check;
        }
        if (read == 0) {
            break;
        }
        check.bytes += read;
        splitter.feed(QByteArrayView(buffer.constData(), static_cast<qsizetype>(read)));
        drain();
        if (splitter.refusal()) {
            check.refusal = splitter.refusal();
            return check;
        }
        if (progress) {
            progress(check.bytes);
        }
    }

    splitter.finish();
    drain();
    check.refusal = splitter.refusal();
    return check;
}

} // namespace bazashi::core::sql
