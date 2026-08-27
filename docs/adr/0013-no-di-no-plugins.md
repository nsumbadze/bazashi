# 0013 — No DI framework, no plugin system

**Status:** Accepted

## Decision

No dependency-injection framework. No service locator. No plugin system, scripting API or
extension points — until a second database adapter has demonstrated what those extension
points would actually need to be.

Ownership is explicit and RAII-based. Objects are constructed by whoever owns them and
passed by reference or `unique_ptr`.

## Why

A DI container in a project of this size replaces readable construction with runtime
registration, and turns a compile error into a startup failure. The dependency graph here is
shallow and known.

A plugin system before the second adapter would be designed against imagination. The whole
point of choosing SQLite as engine number two (Phase 5) is that it is maximally unlike
PostgreSQL and will therefore show honestly where the boundary is wrong. Abstractions
invented before that evidence exists tend to survive long after they stop fitting.

`feature<T>()` (ADR-0005) is the deliberate minimum: one templated `dynamic_cast`,
constrained by a concept. It is not a registry and is not intended to grow into one.

## Cost

Some wiring is written by hand in `main.cpp` and `MainWindow`. That is a readable place for
it to be.
