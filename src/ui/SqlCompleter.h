// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QStringList>

class QCompleter;
class QStringListModel;

namespace bazashi::app {
class CompletionCatalog;
}

namespace bazashi::ui {

class SqlEditor;

/// Suggestions in a query console.
///
/// Attached to an editor rather than built into it, so the editor stays a
/// text widget and the rules about what to offer live in one testable place
/// (core::sql::completionAt) with the names in another (app::CompletionCatalog).
///
/// It offers rather than corrects: nothing is inserted without the user
/// choosing it, and Escape closes the list without touching the text. An
/// editor that completes on its own is one that fights you at the end of every
/// identifier that happens to be a prefix of something else.
class SqlCompleter : public QObject {
    Q_OBJECT

public:
    SqlCompleter(SqlEditor& editor,
                 const app::CompletionCatalog& catalog,
                 QObject* parent = nullptr);

    /// Recomputes and shows the list for wherever the cursor is. Called as the
    /// user types, and by the explicit shortcut.
    void suggest(bool explicitRequest);

    /// What would be offered right now. For tests, which have no popup to read.
    [[nodiscard]] QStringList candidatesForTesting() const;

private:
    void insertCompletion(const QString& completion);
    [[nodiscard]] QStringList candidates(int* prefixOffset, QString* prefix) const;

    /// The range the popup was built for.
    ///
    /// Remembered rather than recomputed on accept. Rebuilding the pool to
    /// recover an offset throws away the answer immediately, and worse, it
    /// asks the *current* text where the *shown* list came from -- so anything
    /// that moved the cursor between opening the list and choosing from it
    /// would replace the wrong range.
    int m_shownOffset = 0;
    QString m_shownPrefix;

    SqlEditor& m_editor;
    const app::CompletionCatalog& m_catalog;
    QCompleter* m_completer = nullptr;
    QStringListModel* m_model = nullptr;
};

/// The SQL keywords worth suggesting.
///
/// A short list on purpose: every keyword PostgreSQL knows would bury the
/// table names under `ABSOLUTE`, `ASENSITIVE` and four hundred others nobody
/// is typing.
[[nodiscard]] const QStringList& sqlKeywords();

} // namespace bazashi::ui
