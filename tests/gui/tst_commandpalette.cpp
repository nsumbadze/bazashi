// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two claims are being defended here. First, that the menu bar, the shortcuts
// and the palette are generated from one registry, so a command cannot exist
// in one and be missing from another. Second, that enablement is re-asked when
// the context moves, rather than frozen at the moment the menus were built.

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFontDatabase>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenuBar>
#include <QSet>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QTest>

#include "app/CommandRegistry.h"
#include "support/TestSupport.h"
#include "ui/CommandPalette.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
#include "ui/ShortcutHelp.h"
#include "ui/Theme.h"
#include "ui/WrapAround.h"

using bazashi::app::Command;
using bazashi::app::CommandCategory;
using bazashi::app::CommandRegistry;
using bazashi::ui::CommandPalette;
using bazashi::ui::MainWindow;
using bazashi::ui::Typography;

namespace {

/// Every command's window action. There is no menu bar: the actions live on
/// the window itself, which is what keeps their shortcuts alive.
QStringList actionTitlesIn(const QWidget* window) {
    QStringList titles;
    for (const QAction* action : window->actions()) {
        if (!action->isSeparator()) {
            titles.append(action->text());
        }
    }
    return titles;
}

const QAction* actionWithText(const QWidget* window, const QString& text) {
    for (const QAction* action : window->actions()) {
        if (action->text() == text) {
            return action;
        }
    }
    return nullptr;
}

} // namespace

class TestCommandPalette : public QObject {
    Q_OBJECT

private slots:
    void init();

    void everyRegisteredCommandBecomesAWindowAction();
    void everyRegisteredCommandReachesThePalette();
    void shortcutsComeFromTheRegistry();
    void commandsThatNeedAConnectionStartDisabled();
    void aContextChangeReEvaluatesActionEnablement();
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
    void thereIsNoMenuBarAndNothingBecameUnreachable();
    void tabsOnOneConnectionAreTellableApart();
    void theResolvedFontsAreOnesThisMachineHas();
    void arrowKeysAtTheEndsOfTheListDoNotCrash();
    void theKeyReferenceListsEveryCommandAndNoneItDoesNotHave();
    void noTwoCommandsClaimTheSameKey();
    void arrowKeysWrapAtTheEnds();
    void comboBoxesWrapAtTheEndsToo();
};

void TestCommandPalette::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestCommandPalette::everyRegisteredCommandBecomesAWindowAction() {
    MainWindow window;
    const QStringList titles = actionTitlesIn(&window);
    QVERIFY(!window.commands().commands().empty());

    for (const Command& command : window.commands().commands()) {
        QVERIFY2(titles.contains(command.title),
                 qPrintable(
                     QStringLiteral("%1 is registered but has no window action").arg(command.id)));
    }
    // And nothing reached the window that the registry does not know about.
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

    const QAction* action = actionWithText(&window, run->title);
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
        const QAction* action = actionWithText(&window, command->title);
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

void TestCommandPalette::aContextChangeReEvaluatesActionEnablement() {
    MainWindow window;
    const Command* closeTab = window.commands().find(QStringLiteral("query.closeTab"));
    QVERIFY(closeTab != nullptr);
    const QAction* action = actionWithText(&window, closeTab->title);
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

    palette->setFilter(QStringLiteral("pref"));
    QCOMPARE(palette->currentCommandId(), QStringLiteral("view.settings"));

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

    const QAction* action = actionWithText(&window, console->title);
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

        const QAction* action = actionWithText(&window, command->title);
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

void TestCommandPalette::thereIsNoMenuBarAndNothingBecameUnreachable() {
    // Dropping the menu bar is only defensible if the discoverability it
    // provided moved somewhere. Two things have to hold: nothing is left with
    // a menu entry, and every command still has a live shortcut and a palette
    // row.
    MainWindow window;
    QVERIFY2(window.findChild<QMenuBar*>() == nullptr, "the menu bar came back");

    window.showCommandPalette();
    const QStringList listed = window.commandPalette()->visibleCommandIds();

    for (const Command& command : window.commands().commands()) {
        QVERIFY2(listed.contains(command.id), qPrintable(command.id));

        const QAction* action = actionWithText(&window, command.title);
        QVERIFY2(action != nullptr, qPrintable(command.id));
        if (!command.defaultShortcut.isEmpty()) {
            QVERIFY2(!action->shortcuts().isEmpty(), qPrintable(command.id));
            // Window context, or the shortcut dies with the menu that used to
            // own it.
            QCOMPARE(action->shortcutContext(), Qt::WindowShortcut);
        }
    }
}

void TestCommandPalette::tabsOnOneConnectionAreTellableApart() {
    // Every tab used to be labelled with its connection's name, so two
    // consoles on one connection were two tabs the user could not tell apart.
    MainWindow window;
    window.addQueryTab(nullptr);
    window.addQueryTab(nullptr);
    QCOMPARE(window.tabCount(), 2);

    auto* tabs = window.findChild<QTabWidget*>();
    QVERIFY(tabs != nullptr);
    QVERIFY(!tabs->tabText(0).isEmpty());
    QVERIFY2(tabs->tabText(0) != tabs->tabText(1),
             qPrintable(QStringLiteral("both tabs are called %1").arg(tabs->tabText(0))));

    // And the tab bar is left-aligned rather than stretched across the pane.
    QVERIFY(!tabs->tabBar()->expanding());
}

void TestCommandPalette::theResolvedFontsAreOnesThisMachineHas() {
    // The typography is resolved against the installed font list rather than
    // named and hoped for; a family that is not installed silently becomes
    // whatever Qt substitutes, which is how an app ends up looking different
    // on the machine of everyone but its author.
    const Typography& type = Typography::shared();
    QVERIFY(!type.uiFamily.isEmpty());
    QVERIFY(!type.monoFamily.isEmpty());

    const QStringList installed = QFontDatabase::families();
    QVERIFY2(installed.contains(type.uiFamily, Qt::CaseInsensitive), qPrintable(type.uiFamily));
    QVERIFY2(installed.contains(type.monoFamily, Qt::CaseInsensitive), qPrintable(type.monoFamily));

    // And the mono family really is fixed-pitch, or the grid stops lining up.
    QVERIFY2(QFontDatabase::isFixedPitch(type.monoFamily), qPrintable(type.monoFamily));

    // Nerd Font glyphs are claimed only when the family actually is one.
    if (type.monoHasNerdGlyphs) {
        QVERIFY(type.monoFamily.contains(QStringLiteral("Nerd Font"), Qt::CaseInsensitive));
    }
}

void TestCommandPalette::arrowKeysAtTheEndsOfTheListDoNotCrash() {
    // Reported as: open the palette, press Up, the application disappears.
    //
    // Most commands are disabled with no connection open, and a disabled row
    // is present but unselectable -- so moving off the first selectable row
    // walks through items the view cannot land on. Every combination of the
    // four navigation keys is pressed at both ends, twice, because the crash
    // was on the *second* press once the current row had gone invalid.
    bazashi::ui::MainWindow window;
    // Invoked first: the palette is built the first time it is asked for.
    QVERIFY(window.commands().invoke(QStringLiteral("view.commandPalette")));
    bazashi::ui::CommandPalette* palette = window.commandPalette();
    QVERIFY(palette != nullptr);
    QVERIFY(!palette->isHidden());

    for (const int key : {Qt::Key_Up, Qt::Key_Down, Qt::Key_PageUp, Qt::Key_PageDown}) {
        for (int press = 0; press < 3; ++press) {
            QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
            QApplication::sendEvent(palette, &event);
            QApplication::processEvents();
        }
    }

    // Still alive, still usable: the palette must not be left with a selection
    // that its own accept path cannot read.
    QVERIFY(!palette->isHidden());
    static_cast<void>(palette->currentCommandId());
}

void TestCommandPalette::theKeyReferenceListsEveryCommandAndNoneItDoesNotHave() {
    // Built from the registry rather than written by hand, so it cannot
    // advertise a binding that does not exist or miss one that does -- which
    // is how every hand-maintained cheat sheet ends up lying.
    bazashi::ui::MainWindow window;
    bazashi::ui::ShortcutHelp help(window.commands());

    QStringList registered;
    for (const bazashi::app::Command& command : window.commands().commands()) {
        registered.append(command.id);
    }
    QVERIFY(!registered.isEmpty());

    QStringList listed = help.visibleCommandIds();
    listed.sort();
    registered.sort();
    QCOMPARE(listed, registered);

    // Including the ones that cannot run right now: with no connection open
    // most of these are disabled, and a reference that hides half of itself
    // depending on focus is one nobody trusts to be complete.
    QVERIFY(!window.commands().isEnabled(QStringLiteral("query.run")));
    QVERIFY(listed.contains(QStringLiteral("query.run")));

    // And it can be narrowed, which is the only reason anyone opens a list of
    // forty keys.
    help.setFilter(QStringLiteral("connection"));
    const QStringList filtered = help.visibleCommandIds();
    QVERIFY(!filtered.isEmpty());
    QVERIFY(filtered.size() < listed.size());

    help.setFilter(QStringLiteral("zzz-nothing"));
    QVERIFY(help.visibleCommandIds().isEmpty());

    // The reference is itself a command, so the palette can reach it too.
    QVERIFY(window.commands().find(QStringLiteral("view.shortcuts")) != nullptr);
    QCOMPARE(window.commands().find(QStringLiteral("view.shortcuts"))->defaultShortcut,
             QStringLiteral("F1"));
}

void TestCommandPalette::noTwoCommandsClaimTheSameKey() {
    // Two commands on one binding is a coin toss at run time: Qt picks one and
    // the other silently never fires. Easy to introduce -- every new command
    // is a new chance -- and invisible until somebody presses the key and the
    // wrong thing happens.
    bazashi::ui::MainWindow window;

    QHash<QString, QString> claimed;
    for (const bazashi::app::Command& command : window.commands().commands()) {
        QStringList keys;
        if (!command.defaultShortcut.isEmpty()) {
            keys.append(command.defaultShortcut);
        }
        keys.append(command.alternateShortcuts);

        for (const QString& key : keys) {
            const QString normalised = QKeySequence::fromString(key, QKeySequence::PortableText)
                                           .toString(QKeySequence::PortableText);
            QVERIFY2(!normalised.isEmpty(),
                     qPrintable(
                         QStringLiteral("%1 has an unparseable binding %2").arg(command.id, key)));
            QVERIFY2(!claimed.contains(normalised),
                     qPrintable(QStringLiteral("%1 and %2 both claim %3")
                                    .arg(claimed.value(normalised), command.id, normalised)));
            claimed.insert(normalised, command.id);
        }
    }
}

void TestCommandPalette::arrowKeysWrapAtTheEnds() {
    // Up on the first row goes to the last. A list you can only leave by
    // turning round is one people scroll past twice looking for the end.
    bazashi::ui::MainWindow window;
    QVERIFY(window.commands().invoke(QStringLiteral("view.commandPalette")));
    bazashi::ui::CommandPalette* palette = window.commandPalette();
    QVERIFY(palette != nullptr);

    const QStringList visible = palette->visibleCommandIds();
    QVERIFY2(visible.size() > 2, "the palette needs a few rows for this to mean anything");

    const QString first = palette->currentCommandId();
    QVERIFY(!first.isEmpty());

    // Up from the first row lands somewhere else -- the last selectable one.
    QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
    QApplication::sendEvent(palette, &up);
    const QString wrapped = palette->currentCommandId();
    QVERIFY2(wrapped != first,
             qPrintable(QStringLiteral("Up on the first row stayed on %1").arg(first)));

    // And Down from there comes back to where it started.
    QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(palette, &down);
    QCOMPARE(palette->currentCommandId(), first);
}

void TestCommandPalette::comboBoxesWrapAtTheEndsToo() {
    // The same expectation, in the theme picker and everywhere else. Installed
    // on the application rather than on each combo, so this checks the filter
    // that every combo box actually gets.
    bazashi::ui::installComboWrapAround(*QApplication::instance());

    QComboBox combo;
    combo.addItems({QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")});
    combo.setCurrentIndex(0);

    QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
    QApplication::sendEvent(&combo, &up);
    QCOMPARE(combo.currentIndex(), 2);

    QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(&combo, &down);
    QCOMPARE(combo.currentIndex(), 0);

    // In the middle Qt's own handling is left alone: taking the key there
    // would break separators and type-ahead.
    combo.setCurrentIndex(1);
    QApplication::sendEvent(&combo, &down);
    QCOMPARE(combo.currentIndex(), 2);
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestCommandPalette testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_commandpalette.moc"
