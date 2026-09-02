// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/WrapAround.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QEvent>
#include <QKeyEvent>
#include <QObject>
#include <QWidget>

namespace bazashi::ui {
namespace {

/// The combo a key event belongs to: the widget itself when the popup is
/// closed, and the popup's view when it is open.
QComboBox* comboFor(QObject* watched) {
    if (auto* combo = qobject_cast<QComboBox*>(watched)) {
        return combo;
    }
    if (auto* view = qobject_cast<QAbstractItemView*>(watched)) {
        for (QWidget* walk = view->parentWidget(); walk != nullptr; walk = walk->parentWidget()) {
            if (auto* combo = qobject_cast<QComboBox*>(walk)) {
                return combo;
            }
        }
    }
    return nullptr;
}

class ComboWrapFilter : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::KeyPress) {
            return QObject::eventFilter(watched, event);
        }

        auto* key = static_cast<QKeyEvent*>(event);
        const bool up = key->key() == Qt::Key_Up;
        const bool down = key->key() == Qt::Key_Down;
        if ((!up && !down) || key->modifiers() != Qt::NoModifier) {
            return QObject::eventFilter(watched, event);
        }

        QComboBox* combo = comboFor(watched);
        if (combo == nullptr || combo->count() < 2) {
            return QObject::eventFilter(watched, event);
        }

        // Only at the ends. Everywhere else Qt's own handling is correct, and
        // taking the key would break separators and type-ahead.
        const int index = combo->currentIndex();
        if (up && index == 0) {
            combo->setCurrentIndex(combo->count() - 1);
            return true;
        }
        if (down && index == combo->count() - 1) {
            combo->setCurrentIndex(0);
            return true;
        }
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

void installComboWrapAround(QObject& application) {
    application.installEventFilter(new ComboWrapFilter(&application));
}

} // namespace bazashi::ui
