# 0001 — C++23 and Qt 6 Widgets

**Status:** Accepted

## Decision

The application is C++23 built with CMake, with Qt 6 Widgets as the shell. Not Electron,
not Tauri, not React, not an embedded browser, not QML.

## Why

A database client is a data-density tool. Its hard problems are a table view holding
hundreds of thousands of rows without stuttering, a tree that stays responsive while a
query runs, and a startup that is instant. Those are exactly the problems native toolkits
solved and browser stacks re-encounter.

Qt Widgets specifically, rather than QML: `QAbstractItemModel` and `QTableView` already
provide the virtualization this product depends on, widgets are the mature path for dense
desktop UI, and the result feels like an application rather than a page.

C++23 rather than C++20: `std::expected` makes fallible operations readable without
exceptions, and deducing `this` removes const/non-const accessor duplication.

## Cost

* A smaller contributor pool than a web stack.
* C++23 is restricted to what **GCC 13 and Clang 17** both implement, not to what the
  newest compiler offers. CI builds both minimums so this constraint is enforced rather
  than remembered.
* Qt Widgets styling is less flexible than CSS; the theme system generates QSS from a
  palette to compensate.
