// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/DialogRunner.h"

#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QEventLoop>
#include <QPointer>
#include <QWidget>

namespace bazashi::ui {
namespace {

class OutsideClickFilter : public QObject {
public:
    explicit OutsideClickFilter(QDialog* dialog)
        : QObject(dialog),
          m_dialog(dialog) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::MouseButtonPress || m_dialog.isNull() ||
            !m_dialog->isVisible()) {
            return QObject::eventFilter(watched, event);
        }

        auto* widget = qobject_cast<QWidget*>(watched);
        if (widget == nullptr) {
            return QObject::eventFilter(watched, event);
        }

        for (const QWidget* window = widget->window(); window != nullptr;
             window = window->parentWidget() == nullptr ? nullptr
                                                        : window->parentWidget()->window()) {
            if (window == m_dialog) {
                return QObject::eventFilter(watched, event);
            }
            // A combo list, a menu, a file chooser, a message box: opened by
            // the dialog and very much part of using it.
            if ((window->windowFlags() & Qt::Popup) == Qt::Popup || window->isModal()) {
                return QObject::eventFilter(watched, event);
            }
        }

        m_dialog->reject();
        // Swallowed. The click dismisses and does nothing else -- without
        // this, dismissing a dialog would also press whatever was under the
        // pointer in the window behind it.
        return true;
    }

private:
    QPointer<QDialog> m_dialog;
};

} // namespace

int runDialog(QDialog& dialog) {
    dialog.installEventFilter(new OutsideClickFilter(&dialog));
    qApp->installEventFilter(new OutsideClickFilter(&dialog));

    // Not exec(): that sets WA_ShowModal, and a window blocked by a modal
    // never delivers the press this exists to catch.
    dialog.setModal(false);
    dialog.setWindowModality(Qt::NonModal);
    dialog.show();
    dialog.raise();
    dialog.activateWindow();

    QEventLoop loop;
    QObject::connect(&dialog, &QDialog::finished, &loop, &QEventLoop::quit);
    QObject::connect(&dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
    loop.exec();

    return dialog.result();
}

} // namespace bazashi::ui
