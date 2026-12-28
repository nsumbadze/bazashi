// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>

#include "app/ProcessHardening.h"
#include "bazashi/branding.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "ui/WrapAround.h"

int main(int argc, char** argv) {
    // Before anything can open a file, start a thread or hold a password.
    bazashi::app::hardenProcess();

    QApplication app(argc, argv);

    // These three drive QStandardPaths, which is where the workspace database
    // and settings live. They come from the generated branding header so that
    // renaming the product does not orphan a user's existing state directory.
    QCoreApplication::setOrganizationName(QString::fromUtf8(bazashi::branding::kOrganization));
    QCoreApplication::setOrganizationDomain(QString::fromUtf8(bazashi::branding::kOrgDomain));
    QCoreApplication::setApplicationName(QString::fromUtf8(bazashi::branding::kAppName));
    QCoreApplication::setApplicationVersion(QString::fromUtf8(bazashi::branding::kVersion));
    QGuiApplication::setDesktopFileName(QString::fromUtf8(bazashi::branding::kAppId));

    // The theme is applied before the first widget is shown, so nothing ever
    // flashes in the default Qt palette on the way in.
    bazashi::ui::ThemeManager::shared().apply();
    // Arrow keys wrap at the ends of a combo box. Installed here, once, rather
    // than at each construction site -- which the next combo box forgets.
    bazashi::ui::installComboWrapAround(app);
    bazashi::ui::ThemeManager::shared().startWatching();

    bazashi::ui::MainWindow window;
    // Restored before the window is shown, so the user never sees an empty
    // frame rearrange itself into their actual workspace.
    window.restoreWorkspace();
    window.show();

    return QApplication::exec();
}
