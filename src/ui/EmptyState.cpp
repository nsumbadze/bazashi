// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/EmptyState.h"

#include <QKeySequence>
#include <QLabel>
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

    auto* layout = new QVBoxLayout(this);
    layout->addStretch(1);
    layout->addWidget(m_title);
    layout->addSpacing(8);
    layout->addWidget(m_explanation, 0, Qt::AlignHCenter);
    layout->addSpacing(16);
    layout->addWidget(m_action, 0, Qt::AlignHCenter);
    layout->addSpacing(6);
    layout->addWidget(m_shortcut);
    layout->addStretch(2);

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

void EmptyState::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);

    const int available = qMax(120, width() - (2 * kHorizontalMargin));
    const int labelWidth = qMin(kMaxExplanationWidth, available);
    m_explanation->setFixedWidth(labelWidth);
    m_explanation->setMinimumHeight(m_explanation->heightForWidth(labelWidth));
}

void EmptyState::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();

    QFont titleFont = font();
    titleFont.setPointSizeF(font().pointSizeF() * 1.35);
    titleFont.setWeight(QFont::DemiBold);
    m_title->setFont(titleFont);
    m_title->setStyleSheet(QStringLiteral("color: %1;").arg(palette.foreground.name()));

    m_explanation->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
    m_shortcut->setStyleSheet(QStringLiteral("color: %1;").arg(palette.muted.name()));
    setStyleSheet(QStringLiteral("background: %1;").arg(palette.background.name()));
}

} // namespace bazashi::ui
