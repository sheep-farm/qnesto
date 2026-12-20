// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "econograph_engine.h"

#include <QStringList>
#include <QVector>
#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;

namespace econograph {

// Tabular projection of a DataFrame port: column names and row-major display
// cells (nulls become "null", numbers use the inspector's formatting).
QVector<QStringList> dataFrameTable(const PortValue& value,
                                    QStringList* columns = nullptr,
                                    int maxRows = -1);

// Hierarchical, lazy inspector for one port value. Data is loaded page by
// page: sections expand on demand and arrays grow through "load more" items.
// The widget owns a copy of the envelope, so it stays consistent while the
// graph runs.
class ValueInspector : public QWidget {
    Q_OBJECT
public:
    explicit ValueInspector(const PortValue& value, QWidget* parent = nullptr);
    QTreeWidget* tree() const { return tree_; }
    // Activates a lazy item (used by clicks and by tests).
    void activateItem(QTreeWidgetItem* item);
    // Re-applies the light/dark palette to the tree and its load-more rows.
    void applyTheme();

protected:
    void changeEvent(QEvent* event) override;

private:
    void build();
    void buildDataFrame(QTreeWidgetItem* root);
    void buildModel(QTreeWidgetItem* root);
    void buildSeries(QTreeWidgetItem* root);
    void buildList(QTreeWidgetItem* root);
    void buildText(QTreeWidgetItem* root);
    void buildJson(QTreeWidgetItem* root);

    PortValue value_;
    QTreeWidget* tree_ = nullptr;
};

} // namespace econograph
