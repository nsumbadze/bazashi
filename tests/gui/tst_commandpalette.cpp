// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two claims are being defended here. First, that the menu bar, the shortcuts
// and the palette are generated from one registry, so a command cannot exist
// in one and be missing from another. Second, that enablement is re-asked when
// the context moves, rather than frozen at the moment the menus were built.

#include <QAction>
#include <QApplication>
#include <QImage>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QSet>
#include <QSignalSpy>
#include <QTest>

#include "app/CommandRegistry.h"
#include "support/TestSupport.h"
#include "ui/CommandPalette.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
#include "ui/Theme.h"

using bazashi::app::Command;
using bazashi::app::CommandCategory;
using bazashi::app::CommandRegistry;
using bazashi::ui::CommandPalette;
using bazashi::ui::MainWindow;

namespace {

QStringList actionTitlesIn(const QMenuBar* bar) {
    QStringList titles;
    for (QAction* menuAction : bar->actions()) {
        if (const QMenu* menu = menuAction->menu()) {
            for (const QAction* action : menu->actions()) {
                if (!action->isSeparator()) {
                    titles.append(action->text());
                }
            }
        }
    }
    return titles;
}

const QAction* actionWithText(const QMenuBar* bar, const QString& text) {
    for (QAction* menuAction : bar->actions()) {
        if (const QMenu* menu = menuAction->menu()) {
            for (const QAction* action : menu->actions()) {
                if (action->text() == text) {
                    return action;
                }
            }
        }
    }
    return nullptr;
}

} // namespace

class TestCommandPalette : public QObject {
    Q_OBJECT

private slots:
    void init();

    void everyRegisteredCommandReachesTheMenuBar();
    void everyRegisteredCommandReachesThePalette();
    void shortcutsComeFromTheRegistry();
    void commandsThatNeedAConnectionStartDisabled();
    void aContextChangeReEvaluatesMenuEnablement();
    void theFilterRanksTheBestMatchFirst();
    void aFilterThatMatchesNothingSelectsNothing();
    void disabledCommandsAreListedButNotSelectable();
    void enterInvokesTheHighlightedCommand();
    void invokingThroughThePaletteRespectsEnablement();
    void thePaletteRebuildsWhenTheContextChangesWhileOpen();
    void theRowsAreActuallyPainted();
    void tabsCanBeReachedFromTheKeyboard();
    void theConsoleAnswersToEveryBindingItAdvertises();
    void transactionCommandsFollowTheConnectionNotTheTab();
};

void TestCommandPalette::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestCommandPalette::everyRegisteredCommandReachesTheMenuBar() {
    MainWindow window;
    const QStringList titles = actionTitlesIn(window.menuBar());
    QVERIFY(!window.commands().commands().empty());

    for (const Command& command : window.commands().commands()) {
        QVERIFY2(
            titles.contains(command.title),
            qPrintable(QStringLiteral("%1 is registered but has no menu entry").arg(command.id)));
    }
    // And nothing reached the menus that the registry does not know about.
    QCOMPARE(titles.size(), static_cast<qsizetype>(window.commands().commands().size()));
}

void TestCommandPalette::everyRegisteredCommandReachesThePalette() {
    MainWindow window;
    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();
    QVERIFY(palette != nullptr);

    QStringList expected;
    for (const Command& command : window.commands().commands()) {
        expected.append(command.id);
    }
    QStringList listed = palette->visibleCommandIds();
    expected.sort();
    listed.sort();
    QCOMPARE(listed, expected);
}

void TestCommandPalette::shortcutsComeFromTheRegistry() {
    MainWindow window;
    const Command* run = window.commands().find(QStringLiteral("query.run"));
    QVERIFY(run != nullptr);
    QCOMPARE(run->defaultShortcut, QStringLiteral("Ctrl+Return"));

    const QAction* action = actionWithText(window.menuBar(), run->title);
    QVERIFY(action != nullptr);
    QCOMPARE(action->shortcut(),
             QKeySequence::fromString(run->defaultShortcut, QKeySequence::PortableText));

    const Command* palette = window.commands().find(QStringLiteral("view.commandPalette"));
    QVERIFY(palette != nullptr);
    QCOMPARE(QKeySequence::fromString(palette->defaultShortcut, QKeySequence::PortableText),
             QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
}

void TestCommandPalette::commandsThatNeedAConnectionStartDisabled() {
    // A fresh window has no connection and no tab, so Run, Cancel, New tab and
    // Close tab have nothing to act on. Their shortcuts must be dead too --
    // that is what disabling the QAction buys, and why enablement is not
    // merely a grey label.
    MainWindow window;
    for (const char* id : {"query.run", "query.cancel", "query.newConsole", "query.closeTab"}) {
        const QString commandId = QString::fromUtf8(id);
        QVERIFY2(!window.commands().isEnabled(commandId), id);

        const Command* command = window.commands().find(commandId);
        QVERIFY(command != nullptr);
        const QAction* action = actionWithText(window.menuBar(), command->title);
        QVERIFY(action != nullptr);
        QVERIFY2(!action->isEnabled(), id);
    }

    // The two that always apply stay available with nothing open, or the
    // window would offer the user no way forward at all.
    QVERIFY(window.commands().isEnabled(QStringLiteral("connection.new")));
    QVERIFY2(!window.commands().isEnabled(QStringLiteral("connection.properties")),
             "there is no connection to show properties for");
    QVERIFY(window.commands().isEnabled(QStringLiteral("view.commandPalette")));
}

void TestCommandPalette::aContextChangeReEvaluatesMenuEnablement() {
    MainWindow window;
    const Command* closeTab = window.commands().find(QStringLiteral("query.closeTab"));
    QVERIFY(closeTab != nullptr);
    const QAction* action = actionWithText(window.menuBar(), closeTab->title);
    QVERIFY(action != nullptr);
    QVERIFY(!action->isEnabled());

    // A tab with no connection: enough to make Close tab meaningful and to
    // leave Run disabled, which is the pair that proves the rules are separate.
    window.addQueryTab(nullptr);
    QVERIFY(window.commands().isEnabled(QStringLiteral("query.closeTab")));
    QVERIFY(action->isEnabled());
    QVERIFY(!window.commands().isEnabled(QStringLiteral("query.run")));

    QVERIFY(window.commands().invoke(QStringLiteral("query.closeTab")));
    QCOMPARE(window.tabCount(), 0);
    QVERIFY(!action->isEnabled());
}

void TestCommandPalette::theFilterRanksTheBestMatchFirst() {
    MainWindow window;
    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();

    palette->setFilter(QStringLiteral("cp"));
    QCOMPARE(palette->currentCommandId(), QStringLiteral("view.commandPalette"));

    palette->setFilter(QStringLiteral("new conn"));
    QCOMPARE(palette->currentCommandId(), QStringLiteral("connection.new"));

    palette->setFilter(QStringLiteral("quit"));
    QCOMPARE(palette->currentCommandId(), QStringLiteral("connection.quit"));
}

void TestCommandPalette::aFilterThatMatchesNothingSelectsNothing() {
    MainWindow window;
    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();

    palette->setFilter(QStringLiteral("zzzzzzzz"));
    QVERIFY(palette->visibleCommandIds().isEmpty());
    QVERIFY(palette->currentCommandId().isEmpty());
    QVERIFY(!palette->acceptCurrent());
}

void TestCommandPalette::disabledCommandsAreListedButNotSelectable() {
    // Hiding them would make an existing command look as though it does not
    // exist, which is the one thing a search over every command must not do.
    MainWindow window;
    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();

    palette->setFilter(QStringLiteral("run"));
    QVERIFY(palette->visibleCommandIds().contains(QStringLiteral("query.run")));
    QVERIFY(!window.commands().isEnabled(QStringLiteral("query.run")));
    QVERIFY(palette->currentCommandId() != QStringLiteral("query.run"));
}

void TestCommandPalette::enterInvokesTheHighlightedCommand() {
    MainWindow window;
    window.addQueryTab(nullptr);
    QCOMPARE(window.tabCount(), 1);

    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();
    palette->setFilter(QStringLiteral("close tab"));
    QCOMPARE(palette->currentCommandId(), QStringLiteral("query.closeTab"));

    QVERIFY(palette->acceptCurrent());
    QCOMPARE(window.tabCount(), 0);
    // The palette closes on invoke; leaving it up over a window that just
    // changed underneath would show a stale list.
    QVERIFY(!palette->isVisible());
}

void TestCommandPalette::invokingThroughThePaletteRespectsEnablement() {
    // The registry is the only gate. Reaching a disabled command by any route
    // -- including one the palette selected before the context moved -- must
    // do nothing.
    MainWindow window;
    window.addQueryTab(nullptr);
    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();
    palette->setFilter(QStringLiteral("close tab"));
    QCOMPARE(palette->currentCommandId(), QStringLiteral("query.closeTab"));

    window.closeCurrentTab();
    QCOMPARE(window.tabCount(), 0);
    QVERIFY(!palette->acceptCurrent());
}

void TestCommandPalette::thePaletteRebuildsWhenTheContextChangesWhileOpen() {
    MainWindow window;
    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();
    palette->setFilter(QStringLiteral("tab"));
    QVERIFY(palette->currentCommandId().isEmpty());

    // Opening a tab while the palette is up must make Close tab selectable
    // without the user retyping.
    window.addQueryTab(nullptr);
    QCOMPARE(palette->currentCommandId(), QStringLiteral("query.closeTab"));
}

void TestCommandPalette::theRowsAreActuallyPainted() {
    // The rows are drawn by a hand-written delegate -- category, title with the
    // matched characters emphasised, shortcut -- and nothing else in the suite
    // would notice if it painted an empty rectangle. This is deliberately a
    // smoke test: it asserts that text reached the pixels, not which pixels.
    MainWindow window;
    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();
    palette->setFilter(QStringLiteral("c"));
    QVERIFY(!palette->visibleCommandIds().isEmpty());

    // Only the row area: the search field draws its own text, and including
    // it would let this pass with a delegate that painted nothing at all.
    const QRect rows = palette->rowsRect();
    QVERIFY(rows.isValid());
    const QImage image = palette->grab(rows).toImage();
    QVERIFY(!image.isNull());

    QSet<QRgb> colours;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            colours.insert(image.pixel(x, y));
        }
    }
    // The matched characters are the only thing drawn in the accent colour, so
    // their presence is what separates a real render from an empty rectangle.
    // Measured: 677 colours and 8 accent pixels when painting, 60 and 0 when
    // the delegate draws only the row background.
    const QRgb accent = bazashi::ui::ThemeManager::shared().palette().accent.rgb() | 0xFF000000U;
    int accentPixels = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if ((image.pixel(x, y) | 0xFF000000U) == accent) {
                ++accentPixels;
            }
        }
    }
    QVERIFY2(accentPixels > 0, "no matched character was painted in the accent colour");
    QVERIFY2(
        colours.size() > 100,
        qPrintable(QStringLiteral("only %1 distinct colours were painted").arg(colours.size())));
}

void TestCommandPalette::tabsCanBeReachedFromTheKeyboard() {
    // The editor consumes Tab, so QTabWidget's built-in Ctrl+Tab never
    // arrives; without these commands the tab bar is mouse-only, which a
    // keyboard-first client cannot be.
    MainWindow window;
    QVERIFY(!window.commands().isEnabled(QStringLiteral("query.nextTab")));

    window.addQueryTab(nullptr);
    QVERIFY2(!window.commands().isEnabled(QStringLiteral("query.nextTab")),
             "one tab is not somewhere to move to");

    window.addQueryTab(nullptr);
    window.addQueryTab(nullptr);
    QVERIFY(window.commands().isEnabled(QStringLiteral("query.nextTab")));
    QCOMPARE(window.tabCount(), 3);

    // Third tab is current after adding; forward wraps to the first.
    QVERIFY(window.commands().invoke(QStringLiteral("query.nextTab")));
    QCOMPARE(window.currentTab(), window.tabAt(0));
    QVERIFY(window.commands().invoke(QStringLiteral("query.previousTab")));
    QCOMPARE(window.currentTab(), window.tabAt(2));
    QVERIFY(window.commands().invoke(QStringLiteral("query.previousTab")));
    QCOMPARE(window.currentTab(), window.tabAt(1));
}

void TestCommandPalette::theConsoleAnswersToEveryBindingItAdvertises() {
    // Ctrl+` is the console key, Ctrl+~ is the same physical key as people
    // describe it, and Ctrl+T is the tabbed-client habit. All three have to
    // parse into real key sequences and reach one command -- an alternate that
    // silently fails to parse would be a shortcut documented but absent.
    MainWindow window;
    const Command* console = window.commands().find(QStringLiteral("query.newConsole"));
    QVERIFY(console != nullptr);
    QCOMPARE(console->defaultShortcut, QStringLiteral("Ctrl+`"));

    const QAction* action = actionWithText(window.menuBar(), console->title);
    QVERIFY(action != nullptr);

    QList<QKeySequence> expected;
    expected.append(QKeySequence::fromString(console->defaultShortcut, QKeySequence::PortableText));
    for (const QString& alternate : console->alternateShortcuts) {
        const QKeySequence sequence =
            QKeySequence::fromString(alternate, QKeySequence::PortableText);
        QVERIFY2(!sequence.isEmpty(), qPrintable(alternate));
        expected.append(sequence);
    }
    QCOMPARE(action->shortcuts(), expected);
    QCOMPARE(action->shortcuts().size(), 3);
}

void TestCommandPalette::transactionCommandsFollowTheConnectionNotTheTab() {
    // Commit and Roll back are gated on the server's answer, not on anything
    // the editor was asked to run. With no connection there is nothing to
    // commit, and the palette must not offer it as though there were.
    MainWindow window;
    window.addQueryTab(nullptr);

    for (const char* id : {"query.commit", "query.rollback"}) {
        const QString commandId = QString::fromUtf8(id);
        const Command* command = window.commands().find(commandId);
        QVERIFY2(command != nullptr, id);
        QVERIFY2(!window.commands().isEnabled(commandId), id);
        // And unreachable by every route, not merely greyed in the menu.
        QVERIFY2(!window.commands().invoke(commandId), id);

        const QAction* action = actionWithText(window.menuBar(), command->title);
        QVERIFY(action != nullptr);
        QVERIFY2(!action->isEnabled(), id);
    }

    window.showCommandPalette();
    CommandPalette* palette = window.commandPalette();
    palette->setFilter(QStringLiteral("commit"));
    QVERIFY(palette->visibleCommandIds().contains(QStringLiteral("query.commit")));
    QVERIFY2(palette->currentCommandId() != QStringLiteral("query.commit"),
             "a disabled command must not be what Enter would run");
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestCommandPalette testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_commandpalette.moc"
