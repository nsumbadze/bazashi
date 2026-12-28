// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>

#include "db/api/ConnectionConfig.h"

class QWidget;

namespace bazashi::ui {

/// Asks before running `statements` on `connection`, if app::SafetyPolicy says
/// any of them is worth asking about. True when there is nothing to ask, or
/// the user went ahead.
///
/// Everything that sends the user's writes comes through here: the console,
/// the grid's Apply and an import. A production connection that asks about a
/// typed UPDATE and says nothing about the same UPDATE made by editing a cell
/// is a promise kept in one place out of three.
///
/// One question for the whole list, asked before anything is sent: a prompt in
/// the middle would leave the statements before it run and the rest in the
/// air. It shows only the statements that need it.
[[nodiscard]] bool confirmStatements(QWidget* parent,
                                     const db::ConnectionConfig& connection,
                                     const QStringList& statements,
                                     bool confirmEveryWrite = false);

} // namespace bazashi::ui
