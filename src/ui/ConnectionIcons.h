// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>
#include <QStringList>

/// The small set of glyphs a connection can be marked with.
///
/// Drawn rather than shipped as image files: a handful of geometric shapes
/// stay sharp at every size, follow the theme's colours, and cost no new
/// dependency and no asset pipeline. The set is deliberately short — an icon
/// picker with forty entries is a decision the user has to make instead of a
/// glance that tells them which database they are about to write to.
namespace bazashi::ui::icons {

/// Icon names in the order the picker offers them. The first is the default.
[[nodiscard]] QStringList connectionIconNames();

/// A human-readable label for a name, for the picker and for accessibility.
[[nodiscard]] QString connectionIconLabel(const QString& name);

/// True for a name this build can draw. An unknown name is not an error --
/// a workspace written by a newer release may carry one -- it just falls back.
[[nodiscard]] bool isKnownConnectionIcon(const QString& name);

/// The icon for a name, tinted. An empty or unknown name draws the default,
/// so a connection always has an icon and the sidebar never has a hole in it.
[[nodiscard]] QIcon connectionIcon(const QString& name, const QColor& tint);

/// Whether this name draws something of its own on this machine.
///
/// False for a vendor mark whose glyph the resolved font does not have: those
/// share one drawn fallback, so several names legitimately render identically.
/// On a machine with no Nerd Font -- every CI runner -- that is most of them.
[[nodiscard]] bool isDistinctlyDrawn(const QString& name);

/// The same glyph at one exact size, drawn rather than scaled.
///
/// QIcon only carries the sizes it was given and upscales anything larger from
/// the biggest it has, which turned a 52px mark into a blurry 32px one. Paths
/// have no such limit, so a mark asks for its size directly.
[[nodiscard]] QPixmap connectionPixmap(const QString& name, const QColor& tint, int size);

} // namespace bazashi::ui::icons
