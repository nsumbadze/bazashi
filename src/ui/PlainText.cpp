// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/PlainText.h"

#include <QLabel>

namespace bazashi::ui {
namespace {

QMessageBox::StandardButton showPlain(QMessageBox::Icon icon,
                                      QWidget* parent,
                                      const QString& title,
                                      const QString& text,
                                      QMessageBox::StandardButtons buttons,
                                      QMessageBox::StandardButton defaultButton) {
    QMessageBox box(icon, title, text, buttons, parent);
    makePlain(box);
    box.setDefaultButton(defaultButton);
    return static_cast<QMessageBox::StandardButton>(box.exec());
}

} // namespace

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

void makePlain(QMessageBox& box) {
    box.setTextFormat(Qt::PlainText);
    for (QLabel* label : box.findChildren<QLabel*>()) {
        makePlain(label);
    }
}

QMessageBox::StandardButton warnPlain(QWidget* parent,
                                      const QString& title,
                                      const QString& text,
                                      QMessageBox::StandardButtons buttons,
                                      QMessageBox::StandardButton defaultButton) {
    return showPlain(QMessageBox::Warning, parent, title, text, buttons, defaultButton);
}

QMessageBox::StandardButton askPlain(QWidget* parent,
                                     const QString& title,
                                     const QString& text,
                                     QMessageBox::StandardButtons buttons,
                                     QMessageBox::StandardButton defaultButton) {
    return showPlain(QMessageBox::Question, parent, title, text, buttons, defaultButton);
}

} // namespace bazashi::ui
