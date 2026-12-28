// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QMessageBox>
#include <QString>

class QLabel;

namespace bazashi::ui {

/// Text from the server, made safe to display.
///
/// Qt's default text format is `Qt::AutoText`: a string that *looks* like
/// markup is rendered as rich text. Tooltips do the same unconditionally. So a
/// table comment, a column value, an error message or a version string
/// containing `<img src="http://elsewhere/x">` becomes an outbound request
/// from the user's machine to a host the server chose -- the same class of
/// defect as CVE-worthy "XSS via a rogue server version string" in other
/// clients, minus the browser.
///
/// None of this text is ours. It comes from a database that may be somebody
/// else's, over a connection that may be a tunnel to somewhere unexpected, and
/// it is displayed by a client with a filesystem.
///
/// `escapeForTooltip` is for tooltips, which are always rich text.
/// `makePlain` is for labels, which can simply be told not to be.
[[nodiscard]] QString escapeForTooltip(const QString& serverText);

/// Sets `Qt::PlainText` on a label, so markup in it is shown, not obeyed.
void makePlain(QLabel* label);

/// The same for a message box, once its texts are set. `setTextFormat` alone
/// leaves the informative text to be guessed at.
void makePlain(QMessageBox& box);

/// `QMessageBox::warning` and `QMessageBox::question` with every text shown as
/// it is. The static ones guess, so nothing in ui/ calls them: an error, a file
/// name and a connection's name are all somebody else's words.
QMessageBox::StandardButton
warnPlain(QWidget* parent,
          const QString& title,
          const QString& text,
          QMessageBox::StandardButtons buttons = QMessageBox::Ok,
          QMessageBox::StandardButton defaultButton = QMessageBox::NoButton);
[[nodiscard]] QMessageBox::StandardButton
askPlain(QWidget* parent,
         const QString& title,
         const QString& text,
         QMessageBox::StandardButtons buttons = QMessageBox::Yes | QMessageBox::No,
         QMessageBox::StandardButton defaultButton = QMessageBox::NoButton);

/// Text for a tab or button label, where `&` marks the next character as a
/// shortcut: `R&D` would show as "RD" with an underlined D. Doubled, it is an
/// ampersand.
[[nodiscard]] QString escapeMnemonic(const QString& text);

} // namespace bazashi::ui
