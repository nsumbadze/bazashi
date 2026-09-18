// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ColumnMenu.h"

#include <QComboBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <array>

#include "ui/PlainText.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// The operators offered, in the order they are offered. Containment first:
/// the box is a search box before it is a comparison, and "type what you are
/// looking for" is what a column header promises. The two null tests come
/// last because they are the ones that take no value.
constexpr std::array<db::FilterOperator, 12> kOperators = {
    db::FilterOperator::Contains,
    db::FilterOperator::Equals,
    db::FilterOperator::StartsWith,
    db::FilterOperator::NotEquals,
    db::FilterOperator::OneOf,
    db::FilterOperator::NotOneOf,
    db::FilterOperator::LessThan,
    db::FilterOperator::LessOrEqual,
    db::FilterOperator::GreaterThan,
    db::FilterOperator::GreaterOrEqual,
    db::FilterOperator::IsNull,
    db::FilterOperator::IsNotNull,
};

/// What people reach for first, which is not the same question for every type.
/// Substring search over a number column is nearly always the wrong tool, and
/// equality over a column of sentences nearly always matches nothing.
db::FilterOperator defaultOperator(db::ColumnKind kind) {
    switch (kind) {
    case db::ColumnKind::Number:
    case db::ColumnKind::Temporal:
    case db::ColumnKind::Boolean:
        return db::FilterOperator::Equals;
    case db::ColumnKind::Text:
    case db::ColumnKind::Other:
        break;
    }
    return db::FilterOperator::Contains;
}

/// The two directions, named after what the column holds.
///
/// The server orders by the column's own type either way -- an integer column
/// sorts numerically because it is an integer column, not because of anything
/// chosen here. These are the words for it, and a menu offering "A → Z" over
/// a column of amounts is describing the wrong thing.
std::pair<QString, QString> directionLabels(db::ColumnKind kind) {
    switch (kind) {
    case db::ColumnKind::Number:
        return {QObject::tr("Lowest first"), QObject::tr("Highest first")};
    case db::ColumnKind::Temporal:
        return {QObject::tr("Oldest first"), QObject::tr("Newest first")};
    case db::ColumnKind::Boolean:
        return {QObject::tr("False first"), QObject::tr("True first")};
    case db::ColumnKind::Text:
        return {QObject::tr("A → Z"), QObject::tr("Z → A")};
    case db::ColumnKind::Other:
        break;
    }
    return {QObject::tr("Ascending"), QObject::tr("Descending")};
}

QPushButton* makeRow(QWidget* parent, const QString& arrow) {
    auto* row = new QPushButton(parent);
    row->setObjectName(QStringLiteral("columnMenuRow"));
    row->setCheckable(true);
    row->setAutoDefault(false);
    row->setFlat(true);
    row->setCursor(Qt::PointingHandCursor);
    row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    row->setProperty("arrow", arrow);
    return row;
}

/// The glyph and the words are one string, because a button with an icon is an
/// icon the theme would have to supply. The arrow is kept on the button
/// so that relabelling for another column's type does not lose it.
void setRowLabel(QPushButton* row, const QString& label) {
    row->setText(QStringLiteral("%1   %2").arg(row->property("arrow").toString(), label));
}

} // namespace

ColumnMenu::ColumnMenu(QWidget* parent)
    : QWidget(parent, Qt::Popup) {
    setObjectName(QStringLiteral("columnMenu"));

    m_title = new QLabel(this);
    makePlain(m_title);
    m_title->setObjectName(QStringLiteral("columnMenuTitle"));

    m_operator = new QComboBox(this);
    for (const db::FilterOperator op : kOperators) {
        m_operator->addItem(QString::fromUtf8(db::toString(op)), static_cast<int>(op));
    }
    m_operator->setToolTip(tr("How the value is compared"));

    m_value = new QLineEdit(this);
    m_value->setClearButtonEnabled(true);

    m_apply = new QPushButton(tr("Filter"), this);
    m_apply->setProperty("primary", true);
    m_apply->setAutoDefault(false);
    m_clear = new QPushButton(tr("Clear"), this);
    m_clear->setAutoDefault(false);

    const auto [up, down] = directionLabels(db::ColumnKind::Other);
    m_ascending = makeRow(this, QStringLiteral("↑"));
    setRowLabel(m_ascending, up);
    m_descending = makeRow(this, QStringLiteral("↓"));
    setRowLabel(m_descending, down);
    m_unsorted = makeRow(this, QStringLiteral("✕"));
    setRowLabel(m_unsorted, tr("No sort"));

    // A one-pixel widget with a background, not a QFrame::HLine. The line of
    // an HLine is drawn by the style from the frame's own colours, and a sheet
    // that gives it none leaves a gap where the rule should be.
    auto* separator = new QWidget(this);
    separator->setObjectName(QStringLiteral("columnMenuRule"));
    separator->setFixedHeight(1);

    auto* search = new QHBoxLayout;
    search->setSpacing(6);
    search->addWidget(m_operator);
    search->addWidget(m_value, 1);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(6);
    buttons->addWidget(m_clear);
    buttons->addStretch(1);
    buttons->addWidget(m_apply);

    // The rows sit tight against each other and let their own padding space
    // them, the way a menu does. Spread on the layout's spacing they read as
    // three unrelated buttons.
    auto* sort = new QVBoxLayout;
    sort->setContentsMargins(0, 0, 0, 0);
    sort->setSpacing(0);
    sort->addWidget(m_ascending);
    sort->addWidget(m_descending);
    sort->addWidget(m_unsorted);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 6);
    layout->setSpacing(7);
    layout->addWidget(m_title);
    layout->addLayout(search);
    layout->addLayout(buttons);
    layout->addWidget(separator);
    layout->addLayout(sort);

    connect(m_operator, &QComboBox::currentIndexChanged, this, [this](int) { syncValueField(); });
    connect(m_apply, &QPushButton::clicked, this, &ColumnMenu::apply);
    connect(m_clear, &QPushButton::clicked, this, [this] {
        close();
        emit filterCleared(m_column);
    });

    connect(m_ascending, &QPushButton::clicked, this, [this] {
        close();
        emit sortRequested(m_column, db::SortDirection::Ascending);
    });
    connect(m_descending, &QPushButton::clicked, this, [this] {
        close();
        emit sortRequested(m_column, db::SortDirection::Descending);
    });
    connect(m_unsorted, &QPushButton::clicked, this, [this] {
        close();
        emit sortCleared();
    });

    applyTheme();
}

void ColumnMenu::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        apply();
        return;
    }
    QWidget::keyPressEvent(event);
}

void ColumnMenu::syncValueField() {
    const auto op = static_cast<db::FilterOperator>(m_operator->currentData().toInt());

    // A value box for an operator that takes no value is a box that does
    // nothing, so it says so rather than sitting there ignored.
    m_value->setEnabled(db::takesValue(op));
    if (!db::takesValue(op)) {
        m_value->clear();
    }

    // The box holds a list for these. Every element is bound separately, which
    // is why a comma in the box cannot become a comma in the statement.
    const bool list = op == db::FilterOperator::OneOf || op == db::FilterOperator::NotOneOf;
    if (list) {
        m_value->setPlaceholderText(tr("value, value, \"with, comma\""));
    } else {
        m_value->setPlaceholderText(tr("search %1…").arg(m_column));
    }
}

void ColumnMenu::apply() {
    const auto op = static_cast<db::FilterOperator>(m_operator->currentData().toInt());
    if (db::takesValue(op) && m_value->text().isEmpty()) {
        // An empty box is not a filter matching nothing, it is no filter --
        // and clearing by emptying the box is what people try first.
        close();
        emit filterCleared(m_column);
        return;
    }

    close();
    emit filterRequested(db::ColumnFilter{.column = m_column, .op = op, .value = m_value->text()});
}

void ColumnMenu::popUp(const State& state, const QPoint& below) {
    m_column = state.column;
    m_title->setText(state.column);

    const auto [up, down] = directionLabels(state.kind);
    setRowLabel(m_ascending, up);
    setRowLabel(m_descending, down);

    {
        const QSignalBlocker blockOperator(m_operator);
        const db::FilterOperator op =
            state.hasFilter ? state.filter.op : defaultOperator(state.kind);
        m_operator->setCurrentIndex(m_operator->findData(static_cast<int>(op)));
    }
    syncValueField();
    m_value->setText(state.hasFilter ? state.filter.value : QString());
    m_value->selectAll();
    m_clear->setEnabled(state.hasFilter);

    m_ascending->setChecked(state.hasSort && state.sort == db::SortDirection::Ascending);
    m_descending->setChecked(state.hasSort && state.sort == db::SortDirection::Descending);
    m_unsorted->setChecked(!state.hasSort);

    adjustSize();
    const int width = qMax(300, sizeHint().width());
    resize(width, sizeHint().height());

    // Nudged onto the screen rather than opened half off it: the last columns
    // of a wide table are exactly the ones whose menu would hang past the
    // right edge, and they are as clickable as the first.
    QPoint at = below;
    const QScreen* screen = QGuiApplication::screenAt(below);
    if (screen == nullptr) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen != nullptr) {
        const QRect available = screen->availableGeometry();
        at.setX(qBound(available.left(), at.x(), available.right() - width));
        if (at.y() + height() > available.bottom()) {
            at.setY(qMax(available.top(), below.y() - height() - 24));
        }
    }
    move(at);

    show();
    m_value->setFocus(Qt::PopupFocusReason);
}

void ColumnMenu::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();
    const Typography& type = Typography::shared();

    // Scoped to this widget: the application sheet reaches the panel like any
    // other window, but nothing in it knows that these particular buttons are
    // menu rows rather than buttons.
    setStyleSheet(
        QStringLiteral(
            "QWidget#columnMenu { background: %1; border: 1px solid %2; }"
            "QLabel#columnMenuTitle { color: %3; font-family: \"%4\"; font-weight: 600; }"
            "QWidget#columnMenuRule { background: %2; }"
            "QPushButton#columnMenuRow { background: transparent; color: %5; border: none; "
            "padding: 6px 8px; text-align: left; }"
            "QPushButton#columnMenuRow:hover { background: %6; color: %5; }"
            "QPushButton#columnMenuRow:checked { color: %7; font-weight: 600; }"
            "QPushButton#columnMenuRow:focus { border: none; }")
            .arg(palette.surface.name(),
                 palette.border.name(),
                 palette.muted.name(),
                 type.monoFamily,
                 palette.foreground.name(),
                 palette.surfaceAlt.name(),
                 palette.accent.name()));
}

} // namespace bazashi::ui
