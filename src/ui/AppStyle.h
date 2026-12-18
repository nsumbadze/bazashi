// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QProxyStyle>

namespace bazashi::ui {

/// Draws the small controls that a stylesheet cannot reach.
///
/// Qt stylesheets can only replace an arrow, a checkbox tick or a tree branch
/// with an *image file*, which would mean shipping PNGs that cannot follow the
/// theme. Left unstyled, the platform style draws them instead: that is where
/// the floppy-disk icon on Save, the red cross on Cancel, the pair of grey
/// blocks beside a spin box and the boxed +/- in the tree came from. All of
/// them ignored the palette and none of them belonged.
///
/// So they are drawn here, with QPainter, in the theme's own colours. Only the
/// primitives that were wrong are overridden; everything else falls through to
/// the platform style.
class AppStyle : public QProxyStyle {
    Q_OBJECT

public:
    /// Always on top of Fusion, which is the style Omarchy gives Qt
    /// applications (config/qtengine/config.json).
    ///
    /// Not on top of whatever the desktop would pick: QProxyStyle's default
    /// base follows QT_STYLE_OVERRIDE and the platform theme's style list, so
    /// the same build drew its frames and scroll bars with Breeze, Kvantum or
    /// Windows depending on where it ran.
    AppStyle();

    void drawPrimitive(PrimitiveElement element,
                       const QStyleOption* option,
                       QPainter* painter,
                       const QWidget* widget = nullptr) const override;

    [[nodiscard]] int styleHint(StyleHint hint,
                                const QStyleOption* option = nullptr,
                                const QWidget* widget = nullptr,
                                QStyleHintReturn* returnData = nullptr) const override;

    [[nodiscard]] int pixelMetric(PixelMetric metric,
                                  const QStyleOption* option = nullptr,
                                  const QWidget* widget = nullptr) const override;
};

} // namespace bazashi::ui
