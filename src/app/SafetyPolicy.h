// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include "core/sql/Classifier.h"
#include "db/api/ConnectionConfig.h"

namespace bazashi::app {

/// What the interface should do before running a statement.
struct SafetyDecision {
    bool requiresConfirmation = false;

    /// The dialog's title, its explanation, and the label on the button that
    /// goes ahead. The button says what will happen -- "Delete every row", not
    /// "OK" -- because a dialog whose buttons are OK and Cancel is a dialog
    /// people dismiss without reading.
    QString title;
    QString message;
    QString confirmLabel;
};

/// Decides which statements are worth interrupting the user for.
///
/// The whole value of a confirmation is that it is rare. Prompting for every
/// write in development would teach people to dismiss the dialog without
/// reading it, and the one that mattered would go the same way as the rest --
/// so development prompts for nothing, and production prompts for anything
/// that is not a read.
///
/// This is advisory. It runs on `core::sql::classify`, which is a guess about
/// text; the authority on what a read-only connection may do is the server
/// (ADR-0008). A statement that gets past this is still refused there.
class SafetyPolicy {
public:
    /// `sql` is the statement about to run, exactly as it will be sent.
    ///
    /// `confirmEveryWrite` widens the net to ordinary writes everywhere, for
    /// people who keep a production connection open beside a development one.
    /// It is off by default; see the class comment for why.
    [[nodiscard]] static SafetyDecision evaluate(const db::ConnectionConfig& connection,
                                                 const QString& sql,
                                                 bool confirmEveryWrite = false);
};

} // namespace bazashi::app
