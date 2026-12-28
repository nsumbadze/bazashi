// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SafetyPrompt.h"

#include <QCoreApplication>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>

#include <optional>

#include "app/SafetyPolicy.h"
#include "ui/PlainText.h"

namespace bazashi::ui {

bool confirmStatements(QWidget* parent,
                       const db::ConnectionConfig& connection,
                       const QStringList& statements,
                       bool confirmEveryWrite) {
    std::optional<app::SafetyDecision> question;
    QStringList needing;
    for (const QString& statement : statements) {
        app::SafetyDecision decision =
            app::SafetyPolicy::evaluate(connection, statement, confirmEveryWrite);
        if (decision.requiresConfirmation) {
            if (!question.has_value()) {
                question = std::move(decision);
            }
            needing.append(statement.trimmed());
        }
    }
    if (!question.has_value()) {
        return true;
    }
    if (statements.size() > 1) {
        question->message +=
            QStringLiteral("\n\n") +
            QObject::tr("%1 of the %2 statements in this run need this; they are shown "
                        "below. Nothing is sent unless you go ahead.")
                .arg(QLocale().toString(needing.size()), QLocale().toString(statements.size()));
    }

    QMessageBox box(parent);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(question->title);
    box.setText(question->message);
    makePlain(box);

    // The statement itself, verbatim and in the editor's font. A prompt that
    // describes a statement without showing it asks the user to trust our
    // summary of their own SQL.
    QString shown = needing.join(QStringLiteral("\n\n"));
    constexpr int kMaxShown = 600;
    if (shown.size() > kMaxShown) {
        shown = shown.left(kMaxShown) + QStringLiteral("\n…");
    }
    box.setDetailedText(shown);

    const QPushButton* go = box.addButton(question->confirmLabel, QMessageBox::DestructiveRole);
    // Cancel is the default: the safe answer is the one you get by pressing
    // Return without reading. And the one you get by pressing Escape.
    QPushButton* cancel = box.addButton(QObject::tr("Cancel"), QMessageBox::RejectRole);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    return box.clickedButton() == go;
}

} // namespace bazashi::ui
