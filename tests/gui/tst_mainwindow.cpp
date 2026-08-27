// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QTest>

#include "bazashi/branding.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"

class TestMainWindow : public QObject {
    Q_OBJECT

private slots:
    void constructsWithBrandedTitle();
    void hasACentralWidget();
};

void TestMainWindow::constructsWithBrandedTitle() {
    // The title comes from the generated branding header. If someone hardcodes
    // a product name in a widget, renaming stops being a one-line change --
    // which is exactly what cmake/Branding.cmake exists to prevent.
    bazashi::ui::MainWindow window;
    QCOMPARE(window.windowTitle(), QString::fromUtf8(bazashi::branding::kDisplayName));
}

void TestMainWindow::hasACentralWidget() {
    bazashi::ui::MainWindow window;
    QVERIFY(window.centralWidget() != nullptr);
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestMainWindow testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_mainwindow.moc"
