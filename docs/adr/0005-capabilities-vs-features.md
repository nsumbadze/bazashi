# 0005 — Capabilities versus feature interfaces

**Status:** Accepted

## Decision

Two separate mechanisms, with no overlap between them:

* **`Capabilities`** — a struct of scalar facts. `serverVersionNum`, `libpqVersionNum`,
  `chunkedRows`, `asyncCancel`, `maxIdentifierLength`, `supportsSchemas`.
* **Feature interfaces** — behavioural extensions. Each derives from `FeatureTag` and is
  **publicly** inherited by the adapter implementing it, discovered with:

```cpp
template <class T> requires std::derived_from<T, FeatureTag>
T* DatabaseAdapter::feature() noexcept { return dynamic_cast<T*>(this); }
```

## Why

The alternative — one universal `DatabaseInterface` covering every engine — forces
PostgreSQL down to whatever MySQL, SQLite, MongoDB and Redis have in common. That is
exactly the failure mode this product exists to avoid.

Splitting scalars from behaviour keeps each honest: a boolean that says "supports EXPLAIN"
is a fact, while "give me the EXPLAIN interface" is a capability *to do something*, and
conflating them produces flags nobody can act on.

**Public inheritance is load-bearing.** `dynamic_cast` to a non-public base is inaccessible
and returns null, so private inheritance would have silently made every feature invisible
at runtime — a bug that compiles cleanly and always returns "unsupported".

The `requires` clause stops `feature<T>()` from becoming a general-purpose downcast.

## Cost

`dynamic_cast` needs RTTI. Multiple inheritance of interfaces requires discipline about
what counts as a feature. Both are cheaper than a type-index service locator, which is
what the alternative designs turn into.
