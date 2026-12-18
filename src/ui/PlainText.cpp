// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/PlainText.h"

#include <QLabel>

namespace bazashi::ui {

QString escapeForTooltip(const QString& serverText) {
    // Escaped rather than wrapped in <plaintext> or similar: Qt decides
    // whether a tooltip is rich text by looking at the string, and the only
    // reliable way to make it decide "no" is to leave nothing that looks like
    // a tag.
    return serverText.toHtmlEscaped();
}

QString escapeMnemonic(const QString& text) {
    QString escaped = text;
    return escaped.replace(QLatin1Char('&'), QStringLiteral("&&"));
}

void makePlain(QLabel* label) {
    if (label != nullptr) {
        label->setTextFormat(Qt::PlainText);
    }
}

} // namespace bazashi::ui
