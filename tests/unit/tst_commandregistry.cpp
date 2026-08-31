// SPDX-License-Identifier: GPL-3.0-or-later
//
// The registry is the only gate between a command and its effect. If a
// disabled command can be invoked through any route, the enablement rules in
// the window are decoration -- so that is what most of this file tests.

#include <QSignalSpy>
#include <QTest>

#include "app/CommandRegistry.h"
#include "support/TestSupport.h"

using bazashi::app::Command;
using bazashi::app::CommandCategory;
using bazashi::app::CommandRegistry;

class TestCommandRegistry : public QObject {
    Q_OBJECT

private slots:
    void init();

    void addingRegistersACommand();
    void anEmptyIdIsRefused();
    void aCommandWithNothingToInvokeIsRefused();
    void aDuplicateIdIsRefusedAndKeepsTheFirst();
    void aCommandWithoutAnEnablementRuleIsAlwaysEnabled();
    void enablementIsReEvaluatedRatherThanCached();
    void aDisabledCommandCannotBeInvoked();
    void anUnknownIdIsDisabledAndNotInvocable();
    void contextChangedNotifiesListeners();
    void registrationOrderIsPreserved();
};

void TestCommandRegistry::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestCommandRegistry::addingRegistersACommand() {
    CommandRegistry registry;
    QVERIFY(registry.add(Command{.id = QStringLiteral("query.run"),
                                 .title = QStringLiteral("Run statement"),
                                 .category = CommandCategory::Query,
                                 .defaultShortcut = QStringLiteral("Ctrl+Return"),
                                 .alternateShortcuts = {},
                                 .isEnabled = {},
                                 .invoke = [] {}}));

    const Command* command = registry.find(QStringLiteral("query.run"));
    QVERIFY(command != nullptr);
    QCOMPARE(command->title, QStringLiteral("Run statement"));
    QCOMPARE(command->defaultShortcut, QStringLiteral("Ctrl+Return"));
    QCOMPARE(registry.commands().size(), size_t{1});
}

void TestCommandRegistry::anEmptyIdIsRefused() {
    CommandRegistry registry;
    QVERIFY(!registry.add(Command{.id = QString(),
                                  .title = QStringLiteral("Nameless"),
                                  .category = CommandCategory::View,
                                  .defaultShortcut = {},
                                  .alternateShortcuts = {},
                                  .isEnabled = {},
                                  .invoke = [] {}}));
    QVERIFY(registry.commands().empty());
}

void TestCommandRegistry::aCommandWithNothingToInvokeIsRefused() {
    // A menu entry that does nothing when clicked is worse than a missing one.
    CommandRegistry registry;
    QVERIFY(!registry.add(Command{.id = QStringLiteral("query.run"),
                                  .title = QStringLiteral("Run statement"),
                                  .category = CommandCategory::Query,
                                  .defaultShortcut = {},
                                  .alternateShortcuts = {},
                                  .isEnabled = {},
                                  .invoke = {}}));
    QVERIFY(registry.commands().empty());
}

void TestCommandRegistry::aDuplicateIdIsRefusedAndKeepsTheFirst() {
    // Ids are what shortcuts are persisted against, so a silent overwrite
    // would move a user's binding to a different command.
    CommandRegistry registry;
    int first = 0;
    int second = 0;
    QVERIFY(registry.add(Command{.id = QStringLiteral("query.run"),
                                 .title = QStringLiteral("First"),
                                 .category = CommandCategory::Query,
                                 .defaultShortcut = {},
                                 .alternateShortcuts = {},
                                 .isEnabled = {},
                                 .invoke = [&first] { ++first; }}));
    QVERIFY(!registry.add(Command{.id = QStringLiteral("query.run"),
                                  .title = QStringLiteral("Second"),
                                  .category = CommandCategory::Query,
                                  .defaultShortcut = {},
                                  .alternateShortcuts = {},
                                  .isEnabled = {},
                                  .invoke = [&second] { ++second; }}));

    QCOMPARE(registry.commands().size(), size_t{1});
    QCOMPARE(registry.find(QStringLiteral("query.run"))->title, QStringLiteral("First"));
    QVERIFY(registry.invoke(QStringLiteral("query.run")));
    QCOMPARE(first, 1);
    QCOMPARE(second, 0);
}

void TestCommandRegistry::aCommandWithoutAnEnablementRuleIsAlwaysEnabled() {
    CommandRegistry registry;
    registry.add(Command{.id = QStringLiteral("connection.new"),
                         .title = QStringLiteral("New connection"),
                         .category = CommandCategory::Connection,
                         .defaultShortcut = {},
                         .alternateShortcuts = {},
                         .isEnabled = {},
                         .invoke = [] {}});
    QVERIFY(registry.isEnabled(QStringLiteral("connection.new")));
}

void TestCommandRegistry::enablementIsReEvaluatedRatherThanCached() {
    // The whole reason enablement is a function: nothing has to remember to
    // push an update when the state behind it moves.
    CommandRegistry registry;
    bool running = false;
    registry.add(Command{.id = QStringLiteral("query.cancel"),
                         .title = QStringLiteral("Cancel"),
                         .category = CommandCategory::Query,
                         .defaultShortcut = QStringLiteral("Esc"),
                         .alternateShortcuts = {},
                         .isEnabled = [&running] { return running; },
                         .invoke = [] {}});

    QVERIFY(!registry.isEnabled(QStringLiteral("query.cancel")));
    running = true;
    QVERIFY(registry.isEnabled(QStringLiteral("query.cancel")));
    running = false;
    QVERIFY(!registry.isEnabled(QStringLiteral("query.cancel")));
}

void TestCommandRegistry::aDisabledCommandCannotBeInvoked() {
    CommandRegistry registry;
    int invoked = 0;
    registry.add(Command{.id = QStringLiteral("query.cancel"),
                         .title = QStringLiteral("Cancel"),
                         .category = CommandCategory::Query,
                         .defaultShortcut = {},
                         .alternateShortcuts = {},
                         .isEnabled = [] { return false; },
                         .invoke = [&invoked] { ++invoked; }});

    QVERIFY(!registry.invoke(QStringLiteral("query.cancel")));
    QCOMPARE(invoked, 0);
}

void TestCommandRegistry::anUnknownIdIsDisabledAndNotInvocable() {
    CommandRegistry registry;
    QVERIFY(registry.find(QStringLiteral("nope")) == nullptr);
    QVERIFY(!registry.isEnabled(QStringLiteral("nope")));
    QVERIFY(!registry.invoke(QStringLiteral("nope")));
}

void TestCommandRegistry::contextChangedNotifiesListeners() {
    CommandRegistry registry;
    QSignalSpy spy(&registry, &CommandRegistry::contextInvalidated);
    QVERIFY(spy.isValid());

    registry.contextChanged();
    registry.contextChanged();
    QCOMPARE(spy.count(), 2);
}

void TestCommandRegistry::registrationOrderIsPreserved() {
    // Menus are generated by walking this list, so the order is user-visible.
    CommandRegistry registry;
    for (const char* id : {"a", "b", "c"}) {
        registry.add(Command{.id = QString::fromUtf8(id),
                             .title = QString::fromUtf8(id),
                             .category = CommandCategory::View,
                             .defaultShortcut = {},
                             .alternateShortcuts = {},
                             .isEnabled = {},
                             .invoke = [] {}});
    }
    QStringList ids;
    for (const Command& command : registry.commands()) {
        ids.append(command.id);
    }
    QCOMPARE(ids, (QStringList{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}));
}

QTEST_GUILESS_MAIN(TestCommandRegistry)
#include "tst_commandregistry.moc"
