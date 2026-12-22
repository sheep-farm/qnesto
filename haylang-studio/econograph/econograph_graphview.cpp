// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_graphview.h"

#include "econograph_canvas.h"
#include "econograph_daemon.h"
#include "econograph_inspector.h"
#include "econograph_liveview.h"
#include "econograph_runtime.h"
#include "econograph_theme.h"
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
#include <QEvent>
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

namespace {
int g_liveRefreshMs = -1;
QList<QPointer<LiveGraphView>> g_liveGraphViews;
constexpr char kLiveRefreshSetting[] = "live/refreshPolicyMs";

int storedLiveRefreshMs() {
    return std::max(0, QSettings(QStringLiteral("QNEsto"),
                                 QStringLiteral("Econograph"))
                           .value(QString::fromLatin1(kLiveRefreshSetting), 0)
                           .toInt());
}
} // namespace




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
    const QColor accent = econograph::theme::warningText(palette());
    if (!selectedScreen_.isEmpty()) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(accent, 2.0));
        for (const QPointF& point : selectedScreen_)
            painter.drawEllipse(point, 5.5, 5.5);
    }
    if (brushing_ && brushRect_.width() > 0.0 &&
        brushRect_.height() > 0.0) {
        QColor fill = accent;
        fill.setAlpha(40);
        painter.setBrush(fill);
        painter.setPen(QPen(accent, 1.0, Qt::DashLine));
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
    QAction* focusAction = menu.addAction(QStringLiteral("Focus selection"));
    focusAction->setCheckable(true);
    focusAction->setChecked(focusSelection_);
    menu.addSeparator();
    QAction* clearAction = menu.addAction(QStringLiteral("Clear selection"));
    QAction* chosen = menu.exec(event->globalPos());
    if (chosen == copyAction) {
        QGuiApplication::clipboard()->setText(
            tableText(QStringLiteral("\t")));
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
    const bool customSize = effective.exportWidth > 0 &&
                            effective.exportHeight > 0;
    const QSize exportDimensions = customSize
        ? QSize(effective.exportWidth, effective.exportHeight)
        : size();
    const bool dark = spec_.theme == QLatin1String("dark") ||
                      palette().color(QPalette::Window).lightness() < 128;
    auto renderRaster = [&](const QSize& target, QString* renderError) -> QImage {
        if (!backend_ || !value_.hasValue || value_.kind != PortKind::DataFrame) {
            if (renderError)
                *renderError = QStringLiteral(
                    "PNG export needs a plot backend and a DataFrame");
            return {};
        }
        QImage image = backend_->render(effective.toJson(),
                                        portValueEnvelope(value_), target,
                                        dark, renderError);
        if (!image.isNull() && image.size() != target)
            image = image.scaled(target, Qt::IgnoreAspectRatio,
                                 Qt::SmoothTransformation);
        return image;
    };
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
        if (customSize) {
            generator.setSize(exportDimensions);
            generator.setViewBox(QRect(0, 0, exportDimensions.width(),
                                       exportDimensions.height()));
        } else {
            generator.setSize(QSize(size().width() * 2, size().height() * 2));
            generator.setViewBox(QRect(0, 0, size().width(), size().height()));
        }
        generator.setTitle(title().isEmpty() ? QStringLiteral("Graph") : title());
        generator.setDescription(graphDescription(effective.toJson()));
        QPainter painter;
        if (!painter.begin(&generator)) {
            if (error) *error = QStringLiteral("could not open the SVG file");
            return false;
        }
        QString vectorError;
        const bool ok = vector->renderTo(
            &painter, effective.toJson(), portValueEnvelope(value_),
            exportDimensions, dark, &vectorError);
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
        const double scale = customSize ? 1.0 : 2.0;
        auto configure = [&](QPdfWriter& writer) {
            writer.setResolution(96);
            writer.setPageSize(QPageSize(QSizeF(exportDimensions) * scale * 0.75,
                                         QPageSize::Point, QString()));
            writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
            writer.setTitle(graphDescription(effective.toJson()));
            writer.setCreator(QStringLiteral("QNesto Econograph"));
        };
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
                    portValueEnvelope(value_), exportDimensions, dark,
                    &vectorError);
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
        if (customSize) {
            QString renderError;
            const QImage fallback = renderRaster(exportDimensions, &renderError);
            if (fallback.isNull()) {
                painter.end();
                QFile::remove(path);
                if (error)
                    *error = renderError.isEmpty()
                        ? QStringLiteral("could not render the PDF image")
                        : renderError;
                return false;
            }
            painter.drawImage(QPointF(0, 0), fallback);
        } else {
            render(&painter);
        }
        painter.end();
        return true;
    }
    QImage image;
    if (customSize) {
        QString renderError;
        image = renderRaster(exportDimensions, &renderError);
        if (image.isNull()) {
            if (error)
                *error = renderError.isEmpty()
                    ? QStringLiteral("could not render the image")
                    : renderError;
            return false;
        }
    } else {
        image = grab().toImage();
    }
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
        drawMessage(dataError_, econograph::theme::warningText(palette()));
        return;
    }
    if (!spec_.present) {
        drawMessage(QStringLiteral("No @GRAPH specification for this output"), text);
        return;
    }
    if (!spec_.error.isEmpty()) {
        drawMessage(spec_.error, econograph::theme::warningText(palette()));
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
        drawMessage(backendError_, econograph::theme::warningText(palette()));
        return;
    }

    const bool dark = spec_.theme == QLatin1String("dark") ||
                      palette().color(QPalette::Window).lightness() < 128;
    const double dpr = devicePixelRatioF();
    if (backendImageValid_ && backendImageSize_ == size() &&
        qFuzzyCompare(backendImageDpr_, dpr) && backendImageDark_ == dark) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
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
            image = backend_->renderFileAtDpr(effective.toJson(),
                                              backendDataPath_, size(), dark,
                                              dpr, &backendError);
        else
            image = backend_->renderAtDpr(effective.toJson(),
                                          portValueEnvelope(value_), size(),
                                          dark, dpr, &backendError);
    } catch (...) {
        image = QImage();
        backendError = QStringLiteral("The ggnative backend threw an exception");
    }

    if (!image.isNull()) {
        backendImage_ = image;
        backendImageSize_ = size();
        backendImageDpr_ = dpr;
        backendImageDark_ = dark;
        backendImageValid_ = true;
        backendError_.clear();
        refreshSelectionScreen();
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(rect(), image);
        drawSelectionOverlay(painter);
        return;
    }
    backendImageValid_ = false;
    backendError_ = backendError.isEmpty()
        ? QStringLiteral("The ggnative backend could not render this spec")
        : backendError;
    drawMessage(backendError_, econograph::theme::warningText(palette()));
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
    status_->setStyleSheet(
        econograph::theme::statusLabelStyle(status_->palette()));
    status_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    status_->setMinimumWidth(90);
    status_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    header->addWidget(status_);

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
        connect(source_, &GraphCanvas::outputMaterialized, this,
                [this](int nodeId, int port) {
                    if (nodeId != nodeId_ || port != port_) return;
                    applyFrame();
                    updateStatus();
                });
    }

    g_liveGraphViews.append(this);
    setInterval(refreshInterval());
    applyFrame();
    lastVersion_ = runtime_ ? runtime_->version() : 0;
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
    if (!selected.isEmpty() && source_->host() && source_->host()->shell())
        backend = source_->host()->shell()->plotBackends().find(selected);
    plot_->setBackend(backend);
    plot_->setSpec(styledSpec);
    heading_->setText(graphTitle(styledSpec));
    if (!spec.error.isEmpty()) {
        plot_->setDataError(spec.error);
        return;
    }
    if (port_ < (int)node->outputs.size() &&
        node->outputs[port_].hasValue &&
        !node->outputs[port_].materialized) {
        source_->ensureOutputMaterialized(nodeId_, port_);
        plot_->setDataError(QStringLiteral("Loading DataFrame\u2026"));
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

void LiveGraphView::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event && event->type() == QEvent::PaletteChange) {
        updateStatus();
        if (plot_) plot_->update();
    }
}

void LiveGraphView::updateStatus() {
    if (!runtime_ || !source_) {
        status_->setText(QStringLiteral("Source closed"));
        status_->setStyleSheet(
            econograph::theme::statusLabelStyle(status_->palette(), true));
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
    } else {
        state = QStringLiteral("Snapshot");
    }
    if (intervalMs_ > 0)
        state = QStringLiteral("Live %1s \u00b7 %2").arg(intervalMs_ / 1000).arg(state);
    else
        state = QStringLiteral("Off \u00b7 %1").arg(state);
    status_->setText(state);
    status_->setToolTip(state);
    status_->setStyleSheet(econograph::theme::statusLabelStyle(
        status_->palette(), !plotError.isEmpty() ||
                                 !runtime_->lastError().isEmpty()));
}

void LiveGraphView::setInterval(int milliseconds) {
    intervalMs_ = std::max(0, milliseconds);
    if (timer_) {
        if (intervalMs_ > 0) timer_->start(intervalMs_);
        else timer_->stop();
    }
    if (intervalMs_ > 0 && runtime_) runtime_->refreshNow();
    updateStatus();
}

int LiveGraphView::refreshInterval() {
    if (g_liveRefreshMs < 0) g_liveRefreshMs = storedLiveRefreshMs();
    return g_liveRefreshMs;
}

void LiveGraphView::setRefreshPolicy(int milliseconds) {
    g_liveRefreshMs = std::max(0, milliseconds);
    QSettings settings(QStringLiteral("QNEsto"),
                       QStringLiteral("Econograph"));
    settings.setValue(QString::fromLatin1(kLiveRefreshSetting), g_liveRefreshMs);
    for (int i = g_liveGraphViews.size() - 1; i >= 0; --i) {
        LiveGraphView* view = g_liveGraphViews.at(i);
        if (!view) {
            g_liveGraphViews.removeAt(i);
            continue;
        }
        view->setInterval(g_liveRefreshMs);
    }
    applyLivePanelRefreshPolicy(g_liveRefreshMs);
}

QString LiveGraphView::chosenBackend(const GraphSpec& spec) const {
    return spec.backend.isEmpty() ? QStringLiteral("ggnative") : spec.backend;
}

} // namespace econograph
