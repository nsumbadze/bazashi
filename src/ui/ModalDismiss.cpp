// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ModalDismiss.h"

#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QMouseEvent>
#include <QObject>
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
        if (event->type() != QEvent::MouseButtonPress) {
            return QObject::eventFilter(watched, event);
        }
        // Only while this dialog is the one blocking the application. Without
        // the check, a dialog opened *from* this one would dismiss its parent
        // out from under itself on the first click.
        if (QApplication::activeModalWidget() != m_dialog) {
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
            // A combo box list, a menu, a tooltip: opened by the dialog and
            // very much part of using it.
            if ((window->windowFlags() & Qt::Popup) == Qt::Popup) {
                return QObject::eventFilter(watched, event);
            }
        }

        m_dialog->reject();
        return true;
    }

private:
    QDialog* m_dialog;
};

} // namespace

void dismissOnOutsideClick(QDialog* dialog) {
    if (dialog == nullptr) {
        return;
    }
    qApp->installEventFilter(new OutsideClickFilter(dialog));
}

} // namespace bazashi::ui
