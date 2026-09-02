// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/SqlCompleter.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QScrollBar>
#include <QStringListModel>
#include <QTextCursor>

#include "app/CompletionCatalog.h"
#include "core/sql/Completion.h"
#include "ui/SqlEditor.h"

namespace bazashi::ui {

const QStringList& sqlKeywords() {
    static const QStringList kKeywords = {
        QStringLiteral("SELECT"),      QStringLiteral("FROM"),
        QStringLiteral("WHERE"),       QStringLiteral("INSERT INTO"),
        QStringLiteral("VALUES"),      QStringLiteral("UPDATE"),
        QStringLiteral("SET"),         QStringLiteral("DELETE"),
        QStringLiteral("JOIN"),        QStringLiteral("LEFT JOIN"),
        QStringLiteral("INNER JOIN"),  QStringLiteral("ON"),
        QStringLiteral("GROUP BY"),    QStringLiteral("ORDER BY"),
        QStringLiteral("HAVING"),      QStringLiteral("LIMIT"),
        QStringLiteral("OFFSET"),      QStringLiteral("DISTINCT"),
        QStringLiteral("AS"),          QStringLiteral("AND"),
        QStringLiteral("OR"),          QStringLiteral("NOT"),
        QStringLiteral("NULL"),        QStringLiteral("IS NULL"),
        QStringLiteral("IS NOT NULL"), QStringLiteral("IN"),
        QStringLiteral("LIKE"),        QStringLiteral("ILIKE"),
        QStringLiteral("BETWEEN"),     QStringLiteral("CASE"),
        QStringLiteral("WHEN"),        QStringLiteral("THEN"),
        QStringLiteral("ELSE"),        QStringLiteral("END"),
        QStringLiteral("WITH"),        QStringLiteral("UNION"),
        QStringLiteral("EXPLAIN"),     QStringLiteral("EXPLAIN ANALYZE"),
        QStringLiteral("BEGIN"),       QStringLiteral("COMMIT"),
        QStringLiteral("ROLLBACK"),    QStringLiteral("CREATE TABLE"),
        QStringLiteral("ALTER TABLE"), QStringLiteral("DROP TABLE"),
        QStringLiteral("COUNT("),      QStringLiteral("SUM("),
        QStringLiteral("COALESCE("),   QStringLiteral("NOW()"),
        QStringLiteral("RETURNING"),
    };
    return kKeywords;
}

SqlCompleter::SqlCompleter(SqlEditor& editor,
                           const app::CompletionCatalog& catalog,
                           QObject* parent)
    : QObject(parent),
      m_editor(editor),
      m_catalog(catalog) {
    m_model = new QStringListModel(this);
    m_completer = new QCompleter(m_model, this);
    m_completer->setWidget(&m_editor);
    m_completer->setCaseSensitivity(Qt::CaseInsensitive);
    // Unfiltered: the list handed to the model is already narrowed to the
    // prefix, and letting QCompleter narrow it again would drop every
    // suggestion whose match is in the middle rather than at the start.
    m_completer->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
    m_editor.setCompleter(m_completer);

    // Only while the editor has focus. textChanged also fires when a tab is
    // restored from the workspace, and a popup opening by itself at startup
    // over text nobody typed is a bug, not a feature.
    connect(&m_editor, &SqlEditor::textChanged, this, [this] {
        if (m_editor.hasFocus()) {
            suggest(false);
        }
    });

    connect(m_completer,
            QOverload<const QString&>::of(&QCompleter::activated),
            this,
            &SqlCompleter::insertCompletion);
}

QStringList SqlCompleter::candidates(int* prefixOffset, QString* prefix) const {
    const QString text = m_editor.toPlainText();
    const core::sql::CompletionContext context =
        core::sql::completionAt(text, m_editor.textCursor().position());

    *prefixOffset = context.prefixOffset;
    *prefix = context.prefix;
    if (context.suppressed) {
        return {};
    }

    QStringList pool;
    switch (context.kind) {
    case core::sql::CompletionKind::Columns:
        pool = m_catalog.columnsOf(context.qualifier, core::sql::aliasesIn(text));
        break;
    case core::sql::CompletionKind::Relations:
        pool = m_catalog.relations();
        break;
    case core::sql::CompletionKind::Anything:
        // Keywords first: after `select `, `SELECT` is not what is wanted but
        // `DISTINCT` might be, and a name the user is halfway through typing
        // sorts itself to the top through the prefix filter below.
        pool = sqlKeywords();
        pool.append(m_catalog.relations());
        pool.append(m_catalog.columns());
        break;
    }

    if (context.prefix.isEmpty()) {
        return pool;
    }

    // Prefix matches first, then anything containing it. Someone typing "cust"
    // wants `customer` before `legacy_customer`, but wants both.
    QStringList starts;
    QStringList contains;
    for (const QString& candidate : pool) {
        if (candidate.startsWith(context.prefix, Qt::CaseInsensitive)) {
            starts.append(candidate);
        } else if (candidate.contains(context.prefix, Qt::CaseInsensitive)) {
            contains.append(candidate);
        }
    }
    starts.append(contains);
    return starts;
}

QStringList SqlCompleter::candidatesForTesting() const {
    int offset = 0;
    QString prefix;
    return candidates(&offset, &prefix);
}

void SqlCompleter::suggest(bool explicitRequest) {
    int offset = 0;
    QString prefix;
    const QStringList found = candidates(&offset, &prefix);
    m_shownOffset = offset;
    m_shownPrefix = prefix;

    // While typing, a list is only worth showing once there is something to
    // narrow it by. Asked for directly, it opens whatever there is.
    if (found.isEmpty() || (!explicitRequest && prefix.size() < 2)) {
        m_completer->popup()->hide();
        return;
    }

    m_model->setStringList(found);
    m_completer->setCompletionPrefix(QString());

    QRect rect = m_editor.cursorRect();
    rect.setWidth(m_completer->popup()->sizeHintForColumn(0) +
                  m_completer->popup()->verticalScrollBar()->sizeHint().width() + 24);
    m_completer->complete(rect);
}

void SqlCompleter::insertCompletion(const QString& completion) {
    // The range the shown list was built for, not one worked out again now.
    // The prefix is replaced by position rather than by backspacing: the two
    // agree today and would stop agreeing the first time the prefix rules
    // learned about a quoted identifier.
    QTextCursor cursor = m_editor.textCursor();
    cursor.setPosition(m_shownOffset);
    cursor.setPosition(m_shownOffset + static_cast<int>(m_shownPrefix.size()),
                       QTextCursor::KeepAnchor);
    cursor.insertText(completion);
    m_editor.setTextCursor(cursor);
}

} // namespace bazashi::ui
