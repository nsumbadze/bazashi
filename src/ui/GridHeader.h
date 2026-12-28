// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHeaderView>
#include <QSet>

#include "app/ColumnFacts.h"
#include "db/api/TableQuery.h"

namespace bazashi::ui {

/// The grid's column header, with the two marks a browse view needs.
///
/// A sorted column carries an arrow and a filtered one a funnel, both drawn
/// here rather than through the stylesheet: styling `QHeaderView::down-arrow`
/// suppresses the base style's drawing of it and leaves nothing behind unless
/// the sheet supplies an image, which is a generated asset and a cache version
/// for two triangles. Painting over the section after the base has drawn it
/// costs neither.
///
/// The chevron on the hovered section is the only advertisement the column
/// menu gets. Without it a header that opens a panel on click is a feature
/// nobody finds.
///
/// Once the catalog has answered, a section also carries a key mark before the
/// name and the column's type after it, smaller and dimmer, on the same line.
/// Both are read from the model's header roles, so the header paints what the
/// model says and a test can ask the model. The marks are painted shapes for
/// the same reason the sort arrow is: no platform glyph and no font to check.
class GridHeader : public QHeaderView {
    Q_OBJECT

public:
    /// The marks one section carries.
    ///
    /// Separated from the drawing because it is the only part with a decision
    /// in it, and because whether two small antialiased polygons land on any
    /// particular pixel turns out to be a property of the Qt version: the same
    /// render assertion passed here and found nothing at all on the 6.4 the CI
    /// runs, three different ways. This is what a test can ask. The shapes
    /// below are checked by looking at them.
    struct Marks {
        bool sorted = false;
        bool ascending = true;
        bool filtered = false;
    };

    explicit GridHeader(QWidget* parent = nullptr);

    [[nodiscard]] Marks marksFor(int section) const noexcept;

    /// The sorted column, or -1 for the server's own order.
    void setSortedColumn(int column, db::SortDirection direction);
    void setFilteredColumns(const QSet<int>& columns);

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override;
    [[nodiscard]] QSize sectionSizeFromContents(int logicalIndex) const override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    /// Room reserved at the right of every section for the marks. Reserved in
    /// the size rather than painted over the text: a column sized to its
    /// contents has no spare pixels, so the arrow would sit on the last
    /// letter of the name.
    static constexpr int kMarkSpace = 22;
    /// The key mark before the name, and the gap after it.
    static constexpr int kKeyMarkWidth = 12;
    static constexpr int kKeyMarkGap = 4;
    /// Between the name and its type.
    static constexpr int kTypeGap = 6;

    [[nodiscard]] QString typeFor(int section) const;
    [[nodiscard]] app::KeyMark keyFor(int section) const;
    [[nodiscard]] QFont nameFont() const;
    [[nodiscard]] QFont typeFont() const;
    /// Room the key mark and the type take beyond the name.
    [[nodiscard]] int factsWidth(int section) const;
    /// Draws the section with its name, key mark and type laid out here
    /// rather than by the style, which knows only about one label.
    void paintLabelled(QPainter* painter,
                       const QRect& rect,
                       int logicalIndex,
                       app::KeyMark key,
                       const QString& type) const;

    void setHovered(int section);

    int m_sortedColumn = -1;
    db::SortDirection m_direction = db::SortDirection::Ascending;
    QSet<int> m_filtered;
    int m_hovered = -1;
};

} // namespace bazashi::ui
