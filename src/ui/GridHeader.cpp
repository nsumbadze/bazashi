// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/GridHeader.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>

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
    QSize size = QHeaderView::sectionSizeFromContents(logicalIndex);
    size.setWidth(size.width() + kMarkSpace);
    return size;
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
    QHeaderView::paintSection(painter, rect, logicalIndex);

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
