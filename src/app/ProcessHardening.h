// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace bazashi::app {

/// Two defaults of every Linux process that are wrong for one holding database
/// passwords and writing out result sets. Called first thing in main(), before
/// there is a file, a thread or a child process to miss it.
///
/// * New files are readable by their owner only. Each writer in this
///   application already sees to its own, but SQLite's journals and whatever
///   pg_dump creates are not written here. Child processes inherit it.
/// * No core dumps, and no other process of this user attaching to this one. A
///   crash would otherwise leave every password in memory in a file, and
///   systemd-coredump keeps those for weeks.
///
/// Best effort: a kernel that refuses is not a reason not to start.
void hardenProcess() noexcept;

} // namespace bazashi::app
