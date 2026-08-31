# Interaction model

## Layout anatomy

```
┌──────────────────────────────────────────────────────────────────────┐
│ menu bar                                                             │
├────────────────┬─────────────────────────────────────────────────────┤
│                │ [ query 1 ] [ query 2 ] [ + ]         ← editor tabs  │
│  connections   ├─────────────────────────────────────────────────────┤
│   └ schemas    │                                                     │
│      └ tables  │   SQL editor                                        │
│                │                                                     │
│   (sidebar)    ├─────────────────────────────────────────────────────┤
│                │   result grid (virtualized)                         │
│                │                                                     │
├────────────────┴─────────────────────────────────────────────────────┤
│ status strip: queue 0 ms · exec 43 ms · total 51 ms · 1 204 rows     │
└──────────────────────────────────────────────────────────────────────┘
```

Sidebar and the editor/result split are resizable; both sizes are part of the restored
workspace. The default layout is useful with no configuration at all.

## Running a query — the exact rule

> **Run** (`Ctrl+Return`): if the selection is non-empty, run the selection.
> Otherwise run the statement under the cursor. **Exactly one statement per invocation.**

The statement boundary comes from a real SQL lexer that understands single and double
quotes, dollar-quoting (`$tag$…$tag$`), line comments, nested block comments and `E''`
escapes. PostgreSQL is the second line of defence: v0.1 sends statements through the
extended protocol, which rejects multi-statement text outright, so a lexer bug cannot
silently execute an extra statement.

## Cancelling — the exact rule

> **Cancel** (`Esc`): cancels the execution owned by the **active tab**.

A tab has at most one in-flight execution. Three cases, three behaviours:

| Tab state | `Esc` does |
|---|---|
| Running | Sends a real PostgreSQL cancel request; the query dies with `57014` |
| Queued behind another tab | Removes the request from the queue; **no** server cancel is sent — the server has never seen the statement |
| Idle | Falls through to the editor (clears selection, exits find, etc.) |

Cancelling is not the same as hiding a result. The session is not idle again until the
server has produced the terminal result and the connection has been fully drained.

## Timing, reported honestly

Three separate numbers, because one number would hide queueing behind what looks like
server time:

* **queue wait** — how long the request sat waiting for the connection's query session
* **execution** — send until the terminal result arrived
* **total elapsed** — what the user actually waited

## Commands

Every action is a registry entry:

```cpp
struct Command {
    QString            id;                  // stable, e.g. "query.run"
    QString            title;               // "Run statement"
    CommandCategory    category;            // Connection / Query / View
    QString            defaultShortcut;     // portable text: "Ctrl+Return"
    QStringList        alternateShortcuts;  // further keys reaching the same command
    std::function<bool()> isEnabled;
    std::function<void()> invoke;
};
```

Shortcuts are portable text rather than `QKeySequence` because the layer holding the
registry links no Qt GUI, and because the shortcut editor has to persist that exact form.
`alternateShortcuts` exists so one command can answer to several keys — `Ctrl+``,
`Ctrl+~` and `Ctrl+T` all open a query console — without two registry entries that drift
apart.

Menus, context menus, the command palette, and the eventual shortcut editor are all
generated from this one registry. That is what makes "every command is assignable to a
shortcut" true by construction instead of by promise.

`isEnabled()` is re-evaluated whenever the registry emits `contextChanged()`, which fires
when focus, the active connection, or execution state changes. Without that, actions go
stale and the menu lies about what is possible.

### The commands v0.1 ships

| Command | Keys | Enabled when |
|---|---|---|
| New connection… | `Ctrl+N` | always |
| Connection properties… | `Alt+Return` | a connection is selected in the sidebar, or a tab has one |
| Quit | `Ctrl+Q` | always |
| New query console | `` Ctrl+` ``, `Ctrl+~`, `Ctrl+T` | at least one connection is open |
| Next / Previous tab | `Ctrl+PgDown` / `Ctrl+PgUp` | more than one tab |
| Close tab | `Ctrl+W` | there is a tab |
| Run statement | `Ctrl+Return` | the tab has a connection and nothing running |
| Cancel | `Esc` | the tab is running something |
| Commit transaction | `Ctrl+Shift+Return` | the tab's connection is in a transaction |
| Roll back transaction | `Ctrl+Shift+Backspace` | the tab's connection is in a transaction |
| Command palette | `Ctrl+Shift+P` | always |

Right-clicking in the sidebar acts on the node clicked, not on whatever was selected
before. A relation offers "Open in a query console" with a bounded preview already
written; a connection offers a new console and its properties. The entries are the
registry's, so a context menu cannot offer a command the palette does not have.

Editing a connection distinguishes what a live session can adopt from what it cannot.
Name, environment and icon change immediately. Host, port, database, user, SSL mode,
read-only and the connect timeout belong to the session that is already open: they are
saved, and the dialog says the new settings apply on the next start rather than silently
reconnecting and discarding a running query.

### Connection icons

A connection can carry one of eight drawn glyphs — database, server, cloud, container,
flask, shield, star, bolt — shown in the sidebar and on its tabs. They are optional: not
choosing one gives the default, so no row is ever missing what its neighbours have. Every
glyph is tinted with the environment accent, so the icon reinforces production red rather
than competing with it. They are drawn from paths rather than shipped as image files:
eight shapes stay sharp at every size, follow the theme, and add no dependency.

### Transactions

A transaction belongs to the connection, so the status strip of **every** tab on it reads
`● IN TRANSACTION` — including tabs that ran nothing, which are nonetheless inside it. A
transaction that has failed says `● TRANSACTION FAILED` instead, in the error colour,
because PostgreSQL rejects everything but a rollback from there and offering Commit would
be a lie.

Quitting with an open transaction asks first and says what quitting does: dropping the
connection rolls it back.

## Production safety in the interface

`Environment` is a property of a connection, not a preference buried in settings:

| Environment | Treatment |
|---|---|
| Development | Neutral accent, no extra confirmation |
| Staging | Amber accent and sidebar badge |
| Production | Red accent, badge, and the environment name in the window title; destructive statements always confirm; read-only is on by default |

The rule is that a production connection is unmistakable *before* you type, not after
you press Run.

## Empty states and errors

Every user-facing error carries a suggested next action. "Connection refused" is a fact;
"Connection refused — is PostgreSQL listening on 127.0.0.1:5432? Check the port, or start
your Docker Compose stack" is help. This is a struct field, not a convention that decays.

## Keyboard and mouse

Vim-style navigation is optional and additive; it is never the only path to an action.
Every palette command is reachable from a menu, and a test enumerates the registry to
prove it. Keyboard support that degrades mouse support is a regression.
