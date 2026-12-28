# Interaction model

## Layout anatomy

```
┌──────────────────────────────────────────────────────────────────────┐
│ active connection · target · environment                 Commands    │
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
> Otherwise run the statement under the cursor. **Exactly one statement per execution.**
> A selection of several statements runs each in turn, as its own execution;
> **Run all statements** (`Ctrl+Alt+Return`) does the same for the whole editor.

The statement boundary comes from a real SQL lexer that understands single and double
quotes, dollar-quoting (`$tag$…$tag$`), line comments, nested block comments and `E''`
escapes. PostgreSQL is the second line of defence: v0.1 sends statements through the
extended protocol, which rejects multi-statement text outright, so a lexer bug cannot
silently execute an extra statement.

### A page at a time

A plain read — a statement that starts with SELECT, WITH, VALUES or TABLE, writes nothing
at any depth, and has no LIMIT, OFFSET, FETCH, FOR or INTO of its own — is sent with
`LIMIT 500` appended on a line of its own, as DataGrip does, so a large table arrives as
a page instead of a memory error. Above the result, the browse tab's pager says which rows
are on show ("Rows 1–500"), offers 500, 1,000, 5,000 or all rows
a page, and moves to the next and previous page. Another page runs the statement again
with a new LIMIT and OFFSET; that is safe only because the statement is a read. The editor
and the history keep the statement as written. The same row carries **Export…**, so it is
there for any result with columns, paged or not; a result that is not paged shows the
button without the page controls.

The page is a LIMIT rather than a cap on the rows received for a reason: a cap stops a
statement by cancelling it, and cancelling a statement inside an open transaction aborts
the transaction. With a LIMIT the server stops by itself. Anything that is not a plain read
runs exactly as written, and is subject to the limits under "Large results".

### Several statements

The lexer splits a selection of several statements, and the tab sends them one after
another, each exactly as if Run had been pressed on it: one statement per execution, every
read-only safeguard, each recorded in the history. The next is sent only when the one
before it has finished. There is no transaction around them and no continue-on-error:
**the first failure stops the run**, the status bar names the statement ("Statement 2 of
3, on line 5. 1 statement after it was not sent."), and the error is marked on it in the
editor. Esc cancels the statement in flight and sends nothing after it.

Before anything is sent, every statement is checked against the safety policy, and if any
needs confirming the tab asks **once**, listing only those; Cancel sends nothing. A run of
SELECTs on a development connection asks nothing, as each would alone.

Each statement that returns rows gets a result tab named for what it reads, after the
statement's number in the run: "2 · changes". The name is the relation in the top-level
`FROM`, without its schema or quotes; a join or a comma list reads "changes + activity_run",
or "changes + 2 more" past two. A function in `FROM` gives its name (`generate_series`), a
subquery gives the name of its own `FROM`, a `WITH` gives the `FROM` of the statement after
it even when that names a CTE, and `INSERT`, `UPDATE`, `DELETE` and `MERGE` give their
target. A statement that reads no relation (`SELECT 1`, `VALUES`, `SHOW`) is named by its
opening words, cut at about 24 characters; no name is longer than 40. The number keeps two
queries of one table apart, and the tooltip gives the line the statement starts on and then
the statement. The name comes from the same lexer as the split, so a `FROM` in a string, a
comment or a subquery among the columns does not count, but it is a label rather than a
parse, and an unusual statement can get a plain one. Statements without rows get no tab and
are counted in the final status ("3 statements · 2 results"). The first 20 results keep their rows. Everything that works on
"the result" — Export result…, copying, the status strip — works on the tab in front, and
**Export all results…** writes every tab, one file each, named after the file or
`console`. An **Export all…** button joins **Export…** above the results, greyed out until
the run has finished. A run of one statement looks exactly as it always did, with no tabs.

EXPLAIN still takes one statement, and a selection of several says so rather than
reaching the server, whose refusal reads "[42601] cannot insert multiple commands into a
prepared statement".

## Cancelling — the exact rule

> **Cancel** (`Esc`): cancels the execution owned by the **active tab**.

A tab has at most one in-flight execution. Three cases, three behaviours:

| Tab state | `Esc` does |
|---|---|
| Running | Sends a real PostgreSQL cancel request; the query dies with `57014` |
| Queued behind another tab | Removes the request from the queue; **no** server cancel is sent — the server has never seen the statement |
| Idle | Falls through to the editor (clears selection, exits find, etc.) |

Cancelling is not the same as hiding a result. The session is not idle again until the
server has produced the terminal result, the connection has been fully drained, and
cancel dispatch has finished. Waiting for both channels prevents a late cancel from
affecting the next statement.

## Timing, reported honestly

Three separate numbers, because one number would hide queueing behind what looks like
server time:

* **queue wait** — how long the request sat waiting for the connection's query session
* **execution** — send until the terminal result arrived
* **total elapsed** — what the user actually waited

## Chrome

There is no menu bar. What it provided — a list of verbs — the command palette already
enumerates, searches and keeps in step with enablement; what it cost was a row of pixels
at the top of every window. In its place is one thin header strip carrying the thing a
menu bar never told you: **which connection the front tab is using**, its target, its
environment badge when that is staging or production, and a clickable Commands button
showing the palette's real binding.

Discoverability is not traded away to do it. Every command is still a `QAction` owned by
the window, so its shortcut is live; every command is still a palette row; and
`tests/gui/tst_commandpalette.cpp` fails if any command loses either. The header's glyph
buttons invoke registry commands by id, so a button cannot do something the palette has
never heard of.

## Typography

Hybrid, and resolved against the installed font list rather than named and hoped for.

* **Monospace** — SQL, identifiers, cell values, column headers, the header's target
  string. Alignment carries meaning in a grid, and a proportional face hides the
  difference between `l` and `1` in an identifier. The Nerd Font fontconfig resolves
  `monospace` to comes first, because that is the user's Omarchy font choice; then any
  installed Nerd Font; then JetBrainsMono Nerd Font, Omarchy's default, which is bundled
  so that a desktop without it still gets the same face and the same icons.
* **Proportional** — labels, buttons, dialog prose, tab titles. Prose set in a monospace
  face is slower to read, and this is a desktop application rather than a terminal.

Nerd Font glyphs mark node kinds in the sidebar — schema, table, view, foreign table,
primary key — but **only when the resolved family actually has them**, checked rather than
assumed. A glyph drawn in a font without it is a box, which is worse than no icon.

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

Window shortcuts, context actions and the command palette use this one registry.
That is what makes "every command is assignable to a
shortcut" true by construction instead of by promise.

`isEnabled()` is re-evaluated whenever the registry emits `contextChanged()`, which fires
when focus, the active connection, or execution state changes. Without that, actions go
stale and the interface lies about what is possible.

### The commands v0.1 ships

| Command | Keys | Enabled when |
|---|---|---|
| New connection… | `Ctrl+N` | always |
| Connection properties… | `Alt+Return` | a connection is selected in the sidebar, or a tab has one |
| Quit | `Ctrl+Q` | always |
| New query console | `` Ctrl+` ``, `Ctrl+~`, `Ctrl+T` | at least one connection is open |
| Next / Previous tab | `Ctrl+PgDown` / `Ctrl+PgUp` | more than one tab |
| Close tab | `Ctrl+W` | there is a tab |
| Open SQL file… | `Ctrl+O` | always |
| Save SQL file / Save SQL file as… | `Ctrl+S` / `Ctrl+Shift+S` | a query console is in front |
| Run statement | `Ctrl+Return` | the tab has a connection and nothing running |
| Run all statements | `Ctrl+Alt+Return` | the tab has a connection and nothing running |
| Cancel | `Esc` | the tab is running something |
| Commit transaction | `Ctrl+Shift+Return` | the tab's connection is in a transaction |
| Roll back transaction | `Ctrl+Shift+Backspace` | the tab's connection is in a transaction |
| Browse data | `Ctrl+B` | a table is selected in the sidebar |
| Table structure… | `Ctrl+Shift+I` | a table is selected in the sidebar |
| Copy DDL | | a table is selected in the sidebar |
| Export result… | `Ctrl+Shift+E`, `Ctrl+E` | the grid in front holds a result: a console's, a browse tab's or a SQL file run's |
| Export all results… | `Ctrl+Alt+E` | a SQL file run holding a result, or a console whose run of several statements has finished with one, is in front |
| Preferences… | `Ctrl+,` | always |
| Command palette | `Ctrl+Shift+P` | always |

Right-clicking in the sidebar acts on the node clicked, not on whatever was selected
before. A relation offers its structure and a CSV import; browsing it is a double click
(or `Ctrl+B`), and exporting acts on the grid in front, not on the table clicked. A
connection offers a new console and its properties. The entries are the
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

### Several databases on one server

A PostgreSQL server hosts many databases and a connection reaches exactly one — the
protocol has no way to switch. **Open another database…** on a connection lists what the
server has and opens each choice as a connection of its own, inheriting the server's
environment, read-only flag and icon. Forgetting those would be how a production database
ends up looking like a development one.

Databases that refuse connections are not listed: offering one can only fail. Templates
are hidden by default for the same reason they are hidden in `\l` — they are not places
you work.

### Passwords

Where a password is kept is per connection, because the right answer differs by machine:

| | |
|---|---|
| In the system keyring | survives a restart. The default, because it is what makes a saved connection reopen. |
| Until bazashi quits | memory only, written nowhere. |
| Never — ask every time | prompted at connect. |

Choosing a weaker option **clears** what was already stored: "stop keeping this" has to
mean it. The password field itself uses no echo rather than dots — a row of dots is a live
readout of the password's length — with a reveal action for checking what you typed.

### Browsing without SQL

Double-clicking a table opens a browse tab. Its state is a `db::TableQuery` — schema,
relation, filters, sort, limit, offset — not a string of SQL. That is the point: clicking a
column header changes one field and re-runs, where generated `ORDER BY` text pasted into an
editor would have to be found and edited by hand, and lost the moment a filter changed.

A browse tab opens on a page of 500 rows, or whatever *Rows per page* says, and its rows
box offers 500, 1,000, 5,000 and more up to the table's size, then all of it. Nothing
smaller is offered anywhere, the console included: a page under 500 rows is more paging
for no saving worth having. On a table of fewer than 500 rows the one choice is "All",
which is still a 500-row page.

Clicking a header sorts **on the server**, because the view holds one page: sorting the
rows in front of the user would order that page and silently claim to have ordered the
table. A second click reverses it; a third clears it, so there is a way back to the
server's own order. Adding a filter returns to the first page — staying on page four of a
result that no longer has four pages shows an empty grid and reads as "nothing matched".

Two statements go out per refresh: the page on the query session, and the row count on the
metadata session, so a slow `count(*)` does not hold up the rows. The count follows the
filters, because a total that belongs to a different filter is a footer telling the user
the wrong thing about where they are.

Filter values are **bound**, never escaped into the SQL, and `%` and `_` in a search term
are escaped so they mean themselves rather than becoming wildcards nobody asked for.

In the query console, Ctrl+C / Ctrl+V copy and paste SQL; Super+C / Super+V
work too. Pasting replaces the selected text and is one undoable edit. In a
result grid, Ctrl+C or Super+C copies all selected cells in display order as
tab-separated text, without column headers. NULL copies as an empty field.
Right-click keeps a selection when the clicked cell belongs to it, and puts
copying that selection first. The menu distinguishes whole rows from selected
cells and offers **Copy with column headers** separately. **Copy current cell**
copies only the cell under the pointer. Browse results also offer **Copy as
INSERT** when each selected row contains the same selected columns. Exporting
a loaded page exports the page, not only the selection.

**Export result…** writes the result in front in one of the formats under "Exporting a
result" below, through `QSaveFile` and readable by its owner only. The dialog says, before
a file is chosen, how many rows will be written and anything that makes them fewer than
the result: a result that did not finish, unsaved edits, or a SQL file run that kept only
the first rows. A browse tab can also read the whole table again. The results of a SQL
file run can be exported one at a time or all at once; see "Running a SQL file".

Right-clicking a cell offers to filter that column to that value, to copy it, and — when
the column carries a **single-column** foreign key — to open the referenced row. A NULL
references nothing, so the jump is not offered for one. A composite key is not offered
either: following one column of a two-column key matches on half a key, which is a
different row, and no row is better than the wrong one.

### Table structure and its DDL

**Table structure…** (`Ctrl+Shift+I`, or Structure on a table's right-click menu) shows
what a relation is made of: its columns, its indexes and its constraints, each index and
constraint in the server's own words from `pg_get_indexdef` and `pg_get_constraintdef`.

**Copy DDL** — a button in that view, a palette command, and an entry next to Structure on
the right-click menu — puts the relation's `CREATE` script on the clipboard and says
*Copied DDL for schema.table* in the view, or in the status bar when run from the palette
or the menu. The script is built from the catalog by PostgreSQL's own functions, never by
reassembling definitions here:

* `CREATE TABLE` with each column's type (`format_type`), a `COLLATE` that differs from the
  type's own, `DEFAULT` (`pg_get_expr`), `NOT NULL`, identity and generated columns;
* the table's constraints — primary key, unique, check, foreign key, exclusion — from
  `pg_get_constraintdef`, then `PARTITION BY` for a partitioned table and `INHERITS` for a
  child;
* a `CREATE INDEX` for every index no constraint already creates (`pg_get_indexdef`);
* `COMMENT ON TABLE` and `COMMENT ON COLUMN` where set.

Identifiers are quoted by the server's `quote_ident`, so only where they need it. A view or
a materialized view copies as `CREATE VIEW … AS` with `pg_get_viewdef`. A foreign table is
not covered — its server and options are a different statement — so the button stays
disabled and says why, rather than copying a `CREATE TABLE` that would replay as an empty
local table. The definition is read in one statement, so the script describes one snapshot
of the catalog; a read that fails shows the error, never part of a script.

### What a result header says

Every result grid — a console's, a browse tab's, a SQL file run's — names each column and,
once the catalog has answered, says what it is: a key mark before the name when the column
is part of a key of the table it came from, and the type after the name, smaller and
dimmer, on the same line. A primary key is a key with a solid bow, a foreign key a key with
an open one, a unique column a diamond — painted shapes, so no font has to have them. A
column in more than one shows the first of those, and its tooltip names them all:
`bigint · primary key`, `integer · foreign key → app.customer(id)`, `text · unique`, or only
the type. A computed column has a type and no mark, because it belongs to no table.

The type is the server's own `format_type`, never a table of OIDs kept here, so domains,
enums and extension types read as they do in `psql`. The keys are `pg_constraint`'s
primary, foreign and unique constraints for every table in the result, in one query; the
types are one more. Both go to the metadata session after the rows have started, so they
never delay a row, and the connection remembers the answers by table and by type: another
page of the same result, running it again, or another query over the same tables asks
nothing. Each result of a run of several statements gets its own headers. A browse tab
already loads its table's columns and foreign keys, and builds its headers from those;
another page asks for the page and its count and nothing else. A lookup the role is not allowed to
make leaves the headers as plain names and says nothing — a header without a type is what
there was before, not an error.

Fitting a column counts the mark and the type as part of its header, within the same
600 px cap; a column fitted before the answer arrived widens to show them, unless it has
been dragged since. The type is the header's alone: copying with column headers and every
export still write just the column's name.

### Exporting a result

**Export result…** (`Ctrl+Shift+E`, the **Export…** button above the result, or the
command palette; a result grid's right-click menu does not offer it) writes the
loaded rows — or, from a browse tab, the whole table read again with the tab's filters and
sort — as CSV, JSON, SQL INSERT statements, or **Pretty**: a bordered text table for
reading, and for pasting into a chat or a ticket.

```
+----+----------+-----------------+
| id | bc_id    | league_name     |
+----+----------+-----------------+
|  1 | 24008102 | Brazil. Serie A |
|  2 |   <null> | ქართული ლიგა    |
+----+----------+-----------------+
```

Numeric columns are right-aligned and everything else left-aligned; the header is always
written. Widths are counted in terminal columns rather than UTF-16 units: Georgian and
accented Latin take one column a letter, CJK, fullwidth forms and emoji two, combining
marks none, so the borders line up in a terminal or a code block and not only for ASCII.
A line break, carriage return or tab inside a value is written as `\n`, `\r` or `\t`, and
other control and bidirectional-override characters as `\uXXXX`, so one row is one line.
The file ends in `.txt`.

Pretty is the one format not meant to be read back. NULL is written `<null>`, which is
also what the text `<null>` looks like, and an escaped tab looks like a value that
contained a backslash and a `t`. CSV, JSON and SQL keep NULL and the empty string apart.

Pretty cannot stream either: a column is as wide as its widest value, so nothing is
written until every row has been seen. It holds the rows the grid already has without
copying them, and stops at **100,000 rows** with an error that says to use CSV. When the
row count the dialog knows — the loaded rows, or the browse tab's total for the whole
table — is over that, the dialog says so before a file is chosen and does not offer
Export. A whole-table Pretty read also keeps the ordinary 128 MiB per-result limit, so a
table of very wide rows can stop sooner, with the same advice.

Every format is written through a temporary file created readable by its owner only,
which replaces the destination only when the export is complete.

The **Export…** buttons sit at the right end of the row above the result: the console's
pager row, the browse tab's header beside its paging, and the corner of a SQL file run's
result tabs. **Export all…** sits beside it after a console run of several statements and
in a SQL file run. Each button asks the window for the same command as the palette and the
shortcut, and is greyed out exactly when that command is: no result with columns in front,
or, for Export all, a console run that is still going. Its tooltip names the shortcut.

**Copy**, beside Export in the same dialog, puts on the clipboard exactly what Export
would write — the same format, CSV separator and header, SQL table and columns — and
closes the dialog. It is the same exporter writing into memory rather than a second
formatter, so a pasted copy and a file written with the same choices are the same text,
and Pretty's 100,000-row ceiling applies to it as it does to a file. Copy needs no file
name, so an empty path greys out Export but not Copy. It takes the loaded rows only: with
a browse tab's whole-table choice selected it is greyed out, and the dialog says "Copy
takes the loaded rows; export the whole table to a file." Export stays the default
button, so Enter still writes a file. The status bar reads "Copied 3 rows to the
clipboard".

From **Export all results…**, Copy puts every result on the clipboard, in the order the
files would be written, each under the name its file would get without the extension.
CSV and Pretty put a `-- migrate-line-12` line before each result and a blank line
between them:

```
-- migrate-line-12
id,name
1,one

-- migrate-line-14
id
7
```

JSON is one object instead, keyed by those names, each value that result's array, so
what is pasted is still JSON: `{"migrate-line-12": [...], "migrate-line-14": [...]}`.
If any result cannot be copied — a Pretty result over the ceiling — nothing is copied and
the message names its line. The status bar reads "Copied 2 results (2 rows) to the
clipboard".

### Editing rows

Queued, not immediate. Edits accumulate as a change set and are applied together, because
a grid that writes on every keystroke is a grid that writes a half-typed value.

Two rules make it safe to offer at all:

* **Every UPDATE and DELETE is qualified by a primary key.** A relation without one cannot
  be edited here — an edit matched on the displayed values would rewrite every row that
  happened to look the same, and outside a transaction there is no undo. The refusal names
  the query console as the way to do it deliberately.
* **Every statement must affect exactly one row.** Zero means the row moved underneath the
  user between reading it and writing it; more than one means the identity was not unique
  after all, and the other rows were never on screen. Either rolls the **whole set** back
  rather than committing part of it.

The set runs in one transaction of its own, and is refused outright while the user has a
transaction of their own open — committing theirs as a side effect of saving a cell is not
something a client gets to do. NULL and the empty string stay distinct throughout.

### Transactions

A transaction belongs to the connection, so the status strip of **every** tab on it reads
`● IN TRANSACTION` — including tabs that ran nothing, which are nonetheless inside it. A
transaction that has failed says `● TRANSACTION FAILED` instead, in the error colour,
because PostgreSQL rejects everything but a rollback from there and offering Commit would
be a lie.

Quitting with an open transaction asks first and says what quitting does: dropping the
connection rolls it back.

### Preferences

Short on purpose. Every preference is a decision the product declined to make, so each one
has to earn its place by being something reasonable people genuinely disagree about — not
by being easier than choosing.

| | |
|---|---|
| Theme | follow the system theme (default), always dark, always light. The hint names the file actually in use, so the choice is not an abstraction. |
| Interface size | *Automatic* means the resolved typography; a point size overrides it. |
| Rows per page | how many rows a browsed table fetches at a time: 500 by default, and never fewer. A workspace that holds a smaller value from an older release reads it as 500. |
| Confirm every write | widens confirmations to ordinary writes everywhere. Off by default: a prompt people see constantly is one they stop reading. |
| Reopen tabs on launch | on by default. |
| Remember SQL editor contents | on by default, independently of reopening. Turning it off clears saved editor entries and prevents future automatic editor saves. |
| Record query history | independently controls history, which is redacted before storage on a best-effort basis. |

For SQL that must not be saved automatically, disable both remembered editor contents
and history. Clearing history also empties SQLite's write-ahead log and deletes the
backups taken before a migration; a workspace moved aside as damaged and files the user
explicitly saved are left alone.

Changes apply as they are made rather than on an OK button. Close is the only button,
because there is nothing to cancel.

### Large results

Query results stop at one million rows or 128 MiB of owned chunk storage per execution.
Open results and chunks awaiting GUI delivery share a 256 MiB budget. Rows already
delivered remain visible with an incomplete-result error and a suggested next action.
Close result tabs, narrow the query, or use whole-table export, which releases chunks
as it writes — except as Pretty, which holds them and has a row cap of its own. Export still obeys the shared live-memory limit and refuses to publish an
incomplete output. None of these limits promises that a write with `RETURNING` was
rolled back; transaction status still comes from PostgreSQL.

### Running a SQL file

A file runs as **one transaction that bazashi owns**: it sends `BEGIN`, then every
statement, then `ROLLBACK` for a dry run (the default) or `COMMIT` when every statement
succeeded and Commit was chosen. The run stops at the first error; there is no
continue-on-error. It runs on a session of its own, so the connection's tabs stay usable
meanwhile (ADR-0014).

"Run SQL file…" (palette) opens the file in a tab of its own and checks it at once. The
primary button is **Run as check**; **Commit** is beside it, and on a production
connection it asks once, listing what the file contains by kind and how many `UPDATE` or
`DELETE` statements have no `WHERE`. A check asks nothing: it saves nothing. Esc cancels a
run, and closing a running tab asks first, because it rolls the run back. **Save log**
writes the outcome, the failing statement and the collapsed log owner-only, through
`QSaveFile`: a log quotes statements, values and all.

The file is checked before anything is sent. A transaction-control statement, a psql
backslash command, a statement that cannot run in a transaction (`VACUUM`,
`CREATE INDEX CONCURRENTLY`, …), an unterminated quote or a NUL byte refuses the file and
names the line. A file that changes between the check and the run is refused too.

A run ends in exactly one of these, and the interface says which in these terms:

| Outcome | Meaning |
|---|---|
| Checked, nothing saved | Every statement ran; the dry run rolled back |
| Committed | Every statement ran and `COMMIT` was acknowledged |
| Failed, nothing saved | A statement or `COMMIT` failed; the line and the statement are shown |
| Cancelled, nothing saved | Stopped on request and rolled back |
| Unknown | The connection went after `COMMIT` was sent; check the server |
| Ended partway | The transaction ended inside the file; later statements may be saved |

A read-only connection only checks: its writes would fail with 25006. Progress reads
"sent 120k · done 118k" and the log collapses repeats ("INSERT ×4,210 · 84,944 rows").
A `SELECT` inside the file keeps its first 1,000 rows, and only the newest 20 results.

Each kept result is a grid, in a tab named the way a console names its results: the
statement's number in the file and what it reads, "4 · changes". The run keeps the first
2 KB of each kept statement for this, not the statement, so a `WITH` whose final `SELECT`
starts beyond that is named by its opening words. The tooltip gives the line and the
statement number, says when only the first rows were kept, and quotes the statement.
**Export result…** (`Ctrl+Shift+E`, or **Export…** in the corner of the
result tabs) writes the one in front, as it does for a console result: there is no table behind it, so there is no whole-table option, and
SQL INSERT statements need a table name typed in. The suggested name is the file's name
and the line, `migrate-line-12.csv`, and if the run kept only the first rows of that
result the dialog says so.

**Export all results…** (`Ctrl+Alt+E`, or **Export all…**
beside **Export…**) writes every kept result at once, one file each, into a folder:
`migrate-line-12.csv`, and `migrate-line-12-statement-3.csv` when two results start on
the same line. The formats
and CSV options are the single export's; SQL INSERT is left out, because one table name
cannot fit every result. Before the folder is chosen the dialog says how many results
will be written, how many the run cut to their first rows, and how many more the run
finished and did not keep -- the run counts those, so the number is not a guess. If any
of the files already exists it asks once, naming how many would be replaced; No writes
nothing. Each file goes through the same owner-only `QSaveFile` path as any export. A
failure stops at that result and says which line and statement it was and why; the files
already written stay, and the message says how many. The status bar reads "Wrote 3
results (1,204 rows) to ~/exports".

What the server says along the way -- `RAISE NOTICE`, the "does not exist, skipping" of
`DROP … IF EXISTS`, warnings -- appears under the log once there is any, each distinct
message once with its count and the lines that raised it
("2–9,001 · NOTICE ×4,210 · table "t" does not exist, skipping"). Warnings are bold and
counted in the final status ("Checked, nothing saved · 1,200 statements · 2 s ·
3 warnings"), because a run that passed with warnings is different news from one that
passed clean. The first 1,000 different messages are kept and the rest only counted; a
notice raised at `COMMIT` has no line to name. Notices are part of the saved log. Outside
a script run, notices are handled as they were before.

A run that stops moving is usually waiting for somebody else's lock. When no statement
has been answered for a second while some are in flight, the panel asks the server --
on the connection's catalog session, since the stuck one cannot answer -- which sessions
the run's backend is waiting for, and says so under the status: "Waiting on pid 4821
(alice, idle in transaction for 3 min): UPDATE accounts SET …". It asks again every half
second while the run is stalled, and the line goes as soon as a statement is answered.
The query is shown only when the server lets this user see it. Nothing is cancelled or
terminated on anyone's behalf: the pid is what to ask about, or what to pass to
`pg_cancel_backend` if that is the right call.

### Opening and saving SQL files

"Open SQL file…" opens a file in a query console on the connection a new console would
use; opening a file that is already open brings its tab to the front. The tab is labelled
with the file name and marked `•` while it has unsaved changes. Save writes through
`QSaveFile`, so a failed write leaves the previous file intact; an existing file keeps its
permissions, and a new one is created owner-only. A file is saved the way it was laid
out: CRLF line endings and a UTF-8 byte-order mark survive, so a one-word edit is a
one-word diff. A file that is not UTF-8 is refused by name rather than opened with
replacement characters that a save would then write back.

Closing a file with unsaved changes asks Save, Discard or Cancel. A saved file tab is
remembered by its path, not its text: on the next start it is read again from disk, and a
file that has gone is named in the status bar rather than reopened empty. Unsaved edits
are remembered like any console's text, under the same preference; with that preference
off, quitting with unsaved files asks first.

Past 2 MiB a file opens in **large-file mode**: no highlighting and no completion, which
re-scan the text as it changes, and a banner saying so with **Run as script…**, which
hands the file on disk to Run SQL file. It is disabled while there are unsaved edits,
because the script would run what is saved, not what is on screen. Past 32 MiB the editor
does not open the file at all and offers to run it with Run SQL file instead, which
streams it.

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
The header's Commands button opens the searchable palette with the mouse; direct and
context actions cover frequent work. Tests enumerate the registry and exercise the
button. Keyboard support that degrades mouse support is a regression.
