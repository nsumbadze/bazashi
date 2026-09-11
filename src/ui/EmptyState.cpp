// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/EmptyState.h"

#include <QGridLayout>
#include <QKeySequence>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>

#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// Wide enough for a readable measure, narrow enough to fit a sidebar. The
/// label is re-sized to whichever of these and the available width is smaller,
/// because the same widget serves both a 260 px sidebar and a full panel.
constexpr int kMaxExplanationWidth = 400;
constexpr int kHorizontalMargin = 16;

} // namespace

// Taken by const reference because QLabel takes one: a std::move here would be
// a no-op that reads like an optimisation.
EmptyState::EmptyState(const QString& title, const QString& explanation, QWidget* parent)
    : QWidget(parent) {
    m_mark = new QLabel(this);
    m_mark->setAlignment(Qt::AlignCenter);
    m_mark->setVisible(false);

    m_title = new QLabel(title, this);
    m_title->setAlignment(Qt::AlignCenter);

    m_explanation = new QLabel(explanation, this);
    m_explanation->setAlignment(Qt::AlignCenter);
    m_explanation->setWordWrap(true);
    // A word-wrapped QLabel reports a height-for-width that box layouts
    // routinely under-allocate, clipping the last line. The width is pinned in
    // resizeEvent and the height asked for at that width, which removes the
    // guesswork without hardcoding a size that only fits one panel.
    m_explanation->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Minimum);

    m_action = new QPushButton(this);
    m_action->setVisible(false);
    connect(m_action, &QPushButton::clicked, this, &EmptyState::actionTriggered);

    m_shortcut = new QLabel(this);
    m_shortcut->setAlignment(Qt::AlignCenter);
    m_shortcut->setVisible(false);

    // Key/description pairs, laid out as a two-column table so the keys line
    // up in a column of their own rather than reading as prose.
    m_hints = new QGridLayout;
    m_hints->setHorizontalSpacing(14);
    m_hints->setVerticalSpacing(5);
    m_hints->setColumnStretch(0, 0);
    m_hints->setColumnStretch(1, 1);

    auto* hintHolder = new QWidget(this);
    hintHolder->setLayout(m_hints);
    hintHolder->setVisible(false);
    m_hintHolder = hintHolder;

    m_layout = new QVBoxLayout(this);
    m_layout->setSpacing(0);
    auto* layout = m_layout;
    layout->addStretch(3);
    layout->addWidget(m_mark);
    layout->addSpacing(14);
    layout->addWidget(m_title);
    layout->addSpacing(8);
    layout->addWidget(m_explanation, 0, Qt::AlignHCenter);
    layout->addSpacing(20);
    layout->addWidget(m_action, 0, Qt::AlignHCenter);
    layout->addSpacing(6);
    layout->addWidget(m_shortcut);
    layout->addSpacing(30);
    layout->addWidget(hintHolder, 0, Qt::AlignHCenter);
    layout->addStretch(4);

    connect(&ThemeManager::shared(), &ThemeManager::themeChanged, this, &EmptyState::applyTheme);
    applyTheme();
}

void EmptyState::setAction(const QString& text, const QKeySequence& shortcut) {
    m_action->setText(text);
    m_action->setVisible(true);

    if (!shortcut.isEmpty()) {
        // The shortcut is shown, not hidden in a menu. Keyboard support that
        // nobody can discover is not keyboard support.
        m_shortcut->setText(shortcut.toString(QKeySequence::NativeText));
        m_shortcut->setVisible(true);
    }
}

void EmptyState::setMark(const QPixmap& mark) {
    m_mark->setPixmap(mark);
    m_mark->setVisible(!m_compact && !mark.isNull());
}

void EmptyState::addHint(const QKeySequence& shortcut, const QString& description) {
    auto* key = new QLabel(shortcut.toString(QKeySequence::NativeText), this);
    key->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto* what = new QLabel(description, this);

    const int row = m_hints->rowCount();
    m_hints->addWidget(key, row, 0);
    m_hints->addWidget(what, row, 1);
    m_hintRows.append(Hint{.key = key, .description = what});
    m_hintHolder->setVisible(true);
    applyTheme();
}

void EmptyState::setCompact(bool compact) {
    m_compact = compact;
    m_title->setAlignment(compact ? Qt::AlignLeft : Qt::AlignCenter);
    m_explanation->setAlignment(compact ? Qt::AlignLeft : Qt::AlignCenter);
    if (compact) {
        m_mark->setVisible(false);
        // Sits under the panel title rather than floating in the middle of a
        // column that is mostly empty by definition.
        m_layout->setContentsMargins(kHorizontalMargin, 12, kHorizontalMargin, 0);
        m_layout->setStretch(0, 0);
    }
    applyTheme();
}

void EmptyState::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);

    const int available = qMax(120, width() - (2 * kHorizontalMargin));
    const int labelWidth = qMin(kMaxExplanationWidth, available);
    m_explanation->setFixedWidth(labelWidth);
    m_explanation->setMinimumHeight(m_explanation->heightForWidth(labelWidth));
}

void EmptyState::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();
    const Typography& type = Typography::shared();

    // Set through the stylesheet, not setFont(): the application sheet gives
    // QWidget a font-size, and a stylesheet property beats a QFont every time.
    // A heading assigned with setFont() came out the same size as body text.
    const int titleSize = m_compact ? type.basePointSize : type.basePointSize * 2;
    m_title->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt; font-weight: %3;")
                               .arg(palette.foreground.name())
                               .arg(titleSize)
                               .arg(m_compact ? 600 : 700));

    m_explanation->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
    m_shortcut->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));

    // The primary action carries the accent. It is the only place in an empty
    // window where anything is meant to happen.
    // outline: none removes the focus rectangle the platform style draws
    // across the label, which read as a strikethrough.
    m_action->setStyleSheet(
        QStringLiteral("QPushButton { color: %1; border: 1px solid %1; padding: 9px 22px; "
                       "outline: none; }"
                       "QPushButton:hover { background: %1; color: %2; }"
                       "QPushButton:focus { border: 1px solid %1; }")
            .arg(palette.accent.name(), palette.background.name()));

    for (const Hint& hint : m_hintRows) {
        // Keys in the monospace face, so a column of them lines up and reads
        // as keys rather than as words.
        hint.key->setStyleSheet(QStringLiteral("color: %1; font-family: \"%2\";")
                                    .arg(palette.foreground.name(), type.monoFamily));
        hint.description->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
    }

    // Inherit the panel's surface. A background declaration here also reaches
    // the child labels, producing solid blocks when the panel changes theme.
    setStyleSheet(QStringLiteral("background: transparent;"));
}

} // namespace bazashi::ui
