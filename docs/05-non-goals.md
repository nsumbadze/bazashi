# Non-goals

These are not "later". These are things this project does not intend to become.

## Not an enterprise DBA suite

No replication topology management, no cluster monitoring, no backup scheduling, no
user/role administration UI, no performance dashboards. Those are a different product for
a different person. A developer who needs them has better tools.

## Not an AI-first database product

No natural-language-to-SQL box, no chat panel, no embedded assistant. If AI assistance
ever appears it will be an optional integration at the edge, never the interface.

## Not a browser application

No Electron, no Tauri, no embedded browser, no React. The application is native C++20 and
Qt Widgets. This is a hard constraint, not a current preference.

## Not a terminal UI

There are good TUI database clients. This is not one of them.

## Not a lowest-common-denominator abstraction

PostgreSQL defines the quality bar. Adding MySQL or MongoDB must never be achieved by
reducing PostgreSQL to whatever those engines have in common. Engine-specific power stays
reachable through capability discovery and feature interfaces.

## Not a plugin platform

No plugin system, no scripting API, no extension marketplace — at least until a second
adapter has proven what the extension points actually need to be. Speculative
extensibility is how tools acquire abstractions nobody needed.

## Not a clone

Not a GNOME app, not a KDE app, not DataGrip, not VS Code. It should feel natural on
Omarchy and Hyprland while remaining portable to any Linux desktop.

## Not a configuration project

Deep customization exists and does not dominate the interface. The default layout is
useful with no configuration at all. Shipping a tool that requires a weekend of setup to
be pleasant is a failure, however configurable it is.
