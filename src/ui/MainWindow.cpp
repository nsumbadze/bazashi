// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.h"

#include <QLabel>

#include "bazashi/branding.h"

namespace bazashi::ui {

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    setWindowTitle(QString::fromUtf8(branding::kDisplayName));
    resize(1280, 800);

    auto* placeholder = new QLabel(tr("Starting up…"), this);
    placeholder->setAlignment(Qt::AlignCenter);
    setCentralWidget(placeholder);
}

} // namespace bazashi::ui
