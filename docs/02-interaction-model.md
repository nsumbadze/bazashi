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
    CommandId          id;              // stable, e.g. "query.run"
    QString            title;           // "Run statement"
    QString            category;        // "Query"
    QKeySequence       defaultShortcut; // Ctrl+Return
    std::function<bool()> isEnabled;
    std::function<void()> invoke;
};
```

Menus, context menus, the command palette, and the eventual shortcut editor are all
generated from this one registry. That is what makes "every command is assignable to a
shortcut" true by construction instead of by promise.

`isEnabled()` is re-evaluated whenever the registry emits `contextChanged()`, which fires
when focus, the active connection, or execution state changes. Without that, actions go
stale and the menu lies about what is possible.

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
