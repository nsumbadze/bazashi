// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace bazashi::ui {

struct Palette;

/// The handful of small images a Qt stylesheet insists on.
///
/// Styling a subcontrol — `QComboBox::drop-down`, `QCheckBox::indicator` —
/// stops the underlying style from drawing it, and the *only* way a stylesheet
/// can put something back is `image: url(...)`. There is no colour property
/// for an arrow. Shipping PNGs would freeze them at one colour while the rest
/// of the interface follows the Omarchy theme, so they are drawn at runtime in
/// the theme's own colours and cached on disk for the stylesheet to point at.
///
/// Regenerated whenever the palette changes; the file names carry a hash of
/// the colours so a stale theme cannot leave the wrong arrow behind.
class StyleAssets {
public:
    /// Renders the set for this palette and returns the directory holding it.
    /// Empty when the cache directory could not be written, in which case the
    /// caller simply omits the image rules and Qt draws its own.
    [[nodiscard]] static QString ensureFor(const Palette& palette);

    /// A path for the stylesheet, forward-slashed and url()-ready. Empty when
    /// generation failed.
    [[nodiscard]] static QString path(const QString& directory, const QString& name);
};

} // namespace bazashi::ui
