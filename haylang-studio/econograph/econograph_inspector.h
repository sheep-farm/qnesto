#pragma once

#include "econograph_engine.h"

#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;

namespace econograph {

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

// Opens a modal dialog around the inspector.
void showValueInspector(QWidget* parent, const QString& title, const PortValue& value);

} // namespace econograph
