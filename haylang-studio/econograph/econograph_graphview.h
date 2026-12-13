// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Declarative grammar renderer and its live panel.
//
// The engine attaches a GraphSpec to a DataFrame output through an @GRAPH
// block. GrammarPlot draws that spec; LiveGraphView follows ModelRuntime
// versions and updates the existing plot instead of recreating the widget.

#include "econograph_engine.h"

#include <QList>
#include <QStringList>
#include <QPoint>
#include <QPointer>
#include <QRectF>
#include <QVector>
#include <QWidget>

#include <functional>

class QComboBox;
class QLabel;
class QPushButton;
class QTimer;

namespace qnesto::sdk {
class PlotBackendInterface;
class PlotViewInterface;
class PlotHitTestInterface;
}

class QContextMenuEvent;
class QKeyEvent;
class QMouseEvent;
class QWheelEvent;

namespace econograph {

class GraphCanvas;
class ModelRuntime;

class GrammarPlot : public QWidget {
public:
    explicit GrammarPlot(QWidget* parent = nullptr);
    ~GrammarPlot() override;

    void setSpec(const GraphSpec& spec);
    void setFrame(const PortValue& value);
    void setDataError(const QString& error);
    void setBackend(qnesto::sdk::PlotBackendInterface* backend);
    // Saves the current view as PDF (vector) or PNG (raster).
    bool saveImage(const QString& path, QString* error = nullptr);
    QString title() const;
    QString error() const;
    void setSelectionCallback(std::function<void(const QList<int>&)> callback);
    void clearSelection();
    void setExternalSelection(const QList<int>& rows);
    void setFocusSelection(bool focus);
    void setLinkColumn(const QString& column);
    QString linkColumn() const { return linkColumn_; }
    void setKeySelectionCallback(
        std::function<void(const QString&, const QStringList&)> callback);
    void setLinkColumnChangedCallback(
        std::function<void(const QString&)> callback);
    void setViewChangedCallback(
        std::function<void(bool, double, double, double, double)> callback);
    void applyView(bool active, double xMin, double xMax, double yMin,
                   double yMax);
    QList<int> selectedRows() const { return selectedRows_; }
    double viewScale() const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    GraphSpec effectiveSpec() const;
    void resetView();
    bool viewRanges(QJsonObject* ranges) const;
    void drawSelectionOverlay(QPainter& painter) const;
    void updateSelectionFromRect();
    void refreshSelectionScreen();
    void publishSelectionKeys();
    void notifyViewChanged();
    bool currentViewLimits(double* xMin, double* xMax, double* yMin,
                           double* yMax) const;
    void zoomStep(double factor);
    void panStep(double dx, double dy);

private:
    GraphSpec spec_;
    PortValue value_;
    QString dataError_;
    QString backendError_;
    qnesto::sdk::PlotBackendInterface* backend_ = nullptr;
    qnesto::sdk::PlotViewInterface* viewBackend_ = nullptr;
    qnesto::sdk::PlotHitTestInterface* hitBackend_ = nullptr;
    bool viewActive_ = false;
    double viewXMin_ = 0.0;
    double viewXMax_ = 1.0;
    double viewYMin_ = 0.0;
    double viewYMax_ = 1.0;
    double dragXMin_ = 0.0;
    double dragXMax_ = 1.0;
    double dragYMin_ = 0.0;
    double dragYMax_ = 1.0;
    double baseXSpan_ = 0.0;
    double baseYSpan_ = 0.0;
    QRectF dragPanel_;
    QPoint dragStart_;
    bool dragging_ = false;
    bool brushing_ = false;
    QPointF brushStart_;
    QRectF brushRect_;
    QList<int> selectedRows_;
    QVector<QPointF> selectedScreen_;
    bool focusSelection_ = false;
    std::function<void(const QList<int>&)> selectionCallback_;
    std::function<void(const QString&, const QStringList&)>
        keySelectionCallback_;
    std::function<void(const QString&)> linkColumnCallback_;
    std::function<void(bool, double, double, double, double)>
        viewChangedCallback_;
    QString linkColumn_;
    QString hoverKey_;
    QImage backendImage_;
    QSize backendImageSize_;
    QString backendDataPath_;
    bool backendDataValid_ = false;
    bool backendImageDark_ = false;
    bool backendImageValid_ = false;
};

// Factory used by the controller. Keeping the class out of econograph.cpp
// avoids a stale build dependency from allocating a LiveGraphView with an
// old object size when this header changes.
QWidget* createLiveGraphView(GraphCanvas* source, int nodeId, int port);

// Rows whose `column` value is in `keys` (used by key-based selection links).
QList<int> rowsMatchingKeys(const PortValue& value, const QString& column,
                            const QStringList& keys);

class LiveGraphView : public QWidget {
public:
    LiveGraphView(GraphCanvas* source, int nodeId, int port,
                  QWidget* parent = nullptr);

private:
    void applyFrame();
    void updateStatus();
    void applyExternalSelection(const QList<int>& rows);
    void exportGraph();
    void exportViaDaemon();
    void exportAllPanelsViaDaemon();
    bool runDaemonRender(const QString& project, const QString& daemon,
                         const QString& backend, const QString& path,
                         int nodeId, int port, QString* error);
    void setInterval(int milliseconds);
    void loadInterval();
    void saveInterval(int milliseconds) const;
    QString settingsKey(const QString& suffix = QStringLiteral("graphInterval")) const;
    QString backendKey() const;
    QString chosenBackend(const GraphSpec& spec) const;
    void loadBackend();
    void saveBackend(const QString& id) const;
    QString graphTitle(const GraphSpec& spec) const;

    QPointer<GraphCanvas> source_;
    QPointer<ModelRuntime> runtime_;
    QPointer<QTimer> timer_;
    int nodeId_ = -1;
    int port_ = 0;
    int intervalMs_ = 0;
    quint64 lastVersion_ = 0;
    bool manualPending_ = false;
    QString backendId_;
    QString backendOverride_;
    PortValue frame_;
    bool backendMissing_ = false;

    QLabel* heading_ = nullptr;
    QLabel* status_ = nullptr;
    QComboBox* backendBox_ = nullptr;
    QComboBox* intervalBox_ = nullptr;
    QPushButton* refreshButton_ = nullptr;
    GrammarPlot* plot_ = nullptr;
};

} // namespace econograph
