#include "econograph_canvas.h"
#include "econograph_hayclient.h"
#include "econograph_runtime.h"

#include <QGraphicsSceneMouseEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QWheelEvent>
#include <QPainter>
#include <QPen>
#include <QBrush>
#include <QColor>
#include <QCursor>
#include <QMenu>
#include <QInputDialog>
#include <QLineEdit>
#include <QDialog>
#include <QPlainTextEdit>
#include <QVBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QScrollBar>
#include <QKeySequence>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <cmath>
#include <set>
#include <vector>

namespace econograph {

namespace {

QColor portTypeColor(const PortType& type) {
    switch (type.kind) {
    case PortTypeKind::Number: return QColor("#60a5fa");
    case PortTypeKind::Bool: return QColor("#c084fc");
    case PortTypeKind::Text: return QColor("#94a3b8");
    case PortTypeKind::List: return QColor("#2dd4bf");
    case PortTypeKind::Matrix: return QColor("#14b8a6");
    case PortTypeKind::DataFrame: return QColor("#4ade80");
    case PortTypeKind::Series: return QColor("#22d3ee");
    case PortTypeKind::Model: return QColor("#fbbf24");
    case PortTypeKind::Json: return QColor("#f472b6");
    case PortTypeKind::Any: return QColor("#8b949e");
    }
    return QColor("#8b949e");
}

PortValue portFromEnvelope(const QJsonObject& envelope) {
    PortValue value;
    const QString kind = envelope.value("kind").toString();
    if (kind == "number" || kind == "int") {
        value.kind = PortKind::Number;
        value.number = envelope.value("value").toDouble();
        value.hasValue = true;
    } else if (kind == "bool") {
        value.kind = PortKind::Bool;
        value.boolean = envelope.value("value").toBool();
        value.hasValue = true;
    } else if (kind == "text") {
        value.kind = PortKind::Text;
        value.text = envelope.value("value").toString();
        value.hasValue = true;
    } else if (kind == "list") {
        const QJsonArray items = envelope.value("items").toArray();
        auto numbers = std::make_shared<std::vector<double>>();
        bool allNumbers = true;
        for (const auto& item : items) {
            const QJsonObject object = item.toObject();
            const QString itemKind = object.value("kind").toString();
            if (itemKind != "number" && itemKind != "int") { allNumbers = false; break; }
            numbers->push_back(object.value("value").toDouble());
        }
        value.hasValue = true;
        if (allNumbers) {
            value.kind = PortKind::List;
            value.vec = std::move(numbers);
            value.summary = QStringLiteral("list(%1)").arg(items.size());
        } else {
            value.kind = PortKind::List;
            value.rich = envelope;
            value.summary = QStringLiteral("list(%1)").arg(items.size());
        }
    } else if (kind == "dataframe") {
        value.kind = PortKind::DataFrame;
        value.rich = envelope;
        value.summary = envelope.value("summary").toString();
        if (value.summary.isEmpty()) {
            const int n = envelope.value("n").toInt();
            const int columns = envelope.value("columns").toArray().size();
            value.summary = QStringLiteral("DataFrame %1x%2").arg(n).arg(columns);
        }
        value.hasValue = true;
    } else if (kind == "model") {
        value.kind = PortKind::Model;
        value.rich = envelope;
        value.summary = envelope.value("summary").toString();
        if (value.summary.isEmpty())
            value.summary = envelope.value("modelType").toString();
        value.hasValue = true;
    } else if (kind == "series") {
        value.kind = PortKind::Series;
        value.rich = envelope;
        value.summary = envelope.value("name").toString();
        value.hasValue = true;
    } else if (kind == "dict" || kind == "plot" || kind == "geometry" ||
               kind == "opaque") {
        value.kind = PortKind::Json;
        value.rich = envelope;
        value.summary = envelope.value("summary").toString();
        value.hasValue = true;
    }
    return value;
}

QJsonObject listEnvelope(const PortValue& value) {
    if (value.kind == PortKind::List) return portValueEnvelope(value);
    QJsonArray items;
    items.append(portValueEnvelope(value));
    return QJsonObject{{"kind", "list"}, {"items", items}};
}

} // namespace

// ---------- PortItem ----------
PortItem::PortItem(bool isOutput, int index, NodeItem* parent, const QString& label)
    : QGraphicsEllipseItem(-6, -6, 12, 12, parent),
      isOutput_(isOutput), index_(index), nodeItem_(parent), label_(label) {
    setBrush(QBrush(isOutput ? QColor("#4ade80") : QColor("#60a5fa")));
    setPen(QPen(QColor("#1e293b"), 1));
    setZValue(10);
    setAcceptHoverEvents(true);
    setAcceptedMouseButtons(Qt::NoButton);
}

void PortItem::setType(const PortType& type) {
    type_ = type;
    setBrush(QBrush(portTypeColor(type_)));
    QString tooltip = label_.isEmpty() ? QStringLiteral("port %1").arg(index_ + 1) : label_;
    tooltip += QStringLiteral(" \u2014 ") + portTypeName(type_);
    setToolTip(tooltip);
    update();
}

void PortItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) {
    Q_UNUSED(option); Q_UNUSED(widget);
    if (dimmed_) {
        painter->setBrush(QBrush(QColor("#475569")));
        painter->setPen(QPen(QColor("#334155"), 1));
    } else if (highlighted_ || hovered_) {
        painter->setBrush(QBrush(isOutput_ ? QColor("#86efac") : QColor("#93c5fd")));
        painter->setPen(QPen(QColor("#ffffff"), 2));
    } else {
        painter->setBrush(brush());
        painter->setPen(pen());
    }
    painter->drawEllipse(rect());
    // Draw label or cardinal inside the node
    QString display = label_.isEmpty() ? QString::number(index_ + 1) : label_;
    painter->setPen(QPen(dimmed_ ? QColor("#64748b") : QColor("#e2e8f0")));
    QFont font = painter->font();
    font.setPointSize(8);
    painter->setFont(font);
    // Same distance from port for both IN and OUT labels (12px from port edge)
    QFontMetrics fm(font);
    int textWidth = fm.horizontalAdvance(display);
    if (isOutput_) {
        painter->drawText(QPointF(-textWidth - 12, 4), display);
    } else {
        painter->drawText(QPointF(12, 4), display);
    }
}

void PortItem::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    QGraphicsEllipseItem::mousePressEvent(event);
}

void PortItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event) {
    Q_UNUSED(event);
    hovered_ = true;
    update();
    // If wiring, highlight as potential target
    QGraphicsScene* sc = scene();
    if (sc) {
        for (QGraphicsView* v : sc->views()) {
            if (auto* canvas = qobject_cast<GraphCanvas*>(v)) {
                if (canvas->connectingFrom() && !isOutput_) {
                    setHighlighted(true);
                }
            }
        }
    }
}

void PortItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event) {
    Q_UNUSED(event);
    hovered_ = false;
    // Don't unhighlight if this is the source port during wiring
    QGraphicsScene* sc = scene();
    bool isSource = false;
    if (sc) {
        for (QGraphicsView* v : sc->views()) {
            if (auto* canvas = qobject_cast<GraphCanvas*>(v)) {
                if (canvas->connectingFrom() == this) isSource = true;
            }
        }
    }
    if (!isSource) highlighted_ = false;
    update();
}

// ---------- NodeItem ----------
NodeItem::NodeItem(int nodeId, Graph* graph, QGraphicsItem* parent)
    : QGraphicsRectItem(0, 0, 120, 80, parent), nodeId_(nodeId), graph_(graph) {
    Node* node = this->node();
    if (node) {
        setRect(0, 0, node->width, node->height);
        setPos(node->x, node->y);
    }
    setBrush(QBrush(QColor("#1e293b")));
    setPen(QPen(QColor("#475569"), 1.5));
    setFlags(QGraphicsItem::ItemIsMovable | QGraphicsItem::ItemIsSelectable |
             QGraphicsItem::ItemSendsGeometryChanges);
    setZValue(5);
    updatePorts();
}

Node* NodeItem::node() const {
    return graph_ ? graph_->find(nodeId_) : nullptr;
}

void NodeItem::updatePorts() {
    for (auto* p : inputPorts_) { if (scene()) scene()->removeItem(p); delete p; }
    for (auto* p : outputPorts_) { if (scene()) scene()->removeItem(p); delete p; }
    inputPorts_.clear();
    outputPorts_.clear();

    Node* n = node();
    if (!n) return;
    // Port area starts after title (leave ~24px margin at top)
    float portTop = 24.0f;
    float portHeight = n->height - portTop;
    for (int i = 0; i < n->nIn; ++i) {
        QString label;
        if (i < (int)n->inLabels.size()) label = QString::fromStdString(n->inLabels[i]);
        auto* port = new PortItem(false, i, this, label);
        port->setType(i < (int)n->inTypes.size() ? n->inTypes[i] : PortType{});
        float y = portTop + (portHeight / (n->nIn + 1)) * (i + 1);
        port->setPos(0, y);
        inputPorts_.push_back(port);
    }
    for (int i = 0; i < n->nOut; ++i) {
        QString label;
        if (i < (int)n->outLabels.size()) label = QString::fromStdString(n->outLabels[i]);
        auto* port = new PortItem(true, i, this, label);
        port->setType(i < (int)n->outTypes.size() ? n->outTypes[i] : PortType{});
        float y = portTop + (portHeight / (n->nOut + 1)) * (i + 1);
        port->setPos(n->width, y);
        outputPorts_.push_back(port);
    }
}

PortItem* NodeItem::inputPort(int idx) const {
    if (idx >= 0 && idx < (int)inputPorts_.size()) return inputPorts_[idx];
    return nullptr;
}

PortItem* NodeItem::outputPort(int idx) const {
    if (idx >= 0 && idx < (int)outputPorts_.size()) return outputPorts_[idx];
    return nullptr;
}

void NodeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) {
    Q_UNUSED(option); Q_UNUSED(widget);
    // Selection highlight
    if (isSelected()) {
        painter->setPen(QPen(QColor("#3b82f6"), 2.5));
        painter->setBrush(QBrush(QColor("#1e3a5f")));
    } else {
        painter->setBrush(brush());
        painter->setPen(pen());
    }
    painter->drawRoundedRect(rect(), 6, 6);
    Node* state = node();
    QColor executionBorder;
    if (state && !state->scriptError.empty())
        executionBorder = QColor("#f85149");
    else if (executing_)
        executionBorder = QColor("#f59e0b");
    else if (lastExecuted_)
        executionBorder = QColor("#22c55e");
    if (executionBorder.isValid()) {
        painter->setPen(QPen(executionBorder, 2.5));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(rect(), 6, 6);
    }
    if (state && state->breakpoint) {
        painter->setPen(QPen(QColor("#7f1d1d"), 1));
        painter->setBrush(QColor("#ef4444"));
        painter->drawEllipse(QPointF(rect().right() - 10, 10), 5, 5);
    }
    painter->setPen(QPen(QColor("#e2e8f0")));
    QFont font = painter->font();
    font.setBold(true);
    font.setPointSize(9);
    painter->setFont(font);
    QString title;
    Node* n = node();
    if (n) {
        if (!n->title.empty()) title = QString::fromStdString(n->title);
        else if (n->type == NodeType::Script) title = "script";
        else title = "node";
    } else {
        title = "node";
    }
    painter->drawText(rect().adjusted(8, 4, -8, -4), Qt::AlignTop | Qt::AlignLeft, title);
    font.setBold(false);
    font.setPointSize(8);
    painter->setFont(font);
    painter->setPen(QPen(QColor("#94a3b8")));
    QString typeLabel = (n && n->type == NodeType::Script) ? "script" :
                        (n && n->type == NodeType::Scope) ? "scope" : "node";
    painter->drawText(rect().adjusted(8, 18, -8, -4), Qt::AlignTop | Qt::AlignLeft, typeLabel);
}

void NodeItem::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    // Save position for undo
    dragStartPos_ = pos();
    // Output ports start a forward connection
    for (auto* port : outputPorts_) {
        if (port->contains(port->mapFromScene(event->scenePos()))) {
            if (scene() && !scene()->views().isEmpty()) {
                if (auto* canvas = qobject_cast<GraphCanvas*>(scene()->views().first())) {
                    canvas->startWiring(port, false);
                }
            }
            event->accept();
            return;
        }
    }
    // Input ports start a reverse connection
    for (auto* port : inputPorts_) {
        if (port->contains(port->mapFromScene(event->scenePos()))) {
            if (scene() && !scene()->views().isEmpty()) {
                if (auto* canvas = qobject_cast<GraphCanvas*>(scene()->views().first())) {
                    canvas->startWiring(port, true);
                }
            }
            event->accept();
            return;
        }
    }
    QGraphicsRectItem::mousePressEvent(event);
}

void NodeItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event) {
    // Create move undo command if position changed
    if (pos() != dragStartPos_) {
        if (scene() && !scene()->views().isEmpty()) {
            if (auto* canvas = qobject_cast<GraphCanvas*>(scene()->views().first())) {
                QPointF oldPos = dragStartPos_;
                QPointF newPos = pos();
                // Stores the node id, never the item: the scene is rebuilt
                // whenever ports change, so item pointers would dangle.
                class MoveNodeCommand : public QUndoCommand {
                public:
                    MoveNodeCommand(GraphCanvas* canvas, int nodeId,
                                   QPointF oldPos, QPointF newPos)
                        : canvas_(canvas), nodeId_(nodeId),
                          oldPos_(oldPos), newPos_(newPos) {
                        setText("Move Node");
                    }
                    void redo() override { moveTo(newPos_); }
                    void undo() override { moveTo(oldPos_); }
                private:
                    void moveTo(QPointF p) {
                        if (auto* n = canvas_->graph()->find(nodeId_)) {
                            n->x = p.x();
                            n->y = p.y();
                        }
                        for (QGraphicsItem* it : canvas_->scene()->items())
                            if (auto* ni = dynamic_cast<NodeItem*>(it))
                                if (ni->nodeId() == nodeId_) ni->setPos(p);
                    }
                    GraphCanvas* canvas_;
                    int nodeId_;
                    QPointF oldPos_, newPos_;
                };
                canvas->undoStack()->push(
                    new MoveNodeCommand(canvas, nodeId(), oldPos, newPos));
            }
        }
    }
    QGraphicsRectItem::mouseReleaseEvent(event);
}

QVariant NodeItem::itemChange(GraphicsItemChange change, const QVariant& value) {
    if (change == QGraphicsItem::ItemSelectedHasChanged) {
        if (value.toBool()) {
            setZValue(100);  // bring to front
        } else {
            setZValue(5);    // restore
        }
    }
    if (change == QGraphicsItem::ItemPositionHasChanged) {
        if (auto* n = node()) { n->x = pos().x(); }
        if (auto* n = node()) { n->y = pos().y(); }
        if (scene()) {
            for (QGraphicsItem* item : scene()->items()) {
                if (auto* wire = dynamic_cast<WireItem*>(item)) {
                    if ((wire->fromPort() && wire->fromPort()->nodeItem() == this) ||
                        (wire->toPort() && wire->toPort()->nodeItem() == this))
                        wire->updatePath();
                }
            }
        }
    }
    return QGraphicsRectItem::itemChange(change, value);
}

// ---------- WireItem ----------
WireItem::WireItem(PortItem* from, PortItem* to, bool feedback)
    : QGraphicsPathItem(), from_(from), to_(to), feedback_(feedback) {
    QPen wirePen(feedback ? QColor("#f59e0b") : QColor("#64748b"), 2);
    if (feedback) wirePen.setStyle(Qt::DashLine);
    setPen(wirePen);
    setFlag(QGraphicsItem::ItemIsSelectable, true);
    setAcceptHoverEvents(true);
    setCursor(Qt::PointingHandCursor);
    setZValue(1);
    updatePath();
}

void WireItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
                     QWidget* widget) {
    Q_UNUSED(option); Q_UNUSED(widget);
    QPen wirePen = pen();
    if (invalid_) {
        wirePen.setColor(QColor("#f85149"));
        wirePen.setStyle(Qt::DashLine);
        wirePen.setWidthF(2.0);
    }
    if (isSelected()) {
        wirePen.setColor(QColor("#3b82f6"));
        wirePen.setWidthF(3.0);
    } else if (hovered_) {
        wirePen.setColor(feedback_ ? QColor("#fbbf24") : QColor("#94a3b8"));
        wirePen.setWidthF(2.5);
    }
    painter->setPen(wirePen);
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(path());
}

QPainterPath WireItem::shape() const {
    QPainterPathStroker stroker;
    stroker.setWidth(12);
    return stroker.createStroke(path());
}

void WireItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event) {
    Q_UNUSED(event);
    hovered_ = true;
    update();
}

void WireItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event) {
    Q_UNUSED(event);
    hovered_ = false;
    update();
}

void WireItem::updatePath() {
    if (!from_ || !to_) return;
    QPointF start = from_->scenePos();
    QPointF end = to_->scenePos();

    QPainterPath path;
    QPointF arrowFrom = start;
    QPointF endEdge = end;

    if (from_->nodeItem() && from_->nodeItem() == to_->nodeItem()) {
        // Self-loop: route around the node so the wire stays visible and
        // selectable outside the node body.
        const QRectF box = from_->nodeItem()->sceneBoundingRect();
        const double side = 26.0;
        const double lift = 26.0;
        const QPointF p1(start.x() + side, start.y());
        const QPointF p2(start.x() + side, box.top() - lift);
        const QPointF p3(end.x() - side, box.top() - lift);
        const QPointF p4(end.x() - side, end.y());
        QPointF dir = end - p4;
        const double len = std::sqrt(dir.x() * dir.x() + dir.y() * dir.y());
        endEdge = len > 0 ? end - (dir / len) * 6.0 : end;
        path.moveTo(start);
        path.lineTo(p1);
        path.lineTo(p2);
        path.lineTo(p3);
        path.lineTo(p4);
        path.lineTo(endEdge);
        arrowFrom = p4;
    } else {
        // Offset the end to the port edge (port radius ~6).
        const double portRadius = 6.0;
        QPointF dir = end - start;
        const double len = std::sqrt(dir.x() * dir.x() + dir.y() * dir.y());
        endEdge = len > 0 ? end - (dir / len) * portRadius : end;
        const double dx = endEdge.x() - start.x();
        const double ctrl = std::abs(dx) * 0.5;
        path.moveTo(start);
        path.cubicTo(start.x() + ctrl, start.y(),
                     endEdge.x() - ctrl, endEdge.y(),
                     endEdge.x(), endEdge.y());
        arrowFrom = path.pointAtPercent(0.95);
    }

    // Arrow head at the destination port edge.
    const double angle = std::atan2(endEdge.y() - arrowFrom.y(),
                                    endEdge.x() - arrowFrom.x());
    const double arrowSize = 8;
    const QPointF arrowP1 = endEdge - QPointF(std::cos(angle - M_PI / 6) * arrowSize,
                                              std::sin(angle - M_PI / 6) * arrowSize);
    const QPointF arrowP2 = endEdge - QPointF(std::cos(angle + M_PI / 6) * arrowSize,
                                              std::sin(angle + M_PI / 6) * arrowSize);
    path.moveTo(arrowP1);
    path.lineTo(endEdge);
    path.lineTo(arrowP2);
    setPath(path);
}

// View command relay
class ViewRelay : public qnesto::sdk::Subscriber {
public:
    explicit ViewRelay(GraphCanvas* canvas) : canvas_(canvas) {}
    void on_message(void*, int event, const std::any& payload) override {
        if (event != 0 || !payload.has_value()) return;
        try {
            std::string text = std::any_cast<std::string>(payload);
            // Parse cmd field
            std::string cmd;
            size_t pos = text.find("cmd=");
            if (pos != std::string::npos) {
                cmd = text.substr(pos + 4);
                size_t end = cmd.find(' ');
                if (end != std::string::npos) cmd = cmd.substr(0, end);
            }
            if (!canvas_) return;
            if (cmd == "zoom_in") {
                canvas_->scale(1.15, 1.15);
            } else if (cmd == "zoom_out") {
                canvas_->scale(1.0 / 1.15, 1.0 / 1.15);
            } else if (cmd == "zoom_reset") {
                canvas_->resetTransform();
            }
        } catch (const std::bad_any_cast&) {}
    }
private:
    GraphCanvas* canvas_;
};

// ---------- GraphCanvas ----------
GraphCanvas::GraphCanvas(Graph* graph, QWidget* parent)
    : QGraphicsView(parent), graph_(graph) {
    scene_ = new QGraphicsScene(this);
    scene_->setSceneRect(0, 0, 10000, 10000);
    setScene(scene_);
    // Default scrollbars visible
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // Start at top-left corner (delayed to ensure range is set)
    QTimer::singleShot(0, this, [this]() {
        horizontalScrollBar()->setValue(0);
        verticalScrollBar()->setValue(0);
    });
    setRenderHint(QPainter::Antialiasing);
    setDragMode(QGraphicsView::RubberBandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setBackgroundBrush(QBrush(QColor("#0f172a")));
}

GraphCanvas::~GraphCanvas() {
    if (server_) {
        // In-flight callbacks must not touch a canvas that is going away.
        ++serverToken_;
        sessionActive_ = false;
        server_->stop();
        server_ = nullptr;
    }
#if !defined(Q_OS_WASM)
    if (process_) {
        process_->setProperty("cancelled", true);
        if (process_->state() != QProcess::NotRunning) {
            process_->kill();
            process_->waitForFinished(300);
        }
    }
    process_ = nullptr;
#endif
    delete graph_;
    graph_ = nullptr;
}

void GraphCanvas::refreshExecutionHighlight() {
    for (QGraphicsItem* item : scene_->items())
        if (auto* ni = dynamic_cast<NodeItem*>(item))
            ni->setExecutionState(ni->nodeId() == executing_,
                                  ni->nodeId() == lastExecuted_);
}

void GraphCanvas::beginSession() {
    if (!graph_) return;
    order_ = graph_->evaluationOrder();
    for (auto& n : graph_->nodes) {
        n.inputs.assign(n.nIn, PortValue{});
        n.outputs.assign(n.nOut, PortValue{});
        for (size_t i = 0; i < n.initialOutputs.size() && i < n.outputs.size(); ++i)
            n.outputs[i] = n.initialOutputs[i];
        n.scriptError.clear();
        n.executed = false;
    }
    orderIndex_ = 0;
    stepCount_ = 0;
    iterationStep_ = 0;
    iteration_ = 1;
    iterationsDone_ = 0;
    converged_ = false;
    lastDelta_ = 0.0;
    lastExecuted_ = -1;
    executing_ = -1;
    pausedNode_ = -1;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    sessionActive_ = false;
    feedbackGraph_ = graph_->hasFeedback();
    previousOutputs_ = graph_->snapshotOutputs();
    rebuildFromGraph();
    if (graph_->nodes.empty()) {
        emit logMessage(QStringLiteral("debug: nothing to run"));
        return;
    }
    if (order_.size() != graph_->nodes.size()) {
        emit logMessage(QStringLiteral(
            "debug: algebraic loop without a feedback wire"));
        return;
    }
    sessionActive_ = true;
    emit logMessage(QStringLiteral("debug: %1 nodes%2")
                        .arg((int)order_.size())
                        .arg(feedbackGraph_ ? QStringLiteral(" with feedback")
                                            : QString()));
    emit iterationStarted(iteration_);
    emit stepped();
}

void GraphCanvas::markDescendantsDirty(int nodeId) {
    if (!graph_) return;
    // Feedback graphs re-run as a whole, so every node is treated as dirty.
    if (graph_->hasFeedback()) {
        markAllDirty();
        return;
    }
    std::vector<int> stack{nodeId};
    std::set<int> seen{nodeId};
    while (!stack.empty()) {
        const int current = stack.back();
        stack.pop_back();
        for (const auto& edge : graph_->edges) {
            if (edge.feedback || edge.from != current) continue;
            if (Node* target = graph_->find(edge.to)) target->dirty = true;
            if (seen.insert(edge.to).second) stack.push_back(edge.to);
        }
    }
}

void GraphCanvas::markNodeDirty(int nodeId) {
    if (!graph_) return;
    if (Node* node = graph_->find(nodeId)) node->dirty = true;
    markDescendantsDirty(nodeId);
    notifyDirtyState();
}

void GraphCanvas::notifyDirtyState() {
    emit dirtyStateChanged(hasDirtyNodes());
}

void GraphCanvas::failType(Node& node, const QString& title, const QString& message) {
    node.scriptError = message.toStdString();
    emit logMessage(QStringLiteral("[%1] type error: %2").arg(title, message));
    for (QGraphicsItem* item : scene_->items()) {
        if (auto* ni = dynamic_cast<NodeItem*>(item)) {
            if (ni->nodeId() == node.id) {
                ni->setToolTip(message);
                ni->update();
            }
        }
    }
    stopRun();
}

void GraphCanvas::markAllDirty() {
    if (!graph_) return;
    for (auto& node : graph_->nodes) node.dirty = true;
    notifyDirtyState();
}

bool GraphCanvas::hasDirtyNodes() const {
    if (!graph_) return false;
    for (const auto& node : graph_->nodes)
        if (node.dirty) return true;
    return false;
}

void GraphCanvas::startDirtyRun() {
    if (!graph_ || running_) return;
    if (graph_->nodes.empty()) {
        emit logMessage(QStringLiteral("debug: nothing to run"));
        return;
    }
    // A paused session must not continue with a partial order.
    if (sessionActive_) stopRun();

    if (graph_->hasFeedback()) {
        emit logMessage(QStringLiteral(
            "debug: feedback graph, incremental run falls back to all nodes"));
        startRun();
        return;
    }
    if (!hasDirtyNodes()) {
        emit logMessage(QStringLiteral("debug: no changed nodes"));
        return;
    }

    const std::vector<int> fullOrder = graph_->evaluationOrder();
    if (fullOrder.size() != graph_->nodes.size()) {
        emit logMessage(QStringLiteral(
            "debug: algebraic loop without a feedback wire"));
        return;
    }
    order_.clear();
    for (int id : fullOrder) {
        const Node* node = graph_->find(id);
        if (node && node->dirty) order_.push_back(id);
    }
    // Clean nodes keep their outputs and inputs; nothing is cleared here.
    orderIndex_ = 0;
    stepCount_ = 0;
    iterationStep_ = 0;
    iteration_ = 1;
    iterationsDone_ = 0;
    converged_ = false;
    lastDelta_ = 0.0;
    lastExecuted_ = -1;
    executing_ = -1;
    pausedNode_ = -1;
    runAll_ = true;
    stopAtBreakpoints_ = false;
    feedbackGraph_ = false;
    previousOutputs_ = graph_->snapshotOutputs();
    sessionActive_ = true;
    emit logMessage(QStringLiteral("debug: %1 changed nodes").arg((int)order_.size()));
    emit iterationStarted(iteration_);
    emit stepped();
    advance();
}

void GraphCanvas::startRun() {
    if (!graph_ || running_) return;
    if (!sessionActive_) beginSession();
    if (!sessionActive_) return;
    runAll_ = true;
    stopAtBreakpoints_ = false;   // F5 runs to the end
    pausedNode_ = -1;
    advance();
}

void GraphCanvas::startDebug() {
    if (!graph_ || running_) return;
    if (!sessionActive_) beginSession();
    if (!sessionActive_) return;
    runAll_ = true;
    stopAtBreakpoints_ = true;    // Ctrl+F5 stops at breakpoints
    advance();
}

void GraphCanvas::stepRun() {
    if (!graph_ || running_) return;
    if (!sessionActive_) beginSession();
    if (!sessionActive_) return;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    advance();
}

void GraphCanvas::stepOnce() {
    stepRun();
}

void GraphCanvas::toggleBreakpoint(int nodeId) {
    Node* node = graph_ ? graph_->find(nodeId) : nullptr;
    if (!node) return;
    node->breakpoint = !node->breakpoint;
    const QString title = node->title.empty()
        ? QStringLiteral("node")
        : QString::fromStdString(node->title);
    emit logMessage(QStringLiteral("debug: breakpoint %1 at %2")
                        .arg(node->breakpoint ? QStringLiteral("set")
                                              : QStringLiteral("removed"), title));
    for (QGraphicsItem* item : scene_->items())
        if (auto* ni = dynamic_cast<NodeItem*>(item))
            if (ni->nodeId() == nodeId) ni->update();
}

void GraphCanvas::pauseExecution() {
    running_ = false;
    executing_ = -1;
    refreshExecutionHighlight();
    emit runStateChanged(false);
}

bool GraphCanvas::finishIteration() {
    iterationsDone_ = iteration_;
    if (!feedbackGraph_) {
        finishSession();
        return false;
    }
    lastDelta_ = graph_->outputDelta(previousOutputs_);
    const double tolerance = graph_->tolerance > 0.0 ? graph_->tolerance : 1e-6;
    const int limit = graph_->maxIterations > 0 ? graph_->maxIterations : 64;
    if (lastDelta_ <= tolerance) {
        converged_ = true;
        emit logMessage(QStringLiteral("debug: converged after %1 iterations (delta %2)")
                            .arg(iteration_).arg(lastDelta_));
        finishSession();
        return false;
    }
    if (iteration_ >= limit) {
        emit logMessage(QStringLiteral("debug: iteration limit reached (%1), delta %2")
                            .arg(iteration_).arg(lastDelta_));
        finishSession();
        return false;
    }
    ++iteration_;
    orderIndex_ = 0;
    iterationStep_ = 0;
    previousOutputs_ = graph_->snapshotOutputs();
    emit logMessage(QStringLiteral("debug: iteration %1").arg(iteration_));
    return true;
}

void GraphCanvas::advance() {
    if (!graph_ || !sessionActive_) return;
    while (sessionActive_) {
        if (orderIndex_ >= order_.size()) {
            if (!finishIteration()) return;
            emit iterationStarted(iteration_);
            if (!runAll_) {
                pauseExecution();
                return;
            }
            continue;
        }
        Node* node = graph_->find(order_[orderIndex_]);
        if (!node) { ++orderIndex_; continue; }
        const int nodeId = node->id;
        const QString title = node->title.empty()
            ? (node->type == NodeType::Script ? QStringLiteral("script")
                                              : QStringLiteral("node"))
            : QString::fromStdString(node->title);

        // A breakpoint pauses before the node runs; resuming executes it.
        if (stopAtBreakpoints_ && node->breakpoint && pausedNode_ != nodeId) {
            pausedNode_ = nodeId;
            executing_ = nodeId;
            running_ = false;
            refreshExecutionHighlight();
            emit logMessage(QStringLiteral("debug: breakpoint at %1").arg(title));
            emit debugPaused(nodeId, iteration_, iterationStep_ + 1, title);
            emit runStateChanged(false);
            return;
        }
        pausedNode_ = -1;
        ++orderIndex_;
        executing_ = nodeId;
        if (!running_) {
            running_ = true;
            emit runStateChanged(true);
        }
        refreshExecutionHighlight();
        graph_->collectInputs(*node, feedbackGraph_ ? &previousOutputs_ : nullptr);
        QString typeError;
        if (!graph_->validateInputTypes(*node, &typeError)) {
            failType(*node, title, typeError);
            return;
        }
        if (node->type == NodeType::Script && !node->script.empty()) {
            traceNode(*node, false);
            launchScript(*node);   // runs asynchronously; finishNodeRun continues
            return;
        }
        if (node->execute) node->execute(*node);
        QString outputError;
        if (!graph_->validateOutputTypes(*node, &outputError)) {
            failType(*node, title, outputError);
            return;
        }
        completeStep(nodeId, title);
        if (!runAll_) {
            if (orderIndex_ >= order_.size()) {
                if (!finishIteration()) return;
                emit iterationStarted(iteration_);
            }
            pauseExecution();
            return;
        }
    }
}

void GraphCanvas::completeStep(int nodeId, const QString& title) {
    if (Node* node = graph_ ? graph_->find(nodeId) : nullptr) {
        node->executed = true;
        // A failed node stays dirty so the next incremental run retries it.
        if (node->scriptError.empty()) node->dirty = false;
    }
    notifyDirtyState();
    ++stepCount_;
    ++iterationStep_;
    lastExecuted_ = nodeId;
    executing_ = -1;
    refreshExecutionHighlight();
    if (feedbackGraph_)
        emit logMessage(QStringLiteral("debug: iteration %1, step %2: %3")
                            .arg(iteration_).arg(iterationStep_).arg(title));
    else
        emit logMessage(QStringLiteral("debug: step %1: %2").arg(stepCount_).arg(title));
    emit stepExecuted(nodeId, iteration_, iterationStep_, title);
    emit stepped();
}

void GraphCanvas::finishNodeRun(int nodeId, const QString& title) {
    if (!sessionActive_) return;
    completeStep(nodeId, title);
    if (macroStop_) {
        finishByMacro();
        return;
    }
    if (pauseAfterNode_) {
        pauseAfterNode_ = false;
        if (stopAtBreakpoints_ && runAll_) {
            running_ = false;
            executing_ = -1;
            refreshExecutionHighlight();
            emit logMessage(QStringLiteral("debug: paused after %1").arg(title));
            emit debugPausedAfter(nodeId, iteration_, iterationStep_, title);
            emit runStateChanged(false);
            return;
        }
    }
    if (!runAll_) {
        if (orderIndex_ >= order_.size()) {
            if (!finishIteration()) return;
            emit iterationStarted(iteration_);
        }
        pauseExecution();
        return;
    }
    advance();
}

void GraphCanvas::finishSession() {
    const bool hadSession = sessionActive_;
    sessionActive_ = false;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    running_ = false;
    executing_ = -1;
    pausedNode_ = -1;
    pauseAfterNode_ = false;
    macroStop_ = false;
    macroAssert_ = false;
    refreshExecutionHighlight();
    if (hadSession) {
        if (feedbackGraph_)
            emit logMessage(QStringLiteral("debug: finished (%1 iterations, %2 steps)")
                                .arg(iterationsDone_).arg(stepCount_));
        else
            emit logMessage(QStringLiteral("debug: finished (%1 steps)").arg(stepCount_));
        emit debugFinished();
    }
    emit runStateChanged(false);
}

void GraphCanvas::stopRun() {
    ++serverToken_;
    const bool active = running_ || sessionActive_;
    running_ = false;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    sessionActive_ = false;
    executing_ = -1;
    pausedNode_ = -1;
    pauseAfterNode_ = false;
    macroStop_ = false;
    macroAssert_ = false;
#if !defined(Q_OS_WASM)
    if (process_) {
        process_->setProperty("cancelled", true);
        if (process_->state() != QProcess::NotRunning) process_->kill();
    }
#endif
    refreshExecutionHighlight();
    if (active) {
        emit logMessage(QStringLiteral("debug: stopped after %1 steps").arg(stepCount_));
        emit debugStopped();
        emit runStateChanged(false);
    }
}

void GraphCanvas::resetRun() {
    stopRun();
    if (server_) server_->resetSession();
    if (!graph_) return;
    markAllDirty();
    for (auto& n : graph_->nodes) {
        n.inputs.assign(n.nIn, PortValue{});
        n.outputs.assign(n.nOut, PortValue{});
        for (size_t i = 0; i < n.initialOutputs.size() && i < n.outputs.size(); ++i)
            n.outputs[i] = n.initialOutputs[i];
        n.scriptError.clear();
        n.executed = false;
    }
    macroStop_ = false;
    macroAssert_ = false;
    macroStopNode_ = -1;
    macroStopTitle_.clear();
    macroStopReason_.clear();
    pauseAfterNode_ = false;
    order_.clear();
    orderIndex_ = 0;
    stepCount_ = 0;
    iterationStep_ = 0;
    iteration_ = 0;
    iterationsDone_ = 0;
    converged_ = false;
    lastDelta_ = 0.0;
    lastExecuted_ = -1;
    executing_ = -1;
    pausedNode_ = -1;
    sessionActive_ = false;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    feedbackGraph_ = false;
    previousOutputs_.clear();
    rebuildFromGraph();
    emit stepped();
}

bool GraphCanvas::traceWanted(const Node& node, bool output, int index) {
    if (node.traceAll) return true;
    QString label;
    if (output) {
        if (index < (int)node.outLabels.size())
            label = QString::fromStdString(node.outLabels[index]);
    } else {
        if (index < (int)node.inLabels.size())
            label = QString::fromStdString(node.inLabels[index]);
    }
    const QString cardinal = QString::number(index + 1);
    for (const auto& raw : node.traceTokens) {
        const QString token = QString::fromStdString(raw);
        if (token == QLatin1String("all")) return true;
        if (token == QLatin1String("in") && !output) return true;
        if (token == QLatin1String("out") && output) return true;
        if (!label.isEmpty() && token == label) return true;
        if (token == cardinal) return true;
    }
    return false;
}

void GraphCanvas::traceNode(const Node& node, bool outputs) {
    if (!node.traceAll && node.traceTokens.empty()) return;
    const QString title = node.title.empty()
        ? (node.type == NodeType::Script ? QStringLiteral("script")
                                         : QStringLiteral("node"))
        : QString::fromStdString(node.title);
    QStringList parts;
    const int count = outputs ? node.nOut : node.nIn;
    for (int i = 0; i < count; ++i) {
        if (!traceWanted(node, outputs, i)) continue;
        const std::vector<std::string>& labels = outputs ? node.outLabels : node.inLabels;
        const QString label = i < (int)labels.size() && !labels[i].empty()
            ? QString::fromStdString(labels[i])
            : QString::number(i + 1);
        const PortValue& value = outputs
            ? (i < (int)node.outputs.size() ? node.outputs[i] : PortValue{})
            : (i < (int)node.inputs.size() ? node.inputs[i] : PortValue{});
        QString text = portValueText(value);
        if (text.isEmpty()) text = QStringLiteral("\u2014");
        parts << label + QStringLiteral(" = ") + text;
    }
    if (parts.isEmpty()) return;
    emit logMessage(QStringLiteral("[TRACE %1] %2: %3")
                        .arg(title, outputs ? QStringLiteral("out")
                                            : QStringLiteral("in"),
                             parts.join(QStringLiteral(", "))));
}

void GraphCanvas::finishByMacro() {
    const bool assertFailure = macroAssert_;
    const QString title = macroStopTitle_;
    const QString reason = macroStopReason_;
    const int nodeId = macroStopNode_;
    const int iteration = iteration_;
    const int step = iterationStep_;

    macroStop_ = false;
    macroAssert_ = false;
    macroStopNode_ = -1;
    macroStopTitle_.clear();
    macroStopReason_.clear();
    pauseAfterNode_ = false;

    sessionActive_ = false;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    running_ = false;
    executing_ = -1;
    pausedNode_ = -1;
    refreshExecutionHighlight();

    QString message = assertFailure
        ? QStringLiteral("debug: assert failed at %1").arg(title)
        : QStringLiteral("debug: stopped by @STOP at %1").arg(title);
    if (!reason.isEmpty()) message += QStringLiteral(": ") + reason;
    emit logMessage(message);
    emit debugStoppedByMacro(nodeId, iteration, step, title, reason, assertFailure);
    emit runStateChanged(false);
}

void GraphCanvas::launchScriptWithServer(Node& node, const QString& title) {
    const int nodeId = node.id;
    // Session variables are namespaced per node: every output must stay
    // addressable after later nodes run, and inputs must not collide either.
    const std::string prefix = "__n" + std::to_string(nodeId) + "_";
    const std::string scalarPrefix = prefix + "in_";
    const std::string listPrefix = prefix + "inlist_";
    const std::string outputPrefix = prefix + "out_";
    const std::string program = graph_->scriptProgramBound(
        node, scalarPrefix, listPrefix, outputPrefix);

    // Only bind the variables the script really reads. Sending a model as a
    // list, for example, is invalid in the runtime and must not happen for
    // scripts that never use @INLIST.
    QJsonObject inputs;
    for (int i = 0; i < node.nIn; ++i) {
        const PortValue& value = i < (int)node.inputs.size()
            ? node.inputs[i] : PortValue{};
        const bool wantsScalar = program.find(scalarPrefix + std::to_string(i + 1)) !=
                                 std::string::npos;
        const bool wantsList = program.find(listPrefix + std::to_string(i + 1)) !=
                               std::string::npos;
        if (!wantsScalar && !wantsList) continue;

        const QString name = QString::fromStdString(scalarPrefix) +
                             QString::number(i + 1);
        const QString listName = QString::fromStdString(listPrefix) +
                                 QString::number(i + 1);
        const bool byRef = !value.sessionRef.isEmpty() && !value.delayed;
        // Match the legacy substitution: an unconnected input reads as zero
        // unless a default was declared.
        PortValue bound = value;
        if (!bound.hasValue) {
            bound = PortValue{};
            bound.number = 0.0;
            bound.hasValue = true;
        }

        if (wantsScalar) {
            if (byRef) {
                inputs[name] = QJsonObject{{"ref", value.sessionRef}};
            } else if (value.kind == PortKind::Model && value.hasValue) {
                node.scriptError = "a model fed through a feedback edge cannot be "
                                   "serialized; remove the feedback edge";
                emit logMessage(QStringLiteral("[%1] %2")
                                    .arg(title, QString::fromStdString(node.scriptError)));
                finishNodeRun(nodeId, title);
                return;
            } else {
                inputs[name] = QJsonObject{{"value", portValueEnvelope(bound)}};
            }
        }
        if (wantsList)
            inputs[listName] = QJsonObject{{"value", listEnvelope(bound)}};
    }

    QStringList outputs;
    for (int i = 0; i < node.nOut; ++i)
        outputs << QString::fromStdString(outputPrefix) + QString::number(i + 1);

    const quint64 token = ++serverToken_;
    emit logMessage(QStringLiteral("debug: running %1").arg(title));

    server_->execute(QString::fromStdString(program), inputs, outputs,
                     [this, nodeId, title, token](const QJsonObject& result,
                                                  const QString& error) {
        if (token != serverToken_ || !sessionActive_) return;
        finishServerScript(nodeId, title, result, error);
    });
}

void GraphCanvas::finishServerScript(int nodeId, const QString& title,
                                     const QJsonObject& result,
                                     const QString& error) {
    Node* node = graph_ ? graph_->find(nodeId) : nullptr;
    if (!node) return;
    if (!error.isEmpty() || !result.value("error").toString().isEmpty()) {
        const QString message = !error.isEmpty()
            ? error : result.value("error").toString();
        node->scriptError = message.toStdString();
        for (int i = 0; i < node->nOut; ++i)
            node->outputs[i] = PortValue{};
        emit logMessage(QStringLiteral("[%1] error: %2").arg(title, message));
        finishNodeRun(nodeId, title);
        return;
    }

    const QJsonObject outputs = result.value("outputs").toObject();
    const QString prefix = QStringLiteral("__n%1_out_").arg(nodeId);
    for (int i = 0; i < node->nOut; ++i) {
        const QString name = prefix + QString::number(i + 1);
        if (outputs.contains(name)) {
            PortValue value = portFromEnvelope(outputs.value(name).toObject());
            value.sessionRef = name;
            node->outputs[i] = value;
        } else {
            node->outputs[i] = PortValue{};
        }
    }

    QString outputTypeError;
    if (!graph_->validateOutputTypes(*node, &outputTypeError)) {
        failType(*node, title, outputTypeError);
        return;
    }

    ScriptEvents events;
    graph_->parseScriptEvents(result.value("output").toString(), &events);
    node->scriptError.clear();
    traceNode(*node, true);
    emit logMessage(QStringLiteral("[%1] ok").arg(title));
    const QString stderrText = result.value("stderr").toString().trimmed();
    if (!stderrText.isEmpty())
        emit logMessage(QStringLiteral("[%1] %2").arg(title, stderrText));
    for (const auto& entry : events.logs)
        emit logMessage(QStringLiteral("[%1] %2 = %3")
                            .arg(title, entry.first, entry.second));
    if (!events.console.trimmed().isEmpty())
        emit logMessage(QStringLiteral("[%1]\n%2").arg(title, events.console.trimmed()));
    if (events.assertFailed) {
        macroAssert_ = true;
        macroStop_ = true;
        macroStopNode_ = nodeId;
        macroStopTitle_ = title;
        macroStopReason_ = QStringLiteral("assert: %1").arg(events.assertMessage);
        node->scriptError = macroStopReason_.toStdString();
        emit logMessage(QStringLiteral("[%1] %2").arg(title, macroStopReason_));
    } else if (events.stopRequested) {
        macroStop_ = true;
        macroStopNode_ = nodeId;
        macroStopTitle_ = title;
        macroStopReason_ = events.stopReason;
    }
    if (events.pauseRequested && stopAtBreakpoints_) {
        pauseAfterNode_ = true;
    } else if (events.pauseRequested) {
        emit logMessage(QStringLiteral("[%1] @PAUSE ignored outside debug").arg(title));
    }

    for (QGraphicsItem* item : scene_->items()) {
        if (auto* ni = dynamic_cast<NodeItem*>(item))
            if (ni->nodeId() == nodeId) {
                ni->setToolTip(QString::fromStdString(node->scriptError));
                ni->update();
            }
    }
    finishNodeRun(nodeId, title);
}

void GraphCanvas::launchScript(Node& node) {
    const int nodeId = node.id;
    const QString title = node.title.empty()
        ? QStringLiteral("script")
        : QString::fromStdString(node.title);
    if (!serverTried_) {
        serverTried_ = true;
        auto* candidate = new HayClient(this);
        if (candidate->start()) server_ = candidate;
        else candidate->deleteLater();
    }
    if (server_ && server_->isReady()) {
        launchScriptWithServer(node, title);
        return;
    }

#if defined(Q_OS_WASM)
    node.scriptError = "Hayashi runtime is not available";
    emit logMessage(QStringLiteral("[%1] %2")
                        .arg(title, QString::fromStdString(node.scriptError)));
    finishNodeRun(nodeId, title);
    return;
#else
    if (hayPath_.isEmpty()) hayPath_ = QStandardPaths::findExecutable("hay");
    if (hayPath_.isEmpty()) {
        node.scriptError = "hay executable not found in PATH";
        emit logMessage(QStringLiteral("[%1] %2")
                            .arg(title, QString::fromStdString(node.scriptError)));
        finishNodeRun(nodeId, title);
        return;
    }

    const std::string program = graph_->scriptProgram(node);
    auto* proc = new QProcess(this);
    auto* tmp = new QTemporaryFile(QDir::tempPath() + "/econograph_XXXXXX.hay", proc);
    if (!tmp->open()) {
        node.scriptError = "cannot create temporary script file";
        emit logMessage(QStringLiteral("[%1] %2")
                            .arg(title, QString::fromStdString(node.scriptError)));
        delete proc;
        finishNodeRun(nodeId, title);
        return;
    }
    tmp->write(program.c_str(), (qint64)program.size());
    tmp->flush();

    proc->setProperty("cancelled", false);
    proc->setProperty("handled", false);
    process_ = proc;
    processNodeId_ = nodeId;
    emit logMessage(QStringLiteral("debug: running %1").arg(title));

    QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     this, [this, proc, nodeId, title](int code, QProcess::ExitStatus status) {
        if (proc->property("handled").toBool()) return;
        proc->setProperty("handled", true);
        const bool cancelled = proc->property("cancelled").toBool();
        const QByteArray out = proc->readAllStandardOutput();
        const QByteArray err = proc->readAllStandardError();
        if (process_ == proc) {
            process_ = nullptr;
            processNodeId_ = -1;
        }
        if (cancelled || !sessionActive_) {
            proc->deleteLater();
            return;
        }
        if (Node* n = graph_ ? graph_->find(nodeId) : nullptr) {
            if (status == QProcess::NormalExit && code == 0) {
                ScriptEvents events;
                graph_->applyScriptOutput(*n, QString::fromUtf8(out), &events);
                QString outputTypeError;
                if (!graph_->validateOutputTypes(*n, &outputTypeError)) {
                    failType(*n, title, outputTypeError);
                    proc->deleteLater();
                    return;
                }
                n->scriptError.clear();
                traceNode(*n, true);
                emit logMessage(QStringLiteral("[%1] ok").arg(title));
                for (const auto& entry : events.logs)
                    emit logMessage(QStringLiteral("[%1] %2 = %3")
                                        .arg(title, entry.first, entry.second));
                if (!events.console.trimmed().isEmpty())
                    emit logMessage(QStringLiteral("[%1]\n%2")
                                        .arg(title, events.console.trimmed()));
                if (events.assertFailed) {
                    macroAssert_ = true;
                    macroStop_ = true;
                    macroStopNode_ = nodeId;
                    macroStopTitle_ = title;
                    macroStopReason_ = QStringLiteral("assert: %1")
                                           .arg(events.assertMessage);
                    n->scriptError = macroStopReason_.toStdString();
                    emit logMessage(QStringLiteral("[%1] %2").arg(title, macroStopReason_));
                } else if (events.stopRequested) {
                    macroStop_ = true;
                    macroStopNode_ = nodeId;
                    macroStopTitle_ = title;
                    macroStopReason_ = events.stopReason;
                }
                if (events.pauseRequested && stopAtBreakpoints_) {
                    pauseAfterNode_ = true;
                } else if (events.pauseRequested) {
                    emit logMessage(QStringLiteral("[%1] @PAUSE ignored outside debug")
                                        .arg(title));
                }
            } else {
                QString message = QString::fromUtf8(err).trimmed();
                if (message.isEmpty())
                    message = QStringLiteral("hay exited with code %1").arg(code);
                n->scriptError = message.toStdString();
                emit logMessage(QStringLiteral("[%1] error: %2").arg(title, message));
            }
            for (QGraphicsItem* item : scene_->items()) {
                if (auto* ni = dynamic_cast<NodeItem*>(item))
                    if (ni->nodeId() == nodeId) {
                        ni->setToolTip(QString::fromStdString(n->scriptError));
                        ni->update();
                    }
            }
        }
        proc->deleteLater();
        finishNodeRun(nodeId, title);
    });

    QObject::connect(proc, &QProcess::errorOccurred, this,
                     [this, proc, nodeId, title](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        if (proc->property("handled").toBool()) return;
        proc->setProperty("handled", true);
        if (process_ == proc) {
            process_ = nullptr;
            processNodeId_ = -1;
        }
        if (Node* n = graph_ ? graph_->find(nodeId) : nullptr) {
            n->scriptError = "failed to start hay";
            emit logMessage(QStringLiteral("[%1] %2")
                                .arg(title, QString::fromStdString(n->scriptError)));
        }
        proc->deleteLater();
        if (sessionActive_ && !proc->property("cancelled").toBool())
            finishNodeRun(nodeId, title);
    });

    proc->start(hayPath_, QStringList{tmp->fileName()});
#endif
}

PortItem* GraphCanvas::connectingFrom() const { return connectingFrom_; }

ModelRuntime* GraphCanvas::liveRuntime() {
    auto* runtime = findChild<ModelRuntime*>(QString(), Qt::FindDirectChildrenOnly);
    if (!runtime) runtime = new ModelRuntime(this, this);
    return runtime;
}

void GraphCanvas::setHost(qnesto::sdk::HostContext* host) {
    host_ = host;
    if (!host || !host->shell()) return;
    host->ensure_channel("view.commands");
    auto sub = std::make_shared<ViewRelay>(this);
    viewConn_ = std::make_unique<qnesto::sdk::Connection>(
        std::move(host->bus()->subscribe("view.commands", sub)));
}

void GraphCanvas::rebuildFromGraph() {
    if (!scene_ || !graph_) return;
    scene_->clear();
    // Everything was destroyed by clear(): drop stale wiring state.
    pendingWire_ = nullptr;
    clearWiringHighlights(); connectingFrom_ = nullptr;
    reversedWiring_ = false;

    for (const auto& node : graph_->nodes) {
        auto* item = new NodeItem(node.id, graph_, nullptr);
        scene_->addItem(item);
    }
    for (const auto& edge : graph_->edges) {
        NodeItem* src = nullptr;
        NodeItem* dst = nullptr;
        for (QGraphicsItem* item : scene_->items()) {
            if (auto* ni = dynamic_cast<NodeItem*>(item)) {
                if (ni->nodeId() == edge.from) src = ni;
                if (ni->nodeId() == edge.to) dst = ni;
            }
        }
        if (!src || !dst) continue;
        auto* fromPort = src->outputPort(edge.fromPort);
        auto* toPort = dst->inputPort(edge.toPort);
        if (fromPort && toPort) {
            auto* wire = new WireItem(fromPort, toPort, edge.feedback);
            Node* source = src->node();
            Node* target = dst->node();
            QString reason;
            const bool valid = source && target &&
                connectionTypesCompatible(*source, edge.fromPort, *target,
                                          edge.toPort, &reason);
            wire->setInvalid(!valid);
            if (!valid) wire->setToolTip(reason);
            scene_->addItem(wire);
        }
    }
    refreshExecutionHighlight();
}

void GraphCanvas::addNode(NodeType type, float x, float y) {
    int id = graph_->addNode(x, y, type);
    Node* node = graph_->find(id);
    if (node) {
        if (type == NodeType::Script) node->title = "script";
        else if (type == NodeType::Dedicated) node->title = "node";
        else if (type == NodeType::Scope) node->title = "scope";
        auto* item = new NodeItem(node->id, graph_, nullptr);
        // Deselect all others, select new
        if (scene()) {
            for (QGraphicsItem* i : scene()->items()) {
                i->setSelected(false);
            }
        }
        item->setSelected(true);
        scene_->addItem(item);
    }
    notifyDirtyState();
}

bool GraphCanvas::canConnectPorts(PortItem* from, PortItem* to, QString* reason) const {
    if (!from || !to || !graph_) return false;
    if (from == to) return false;
    NodeItem* fromNode = from->nodeItem();
    NodeItem* toNode = to->nodeItem();
    if (!fromNode || !toNode) return false;
    if (fromNode == toNode) {
        if (reason) *reason = QStringLiteral("a node cannot connect to itself");
        return false;
    }
    PortItem* source = nullptr;
    PortItem* target = nullptr;
    if (from->isOutput() && !to->isOutput()) {
        source = from;
        target = to;
    } else if (!from->isOutput() && to->isOutput()) {
        source = to;
        target = from;
    } else {
        return false;
    }
    const Node* src = graph_->find(source->nodeItem()->nodeId());
    const Node* dst = graph_->find(target->nodeItem()->nodeId());
    if (!src || !dst) return false;
    const int sourcePort = source->index();
    const int targetPort = target->index();
    if (sourcePort < 0 || sourcePort >= (int)src->outTypes.size()) return false;
    if (targetPort < 0 || targetPort >= (int)dst->inTypes.size()) return false;

    for (const auto& edge : graph_->edges) {
        if (edge.from == src->id && edge.fromPort == sourcePort &&
            edge.to == dst->id && edge.toPort == targetPort) {
            if (reason) *reason = QStringLiteral("already connected");
            return false;
        }
    }

    return connectionTypesCompatible(*src, sourcePort, *dst, targetPort, reason);
}

bool GraphCanvas::connectionTypesCompatible(const Node& source, int sourcePort,
                                            const Node& target, int targetPort,
                                            QString* reason) const {
    if (sourcePort < 0 || sourcePort >= (int)source.outTypes.size()) return false;
    if (targetPort < 0 || targetPort >= (int)target.inTypes.size()) return false;
    const PortType sourceType = source.outTypes[sourcePort];
    const PortType targetType = target.inTypes[targetPort];
    if (sourceType.kind == PortTypeKind::Any || targetType.kind == PortTypeKind::Any)
        return true;

    // Revalidating an existing wire must not count itself as fan-in.
    int existing = 0;
    for (const auto& edge : graph_->edges)
        if (edge.to == target.id && edge.toPort == targetPort &&
            !(edge.from == source.id && edge.fromPort == sourcePort))
            ++existing;

    const bool listContext = targetType.kind == PortTypeKind::List || existing > 0;
    PortType effective = sourceType;
    if (listContext) {
        if (sourceType.kind != PortTypeKind::List &&
            sourceType.kind != PortTypeKind::Number &&
            sourceType.kind != PortTypeKind::Bool &&
            sourceType.kind != PortTypeKind::Text) {
            if (reason)
                *reason = QStringLiteral(
                    "rich lists require reference lists (List<DataFrame>/List<Model>)");
            return false;
        }
        if (sourceType.kind != PortTypeKind::List) {
            effective = PortType{};
            effective.kind = PortTypeKind::List;
            effective.element = sourceType.kind;
        }
    }
    if (effective.kind == PortTypeKind::List &&
        effective.element == PortTypeKind::Model) {
        if (reason) *reason = QStringLiteral("List<Model> requires reference lists");
        return false;
    }
    if (!portTypesCompatible(effective, targetType)) {
        if (reason) {
            *reason = QStringLiteral("%1 cannot feed %2")
                          .arg(portTypeName(effective), portTypeName(targetType));
        }
        return false;
    }
    return true;
}

void GraphCanvas::clearWiringHighlights() {
    if (!scene_) return;
    for (QGraphicsItem* item : scene_->items())
        if (auto* port = dynamic_cast<PortItem*>(item)) port->setDimmed(false);
}

void GraphCanvas::refreshWiringCompatibility() {
    if (!scene_ || !connectingFrom_) return;
    const bool sourceIsOutput = connectingFrom_->isOutput();
    for (QGraphicsItem* item : scene_->items()) {
        auto* port = dynamic_cast<PortItem*>(item);
        if (!port || port == connectingFrom_) continue;
        bool dim = false;
        if (sourceIsOutput == port->isOutput()) {
            dim = true;   // needs the opposite direction
        } else {
            QString reason;
            dim = !canConnectPorts(connectingFrom_, port, &reason);
        }
        port->setDimmed(dim);
    }
}

void GraphCanvas::startWiring(PortItem* port, bool reversed) {
    if (!port) return;
    connectingFrom_ = port;
    reversedWiring_ = reversed;
    port->setHighlighted(true);
    pendingWire_ = new WireItem(port, port);
    scene_->addItem(pendingWire_); refreshWiringCompatibility();
    refreshWiringCompatibility();
}

void GraphCanvas::wheelEvent(QWheelEvent* event) {
    Q_UNUSED(event);
    // Zoom handled by View menu actions (view.commands channel)
}

void GraphCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        QGraphicsItem* item = itemAt(event->pos());
        auto* nodeItem = dynamic_cast<NodeItem*>(item);
        QMenu menu(this);
        QAction* addScript = menu.addAction("Add Script Node");
        QAction* deleteWire = nullptr;
        if (auto* wireItem = dynamic_cast<WireItem*>(item))
            deleteWire = menu.addAction("Delete Connection");
        QAction* renameNode = nullptr;
        QAction* breakpointNode = nullptr;
        if (nodeItem && nodeItem->node()) {
            renameNode = menu.addAction("Rename");
            menu.addSeparator();
            breakpointNode = menu.addAction(nodeItem->node()->breakpoint
                                                ? "Remove Breakpoint"
                                                : "Add Breakpoint");
        }
        QAction* chosen = menu.exec(event->globalPos());
        if (chosen == addScript) {
            QPointF scenePos = mapToScene(event->pos());
            int newId = graph_->addNode(scenePos.x(), scenePos.y(), NodeType::Script);
            rebuildFromGraph();
            for (QGraphicsItem* item : scene_->items())
                if (auto* ni = dynamic_cast<NodeItem*>(item))
                    ni->setSelected(ni->nodeId() == newId);
        }
        if (chosen == deleteWire) {
            if (auto* wireItem = dynamic_cast<WireItem*>(item)) {
                if (auto* from = wireItem->fromPort()) {
                    if (auto* to = wireItem->toPort()) {
                        markNodeDirty(to->nodeItem()->nodeId());
                        graph_->removeEdge(from->nodeItem()->nodeId(), from->index(),
                                           to->nodeItem()->nodeId(), to->index());
                        rebuildFromGraph();
                    }
                }
            }
        }
        if (chosen == breakpointNode && nodeItem) {
            toggleBreakpoint(nodeItem->nodeId());
        }
        if (chosen == renameNode && nodeItem) {
            Node* n = nodeItem->node();
            if (n) {
                bool ok = false;
                QString current = QString::fromStdString(n->title);
                QString newName = QInputDialog::getText(this, "Rename Node",
                    "Node name:", QLineEdit::Normal, current, &ok);
                if (ok && !newName.isEmpty()) {
                    n->title = newName.toStdString();
                    nodeItem->update();
                    emit nodeTitleChanged(n->id, newName);
                }
            }
        }
        return;
    }

    // Click-to-click wiring
    QGraphicsItem* item = itemAt(event->pos());
    if (auto* port = dynamic_cast<PortItem*>(item)) {
        if (connectingFrom_ && port->isDimmed()) {
            emit logMessage(QStringLiteral("debug: incompatible port types"));
            return;
        }
        if (connectingFrom_) {
            // Already wiring - try to complete connection
            if (port != connectingFrom_ && port->nodeItem() != connectingFrom_->nodeItem()) {
                bool isOutput = port->isOutput();
                PortItem* src = connectingFrom_;
                PortItem* dst = port;
                int fromId, fromPort, toId, toPort;

                if (connectingFrom_->isOutput()) {
                    // Started from output, need input target
                    if (isOutput) {
                        // Clicked another output - change source
                        connectingFrom_->setHighlighted(false);
                        connectingFrom_ = port;
                        port->setHighlighted(true);
                        // Recreate pending wire from new source
                        if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; }
                        pendingWire_ = new WireItem(port, port);
                        scene_->addItem(pendingWire_); refreshWiringCompatibility();
                        return;
                    }
                    // Valid: output -> input
                    fromId = src->nodeItem()->nodeId();
                    fromPort = src->index();
                    toId = dst->nodeItem()->nodeId();
                    toPort = dst->index();
                    if (graph_->connect(fromId, fromPort, toId, toPort)) {
                        markNodeDirty(toId);
                        // Rewiring can replace an edge on the target input;
                        // rebuild so the scene matches the model exactly.
                        connectingFrom_->setHighlighted(false);
                        if (pendingWire_) {
                            scene_->removeItem(pendingWire_);
                            delete pendingWire_;
                            pendingWire_ = nullptr;
                        }
                        clearWiringHighlights(); connectingFrom_ = nullptr;
                        rebuildFromGraph();
                        return;
                    }
                } else {
                    // Started from input, need output target
                    if (!isOutput) {
                        // Clicked another input - change source
                        connectingFrom_->setHighlighted(false);
                        connectingFrom_ = port;
                        port->setHighlighted(true);
                        if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; }
                        pendingWire_ = new WireItem(port, port);
                        scene_->addItem(pendingWire_); refreshWiringCompatibility();
                        return;
                    }
                    // Valid: output (clicked) -> input (started)
                    fromId = dst->nodeItem()->nodeId();
                    fromPort = dst->index();
                    toId = src->nodeItem()->nodeId();
                    toPort = src->index();
                    if (graph_->connect(fromId, fromPort, toId, toPort)) {
                        markNodeDirty(toId);
                        connectingFrom_->setHighlighted(false);
                        if (pendingWire_) {
                            scene_->removeItem(pendingWire_);
                            delete pendingWire_;
                            pendingWire_ = nullptr;
                        }
                        clearWiringHighlights(); connectingFrom_ = nullptr;
                        rebuildFromGraph();
                        return;
                    }
                }
                // Cancel wiring
                connectingFrom_->setHighlighted(false);
                if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; pendingWire_ = nullptr; }
                clearWiringHighlights(); connectingFrom_ = nullptr;
                return;
            } else {
                // Clicking same port - cancel
                connectingFrom_->setHighlighted(false);
                if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; pendingWire_ = nullptr; }
                clearWiringHighlights(); connectingFrom_ = nullptr;
                return;
            }
        } else {
            // Start new wiring
            connectingFrom_ = port;
            port->setHighlighted(true);
            pendingWire_ = new WireItem(port, port);
            scene_->addItem(pendingWire_); refreshWiringCompatibility();
            return;
        }
    }

    // Click on empty space cancels wiring
    if (connectingFrom_) {
        connectingFrom_->setHighlighted(false);
        if (pendingWire_) { scene_->removeItem(pendingWire_); delete pendingWire_; pendingWire_ = nullptr; }
        clearWiringHighlights(); connectingFrom_ = nullptr;
        return;
    }

    QGraphicsView::mousePressEvent(event);
}

void GraphCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (connectingFrom_ && pendingWire_) {
        QPointF scenePos = mapToScene(event->pos());
        QPainterPath path(connectingFrom_->scenePos());
        double dx = scenePos.x() - connectingFrom_->scenePos().x();
        double ctrl = std::abs(dx) * 0.5;
        path.cubicTo(connectingFrom_->scenePos().x() + ctrl, connectingFrom_->scenePos().y(),
                     scenePos.x() - ctrl, scenePos.y(), scenePos.x(), scenePos.y());
        pendingWire_->setPath(path);
        return;
    }
    // Save scroll position before drag
    int hScroll = horizontalScrollBar()->value();
    int vScroll = verticalScrollBar()->value();
    QGraphicsView::mouseMoveEvent(event);
    // Only restore if the dragged item is still fully within visible area
    // (allow auto-scroll when node exceeds or touches visual boundaries)
    bool needsScroll = false;
    for (QGraphicsItem* item : scene()->selectedItems()) {
        QRectF itemRect = item->sceneBoundingRect();
        QRectF viewRect = mapToScene(viewport()->rect()).boundingRect();
        if (!viewRect.contains(itemRect)) {
            needsScroll = true;
            break;
        }
    }
    if (!needsScroll) {
        horizontalScrollBar()->setValue(hScroll);
        verticalScrollBar()->setValue(vScroll);
    }
}

void GraphCanvas::mouseReleaseEvent(QMouseEvent* event) {
    QGraphicsView::mouseReleaseEvent(event);
}

void GraphCanvas::keyPressEvent(QKeyEvent* event) {
    // Ctrl+S is routed to the project that owns this canvas. The text editor
    // keeps the same shortcut when one of its own documents has focus.
    if (event->matches(QKeySequence::Save)) {
        emit saveRequested();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && connectingFrom_ && pendingWire_) {
        if (connectingFrom_) connectingFrom_->setHighlighted(false);
        reversedWiring_ = false;
        scene_->removeItem(pendingWire_);
        delete pendingWire_;
        pendingWire_ = nullptr;
        clearWiringHighlights(); connectingFrom_ = nullptr;
        return;
    }
    QGraphicsView::keyPressEvent(event);
}

void GraphCanvas::mouseDoubleClickEvent(QMouseEvent* event) {
    QGraphicsItem* item = itemAt(event->pos());
    // Ports sit on top of their node, so resolve them to the parent node.
    if (auto* port = dynamic_cast<PortItem*>(item)) item = port->nodeItem();
    if (auto* nodeItem = dynamic_cast<NodeItem*>(item)) {
        Node* n = nodeItem->node();
        if (n && n->type == NodeType::Script) {
            emit scriptEditRequested(nodeItem->nodeId());
            return;
        }
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

void GraphCanvas::drawBackground(QPainter* painter, const QRectF& rect) {
    QGraphicsView::drawBackground(painter, rect);
    // Minor grid (thin lines, small squares)
    QPen minorPen(QColor("#1e293b"), 0.5);
    painter->setPen(minorPen);
    int minorGrid = 20;
    qreal left = std::floor(rect.left() / minorGrid) * minorGrid;
    qreal top = std::floor(rect.top() / minorGrid) * minorGrid;
    for (qreal x = left; x < rect.right(); x += minorGrid)
        painter->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    for (qreal y = top; y < rect.bottom(); y += minorGrid)
        painter->drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
    // Major grid (thick lines, large squares)
    QPen majorPen(QColor("#334155"), 1.5);
    painter->setPen(majorPen);
    int majorGrid = 100;
    qreal mLeft = std::floor(rect.left() / majorGrid) * majorGrid;
    qreal mTop = std::floor(rect.top() / majorGrid) * majorGrid;
    for (qreal x = mLeft; x < rect.right(); x += majorGrid)
        painter->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    for (qreal y = mTop; y < rect.bottom(); y += majorGrid)
        painter->drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
}

} // namespace econograph
