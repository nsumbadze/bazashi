// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/AppStyle.h"

#include <QPainter>
#include <QPainterPath>
#include <QStyleFactory>
#include <QStyleOption>

#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// A chevron, drawn as two strokes rather than a filled triangle: it reads as
/// lighter, which is what keeps a form of six fields from looking like a
/// control panel.
void drawChevron(QPainter* painter, const QRect& rect, const QColor& color, int direction) {
    const QPointF centre = QRectF(rect).center();
    const qreal reach = std::min(rect.width(), rect.height()) * 0.22;

    QPainterPath path;
    switch (direction) {
    case 0: // down
        path.moveTo(centre.x() - reach, centre.y() - (reach * 0.5));
        path.lineTo(centre.x(), centre.y() + (reach * 0.5));
        path.lineTo(centre.x() + reach, centre.y() - (reach * 0.5));
        break;
    case 1: // up
        path.moveTo(centre.x() - reach, centre.y() + (reach * 0.5));
        path.lineTo(centre.x(), centre.y() - (reach * 0.5));
        path.lineTo(centre.x() + reach, centre.y() + (reach * 0.5));
        break;
    case 2: // right
        path.moveTo(centre.x() - (reach * 0.5), centre.y() - reach);
        path.lineTo(centre.x() + (reach * 0.5), centre.y());
        path.lineTo(centre.x() - (reach * 0.5), centre.y() + reach);
        break;
    default: // left
        path.moveTo(centre.x() + (reach * 0.5), centre.y() - reach);
        path.lineTo(centre.x() - (reach * 0.5), centre.y());
        path.lineTo(centre.x() + (reach * 0.5), centre.y() + reach);
        break;
    }

    QPen pen(color, 1.4);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::MiterJoin);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(path);
    painter->restore();
}

} // namespace

AppStyle::AppStyle()
    : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

int AppStyle::styleHint(StyleHint hint,
                        const QStyleOption* option,
                        const QWidget* widget,
                        QStyleHintReturn* returnData) const {
    switch (hint) {
    case SH_DialogButtonBox_ButtonsHaveIcons:
        // A floppy disk on Save and a red cross on Cancel, in an application
        // whose entire visual language is two colours and a hairline.
    case SH_ComboBox_Popup:
        // A list under the field, not a menu over it: the popup then inherits
        // the list styling the rest of the application already uses.
        return 0;
    case SH_ItemView_ShowDecorationSelected:
        return 1;
    default:
        break;
    }
    return QProxyStyle::styleHint(hint, option, widget, returnData);
}

int AppStyle::pixelMetric(PixelMetric metric,
                          const QStyleOption* option,
                          const QWidget* widget) const {
    switch (metric) {
    case PM_IndicatorWidth:
    case PM_IndicatorHeight:
    case PM_ExclusiveIndicatorWidth:
    case PM_ExclusiveIndicatorHeight:
    case PM_ButtonIconSize:
    case PM_SmallIconSize:
        // One size for every small square in the interface: checkboxes, radio
        // buttons and the icons inside buttons all line up at 14px.
        return 14;
    case PM_MenuButtonIndicator:
        return 18;
    default:
        break;
    }
    return QProxyStyle::pixelMetric(metric, option, widget);
}

void AppStyle::drawPrimitive(PrimitiveElement element,
                             const QStyleOption* option,
                             QPainter* painter,
                             const QWidget* widget) const {
    const Palette& theme = ThemeManager::shared().palette();
    const bool enabled = (option->state & State_Enabled) != 0;
    const QColor ink = enabled ? theme.foreground : theme.muted;

    switch (element) {
    case PE_IndicatorArrowDown:
        drawChevron(painter, option->rect, enabled ? theme.muted : theme.border, 0);
        return;
    case PE_IndicatorArrowUp:
        drawChevron(painter, option->rect, enabled ? theme.muted : theme.border, 1);
        return;
    case PE_IndicatorArrowRight:
        drawChevron(painter, option->rect, theme.muted, 2);
        return;
    case PE_IndicatorArrowLeft:
        drawChevron(painter, option->rect, theme.muted, 3);
        return;

    case PE_IndicatorSpinDown:
        drawChevron(painter, option->rect, enabled ? theme.muted : theme.border, 0);
        return;
    case PE_IndicatorSpinUp:
        drawChevron(painter, option->rect, enabled ? theme.muted : theme.border, 1);
        return;

    case PE_IndicatorBranch: {
        // Only the expander itself; the rest of the branch column stays blank
        // rather than growing the dotted elbows the platform style draws.
        if ((option->state & State_Children) == 0) {
            return;
        }
        drawChevron(painter, option->rect, theme.muted, (option->state & State_Open) != 0 ? 0 : 2);
        return;
    }

    // Both, deliberately. An item view does not draw PE_IndicatorCheckBox --
    // it draws PE_IndicatorItemViewItemCheck -- so a ticked row in the
    // database picker got whatever the platform drew while every real
    // QCheckBox got ours. The two marks did not even mean the same thing.
    case PE_IndicatorItemViewItemCheck:
    case PE_IndicatorCheckBox: {
        const QRect box = option->rect.adjusted(1, 1, -1, -1);
        const bool on = (option->state & State_On) != 0;
        const bool partial = (option->state & State_NoChange) != 0;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, false);
        // See StyleAssets: the border colour is meant to be invisible.
        painter->setPen(QPen(on ? theme.accent : theme.muted, 1));
        painter->setBrush(on ? QBrush(theme.accent) : Qt::NoBrush);
        painter->drawRect(box);

        if (on || partial) {
            painter->setRenderHint(QPainter::Antialiasing, true);
            QPen tick(theme.background, 1.8);
            tick.setCapStyle(Qt::RoundCap);
            tick.setJoinStyle(Qt::MiterJoin);
            painter->setPen(tick);
            const QRectF inner = QRectF(box).adjusted(3, 3, -3, -3);
            if (partial) {
                painter->drawLine(QPointF(inner.left(), inner.center().y()),
                                  QPointF(inner.right(), inner.center().y()));
            } else {
                QPainterPath path;
                path.moveTo(inner.left(), inner.center().y());
                path.lineTo(inner.center().x() - (inner.width() * 0.08), inner.bottom());
                path.lineTo(inner.right(), inner.top());
                painter->drawPath(path);
            }
        }
        painter->restore();
        return;
    }

    case PE_IndicatorRadioButton: {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const QRectF circle = QRectF(option->rect).adjusted(1.5, 1.5, -1.5, -1.5);
        const bool on = (option->state & State_On) != 0;
        painter->setPen(QPen(on ? theme.accent : theme.muted, 1));
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(circle);
        if (on) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(theme.accent);
            painter->drawEllipse(circle.adjusted(3, 3, -3, -3));
        }
        painter->restore();
        return;
    }

    default:
        break;
    }

    Q_UNUSED(ink);
    QProxyStyle::drawPrimitive(element, option, painter, widget);
}

} // namespace bazashi::ui
