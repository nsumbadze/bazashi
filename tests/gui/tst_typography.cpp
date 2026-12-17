// SPDX-License-Identifier: GPL-3.0-or-later
//
// The monospace font on a machine without a Nerd Font -- which is every stock
// Ubuntu. This process starts fontconfig with no font directories at all, so
// what it resolves is what the application brings with it and nothing else.

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>

#include "support/TestSupport.h"
#include "ui/Theme.h"

using namespace bazashi::ui;

namespace {

/// Every Nerd Font code point the interface source draws: `U''` escapes
/// and literal private-use characters between `U'` and `'`. Read from the
/// source rather than listed here, so a new icon cannot be added without
/// this test checking it.
QList<char32_t> codePointsTheInterfaceDraws() {
    QSet<char32_t> found;
    static const QRegularExpression escaped(QStringLiteral(R"RX(U'\\u([0-9A-Fa-f]{4})')RX"));
    static const QRegularExpression literal(QStringLiteral("U'(.)'"));
    QDirIterator walk(QStringLiteral(BAZASHI_SOURCE_DIR "/src/ui"),
                      {QStringLiteral("*.cpp"), QStringLiteral("*.h")},
                      QDir::Files);
    while (walk.hasNext()) {
        QFile file(walk.next());
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QString text = QString::fromUtf8(file.readAll());
        const auto isPrivateUse = [](char32_t point) { return point >= 0xE000 && point <= 0xF8FF; };
        for (auto it = escaped.globalMatch(text); it.hasNext();) {
            const auto point = static_cast<char32_t>(it.next().captured(1).toUInt(nullptr, 16));
            if (isPrivateUse(point)) {
                found.insert(point);
            }
        }
        for (auto it = literal.globalMatch(text); it.hasNext();) {
            const QList<uint> points = it.next().captured(1).toUcs4();
            if (points.size() == 1 && isPrivateUse(points.front())) {
                found.insert(points.front());
            }
        }
    }
    QList<char32_t> sorted(found.begin(), found.end());
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

} // namespace

class TestTypography : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void theBundledFontIsUsedWhenTheSystemHasNoNerdFont();
    void everyIconTheInterfaceDrawsIsInTheFont();
    void anInstalledNerdFontWins();
    void theInterfaceFontIsTheOneOmarchyGivesQt();
};

void TestTypography::initTestCase() {
    // Hermetic, or the first test proves nothing: on a machine with a Nerd
    // Font installed it would pass without the bundled one.
    const QStringList families = QFontDatabase::families();
    for (const QString& family : families) {
        QVERIFY2(!family.contains(QStringLiteral("Nerd Font"), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("%1 is installed; this test needs a system "
                                           "without one")
                                .arg(family)));
    }
}

void TestTypography::theBundledFontIsUsedWhenTheSystemHasNoNerdFont() {
    const Typography& type = Typography::shared();
    QCOMPARE(type.monoFamily, QString::fromLatin1(Typography::kBundledMonoFamily));
    QVERIFY(type.monoHasNerdGlyphs);

    // Resolves to itself, not to a substitute Qt picked silently.
    QCOMPARE(QFontInfo(QFont(type.monoFamily)).family(), type.monoFamily);

    // The four faces Omarchy installs, so bold and italic cells are drawn,
    // not synthesised.
    const QStringList styles = QFontDatabase::styles(type.monoFamily);
    for (const QString& style : {QStringLiteral("Regular"),
                                 QStringLiteral("Bold"),
                                 QStringLiteral("Italic"),
                                 QStringLiteral("Bold Italic")}) {
        QVERIFY2(styles.contains(style), qPrintable(styles.join(QStringLiteral(", "))));
    }
}

void TestTypography::everyIconTheInterfaceDrawsIsInTheFont() {
    const QList<char32_t> points = codePointsTheInterfaceDraws();
    // Sixteen when this was written. Fewer means the scan stopped matching
    // the source, and the loop below would be checking nothing.
    QVERIFY2(points.size() >= 16, qPrintable(QString::number(points.size())));

    const Typography& type = Typography::shared();
    QStringList missing;
    for (const char32_t point : points) {
        if (!type.hasGlyph(point) ||
            type.glyphOr(point, QStringLiteral("fallback")) == QStringLiteral("fallback")) {
            missing.append(
                QStringLiteral("U+%1").arg(static_cast<uint>(point), 4, 16, QLatin1Char('0')));
        }
    }
    QVERIFY2(missing.isEmpty(), qPrintable(missing.join(QStringLiteral(", "))));
}

void TestTypography::anInstalledNerdFontWins() {
    const QString jetbrains = QString::fromLatin1(Typography::kBundledMonoFamily);
    const QString caskaydia = QStringLiteral("CaskaydiaMono Nerd Font");

    // On Omarchy, fontconfig's `monospace` is the font the user chose, and the
    // grid follows the terminal.
    QCOMPARE(Typography::pickNerdMonospace(
                 {QStringLiteral("DejaVu Sans Mono"), jetbrains, caskaydia}, caskaydia),
             caskaydia);
    // Any installed Nerd Font, even when fontconfig does not name it.
    QCOMPARE(Typography::pickNerdMonospace({caskaydia}, QStringLiteral("DejaVu Sans Mono")),
             caskaydia);
    // Omarchy's default before the others it offers.
    QCOMPARE(
        Typography::pickNerdMonospace({caskaydia, jetbrains}, QStringLiteral("DejaVu Sans Mono")),
        jetbrains);
    // A symbols-only patch is not a text face.
    QCOMPARE(Typography::pickNerdMonospace({QStringLiteral("Symbols Nerd Font Mono")},
                                           QStringLiteral("Symbols Nerd Font Mono")),
             QString());
    // Nothing installed means the caller registers the bundled copy.
    QCOMPARE(Typography::pickNerdMonospace({QStringLiteral("DejaVu Sans Mono")},
                                           QStringLiteral("DejaVu Sans Mono")),
             QString());
}

void TestTypography::theInterfaceFontIsTheOneOmarchyGivesQt() {
    // Omarchy's qtengine config names Adwaita Sans for every Qt application.
    QCOMPARE(
        Typography::pickInterface(
            {QStringLiteral("Inter"), QStringLiteral("Noto Sans"), QStringLiteral("Adwaita Sans")}),
        QStringLiteral("Adwaita Sans"));
    QCOMPARE(
        Typography::pickInterface({QStringLiteral("Noto Sans"), QStringLiteral("DejaVu Sans")}),
        QStringLiteral("Noto Sans"));
    QCOMPARE(Typography::pickInterface({}), QString());
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;

    // A fontconfig with no font directories: a system with no fonts at all,
    // and so certainly without a Nerd Font. Set before QApplication, which is
    // when fontconfig reads it.
    QTemporaryDir fontconfig;
    if (!fontconfig.isValid()) {
        return 1;
    }
    const QString configPath = fontconfig.path() + QStringLiteral("/fonts.conf");
    QFile config(configPath);
    if (!config.open(QIODevice::WriteOnly)) {
        return 1;
    }
    config.write("<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">\n"
                 "<fontconfig><cachedir>" +
                 QFile::encodeName(fontconfig.path()) + "/cache</cachedir></fontconfig>\n");
    config.close();
    qputenv("FC_CONFIG_FILE", QFile::encodeName(configPath));

    QApplication app(argc, argv);
    TestTypography testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_typography.moc"
