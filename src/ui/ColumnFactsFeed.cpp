// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ColumnFactsFeed.h"

#include <QPointer>

namespace bazashi::ui {

void followColumnFacts(ResultTableModel* model, app::Connection* connection) {
    if (model == nullptr || connection == nullptr) {
        return;
    }
    const QPointer<app::Connection> source(connection);

    // Whatever is known now: everything, when another page of the same
    // result comes back, and nothing yet for a table nobody has asked about.
    const auto refresh = [model, source] {
        if (!source.isNull() && model->columnCount() > 0) {
            model->setColumnFacts(source->columnFacts(model->columns()));
        }
    };
    const auto lookUp = [model, source, refresh] {
        if (source.isNull() || model->columnCount() == 0) {
            return;
        }
        refresh();
        source->requestColumnFacts(model->columns());
    };

    // beginResult() is a reset; clear() is too, and has no columns to ask
    // about.
    QObject::connect(model, &QAbstractItemModel::modelReset, model, lookUp);
    QObject::connect(connection, &app::Connection::columnFactsArrived, model, refresh);
    lookUp();
}

} // namespace bazashi::ui
