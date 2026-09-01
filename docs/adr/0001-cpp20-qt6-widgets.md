# 0001 — C++20 and Qt 6 Widgets

**Status:** Accepted. Superseded in part: the standard was C++23 until the Clang 17
job proved that unbuildable. See *Revision* below.

## Decision

The application is C++20 built with CMake, with Qt 6 Widgets as the shell. Not Electron,
not Tauri, not React, not an embedded browser, not QML.

## Why

A database client is a data-density tool. Its hard problems are a table view holding
hundreds of thousands of rows without stuttering, a tree that stays responsive while a
query runs, and a startup that is instant. Those are exactly the problems native toolkits
solved and browser stacks re-encounter.

Qt Widgets specifically, rather than QML: `QAbstractItemModel` and `QTableView` already
provide the virtualization this product depends on, widgets are the mature path for dense
desktop UI, and the result feels like an application rather than a page.

The choice is measured rather than asserted. With one connection open and idle the
process is **68 MB resident** and the release binary is **2.0 MB**; the numbers and how
they are taken are in [07-performance-budgets](../07-performance-budgets.md), and
`ctest -L perf` re-takes them on every run.

## Revision: C++23 → C++20

The original decision was C++23, for `std::expected` and deducing `this`. It did not
survive contact with the supported minimum: in C++23 mode, Clang 17 with libstdc++ 14
fails inside `<utility>` on code GCC 13 compiles without complaint, and the Clang job is
part of what "supported" means.

Nothing in the codebase actually used a C++23 feature — `std::expected` was never
adopted, and `core::Error` carries failure instead — so the standard was lowered to C++20
rather than the support claim being quietly narrowed. A minimum that is declared but not
built is not a minimum.

## Cost

* A smaller contributor pool than a web stack.
* C++20 is further restricted to what **GCC 13 and Clang 17** both implement, not to what
  the newest compiler offers. CI builds both minimums so this constraint is enforced
  rather than remembered.
* Qt Widgets styling is less flexible than CSS; the theme system generates a stylesheet
  from a palette to compensate. That generation is filled by name rather than by
  `QString::arg` position, after positional placeholders silently shifted every colour
  after a number that had stopped being used.
