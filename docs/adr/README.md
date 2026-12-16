# Architecture decision records

Short records of decisions that would otherwise be re-litigated. Each one states the
decision, why, and what it costs. A decision with no stated cost has not been thought
about hard enough.

| | | |
|---|---|---|
| [0001](0001-cpp20-qt6-widgets.md) | C++20 and Qt 6 Widgets | Accepted |
| [0002](0002-native-libpq.md) | Native libpq, not QtSql | Accepted |
| [0003](0003-sqlite-app-metadata.md) | SQLite C API for application metadata | Accepted |
| [0004](0004-secrets-secret-service.md) | Secrets in the Secret Service | Accepted |
| [0005](0005-capabilities-vs-features.md) | Capabilities vs. feature interfaces | Accepted |
| [0006](0006-immutable-result-chunks.md) | Immutable result chunks, GUI-thread accumulation | Accepted |
| [0007](0007-nonblocking-reactor.md) | A strictly non-blocking libpq reactor | Accepted |
| [0008](0008-readonly-and-production-safety.md) | Read-only: enforced, advisory, authoritative | Accepted |
| [0009](0009-extended-protocol.md) | Extended protocol, one statement per execution | Accepted, pending test confirmation |
| [0010](0010-statement-isolation.md) | Transaction state on a shared session | Accepted |
| [0011](0011-versioned-local-state.md) | Versioned workspace and settings | Accepted |
| [0012](0012-bounded-io-pool.md) | Bounded database I/O pool | Accepted |
| [0013](0013-no-di-no-plugins.md) | No DI framework, no plugin system | Accepted |
| [0014](0014-script-runs.md) | A script run gets a session of its own | Accepted, pending test confirmation |
