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
