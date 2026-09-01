// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class QDialog;

namespace bazashi::ui {

/// Makes a click outside a dialog do what Cancel does.
///
/// Every dialog in this application already has a Cancel that discards, so a
/// click outside cannot lose anything Cancel would not -- but it is the
/// gesture people reach for, and a modal that ignores it feels stuck.
///
/// A press on a popup the dialog itself opened -- a combo box list, a file
/// chooser, a message box -- is not "outside". Treating it as one would close
/// the dialog the moment anyone opened a dropdown in it.
///
/// The filter lives on the dialog, so it goes away with it.
void dismissOnOutsideClick(QDialog* dialog);

} // namespace bazashi::ui
