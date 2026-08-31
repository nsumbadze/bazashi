// SPDX-License-Identifier: GPL-3.0-or-later
//
// The icons are drawn rather than loaded, so nothing else in the suite would
// notice a glyph that renders as an empty square or as a copy of its
// neighbour. Both are exactly the failures a hand-written path table produces.

#include <QApplication>
#include <QImage>
#include <QSet>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/ConnectionIcons.h"
#include "ui/Theme.h"

using namespace bazashi::ui;

namespace {

QImage rendered(const QString& name, const QColor& tint, int size = 32) {
    return icons::connectionIcon(name, tint).pixmap(size, size).toImage();
}

/// How many pixels the glyph actually covers.
int inkedPixels(const QImage& image) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) > 0) {
                ++count;
            }
        }
    }
    return count;
}

} // namespace

class TestConnectionIcons : public QObject {
    Q_OBJECT

private slots:
    void init();

    void theSetIsNotEmptyAndEveryNameIsKnown();
    void everyGlyphActuallyDrawsSomething();
    void noTwoGlyphsAreTheSameDrawing();
    void anUnknownOrEmptyNameFallsBackToTheDefault();
    void theTintIsTheColourTheGlyphIsDrawnIn();
    void everyNameHasALabel();
};

void TestConnectionIcons::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestConnectionIcons::theSetIsNotEmptyAndEveryNameIsKnown() {
    const QStringList names = icons::connectionIconNames();
    QVERIFY(!names.isEmpty());
    for (const QString& name : names) {
        QVERIFY2(icons::isKnownConnectionIcon(name), qPrintable(name));
    }
    QVERIFY(!icons::isKnownConnectionIcon(QStringLiteral("no-such-icon")));
    QVERIFY(!icons::isKnownConnectionIcon(QString()));
}

void TestConnectionIcons::everyGlyphActuallyDrawsSomething() {
    for (const QString& name : icons::connectionIconNames()) {
        const QImage image = rendered(name, Qt::white);
        QVERIFY2(!image.isNull(), qPrintable(name));
        const int inked = inkedPixels(image);
        // A 32x32 box is 1024 pixels. A glyph covering under a twentieth of it
        // is a path that failed to close; one covering all of it is a filled
        // square where a shape should be.
        QVERIFY2(inked > 50, qPrintable(QStringLiteral("%1 drew %2 pixels").arg(name).arg(inked)));
        QVERIFY2(inked < 1000,
                 qPrintable(QStringLiteral("%1 drew %2 pixels").arg(name).arg(inked)));
    }
}

void TestConnectionIcons::noTwoGlyphsAreTheSameDrawing() {
    // A picker whose entries look identical is a picker with a copy-paste bug
    // in it, and the user is the one who finds out.
    //
    // Vendor marks are font glyphs and fall back to one shared drawing when the
    // font has none -- the case on any machine without a Nerd Font, including
    // every CI runner. Identical drawings are correct there, so the claim
    // applies only to what this machine can actually draw distinctly.
    QSet<QByteArray> seen;
    int checked = 0;
    for (const QString& name : icons::connectionIconNames()) {
        if (!icons::isDistinctlyDrawn(name)) {
            continue;
        }
        const QImage image = rendered(name, Qt::white);
        QByteArray key(reinterpret_cast<const char*>(image.constBits()),
                       static_cast<qsizetype>(image.sizeInBytes()));
        QVERIFY2(!seen.contains(key),
                 qPrintable(QStringLiteral("%1 duplicates another glyph").arg(name)));
        seen.insert(key);
        ++checked;
    }

    // The drawn shapes are always distinct regardless of fonts, so finding
    // fewer than those means this inspected nothing.
    QVERIFY2(checked >= 8, qPrintable(QStringLiteral("only %1 glyphs checked").arg(checked)));
}

void TestConnectionIcons::anUnknownOrEmptyNameFallsBackToTheDefault() {
    // A workspace written by a newer release can carry a name this build has
    // never heard of. That is not an error, and it must not leave a hole in
    // the sidebar where every other row has an icon.
    const QImage fallback = rendered(icons::connectionIconNames().first(), Qt::white);
    QCOMPARE(rendered(QString(), Qt::white), fallback);
    QCOMPARE(rendered(QStringLiteral("from-the-future"), Qt::white), fallback);
}

void TestConnectionIcons::theTintIsTheColourTheGlyphIsDrawnIn() {
    // Production connections are red in the sidebar for the same reason they
    // are red everywhere else, so the tint has to reach the pixels.
    const QColor production = Palette::productionAccent();
    const QImage image = rendered(QStringLiteral("database"), production);

    bool found = false;
    for (int y = 0; y < image.height() && !found; ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QRgb pixel = image.pixel(x, y);
            if (qAlpha(pixel) == 255 && qRed(pixel) == production.red() &&
                qGreen(pixel) == production.green() && qBlue(pixel) == production.blue()) {
                found = true;
                break;
            }
        }
    }
    QVERIFY(found);

    // And a different tint is a different drawing.
    QVERIFY(rendered(QStringLiteral("database"), production) !=
            rendered(QStringLiteral("database"), Palette::developmentAccent()));
}

void TestConnectionIcons::everyNameHasALabel() {
    for (const QString& name : icons::connectionIconNames()) {
        QVERIFY2(!icons::connectionIconLabel(name).isEmpty(), qPrintable(name));
    }
    // The fallback is labelled too, so the picker never shows a blank row.
    QVERIFY(!icons::connectionIconLabel(QStringLiteral("unknown")).isEmpty());
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestConnectionIcons testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_connectionicons.moc"
