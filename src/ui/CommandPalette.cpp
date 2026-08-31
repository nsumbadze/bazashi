// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/CommandPalette.h"

#include <QApplication>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

#include "app/CommandRegistry.h"
#include "core/Fuzzy.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

constexpr int kIdRole = Qt::UserRole;
constexpr int kTitleRole = Qt::UserRole + 1;
constexpr int kCategoryRole = Qt::UserRole + 2;
constexpr int kShortcutRole = Qt::UserRole + 3;
constexpr int kPositionsRole = Qt::UserRole + 4;
constexpr int kEnabledRole = Qt::UserRole + 5;

struct Candidate {
    const app::Command* command = nullptr;
    int score = 0;
    QList<qsizetype> positions;
    bool enabled = false;
    size_t order = 0;
};

/// Draws category, title with the matched characters emphasised, and the
/// shortcut. The characters are highlighted individually because that is what
/// tells the user *why* a row matched -- a plain list leaves them guessing at
/// the ranking.
class PaletteDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option,
                                 const QModelIndex& index) const override {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(QFontMetrics(option.font).height() + 12);
        return size;
    }

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        opt.text.clear(); // The text is drawn below, run by run.

        QStyle* style = opt.widget != nullptr ? opt.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

        const Palette& palette = ThemeManager::shared().palette();
        const bool enabled = index.data(kEnabledRole).toBool();
        const bool selected = (opt.state & QStyle::State_Selected) != 0;

        QColor textColor = palette.foreground;
        if (!enabled) {
            textColor = palette.muted;
        } else if (selected) {
            textColor = palette.selectionForeground;
        }
        const QColor matchColor = enabled ? palette.accent : palette.muted;

        const QRect content = opt.rect.adjusted(10, 0, -10, 0);
        const QFontMetrics metrics(opt.font);

        // Category first, in muted text: two commands can share a title
        // across categories, and the category is what tells them apart.
        const QString category = index.data(kCategoryRole).toString() + QStringLiteral("  ");
        painter->setPen(palette.muted);
        painter->drawText(content, Qt::AlignLeft | Qt::AlignVCenter, category);

        int x = content.left() + metrics.horizontalAdvance(category);

        const QString title = index.data(kTitleRole).toString();
        const QVariantList raw = index.data(kPositionsRole).toList();
        QList<qsizetype> positions;
        positions.reserve(raw.size());
        for (const QVariant& value : raw) {
            positions.append(static_cast<qsizetype>(value.toLongLong()));
        }

        QFont bold = opt.font;
        bold.setBold(true);
        int cursor = 0;
        for (qsizetype position : positions) {
            if (position < cursor || position >= title.size()) {
                continue;
            }
            const QString plain = title.mid(cursor, position - cursor);
            painter->setFont(opt.font);
            painter->setPen(textColor);
            painter->drawText(QRect(x, content.top(), content.right() - x, content.height()),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              plain);
            x += metrics.horizontalAdvance(plain);

            painter->setFont(bold);
            painter->setPen(matchColor);
            const QString matched = title.mid(position, 1);
            painter->drawText(QRect(x, content.top(), content.right() - x, content.height()),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              matched);
            x += QFontMetrics(bold).horizontalAdvance(matched);
            cursor = static_cast<int>(position) + 1;
        }

        painter->setFont(opt.font);
        painter->setPen(textColor);
        const QString tail = title.mid(cursor);
        painter->drawText(QRect(x, content.top(), content.right() - x, content.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          tail);

        const QString shortcut = index.data(kShortcutRole).toString();
        if (!shortcut.isEmpty()) {
            painter->setPen(palette.muted);
            painter->drawText(content, Qt::AlignRight | Qt::AlignVCenter, shortcut);
        }
    }
};

QString nativeShortcut(const QString& portable) {
    if (portable.isEmpty()) {
        return {};
    }
    return QKeySequence::fromString(portable, QKeySequence::PortableText)
        .toString(QKeySequence::NativeText);
}

} // namespace

CommandPalette::CommandPalette(app::CommandRegistry& registry, QWidget* parent)
    : QDialog(parent),
      m_registry(registry) {
    setWindowFlags(Qt::Popup);
    setObjectName(QStringLiteral("commandPalette"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);

    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Type a command…"));
    m_search->setObjectName(QStringLiteral("paletteSearch"));
    layout->addWidget(m_search);

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("paletteList"));
    m_list->setItemDelegate(new PaletteDelegate(m_list));
    m_list->setUniformItemSizes(true);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setFocusPolicy(Qt::NoFocus); // The line edit keeps the caret.
    layout->addWidget(m_list);

    m_empty = new QLabel(tr("No command matches. Press Esc to close."), this);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setObjectName(QStringLiteral("paletteEmpty"));
    m_empty->hide();
    layout->addWidget(m_empty);

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString&) { rebuild(); });
    connect(
        m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem*) { acceptCurrent(); });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem*) { acceptCurrent(); });

    // The registry is the only source of enablement, so a context change while
    // the palette is open re-ranks it rather than leaving a stale list.
    connect(&m_registry, &app::CommandRegistry::contextInvalidated, this, [this] {
        if (isVisible()) {
            rebuild();
        }
    });

    resize(560, 360);
}

void CommandPalette::openPalette() {
    m_search->clear();
    rebuild();
    applyTheme();

    if (QWidget* anchor = parentWidget()) {
        const QPoint topLeft = anchor->mapToGlobal(QPoint(0, 0));
        move(topLeft.x() + ((anchor->width() - width()) / 2), topLeft.y() + (anchor->height() / 8));
    }

    show();
    m_search->setFocus();
}

void CommandPalette::setFilter(const QString& text) {
    m_search->setText(text);
    // textChanged already rebuilt, unless the text was identical.
    rebuild();
}

void CommandPalette::rebuild() {
    const QString query = m_search->text().trimmed();

    std::vector<Candidate> candidates;
    candidates.reserve(m_registry.commands().size());

    size_t order = 0;
    for (const app::Command& command : m_registry.commands()) {
        // Matched against "Category Title" so that typing "query run" works,
        // but only the title carries highlight positions -- the offsets would
        // otherwise point into a string the user never sees.
        const auto titleMatch = core::fuzzyMatch(query, command.title);
        const QString haystack = app::toString(command.category) + QLatin1Char(' ') + command.title;
        const auto fullMatch = core::fuzzyMatch(query, haystack);
        if (!titleMatch && !fullMatch) {
            ++order;
            continue;
        }

        Candidate candidate;
        candidate.command = &command;
        candidate.enabled = m_registry.isEnabled(command.id);
        candidate.order = order++;
        if (titleMatch) {
            candidate.score = titleMatch->score;
            candidate.positions = titleMatch->positions;
        } else {
            // A category-only match still belongs in the list; it just cannot
            // highlight anything in the title, and ranks below title matches.
            candidate.score = fullMatch->score / 2;
        }
        candidates.push_back(std::move(candidate));
    }

    std::ranges::stable_sort(candidates, [](const Candidate& a, const Candidate& b) {
        // Enabled first: a search that puts an unusable command under the
        // cursor turns Enter into a coin toss.
        if (a.enabled != b.enabled) {
            return a.enabled;
        }
        if (a.score != b.score) {
            return a.score > b.score;
        }
        return a.order < b.order;
    });

    m_list->clear();
    for (const Candidate& candidate : candidates) {
        auto* item = new QListWidgetItem(m_list);
        item->setData(kIdRole, candidate.command->id);
        item->setData(kTitleRole, candidate.command->title);
        item->setData(kCategoryRole, app::toString(candidate.command->category));
        item->setData(kShortcutRole, nativeShortcut(candidate.command->defaultShortcut));
        item->setData(kEnabledRole, candidate.enabled);

        QVariantList positions;
        positions.reserve(candidate.positions.size());
        for (qsizetype position : candidate.positions) {
            positions.append(QVariant::fromValue(static_cast<qlonglong>(position)));
        }
        item->setData(kPositionsRole, positions);

        // Unselectable rather than hidden: the command exists, it just cannot
        // run yet, and keyboard navigation skips it for free.
        Qt::ItemFlags flags = Qt::ItemIsEnabled;
        if (candidate.enabled) {
            flags |= Qt::ItemIsSelectable;
        }
        item->setFlags(flags);
    }

    const bool empty = m_list->count() == 0;
    m_list->setVisible(!empty);
    m_empty->setVisible(empty);

    selectFirstEnabled();
}

void CommandPalette::selectFirstEnabled() {
    for (int row = 0; row < m_list->count(); ++row) {
        if (m_list->item(row)->data(kEnabledRole).toBool()) {
            m_list->setCurrentRow(row);
            return;
        }
    }
    m_list->setCurrentRow(-1);
}

QStringList CommandPalette::visibleCommandIds() const {
    QStringList ids;
    ids.reserve(m_list->count());
    for (int row = 0; row < m_list->count(); ++row) {
        ids.append(m_list->item(row)->data(kIdRole).toString());
    }
    return ids;
}

QRect CommandPalette::rowsRect() const {
    return m_list->geometry();
}

QString CommandPalette::currentCommandId() const {
    const QListWidgetItem* item = m_list->currentItem();
    return item != nullptr ? item->data(kIdRole).toString() : QString();
}

bool CommandPalette::acceptCurrent() {
    const QString id = currentCommandId();
    if (id.isEmpty()) {
        return false;
    }
    // Closed before invoking: a command that opens a dialog would otherwise
    // open it behind a popup that still holds the mouse grab.
    hide();
    return m_registry.invoke(id);
}

void CommandPalette::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
    case Qt::Key_Escape:
        hide();
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        acceptCurrent();
        return;
    case Qt::Key_Down:
    case Qt::Key_Up:
    case Qt::Key_PageDown:
    case Qt::Key_PageUp:
        // Forwarded so the arrow keys move the list while the caret stays in
        // the search field, which is where the user is typing.
        QApplication::sendEvent(m_list, event);
        return;
    default:
        break;
    }
    QDialog::keyPressEvent(event);
}

void CommandPalette::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();
    setStyleSheet(QStringLiteral("QDialog#commandPalette { background: %1; border: 1px solid %2; }"
                                 "QLineEdit#paletteSearch { background: %3; color: %4; "
                                 "border: none; border-bottom: 1px solid %2; padding: 10px; }"
                                 "QListWidget#paletteList { background: %1; border: none; }"
                                 "QLabel#paletteEmpty { color: %5; padding: 24px; }")
                      .arg(palette.surface.name(),
                           palette.border.name(),
                           palette.background.name(),
                           palette.foreground.name(),
                           palette.muted.name()));
    m_list->viewport()->update();
}

} // namespace bazashi::ui
