// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/GridHeader.h"

#include <QFontMetrics>
#include <QIcon>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QStyleOptionHeader>

#include <algorithm>

#include "ui/ResultTableModel.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// A solid triangle, pointing up for ascending.
void paintArrow(QPainter* painter, const QRectF& box, bool ascending, const QColor& colour) {
    const qreal midX = box.center().x();
    const qreal top = box.center().y() - 3.0;
    const qreal bottom = box.center().y() + 3.0;

    QPolygonF triangle;
    if (ascending) {
        triangle << QPointF(midX, top) << QPointF(midX + 4.0, bottom)
                 << QPointF(midX - 4.0, bottom);
    } else {
        triangle << QPointF(midX, bottom) << QPointF(midX + 4.0, top) << QPointF(midX - 4.0, top);
    }

    painter->setPen(Qt::NoPen);
    painter->setBrush(colour);
    painter->drawPolygon(triangle);
}

/// A funnel: the shape everything else in the world uses for "filtered".
void paintFunnel(QPainter* painter, const QRectF& box, const QColor& colour) {
    const qreal midX = box.center().x();
    const qreal top = box.center().y() - 4.0;
    const qreal bottom = box.center().y() + 4.0;

    QPolygonF funnel;
    funnel << QPointF(midX - 4.0, top) << QPointF(midX + 4.0, top) << QPointF(midX + 1.0, top + 3.5)
           << QPointF(midX + 1.0, bottom) << QPointF(midX - 1.0, bottom)
           << QPointF(midX - 1.0, top + 3.5);

    painter->setPen(Qt::NoPen);
    painter->setBrush(colour);
    painter->drawPolygon(funnel);
}

/// The chevron that says this header opens something.
void paintChevron(QPainter* painter, const QRectF& box, const QColor& colour) {
    const qreal midX = box.center().x();
    const qreal midY = box.center().y();

    QPen pen(colour);
    pen.setWidthF(1.3);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);

    QPainterPath path;
    path.moveTo(midX - 3.5, midY - 1.5);
    path.lineTo(midX, midY + 2.0);
    path.lineTo(midX + 3.5, midY - 1.5);
    painter->drawPath(path);
}

/// `from` moved `amount` of the way towards `to`.
QColor mix(const QColor& from, const QColor& to, float amount) {
    const auto blend = [amount](float a, float b) { return a + ((b - a) * amount); };
    return QColor::fromRgbF(blend(from.redF(), to.redF()),
                            blend(from.greenF(), to.greenF()),
                            blend(from.blueF(), to.blueF()));
}

/// A key: a ring for the bow, a shaft, two teeth. Filled bow for a primary
/// key, an open one for a foreign key, so the two differ in shape as well as
/// colour -- colour alone is not a distinction everyone can see.
void paintKey(QPainter* painter, const QRectF& box, bool solidBow, const QColor& colour) {
    const qreal midY = box.center().y();
    const QPointF bow(box.left() + 3.5, midY);

    QPen pen(colour);
    pen.setWidthF(1.4);
    pen.setCapStyle(Qt::FlatCap);
    painter->setPen(pen);
    painter->setBrush(solidBow ? QBrush(colour) : QBrush(Qt::NoBrush));
    painter->drawEllipse(bow, 2.6, 2.6);

    QPainterPath shaft;
    shaft.moveTo(bow.x() + 2.6, midY);
    shaft.lineTo(box.right() - 0.5, midY);
    shaft.moveTo(box.right() - 1.2, midY);
    shaft.lineTo(box.right() - 1.2, midY + 3.0);
    shaft.moveTo(box.right() - 4.0, midY);
    shaft.lineTo(box.right() - 4.0, midY + 2.4);
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(shaft);
}

/// A diamond: unique, but not a key the row is addressed by.
void paintDiamond(QPainter* painter, const QRectF& box, const QColor& colour) {
    const QPointF centre(box.left() + 5.0, box.center().y());
    QPolygonF diamond;
    diamond << QPointF(centre.x(), centre.y() - 4.0) << QPointF(centre.x() + 4.0, centre.y())
            << QPointF(centre.x(), centre.y() + 4.0) << QPointF(centre.x() - 4.0, centre.y());

    QPen pen(colour);
    pen.setWidthF(1.4);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    painter->drawPolygon(diamond);
}

void paintKeyMark(QPainter* painter, const QRectF& box, app::KeyMark key, const Palette& palette) {
    switch (key) {
    case app::KeyMark::Primary:
        paintKey(painter, box, true, palette.warning);
        break;
    case app::KeyMark::Foreign:
        paintKey(painter, box, false, palette.accent);
        break;
    case app::KeyMark::Unique:
        paintDiamond(painter, box, palette.muted);
        break;
    case app::KeyMark::None:
        break;
    }
}

} // namespace

GridHeader::GridHeader(QWidget* parent)
    : QHeaderView(Qt::Horizontal, parent) {
    setSectionsClickable(true);
    setHighlightSections(false);
    setMouseTracking(true);
}

void GridHeader::setSortedColumn(int column, db::SortDirection direction) {
    if (m_sortedColumn == column && m_direction == direction) {
        return;
    }
    m_sortedColumn = column;
    m_direction = direction;
    viewport()->update();
}

void GridHeader::setFilteredColumns(const QSet<int>& columns) {
    if (m_filtered == columns) {
        return;
    }
    m_filtered = columns;
    viewport()->update();
}

QSize GridHeader::sectionSizeFromContents(int logicalIndex) const {
    // Wider, never taller: the type sits on the name's line in a smaller face.
    QSize size = QHeaderView::sectionSizeFromContents(logicalIndex);
    size.setWidth(size.width() + kMarkSpace + factsWidth(logicalIndex));
    return size;
}

QString GridHeader::typeFor(int section) const {
    if (model() == nullptr) {
        return {};
    }
    return model()
        ->headerData(section, orientation(), ResultTableModel::kColumnTypeRole)
        .toString();
}

app::KeyMark GridHeader::keyFor(int section) const {
    if (model() == nullptr) {
        return app::KeyMark::None;
    }
    const int key =
        model()->headerData(section, orientation(), ResultTableModel::kColumnKeyRole).toInt();
    switch (key) {
    case static_cast<int>(app::KeyMark::Primary):
        return app::KeyMark::Primary;
    case static_cast<int>(app::KeyMark::Foreign):
        return app::KeyMark::Foreign;
    case static_cast<int>(app::KeyMark::Unique):
        return app::KeyMark::Unique;
    default:
        return app::KeyMark::None;
    }
}

QFont GridHeader::nameFont() const {
    // The family the stylesheet gives a header section. Measured and drawn
    // with the same font, or a long name and its type would overlap.
    QFont name = font();
    name.setFamily(Typography::shared().monoFamily);
    return name;
}

QFont GridHeader::typeFont() const {
    QFont type = nameFont();
    if (type.pointSizeF() > 0) {
        type.setPointSizeF(type.pointSizeF() * 0.85);
    } else if (type.pixelSize() > 0) {
        type.setPixelSize(std::max(1, (type.pixelSize() * 85) / 100));
    }
    return type;
}

int GridHeader::factsWidth(int section) const {
    int width = 0;
    if (keyFor(section) != app::KeyMark::None) {
        width += kKeyMarkWidth + kKeyMarkGap;
    }
    const QString type = typeFor(section);
    if (!type.isEmpty()) {
        width += kTypeGap + QFontMetrics(typeFont()).horizontalAdvance(type);
    }
    return width;
}

void GridHeader::paintLabelled(QPainter* painter,
                               const QRect& rect,
                               int logicalIndex,
                               app::KeyMark key,
                               const QString& type) const {
    if (!rect.isValid()) {
        return;
    }
    // The section itself -- background, borders, hover -- is still the
    // style's, drawn with no label so the one below is the only one.
    QStyleOptionHeader option;
    initStyleOption(&option);
    initStyleOptionForIndex(&option, logicalIndex);
    option.rect = rect;
    const QString name = option.text;
    option.text.clear();
    option.icon = QIcon();
    painter->save();
    style()->drawControl(QStyle::CE_Header, &option, painter, this);
    painter->restore();

    const QRect content = style()->subElementRect(QStyle::SE_HeaderLabel, &option, this);
    // The marks' slots stay clear, as the size reserved them.
    const int limit = std::min(content.right(), rect.right() - kMarkSpace);
    const int available = std::max(0, limit - content.left());

    const QFont nameFace = nameFont();
    const QFont typeFace = typeFont();
    const QFontMetrics nameMetrics(nameFace);
    const QFontMetrics typeMetrics(typeFace);

    const int keyWidth = key != app::KeyMark::None ? kKeyMarkWidth + kKeyMarkGap : 0;
    QString shownName = name;
    QString shownType = type;
    int nameWidth = nameMetrics.horizontalAdvance(shownName);
    int typeWidth = shownType.isEmpty() ? 0 : typeMetrics.horizontalAdvance(shownType);

    // Too narrow for everything: the type gives way first, then the name.
    if (keyWidth + nameWidth + (typeWidth > 0 ? kTypeGap + typeWidth : 0) > available) {
        const int roomForType = available - keyWidth - nameWidth - kTypeGap;
        shownType =
            roomForType > 0 ? typeMetrics.elidedText(type, Qt::ElideRight, roomForType) : QString();
        if (shownType == QStringLiteral("…")) {
            shownType.clear();
        }
        typeWidth = shownType.isEmpty() ? 0 : typeMetrics.horizontalAdvance(shownType);
        if (shownType.isEmpty()) {
            shownName =
                nameMetrics.elidedText(name, Qt::ElideRight, std::max(0, available - keyWidth));
            nameWidth = nameMetrics.horizontalAdvance(shownName);
        }
    }
    const int total = keyWidth + nameWidth + (typeWidth > 0 ? kTypeGap + typeWidth : 0);

    // Centred like a plain header's label, and pushed left rather than under
    // the sort and filter marks.
    int x = content.left() + std::max(0, (content.width() - total) / 2);
    if (x + total > limit) {
        x = std::max(content.left(), limit - total);
    }

    const Palette& palette = ThemeManager::shared().palette();
    const bool hovered = logicalIndex == m_hovered;
    const int baseline =
        rect.top() + ((rect.height() + nameMetrics.ascent() - nameMetrics.descent()) / 2);

    painter->save();
    painter->setClipRect(rect);
    painter->setRenderHint(QPainter::Antialiasing, true);
    if (key != app::KeyMark::None) {
        const QRectF box(x, rect.top(), kKeyMarkWidth, rect.height());
        paintKeyMark(painter, box, key, palette);
        x += keyWidth;
    }
    painter->setFont(nameFace);
    painter->setPen(hovered ? palette.foreground : palette.muted);
    painter->drawText(QPoint(x, baseline), shownName);
    x += nameWidth;
    if (!shownType.isEmpty()) {
        painter->setFont(typeFace);
        // Dimmer than the name: it is read after the name, not instead of it.
        painter->setPen(mix(palette.muted, palette.surface, 0.35F));
        painter->drawText(QPoint(x + kTypeGap, baseline), shownType);
    }
    painter->restore();
}

void GridHeader::setHovered(int section) {
    if (m_hovered == section) {
        return;
    }
    m_hovered = section;
    viewport()->update();
}

void GridHeader::mouseMoveEvent(QMouseEvent* event) {
    QHeaderView::mouseMoveEvent(event);
    setHovered(logicalIndexAt(event->position().toPoint()));
}

void GridHeader::leaveEvent(QEvent* event) {
    QHeaderView::leaveEvent(event);
    setHovered(-1);
}

GridHeader::Marks GridHeader::marksFor(int section) const noexcept {
    return Marks{.sorted = section >= 0 && section == m_sortedColumn,
                 .ascending = m_direction == db::SortDirection::Ascending,
                 .filtered = m_filtered.contains(section)};
}

void GridHeader::paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const {
    const QString type = typeFor(logicalIndex);
    const app::KeyMark key = keyFor(logicalIndex);
    if (type.isEmpty() && key == app::KeyMark::None) {
        // Nothing known yet, or a lookup that failed: exactly what it was.
        QHeaderView::paintSection(painter, rect, logicalIndex);
    } else {
        paintLabelled(painter, rect, logicalIndex, key, type);
    }

    const Marks marks = marksFor(logicalIndex);
    const bool sorted = marks.sorted;
    const bool filtered = marks.filtered;
    const bool hovered = logicalIndex == m_hovered;
    if (!sorted && !filtered && !hovered) {
        return;
    }

    const Palette& palette = ThemeManager::shared().palette();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    // Two slots at the right of the section, the outer one for the sort. The
    // marks never share a slot, so a column that is both sorted and filtered
    // shows both rather than one of them winning silently.
    const QRectF outer(rect.right() - 12.0, rect.top(), 11.0, rect.height());
    const QRectF inner(rect.right() - 23.0, rect.top(), 11.0, rect.height());

    if (sorted) {
        paintArrow(painter, outer, marks.ascending, palette.accent);
    } else if (hovered) {
        paintChevron(painter, outer, palette.muted);
    }
    if (filtered) {
        paintFunnel(painter, sorted || hovered ? inner : outer, palette.accent);
    }

    painter->restore();
}

} // namespace bazashi::ui
