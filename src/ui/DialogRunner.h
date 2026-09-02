// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class QDialog;

namespace bazashi::ui {

/// Shows a dialog, waits for it, and closes it when the user clicks outside.
///
/// Use this instead of `QDialog::exec()`. The call site keeps its shape --
/// `if (runDialog(dialog) != QDialog::Accepted) { return; }` -- and gains the
/// dismissal that `exec()` cannot give.
///
/// `exec()` makes the dialog application-modal, and Qt discards mouse events
/// for a window a modal blocks *before* any application event filter sees
/// them. Measured, not assumed: with `exec()` an app-level filter sees zero
/// presses on the window behind, with or without `grabMouse()`. So the dialog
/// is shown non-modally and a local event loop waits for it instead.
///
/// The outside click is **swallowed**, not forwarded. It dismisses the dialog
/// and does nothing else, which is how a popup behaves and what keeps a
/// non-modal dialog from letting a stray click act on the window behind it
/// while a second dialog is still open.
///
/// A press inside the dialog, or on a popup it opened -- a combo list, a file
/// chooser, a message box -- is not "outside".
[[nodiscard]] int runDialog(QDialog& dialog);

} // namespace bazashi::ui
