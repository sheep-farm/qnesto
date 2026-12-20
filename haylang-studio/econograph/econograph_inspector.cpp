// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_inspector.h"
#include "econograph_theme.h"

#include <QApplication>
#include <QColor>
#include <QEvent>
#include <QFont>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QTreeWidgetItem>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace econograph {

namespace {

constexpr int kPageSize = 200;
constexpr int kRoleAction = Qt::UserRole + 10;

QString scalarText(const QJsonValue& value) {
    if (value.isNull() || value.isUndefined()) return QStringLiteral("null");
    if (value.isBool()) return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (number != 0.0 && std::abs(number) < 1e-4)
            return QString::number(number, 'g', 6);
        return QString::number(number, 'g', 12);
    }
    return value.toString();
}

QString numberText(double number) {
    if (number != 0.0 && std::abs(number) < 1e-4)
        return QString::number(number, 'g', 6);
    return QString::number(number, 'g', 12);
}

QString statText(const QJsonValue& value) {
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        if (object.contains(QStringLiteral("value")))
            return scalarText(object.value(QStringLiteral("value")));
    }
    return scalarText(value);
}

// Section that populates its children on first expansion.
class LazyItem : public QTreeWidgetItem {
public:
    explicit LazyItem(QTreeWidgetItem* parent) : QTreeWidgetItem(parent) {
        auto* placeholder = new QTreeWidgetItem(this);
        placeholder->setFlags(Qt::NoItemFlags);
    }
    std::function<void(LazyItem*)> loader;

    void ensureLoaded() {
        if (loaded_) return;
        loaded_ = true;
        for (QTreeWidgetItem* child : takeChildren()) delete child;
        if (loader) loader(this);
    }

private:
    bool loaded_ = false;
};

// "Load more" row for paged arrays.
class MoreItem : public QTreeWidgetItem {
public:
    explicit MoreItem(QTreeWidgetItem* parent) : QTreeWidgetItem(parent) {
        setText(0, QStringLiteral("\u2026 load more"));
        setData(0, kRoleAction, QStringLiteral("more"));
        applyTheme(parent && parent->treeWidget()
                       ? parent->treeWidget()->palette()
                       : QApplication::palette());
    }
    void setDone(bool done) {
        done_ = done;
        applyTheme(treeWidget() ? treeWidget()->palette()
                                : QApplication::palette());
    }
    void applyTheme(const QPalette& palette) {
        setForeground(1, done_ ? econograph::theme::mutedText(palette)
                               : econograph::theme::linkText(palette));
    }
    std::function<void(MoreItem*)> onClick;

private:
    bool done_ = false;
};

QTreeWidgetItem* makeJsonItem(const QString& field, const QJsonValue& value);

void appendJsonValues(QTreeWidgetItem* parent, const QJsonArray& array,
                      int start, int end, QTreeWidgetItem* before) {
    int index = before ? parent->indexOfChild(before) : parent->childCount();
    for (int i = start; i < end; ++i) {
        QTreeWidgetItem* item = makeJsonItem(QStringLiteral("[%1]").arg(i), array.at(i));
        parent->insertChild(index++, item);
    }
}

void addPagedJson(QTreeWidgetItem* parent, const QJsonArray& array, int offset) {
    const int total = array.size();
    const int firstEnd = std::min(total, offset + kPageSize);
    appendJsonValues(parent, array, offset, firstEnd, nullptr);
    if (firstEnd >= total) return;

    auto* more = new MoreItem(parent);
    more->setText(1, QStringLiteral("%1 remaining").arg(total - firstEnd));
    auto next = std::make_shared<int>(firstEnd);
    auto done = std::make_shared<bool>(false);
    more->onClick = [parent, more, array, next, done](MoreItem*) {
        if (*done) return;
        const int total = array.size();
        const int start = *next;
        const int end = std::min(total, start + kPageSize);
        appendJsonValues(parent, array, start, end, more);
        *next = end;
        if (end >= total) {
            *done = true;
            more->setText(0, QStringLiteral("\u2026 end"));
            more->setText(1, QString());
            more->setData(0, kRoleAction, QVariant());
            more->setDone(true);
        } else {
            more->setText(1, QStringLiteral("%1 remaining").arg(total - end));
        }
    };
}

void addPagedVector(QTreeWidgetItem* parent,
                    const std::shared_ptr<const std::vector<double>>& vec,
                    int offset) {
    const int total = vec ? (int)vec->size() : 0;
    int end = std::min(total, offset + kPageSize);
    for (int i = offset; i < end; ++i) {
        auto* item = new QTreeWidgetItem(parent);
        item->setText(0, QStringLiteral("[%1]").arg(i));
        item->setText(1, numberText((*vec)[i]));
    }
    if (end >= total) return;

    auto* more = new MoreItem(parent);
    more->setText(1, QStringLiteral("%1 remaining").arg(total - end));
    auto next = std::make_shared<int>(end);
    auto done = std::make_shared<bool>(false);
    more->onClick = [parent, more, vec, next, done](MoreItem*) {
        if (*done) return;
        const int total = vec ? (int)vec->size() : 0;
        const int start = *next;
        int pageEnd = std::min(total, start + kPageSize);
        int index = parent->indexOfChild(more);
        for (int i = start; i < pageEnd; ++i) {
            auto* item = new QTreeWidgetItem();
            item->setText(0, QStringLiteral("[%1]").arg(i));
            item->setText(1, numberText((*vec)[i]));
            parent->insertChild(index++, item);
        }
        *next = pageEnd;
        if (pageEnd >= total) {
            *done = true;
            more->setText(0, QStringLiteral("\u2026 end"));
            more->setText(1, QString());
            more->setData(0, kRoleAction, QVariant());
            more->setDone(true);
        } else {
            more->setText(1, QStringLiteral("%1 remaining").arg(total - pageEnd));
        }
    };
}

QTreeWidgetItem* makeJsonItem(const QString& field, const QJsonValue& value) {
    if (value.isObject()) {
        auto* item = new LazyItem(nullptr);
        item->setText(0, field);
        const QJsonObject object = value.toObject();
        item->setText(1, QStringLiteral("{%1 fields}").arg(object.size()));
        item->loader = [item, object](LazyItem*) {
            for (auto it = object.begin(); it != object.end(); ++it)
                item->addChild(makeJsonItem(it.key(), it.value()));
        };
        return item;
    }
    if (value.isArray()) {
        auto* item = new LazyItem(nullptr);
        const QJsonArray array = value.toArray();
        item->setText(0, field);
        item->setText(1, QStringLiteral("[%1 items]").arg(array.size()));
        item->loader = [item, array](LazyItem*) {
            addPagedJson(item, array, 0);
        };
        return item;
    }
    auto* item = new QTreeWidgetItem();
    item->setText(0, field);
    item->setText(1, scalarText(value));
    return item;
}

QTreeWidgetItem* addField(QTreeWidgetItem* parent, const QString& field,
                          const QString& value, const QString& details = QString()) {
    auto* item = new QTreeWidgetItem(parent);
    item->setText(0, field);
    item->setText(1, value);
    item->setText(2, details);
    return item;
}

LazyItem* addSection(QTreeWidgetItem* parent, const QString& field,
                     const QString& value, const QString& details,
                     std::function<void(LazyItem*)> loader) {
    auto* item = new LazyItem(parent);
    item->setText(0, field);
    item->setText(1, value);
    item->setText(2, details);
    QFont font = item->font(0);
    font.setBold(true);
    item->setFont(0, font);
    item->loader = std::move(loader);
    return item;
}

} // namespace

QVector<QStringList> dataFrameTable(const PortValue& value, QStringList* columns,
                                    int maxRows) {
    if (columns) columns->clear();
    if (!value.hasValue || value.kind != PortKind::DataFrame) return {};

    const QJsonArray columnArray =
        value.rich.value(QStringLiteral("columns")).toArray();
    QVector<QJsonArray> arrays;
    arrays.reserve(columnArray.size());
    int rowCount = value.rich.value(QStringLiteral("n")).toInt();
    for (const auto& entry : columnArray) {
        const QJsonObject column = entry.toObject();
        if (columns)
            columns->append(column.value(QStringLiteral("name")).toString());
        const QJsonArray values =
            column.value(QStringLiteral("values")).toArray();
        rowCount = std::max(rowCount, (int)values.size());
        arrays.append(values);
    }

    const int visibleRows =
        maxRows >= 0 ? qMin(rowCount, maxRows) : rowCount;
    QVector<QStringList> rows(visibleRows);
    for (int row = 0; row < visibleRows; ++row) {
        QStringList cells;
        cells.reserve(arrays.size());
        for (const QJsonArray& values : arrays) {
            cells << (row < values.size() ? scalarText(values.at(row))
                                          : QString());
        }
        rows[row] = cells;
    }
    return rows;
}

ValueInspector::ValueInspector(const PortValue& value, QWidget* parent)
    : QWidget(parent), value_(value) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    tree_ = new QTreeWidget(this);
    tree_->setObjectName(QStringLiteral("econographValueInspector"));
    tree_->setColumnCount(3);
    tree_->setHeaderLabels({QStringLiteral("Field"), QStringLiteral("Value"),
                            QStringLiteral("Details")});
    tree_->setRootIsDecorated(true);
    tree_->setUniformRowHeights(true);
    tree_->setIndentation(14);
    tree_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    tree_->setStyleSheet(econograph::theme::valueInspectorStyle(tree_->palette()));
    layout->addWidget(tree_);

    QObject::connect(tree_, &QTreeWidget::itemExpanded, this,
                     [](QTreeWidgetItem* item) {
                         if (auto* lazy = dynamic_cast<LazyItem*>(item))
                             lazy->ensureLoaded();
                     });
    QObject::connect(tree_, &QTreeWidget::itemClicked, this,
                     [this](QTreeWidgetItem* item, int) { activateItem(item); });

    build();
    applyTheme();
}

void ValueInspector::applyTheme() {
    if (!tree_) return;
    const QPalette palette = tree_->palette();
    tree_->setStyleSheet(econograph::theme::valueInspectorStyle(palette));
    std::function<void(QTreeWidgetItem*)> visit = [&](QTreeWidgetItem* item) {
        if (!item) return;
        if (auto* more = dynamic_cast<MoreItem*>(item)) more->applyTheme(palette);
        for (int i = 0; i < item->childCount(); ++i) visit(item->child(i));
    };
    for (int i = 0; i < tree_->topLevelItemCount(); ++i)
        visit(tree_->topLevelItem(i));
}

void ValueInspector::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event && event->type() == QEvent::PaletteChange) applyTheme();
}

void ValueInspector::activateItem(QTreeWidgetItem* item) {
    if (auto* more = dynamic_cast<MoreItem*>(item))
        if (more->onClick) more->onClick(more);
}

void ValueInspector::build() {
    auto* root = new QTreeWidgetItem(tree_);
    switch (value_.kind) {
    case PortKind::DataFrame: buildDataFrame(root); break;
    case PortKind::Model: buildModel(root); break;
    case PortKind::Series: buildSeries(root); break;
    case PortKind::List:
    case PortKind::Matrix: buildList(root); break;
    case PortKind::Json: buildJson(root); break;
    case PortKind::Text: buildText(root); break;
    case PortKind::Number:
        root->setText(0, QStringLiteral("Number"));
        root->setText(1, numberText(value_.number));
        break;
    case PortKind::Bool:
        root->setText(0, QStringLiteral("Boolean"));
        root->setText(1, value_.boolean ? QStringLiteral("true") : QStringLiteral("false"));
        break;
    }
    root->setExpanded(true);
}

void ValueInspector::buildDataFrame(QTreeWidgetItem* root) {
    const QJsonObject frame = value_.rich;
    const int rows = frame.value(QStringLiteral("n")).toInt();
    const QJsonArray columns = frame.value(QStringLiteral("columns")).toArray();
    root->setText(0, QStringLiteral("DataFrame"));
    root->setText(1, QStringLiteral("%1 \u00d7 %2").arg(rows).arg(columns.size()));
    addField(root, QStringLiteral("Rows"), QString::number(rows));
    addField(root, QStringLiteral("Columns"), QString::number(columns.size()));

    for (const auto& entry : columns) {
        const QJsonObject column = entry.toObject();
        const QString name = column.value(QStringLiteral("name")).toString();
        const QString type = column.value(QStringLiteral("type")).toString();
        const QJsonArray values = column.value(QStringLiteral("values")).toArray();
        auto* item = new LazyItem(root);
        item->setText(0, name);
        item->setText(1, type);
        item->setText(2, QStringLiteral("%1 values").arg(values.size()));
        item->loader = [item, values](LazyItem*) {
            int missing = 0;
            for (const auto& value : values)
                if (value.isNull() || value.isUndefined()) ++missing;
            QString details = QStringLiteral("%1 values").arg(values.size());
            if (missing) details += QStringLiteral(" \u00b7 %1 missing").arg(missing);
            item->setText(2, details);
            addPagedJson(item, values, 0);
        };
    }
}

void ValueInspector::buildModel(QTreeWidgetItem* root) {
    const QJsonObject model = value_.rich;
    const QString summary = model.value(QStringLiteral("summary")).toString();
    root->setText(0, QStringLiteral("Model"));
    root->setText(1, model.value(QStringLiteral("modelType")).toString());
    root->setText(2, summary);
    if (!summary.isEmpty())
        addField(root, QStringLiteral("Summary"), summary);

    const QJsonArray terms = model.value(QStringLiteral("terms")).toArray();
    const QJsonArray estimate = model.value(QStringLiteral("estimate")).toArray();
    const QJsonArray stdError = model.value(QStringLiteral("stdError")).toArray();
    const QJsonArray statistic = model.value(QStringLiteral("statistic")).toArray();
    const QJsonArray pValue = model.value(QStringLiteral("pValue")).toArray();
    const QJsonArray confLow = model.value(QStringLiteral("confLow")).toArray();
    const QJsonArray confHigh = model.value(QStringLiteral("confHigh")).toArray();

    if (!estimate.isEmpty()) {
        addSection(root, QStringLiteral("Coefficients"),
                   QStringLiteral("%1 terms").arg(estimate.size()), QString(),
                   [terms, estimate, stdError, statistic, pValue, confLow, confHigh](LazyItem* item) {
            for (int i = 0; i < estimate.size(); ++i) {
                const QString name = i < terms.size()
                    ? terms.at(i).toString()
                    : QStringLiteral("[%1]").arg(i);
                auto* row = new QTreeWidgetItem(item);
                row->setText(0, name);
                row->setText(1, scalarText(estimate.at(i)));
                QStringList details;
                if (i < stdError.size())
                    details << QStringLiteral("se=%1").arg(scalarText(stdError.at(i)));
                if (i < statistic.size())
                    details << QStringLiteral("t=%1").arg(scalarText(statistic.at(i)));
                if (i < pValue.size())
                    details << QStringLiteral("p=%1").arg(scalarText(pValue.at(i)));
                if (i < confLow.size() && i < confHigh.size())
                    details << QStringLiteral("[%1, %2]")
                                   .arg(scalarText(confLow.at(i)),
                                        scalarText(confHigh.at(i)));
                row->setText(2, details.join(QStringLiteral(", ")));
            }
        });
    }

    const QJsonObject stats = model.value(QStringLiteral("stats")).toObject();
    if (!stats.isEmpty()) {
        addSection(root, QStringLiteral("Fit statistics"),
                   QStringLiteral("%1 entries").arg(stats.size()), QString(),
                   [stats](LazyItem* item) {
            for (auto it = stats.begin(); it != stats.end(); ++it) {
                auto* row = new QTreeWidgetItem(item);
                row->setText(0, it.key());
                row->setText(1, statText(it.value()));
                if (it.value().isObject()) {
                    row->setText(2, it.value().toObject()
                                        .value(QStringLiteral("kind")).toString());
                }
            }
        });
    }

    for (const char* key : {"residuals", "fitted", "confLow", "confHigh"}) {
        const QString name = QString::fromLatin1(key);
        if (!model.contains(name)) continue;
        const QJsonArray array = model.value(name).toArray();
        if (array.isEmpty()) continue;
        addSection(root, name, QStringLiteral("%1 values").arg(array.size()), QString(),
                   [array](LazyItem* item) { addPagedJson(item, array, 0); });
    }

    if (!terms.isEmpty()) {
        auto* list = addField(root, QStringLiteral("Terms"),
                              QStringLiteral("%1").arg(terms.size()));
        for (const auto& term : terms) {
            auto* row = new QTreeWidgetItem(list);
            row->setText(0, term.toString());
        }
    }
}

void ValueInspector::buildSeries(QTreeWidgetItem* root) {
    const QJsonObject series = value_.rich;
    const QString name = series.value(QStringLiteral("name")).toString();
    const QJsonArray values = series.value(QStringLiteral("values")).toArray();
    root->setText(0, QStringLiteral("Series"));
    root->setText(1, name);
    root->setText(2, QStringLiteral("%1 values").arg(values.size()));
    addField(root, QStringLiteral("Length"), QString::number(values.size()));
    addSection(root, QStringLiteral("Values"),
               QStringLiteral("%1 values").arg(values.size()), QString(),
               [values](LazyItem* item) { addPagedJson(item, values, 0); });
}

void ValueInspector::buildList(QTreeWidgetItem* root) {
    const bool matrix = value_.kind == PortKind::Matrix;
    root->setText(0, matrix ? QStringLiteral("Matrix") : QStringLiteral("List"));
    const int size = value_.vec ? (int)value_.vec->size() : 0;
    root->setText(1, QStringLiteral("%1 values").arg(size));
    if (matrix) {
        addField(root, QStringLiteral("Rows"), QString::number(value_.rows));
        addField(root, QStringLiteral("Columns"), QString::number(value_.cols));
    }
    addSection(root, QStringLiteral("Values"),
               QStringLiteral("%1 values").arg(size), QString(),
               [vec = value_.vec](LazyItem* item) { addPagedVector(item, vec, 0); });
}

void ValueInspector::buildText(QTreeWidgetItem* root) {
    QString text = value_.text;
    root->setText(0, QStringLiteral("Text"));
    root->setText(1, QStringLiteral("%1 characters").arg(text.size()));
    QString preview = text;
    const int limit = 400;
    if (preview.size() > limit) preview = preview.left(limit) + QStringLiteral("\u2026");
    preview.replace('\n', QStringLiteral(" \u23ce "));
    auto* content = addField(root, QStringLiteral("Content"), preview);
    content->setToolTip(1, text);
}

void ValueInspector::buildJson(QTreeWidgetItem* root) {
    const QJsonObject object = value_.rich;
    root->setText(0, QStringLiteral("Object"));
    root->setText(1, QStringLiteral("{%1 fields}").arg(object.size()));
    if (!value_.summary.isEmpty()) addField(root, QStringLiteral("Summary"), value_.summary);
    for (auto it = object.begin(); it != object.end(); ++it)
        root->addChild(makeJsonItem(it.key(), it.value()));
}


} // namespace econograph
