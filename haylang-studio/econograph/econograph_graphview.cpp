// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_graphview.h"

#include "econograph_canvas.h"
#include "econograph_daemon.h"
#include "econograph_inspector.h"
#include "econograph_runtime.h"
#include "sdk/qnesto_plot.h"

#include <QAction>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QImage>
#include <QImageWriter>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#if !defined(Q_OS_WASM)
#include <QSvgGenerator>
#include <QProcess>
#endif
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QTextStream>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace econograph {




GrammarPlot::GrammarPlot(QWidget* parent) : QWidget(parent) {
    setMinimumSize(240, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
}

GrammarPlot::~GrammarPlot() {
    if (!backendDataPath_.isEmpty()) QFile::remove(backendDataPath_);
}

void GrammarPlot::setSpec(const GraphSpec& spec) {
    spec_ = spec;
    interactionEnabled_ = spec.interactive;
    updateInteractionState();
    const QString title =
        spec.labs.value(QStringLiteral("title")).toString();
    setAccessibleName(title.isEmpty() ? QStringLiteral("Graph") : title);
    setAccessibleDescription(graphDescription(spec.toJson()));
    resetView();
    backendImageValid_ = false;
    backendDataValid_ = false;
    backendError_.clear();
    update();
}

void GrammarPlot::setFrame(const PortValue& value) {
    value_ = value;
    resetView();
    backendImageValid_ = false;
    backendDataValid_ = false;
    backendError_.clear();
    update();
}

void GrammarPlot::setDataError(const QString& error) {
    dataError_ = error;
    backendImageValid_ = false;
    backendError_.clear();
    update();
}

void GrammarPlot::setBackend(qnesto::sdk::PlotBackendInterface* backend) {
    if (backend_ == backend) return;
    backend_ = backend;
    viewBackend_ = dynamic_cast<qnesto::sdk::PlotViewInterface*>(backend);
    hitBackend_ = dynamic_cast<qnesto::sdk::PlotHitTestInterface*>(backend);
    updateInteractionState();
    resetView();
    backendImageValid_ = false;
    backendDataValid_ = false;
    backendError_.clear();
    update();
}

void GrammarPlot::updateInteractionState() {
    if (interactionEnabled_ && viewBackend_) {
        setCursor(Qt::OpenHandCursor);
        setToolTip(QStringLiteral(
            "Scroll to zoom \u00b7 drag to pan \u00b7 double-click to reset\n"
            "Shift+drag selects \u00b7 right-click for selection actions\n"
            "Keyboard: +/- zoom, arrows pan, Esc reset"));
    } else {
        unsetCursor();
        setToolTip(interactionEnabled_
                       ? QStringLiteral(
                             "Interactive graph (backend lacks view support)")
                       : QStringLiteral(
                             "Static graph \u00b7 enable interaction with "
                             "@GRAPH(output, interactive = true)"));
    }
}

GraphSpec GrammarPlot::effectiveSpec() const {
    GraphSpec spec = spec_;
    if (viewActive_) {
        spec.xlim = QJsonArray{viewXMin_, viewXMax_};
        spec.ylim = QJsonArray{viewYMin_, viewYMax_};
        spec.labs[QStringLiteral("viewScale")] = viewScale();
    }
    if (focusSelection_ && !selectedRows_.isEmpty()) {
        QJsonArray rows;
        for (int row : selectedRows_) rows.append(row);
        spec.labs[QStringLiteral("selectionActive")] = true;
        spec.labs[QStringLiteral("selectionRows")] = rows;
    }
    return spec;
}

double GrammarPlot::viewScale() const {
    if (!viewActive_ || !(baseXSpan_ > 0.0) || !(baseYSpan_ > 0.0))
        return 1.0;
    const double spanX = viewXMax_ - viewXMin_;
    const double spanY = viewYMax_ - viewYMin_;
    if (!(spanX > 0.0) || !(spanY > 0.0)) return 1.0;
    const double scale =
        std::sqrt((baseXSpan_ / spanX) * (baseYSpan_ / spanY));
    if (!std::isfinite(scale)) return 1.0;
    return std::clamp(scale, 0.25, 8.0);
}

void GrammarPlot::resetView() {
    viewActive_ = false;
    baseXSpan_ = 0.0;
    baseYSpan_ = 0.0;
    dragging_ = false;
    brushing_ = false;
    selectedRows_.clear();
    selectedScreen_.clear();
    if (selectionCallback_) selectionCallback_({});
    hoverKey_.clear();
    QToolTip::hideText();
    backendImageValid_ = false;
}

bool GrammarPlot::viewRanges(QJsonObject* ranges) const {
    if (!viewBackend_ || !value_.hasValue ||
        value_.kind != PortKind::DataFrame)
        return false;
    const QJsonObject result = viewBackend_->viewRanges(
        effectiveSpec().toJson(), portValueEnvelope(value_), size());
    if (!result.value(QStringLiteral("enabled")).toBool()) return false;
    if (ranges) *ranges = result;
    return true;
}

void GrammarPlot::setSelectionCallback(
    std::function<void(const QList<int>&)> callback) {
    selectionCallback_ = std::move(callback);
}

void GrammarPlot::clearSelection() {
    if (selectedRows_.isEmpty() && selectedScreen_.isEmpty()) return;
    selectedRows_.clear();
    selectedScreen_.clear();
    if (focusSelection_) backendImageValid_ = false;
    if (selectionCallback_) selectionCallback_({});
    update();
}

void GrammarPlot::setExternalSelection(const QList<int>& rows) {
    if (!interactionEnabled_) return;
    selectedRows_ = rows;
    refreshSelectionScreen();
    if (focusSelection_) backendImageValid_ = false;
    update();
}

void GrammarPlot::setFocusSelection(bool focus) {
    if (focusSelection_ == focus) return;
    focusSelection_ = focus;
    backendImageValid_ = false;
    update();
}

void GrammarPlot::drawSelectionOverlay(QPainter& painter) const {
    if (!selectedScreen_.isEmpty()) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor("#f0a35e"), 2.0));
        for (const QPointF& point : selectedScreen_)
            painter.drawEllipse(point, 5.5, 5.5);
    }
    if (brushing_ && brushRect_.width() > 0.0 &&
        brushRect_.height() > 0.0) {
        painter.setBrush(QColor(240, 163, 94, 40));
        painter.setPen(QPen(QColor("#f0a35e"), 1.0, Qt::DashLine));
        painter.drawRect(brushRect_);
    }
}

void GrammarPlot::refreshSelectionScreen() {
    selectedScreen_.clear();
    if (selectedRows_.isEmpty() || !hitBackend_ || !value_.hasValue ||
        value_.kind != PortKind::DataFrame)
        return;
    const QJsonArray points = hitBackend_->screenForRows(
        effectiveSpec().toJson(), portValueEnvelope(value_), size(),
        selectedRows_);
    for (const QJsonValue& entry : points) {
        const QJsonObject object = entry.toObject();
        selectedScreen_ << QPointF(
            object.value(QStringLiteral("screenX")).toDouble(),
            object.value(QStringLiteral("screenY")).toDouble());
    }
}

void GrammarPlot::updateSelectionFromRect() {
    selectedRows_.clear();
    selectedScreen_.clear();
    if (hitBackend_ && brushRect_.width() > 3.0 &&
        brushRect_.height() > 3.0 && value_.hasValue &&
        value_.kind == PortKind::DataFrame) {
        const QJsonArray selection = hitBackend_->hitTestRect(
            effectiveSpec().toJson(), portValueEnvelope(value_), size(),
            brushRect_);
        for (const QJsonValue& entry : selection) {
            const QJsonObject object = entry.toObject();
            selectedRows_ << object.value(QStringLiteral("row")).toInt();
            selectedScreen_ << QPointF(
                object.value(QStringLiteral("screenX")).toDouble(),
                object.value(QStringLiteral("screenY")).toDouble());
        }
    }
    if (focusSelection_) backendImageValid_ = false;
    if (selectionCallback_) selectionCallback_(selectedRows_);
    update();
}

void GrammarPlot::wheelEvent(QWheelEvent* event) {
    if (!interactionEnabled_) {
        QWidget::wheelEvent(event);
        return;
    }
    QJsonObject ranges;
    if (!viewRanges(&ranges)) {
        QWidget::wheelEvent(event);
        return;
    }
    const QJsonObject panel =
        ranges.value(QStringLiteral("panel")).toObject();
    const double panelWidth = panel.value(QStringLiteral("width")).toDouble();
    const double panelHeight = panel.value(QStringLiteral("height")).toDouble();
    if (!(panelWidth > 1.0) || !(panelHeight > 1.0)) return;
    double xMin = viewActive_ ? viewXMin_ : ranges.value("xMin").toDouble();
    double xMax = viewActive_ ? viewXMax_ : ranges.value("xMax").toDouble();
    double yMin = viewActive_ ? viewYMin_ : ranges.value("yMin").toDouble();
    double yMax = viewActive_ ? viewYMax_ : ranges.value("yMax").toDouble();
    const double px = event->position().x() -
                      panel.value(QStringLiteral("x")).toDouble();
    const double py = panel.value(QStringLiteral("y")).toDouble() +
                      panelHeight - event->position().y();
    const double fx = std::clamp(px / panelWidth, 0.0, 1.0);
    const double fy = std::clamp(py / panelHeight, 0.0, 1.0);
    const double factor =
        std::pow(1.0015, -double(event->angleDelta().y()));
    if (!(factor > 0.0) || !std::isfinite(factor)) return;
    if (!viewActive_) {
        baseXSpan_ = xMax - xMin;
        baseYSpan_ = yMax - yMin;
    }
    const double spanX = (xMax - xMin) * factor;
    const double spanY = (yMax - yMin) * factor;
    if (!(spanX > 0.0) || !(spanY > 0.0)) return;
    if (spanX < 1e-12 || spanY < 1e-12) return;
    if (!viewActive_) {
        baseXSpan_ = xMax - xMin;
        baseYSpan_ = yMax - yMin;
    }
    const double anchorX = xMin + fx * (xMax - xMin);
    const double anchorY = yMin + fy * (yMax - yMin);
    viewXMin_ = anchorX - fx * spanX;
    viewXMax_ = viewXMin_ + spanX;
    viewYMin_ = anchorY - fy * spanY;
    viewYMax_ = viewYMin_ + spanY;
    viewActive_ = true;
    backendImageValid_ = false;
    hoverKey_.clear();
    clearSelection();
    QToolTip::hideText();
    update();
    event->accept();
}

void GrammarPlot::mousePressEvent(QMouseEvent* event) {
    if (!interactionEnabled_) {
        QWidget::mousePressEvent(event);
        return;
    }
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    if ((event->modifiers() & Qt::ShiftModifier) && hitBackend_) {
        brushing_ = true;
        brushStart_ = event->position();
        brushRect_ = QRectF(brushStart_, QSizeF(0, 0));
        setCursor(Qt::CrossCursor);
        QToolTip::hideText();
        update();
        event->accept();
        return;
    }
    QJsonObject ranges;
    if (!viewRanges(&ranges)) {
        QWidget::mousePressEvent(event);
        return;
    }
    const QJsonObject panel =
        ranges.value(QStringLiteral("panel")).toObject();
    dragPanel_ = QRectF(panel.value("x").toDouble(),
                        panel.value("y").toDouble(),
                        panel.value("width").toDouble(),
                        panel.value("height").toDouble());
    dragStart_ = event->pos();
    dragXMin_ = viewActive_ ? viewXMin_ : ranges.value("xMin").toDouble();
    dragXMax_ = viewActive_ ? viewXMax_ : ranges.value("xMax").toDouble();
    dragYMin_ = viewActive_ ? viewYMin_ : ranges.value("yMin").toDouble();
    dragYMax_ = viewActive_ ? viewYMax_ : ranges.value("yMax").toDouble();
    dragging_ = true;
    setCursor(Qt::ClosedHandCursor);
    QToolTip::hideText();
    event->accept();
}

void GrammarPlot::mouseMoveEvent(QMouseEvent* event) {
    if (!interactionEnabled_) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    if (brushing_) {
        brushRect_ = QRectF(brushStart_, event->position()).normalized();
        update();
        event->accept();
        return;
    }
    if (dragging_) {
        const double width = std::max(1.0, dragPanel_.width());
        const double height = std::max(1.0, dragPanel_.height());
        const double dx = double(event->pos().x() - dragStart_.x()) / width;
        const double dy = double(event->pos().y() - dragStart_.y()) / height;
        const double dataDx = -dx * (dragXMax_ - dragXMin_);
        const double dataDy = dy * (dragYMax_ - dragYMin_);
        viewXMin_ = dragXMin_ + dataDx;
        viewXMax_ = dragXMax_ + dataDx;
        viewYMin_ = dragYMin_ + dataDy;
        viewYMax_ = dragYMax_ + dataDy;
        viewActive_ = true;
        backendImageValid_ = false;
        clearSelection();
        update();
        event->accept();
        return;
    }
    if (!hitBackend_ || !value_.hasValue ||
        value_.kind != PortKind::DataFrame) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    const QJsonObject hit = hitBackend_->hitTest(
        effectiveSpec().toJson(), portValueEnvelope(value_), size(),
        event->position());
    if (!hit.value(QStringLiteral("hit")).toBool()) {
        if (!hoverKey_.isEmpty()) {
            hoverKey_.clear();
            QToolTip::hideText();
        }
        return;
    }
    const QString key = QStringLiteral("%1|%2|%3")
        .arg(hit.value("row").toInt())
        .arg(hit.value("xText").toString(),
             hit.value("yText").toString());
    if (key == hoverKey_) return;
    hoverKey_ = key;
    const QString xName = hit.value(QStringLiteral("xName")).toString();
    const QString yName = hit.value(QStringLiteral("yName")).toString();
    const QString text =
        QStringLiteral("%1: %2\n%3: %4")
            .arg(xName.isEmpty() ? QStringLiteral("x") : xName,
                 hit.value(QStringLiteral("xText")).toString(),
                 yName.isEmpty() ? QStringLiteral("y") : yName,
                 hit.value(QStringLiteral("yText")).toString());
    QToolTip::showText(event->globalPosition().toPoint(), text, this);
}

void GrammarPlot::mouseReleaseEvent(QMouseEvent* event) {
    if (!interactionEnabled_) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    if (brushing_ && event->button() == Qt::LeftButton) {
        brushing_ = false;
        setCursor(Qt::OpenHandCursor);
        updateSelectionFromRect();
        event->accept();
        return;
    }
    if (dragging_ && event->button() == Qt::LeftButton) {
        dragging_ = false;
        setCursor(viewBackend_ ? Qt::OpenHandCursor : Qt::ArrowCursor);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void GrammarPlot::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!interactionEnabled_) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    if (event->button() == Qt::LeftButton && viewActive_) {
        resetView();
        update();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void GrammarPlot::leaveEvent(QEvent* event) {
    hoverKey_.clear();
    QToolTip::hideText();
    QWidget::leaveEvent(event);
}

bool GrammarPlot::currentViewLimits(double* xMin, double* xMax,
                                    double* yMin, double* yMax) const {
    if (viewActive_) {
        *xMin = viewXMin_;
        *xMax = viewXMax_;
        *yMin = viewYMin_;
        *yMax = viewYMax_;
        return true;
    }
    QJsonObject ranges;
    if (!viewRanges(&ranges)) return false;
    *xMin = ranges.value("xMin").toDouble();
    *xMax = ranges.value("xMax").toDouble();
    *yMin = ranges.value("yMin").toDouble();
    *yMax = ranges.value("yMax").toDouble();
    return true;
}

void GrammarPlot::zoomStep(double factor) {
    double xMin = 0.0, xMax = 1.0, yMin = 0.0, yMax = 1.0;
    if (!currentViewLimits(&xMin, &xMax, &yMin, &yMax)) return;
    if (!viewActive_) {
        baseXSpan_ = xMax - xMin;
        baseYSpan_ = yMax - yMin;
    }
    const double spanX = (xMax - xMin) * factor;
    const double spanY = (yMax - yMin) * factor;
    if (!(spanX > 0.0) || !(spanY > 0.0)) return;
    const double centerX = (xMin + xMax) / 2.0;
    const double centerY = (yMin + yMax) / 2.0;
    viewXMin_ = centerX - spanX / 2.0;
    viewXMax_ = centerX + spanX / 2.0;
    viewYMin_ = centerY - spanY / 2.0;
    viewYMax_ = centerY + spanY / 2.0;
    viewActive_ = true;
    backendImageValid_ = false;
    clearSelection();
    update();
}

void GrammarPlot::panStep(double dx, double dy) {
    double xMin = 0.0, xMax = 1.0, yMin = 0.0, yMax = 1.0;
    if (!currentViewLimits(&xMin, &xMax, &yMin, &yMax)) return;
    if (!viewActive_) {
        baseXSpan_ = xMax - xMin;
        baseYSpan_ = yMax - yMin;
    }
    const double dataDx = (xMax - xMin) * dx;
    const double dataDy = (yMax - yMin) * dy;
    viewXMin_ = xMin + dataDx;
    viewXMax_ = xMax + dataDx;
    viewYMin_ = yMin + dataDy;
    viewYMax_ = yMax + dataDy;
    viewActive_ = true;
    backendImageValid_ = false;
    clearSelection();
    update();
}

void GrammarPlot::keyPressEvent(QKeyEvent* event) {
    if (!interactionEnabled_) {
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        clearSelection();
        if (viewActive_) {
            resetView();
            update();
        }
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_0 || event->key() == Qt::Key_R) {
        resetView();
        update();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal) {
        zoomStep(1.0 / 1.25);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Minus) {
        zoomStep(1.25);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Left) {
        panStep(-0.1, 0.0);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Right) {
        panStep(0.1, 0.0);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Up) {
        panStep(0.0, 0.1);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Down) {
        panStep(0.0, -0.1);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void GrammarPlot::contextMenuEvent(QContextMenuEvent* event) {
    if (!interactionEnabled_) {
        QWidget::contextMenuEvent(event);
        return;
    }
    if (selectedRows_.isEmpty() || !value_.hasValue ||
        value_.kind != PortKind::DataFrame) {
        QWidget::contextMenuEvent(event);
        return;
    }
    const QJsonArray columns =
        value_.rich.value(QStringLiteral("columns")).toArray();
    QMenu menu(this);
    auto tableText = [&](const QString& separator) {
        QStringList names;
        for (const QJsonValue& entry : columns)
            names << entry.toObject().value(QStringLiteral("name")).toString();
        QStringList lines;
        lines << names.join(separator);
        QList<int> rows = selectedRows_;
        std::sort(rows.begin(), rows.end());
        rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
        for (int row : rows) {
            QStringList fields;
            for (const QJsonValue& entry : columns) {
                const QJsonArray values = entry.toObject()
                                              .value(QStringLiteral("values"))
                                              .toArray();
                QString field;
                if (row >= 0 && row < values.size())
                    field = values.at(row).toVariant().toString();
                if (separator == QLatin1String(",")) {
                    field.replace(QLatin1Char('"'), QStringLiteral("\"\""));
                    if (field.contains(QLatin1Char(',')) ||
                        field.contains(QLatin1Char('\n')))
                        field = QLatin1Char('"') + field + QLatin1Char('"');
                }
                fields << field;
            }
            lines << fields.join(separator);
        }
        return lines.join(QLatin1Char('\n'));
    };
    QAction* copyAction =
        menu.addAction(QStringLiteral("Copy selected rows"));
    QAction* exportAction =
        menu.addAction(QStringLiteral("Export selection as CSV\u2026"));
    QAction* focusAction = menu.addAction(QStringLiteral("Focus selection"));
    focusAction->setCheckable(true);
    focusAction->setChecked(focusSelection_);
    menu.addSeparator();
    QAction* clearAction = menu.addAction(QStringLiteral("Clear selection"));
    QAction* chosen = menu.exec(event->globalPos());
    if (chosen == copyAction) {
        QGuiApplication::clipboard()->setText(
            tableText(QStringLiteral("\t")));
    } else if (chosen == exportAction) {
        const QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Export selection"), QString(),
            QStringLiteral("CSV files (*.csv)"));
        if (path.isEmpty()) return;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
        QTextStream stream(&file);
        stream << tableText(QStringLiteral(",")) << '\n';
    } else if (chosen == focusAction) {
        setFocusSelection(focusAction->isChecked());
    } else if (chosen == clearAction) {
        clearSelection();
    }
    event->accept();
}

bool GrammarPlot::saveImage(const QString& path, QString* error) {
    const GraphSpec effective = effectiveSpec();
    if (path.isEmpty()) {
        if (error) *error = QStringLiteral("empty file name");
        return false;
    }
    if (path.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)) {
#if !defined(Q_OS_WASM)
        auto* vector = dynamic_cast<qnesto::sdk::VectorPlotBackendInterface*>(
            backend_);
        if (!vector || !value_.hasValue || value_.kind != PortKind::DataFrame) {
            if (error)
                *error = QStringLiteral(
                    "SVG export needs a vector backend and a DataFrame");
            return false;
        }
        QSvgGenerator generator;
        generator.setFileName(path);
        generator.setSize(QSize(size().width() * 2, size().height() * 2));
        generator.setViewBox(QRect(0, 0, size().width(), size().height()));
        generator.setTitle(title().isEmpty() ? QStringLiteral("Graph") : title());
        generator.setDescription(graphDescription(effective.toJson()));
        QPainter painter;
        if (!painter.begin(&generator)) {
            if (error) *error = QStringLiteral("could not open the SVG file");
            return false;
        }
        const bool dark = spec_.theme == QLatin1String("dark") ||
                          palette().color(QPalette::Window).lightness() < 128;
        QString vectorError;
        const bool ok = vector->renderTo(
            &painter, effective.toJson(), portValueEnvelope(value_),
            size(), dark, &vectorError);
        painter.end();
        if (!ok) {
            QFile::remove(path);
            if (error) *error = vectorError;
            return false;
        }
        return true;
#else
        if (error)
            *error = QStringLiteral("SVG export is not available in wasm");
        return false;
#endif
    }
    if (path.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
        const double scale = 2.0;
        auto configure = [&](QPdfWriter& writer) {
            writer.setResolution(96);
            writer.setPageSize(QPageSize(QSizeF(size()) * scale * 0.75,
                                         QPageSize::Point, QString()));
            writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
            writer.setTitle(graphDescription(effective.toJson()));
            writer.setCreator(QStringLiteral("QNesto Econograph"));
        };
        const bool dark = spec_.theme == QLatin1String("dark") ||
                          palette().color(QPalette::Window).lightness() < 128;
        auto* vector = dynamic_cast<qnesto::sdk::VectorPlotBackendInterface*>(
            backend_);
        if (vector && value_.hasValue && value_.kind == PortKind::DataFrame) {
            QPdfWriter writer(path);
            configure(writer);
            QPainter painter;
            if (painter.begin(&writer)) {
                painter.scale(scale, scale);
                QString vectorError;
                const bool ok = vector->renderTo(
                    &painter, effective.toJson(),
                    portValueEnvelope(value_), size(), dark, &vectorError);
                painter.end();
                if (ok) return true;
                if (error) *error = vectorError;
            }
            QFile::remove(path);
            // Fall through to the raster widget path if the vector backend
            // refuses the spec.
        }
        QPdfWriter writer(path);
        configure(writer);
        QPainter painter;
        if (!painter.begin(&writer)) {
            if (error) *error = QStringLiteral("could not open the PDF file");
            return false;
        }
        painter.scale(scale, scale);
        render(&painter);
        painter.end();
        return true;
    }
    const QImage image = grab().toImage();
    QImageWriter writer(path);
    writer.setText(QStringLiteral("Title"),
                   title().isEmpty() ? QStringLiteral("Graph") : title());
    writer.setText(QStringLiteral("Description"),
                   graphDescription(effective.toJson()));
    if (image.isNull() || !writer.write(image)) {
        if (error)
            *error = writer.errorString().isEmpty()
                ? QStringLiteral("could not write the image")
                : writer.errorString();
        return false;
    }
    return true;
}

QString GrammarPlot::title() const {
    return spec_.labs.value(QStringLiteral("title")).toString();
}

QString GrammarPlot::error() const {
    if (!spec_.error.isEmpty()) return spec_.error;
    if (!dataError_.isEmpty()) return dataError_;
    return backendError_;
}

void GrammarPlot::paintEvent(QPaintEvent*) {
    const GraphSpec effective = effectiveSpec();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor window = palette().color(QPalette::Window);
    const QColor text = palette().color(QPalette::Text);
    QFont baseFont = font();
    baseFont.setPointSize(qMax(8, spec_.baseSize));
    painter.setFont(baseFont);

    auto drawMessage = [&](const QString& message, const QColor& color) {
        painter.setPen(color);
        painter.drawText(rect().adjusted(16, 16, -16, -16),
                         Qt::AlignCenter | Qt::TextWordWrap, message);
    };

    painter.fillRect(rect(), window);
    if (!dataError_.isEmpty()) {
        drawMessage(dataError_, QColor("#f0a35e"));
        return;
    }
    if (!spec_.present) {
        drawMessage(QStringLiteral("No @GRAPH specification for this output"), text);
        return;
    }
    if (!spec_.error.isEmpty()) {
        drawMessage(spec_.error, QColor("#f0a35e"));
        return;
    }
    if (!value_.hasValue || value_.kind != PortKind::DataFrame) {
        drawMessage(QStringLiteral("Run the node to produce a DataFrame"), text);
        return;
    }
    if (!backend_) {
        backendError_ =
            QStringLiteral("The ggnative backend is not loaded.\n"
                           "Install the ggnative plugin or set ECONOGRAPH_GGNATIVE.");
        drawMessage(backendError_, QColor("#f0a35e"));
        return;
    }

    const bool dark = spec_.theme == QLatin1String("dark") ||
                      palette().color(QPalette::Window).lightness() < 128;
    if (backendImageValid_ && backendImageSize_ == size() &&
        backendImageDark_ == dark) {
        painter.drawImage(rect(), backendImage_);
        drawSelectionOverlay(painter);
        return;
    }

    QString backendError;
    QImage image;
    if (backend_->prefersDataFile() && backendDataPath_.isEmpty()) {
        const QString directory =
            QStandardPaths::writableLocation(QStandardPaths::TempLocation);
        if (!directory.isEmpty())
            backendDataPath_ = QDir(directory).filePath(
                QStringLiteral("qnesto-plot-%1.qdf")
                    .arg(reinterpret_cast<quintptr>(this), 0, 16));
    }
    const bool useDataFile = backend_->prefersDataFile() &&
                             !backendDataPath_.isEmpty();
    if (useDataFile && !backendDataValid_)
        backendDataValid_ = qnesto::sdk::writeDataFile(
            portValueEnvelope(value_), backendDataPath_, &backendError);
    try {
        if (useDataFile && backendDataValid_)
            image = backend_->renderFile(effective.toJson(),
                                         backendDataPath_, size(), dark,
                                         &backendError);
        else
            image = backend_->render(effective.toJson(),
                                     portValueEnvelope(value_), size(), dark,
                                     &backendError);
    } catch (...) {
        image = QImage();
        backendError = QStringLiteral("The ggnative backend threw an exception");
    }

    if (!image.isNull()) {
        backendImage_ = image;
        backendImageSize_ = size();
        backendImageDark_ = dark;
        backendImageValid_ = true;
        backendError_.clear();
        refreshSelectionScreen();
        painter.drawImage(rect(), image);
        drawSelectionOverlay(painter);
        return;
    }
    backendImageValid_ = false;
    backendError_ = backendError.isEmpty()
        ? QStringLiteral("The ggnative backend could not render this spec")
        : backendError;
    drawMessage(backendError_, QColor("#f0a35e"));
}

// ── Live panel ──────────────────────────────────────────────────────────────

QWidget* createLiveGraphView(GraphCanvas* source, int nodeId, int port) {
    return new LiveGraphView(source, nodeId, port);
}

LiveGraphView::LiveGraphView(GraphCanvas* source, int nodeId, int port,
                             QWidget* parent)
    : QWidget(parent), source_(source), nodeId_(nodeId), port_(port) {
    setProperty("econographGraphView", true);
    setProperty("econographGraphNode", nodeId_);
    setProperty("econographGraphPort", port_);
    if (source_) setProperty("econographCanvas", QVariant::fromValue<QObject*>(source_));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto* header = new QHBoxLayout;
    heading_ = new QLabel(this);
    heading_->setObjectName(QStringLiteral("econographGraphHeading"));
    QFont headingFont = heading_->font();
    headingFont.setBold(true);
    heading_->setFont(headingFont);
    header->addWidget(heading_, 1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("econographGraphStatus"));
    status_->setStyleSheet(QStringLiteral("QLabel { color: #8b949e; }"));
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status_->setMinimumWidth(90);
    header->addWidget(status_);

    backendBox_ = new QComboBox(this);
    backendBox_->setObjectName(QStringLiteral("econographGraphBackend"));
    backendBox_->setToolTip(QStringLiteral("Plot backend"));
    backendBox_->setAccessibleName(QStringLiteral("Plot backend"));
    backendBox_->setSizeAdjustPolicy(
        QComboBox::AdjustToMinimumContentsLengthWithIcon);
    backendBox_->setMinimumContentsLength(8);
    backendBox_->setMaximumWidth(170);
    if (source_ && source_ && source_->host() && source_->host()->shell()) {
        for (qnesto::sdk::PlotBackendInterface* candidate :
             source_->host()->shell()->plotBackends().backends()) {
            if (!candidate) continue;
            backendBox_->addItem(candidate->title(), candidate->id());
        }
    }
    if (backendBox_->count() == 0)
        backendBox_->addItem(QStringLiteral("ggnative (missing)"),
                             QStringLiteral("ggnative"));
    header->addWidget(backendBox_);

    intervalBox_ = new QComboBox(this);
    intervalBox_->setObjectName(QStringLiteral("econographGraphInterval"));
    intervalBox_->setToolTip(QStringLiteral("Refresh policy"));
    intervalBox_->setAccessibleName(QStringLiteral("Refresh policy"));
    intervalBox_->addItem(QStringLiteral("Off"), 0);
    intervalBox_->addItem(QStringLiteral("1 s"), 1000);
    intervalBox_->addItem(QStringLiteral("2 s"), 2000);
    intervalBox_->addItem(QStringLiteral("5 s"), 5000);
    intervalBox_->addItem(QStringLiteral("10 s"), 10000);
    intervalBox_->addItem(QStringLiteral("30 s"), 30000);
    intervalBox_->addItem(QStringLiteral("60 s"), 60000);
    header->addWidget(intervalBox_);

    refreshButton_ = new QPushButton(QStringLiteral("Refresh"), this);
    refreshButton_->setObjectName(QStringLiteral("econographGraphRefresh"));
    header->addWidget(refreshButton_);

    auto* styleButton = new QPushButton(QStringLiteral("Style"), this);
    styleButton->setObjectName(QStringLiteral("econographGraphStyle"));
    styleButton->setToolTip(QStringLiteral("Edit colours, lines and labels"));
    styleButton->setAccessibleName(QStringLiteral("Edit graph style"));
    header->addWidget(styleButton);
    connect(styleButton, &QPushButton::clicked, this,
            [this]() { openStyleEditor(); });

    auto* exportButton = new QPushButton(QStringLiteral("Export"), this);
    exportButton->setObjectName(QStringLiteral("econographGraphExport"));
#if !defined(Q_OS_WASM)
    exportButton->setToolTip(QStringLiteral("Export this graph as PDF, SVG or PNG"));
#else
    exportButton->setToolTip(QStringLiteral("Export this graph as PDF or PNG"));
#endif
    exportButton->setAccessibleName(QStringLiteral("Export graph"));
    header->addWidget(exportButton);
    layout->addLayout(header);

    plot_ = new GrammarPlot(this);
    plot_->setSelectionCallback([this](const QList<int>& rows) {
        if (source_ && nodeId_ >= 0)
            source_->setSelection(nodeId_, port_, rows);
        if (!status_) return;
        if (rows.isEmpty())
            updateStatus();
        else
            status_->setText(QStringLiteral("%1 selected").arg(rows.size()));
    });
    layout->addWidget(plot_, 1);
    if (source_) {
        connect(source_, &GraphCanvas::selectionChanged, this,
                [this](int nodeId, int port, const QList<int>& rows) {
                    if (nodeId != nodeId_ || port != port_) return;
                    if (plot_ && plot_->selectedRows() == rows) return;
                    applyExternalSelection(rows);
                });
    }

    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::CoarseTimer);
    connect(timer_, &QTimer::timeout, this, [this]() {
        if (runtime_) runtime_->refreshNow();
        updateStatus();
    });

    runtime_ = source_ ? source_->liveRuntime() : nullptr;
    if (runtime_) {
        connect(runtime_, &ModelRuntime::published, this,
                [this](quint64 version) {
                    if (version <= lastVersion_) return;
                    if (intervalMs_ <= 0 && !manualPending_) {
                        updateStatus();
                        return;
                    }
                    manualPending_ = false;
                    lastVersion_ = version;
                    applyFrame();
                    updateStatus();
                });
        connect(runtime_, &ModelRuntime::stateChanged, this,
                [this]() { updateStatus(); });
        connect(runtime_, &QObject::destroyed, this, [this]() {
            runtime_ = nullptr;
            if (timer_) timer_->stop();
            plot_->setDataError(QStringLiteral("Source project closed"));
            updateStatus();
        });
    }
    if (source_) {
        connect(source_, &QObject::destroyed, this, [this]() {
            source_ = nullptr;
            setProperty("econographCanvas", QVariant());
            if (timer_) timer_->stop();
            plot_->setDataError(QStringLiteral("Source project closed"));
            updateStatus();
        });
    }

    connect(backendBox_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
                backendOverride_ = backendBox_->itemData(index).toString();
                saveBackend(backendOverride_);
                applyFrame();
                updateStatus();
            });
    connect(intervalBox_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
                setInterval(intervalBox_->itemData(index).toInt());
            });
    connect(refreshButton_, &QPushButton::clicked, this, [this]() {
        manualPending_ = true;
        if (runtime_) runtime_->refreshNow();
        else manualPending_ = false;
        updateStatus();
    });
    connect(exportButton, &QPushButton::clicked, this,
            [this, exportButton]() {
#if defined(Q_OS_WASM)
        exportGraph();
#else
        QMenu menu(this);
        QAction* direct = menu.addAction(
            QStringLiteral("Export PDF, SVG or PNG..."));
        QAction* viaDaemon = menu.addAction(
            QStringLiteral("Export saved project via daemon..."));
        QAction* allPanels = menu.addAction(
            QStringLiteral("Export all panels via daemon..."));
        QAction* chosen = menu.exec(exportButton->mapToGlobal(
            QPoint(0, exportButton->height())));
        if (chosen == direct)
            exportGraph();
        else if (chosen == viaDaemon)
            exportViaDaemon();
        else if (chosen == allPanels)
            exportAllPanelsViaDaemon();
#endif
    });

    loadBackend();
    loadInterval();
    applyFrame();
    lastVersion_ = runtime_ ? runtime_->version() : 0;
    if (runtime_ && source_ && source_->graph()) {
        const Node* node = source_->graph()->find(nodeId_);
        const bool hasFrame =
            node && port_ >= 0 && port_ < (int)node->outputs.size() &&
            node->outputs[port_].hasValue &&
            node->outputs[port_].kind == PortKind::DataFrame;
        // A graph tab opened before the first run applies that first
        // publication automatically; later manual panels keep snapshots.
        if (!hasFrame) manualPending_ = true;
    }
    updateStatus();
}

void LiveGraphView::applyExternalSelection(const QList<int>& rows) {
    if (!plot_) return;
    plot_->setExternalSelection(rows);
    if (status_) {
        if (rows.isEmpty())
            updateStatus();
        else
            status_->setText(QStringLiteral("%1 selected").arg(rows.size()));
    }
}

void LiveGraphView::exportGraph() {
    if (!plot_) return;
    QString suggested = graphTitle(GraphSpec{});
    for (QChar& c : suggested)
        if (!c.isLetterOrNumber()) c = QLatin1Char('_');
    if (suggested.isEmpty()) suggested = QStringLiteral("graph");
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export graph"),
        QDir::home().filePath(suggested + QStringLiteral(".pdf")),
#if !defined(Q_OS_WASM)
        QStringLiteral("PDF (*.pdf);;SVG (*.svg);;PNG image (*.png)"));
#else
        QStringLiteral("PDF (*.pdf);;PNG image (*.png)"));
#endif
    if (path.isEmpty()) return;
    if (!path.contains(QLatin1Char('.'))) path += QStringLiteral(".pdf");
    QString error;
    if (!plot_->saveImage(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("Export failed"), error);
    }
}

bool LiveGraphView::runDaemonRender(const QString& project,
                                     const QString& daemon,
                                     const QString& backend,
                                     const QString& path, int nodeId,
                                     int port, QString* error) {
#if !defined(Q_OS_WASM)
    QStringList arguments{QStringLiteral("run"), project,
                          QStringLiteral("--render"), path,
                          QStringLiteral("--node"), QString::number(nodeId),
                          QStringLiteral("--port"), QString::number(port),
                          QStringLiteral("--quiet")};
    if (!backend.isEmpty())
        arguments << QStringLiteral("--backend") << backend;
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("QT_QPA_PLATFORM"),
                       QStringLiteral("offscreen"));
    process.setProcessEnvironment(environment);
    process.start(daemon, arguments);
    if (!process.waitForStarted(10000)) {
        if (error) *error = process.errorString();
        return false;
    }
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished(2000);
        if (error) *error = QStringLiteral("The daemon timed out.");
        return false;
    }
    const QString stdoutText =
        QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
    const QString stderrText =
        QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
    const bool wroteFile =
        QFileInfo(path).isFile() && QFileInfo(path).size() > 0;
    if (!wroteFile) {
        QString message = stderrText;
        if (message.isEmpty()) message = stdoutText;
        if (message.isEmpty())
            message = QStringLiteral("The daemon could not export the graph.");
        qWarning().noquote()
            << "qnesto-daemon export failed:" << daemon << arguments.join(' ')
            << "\nstdout:" << stdoutText << "\nstderr:" << stderrText;
        if (error) *error = message;
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0) {
        qWarning().noquote()
            << "qnesto-daemon export wrote" << path
            << "but exited with" << process.exitCode()
            << "\nstdout:" << stdoutText << "\nstderr:" << stderrText;
    }
    return true;
#else
    Q_UNUSED(project);
    Q_UNUSED(daemon);
    Q_UNUSED(backend);
    Q_UNUSED(path);
    Q_UNUSED(nodeId);
    Q_UNUSED(port);
    if (error) *error = QStringLiteral("Not available in wasm");
    return false;
#endif
}

void LiveGraphView::exportAllPanelsViaDaemon() {
#if !defined(Q_OS_WASM)
    if (!source_) return;
    const QString project = source_->projectPath();
    if (project.isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("Export failed"),
            QStringLiteral("Save the project before exporting through the daemon."));
        return;
    }
    const QString daemon = findDaemonExecutable(project);
    if (daemon.isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("Export failed"),
            QStringLiteral("qnesto-daemon was not found. Set QNESTO_DAEMON."));
        return;
    }
    bool ok = false;
    const QString format = QInputDialog::getItem(
        this, QStringLiteral("Export all panels"),
        QStringLiteral("Format:"),
        {QStringLiteral("PDF"), QStringLiteral("SVG"), QStringLiteral("PNG")},
        0, false, &ok);
    if (!ok || format.isEmpty()) return;
    const QString suffix = format.toLower();
    const QString directory = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Export all panels"),
        QDir::homePath());
    if (directory.isEmpty()) return;
    Graph* graph = source_->graph();
    if (!graph) return;
    struct Panel { int node; int port; QString name; };
    QVector<Panel> panels;
    for (const Node& node : graph->nodes) {
        for (int port = 0; port < int(node.outGraphs.size()); ++port) {
            if (!node.outGraphs[port].present) continue;
            QString title = node.title.empty()
                ? QStringLiteral("node%1").arg(node.id)
                : QString::fromStdString(node.title);
            for (QChar& c : title)
                if (!c.isLetterOrNumber()) c = QLatin1Char('_');
            QString label = port < int(node.outLabels.size()) &&
                                    !node.outLabels[port].empty()
                ? QString::fromStdString(node.outLabels[port])
                : QString::number(port + 1);
            for (QChar& c : label)
                if (!c.isLetterOrNumber()) c = QLatin1Char('_');
            panels << Panel{
                node.id, port + 1,
                QStringLiteral("%1_%2_%3_%4.%5")
                    .arg(node.id)
                    .arg(port + 1)
                    .arg(title)
                    .arg(label)
                    .arg(suffix)};
        }
    }
    if (panels.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Export all panels"),
                                 QStringLiteral("This project has no @GRAPH panels."));
        return;
    }
    const QString backend = findBackendPlugin(daemon, project);
    QProgressDialog progress(QStringLiteral("Exporting panels..."),
                             QStringLiteral("Cancel"), 0, panels.size(), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    QStringList failures;
    int exported = 0;
    for (int i = 0; i < panels.size(); ++i) {
        progress.setValue(i);
        if (progress.wasCanceled()) break;
        progress.setLabelText(QStringLiteral("Exporting %1...").arg(panels[i].name));
        QString error;
        const QString path = QDir(directory).filePath(panels[i].name);
        if (runDaemonRender(project, daemon, backend, path, panels[i].node,
                            panels[i].port, &error))
            ++exported;
        else
            failures << QStringLiteral("%1: %2").arg(panels[i].name, error);
    }
    progress.setValue(panels.size());
    QString summary = QStringLiteral("Exported %1 of %2 panels to %3.")
                          .arg(exported)
                          .arg(panels.size())
                          .arg(directory);
    if (!failures.isEmpty()) {
        summary += QStringLiteral("\n\nFailures:\n") +
                   failures.mid(0, 6).join(QLatin1Char('\n'));
        if (failures.size() > 6)
            summary += QStringLiteral("\n…");
        QMessageBox::warning(this, QStringLiteral("Export all panels"), summary);
    } else {
        QMessageBox::information(this, QStringLiteral("Export all panels"),
                                 summary);
    }
#endif
}

void LiveGraphView::exportViaDaemon() {
#if !defined(Q_OS_WASM)
    if (!source_) return;
    const QString project = source_->projectPath();
    if (project.isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("Export failed"),
            QStringLiteral("Save the project before exporting through the daemon."));
        return;
    }
    const QString daemon = findDaemonExecutable(project);
    if (daemon.isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("Export failed"),
            QStringLiteral("qnesto-daemon was not found. Set QNESTO_DAEMON."));
        return;
    }
    QString suggested = graphTitle(GraphSpec{});
    for (QChar& c : suggested)
        if (!c.isLetterOrNumber()) c = QLatin1Char('_');
    if (suggested.isEmpty()) suggested = QStringLiteral("graph");
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export through daemon"),
        QDir::home().filePath(suggested + QStringLiteral(".pdf")),
        QStringLiteral("PDF (*.pdf);;SVG (*.svg);;PNG image (*.png)"));
    if (path.isEmpty()) return;
    if (!path.contains(QLatin1Char('.'))) path += QStringLiteral(".pdf");
    QString error;
    if (!runDaemonRender(project, daemon, findBackendPlugin(daemon, project),
                         path, nodeId_, port_ + 1, &error)) {
        QMessageBox::warning(this, QStringLiteral("Export failed"), error);
    }
#endif
}

QString LiveGraphView::graphTitle(const GraphSpec& spec) const {
    Q_UNUSED(spec);
    Graph* graph = source_ ? source_->graph() : nullptr;
    Node* node = graph ? graph->find(nodeId_) : nullptr;
    const QString nodeTitle = node && !node->title.empty()
        ? QString::fromStdString(node->title) : QStringLiteral("Graph");
    QString outputTitle = QStringLiteral("output %1").arg(port_ + 1);
    if (node && port_ < (int)node->outLabels.size() && !node->outLabels[port_].empty())
        outputTitle = QString::fromStdString(node->outLabels[port_]);
    return QStringLiteral("%1 / %2").arg(nodeTitle, outputTitle);
}

void LiveGraphView::openStyleEditor() {
    if (!source_) return;
    Graph* graph = source_->graph();
    Node* node = graph ? graph->find(nodeId_) : nullptr;
    if (!node || port_ < 0 || port_ >= int(node->outGraphs.size()) ||
        !node->outGraphs[port_].present)
        return;
    const GraphSpec base = node->outGraphs[port_];
    QJsonObject ports = node->style.value(QStringLiteral("ports")).toObject();
    QJsonObject style = ports.value(QString::number(port_)).toObject();
    const GraphSpec current = applyStyleOverrides(base, style);
    auto colorFrom = [](const QJsonValue& value) {
        if (value.isString()) return QColor(value.toString());
        if (value.isObject()) {
            QColor color(value.toObject().value(QStringLiteral("fill"))
                             .toString());
            if (!color.isValid())
                color = QColor(value.toObject().value(QStringLiteral("color"))
                                   .toString());
            return color;
        }
        return QColor();
    };
    auto makeColorButton = [&](const QColor& initial, QWidget* parent) {
        auto* button = new QPushButton(parent);
        button->setMinimumWidth(80);
        button->setProperty("color", initial.isValid() ? initial.name()
                                                       : QString());
        auto update = [button](const QColor& color) {
            button->setText(color.isValid() ? color.name()
                                            : QStringLiteral("Default"));
            button->setStyleSheet(
                color.isValid()
                    ? QStringLiteral("background:%1; color:%2;")
                          .arg(color.name(),
                               color.lightness() > 128 ? QStringLiteral("#111")
                                                       : QStringLiteral("#fff"))
                    : QString());
        };
        update(initial);
        QObject::connect(button, &QPushButton::clicked, button,
                         [button, update, parent]() {
                             const QColor chosen = QColorDialog::getColor(
                                 QColor(button->property("color").toString()),
                                 parent, QStringLiteral("Select colour"));
                             if (!chosen.isValid()) return;
                             button->setProperty("color", chosen.name());
                             update(chosen);
                         });
        return button;
    };
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Graph style"));
    auto* layout = new QFormLayout(&dialog);
    auto* titleEdit = new QLineEdit(
        current.labs.value(QStringLiteral("title")).toString(), &dialog);
    auto* subtitleEdit = new QLineEdit(
        current.labs.value(QStringLiteral("subtitle")).toString(), &dialog);
    auto* xEdit = new QLineEdit(
        current.labs.value(QStringLiteral("x")).toString(), &dialog);
    auto* yEdit = new QLineEdit(
        current.labs.value(QStringLiteral("y")).toString(), &dialog);
    auto* plotBg = makeColorButton(
        colorFrom(current.labs.value(QStringLiteral("plot.background"))),
        &dialog);
    auto* panelBg = makeColorButton(
        colorFrom(current.labs.value(QStringLiteral("panel.background"))),
        &dialog);
    auto* layerBox = new QComboBox(&dialog);
    for (int i = 0; i < int(base.layers.size()); ++i)
        layerBox->addItem(QStringLiteral("%1: %2").arg(i).arg(
            QString::fromStdString(base.layers[i].geom)));
    auto* colorButton = makeColorButton(QColor(), &dialog);
    auto* fillButton = makeColorButton(QColor(), &dialog);
    auto* lineWidth = new QDoubleSpinBox(&dialog);
    lineWidth->setRange(0.1, 12.0);
    lineWidth->setSingleStep(0.2);
    lineWidth->setValue(1.6);
    auto* lineType = new QComboBox(&dialog);
    lineType->addItems({QStringLiteral("solid"), QStringLiteral("dashed"),
                        QStringLiteral("dotted"),
                        QStringLiteral("dashdot"),
                        QStringLiteral("dash:8,4")});
    auto* alphaSpin = new QDoubleSpinBox(&dialog);
    alphaSpin->setRange(0.05, 1.0);
    alphaSpin->setSingleStep(0.05);
    alphaSpin->setValue(0.85);
    layout->addRow(QStringLiteral("Title"), titleEdit);
    layout->addRow(QStringLiteral("Subtitle"), subtitleEdit);
    layout->addRow(QStringLiteral("X label"), xEdit);
    layout->addRow(QStringLiteral("Y label"), yEdit);
    layout->addRow(QStringLiteral("Plot background"), plotBg);
    layout->addRow(QStringLiteral("Panel background"), panelBg);
    layout->addRow(QStringLiteral("Layer"), layerBox);
    layout->addRow(QStringLiteral("Line/point colour"), colorButton);
    layout->addRow(QStringLiteral("Fill"), fillButton);
    layout->addRow(QStringLiteral("Line width"), lineWidth);
    layout->addRow(QStringLiteral("Line type"), lineType);
    layout->addRow(QStringLiteral("Alpha"), alphaSpin);
    QHash<int, QJsonObject> layerStyles;
    const QJsonObject configuredLayers =
        style.value(QStringLiteral("layers")).toObject();
    for (auto it = configuredLayers.constBegin();
         it != configuredLayers.constEnd(); ++it) {
        bool ok = false;
        const int index = it.key().toInt(&ok);
        if (ok) layerStyles[index] = it.value().toObject();
    }
    auto loadLayer = [&](int index) {
        if (index < 0 || index >= int(base.layers.size())) return;
        QJsonObject params = base.layers[index].params;
        const QJsonObject overrides = layerStyles.value(index);
        for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it)
            params[it.key()] = it.value();
        auto setColor = [](QPushButton* button, const QString& value) {
            button->setProperty("color", value);
            button->setText(value.isEmpty() ? QStringLiteral("Default")
                                            : value);
            button->setStyleSheet(
                value.isEmpty()
                    ? QString()
                    : QStringLiteral("background:%1; color:%2;")
                          .arg(value,
                               QColor(value).lightness() > 128
                                   ? QStringLiteral("#111")
                                   : QStringLiteral("#fff")));
        };
        setColor(colorButton,
                 params.value(QStringLiteral("color")).toString());
        setColor(fillButton,
                 params.value(QStringLiteral("fill")).toString());
        lineWidth->setValue(
            params.value(QStringLiteral("linewidth")).toDouble(1.6));
        const QString type =
            params.value(QStringLiteral("linetype")).toString();
        const int typeIndex = lineType->findText(
            type.isEmpty() ? QStringLiteral("solid") : type);
        lineType->setCurrentIndex(typeIndex < 0 ? 0 : typeIndex);
        alphaSpin->setValue(params.value(QStringLiteral("alpha"))
                                .toDouble(0.85));
    };
    loadLayer(0);
    int currentLayer = 0;
    auto saveLayer = [&](int index) {
        QJsonObject params;
        const QString color = colorButton->property("color").toString();
        const QString fill = fillButton->property("color").toString();
        if (!color.isEmpty()) params[QStringLiteral("color")] = color;
        if (!fill.isEmpty()) params[QStringLiteral("fill")] = fill;
        params[QStringLiteral("linewidth")] = lineWidth->value();
        params[QStringLiteral("linetype")] = lineType->currentText();
        params[QStringLiteral("alpha")] = alphaSpin->value();
        layerStyles[index] = params;
    };
    QObject::connect(layerBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
                     &dialog, [&](int index) {
                         saveLayer(currentLayer);
                         currentLayer = index;
                         loadLayer(index);
                     });
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
            QDialogButtonBox::Reset,
        &dialog);
    layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                     &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    QObject::connect(buttons->button(QDialogButtonBox::Reset),
                     &QPushButton::clicked, &dialog, [&]() {
                         QJsonObject allPorts =
                             node->style.value(QStringLiteral("ports"))
                                 .toObject();
                         allPorts.remove(QString::number(port_));
                         node->style[QStringLiteral("ports")] = allPorts;
                         applyFrame();
                         dialog.reject();
                     });
    if (dialog.exec() != QDialog::Accepted) return;
    saveLayer(currentLayer);
    QJsonObject labs;
    labs[QStringLiteral("title")] = titleEdit->text();
    labs[QStringLiteral("subtitle")] = subtitleEdit->text();
    labs[QStringLiteral("x")] = xEdit->text();
    labs[QStringLiteral("y")] = yEdit->text();
    QJsonObject theme;
    const QString plotColor = plotBg->property("color").toString();
    const QString panelColor = panelBg->property("color").toString();
    if (!plotColor.isEmpty())
        theme[QStringLiteral("plot.background")] = plotColor;
    if (!panelColor.isEmpty())
        theme[QStringLiteral("panel.background")] = panelColor;
    QJsonObject layersOut;
    for (auto it = layerStyles.constBegin(); it != layerStyles.constEnd(); ++it)
        layersOut[QString::number(it.key())] = it.value();
    style[QStringLiteral("labs")] = labs;
    style[QStringLiteral("theme")] = theme;
    style[QStringLiteral("layers")] = layersOut;
    ports[QString::number(port_)] = style;
    node->style[QStringLiteral("ports")] = ports;
    applyFrame();
}

void LiveGraphView::applyFrame() {
    if (!source_) {
        plot_->setSpec(GraphSpec{});
        plot_->setDataError(QStringLiteral("Source project closed"));
        return;
    }
    Graph* graph = source_->graph();
    Node* node = graph ? graph->find(nodeId_) : nullptr;
    if (!node || port_ < 0 || port_ >= (int)node->outGraphs.size() ||
        !node->outGraphs[port_].present) {
        plot_->setBackend(nullptr);
        plot_->setSpec(GraphSpec{});
        plot_->setDataError(QStringLiteral("@GRAPH specification not found"));
        return;
    }
    const GraphSpec& spec = node->outGraphs[port_];
    const QJsonObject nodeStyle =
        node->style.value(QStringLiteral("ports")).toObject()
            .value(QString::number(port_)).toObject();
    const GraphSpec styledSpec = applyStyleOverrides(spec, nodeStyle);
    const QString selected = chosenBackend(spec);
    qnesto::sdk::PlotBackendInterface* backend = nullptr;
    backendMissing_ = false;
    if (!selected.isEmpty()) {
        if (source_->host() && source_->host()->shell())
            backend = source_->host()->shell()->plotBackends().find(selected);
        backendMissing_ = backend == nullptr;
    }
    backendId_ = backend ? selected : QString();
    if (backendBox_) {
        const QSignalBlocker blocker(backendBox_);
        int index = backendBox_->findData(selected);
        if (index < 0) index = 0;
        backendBox_->setCurrentIndex(index);
    }
    plot_->setBackend(backend);
    plot_->setSpec(styledSpec);
    heading_->setText(graphTitle(styledSpec));
    if (!spec.error.isEmpty()) {
        plot_->setDataError(spec.error);
        return;
    }
    if (port_ >= (int)node->outputs.size() ||
        !node->outputs[port_].hasValue ||
        node->outputs[port_].kind != PortKind::DataFrame) {
        plot_->setDataError(QStringLiteral("Run the node to produce the DataFrame"));
        return;
    }
    plot_->setDataError(QString());
    plot_->setFrame(node->outputs[port_]);
}

void LiveGraphView::updateStatus() {
    if (!runtime_ || !source_) {
        status_->setText(QStringLiteral("Source closed"));
        status_->setStyleSheet(QStringLiteral("QLabel { color: #f0a35e; }"));
        return;
    }
    QString state;
    const QString plotError = plot_ ? plot_->error() : QString();
    if (!plotError.isEmpty()) {
        state = QStringLiteral("Error \u00b7 %1").arg(plotError);
    } else if (!runtime_->lastError().isEmpty()) {
        state = QStringLiteral("Error \u00b7 %1").arg(runtime_->lastError());
    } else if (runtime_->isRunning()) {
        state = QStringLiteral("Refreshing\u2026");
    } else if (runtime_->hasPublished()) {
        state = QStringLiteral("v%1 \u00b7 %2")
                    .arg(lastVersion_ <= 0 ? runtime_->version() : lastVersion_)
                    .arg(runtime_->updatedAt().toString(QStringLiteral("HH:mm:ss")));
        if (runtime_->version() > lastVersion_ && intervalMs_ <= 0 &&
            !manualPending_)
            state = QStringLiteral("Behind \u00b7 latest v%1")
                        .arg(runtime_->version());
    } else {
        state = QStringLiteral("Snapshot");
    }
    if (intervalMs_ > 0)
        state = QStringLiteral("Live %1s \u00b7 %2").arg(intervalMs_ / 1000).arg(state);
    else
        state = QStringLiteral("Manual \u00b7 %1").arg(state);
    if (!backendId_.isEmpty())
        state += QStringLiteral(" \u00b7 %1").arg(backendId_);
    else if (backendMissing_)
        state += QStringLiteral(" \u00b7 backend missing");
    status_->setText(state);
    status_->setToolTip(state);
    status_->setStyleSheet(plotError.isEmpty() && runtime_->lastError().isEmpty()
        ? QStringLiteral("QLabel { color: #8b949e; }")
        : QStringLiteral("QLabel { color: #f0a35e; }"));
}

void LiveGraphView::setInterval(int milliseconds) {
    intervalMs_ = std::max(0, milliseconds);
    if (timer_) {
        if (intervalMs_ > 0) timer_->start(intervalMs_);
        else timer_->stop();
    }
    saveInterval(intervalMs_);
    if (intervalMs_ > 0 && runtime_) runtime_->refreshNow();
    updateStatus();
}

void LiveGraphView::loadInterval() {
    const int saved = QSettings(QStringLiteral("QNEsto"),
                                QStringLiteral("Econograph"))
                          .value(settingsKey(), 0)
                          .toInt();
    int index = 0;
    for (int i = 0; i < intervalBox_->count(); ++i) {
        if (intervalBox_->itemData(i).toInt() == saved) {
            index = i;
            break;
        }
    }
    const QSignalBlocker blocker(intervalBox_);
    intervalBox_->setCurrentIndex(index);
    intervalMs_ = intervalBox_->itemData(index).toInt();
    if (intervalMs_ > 0) timer_->start(intervalMs_);
}

void LiveGraphView::saveInterval(int milliseconds) const {
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("Econograph"));
    if (milliseconds > 0) settings.setValue(settingsKey(), milliseconds);
    else settings.remove(settingsKey());
}

QString LiveGraphView::settingsKey(const QString& suffix) const {
    QString project = source_ ? source_->projectPath() : QString();
    if (project.isEmpty()) project = QStringLiteral("untitled");
    return QStringLiteral("live/%1/%2/%3/%4")
        .arg(project).arg(nodeId_).arg(port_).arg(suffix);
}

QString LiveGraphView::backendKey() const {
    return settingsKey(QStringLiteral("backend"));
}

void LiveGraphView::loadBackend() {
    backendOverride_ = QSettings(QStringLiteral("QNEsto"),
                                 QStringLiteral("Econograph"))
                           .value(backendKey(), QString())
                           .toString();
    // Older views could store the removed native sentinel. ggnative is now
    // the only renderer, so drop it and let the default apply.
    if (backendOverride_ == QLatin1String("__native__"))
        backendOverride_.clear();
    if (!backendOverride_.isEmpty() && backendBox_ &&
        backendBox_->findData(backendOverride_) < 0)
        backendOverride_.clear();
    if (backendBox_) {
        int index = backendBox_->findData(backendOverride_);
        if (index < 0) index = 0;
        const QSignalBlocker blocker(backendBox_);
        backendBox_->setCurrentIndex(index);
    }
}

void LiveGraphView::saveBackend(const QString& id) const {
    QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("Econograph"));
    if (id.isEmpty()) settings.remove(backendKey());
    else settings.setValue(backendKey(), id);
}

QString LiveGraphView::chosenBackend(const GraphSpec& spec) const {
    if (!backendOverride_.isEmpty()) return backendOverride_;
    const QString declared = spec.backend;
    return declared.isEmpty() ? QStringLiteral("ggnative") : declared;
}

} // namespace econograph
