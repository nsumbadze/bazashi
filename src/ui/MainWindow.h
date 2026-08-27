// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QMainWindow>

namespace bazashi::ui {

/// The application shell.
///
/// At this stage it exists so that the build system, packaging and startup path
/// are real from the first commit onward. It grows a sidebar, editor tabs and a
/// result grid in later increments.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
};

} // namespace bazashi::ui
