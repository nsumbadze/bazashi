// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class QObject;

namespace bazashi::ui {

/// Makes arrow keys wrap at the ends of every combo box in the application.
///
/// Qt stops: Up on the first entry does nothing at all, which reads as a stuck
/// key rather than as an edge. A list of five themes is quicker to reach the
/// end of by going backwards, and that only works if backwards goes somewhere.
///
/// Installed once on the application rather than on each combo. A helper
/// called at every construction site is one that the next combo box forgets.
void installComboWrapAround(QObject& application);

} // namespace bazashi::ui
