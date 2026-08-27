// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QUrl>

#include "db/api/ConnectionConfig.h"

namespace bazashi::test {

/// Turns BAZASHI_TEST_PG_DSN into a ConnectionConfig.
///
/// The DSN is parsed rather than hardcoded so the same suite can be pointed at
/// PostgreSQL 13 and 18 -- and at CI's service container on a different port --
/// without recompiling.
[[nodiscard]] db::ConnectionConfig configFromDsn();

/// The password from the DSN, which is the only place an integration test is
/// allowed to get one.
[[nodiscard]] QString passwordFromDsn();

} // namespace bazashi::test
