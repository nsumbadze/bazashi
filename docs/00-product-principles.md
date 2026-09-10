# Product principles

## Who this is for

A developer who works with a database every day: reading data to understand a bug,
writing a query to check an assumption, editing a row to reproduce a case, glancing at
a schema they did not write. Not a DBA managing a fleet. Not an analyst building
dashboards. Not someone who wants a chatbot in front of their data.

## What it optimizes

**Time from "I have a question" to "I can see the answer."** Everything else is
subordinate to that. Startup restores context so the first question costs nothing.
Running a query is one keystroke. Results appear while they are still arriving.

## Principles

1. **Opening the app restores useful context.** No splash screen, no "connect to get
   started" wall. Restore the context the user has chosen to keep; editor persistence
   and reopening tabs are separate choices.
2. **Running a query is one obvious action.** Not a toolbar hunt, not a mode switch.
3. **Discoverable without memorizing shortcuts.** Every command is in the palette,
   opened by the header's Commands button or its shortcut. Context menus and direct
   controls expose frequent actions where they apply. There is no menu bar.
4. **Keyboard navigation must not make mouse interaction worse.** Vim-style navigation
   is optional and additive. A user who never presses a modifier gets a good client.
5. **Dangerous actions are clear without being annoying.** Confirmation is proportional
   to blast radius and to environment, not applied uniformly until people click through it.
6. **Production connections are unmistakable.** Colour, badge, and window title — visible
   before you type, not after you press Run.
7. **Empty states and errors say what to do next.** "No tables in this schema" is a fact;
   "No tables in this schema — refresh, or choose another schema" gives a next step.
8. **The default layout is useful without configuration.** Customization exists and does
   not dominate the interface.
9. **The interface stays clean as capability grows.** New features earn their pixels or
   live in the palette. Feature count is not the product.
10. **Honest about limits.** If read-only is defence in depth rather than a guarantee,
    the UI and the docs say exactly that. Overstated safety is worse than no safety.

## Testable restatements

Principles that cannot be checked are decoration. These are the checks:

| Principle | Check |
|---|---|
| Restores context | With persistence and reopening enabled, restore SQL text and cursors; with persistence disabled, do not save or restore editor contents |
| One action to run | Exactly one keystroke from a focused editor to a running query |
| Discoverable commands | Every `CommandRegistry` entry appears in the palette; a test enumerates them |
| Keyboard ≠ worse mouse | Clicking Commands opens the same palette as its shortcut |
| Proportional danger | Confirmation policy is a function of environment × statement kind |
| Production unmistakable | Environment drives accent colour, badge and title; asserted in a GUI test |
| Errors say what next | Every user-facing error carries a suggested next action field |
