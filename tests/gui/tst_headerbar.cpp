// SPDX-License-Identifier: GPL-3.0-or-later
//
// The strip that replaced the menu bar. Its job is to answer the question a
// menu bar never answered: which database is this, and is it production.

#include <QApplication>
#include <QKeySequence>
#include <QLabel>
#include <QTest>
#include <QToolButton>

#include "app/CommandRegistry.h"
#include "support/TestSupport.h"
#include "ui/HeaderBar.h"
#include "ui/Theme.h"

using namespace bazashi;

namespace {

db::ConnectionConfig connectionIn(db::Environment environment) {
    db::ConnectionConfig config;
    config.id = QStringLiteral("id");
    config.name = QStringLiteral("orders replica");
    config.host = QStringLiteral("db.internal");
    config.port = 6432;
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");
    config.environment = environment;
    return config;
}

QStringList visibleLabelTexts(const ui::HeaderBar& header) {
    QStringList texts;
    for (const QLabel* label : header.findChildren<QLabel*>()) {
        if (!label->isHidden() && !label->text().isEmpty()) {
            texts.append(label->text());
        }
    }
    return texts;
}

} // namespace

class TestHeaderBar : public QObject {
    Q_OBJECT

private slots:
    void init();

    void withNoConnectionItSaysSo();
    void itNamesTheConnectionAndItsTarget();
    void onlyStagingAndProductionGetABadge();
    void theCommandsButtonNamesTheRealBinding();
    void theCommandsButtonInvokesTheRegistryAndHonoursItsGate();
    void itsButtonsInvokeRegistryCommandsAndFollowTheirEnablement();
};

void TestHeaderBar::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestHeaderBar::withNoConnectionItSaysSo() {
    app::CommandRegistry commands;
    ui::HeaderBar header(commands);
    QVERIFY(visibleLabelTexts(header).contains(QStringLiteral("No connection")));
}

void TestHeaderBar::itNamesTheConnectionAndItsTarget() {
    app::CommandRegistry commands;
    ui::HeaderBar header(commands);

    const db::ConnectionConfig config = connectionIn(db::Environment::Development);
    header.setConnection(&config);

    const QStringList texts = visibleLabelTexts(header);
    QVERIFY2(texts.contains(config.name), qPrintable(texts.join(QStringLiteral(" | "))));
    // The target, not just the name: two connections called "orders" pointing
    // at different servers is the situation this exists for.
    QVERIFY2(texts.contains(config.displayTarget()), qPrintable(texts.join(QStringLiteral(" | "))));
}

void TestHeaderBar::onlyStagingAndProductionGetABadge() {
    // A badge on every connection is not a warning, it is decoration. It has to
    // be absent most of the time to mean anything when it is there.
    app::CommandRegistry commands;
    ui::HeaderBar header(commands);

    const db::ConnectionConfig development = connectionIn(db::Environment::Development);
    header.setConnection(&development);
    QVERIFY(!visibleLabelTexts(header).contains(QStringLiteral("DEVELOPMENT")));

    const db::ConnectionConfig staging = connectionIn(db::Environment::Staging);
    header.setConnection(&staging);
    QVERIFY(visibleLabelTexts(header).contains(QStringLiteral("STAGING")));

    const db::ConnectionConfig production = connectionIn(db::Environment::Production);
    header.setConnection(&production);
    QVERIFY(visibleLabelTexts(header).contains(QStringLiteral("PRODUCTION")));

    // And it goes away again rather than sticking to whatever was worst.
    header.setConnection(&development);
    QVERIFY(!visibleLabelTexts(header).contains(QStringLiteral("PRODUCTION")));
}

void TestHeaderBar::theCommandsButtonNamesTheRealBinding() {
    // Deliberately differs from the application's default, so a hardcoded
    // shortcut cannot pass by coincidence.
    app::CommandRegistry commands;
    commands.add(app::Command{.id = QStringLiteral("view.commandPalette"),
                              .title = QStringLiteral("Command palette"),
                              .category = app::CommandCategory::View,
                              .defaultShortcut = QStringLiteral("Ctrl+Alt+K"),
                              .alternateShortcuts = {},
                              .isEnabled = {},
                              .invoke = [] {}});

    ui::HeaderBar header(commands);
    const QString expected =
        QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_K).toString(QKeySequence::NativeText);

    const auto* button = header.findChild<QToolButton*>(QStringLiteral("headerPaletteButton"));
    QVERIFY(button != nullptr);
    QVERIFY(button->text().contains(QStringLiteral("Commands")));
    QVERIFY2(button->text().contains(expected), qPrintable(button->text()));
    QVERIFY(button->toolTip().contains(expected));
    QCOMPARE(button->accessibleName(), QStringLiteral("Command palette"));
}

void TestHeaderBar::theCommandsButtonInvokesTheRegistryAndHonoursItsGate() {
    app::CommandRegistry commands;
    int invoked = 0;
    bool allowed = true;
    QVERIFY(commands.add(app::Command{.id = QStringLiteral("view.commandPalette"),
                                      .title = QStringLiteral("Command palette"),
                                      .category = app::CommandCategory::View,
                                      .defaultShortcut = QStringLiteral("Ctrl+Shift+P"),
                                      .alternateShortcuts = {},
                                      .isEnabled = [&allowed] { return allowed; },
                                      .invoke = [&invoked] { ++invoked; }}));
    ui::HeaderBar header(commands);
    header.show();
    auto* button = header.findChild<QToolButton*>(QStringLiteral("headerPaletteButton"));
    QVERIFY(button != nullptr);
    QVERIFY(button->isEnabled());
    QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(invoked, 1);

    // The registry must also recheck at invocation, even if the last context
    // notification has not yet refreshed the button's appearance.
    allowed = false;
    QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(invoked, 1);
    commands.contextChanged();
    QVERIFY(!button->isEnabled());
    QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(invoked, 1);

    allowed = true;
    commands.contextChanged();
    QVERIFY(button->isEnabled());
    QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(invoked, 2);
}

void TestHeaderBar::itsButtonsInvokeRegistryCommandsAndFollowTheirEnablement() {
    // The buttons go through the registry rather than calling the window, so a
    // button cannot do something the palette has never heard of, and cannot
    // stay live for a command that has become unavailable.
    app::CommandRegistry commands;
    int invoked = 0;
    bool allowed = false;

    commands.add(app::Command{.id = QStringLiteral("query.newConsole"),
                              .title = QStringLiteral("New query console"),
                              .category = app::CommandCategory::Query,
                              .defaultShortcut = QStringLiteral("Ctrl+`"),
                              .alternateShortcuts = {},
                              .isEnabled = [&allowed] { return allowed; },
                              .invoke = [&invoked] { ++invoked; }});

    ui::HeaderBar header(commands);
    QToolButton* button = nullptr;
    for (QToolButton* candidate : header.findChildren<QToolButton*>()) {
        if (candidate->property("commandId").toString() == QStringLiteral("query.newConsole")) {
            button = candidate;
        }
    }
    QVERIFY(button != nullptr);
    QVERIFY(!button->isEnabled());
    // Its tooltip carries the command's own title and shortcut, which is what
    // makes a glyph button explainable without a label.
    QVERIFY(button->toolTip().contains(QStringLiteral("New query console")));

    allowed = true;
    commands.contextChanged();
    QVERIFY(button->isEnabled());

    button->click();
    QCOMPARE(invoked, 1);
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestHeaderBar testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_headerbar.moc"
