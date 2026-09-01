// SPDX-License-Identifier: GPL-3.0-or-later
//
// Layering is mostly enforced by CMake linkage, but not entirely: libpq has to
// be a PUBLIC dependency of bazashi_db, because PgSession.h owns a PGconn, and
// that makes the include path reachable from bazashi_ui transitively. Linkage
// cannot express "you may link this but must not include it", so this test
// does, by reading the sources.
//
// The alternative was a documented convention. Conventions about include
// hygiene last until the first hurried afternoon.

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTest>

#include "support/TestSupport.h"

namespace {

struct Rule {
    const char* layer;           ///< Directory under src/, e.g. "core".
    QList<QByteArray> forbidden; ///< Include text that must not appear.
    const char* because;
};

QStringList sourcesIn(const QString& layerDir) {
    QStringList files;
    QDirIterator it(layerDir,
                    {QStringLiteral("*.h"), QStringLiteral("*.cpp")},
                    QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        files.append(it.next());
    }
    return files;
}

} // namespace

class TestLayering : public QObject {
    Q_OBJECT

private slots:
    void sourceTreeIsPresent();
    void layersDoNotIncludeAcrossTheirBoundary();
    void everySourceFileCarriesAnSpdxHeader();
    void noProductNameIsHardcodedOutsideBranding();
    void noSourceFileSitsOutsideTheSourceTree();
    void everySourceFileIsInATarget();
};

void TestLayering::sourceTreeIsPresent() {
    // If the source root is wrong every other check in this file silently
    // passes by inspecting nothing.
    const QString root = QStringLiteral(BAZASHI_SOURCE_DIR) + QStringLiteral("/src");
    QVERIFY2(QDir(root).exists(), qPrintable(root));
    QVERIFY(!sourcesIn(root + QStringLiteral("/core")).isEmpty());
    QVERIFY(!sourcesIn(root + QStringLiteral("/db")).isEmpty());
    QVERIFY(!sourcesIn(root + QStringLiteral("/ui")).isEmpty());
}

void TestLayering::layersDoNotIncludeAcrossTheirBoundary() {
    const QString root = QStringLiteral(BAZASHI_SOURCE_DIR) + QStringLiteral("/src");

    const QList<Rule> rules = {
        {"core",
         {"<libpq-fe.h>",
          "<sqlite3.h>",
          "<libsecret/",
          "<QWidget>",
          "<QApplication>",
          "<QtWidgets",
          "\"db/",
          "\"ui/",
          "\"app/"},
         "core is pure logic: unit-testable with no database and no display"},
        {"db",
         {"<QWidget>", "<QApplication>", "<QtWidgets", "\"ui/", "\"app/"},
         "db knows nothing about the interface it is displayed in"},
        {"ui",
         {"<libpq-fe.h>", "<sqlite3.h>", "<libsecret/", "\"db/pg/"},
         "ui must never touch a PGconn; it talks to app, which owns sessions"},
    };

    for (const Rule& rule : rules) {
        const QString layerDir = root + QLatin1Char('/') + QString::fromUtf8(rule.layer);
        for (const QString& file : sourcesIn(layerDir)) {
            QFile source(file);
            QVERIFY2(source.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(file));
            const QByteArray contents = source.readAll();

            for (const QByteArray& forbidden : rule.forbidden) {
                const QByteArray needle = QByteArray("#include ") + forbidden;
                QVERIFY2(!contents.contains(needle),
                         qPrintable(QStringLiteral("%1 includes %2 -- %3")
                                        .arg(QDir(root).relativeFilePath(file),
                                             QString::fromUtf8(forbidden),
                                             QString::fromUtf8(rule.because))));
            }
        }
    }
}

void TestLayering::everySourceFileCarriesAnSpdxHeader() {
    const QString root = QStringLiteral(BAZASHI_SOURCE_DIR) + QStringLiteral("/src");
    const QByteArray expected("// SPDX-License-Identifier: GPL-3.0-or-later");

    for (const QString& file : sourcesIn(root)) {
        QFile source(file);
        QVERIFY2(source.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(file));
        const QByteArray firstLine = source.readLine().trimmed();
        QVERIFY2(firstLine == expected,
                 qPrintable(QStringLiteral("%1 is missing its SPDX header")
                                .arg(QDir(root).relativeFilePath(file))));
    }
}

void TestLayering::noProductNameIsHardcodedOutsideBranding() {
    // cmake/Branding.cmake exists so that renaming the product is a one-line
    // change. A literal display name in a widget quietly undoes that, and
    // nobody notices until the rename.
    const QString root = QStringLiteral(BAZASHI_SOURCE_DIR) + QStringLiteral("/src");
    const QRegularExpression displayName(QStringLiteral("\"[^\"]*Bazashi[^\"]*\""));

    for (const QString& file : sourcesIn(root)) {
        QFile source(file);
        QVERIFY2(source.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(file));
        const QString contents = QString::fromUtf8(source.readAll());

        const auto match = displayName.match(contents);
        QVERIFY2(!match.hasMatch(),
                 qPrintable(QStringLiteral("%1 contains the literal %2; use branding.h")
                                .arg(QDir(root).relativeFilePath(file), match.captured(0))));
    }
}

void TestLayering::noSourceFileSitsOutsideTheSourceTree() {
    // Two stale copies of DbIoPool once sat at the repository root, committed
    // by accident and compiled by nothing. They survived four days because
    // nothing looked: the formatter scans src and tests, and clang-tidy only
    // sees files the build knows about. A file no tool reads is a file that
    // rots while looking authoritative to anyone browsing the repository.
    const QDir root(QStringLiteral(BAZASHI_SOURCE_DIR));
    const QStringList strays =
        root.entryList({QStringLiteral("*.cpp"), QStringLiteral("*.h")}, QDir::Files);

    QVERIFY2(strays.isEmpty(),
             qPrintable(QStringLiteral("source files outside src/ and tests/: %1")
                            .arg(strays.join(QStringLiteral(", ")))));
}

void TestLayering::everySourceFileIsInATarget() {
    // A .cpp that no CMakeLists names is compiled by nothing. It looks like
    // working code, it is edited like working code, and clang-tidy never sees
    // it because tidy only visits what the build visits. Two of them survived
    // four days in this repository before anyone noticed.
    const QDir root(QStringLiteral(BAZASHI_SOURCE_DIR));

    QStringList lists;
    QDirIterator listWalk(root.filePath(QStringLiteral("src")),
                          {QStringLiteral("CMakeLists.txt")},
                          QDir::Files,
                          QDirIterator::Subdirectories);
    while (listWalk.hasNext()) {
        QFile file(listWalk.next());
        if (file.open(QIODevice::ReadOnly)) {
            lists.append(QString::fromUtf8(file.readAll()));
        }
    }
    QFile top(root.filePath(QStringLiteral("src/CMakeLists.txt")));
    QVERIFY2(!lists.isEmpty(), "no CMakeLists were found; this would check nothing");

    const QString everything = lists.join(QLatin1Char('\n'));

    QStringList orphans;
    QDirIterator walk(root.filePath(QStringLiteral("src")),
                      {QStringLiteral("*.cpp")},
                      QDir::Files,
                      QDirIterator::Subdirectories);
    while (walk.hasNext()) {
        const QFileInfo info(walk.next());
        if (!everything.contains(info.fileName())) {
            orphans.append(root.relativeFilePath(info.absoluteFilePath()));
        }
    }

    QVERIFY2(
        orphans.isEmpty(),
        qPrintable(
            QStringLiteral("compiled by nothing: %1").arg(orphans.join(QStringLiteral(", ")))));
}

QTEST_GUILESS_MAIN(TestLayering)
#include "tst_layering.moc"
