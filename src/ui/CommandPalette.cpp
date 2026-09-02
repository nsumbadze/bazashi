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
#include <QPalette>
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

/// Halfway between a colour and what is behind it. Disabled text has to stay
/// readable: a shortcut nobody can read is a shortcut nobody learns.
QColor dimmed(const QColor& color, const QColor& behind) {
    const auto mix = [](int a, int b) { return (a + b) / 2; };
    return {mix(color.red(), behind.red()),
            mix(color.green(), behind.green()),
            mix(color.blue(), behind.blue())};
}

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
        size.setHeight(QFontMetrics(option.font).height() + 14);
        return size;
    }

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        opt.text.clear(); // The text is drawn below, run by run.

        const Palette& palette = ThemeManager::shared().palette();
        const bool enabled = index.data(kEnabledRole).toBool();
        const bool selected = (opt.state & QStyle::State_Selected) != 0;
        const bool hovered = (opt.state & QStyle::State_MouseOver) != 0;

        // The theme's selection colour is chosen for text selection in an
        // editor and can be a pale block that dominates a list. A row here is
        // marked by an accent bar and a shade of the surface instead, which
        // reads as "this one" in every theme rather than only in dark ones.
        painter->save();
        painter->setPen(Qt::NoPen);
        if (selected) {
            QColor wash = palette.accent;
            wash.setAlpha(56);
            painter->fillRect(opt.rect, wash);
            painter->fillRect(QRect(opt.rect.left(), opt.rect.top(), 2, opt.rect.height()),
                              palette.accent);
        } else if (hovered && enabled) {
            painter->fillRect(opt.rect, palette.surface);
        }
        painter->restore();

        QColor titleColor = enabled ? palette.foreground : palette.muted;
        const QColor matchColor = enabled ? palette.accent : palette.muted;

        const QRect content = opt.rect.adjusted(14, 0, -12, 0);
        const QFontMetrics metrics(opt.font);

        // The shortcut and the category are right-aligned, so every title
        // starts at the same x. A category column on the left made the titles
        // ragged, which is the one thing a list you scan must not be.
        int right = content.right();
        const QString shortcut = index.data(kShortcutRole).toString();
        if (!shortcut.isEmpty()) {
            QFont mono = opt.font;
            mono.setFamily(Typography::shared().monoFamily);
            painter->setFont(mono);
            painter->setPen(enabled ? palette.muted : dimmed(palette.muted, palette.surface));
            const int width = QFontMetrics(mono).horizontalAdvance(shortcut);
            painter->drawText(QRect(right - width, content.top(), width, content.height()),
                              Qt::AlignRight | Qt::AlignVCenter,
                              shortcut);
            right -= width + 18;
        }

        const QString category = index.data(kCategoryRole).toString();
        if (!category.isEmpty()) {
            painter->setFont(opt.font);
            painter->setPen(palette.muted);
            const int width = metrics.horizontalAdvance(category);
            painter->drawText(QRect(right - width, content.top(), width, content.height()),
                              Qt::AlignRight | Qt::AlignVCenter,
                              category);
            right -= width + 18;
        }

        const QString title = index.data(kTitleRole).toString();
        const QVariantList raw = index.data(kPositionsRole).toList();
        QList<qsizetype> positions;
        positions.reserve(raw.size());
        for (const QVariant& value : raw) {
            positions.append(static_cast<qsizetype>(value.toLongLong()));
        }

        QFont bold = opt.font;
        bold.setBold(true);
        int x = content.left();
        const int available = right - x;
        int cursor = 0;
        for (qsizetype position : positions) {
            if (position < cursor || position >= title.size()) {
                continue;
            }
            const QString plain = title.mid(cursor, position - cursor);
            painter->setFont(opt.font);
            painter->setPen(titleColor);
            painter->drawText(QRect(x, content.top(), available, content.height()),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              plain);
            x += metrics.horizontalAdvance(plain);

            painter->setFont(bold);
            painter->setPen(matchColor);
            const QString matched = title.mid(position, 1);
            painter->drawText(QRect(x, content.top(), available, content.height()),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              matched);
            x += QFontMetrics(bold).horizontalAdvance(matched);
            cursor = static_cast<int>(position) + 1;
        }

        painter->setFont(opt.font);
        painter->setPen(titleColor);
        painter->drawText(QRect(x, content.top(), qMax(0, right - x), content.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          title.mid(cursor));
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
    // The field's colours come from its QPalette, not from the stylesheet: a
    // stylesheet `color:` on a QLineEdit overrides the placeholder colour too,
    // which draws the placeholder in the text colour against a background it
    // matches -- which is to say invisibly.
    applySearchColours();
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

    resize(600, 380);
}

void CommandPalette::openPalette() {
    m_search->clear();
    rebuild();
    applyTheme();

    // Sized to whole rows. A list that ends halfway through one looks like it
    // failed to finish drawing rather than like it scrolls.
    const int rowHeight =
        m_list->count() > 0 ? m_list->sizeHintForRow(0) : QFontMetrics(font()).height() + 14;
    const int searchHeight = m_search->sizeHint().height();
    const int rows = qBound(1, m_list->count(), 11);
    resize(600, searchHeight + (rows * rowHeight) + 4);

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

void CommandPalette::moveSelection(int delta) {
    // Moved here rather than forwarded to the list.
    //
    // This used to be QApplication::sendEvent(m_list, event). When the list had
    // nowhere to go -- Up on the first row, with only unselectable rows above
    // it -- it ignored the key, Qt propagated the event back up to this dialog,
    // and keyPressEvent forwarded it to the list again. That is an infinite
    // loop, and it took the application down with a stack overflow rather than
    // an error anyone could read.
    const int count = m_list->count();
    if (count == 0 || delta == 0) {
        return;
    }

    const int step = delta > 0 ? 1 : -1;
    int row = m_list->currentRow();
    if (row < 0) {
        row = step > 0 ? -1 : count;
    }

    for (int remaining = qAbs(delta); remaining > 0; --remaining) {
        int candidate = row + step;

        // Wraps at the ends: Up on the first row goes to the last. A list you
        // can only leave by turning round is one people scroll past twice.
        //
        // Bounded by the row count rather than by "keep going until something
        // selectable turns up". Disabled commands are shown but unselectable,
        // and with none of them selectable an unbounded search wraps for ever
        // -- which is exactly how this navigation took the process down before.
        int examined = 0;
        while (examined < count) {
            if (candidate < 0) {
                candidate = count - 1;
            } else if (candidate >= count) {
                candidate = 0;
            }
            if (m_list->item(candidate)->data(kEnabledRole).toBool()) {
                break;
            }
            candidate += step;
            ++examined;
        }
        if (examined >= count) {
            // Nothing in the whole list can be selected. Leaving the highlight
            // where it is is the only honest answer.
            break;
        }
        row = candidate;
    }

    if (row >= 0 && row < count) {
        m_list->setCurrentRow(row);
        m_list->scrollToItem(m_list->item(row));
    }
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
        moveSelection(1);
        return;
    case Qt::Key_Up:
        moveSelection(-1);
        return;
    case Qt::Key_PageDown:
        moveSelection(qMax(1, m_list->height() / qMax(1, m_list->sizeHintForRow(0))));
        return;
    case Qt::Key_PageUp:
        moveSelection(-qMax(1, m_list->height() / qMax(1, m_list->sizeHintForRow(0))));
        return;
    default:
        break;
    }
    QDialog::keyPressEvent(event);
}

void CommandPalette::applySearchColours() {
    const Palette& theme = ThemeManager::shared().palette();
    QPalette colours = m_search->palette();
    colours.setColor(QPalette::Text, theme.foreground);
    colours.setColor(QPalette::PlaceholderText, theme.muted);
    m_search->setPalette(colours);
}

void CommandPalette::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();
    const Typography& type = Typography::shared();

    // An accent border rather than a hairline: this is a panel floating over
    // the window, and a border that matches the window's own edges leaves it
    // looking like a hole rather than something in front.
    setStyleSheet(
        QStringLiteral("QDialog#commandPalette { background: %1; border: 1px solid %6; }"
                       "QLineEdit#paletteSearch { background: %1; font-size: %7pt; "
                       "border: none; border-bottom: 1px solid %2; padding: 12px 14px; }"
                       "QListWidget#paletteList { background: %1; border: none; outline: none; }"
                       "QLabel#paletteEmpty { color: %5; padding: 28px; }")
            .arg(palette.surface.name(),
                 palette.border.name(),
                 palette.background.name(),
                 palette.foreground.name(),
                 palette.muted.name(),
                 palette.accent.name())
            .arg(type.basePointSize + 2));
    applySearchColours();
    m_list->viewport()->update();
}

} // namespace bazashi::ui
