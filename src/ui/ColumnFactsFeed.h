// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "app/Connection.h"
#include "ui/ResultTableModel.h"

namespace bazashi::ui {

/// Keeps `model`'s header facts -- each column's type and keys -- in step with
/// what `connection` has learnt from the catalog.
///
/// Every result the model begins is looked up on the connection's metadata
/// session, after the rows have started and without holding them up; the
/// headers fill in when the answer lands. Another page of the same result is
/// answered from the connection's cache and asks the server nothing.
///
/// The link lives as long as the model; a connection deleted first simply
/// stops answering.
void followColumnFacts(ResultTableModel* model, app::Connection* connection);

} // namespace bazashi::ui
