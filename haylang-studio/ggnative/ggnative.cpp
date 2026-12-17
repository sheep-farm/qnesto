// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

// ggnative — the grammar-of-graphics renderer.
//
// The economic graph spec is declarative. This plugin consumes that JSON and
// paints it without linking R or copying ggplot2 code. It is the only
// renderer: unsupported specs are reported as errors instead of falling back
// to another implementation.

#include <QColor>
#include <QDate>
#include <QFontMetrics>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QStringList>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <QSet>

#include "ggnative_types.h"
#include "ggnative_data.h"
#include "ggnative_extensions.h"
#include "ggnative_facets.h"
#include "ggnative_layers.h"
#include "ggnative_legend.h"
#include "ggnative_stats.h"
#include "ggnative_util.h"

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plot.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PlotBackendInterface;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::VectorPlotBackendInterface;

using namespace ggnative;



class GgNativePlugin : public QObject, public PluginInterface,
                       public PlotBackendInterface,
                       public VectorPlotBackendInterface,
                       public qnesto::sdk::PlotExtensionAware,
                       public qnesto::sdk::PlotCapabilitiesInterface,
                       public qnesto::sdk::PlotViewInterface,
                       public qnesto::sdk::PlotHitTestInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "ggnative.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface qnesto::sdk::PlotBackendInterface
                     qnesto::sdk::VectorPlotBackendInterface
                     qnesto::sdk::PlotCapabilitiesInterface
                     qnesto::sdk::PlotViewInterface
                     qnesto::sdk::PlotHitTestInterface)
public:
    void initialize(HostContext* host) override {
        host_ = host;
        if (host_ && host_->shell()) host_->shell()->plotBackends().add(this);
    }
    QList<QObject*> extensions() override { return {}; }

    void setPlotExtensions(
        qnesto::sdk::PlotExtensionRegistry* registry) override {
        ggnative::setPlotExtensions(registry);
    }

    QJsonObject capabilities() const override {
        const QStringList geoms{
            QStringLiteral("point"), QStringLiteral("jitter"),
            QStringLiteral("line"), QStringLiteral("path"),
            QStringLiteral("step"), QStringLiteral("smooth"),
            QStringLiteral("bar"), QStringLiteral("col"),
            QStringLiteral("area"), QStringLiteral("ribbon"),
            QStringLiteral("errorbar"), QStringLiteral("errorbarh"),
            QStringLiteral("linerange"), QStringLiteral("pointrange"),
            QStringLiteral("boxplot"), QStringLiteral("violin"),
            QStringLiteral("dotplot"), QStringLiteral("crossbar"),
            QStringLiteral("histogram"), QStringLiteral("freqpoly"),
            QStringLiteral("density"), QStringLiteral("ecdf"),
            QStringLiteral("text"), QStringLiteral("label"),
            QStringLiteral("tile"), QStringLiteral("rect"),
            QStringLiteral("bin2d"), QStringLiteral("hex"),
            QStringLiteral("density_2d"), QStringLiteral("density_2d_filled"),
            QStringLiteral("segment"), QStringLiteral("curve"),
            QStringLiteral("spoke"), QStringLiteral("abline"),
            QStringLiteral("hline"), QStringLiteral("vline"),
            QStringLiteral("rug"), QStringLiteral("summary"),
            QStringLiteral("quantile"), QStringLiteral("text_repel")};
        const QStringList stats{
            QStringLiteral("count"), QStringLiteral("bin"),
            QStringLiteral("density"), QStringLiteral("smooth"),
            QStringLiteral("boxplot"), QStringLiteral("summary"),
            QStringLiteral("quantile"), QStringLiteral("ecdf"),
            QStringLiteral("unique")};
        const QStringList coords{
            QStringLiteral("cartesian"), QStringLiteral("flip"),
            QStringLiteral("fixed"), QStringLiteral("polar")};
        const QStringList guides{
            QStringLiteral("guide_legend"), QStringLiteral("guide_colorbar"),
            QStringLiteral("guide_axis"), QStringLiteral("guide_bins"),
            QStringLiteral("guide_coloursteps"), QStringLiteral("guide_none")};
        QJsonObject extensions;
        if (auto* registry = ggnative::plotExtensions()) {
            auto ids = [](const auto& items) {
                QJsonArray array;
                for (const auto* item : items)
                    if (item) array.append(item->id());
                return array;
            };
            extensions[QStringLiteral("geoms")] =
                QJsonArray::fromStringList(registry->geomIds());
            extensions[QStringLiteral("stats")] =
                QJsonArray::fromStringList(registry->statIds());
            extensions[QStringLiteral("transforms")] =
                ids(registry->transforms());
            extensions[QStringLiteral("palettes")] = ids(registry->palettes());
            extensions[QStringLiteral("scales")] = ids(registry->scales());
            extensions[QStringLiteral("themes")] = ids(registry->themes());
            extensions[QStringLiteral("annotations")] =
                ids(registry->annotations());
        }
        QJsonObject features{
            {QStringLiteral("facets"), true},
            {QStringLiteral("guides"), true},
            {QStringLiteral("themes"), true},
            {QStringLiteral("extensions"), true},
            {QStringLiteral("vector"), true},
            {QStringLiteral("png"), true},
            {QStringLiteral("svg"), true},
            {QStringLiteral("pdf"), true}};
        return QJsonObject{
            {QStringLiteral("backend"), QStringLiteral("ggnative")},
            {QStringLiteral("geoms"), QJsonArray::fromStringList(geoms)},
            {QStringLiteral("stats"), QJsonArray::fromStringList(stats)},
            {QStringLiteral("coords"), QJsonArray::fromStringList(coords)},
            {QStringLiteral("guides"), QJsonArray::fromStringList(guides)},
            {QStringLiteral("features"), features},
            {QStringLiteral("extensions"), extensions}};
    }

    QJsonObject viewRanges(const QJsonObject&, const QJsonObject&,
                           const QSize& size) override {
        QJsonObject result;
        const bool enabled =
            lastPanelSize_ == size && !lastPolar_ && !lastFacetMode_ &&
            !lastXDate_ && !lastYDate_ && !lastCategoricalX_ &&
            !lastCategoricalY_ && lastPanel_.width() > 1.0 &&
            lastPanel_.height() > 1.0;
        result[QStringLiteral("enabled")] = enabled;
        if (!enabled) return result;
        result[QStringLiteral("panel")] =
            QJsonObject{{QStringLiteral("x"), lastPanel_.x()},
                        {QStringLiteral("y"), lastPanel_.y()},
                        {QStringLiteral("width"), lastPanel_.width()},
                        {QStringLiteral("height"), lastPanel_.height()}};
        int xKind = lastCoordXKind_ != 0 ? lastCoordXKind_ : lastXTransKind_;
        int yKind = lastCoordYKind_ != 0 ? lastCoordYKind_ : lastYTransKind_;
        double xLow = lastXMin_, xHigh = lastXMax_;
        double yLow = lastYMin_, yHigh = lastYMax_;
        if (xKind != 0) {
            xLow = untransform(xLow, xKind);
            xHigh = untransform(xHigh, xKind);
        }
        if (yKind != 0) {
            yLow = untransform(yLow, yKind);
            yHigh = untransform(yHigh, yKind);
        }
        if (lastXReverse_) std::swap(xLow, xHigh);
        if (lastYReverse_) std::swap(yLow, yHigh);
        result[QStringLiteral("xMin")] = xLow;
        result[QStringLiteral("xMax")] = xHigh;
        result[QStringLiteral("yMin")] = yLow;
        result[QStringLiteral("yMax")] = yHigh;
        result[QStringLiteral("xName")] = lastXName_;
        result[QStringLiteral("yName")] = lastYName_;
        return result;
    }

    QJsonObject hitTest(const QJsonObject&, const QJsonObject&,
                        const QSize& size, const QPointF& position) override {
        QJsonObject result{{QStringLiteral("hit"), false}};
        if (lastPanelSize_ != size || lastPolar_) return result;
        int best = -1;
        double bestDistance = 14.0;
        for (int i = 0; i < lastHitPoints_.size(); ++i) {
            const HitPoint& point = lastHitPoints_.at(i);
            const double dx = point.screen.x() - position.x();
            const double dy = point.screen.y() - position.y();
            const double distance = std::sqrt(dx * dx + dy * dy);
            if (distance <= bestDistance) {
                bestDistance = distance;
                best = i;
            }
        }
        if (best < 0) return result;
        const HitPoint& point = lastHitPoints_.at(best);
        result[QStringLiteral("hit")] = true;
        result[QStringLiteral("x")] = point.x;
        result[QStringLiteral("y")] = point.y;
        result[QStringLiteral("row")] = point.row;
        auto hitText = [&](double value, bool date, bool categorical,
                           const QStringList& categories, int scaleKind) {
            if (categorical) {
                const int index = int(std::lround(value));
                return categories.value(index,
                                        QString::number(value, 'g', 6));
            }
            if (date)
                return QDate::fromJulianDay(qRound64(value))
                    .toString(Qt::ISODate);
            double raw = value;
            if (scaleKind != 0) raw = untransform(value, scaleKind);
            return QString::number(raw, 'g', 6);
        };
        result[QStringLiteral("xText")] = hitText(
            point.x, lastXDate_, lastCategoricalX_, lastXCategories_,
            lastCoordXKind_ != 0 ? 0 : lastXTransKind_);
        result[QStringLiteral("yText")] = hitText(
            point.y, lastYDate_, lastCategoricalY_, lastYCategories_,
            lastCoordYKind_ != 0 ? 0 : lastYTransKind_);
        result[QStringLiteral("screenX")] = point.screen.x();
        result[QStringLiteral("screenY")] = point.screen.y();
        result[QStringLiteral("xName")] = lastXName_;
        result[QStringLiteral("yName")] = lastYName_;
        return result;
    }

    QJsonArray hitTestRect(const QJsonObject&, const QJsonObject&,
                           const QSize& size,
                           const QRectF& rect) override {
        QJsonArray result;
        if (lastPanelSize_ != size || lastPolar_) return result;
        for (const HitPoint& point : lastHitPoints_) {
            if (!rect.contains(point.screen)) continue;
            result.append(QJsonObject{
                {QStringLiteral("row"), point.row},
                {QStringLiteral("x"), point.x},
                {QStringLiteral("y"), point.y},
                {QStringLiteral("screenX"), point.screen.x()},
                {QStringLiteral("screenY"), point.screen.y()}});
            if (result.size() >= 20000) break;
        }
        return result;
    }

    QJsonArray screenForRows(const QJsonObject&, const QJsonObject&,
                             const QSize& size,
                             const QList<int>& rows) override {
        QJsonArray result;
        if (lastPanelSize_ != size || lastPolar_) return result;
        QSet<int> wanted;
        for (int row : rows) wanted.insert(row);
        for (const HitPoint& point : lastHitPoints_) {
            if (!wanted.contains(point.row)) continue;
            result.append(QJsonObject{
                {QStringLiteral("row"), point.row},
                {QStringLiteral("screenX"), point.screen.x()},
                {QStringLiteral("screenY"), point.screen.y()}});
        }
        return result;
    }

    QString id() const override { return QStringLiteral("ggnative"); }
    QString title() const override { return QStringLiteral("ggnative"); }
    // The shell writes the DataFrame once per frame version; renderFile()
    // then reads the columnar snapshot instead of an inline JSON envelope.
    bool prefersDataFile() const override { return true; }

    QImage render(const QJsonObject& spec, const QJsonObject& data,
                  const QSize& size, bool dark, QString* error) override {
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&image);
        if (!paintInto(painter, spec, data, size, dark, error))
            return QImage();
        painter.end();
        return image;
    }

    bool renderTo(QPainter* target, const QJsonObject& spec,
                  const QJsonObject& data, const QSize& size, bool dark,
                  QString* error) override {
        if (!target) return false;
        return paintInto(*target, spec, data, size, dark, error);
    }

    bool paintInto(QPainter& painter, const QJsonObject& spec,
                   const QJsonObject& data, const QSize& size, bool dark,
                   QString* error) {
        auto fail = [error](const QString& message) {
            if (error) *error = message;
            return false;
        };
        if (size.width() < 80 || size.height() < 60)
            return fail(QStringLiteral("ggnative: panel too small"));
        if (!spec.value(QStringLiteral("present")).toBool())
            return fail(QStringLiteral("ggnative: no graph spec"));
        if (data.value(QStringLiteral("kind")).toString() != QLatin1String("dataframe"))
            return fail(QStringLiteral("ggnative: needs a DataFrame"));
        lastFacetMode_ = false;
        facetHits_.clear();
        const QJsonObject facetSpec =
            spec.value(QStringLiteral("facet")).toObject();
        const QString facetType =
            facetSpec.value(QStringLiteral("type")).toString();
        auto facetPaint = [this](QPainter& target, const QJsonObject& subSpec,
                                 const QJsonObject& subData,
                                 const QSize& subSize, bool subDark,
                                 QString* subError) {
            const QTransform transform = target.worldTransform();
            const bool ok = paintInto(target, subSpec, subData, subSize,
                                      subDark, subError);
            if (ok) {
                for (HitPoint hit : lastHitPoints_) {
                    hit.screen = transform.map(hit.screen);
                    facetHits_ << hit;
                }
            }
            return ok;
        };
        auto finishFacets = [this, &size](bool ok) {
            lastFacetMode_ = true;
            if (ok) {
                lastHitPoints_ = facetHits_;
                lastPanelSize_ = size;
                lastPanel_ = QRectF(0, 0, size.width(), size.height());
            }
            facetHits_.clear();
            return ok;
        };
        if (facetType == QLatin1String("wrap"))
            return finishFacets(paintFacetWrap(
                painter, spec, data, size, dark, error, facetPaint));
        if (facetType == QLatin1String("grid"))
            return finishFacets(paintFacetGrid(
                painter, spec, data, size, dark, error, facetPaint));
        if (!facetType.isEmpty())
            return fail(QStringLiteral("ggnative: unknown facet type"));

        DataPrep prepared = prepareData(spec, data, error);
        if (!prepared.ok)
            return false;
        const QJsonObject& aes = prepared.aes;
        const QString& xName = prepared.xName;
        const QString& yName = prepared.yName;
        const QString& colorName = prepared.colorName;
        const QString& groupName = prepared.groupName;
        const QString& sizeName = prepared.sizeName;
        const QString& alphaName = prepared.alphaName;
        const QString& shapeName = prepared.shapeName;
        const QString& linetypeName = prepared.linetypeName;
        const QString& lineWidthName = prepared.lineWidthName;
        const QString& angleName = prepared.angleName;
        const QString& radiusName = prepared.radiusName;
        const QJsonObject& xScaleSpec = prepared.xScaleSpec;
        const QJsonObject& yScaleSpec = prepared.yScaleSpec;
        const bool xDate = prepared.xDate;
        const bool yDate = prepared.yDate;
        const bool categoricalX = prepared.categoricalX;
        const bool categoricalY = prepared.categoricalY;
        const bool xBinned = prepared.xBinned;
        const bool yBinned = prepared.yBinned;
        const bool xReverse = prepared.xReverse;
        const bool yReverse = prepared.yReverse;
        const int xTransKind = prepared.xTransKind;
        const int yTransKind = prepared.yTransKind;
        const int coordXKind = prepared.coordXKind;
        const int coordYKind = prepared.coordYKind;
        const int xAxisKind = coordXKind != 0 ? coordXKind : xTransKind;
        const int yAxisKind = coordYKind != 0 ? coordYKind : yTransKind;
        const double mapXMin = prepared.mapXMin;
        const double mapXMax = prepared.mapXMax;
        const double mapYMin = prepared.mapYMin;
        const double mapYMax = prepared.mapYMax;
        const QStringList& xCategories = prepared.xCategories;
        const QStringList& yCategories = prepared.yCategories;
        const QStringList& groups = prepared.groups;
        const QStringList& legendGroups = prepared.legendGroups;
        const QStringList& shapeLabels = prepared.shapeLabels;
        const QStringList& lineTypeLabels = prepared.lineTypeLabels;
        const QVector<int>& lineTypeStyles = prepared.lineTypeStyles;
        const QString& firstLayerLegend = prepared.firstLayerLegend;
        const QVector<Point>& points = prepared.points;
        const QVector<LayerAes>& layerAes = prepared.layerAes;
        const QVector<QColor>& palette = prepared.palette;
        const QJsonObject& scale = prepared.scale;
        const QJsonObject& sizeScale = prepared.sizeScale;
        const QJsonObject& alphaScale = prepared.alphaScale;
        const QJsonObject& lineWidthScale = prepared.lineWidthScale;
        const double lineWidthMinimum = prepared.lineWidthMinimum;
        const double lineWidthMaximum = prepared.lineWidthMaximum;
        const bool continuousColor = prepared.continuousColor;
        const bool hasSizeScale = prepared.hasSizeScale;
        const bool hasAlphaScale = prepared.hasAlphaScale;
        const bool hasShapeScale = prepared.hasShapeScale;
        const bool hasLineTypeScale = prepared.hasLineTypeScale;
        const bool hasLineWidthScale = prepared.hasLineWidthScale;
        const bool hasBin2d = prepared.hasBin2d;
        const bool haveBinCount = prepared.haveBinCount;
        const double colorMinimum = prepared.colorMinimum;
        const double colorMaximum = prepared.colorMaximum;
        const double sizeMinimum = prepared.sizeMinimum;
        const double sizeMaximum = prepared.sizeMaximum;
        const double alphaMinimum = prepared.alphaMinimum;
        const double alphaMaximum = prepared.alphaMaximum;
        const double binCountMinimum = prepared.binCountMinimum;
        const double binCountMaximum = prepared.binCountMaximum;
        double xMin = prepared.xMin;
        double xMax = prepared.xMax;
        double yMin = prepared.yMin;
        double yMax = prepared.yMax;
        const double dataXMin = prepared.dataXMin;
        const double dataXMax = prepared.dataXMax;
        const QVector<BinGrid>& binGrids = prepared.binGrids;
        const QVector<HexGrid>& hexGrids = prepared.hexGrids;
        const QJsonObject binColorScale = prepared.binColorScale;
        const QString themeName =
            spec.value(QStringLiteral("theme")).toString().toLower();
        const bool grayTheme =
            themeName == QLatin1String("gray") ||
            themeName == QLatin1String("grey");
        const bool lightTheme = themeName == QLatin1String("light");
        const bool voidTheme = themeName == QLatin1String("void");
        QJsonObject themeLabs =
            spec.value(QStringLiteral("labs")).toObject();
        const QString themeExtensionId =
            themeLabs.value(QStringLiteral("theme.extension")).toString();
        if (!themeExtensionId.isEmpty()) {
            if (auto* themeExtension =
                    findThemeExtension(themeExtensionId)) {
                const QJsonObject elements = themeExtension->elements();
                for (auto it = elements.constBegin();
                     it != elements.constEnd(); ++it) {
                    if (!themeLabs.contains(it.key()))
                        themeLabs[it.key()] = it.value();
                }
            }
        }
        auto elementColor = [](const QJsonValue& value, bool* found) {
            QColor color;
            if (value.isString()) {
                color = QColor(value.toString());
            } else if (value.isObject()) {
                const QJsonObject object = value.toObject();
                const QString fill =
                    object.value(QStringLiteral("fill")).toString();
                const QString stroke =
                    object.value(QStringLiteral("color")).toString();
                if (!fill.isEmpty()) color = QColor(fill);
                else if (!stroke.isEmpty()) color = QColor(stroke);
                else if (object.value(QStringLiteral("colour")).isString())
                    color = QColor(object.value(QStringLiteral("colour"))
                                       .toString());
            }
            if (found) *found = color.isValid();
            return color;
        };
        auto elementWidth = [](const QJsonValue& value, double fallback) {
            if (!value.isObject()) return fallback;
            const QJsonObject object = value.toObject();
            return std::max(0.0, object.value(QStringLiteral("linewidth"))
                                     .toDouble(object.value(
                                         QStringLiteral("size")).toDouble(
                                             fallback)));
        };
        bool havePlotBackground = false;
        const QColor plotBackground = elementColor(
            themeLabs.value(QStringLiteral("plot.background")),
            &havePlotBackground);
        bool havePanelBackground = false;
        const QColor panelBackground = elementColor(
            themeLabs.value(QStringLiteral("panel.background")),
            &havePanelBackground);
        bool haveStripBackground = false;
        const QColor stripBackground = elementColor(
            themeLabs.value(QStringLiteral("strip.background")),
            &haveStripBackground);
        bool haveStripText = false;
        const QColor stripTextColor = elementColor(
            themeLabs.value(QStringLiteral("strip.text")), &haveStripText);
        const QJsonObject axisTextStyle =
            themeLabs.value(QStringLiteral("axis.text")).toObject();
        bool haveAxisTextColor = false;
        const QColor axisTextColor = elementColor(
            themeLabs.value(QStringLiteral("axis.text")), &haveAxisTextColor);
        const QJsonObject axisTitleStyle =
            themeLabs.value(QStringLiteral("axis.title")).toObject();
        bool haveAxisTitleColor = false;
        const QColor axisTitleColor = elementColor(
            themeLabs.value(QStringLiteral("axis.title")), &haveAxisTitleColor);
        const QJsonObject plotTitleStyle =
            themeLabs.value(QStringLiteral("plot.title")).toObject();
        bool havePlotTitleColor = false;
        const QColor plotTitleColor = elementColor(
            themeLabs.value(QStringLiteral("plot.title")), &havePlotTitleColor);
        const QJsonObject plotSubtitleStyle =
            themeLabs.value(QStringLiteral("plot.subtitle")).toObject();
        bool havePlotSubtitleColor = false;
        const QColor plotSubtitleColor = elementColor(
            themeLabs.value(QStringLiteral("plot.subtitle")),
            &havePlotSubtitleColor);
        const QJsonObject plotCaptionStyle =
            themeLabs.value(QStringLiteral("plot.caption")).toObject();
        bool havePlotCaptionColor = false;
        const QColor plotCaptionColor = elementColor(
            themeLabs.value(QStringLiteral("plot.caption")),
            &havePlotCaptionColor);
        const QJsonObject legendTextStyle =
            themeLabs.value(QStringLiteral("legend.text")).toObject();
        bool haveLegendTextColor = false;
        const QColor legendTextColor = elementColor(
            themeLabs.value(QStringLiteral("legend.text")),
            &haveLegendTextColor);
        const QJsonObject legendTitleStyle =
            themeLabs.value(QStringLiteral("legend.title")).toObject();
        bool haveLegendTitleColor = false;
        const QColor legendTitleColor = elementColor(
            themeLabs.value(QStringLiteral("legend.title")),
            &haveLegendTitleColor);
        auto styleFamily = [](const QJsonValue& value) {
            if (value.isObject())
                return value.toObject().value(QStringLiteral("family"))
                    .toString();
            return value.toString();
        };
        QString baseFamily =
            styleFamily(themeLabs.value(QStringLiteral("font.family")));
        if (baseFamily.isEmpty())
            baseFamily = styleFamily(themeLabs.value(QStringLiteral("fontFamily")));
        const QJsonObject axisTicksStyle =
            themeLabs.value(QStringLiteral("axis.ticks")).toObject();
        const int axisTickLength = std::clamp(
            axisTicksStyle.value(QStringLiteral("length")).toInt(
                themeLabs.value(QStringLiteral("axis.ticks.length")).toInt(0)),
            0, 20);
        const double axisTickWidth = std::max(0.0,
            axisTicksStyle.value(QStringLiteral("linewidth")).toDouble(1.0));
        bool haveAxisTickColor = false;
        const QColor axisTickColor = elementColor(
            themeLabs.value(QStringLiteral("axis.ticks")),
            &haveAxisTickColor);
        int marginTop = 0, marginRight = 0, marginBottom = 0, marginLeft = 0;
        const QJsonValue marginValue =
            themeLabs.value(QStringLiteral("plot.margin"));
        if (marginValue.isDouble()) {
            marginTop = marginRight = marginBottom = marginLeft =
                std::max(0, int(marginValue.toDouble()));
        } else if (marginValue.isArray()) {
            const QJsonArray values = marginValue.toArray();
            if (values.size() >= 4) {
                marginTop = std::max(0, int(values.at(0).toDouble()));
                marginRight = std::max(0, int(values.at(1).toDouble()));
                marginBottom = std::max(0, int(values.at(2).toDouble()));
                marginLeft = std::max(0, int(values.at(3).toDouble()));
            } else if (!values.isEmpty()) {
                marginTop = marginRight = marginBottom = marginLeft =
                    std::max(0, int(values.at(0).toDouble()));
            }
        }
        const QJsonValue minorGridValue =
            themeLabs.value(QStringLiteral("panel.grid.minor"));
        bool showMinorGrid = false;
        QColor minorGrid;
        if (minorGridValue.isBool()) {
            showMinorGrid = minorGridValue.toBool();
        } else if (minorGridValue.isString() ||
                   minorGridValue.isObject()) {
            bool found = false;
            const QColor color = elementColor(minorGridValue, &found);
            if (found) {
                minorGrid = color;
                showMinorGrid = true;
            } else if (minorGridValue.isString()) {
                const QString text = minorGridValue.toString().toLower();
                showMinorGrid = text != QLatin1String("none") &&
                                text != QLatin1String("blank") &&
                                text != QLatin1String("false");
            }
        }
        const double minorGridWidth = elementWidth(minorGridValue, 1.0) * 0.7;
        auto axisGridSetting = [&](const char* key, QColor* color,
                                   bool* visible) {
            const QJsonValue value =
                themeLabs.value(QString::fromLatin1(key));
            if (value.isUndefined()) return;
            if (value.isBool()) {
                *visible = value.toBool();
                return;
            }
            if (value.isString()) {
                const QString text = value.toString().toLower();
                if (text == QLatin1String("none") ||
                    text == QLatin1String("blank") ||
                    text == QLatin1String("false")) {
                    *visible = false;
                    return;
                }
                const QColor configured(text);
                if (configured.isValid()) {
                    *color = configured;
                    *visible = true;
                }
                return;
            }
            bool found = false;
            const QColor configured = elementColor(value, &found);
            if (found) {
                *color = configured;
                *visible = true;
            } else {
                *visible = false;
            }
        };
        bool showGrid = themeName != QLatin1String("classic") && !voidTheme;
        bool gridVisible = false;
        QColor configuredGrid;
        const QJsonValue majorGrid =
            themeLabs.value(QStringLiteral("panel.grid.major"));
        if (majorGrid.isBool()) {
            gridVisible = majorGrid.toBool();
        } else if (majorGrid.isObject() || majorGrid.isString()) {
            bool found = false;
            const QColor color = elementColor(majorGrid, &found);
            if (found) {
                configuredGrid = color;
                gridVisible = true;
            }
        }
        const QJsonValue gridSetting =
            themeLabs.value(QStringLiteral("panelGrid"));
        if (gridSetting.isBool())
            showGrid = gridSetting.toBool();
        else if (gridSetting.isString()) {
            const QString value = gridSetting.toString().toLower();
            showGrid = value != QLatin1String("none") &&
                       value != QLatin1String("blank") &&
                       value != QLatin1String("false");
        }
        if (majorGrid.isBool() || majorGrid.isObject() ||
            majorGrid.isString())
            showGrid = gridVisible;
        bool showAxes = !voidTheme;
        bool showAxisLine = showAxes;
        QColor axisLineColor;
        double axisLineWidth = 1.0;
        const QJsonValue lineSetting =
            themeLabs.value(QStringLiteral("axis.line"));
        if (lineSetting.isBool())
            showAxisLine = lineSetting.toBool();
        else if (lineSetting.isString()) {
            const QString value = lineSetting.toString().toLower();
            showAxisLine = value != QLatin1String("none") &&
                           value != QLatin1String("blank") &&
                           value != QLatin1String("false");
        } else if (lineSetting.isObject()) {
            showAxisLine = true;
            bool found = false;
            const QColor color = elementColor(lineSetting, &found);
            if (found) axisLineColor = color;
            axisLineWidth = elementWidth(lineSetting, 1.0);
        }
        const QJsonValue camelAxisLine =
            themeLabs.value(QStringLiteral("axisLine"));
        if (!lineSetting.isObject() && !camelAxisLine.isUndefined()) {
            if (camelAxisLine.isBool()) showAxisLine = camelAxisLine.toBool();
            else if (camelAxisLine.isString()) {
                const QString value = camelAxisLine.toString().toLower();
                showAxisLine = value != QLatin1String("none") &&
                               value != QLatin1String("blank") &&
                               value != QLatin1String("false");
            }
        }
        auto sideAxisLine = [&](const char* side, const char* axis,
                                bool defaultVisible, QColor* color,
                                double* width) {
            QJsonValue setting = themeLabs.value(
                QStringLiteral("axis.line.") + QString::fromLatin1(side));
            if (setting.isUndefined())
                setting = themeLabs.value(
                    QStringLiteral("axis.line.") + QString::fromLatin1(axis));
            if (setting.isUndefined()) setting = lineSetting;
            bool visible = defaultVisible;
            if (setting.isBool())
                visible = setting.toBool();
            else if (setting.isString()) {
                const QString value = setting.toString().toLower();
                visible = value != QLatin1String("none") &&
                          value != QLatin1String("blank") &&
                          value != QLatin1String("false");
            } else if (setting.isObject()) {
                visible = true;
                bool found = false;
                const QColor configured = elementColor(setting, &found);
                if (found) *color = configured;
                *width = elementWidth(setting, 1.0);
            }
            return visible && showAxes;
        };
        QColor bottomLineColor = axisLineColor;
        QColor topLineColor = axisLineColor;
        QColor leftLineColor = axisLineColor;
        QColor rightLineColor = axisLineColor;
        double bottomLineWidth = axisLineWidth;
        double topLineWidth = axisLineWidth;
        double leftLineWidth = axisLineWidth;
        double rightLineWidth = axisLineWidth;
        const bool showBottomLine = sideAxisLine(
            "bottom", "x", showAxisLine, &bottomLineColor, &bottomLineWidth);
        const bool showTopLine = sideAxisLine(
            "top", "x", false, &topLineColor, &topLineWidth);
        const bool showLeftLine = sideAxisLine(
            "left", "y", showAxisLine, &leftLineColor, &leftLineWidth);
        const bool showRightLine = sideAxisLine(
            "right", "y", false, &rightLineColor, &rightLineWidth);
        bool showPanelBorder =
            themeLabs.value(QStringLiteral("panelBorder")).toBool(false);
        QColor panelBorderColor;
        double panelBorderWidth = 1.0;
        const QJsonValue borderSetting =
            themeLabs.value(QStringLiteral("panel.border"));
        if (borderSetting.isBool()) showPanelBorder = borderSetting.toBool();
        else if (borderSetting.isObject() || borderSetting.isString()) {
            bool found = false;
            const QColor color = elementColor(borderSetting, &found);
            showPanelBorder = found || borderSetting.isObject();
            if (found) panelBorderColor = color;
            panelBorderWidth = elementWidth(borderSetting, 1.0);
        }
        const bool surfaceDark = dark && !grayTheme && !lightTheme;
        painter.fillRect(QRectF(0, 0, size.width(), size.height()),
                         havePlotBackground
                             ? plotBackground
                             : (surfaceDark ? QColor("#1e1e1e")
                                            : QColor("#ffffff")));
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor ink = surfaceDark ? QColor("#d4d4d4")
            : ((grayTheme || lightTheme) ? QColor("#333333")
                                         : QColor("#222222"));
        QColor grid = surfaceDark ? QColor(255, 255, 255, 30)
            : (grayTheme ? QColor(255, 255, 255, 235)
                         : QColor(0, 0, 0, lightTheme ? 28 : 24));
        if (configuredGrid.isValid()) grid = configuredGrid;
        const double gridWidth = elementWidth(majorGrid, 1.0);
        if (!showGrid) grid.setAlpha(0);
        QColor xGrid = grid;
        QColor yGrid = grid;
        bool showXGrid = showGrid;
        bool showYGrid = showGrid;
        axisGridSetting("panel.grid.major.x", &xGrid, &showXGrid);
        axisGridSetting("panel.grid.major.y", &yGrid, &showYGrid);
        const QColor baseTickInk = !showAxes ? QColor(0, 0, 0, 0)
            : (haveAxisTextColor ? axisTextColor : ink);
        const QColor tickInk = baseTickInk;
        QFont font = painter.font();
        font.setPointSize(int(spec.value(QStringLiteral("baseSize")).toInt(11)));
        if (!baseFamily.isEmpty()) font.setFamily(baseFamily);
        painter.setFont(font);
        const QFontMetrics metrics(font);

        QJsonObject& labs = themeLabs;
        const QJsonObject guides =
            spec.value(QStringLiteral("guides")).toObject();
        auto guideValue = [&](const QString& key) -> QJsonValue {
            QJsonValue value = guides.value(key);
            if (value.isUndefined() &&
                (key == QLatin1String("color") ||
                 key == QLatin1String("fill"))) {
                const QString alias = key == QLatin1String("color")
                    ? QStringLiteral("fill") : QStringLiteral("color");
                value = guides.value(alias);
            }
            return value;
        };
        auto guideDisabled = [&](const QString& key) {
            QJsonValue value = guideValue(key);
            if (value.isUndefined()) {
                QJsonObject aestheticScale;
                if (key == QLatin1String("color") ||
                    key == QLatin1String("fill")) {
                    aestheticScale = scale;
                } else {
                    aestheticScale =
                        spec.value(QStringLiteral("scales")).toObject()
                            .value(key).toObject();
                }
                value = aestheticScale.value(QStringLiteral("guide"));
            }
            if (value.isBool()) return !value.toBool();
            if (value.isString())
                return value.toString().compare(QLatin1String("none"),
                                                Qt::CaseInsensitive) == 0;
            if (value.isObject())
                return value.toObject().value(QStringLiteral("type"))
                           .toString() == QLatin1String("none");
            return false;
        };
        auto guideTitle = [&](const QString& key,
                              const QString& fallback) {
            const QJsonValue value = guideValue(key);
            if (value.isObject()) {
                const QString title =
                    value.toObject().value(QStringLiteral("title")).toString();
                if (!title.isEmpty()) return title;
            }
            return fallback;
        };
        const bool showXTicks = showAxes && !guideDisabled(QStringLiteral("x")) &&
            xScaleSpec.value(QStringLiteral("guide")).toString().toLower() !=
                QLatin1String("none");
        const bool showYTicks = showAxes && !guideDisabled(QStringLiteral("y")) &&
            yScaleSpec.value(QStringLiteral("guide")).toString().toLower() !=
                QLatin1String("none");
        const QJsonObject xAxisGuide =
            guideValue(QStringLiteral("x")).toObject();
        const int guideAxisAngle = xAxisGuide
            .value(QStringLiteral("angle")).toInt(0);
        const int guideNodge = std::clamp(
            xAxisGuide.value(QStringLiteral("n.dodge")).toInt(1), 1, 4);
        const bool guideCheckOverlap =
            xAxisGuide.value(QStringLiteral("check.overlap")).toBool(false);
        const QColor xTickInk = showXTicks ? baseTickInk
                                           : QColor(0, 0, 0, 0);
        const QColor yTickInk = showYTicks ? baseTickInk
                                           : QColor(0, 0, 0, 0);
        bool anyShowLegend = false;
        for (const QJsonValue& entry :
             spec.value(QStringLiteral("layers")).toArray()) {
            const QJsonObject params =
                entry.toObject().value(QStringLiteral("params")).toObject();
            if (!params.contains(QStringLiteral("show.legend")) ||
                params.value(QStringLiteral("show.legend")).toBool(true))
                anyShowLegend = true;
        }
        const QString title = labs.value(QStringLiteral("title")).toString();
        const QString subtitle = labs.value(QStringLiteral("subtitle")).toString();
        const QString caption = labs.value(QStringLiteral("caption")).toString();
        const QString tag = labs.value(QStringLiteral("tag")).toString();
        QString xLabel = labs.value(QStringLiteral("x")).toString();
        if (xLabel.isEmpty()) {
            xLabel = xScaleSpec.value(QStringLiteral("title")).toString();
            if (xLabel.isEmpty())
                xLabel = xScaleSpec.value(QStringLiteral("name")).toString();
            if (xLabel.isEmpty()) xLabel = xName;
        }
        QString yLabel = labs.value(QStringLiteral("y")).toString();
        if (yLabel.isEmpty()) {
            yLabel = yScaleSpec.value(QStringLiteral("title")).toString();
            if (yLabel.isEmpty())
                yLabel = yScaleSpec.value(QStringLiteral("name")).toString();
            if (yLabel.isEmpty()) yLabel = yName;
        }
        const QString coordKind = spec.value(QStringLiteral("coord")).toString();
        const bool flip = coordKind == QLatin1String("flip");
        const bool fixedAspect = coordKind == QLatin1String("fixed");
        const bool polar = coordKind == QLatin1String("polar");
        const QString polarTheta =
            labs.value(QStringLiteral("polarTheta")).toString(
                QStringLiteral("x")).toLower();
        const double polarStart =
            labs.value(QStringLiteral("polarStart")).toDouble(0.0) *
            M_PI / 180.0;
        const double polarEnd =
            labs.value(QStringLiteral("polarEnd")).toDouble(360.0);
        const double polarInnerRadius =
            std::clamp(labs.value(QStringLiteral("polarInnerRadius"))
                           .toDouble(0.0), 0.0, 0.95);
        const bool polarGrid =
            labs.value(QStringLiteral("polarGrid")).toBool(false);
        const double polarDirection =
            labs.value(QStringLiteral("polarDirection")).toDouble(1.0) < 0.0
                ? -1.0 : 1.0;
        if (polar) {
            const bool thetaIsY = polarTheta == QLatin1String("y");
            if ((thetaIsY ? categoricalY : categoricalX)) {
                if (thetaIsY) {
                    yMin = -0.5;
                    yMax = std::max(0.5, yMax);
                } else {
                    xMin = -0.5;
                    xMax = std::max(0.5, xMax);
                }
            }
            if (!thetaIsY && yMin >= 0.0 && yMax > 0.0) yMin = 0.0;
            if (thetaIsY && xMin >= 0.0 && xMax > 0.0) xMin = 0.0;
            showAxes = false;
            showAxisLine = false;
            if (!polarGrid) grid.setAlpha(0);
        }
        const QString legendAesthetic =
            aes.contains(QStringLiteral("color")) ? QStringLiteral("color")
                                                  : QStringLiteral("fill");
        QString legendTitle = labs.value(QStringLiteral("color")).toString();
        if (legendTitle.isEmpty())
            legendTitle = labs.value(QStringLiteral("fill")).toString();
        if (legendTitle.isEmpty())
            legendTitle = scale.value(QStringLiteral("title")).toString();
        if (legendTitle.isEmpty())
            legendTitle = scale.value(QStringLiteral("name")).toString();
        if (legendTitle.isEmpty()) legendTitle = columnName(aes, "color");
        if (legendTitle.isEmpty()) legendTitle = columnName(aes, "fill");
        if (legendTitle.isEmpty()) legendTitle = columnName(aes, "group");
        if (legendTitle.isEmpty()) legendTitle = firstLayerLegend;
        legendTitle = guideTitle(legendAesthetic, legendTitle);
        const QJsonObject colorGuide =
            guideValue(legendAesthetic).toObject();
        const bool legendReverse =
            colorGuide.value(QStringLiteral("reverse")).toBool(false);
        const QString legendKeyGlyph =
            colorGuide.value(QStringLiteral("key_glyph")).toString();
        const QJsonObject legendOverride =
            colorGuide.value(QStringLiteral("override.aes")).toObject();
        int axisTextSize =
            labs.value(QStringLiteral("axisTextSize")).toInt(0);
        int axisTextAngle =
            labs.value(QStringLiteral("axisTextAngle")).toInt(0);
        if (axisTextStyle.value(QStringLiteral("size")).toInt(0) > 0)
            axisTextSize = axisTextStyle.value(QStringLiteral("size")).toInt();
        if (axisTextStyle.contains(QStringLiteral("angle")))
            axisTextAngle = axisTextStyle.value(QStringLiteral("angle")).toInt();
        int legendTitleSize =
            labs.value(QStringLiteral("legendTitleSize")).toInt(0);
        if (legendTitleStyle.value(QStringLiteral("size")).toInt(0) > 0)
            legendTitleSize =
                legendTitleStyle.value(QStringLiteral("size")).toInt();
        int plotTitleSize =
            labs.value(QStringLiteral("titleSize")).toInt(0);
        if (plotTitleStyle.value(QStringLiteral("size")).toInt(0) > 0)
            plotTitleSize =
                plotTitleStyle.value(QStringLiteral("size")).toInt();
        const bool hasHeaderLine = !title.isEmpty() || !tag.isEmpty();
        const bool facetStripTitle =
            !title.isEmpty() &&
            labs.value(QStringLiteral("facetStrip")).toBool(false);
        const int facetStripLines = facetStripTitle
            ? int(title.count(QLatin1Char('\n'))) + 1 : 1;
        const int headerHeight = hasHeaderLine
            ? metrics.height() + 7 +
                  (facetStripTitle
                       ? (facetStripLines - 1) * (metrics.height() + 2)
                       : 0)
            : 0;
        const int topBase = marginTop + 10 + headerHeight +
                            (subtitle.isEmpty() ? 0 : metrics.height() + 2) +
                            (tag.isEmpty() ? 0 : 4);
        int left = 58 + metrics.height();
        if (flip && categoricalX) {
            int labelWidth = 0;
            for (const QString& category : xCategories)
                labelWidth = std::max(labelWidth,
                                      metrics.horizontalAdvance(category));
            left = std::max(left, labelWidth + 16);
        }
        if (!flip && categoricalY) {
            int labelWidth = 0;
            for (const QString& category : yCategories)
                labelWidth = std::max(labelWidth,
                                      metrics.horizontalAdvance(category));
            left = std::max(left, labelWidth + 16);
        }
        QJsonValue legendPositionSetting =
            labs.value(QStringLiteral("legendPosition"));
        if (legendPositionSetting.isUndefined())
            legendPositionSetting =
                labs.value(QStringLiteral("legend.position"));
        bool legendInside = false;
        double legendAnchorX = 1.0;
        double legendAnchorY = 1.0;
        if (legendPositionSetting.isArray()) {
            const QJsonArray values = legendPositionSetting.toArray();
            if (values.size() >= 2 && values.at(0).isDouble() &&
                values.at(1).isDouble()) {
                legendInside = true;
                legendAnchorX = std::clamp(values.at(0).toDouble(), 0.0, 1.0);
                legendAnchorY = std::clamp(values.at(1).toDouble(), 0.0, 1.0);
            }
        }
        double legendJustX = 0.5;
        double legendJustY = 0.5;
        const QJsonValue justification =
            labs.value(QStringLiteral("legend.justification"));
        if (justification.isArray()) {
            const QJsonArray values = justification.toArray();
            if (values.size() >= 1)
                legendJustX =
                    std::clamp(values.at(0).toDouble(), 0.0, 1.0);
            if (values.size() >= 2)
                legendJustY =
                    std::clamp(values.at(1).toDouble(), 0.0, 1.0);
        } else if (justification.isDouble()) {
            legendJustX = legendJustY =
                std::clamp(justification.toDouble(), 0.0, 1.0);
        }
        const QString legendPosition = legendInside
            ? QStringLiteral("inside")
            : legendPositionSetting.toString();
        const bool showLegend = anyShowLegend &&
            legendPosition != QLatin1String("none");
        const bool identityScale =
            scale.value(QStringLiteral("type")).toString() ==
            QLatin1String("identity");
        const bool identitySize =
            sizeScale.value(QStringLiteral("type")).toString() ==
            QLatin1String("identity");
        const bool identityAlpha =
            alphaScale.value(QStringLiteral("type")).toString() ==
            QLatin1String("identity");
        const bool identityLineWidth =
            lineWidthScale.value(QStringLiteral("type")).toString() ==
            QLatin1String("identity");
        const bool manualSizeLegend =
            sizeScale.value(QStringLiteral("type")).toString() ==
            QLatin1String("manual");
        const bool manualAlphaLegend =
            alphaScale.value(QStringLiteral("type")).toString() ==
            QLatin1String("manual");
        const bool manualLineWidthLegend =
            lineWidthScale.value(QStringLiteral("type")).toString() ==
            QLatin1String("manual");
        const bool hasColorLegend = showLegend && !identityScale &&
            !guideDisabled(legendAesthetic) &&
            (continuousColor || legendGroups.size() > 1);
        const bool hasSizeLegend = showLegend && !identitySize &&
            !guideDisabled(QStringLiteral("size")) &&
            hasSizeScale && !sizeName.isEmpty();
        const bool hasAlphaLegend = showLegend && !identityAlpha &&
            !guideDisabled(QStringLiteral("alpha")) &&
            hasAlphaScale && !alphaName.isEmpty();
        const bool hasShapeLegend = showLegend &&
            !guideDisabled(QStringLiteral("shape")) &&
            hasShapeScale && !shapeName.isEmpty();
        const bool hasLineTypeLegend = showLegend &&
            !guideDisabled(QStringLiteral("linetype")) &&
            hasLineTypeScale && !linetypeName.isEmpty();
        const bool hasLineWidthLegend = showLegend && !identityLineWidth &&
            !guideDisabled(QStringLiteral("linewidth")) &&
            hasLineWidthScale && !lineWidthName.isEmpty();
        const bool hasCountLegend = showLegend &&
            !guideDisabled(QStringLiteral("count")) &&
            hasBin2d && haveBinCount;
        const bool hasLegendContent =
            showLegend && (hasColorLegend || hasSizeLegend ||
                           hasAlphaLegend || hasShapeLegend ||
                           hasLineTypeLegend || hasLineWidthLegend ||
                           hasCountLegend);
        const bool legendBottom =
            hasLegendContent && legendPosition == QLatin1String("bottom");
        const bool legendTop =
            hasLegendContent && legendPosition == QLatin1String("top");
        const bool legendLeft =
            hasLegendContent && legendPosition == QLatin1String("left");
        const bool horizontalLegend = legendBottom || legendTop;
        const bool directionHorizontal =
            labs.value(QStringLiteral("legend.direction"))
                .toString().compare(QLatin1String("horizontal"),
                                    Qt::CaseInsensitive) == 0;
        const bool keyLayoutHorizontal =
            horizontalLegend || directionHorizontal;
        const int legendGap = std::clamp(
            labs.value(QStringLiteral("legendSpacing")).toInt(8), 0, 40);
        const int legendPanel = legendInside
            ? qMin(180, size.width() / 3)
            : qMin(140, size.width() / 3);
        int right = 12;
        int legendColumns = 1;
        int legendRows = 0;
        int legendEntryWidth = 0;
        if (hasColorLegend && !continuousColor) {
            const int count = std::min(8, int(legendGroups.size()));
            for (int i = 0; i < count; ++i)
                legendEntryWidth = std::max(
                    legendEntryWidth,
                    metrics.horizontalAdvance(legendGroups[i]) + 18);
            legendRows = count;
            if (keyLayoutHorizontal) {
                const int available = horizontalLegend
                    ? size.width() - left - right : legendPanel;
                legendColumns =
                    std::max(1, available / std::max(1, legendEntryWidth));
                legendRows = (count + legendColumns - 1) / legendColumns;
            }
            const int forcedColumns =
                colorGuide.value(QStringLiteral("ncol")).toInt(0);
            const int forcedRows =
                colorGuide.value(QStringLiteral("nrow")).toInt(0);
            if (forcedColumns > 0) {
                legendColumns = std::max(1, forcedColumns);
                legendRows = (count + legendColumns - 1) / legendColumns;
            } else if (forcedRows > 0) {
                legendRows = std::max(1, forcedRows);
                legendColumns = (count + legendRows - 1) / legendRows;
            }
        }
        if (hasLegendContent) {
            if (!horizontalLegend && !legendLeft && !legendInside)
                right = legendPanel;
            if (legendLeft) left += legendPanel;
        }
        left += marginLeft;
        right += marginRight;
        const bool hasSecondaryY =
            yScaleSpec.contains(QStringLiteral("secAxis")) &&
            yScaleSpec.value(QStringLiteral("secAxis")).toDouble() != 0.0;
        const bool hasSecondaryX =
            xScaleSpec.contains(QStringLiteral("secAxis")) &&
            xScaleSpec.value(QStringLiteral("secAxis")).toDouble() != 0.0;
        const bool secondaryRight =
            (hasSecondaryY && !flip) || (hasSecondaryX && flip);
        const bool secondaryTop =
            (hasSecondaryY && flip) || (hasSecondaryX && !flip);
        const int secondarySpace = secondaryRight ? 72 : 0;
        if (secondaryRight) right += secondarySpace;
        const QString secondaryTopTitle = hasSecondaryX && !flip
            ? xScaleSpec.value(QStringLiteral("secTitle")).toString()
            : (hasSecondaryY && flip
                   ? yScaleSpec.value(QStringLiteral("secTitle")).toString()
                   : QString());
        const int secondaryTopSpace = secondaryTop
            ? (metrics.height() + 6 +
               (secondaryTopTitle.isEmpty() ? 0 : metrics.height() + 4))
            : 0;
        double sizeLegendMax = 8.0;
        for (const QJsonValue& entry :
             spec.value(QStringLiteral("layers")).toArray()) {
            const QJsonObject layer = entry.toObject();
            const QString geom =
                layer.value(QStringLiteral("geom")).toString();
            if (geom != QLatin1String("point") &&
                geom != QLatin1String("jitter"))
                continue;
            const double configured = layer.value(QStringLiteral("params"))
                                          .toObject()
                                          .value(QStringLiteral("size"))
                                          .toDouble(0.0);
            if (configured > 0.0)
                sizeLegendMax = std::max(sizeLegendMax, configured);
        }
        QString sizeLegendTitle = labs.value(QStringLiteral("size")).toString();
        if (sizeLegendTitle.isEmpty()) sizeLegendTitle = sizeName;
        sizeLegendTitle = guideTitle(QStringLiteral("size"), sizeLegendTitle);
        QString alphaLegendTitle =
            labs.value(QStringLiteral("alpha")).toString();
        if (alphaLegendTitle.isEmpty()) alphaLegendTitle = alphaName;
        alphaLegendTitle =
            guideTitle(QStringLiteral("alpha"), alphaLegendTitle);
        QString shapeLegendTitle =
            labs.value(QStringLiteral("shape")).toString();
        if (shapeLegendTitle.isEmpty()) shapeLegendTitle = shapeName;
        shapeLegendTitle =
            guideTitle(QStringLiteral("shape"), shapeLegendTitle);
        QString lineTypeLegendTitle =
            labs.value(QStringLiteral("linetype")).toString();
        if (lineTypeLegendTitle.isEmpty()) lineTypeLegendTitle = linetypeName;
        lineTypeLegendTitle =
            guideTitle(QStringLiteral("linetype"), lineTypeLegendTitle);
        double lineWidthLegendMax = 0.0;
        for (const QJsonValue& entry :
             spec.value(QStringLiteral("layers")).toArray()) {
            const double configured =
                entry.toObject().value(QStringLiteral("params")).toObject()
                    .value(QStringLiteral("linewidth")).toDouble(0.0);
            lineWidthLegendMax = std::max(lineWidthLegendMax, configured);
        }
        QString lineWidthLegendTitle =
            labs.value(QStringLiteral("linewidth")).toString();
        if (lineWidthLegendTitle.isEmpty()) lineWidthLegendTitle = lineWidthName;
        lineWidthLegendTitle =
            guideTitle(QStringLiteral("linewidth"), lineWidthLegendTitle);
        QString countLegendTitle =
            labs.value(QStringLiteral("count")).toString();
        if (countLegendTitle.isEmpty())
            countLegendTitle = QStringLiteral("Count");
        countLegendTitle =
            guideTitle(QStringLiteral("count"), countLegendTitle);
        int shapeColumns = 1;
        int shapeRows = 0;
        int shapeEntryWidth = 0;
        if (hasShapeLegend) {
            const int count = std::min(8, int(shapeLabels.size()));
            for (int i = 0; i < count; ++i)
                shapeEntryWidth = std::max(
                    shapeEntryWidth,
                    metrics.horizontalAdvance(shapeLabels[i]) + 22);
            if (keyLayoutHorizontal) {
                const int available = horizontalLegend
                    ? size.width() - left - right : legendPanel;
                shapeColumns =
                    std::max(1, available / std::max(1, shapeEntryWidth));
                shapeRows = (count + shapeColumns - 1) / shapeColumns;
            }
        }
        int lineTypeColumns = 1;
        int lineTypeRows = 0;
        int lineTypeEntryWidth = 0;
        if (hasLineTypeLegend) {
            const int count = std::min(8, int(lineTypeLabels.size()));
            for (int i = 0; i < count; ++i)
                lineTypeEntryWidth = std::max(
                    lineTypeEntryWidth,
                    metrics.horizontalAdvance(lineTypeLabels[i]) + 34);
            if (keyLayoutHorizontal) {
                const int available = horizontalLegend
                    ? size.width() - left - right : legendPanel;
                lineTypeColumns = std::max(
                    1, available / std::max(1, lineTypeEntryWidth));
                lineTypeRows =
                    (count + lineTypeColumns - 1) / lineTypeColumns;
            }
        }
        const int legendTitleHeight =
            (hasColorLegend && !legendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        qnesto::sdk::ScaleExtension* colorScaleExtension = hasColorLegend
            ? findScaleExtension(
                  scale.value(QStringLiteral("extension")).toString())
            : nullptr;
        const bool customColorGuide =
            colorScaleExtension && colorScaleExtension->paintsGuide();
        int customGuideHeight = 0;
        if (customColorGuide)
            customGuideHeight = std::max(
                20, int(std::ceil(
                        colorScaleExtension->guideSize(scale).height())));
        const int colorContentHeight = !hasColorLegend
            ? 0
            : (customColorGuide
                   ? customGuideHeight
                   : (continuousColor
                          ? 10 + metrics.height() + 8
                          : (keyLayoutHorizontal
                                 ? legendRows * (metrics.height() + 3) + 6
                                 : std::min(8, int(legendGroups.size())) *
                                           (metrics.height() + 3) + 6)));
        const int colorBlockHeight =
            hasColorLegend ? legendTitleHeight + colorContentHeight : 0;
        const int sizeTitleHeight =
            (hasSizeLegend && !sizeLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int manualSizeCount = manualSizeLegend
            ? std::min(8, int(sizeScale.value(QStringLiteral("values"))
                                  .toArray().size()))
            : 0;
        const int sizeContentHeight = !hasSizeLegend
            ? 0
            : (manualSizeLegend
                   ? manualSizeCount * (metrics.height() + 3) + 6
                   : (horizontalLegend
                          ? metrics.height() + 6
                          : 3 * (metrics.height() + 3) + 6));
        const int sizeBlockHeight =
            hasSizeLegend ? sizeTitleHeight + sizeContentHeight : 0;
        const int alphaTitleHeight =
            (hasAlphaLegend && !alphaLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int manualAlphaCount = manualAlphaLegend
            ? std::min(8, int(alphaScale.value(QStringLiteral("values"))
                                  .toArray().size()))
            : 0;
        const int alphaContentHeight = !hasAlphaLegend
            ? 0
            : (manualAlphaLegend
                   ? manualAlphaCount * (metrics.height() + 3) + 6
                   : (horizontalLegend
                          ? metrics.height() + 6
                          : 3 * (metrics.height() + 3) + 6));
        const int alphaBlockHeight =
            hasAlphaLegend ? alphaTitleHeight + alphaContentHeight : 0;
        const int shapeTitleHeight =
            (hasShapeLegend && !shapeLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int shapeContentHeight = !hasShapeLegend
            ? 0
            : (keyLayoutHorizontal
                   ? shapeRows * (metrics.height() + 3) + 6
                   : std::min(8, int(shapeLabels.size())) *
                             (metrics.height() + 3) + 6);
        const int shapeBlockHeight =
            hasShapeLegend ? shapeTitleHeight + shapeContentHeight : 0;
        const int lineTypeTitleHeight =
            (hasLineTypeLegend && !lineTypeLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int lineTypeContentHeight = !hasLineTypeLegend
            ? 0
            : (keyLayoutHorizontal
                   ? lineTypeRows * (metrics.height() + 3) + 6
                   : std::min(8, int(lineTypeLabels.size())) *
                             (metrics.height() + 3) + 6);
        const int lineTypeBlockHeight =
            hasLineTypeLegend
                ? lineTypeTitleHeight + lineTypeContentHeight : 0;
        const int lineWidthTitleHeight =
            (hasLineWidthLegend && !lineWidthLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int manualLineWidthCount = manualLineWidthLegend
            ? std::min(8, int(lineWidthScale.value(QStringLiteral("values"))
                                  .toArray().size()))
            : 0;
        const int lineWidthContentHeight = !hasLineWidthLegend
            ? 0
            : (manualLineWidthLegend
                   ? manualLineWidthCount * (metrics.height() + 3) + 6
                   : (horizontalLegend
                          ? metrics.height() + 6
                          : 3 * (metrics.height() + 3) + 6));
        const int lineWidthBlockHeight =
            hasLineWidthLegend
                ? lineWidthTitleHeight + lineWidthContentHeight : 0;
        const bool hasPriorLegend =
            hasColorLegend || hasSizeLegend || hasAlphaLegend;
        const bool hasPriorForCount =
            hasPriorLegend || hasShapeLegend || hasLineTypeLegend ||
            hasLineWidthLegend;
        const int countTitleHeight =
            (hasCountLegend && !countLegendTitle.isEmpty())
                ? metrics.height() + 3 : 0;
        const int countContentHeight = !hasCountLegend
            ? 0
            : (horizontalLegend ? 10 + metrics.height() + 8 : 78);
        const int countBlockHeight =
            hasCountLegend ? countTitleHeight + countContentHeight : 0;
        const int legendHeight = colorBlockHeight +
            ((hasColorLegend && hasSizeLegend) ? legendGap : 0) + sizeBlockHeight +
            (((hasColorLegend || hasSizeLegend) && hasAlphaLegend) ? legendGap : 0) +
            alphaBlockHeight +
            ((hasPriorLegend && hasShapeLegend) ? legendGap : 0) + shapeBlockHeight +
            (((hasPriorLegend || hasShapeLegend) && hasLineTypeLegend)
                 ? legendGap : 0) + lineTypeBlockHeight +
            (((hasPriorLegend || hasShapeLegend || hasLineTypeLegend) &&
              hasLineWidthLegend) ? legendGap : 0) + lineWidthBlockHeight +
            ((hasPriorForCount && hasCountLegend) ? legendGap : 0) + countBlockHeight;
        bool rotateXLabels = false;
        int categoryLabelWidth = 0;
        if (categoricalX && !flip && !xCategories.isEmpty()) {
            for (const QString& category : xCategories)
                categoryLabelWidth = std::max(
                    categoryLabelWidth, metrics.horizontalAdvance(category));
            const int available = size.width() - left - right;
            const int slot = available / int(xCategories.size());
            rotateXLabels = slot > 0 && categoryLabelWidth > slot * 9 / 10;
        }
        int bottom = 16 + 2 * metrics.height();
        if (rotateXLabels)
            bottom += std::min(70, categoryLabelWidth / 2 + 10);
        const int layoutXAngle =
            guideAxisAngle != 0 ? guideAxisAngle : axisTextAngle;
        if (layoutXAngle != 0 && !flip) {
            const double radians =
                std::abs(layoutXAngle) * 3.14159265358979 / 180.0;
            const int labelWidth = categoryLabelWidth > 0
                ? categoryLabelWidth : 50;
            bottom += std::min(80, int(std::sin(radians) * labelWidth) + 14);
        } else if (guideNodge > 1 && !flip) {
            bottom += (guideNodge - 1) * (metrics.height() + 2);
        }
        if (legendBottom) bottom += legendHeight + 4;
        if (!caption.isEmpty()) bottom += metrics.height() + 4;
        bottom += marginBottom;
        int top = topBase;
        if (legendTop) top += legendHeight + 4;
        if (secondaryTop) top += secondaryTopSpace;
        QRectF plot(left, top, size.width() - left - right,
                    size.height() - top - bottom);
        if (fixedAspect && xMax > xMin && yMax > yMin) {
            const double ratio = std::max(
                0.01, labs.value(QStringLiteral("fixedRatio")).toDouble(1.0));
            const double desiredHeight =
                plot.width() * ratio * (mapYMax - mapYMin) /
                (mapXMax - mapXMin);
            const double desiredWidth =
                plot.height() * (mapXMax - mapXMin) /
                (ratio * (mapYMax - mapYMin));
            if (desiredHeight <= plot.height()) {
                plot.moveTop(plot.top() + (plot.height() - desiredHeight) / 2.0);
                plot.setHeight(desiredHeight);
            } else {
                plot.moveLeft(plot.left() + (plot.width() - desiredWidth) / 2.0);
                plot.setWidth(desiredWidth);
            }
        }
        if (plot.width() < 30 || plot.height() < 30)
            return fail(QStringLiteral("ggnative: panel too small"));
        lastPanel_ = plot;
        lastPanelSize_ = size;
        lastPolar_ = polar;
        lastFlip_ = flip;
        lastXReverse_ = xReverse;
        lastYReverse_ = yReverse;
        lastCategoricalX_ = categoricalX;
        lastCategoricalY_ = categoricalY;
        lastXDate_ = xDate;
        lastYDate_ = yDate;
        lastCoordXKind_ = coordXKind;
        lastCoordYKind_ = coordYKind;
        lastXTransKind_ = xTransKind;
        lastYTransKind_ = yTransKind;
        lastXMin_ = mapXMin;
        lastXMax_ = mapXMax;
        lastYMin_ = mapYMin;
        lastYMax_ = mapYMax;
        lastXName_ = xName;
        lastYName_ = yName;
        lastXCategories_ = xCategories;
        lastYCategories_ = yCategories;
        if (grayTheme) {
            if (polar) painter.setBrush(QColor("#EBEBEB")),
                painter.setPen(Qt::NoPen), painter.drawEllipse(plot);
            else painter.fillRect(plot, QColor("#EBEBEB"));
        }
        if (lightTheme) {
            if (polar) painter.setBrush(QColor("#FFFFFF")),
                painter.setPen(Qt::NoPen), painter.drawEllipse(plot);
            else painter.fillRect(plot, QColor("#FFFFFF"));
        }
        if (havePanelBackground) {
            if (polar) painter.setBrush(panelBackground),
                painter.setPen(Qt::NoPen), painter.drawEllipse(plot);
            else painter.fillRect(plot, panelBackground);
        }
        const int axisInkX = legendLeft ? legendPanel : 0;
        auto ax = [&](double x) {
            const double t = (x - mapXMin) / (mapXMax - mapXMin);
            return xReverse ? plot.right() - t * plot.width()
                            : plot.left() + t * plot.width();
        };
        auto ay = [&](double y) {
            const double t = (y - mapYMin) / (mapYMax - mapYMin);
            return yReverse ? plot.top() + t * plot.height()
                            : plot.bottom() - t * plot.height();
        };
        auto fx = [&](double x) {
            const double t = (x - mapXMin) / (mapXMax - mapXMin);
            return xReverse ? plot.top() + t * plot.height()
                            : plot.bottom() - t * plot.height();
        };
        auto fy = [&](double y) {
            const double t = (y - mapYMin) / (mapYMax - mapYMin);
            return yReverse ? plot.right() - t * plot.width()
                            : plot.left() + t * plot.width();
        };
        auto mx = [&](double x) { return flip ? fx(x) : ax(x); };
        auto my = [&](double y) { return flip ? fy(y) : ay(y); };
        auto at = [&](double x, double y) {
            const double tx =
                coordXKind != 0 ? transform(x, coordXKind) : x;
            const double ty =
                coordYKind != 0 ? transform(y, coordYKind) : y;
            return flip ? QPointF(fy(ty), fx(tx))
                        : QPointF(ax(tx), ay(ty));
        };

        // Shaded reference regions under/above geom_hline and left/right of
        // geom_vline. Global defaults live in theme(hline.below/above,
        // vline.left/right); a layer can override with below_fill/below_alpha
        // (or above_fill/above_alpha, left_fill/left_alpha, right_fill/
        // right_alpha). Drawn before the grid and data layers.
        if (!polar) {
            auto readRegionStyle = [&](const QJsonValue& value, QColor* color,
                                       double* alpha) {
                if (value.isUndefined() || value.isNull()) return false;
                bool found = false;
                const QColor c = elementColor(value, &found);
                if (!found) return false;
                *color = c;
                *alpha = 1.0;
                if (value.isObject()) {
                    const QJsonObject object = value.toObject();
                    if (object.contains(QStringLiteral("alpha")))
                        *alpha = std::clamp(
                            object.value(QStringLiteral("alpha")).toDouble(1.0),
                            0.0, 1.0);
                }
                return true;
            };
            auto resolveRegion = [&](const QJsonObject& params,
                                     const QString& fillKey,
                                     const QString& alphaKey,
                                     const QString& themeKey,
                                     QColor* color, double* alpha) {
                QColor themeColor;
                double themeAlpha = 1.0;
                const bool haveTheme = readRegionStyle(
                    themeLabs.value(themeKey), &themeColor, &themeAlpha);
                const QString fillText =
                    params.value(fillKey).toString().trimmed();
                if (params.contains(fillKey)) {
                    if (fillText.isEmpty() ||
                        fillText.compare(QLatin1String("none"),
                                         Qt::CaseInsensitive) == 0)
                        return false;
                    const QColor local(fillText);
                    if (!local.isValid()) return false;
                    *color = local;
                    *alpha = params.contains(alphaKey)
                                 ? std::clamp(
                                       params.value(alphaKey).toDouble(1.0),
                                       0.0, 1.0)
                                 : (haveTheme ? themeAlpha : 1.0);
                    return *alpha > 0.0;
                }
                if (!haveTheme) return false;
                *color = themeColor;
                *alpha = params.contains(alphaKey)
                             ? std::clamp(params.value(alphaKey).toDouble(themeAlpha),
                                          0.0, 1.0)
                             : themeAlpha;
                return *alpha > 0.0;
            };
            auto addShade = [&](const QRectF& rect, const QColor& color,
                                double alpha) {
                if (!(alpha > 0.0) || !color.isValid()) return;
                QColor fill = color;
                fill.setAlphaF(std::clamp(alpha, 0.0, 1.0));
                painter.fillRect(rect.intersected(plot), fill);
            };
            painter.save();
            painter.setClipRect(plot);
            const QJsonArray shadeLayers = spec.value(QStringLiteral("layers")).toArray();
            for (const QJsonValue& entry : shadeLayers) {
                const QJsonObject layer = entry.toObject();
                const QString geom = layer.value(QStringLiteral("geom")).toString();
                const QJsonObject params = layer.value(QStringLiteral("params")).toObject();
                if (geom == QLatin1String("hline")) {
                    const double raw = params.value(QStringLiteral("yintercept")).toDouble();
                    if ((yTransKind == 1 || yTransKind == 2) && raw <= 0.0) continue;
                    const double value = transform(raw, yTransKind);
                    const double ty = coordYKind != 0 ? transform(value, coordYKind) : value;
                    if (!(mapYMax != mapYMin)) continue;
                    const double t = (ty - mapYMin) / (mapYMax - mapYMin);
                    const double linePixel = flip
                        ? (yReverse ? plot.right() - t * plot.width()
                                    : plot.left() + t * plot.width())
                        : (yReverse ? plot.top() + t * plot.height()
                                    : plot.bottom() - t * plot.height());
                    QColor color;
                    double alpha = 1.0;
                    const QRectF belowRect = flip
                        ? QRectF(yReverse ? linePixel : plot.left(), plot.top(),
                                 yReverse ? plot.right() - linePixel
                                          : linePixel - plot.left(),
                                 plot.height())
                        : QRectF(plot.left(), linePixel, plot.width(),
                                 plot.bottom() - linePixel);
                    const QRectF aboveRect = flip
                        ? QRectF(yReverse ? plot.left() : linePixel, plot.top(),
                                 yReverse ? linePixel - plot.left()
                                          : plot.right() - linePixel,
                                 plot.height())
                        : QRectF(plot.left(), plot.top(), plot.width(),
                                 linePixel - plot.top());
                    if (resolveRegion(params, QStringLiteral("below_fill"),
                                      QStringLiteral("below_alpha"),
                                      QStringLiteral("hline.below"),
                                      &color, &alpha))
                        addShade(belowRect, color, alpha);
                    if (resolveRegion(params, QStringLiteral("above_fill"),
                                      QStringLiteral("above_alpha"),
                                      QStringLiteral("hline.above"),
                                      &color, &alpha))
                        addShade(aboveRect, color, alpha);
                } else if (geom == QLatin1String("vline")) {
                    const double raw = params.value(QStringLiteral("xintercept")).toDouble();
                    if ((xTransKind == 1 || xTransKind == 2) && raw <= 0.0) continue;
                    const double value = transform(raw, xTransKind);
                    const double tx = coordXKind != 0 ? transform(value, coordXKind) : value;
                    if (!(mapXMax != mapXMin)) continue;
                    const double t = (tx - mapXMin) / (mapXMax - mapXMin);
                    const double linePixel = flip
                        ? (xReverse ? plot.bottom() - t * plot.height()
                                    : plot.top() + t * plot.height())
                        : (xReverse ? plot.right() - t * plot.width()
                                    : plot.left() + t * plot.width());
                    QColor color;
                    double alpha = 1.0;
                    const QRectF leftRect = flip
                        ? QRectF(plot.left(), linePixel, plot.width(),
                                 plot.bottom() - linePixel)
                        : QRectF(plot.left(), plot.top(),
                                 linePixel - plot.left(), plot.height());
                    const QRectF rightRect = flip
                        ? QRectF(plot.left(), plot.top(), plot.width(),
                                 linePixel - plot.top())
                        : QRectF(linePixel, plot.top(),
                                 plot.right() - linePixel, plot.height());
                    if (resolveRegion(params, QStringLiteral("left_fill"),
                                      QStringLiteral("left_alpha"),
                                      QStringLiteral("vline.left"),
                                      &color, &alpha))
                        addShade(leftRect, color, alpha);
                    if (resolveRegion(params, QStringLiteral("right_fill"),
                                      QStringLiteral("right_alpha"),
                                      QStringLiteral("vline.right"),
                                      &color, &alpha))
                        addShade(rightRect, color, alpha);
                }
            }
            painter.restore();
        }
        lastHitPoints_.clear();
        if (!polar) {
            for (const Point& point : prepared.points) {
                HitPoint hit;
                hit.screen = at(point.x, point.y);
                hit.x = point.x;
                hit.y = point.y;
                hit.row = point.sourceRow;
                lastHitPoints_ << hit;
            }
        }
        auto polarAngleAt = [&](double theta) {
            const bool thetaIsY = polarTheta == QLatin1String("y");
            const double lo = thetaIsY ? yMin : xMin;
            const double hi = thetaIsY ? yMax : xMax;
            const double span = hi - lo;
            const double t = span == 0.0 ? 0.0 : (theta - lo) / span;
            return polarStart +
                   polarDirection * t * polarEnd * M_PI / 180.0;
        };
        auto polarRadiusAt = [&](double value) {
            const bool thetaIsY = polarTheta == QLatin1String("y");
            const double lo = thetaIsY ? xMin : yMin;
            const double hi = thetaIsY ? xMax : yMax;
            const double span = hi - lo;
            double t = span == 0.0 ? 0.0 : (value - lo) / span;
            t = polarInnerRadius + (1.0 - polarInnerRadius) * t;
            return t * std::min(plot.width(), plot.height()) / 2.0;
        };
        auto polarAt = [&](double x, double y) {
            const bool thetaIsY = polarTheta == QLatin1String("y");
            const double angle = polarAngleAt(thetaIsY ? y : x);
            const double radiusValue = polarRadiusAt(thetaIsY ? x : y);
            return QPointF(plot.center().x() + radiusValue * std::sin(angle),
                           plot.center().y() - radiusValue * std::cos(angle));
        };
        const QJsonArray sizeRange =
            sizeScale.value(QStringLiteral("range")).toArray();
        const bool haveSizeRange =
            sizeRange.size() >= 2 && sizeRange.at(1).toDouble() > 0.0;
        const double scaleDiameterMin =
            haveSizeRange ? std::max(0.5, sizeRange.at(0).toDouble()) : 0.0;
        const double scaleDiameterMax =
            haveSizeRange ? sizeRange.at(1).toDouble() : 0.0;
        const QJsonArray sizeLimits =
            sizeScale.value(QStringLiteral("limits")).toArray();
        const bool haveSizeLimits = sizeLimits.size() >= 2;
        const double sizeLimitLow =
            haveSizeLimits ? sizeLimits.at(0).toDouble() : sizeMinimum;
        const double sizeLimitHigh =
            haveSizeLimits ? sizeLimits.at(1).toDouble() : sizeMaximum;
        auto sizeRadius = [&](double value, double configured) {
            double maximumDiameter = configured > 0.0 ? configured : 8.0;
            double minimumDiameter =
                std::max(1.5, maximumDiameter * 0.4);
            if (haveSizeRange) {
                minimumDiameter = scaleDiameterMin;
                maximumDiameter = scaleDiameterMax;
            }
            const double low = haveSizeLimits
                ? std::min(sizeLimitLow, sizeLimitHigh) : sizeMinimum;
            const double high = haveSizeLimits
                ? std::max(sizeLimitLow, sizeLimitHigh) : sizeMaximum;
            double t = high > low ? (value - low) / (high - low) : 0.5;
            t = std::clamp(t, 0.0, 1.0);
            return (minimumDiameter +
                    (maximumDiameter - minimumDiameter) * std::sqrt(t)) / 2.0;
        };
        const QJsonArray alphaRange =
            alphaScale.value(QStringLiteral("range")).toArray();
        const bool haveAlphaRange = alphaRange.size() >= 2;
        const double alphaRangeLow = haveAlphaRange
            ? std::clamp(alphaRange.at(0).toDouble(), 0.0, 1.0) : 0.1;
        const double alphaRangeHigh = haveAlphaRange
            ? std::clamp(alphaRange.at(1).toDouble(), 0.0, 1.0) : 1.0;
        const QJsonArray alphaLimits =
            alphaScale.value(QStringLiteral("limits")).toArray();
        const bool haveAlphaLimits = alphaLimits.size() >= 2;
        const double alphaLimitLow = haveAlphaLimits
            ? alphaLimits.at(0).toDouble() : alphaMinimum;
        const double alphaLimitHigh = haveAlphaLimits
            ? alphaLimits.at(1).toDouble() : alphaMaximum;
        auto alphaLevel = [&](double value) {
            const double low = haveAlphaLimits
                ? std::min(alphaLimitLow, alphaLimitHigh) : alphaMinimum;
            const double high = haveAlphaLimits
                ? std::max(alphaLimitLow, alphaLimitHigh) : alphaMaximum;
            double t = high > low ? (value - low) / (high - low) : 0.5;
            t = std::clamp(t, 0.0, 1.0);
            return alphaRangeLow + (alphaRangeHigh - alphaRangeLow) * t;
        };
        auto pointAlpha = [&](const Point& point, double layerAlpha) {
            if (!point.hasAlpha) return layerAlpha;
            return std::clamp(layerAlpha * alphaLevel(point.alphaValue),
                              0.02, 1.0);
        };
        auto pointColor = [&](const Point& point) {
            if (continuousColor && point.hasColor)
                return gradientColor(point.colorValue, colorMinimum, colorMaximum, scale);
            return palette[(point.group < 0 ? 0 : point.group) % palette.size()];
        };

        QVector<double> xTicks;
        QStringList xTickLabels;
        auto binnedTicks = [&](const QJsonObject& scaleSpec, bool date,
                               int kind, double lo, double hi,
                               QVector<double>* ticks,
                               QStringList* labels) {
            const int bins = std::clamp(
                scaleSpec.value(QStringLiteral("bins")).toInt(10), 1, 50);
            QVector<double> edges;
            const QJsonArray breaks =
                scaleSpec.value(QStringLiteral("breaks")).toArray();
            if (breaks.size() >= 2) {
                for (const QJsonValue& value : breaks) {
                    double edge = 0.0;
                    const bool ok = date ? dateDays(value, &edge)
                                         : number(value, &edge);
                    if (!ok) continue;
                    edges << transform(edge, kind);
                }
            }
            if (edges.size() < 2) {
                edges.clear();
                for (int i = 0; i <= bins; ++i)
                    edges << lo + (hi - lo) * double(i) / double(bins);
            }
            const QJsonArray configured =
                scaleSpec.value(QStringLiteral("labels")).toArray();
            const int edgeBins = std::max(1, int(edges.size()) - 1);
            auto dateBinLabel = [](double low, double high) {
                const double width = high - low;
                const QDate middle =
                    QDate::fromJulianDay(qRound64((low + high) / 2.0));
                if (!middle.isValid())
                    return QString::number((low + high) / 2.0, 'f', 0);
                if (width >= 300.0)
                    return middle.toString(QStringLiteral("yyyy"));
                if (width >= 25.0)
                    return middle.toString(QStringLiteral("yyyy-MM"));
                return middle.toString(QStringLiteral("yyyy-MM-dd"));
            };
            for (int i = 0; i < edgeBins; ++i) {
                ticks->append((edges[i] + edges[i + 1]) / 2.0);
                if (configured.size() == edgeBins) {
                    labels->append(configured.at(i).toString());
                } else if (date) {
                    labels->append(dateBinLabel(edges[i], edges[i + 1]));
                } else {
                    labels->append(
                        axisText(edges[i], kind, hi - lo) +
                        QStringLiteral("–") +
                        axisText(edges[i + 1], kind, hi - lo));
                }
            }
        };
        if (xBinned) {
            binnedTicks(xScaleSpec, xDate, xAxisKind, mapXMin, mapXMax,
                        &xTicks, &xTickLabels);
        } else if (categoricalX) {
            const QJsonArray configured = xScaleSpec.value(QStringLiteral("labels")).toArray();
            for (int i = 0; i < xCategories.size(); ++i) {
                xTicks << i;
                xTickLabels << (configured.size() == xCategories.size()
                                    ? configured.at(i).toString()
                                    : xCategories.at(i));
            }
        } else {
            xTicks = xDate ? dateTicks(xScaleSpec, mapXMin, mapXMax)
                           : ticksFor(xScaleSpec, xAxisKind, mapXMin,
                                      mapXMax);
        }
        QVector<double> yTicks;
        QStringList yTickLabels;
        if (yBinned) {
            binnedTicks(yScaleSpec, yDate, yAxisKind, mapYMin, mapYMax,
                        &yTicks, &yTickLabels);
        } else if (categoricalY) {
            const QJsonArray configured =
                yScaleSpec.value(QStringLiteral("labels")).toArray();
            for (int i = 0; i < yCategories.size(); ++i) {
                yTicks << i;
                yTickLabels << (configured.size() == yCategories.size()
                                    ? configured.at(i).toString()
                                    : yCategories.at(i));
            }
        } else {
            yTicks = yDate ? dateTicks(yScaleSpec, mapYMin, mapYMax)
                           : ticksFor(yScaleSpec, yAxisKind, mapYMin,
                                      mapYMax);
        }
        const QStringList xExtensionLabels =
            scaleExtensionLabels(xScaleSpec, xTicks, xTransKind);
        const QStringList yExtensionLabels =
            scaleExtensionLabels(yScaleSpec, yTicks, yTransKind);
        auto xTickText = [&](double tick) {
            const QJsonArray configured =
                xScaleSpec.value(QStringLiteral("labels")).toArray();
            const int index = xTicks.indexOf(tick);
            if (index >= 0 && index < configured.size())
                return configured.at(index).toString();
            if (index >= 0 && index < xExtensionLabels.size())
                return xExtensionLabels.at(index);
            if (xBinned) return xTickLabels.value(index);
            if (categoricalX) return xTickLabels.value(index);
            if (xDate) return dateLabel(tick, mapXMax - mapXMin, xScaleSpec);
            if (xScaleSpec.value(QStringLiteral("time")).toBool(false))
                return timeLabel(untransform(tick, xAxisKind),
                                 mapXMax - mapXMin);
            return axisText(tick, xAxisKind, mapXMax - mapXMin);
        };
        auto yTickText = [&](double tick) {
            const QJsonArray configured =
                yScaleSpec.value(QStringLiteral("labels")).toArray();
            const int index = yTicks.indexOf(tick);
            if (index >= 0 && index < configured.size())
                return configured.at(index).toString();
            if (index >= 0 && index < yExtensionLabels.size())
                return yExtensionLabels.at(index);
            if (yBinned) return yTickLabels.value(index);
            if (categoricalY) return yTickLabels.value(index);
            if (yDate) return dateLabel(tick, mapYMax - mapYMin, yScaleSpec);
            if (yScaleSpec.value(QStringLiteral("time")).toBool(false))
                return timeLabel(untransform(tick, yAxisKind),
                                 mapYMax - mapYMin);
            return axisText(tick, yAxisKind, mapYMax - mapYMin);
        };
        if (showMinorGrid && !polar) {
            painter.setPen(QPen(minorGrid.isValid() ? minorGrid : grid,
                                minorGridWidth, Qt::DotLine));
            if (!flip) {
                for (int i = 1; i < xTicks.size(); ++i) {
                    const double x = ax((xTicks[i - 1] + xTicks[i]) / 2.0);
                    painter.drawLine(QPointF(x, plot.top()),
                                     QPointF(x, plot.bottom()));
                }
                for (int i = 1; i < yTicks.size(); ++i) {
                    const double y = ay((yTicks[i - 1] + yTicks[i]) / 2.0);
                    painter.drawLine(QPointF(plot.left(), y),
                                     QPointF(plot.right(), y));
                }
            } else {
                for (int i = 1; i < xTicks.size(); ++i) {
                    const double y = fx((xTicks[i - 1] + xTicks[i]) / 2.0);
                    painter.drawLine(QPointF(plot.left(), y),
                                     QPointF(plot.right(), y));
                }
                for (int i = 1; i < yTicks.size(); ++i) {
                    const double x = fy((yTicks[i - 1] + yTicks[i]) / 2.0);
                    painter.drawLine(QPointF(x, plot.top()),
                                     QPointF(x, plot.bottom()));
                }
            }
        }
        QFont tickFont = font;
        if (axisTextSize > 0) tickFont.setPointSize(axisTextSize);
        const QString axisTextFamily =
            styleFamily(themeLabs.value(QStringLiteral("axis.text")));
        if (!axisTextFamily.isEmpty()) tickFont.setFamily(axisTextFamily);
        if (axisTextStyle.value(QStringLiteral("face")).toString() ==
            QLatin1String("bold"))
            tickFont.setBold(true);
        painter.setFont(tickFont);
        if (!flip) {
            for (double tick : yTicks) {
                if (tick < mapYMin || tick > mapYMax) continue;
                const double y = ay(tick);
                if (showYGrid) {
                    painter.setPen(QPen(yGrid, gridWidth, Qt::DotLine));
                    painter.drawLine(QPointF(plot.left(), y),
                                     QPointF(plot.right(), y));
                }
                painter.setPen(yTickInk);
                painter.drawText(QRectF(4 + axisInkX,
                                        y - metrics.height() / 2.0,
                                        std::max(8.0, plot.left() - 8.0 -
                                                          (4 + axisInkX)),
                                        metrics.height()),
                                 Qt::AlignRight | Qt::AlignVCenter,
                                 yTickText(tick));
            }
            QRectF lastXLabel;
            bool haveLastXLabel = false;
            int tickIndex = 0;
            for (double tick : xTicks) {
                if (tick < mapXMin || tick > mapXMax) continue;
                const int labelIndex = tickIndex++;
                const double x = ax(tick);
                if (showXGrid) {
                    painter.setPen(QPen(xGrid, gridWidth, Qt::DotLine));
                    painter.drawLine(QPointF(x, plot.top()),
                                     QPointF(x, plot.bottom()));
                }
                painter.setPen(xTickInk);
                const int xAngle = guideAxisAngle != 0
                    ? guideAxisAngle
                    : (axisTextAngle != 0
                           ? axisTextAngle : (rotateXLabels ? -45 : 0));
                const QString tickLabel = xTickText(tick);
                if (xAngle != 0) {
                    const int labelWidth = std::min(
                        160, metrics.horizontalAdvance(tickLabel) + 4);
                    painter.save();
                    painter.translate(x, plot.bottom() + 4);
                    painter.rotate(xAngle);
                    if (xAngle < 0)
                        painter.drawText(
                            QRectF(-labelWidth, 0, labelWidth,
                                   metrics.height()),
                            Qt::AlignRight | Qt::AlignTop, tickLabel);
                    else
                        painter.drawText(
                            QRectF(0, 0, labelWidth, metrics.height()),
                            Qt::AlignLeft | Qt::AlignTop, tickLabel);
                    painter.restore();
                } else {
                    const int dodgeRow = guideNodge > 1
                        ? labelIndex % guideNodge : 0;
                    const QRectF labelRect(
                        x - 50,
                        plot.bottom() + 4 +
                            dodgeRow * (metrics.height() + 2),
                        100, metrics.height());
                    if (guideCheckOverlap && haveLastXLabel &&
                        labelRect.intersects(lastXLabel))
                        continue;
                    lastXLabel = labelRect;
                    haveLastXLabel = true;
                    painter.drawText(labelRect,
                                     Qt::AlignHCenter | Qt::AlignTop,
                                     tickLabel);
                }
            }
        } else {
            for (double tick : xTicks) {
                if (tick < mapXMin || tick > mapXMax) continue;
                const double y = fx(tick);
                if (showXGrid) {
                    painter.setPen(QPen(xGrid, gridWidth, Qt::DotLine));
                    painter.drawLine(QPointF(plot.left(), y),
                                     QPointF(plot.right(), y));
                }
                painter.setPen(xTickInk);
                painter.drawText(QRectF(4 + axisInkX,
                                        y - metrics.height() / 2.0,
                                        std::max(8.0, plot.left() - 8.0 -
                                                          (4 + axisInkX)),
                                        metrics.height()),
                                 Qt::AlignRight | Qt::AlignVCenter,
                                 xTickText(tick));
            }
            for (double tick : yTicks) {
                if (tick < mapYMin || tick > mapYMax) continue;
                const double x = fy(tick);
                if (showYGrid) {
                    painter.setPen(QPen(yGrid, gridWidth, Qt::DotLine));
                    painter.drawLine(QPointF(x, plot.top()),
                                     QPointF(x, plot.bottom()));
                }
                painter.setPen(yTickInk);
                painter.drawText(QRectF(x - 50, plot.bottom() + 4,
                                        100, metrics.height()),
                                 Qt::AlignHCenter | Qt::AlignTop,
                                 yTickText(tick));
            }
        }
        if (showAxes && axisTickLength > 0) {
            painter.setPen(QPen(haveAxisTickColor ? axisTickColor : ink,
                                axisTickWidth));
            if (!flip) {
                if (showXTicks) for (double tick : xTicks) {
                    if (tick < mapXMin || tick > mapXMax) continue;
                    const double x = ax(tick);
                    painter.drawLine(QPointF(x, plot.bottom()),
                                     QPointF(x, plot.bottom() + axisTickLength));
                }
                if (showYTicks) for (double tick : yTicks) {
                    if (tick < mapYMin || tick > mapYMax) continue;
                    const double y = ay(tick);
                    painter.drawLine(QPointF(plot.left(), y),
                                     QPointF(plot.left() - axisTickLength, y));
                }
            } else {
                if (showYTicks) for (double tick : xTicks) {
                    if (tick < mapXMin || tick > mapXMax) continue;
                    const double y = fx(tick);
                    painter.drawLine(QPointF(plot.left(), y),
                                     QPointF(plot.left() - axisTickLength, y));
                }
                if (showXTicks) for (double tick : yTicks) {
                    if (tick < mapYMin || tick > mapYMax) continue;
                    const double x = fy(tick);
                    painter.drawLine(QPointF(x, plot.bottom()),
                                     QPointF(x, plot.bottom() + axisTickLength));
                }
            }
        }
        auto drawAxisSide = [&](bool visible, const QColor& color,
                                double width, const QPointF& a,
                                const QPointF& b) {
            if (!visible) return;
            painter.setPen(QPen(color.isValid() ? color : ink, width));
            painter.drawLine(a, b);
        };
        drawAxisSide(showBottomLine, bottomLineColor, bottomLineWidth,
                     plot.bottomLeft(), plot.bottomRight());
        drawAxisSide(showTopLine, topLineColor, topLineWidth,
                     plot.topLeft(), plot.topRight());
        drawAxisSide(showLeftLine, leftLineColor, leftLineWidth,
                     plot.topLeft(), plot.bottomLeft());
        drawAxisSide(showRightLine, rightLineColor, rightLineWidth,
                     plot.topRight(), plot.bottomRight());

        if (polar && polarGrid) {
            const QPointF center = plot.center();
            const bool thetaIsY = polarTheta == QLatin1String("y");
            const QVector<double>& radialTicks = thetaIsY ? xTicks : yTicks;
            const QVector<double>& angularTicks = thetaIsY ? yTicks : xTicks;
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(grid, gridWidth, Qt::DotLine));
            for (double tick : radialTicks) {
                const double radius = polarRadiusAt(tick);
                if (radius <= 0.0) continue;
                painter.drawEllipse(center, radius, radius);
            }
            for (double tick : angularTicks) {
                const double angle = polarAngleAt(tick);
                const double inner = polarInnerRadius *
                    std::min(plot.width(), plot.height()) / 2.0;
                const double outer =
                    std::min(plot.width(), plot.height()) / 2.0;
                painter.drawLine(
                    QPointF(center.x() + inner * std::sin(angle),
                            center.y() - inner * std::cos(angle)),
                    QPointF(center.x() + outer * std::sin(angle),
                            center.y() - outer * std::cos(angle)));
            }
        }
        LayerRenderState layerState;
        layerState.painter = &painter;
        layerState.plot = plot;
        layerState.points = points;
        layerState.layerPoints.clear();
        for (const LayerAes& layer : layerAes)
            layerState.layerPoints << layer.points;
        layerState.layerAes = layerAes;
        layerState.groups = groups;
        layerState.palette = palette;
        layerState.scale = scale;
        layerState.aes = spec.value(QStringLiteral("aes")).toObject();
        layerState.layers = spec.value(QStringLiteral("layers")).toArray();
        layerState.colorMinimum = colorMinimum;
        layerState.colorMaximum = colorMaximum;
        layerState.continuousColor = continuousColor;
        layerState.flip = flip;
        layerState.polar = polar;
        layerState.polarTheta = polarTheta;
        layerState.polarStart = polarStart;
        layerState.polarEnd = polarEnd;
        layerState.polarInnerRadius = polarInnerRadius;
        layerState.polarDirection = polarDirection;
        layerState.categoricalX = categoricalX;
        layerState.categoricalY = categoricalY;
        layerState.xDate = xDate;
        layerState.yDate = yDate;
        layerState.xReverse = xReverse;
        layerState.yReverse = yReverse;
        layerState.xTransKind = xTransKind;
        layerState.yTransKind = yTransKind;
        layerState.coordXKind = coordXKind;
        layerState.coordYKind = coordYKind;
        layerState.viewScale = std::clamp(
            labs.value(QStringLiteral("viewScale")).toDouble(1.0),
            0.2, 12.0);
        layerState.selectionActive =
            labs.value(QStringLiteral("selectionActive")).toBool(false);
        layerState.selectionRows.clear();
        for (const QJsonValue& row :
             labs.value(QStringLiteral("selectionRows")).toArray())
            layerState.selectionRows.insert(row.toInt());
        layerState.xMin = xMin;
        layerState.xMax = xMax;
        layerState.yMin = yMin;
        layerState.yMax = yMax;
        layerState.mapXMin = mapXMin;
        layerState.mapXMax = mapXMax;
        layerState.mapYMin = mapYMin;
        layerState.mapYMax = mapYMax;
        layerState.dataXMin = dataXMin;
        layerState.dataXMax = dataXMax;
        layerState.sizeMinimum = sizeMinimum;
        layerState.sizeMaximum = sizeMaximum;
        layerState.sizeScale = sizeScale;
        layerState.alphaMinimum = alphaMinimum;
        layerState.alphaMaximum = alphaMaximum;
        layerState.alphaScale = alphaScale;
        layerState.lineWidthScale = lineWidthScale;
        layerState.lineWidthMinimum = lineWidthMinimum;
        layerState.lineWidthMaximum = lineWidthMaximum;
        layerState.binGrids = binGrids;
        layerState.hexGrids = hexGrids;
        layerState.haveBinCount = haveBinCount;
        layerState.binCountMinimum = binCountMinimum;
        layerState.binCountMaximum = binCountMaximum;
        layerState.binColorScale = binColorScale;
        layerState.font = font;
        layerState.ink = ink;
        layerState.surfaceDark = surfaceDark;
        layerState.xName = xName;
        layerState.yName = yName;
        if (!paintLayers(layerState, error))
            return false;

        const QJsonArray annotations =
            spec.value(QStringLiteral("annotations")).toArray();
        if (!annotations.isEmpty()) {
            painter.save();
            painter.setClipRect(plot);
            for (const QJsonValue& entry : annotations) {
                const QJsonObject annotation = entry.toObject();
                const QString type =
                    annotation.value(QStringLiteral("type")).toString();
                if (type == QLatin1String("logticks")) {
                    const QString sides =
                        annotation.value(QStringLiteral("sides"))
                            .toString(QStringLiteral("bl"));
                    QColor tickColor(
                        annotation.value(QStringLiteral("color")).toString());
                    if (!tickColor.isValid()) tickColor = ink;
                    const double tickWidth = std::max(
                        0.2, annotation.value(QStringLiteral("linewidth"))
                                 .toDouble(0.8));
                    const double longLen =
                        annotation.value(QStringLiteral("long")).toDouble(6.0);
                    const double midLen =
                        annotation.value(QStringLiteral("mid")).toDouble(4.0);
                    const double shortLen =
                        annotation.value(QStringLiteral("short")).toDouble(2.0);
                    painter.setPen(QPen(tickColor, tickWidth));
                    auto drawLogTicks = [&](int kind, bool horizontal,
                                            bool lowSide, bool highSide) {
                        if (kind != 1 && kind != 3 && kind != 4) return;
                        const double lo = horizontal ? mapXMin : mapYMin;
                        const double hi = horizontal ? mapXMax : mapYMax;
                        const double loRaw = untransform(lo, kind);
                        const double hiRaw = untransform(hi, kind);
                        if (!(loRaw > 0.0) || !(hiRaw > 0.0)) return;
                        int startExponent =
                            int(std::floor(std::log10(loRaw)));
                        const int endExponent =
                            int(std::ceil(std::log10(hiRaw)));
                        for (int exponent = startExponent;
                             exponent <= endExponent; ++exponent) {
                            const double base = std::pow(10.0, exponent);
                            for (int multiplier = 1; multiplier < 10;
                                 ++multiplier) {
                                const double raw = base * multiplier;
                                if (raw < loRaw || raw > hiRaw) continue;
                                const double value = transform(raw, kind);
                                const double position =
                                    horizontal ? ax(value) : ay(value);
                                const double length = multiplier == 1
                                    ? longLen : (multiplier == 5
                                                     ? midLen : shortLen);
                                if (horizontal) {
                                    if (lowSide)
                                        painter.drawLine(
                                            QPointF(position, plot.bottom()),
                                            QPointF(position,
                                                    plot.bottom() + length));
                                    if (highSide)
                                        painter.drawLine(
                                            QPointF(position, plot.top()),
                                            QPointF(position,
                                                    plot.top() - length));
                                } else {
                                    if (lowSide)
                                        painter.drawLine(
                                            QPointF(plot.left(), position),
                                            QPointF(plot.left() - length,
                                                    position));
                                    if (highSide)
                                        painter.drawLine(
                                            QPointF(plot.right(), position),
                                            QPointF(plot.right() + length,
                                                    position));
                                }
                            }
                        }
                    };
                    const QString sideText = sides.toLower();
                    drawLogTicks(coordXKind != 0 ? coordXKind : xAxisKind,
                                 true, sideText.contains(QLatin1Char('b')),
                                 sideText.contains(QLatin1Char('t')));
                    drawLogTicks(coordYKind != 0 ? coordYKind : yAxisKind,
                                 false, sideText.contains(QLatin1Char('l')),
                                 sideText.contains(QLatin1Char('r')));
                    continue;
                }
                if (auto* annotationExtension =
                        findAnnotationExtension(type)) {
                    QString annotationError;
                    annotationExtension->paint(painter, plot, annotation,
                                               &annotationError);
                    continue;
                }
                auto numberAt = [&](const char* key, double fallback) {
                    const QJsonValue value =
                        annotation.value(QString::fromLatin1(key));
                    if (value.isArray()) {
                        const QJsonArray array = value.toArray();
                        if (!array.isEmpty() && array.at(0).isDouble())
                            return array.at(0).toDouble();
                        return fallback;
                    }
                    return value.toDouble(fallback);
                };
                QColor color(annotation.value(QStringLiteral("color"))
                                 .toString());
                if (!color.isValid()) color = ink;
                color.setAlphaF(std::clamp(
                    annotation.value(QStringLiteral("alpha")).toDouble(1.0),
                    0.02, 1.0));
                QColor fill(annotation.value(QStringLiteral("fill"))
                                .toString());
                const double x = numberAt("x", 0.0);
                const double y = numberAt("y", 0.0);
                if (type == QLatin1String("text") ||
                    type == QLatin1String("label")) {
                    const QString label =
                        annotation.value(QStringLiteral("label")).toString();
                    QFont textFont = font;
                    const int size =
                        annotation.value(QStringLiteral("size")).toInt(0);
                    if (size > 0) textFont.setPointSize(size);
                    if (annotation.value(QStringLiteral("face")).toString() ==
                        QLatin1String("bold"))
                        textFont.setBold(true);
                    const double angle = numberAt("angle", 0.0);
                    if (angle != 0.0) {
                        painter.save();
                        painter.translate(at(x, y));
                        painter.rotate(angle);
                        painter.setFont(textFont);
                        painter.setPen(color);
                        const QFontMetrics fm(textFont);
                        const double width = fm.horizontalAdvance(label);
                        drawRichText(
                            painter,
                            QRectF(-width / 2.0, -fm.height() / 2.0,
                                   width, fm.height()),
                            label, textFont, color, Qt::AlignCenter);
                        painter.restore();
                    } else {
                        painter.setFont(textFont);
                        painter.setPen(color);
                        const QFontMetrics fm(textFont);
                        const double hjust = numberAt("hjust", 0.5);
                        const double vjust = numberAt("vjust", 0.5);
                        const double width = fm.horizontalAdvance(label) + 4;
                        const double height = fm.height();
                        const QPointF anchor = at(x, y);
                        QRectF box(anchor.x() - width / 2.0,
                                   anchor.y() - height / 2.0,
                                   width, height);
                        Qt::Alignment align = Qt::AlignCenter;
                        if (hjust < 0.25) {
                            box.moveRight(anchor.x());
                            align = Qt::AlignLeft;
                        } else if (hjust > 0.75) {
                            box.moveLeft(anchor.x());
                            align = Qt::AlignRight;
                        }
                        if (vjust < 0.25) {
                            box.moveBottom(anchor.y());
                            align |= Qt::AlignTop;
                        } else if (vjust > 0.75) {
                            box.moveTop(anchor.y());
                            align |= Qt::AlignBottom;
                        }
                        if (type == QLatin1String("label")) {
                            QColor boxFill = fill.isValid()
                                ? fill : QColor(255, 255, 255, 230);
                            boxFill.setAlphaF(std::clamp(
                                annotation.value(QStringLiteral("alpha"))
                                    .toDouble(0.85), 0.05, 1.0));
                            painter.setPen(QPen(color, 0.8));
                            painter.setBrush(boxFill);
                            painter.drawRoundedRect(
                                box.adjusted(-3, -1, 3, 1), 3, 3);
                            painter.setPen(color);
                        }
                        drawRichText(painter, box, label, textFont, color,
                                     align);
                    }
                } else if (type == QLatin1String("point")) {
                    const double size = numberAt("size", 4.0);
                    drawPointMarker(painter, at(x, y),
                                    parsePointShape(annotation), color,
                                    size / 2.0);
                } else if (type == QLatin1String("rect")) {
                    QColor rectFill = fill.isValid() ? fill : QColor(0, 0, 0, 0);
                    rectFill.setAlphaF(std::clamp(
                        annotation.value(QStringLiteral("alpha"))
                            .toDouble(0.35), 0.02, 1.0));
                    painter.setPen(QPen(color,
                        annotation.value(QStringLiteral("linewidth"))
                            .toDouble(1.0)));
                    painter.setBrush(rectFill);
                    const QPointF a = at(numberAt("xmin", 0.0),
                                         numberAt("ymin", 0.0));
                    const QPointF b = at(numberAt("xmax", 0.0),
                                         numberAt("ymax", 0.0));
                    painter.drawRect(QRectF(a, b).normalized());
                } else if (type == QLatin1String("segment") ||
                           type == QLatin1String("curve")) {
                    const QPointF start = at(x, y);
                    const QPointF end = at(numberAt("xend", x),
                                           numberAt("yend", y));
                    painter.setPen(QPen(color,
                        annotation.value(QStringLiteral("linewidth"))
                            .toDouble(1.2),
                        Qt::SolidLine, Qt::RoundCap));
                    painter.setBrush(Qt::NoBrush);
                    QPainterPath path;
                    path.moveTo(start);
                    if (type == QLatin1String("curve")) {
                        const double curvature = numberAt("curvature", 0.5);
                        const QPointF delta = end - start;
                        const QPointF normal(-delta.y(), delta.x());
                        const QPointF control =
                            (start + end) / 2.0 + normal * curvature;
                        path.quadTo(control, end);
                    } else {
                        path.lineTo(end);
                    }
                    painter.drawPath(path);
                    if (annotation.value(QStringLiteral("arrow")).toBool())
                        drawArrowHead(painter, end, start,
                                      numberAt("arrow.size", 9.0), color);
                }
            }
            painter.restore();
            painter.setFont(font);
            painter.setPen(ink);
        }

        painter.setPen(ink);
        int headerX = 10;
        if (!tag.isEmpty()) {
            QFont tagFont = font;
            tagFont.setBold(true);
            tagFont.setPointSize(font.pointSize() + 4);
            painter.setFont(tagFont);
            painter.setPen(ink);
            const QFontMetrics tagMetrics(tagFont);
            const int tagWidth = tagMetrics.horizontalAdvance(tag);
            painter.drawText(QRectF(10, 4, tagWidth + 6, metrics.height() + 6),
                             Qt::AlignLeft | Qt::AlignVCenter, tag);
            headerX = 10 + tagWidth + 10;
            painter.setFont(font);
        }
        if (!title.isEmpty() && labs.value(QStringLiteral("facetStrip")).toBool(false)) {
            QFont titleFont = font;
            titleFont.setBold(true);
            titleFont.setPointSize(plotTitleSize > 0 ? plotTitleSize
                                                     : font.pointSize() + 1);
            const int stripHeight =
                facetStripLines * metrics.height() + 6;
            const QRectF strip(plot.left(), 2, plot.width(), stripHeight);
            QJsonValue topStripBackground =
                labs.value(QStringLiteral("strip.background.top"));
            if (topStripBackground.isUndefined())
                topStripBackground =
                    labs.value(QStringLiteral("strip.background.x"));
            if (topStripBackground.isUndefined())
                topStripBackground =
                    labs.value(QStringLiteral("strip.background"));
            bool haveTopStripBackground = false;
            const QColor topStripColor =
                elementColor(topStripBackground, &haveTopStripBackground);
            QJsonValue topStripText =
                labs.value(QStringLiteral("strip.text.top"));
            if (topStripText.isUndefined())
                topStripText = labs.value(QStringLiteral("strip.text.x"));
            if (topStripText.isUndefined())
                topStripText = labs.value(QStringLiteral("strip.text"));
            bool haveTopStripText = false;
            const QColor topStripTextColor =
                elementColor(topStripText, &haveTopStripText);
            painter.fillRect(strip, haveTopStripBackground
                                        ? topStripColor
                                        : (surfaceDark ? QColor("#3a3a3a")
                                                       : QColor("#d9d9d9")));
            painter.setFont(titleFont);
            painter.setPen(haveTopStripText ? topStripTextColor : ink);
            painter.drawText(
                strip.adjusted(6, 0, -6, 0),
                Qt::AlignLeft | Qt::AlignVCenter |
                    (facetStripLines > 1 ? Qt::TextWordWrap
                                         : Qt::TextSingleLine),
                title);
            painter.setFont(font);
            painter.setPen(ink);
        } else if (!title.isEmpty()) {
            QFont titleFont = font;
            titleFont.setBold(true);
            titleFont.setPointSize(plotTitleSize > 0 ? plotTitleSize
                                                     : font.pointSize() + 2);
            const QString plotTitleFamily =
                styleFamily(themeLabs.value(QStringLiteral("plot.title")));
            if (!plotTitleFamily.isEmpty())
                titleFont.setFamily(plotTitleFamily);
            painter.setFont(titleFont);
            painter.setPen(havePlotTitleColor ? plotTitleColor : ink);
            painter.drawText(
                QRectF(headerX, 4, size.width() - headerX - 10,
                       metrics.height() + 6),
                Qt::AlignLeft | Qt::AlignVCenter, title);
            painter.setFont(font);
            painter.setPen(ink);
        }
        if (!subtitle.isEmpty()) {
            QFont subtitleFont = font;
            const int subtitleSize =
                plotSubtitleStyle.value(QStringLiteral("size")).toInt(0);
            if (subtitleSize > 0) subtitleFont.setPointSize(subtitleSize);
            if (plotSubtitleStyle.value(QStringLiteral("face")).toString() ==
                QLatin1String("bold"))
                subtitleFont.setBold(true);
            painter.setFont(subtitleFont);
            painter.setPen(havePlotSubtitleColor
                               ? plotSubtitleColor
                               : QColor(ink.red(), ink.green(), ink.blue(), 170));
            painter.drawText(
                QRectF(headerX,
                       4 + (hasHeaderLine ? metrics.height() + 7 : 0),
                       size.width() - headerX - 10, metrics.height()),
                Qt::AlignLeft | Qt::AlignVCenter, subtitle);
            painter.setFont(font);
        }
        painter.setFont(font);
        if (showAxes) {
            QFont axisTitleFont = font;
            const int axisTitleSize =
                axisTitleStyle.value(QStringLiteral("size")).toInt(0);
            if (axisTitleSize > 0)
                axisTitleFont.setPointSize(axisTitleSize);
            if (axisTitleStyle.value(QStringLiteral("face")).toString() ==
                QLatin1String("bold"))
                axisTitleFont.setBold(true);
            painter.setFont(axisTitleFont);
            painter.setPen(haveAxisTitleColor ? axisTitleColor : ink);
            const QString bottomLabel = flip ? yLabel : xLabel;
            const QString leftLabel = flip ? xLabel : yLabel;
            painter.drawText(
                QRectF(plot.left(), plot.bottom() + 4 + metrics.height(),
                       plot.width(), metrics.height()),
                Qt::AlignHCenter | Qt::AlignTop, bottomLabel);
            if (!leftLabel.isEmpty()) {
                painter.save();
                painter.translate(4 + axisInkX, plot.center().y());
                painter.rotate(-90);
                painter.drawText(
                    QRectF(-plot.height() / 2.0, 0, plot.height(),
                           metrics.height() + 2),
                    Qt::AlignCenter, leftLabel);
                painter.restore();
            }
            painter.setFont(font);
        }
        if (secondaryRight) {
            const bool yAxis = hasSecondaryY && !flip;
            const QJsonObject& scaleSpec = yAxis ? yScaleSpec : xScaleSpec;
            const QVector<double>& ticks = yAxis ? yTicks : xTicks;
            const int kind = yAxis ? yAxisKind : xAxisKind;
            const double multiplier =
                scaleSpec.value(QStringLiteral("secAxis")).toDouble();
            const double offset =
                scaleSpec.value(QStringLiteral("secOffset")).toDouble();
            const double span = std::abs(multiplier) *
                std::abs(untransform(yAxis ? mapYMax : mapXMax, kind) -
                         untransform(yAxis ? mapYMin : mapXMin, kind));
            painter.setFont(tickFont);
            painter.setPen(ink);
            for (double tick : ticks) {
                if (tick < (yAxis ? mapYMin : mapXMin) ||
                    tick > (yAxis ? mapYMax : mapXMax))
                    continue;
                const double position = yAxis ? ay(tick) : fx(tick);
                const double value =
                    offset + multiplier * untransform(tick, kind);
                painter.drawLine(QPointF(plot.right(), position),
                                 QPointF(plot.right() + 3, position));
                painter.drawText(
                    QRectF(plot.right() + 6,
                           position - metrics.height() / 2.0, 62,
                           metrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    format(value, span));
            }
            const QString secondaryTitle =
                scaleSpec.value(QStringLiteral("secTitle")).toString();
            if (!secondaryTitle.isEmpty()) {
                painter.save();
                painter.translate(size.width() - 6, plot.center().y());
                painter.rotate(90);
                painter.drawText(
                    QRectF(-plot.height() / 2.0, 0, plot.height(),
                           metrics.height() + 2),
                    Qt::AlignCenter, secondaryTitle);
                painter.restore();
            }
            painter.setFont(font);
        }
        if (secondaryTop) {
            const bool yAxis = hasSecondaryY && flip;
            const QJsonObject& scaleSpec = yAxis ? yScaleSpec : xScaleSpec;
            const QVector<double>& ticks = yAxis ? yTicks : xTicks;
            const int kind = yAxis ? yAxisKind : xAxisKind;
            const double multiplier =
                scaleSpec.value(QStringLiteral("secAxis")).toDouble();
            const double offset =
                scaleSpec.value(QStringLiteral("secOffset")).toDouble();
            const double span = std::abs(multiplier) *
                std::abs(untransform(yAxis ? mapYMax : mapXMax, kind) -
                         untransform(yAxis ? mapYMin : mapXMin, kind));
            painter.setFont(tickFont);
            painter.setPen(ink);
            for (double tick : ticks) {
                if (tick < (yAxis ? mapYMin : mapXMin) ||
                    tick > (yAxis ? mapYMax : mapXMax))
                    continue;
                const double position = yAxis ? fy(tick) : ax(tick);
                const double value =
                    offset + multiplier * untransform(tick, kind);
                painter.drawLine(QPointF(position, plot.top() - 3),
                                 QPointF(position, plot.top()));
                painter.drawText(
                    QRectF(position - 50,
                           plot.top() - metrics.height() - 4, 100,
                           metrics.height()),
                    Qt::AlignHCenter | Qt::AlignBottom,
                    format(value, span));
            }
            if (!secondaryTopTitle.isEmpty()) {
                painter.drawText(
                    QRectF(plot.left(),
                           plot.top() - 2 * metrics.height() - 6,
                           plot.width(), metrics.height()),
                    Qt::AlignHCenter | Qt::AlignBottom,
                    secondaryTopTitle);
            }
            painter.setFont(font);
        }
        if (showPanelBorder || lightTheme) {
            painter.setPen(QPen(panelBorderColor.isValid()
                                    ? panelBorderColor
                                    : QColor(0, 0, 0, showPanelBorder ? 80 : 40),
                                panelBorderWidth));
            painter.setBrush(Qt::NoBrush);
            if (polar) {
                const double diameter =
                    std::min(plot.width(), plot.height());
                painter.drawEllipse(QPointF(plot.center()),
                                    diameter / 2.0, diameter / 2.0);
            } else {
                painter.drawRect(plot);
            }
        }

        if (hasLegendContent) {
            LegendState legend;
            legend.painter = &painter;
            legend.plot = plot;
            legend.font = font;
            legend.ink = ink;
            bool haveLegendBackground = false;
            legend.background = elementColor(
                themeLabs.value(QStringLiteral("legend.background")),
                &haveLegendBackground);
            if (!haveLegendBackground) legend.background = QColor();
            legend.titleColor = haveLegendTitleColor
                ? legendTitleColor : QColor();
            const QJsonValue legendMargin =
                themeLabs.value(QStringLiteral("legend.margin"));
            if (legendMargin.isDouble())
                legend.margin = std::max(0, int(legendMargin.toDouble()));
            else if (legendMargin.isArray()) {
                const QJsonArray values = legendMargin.toArray();
                for (const QJsonValue& value : values)
                    legend.margin = std::max(
                        legend.margin, int(value.toDouble()));
            }
            const double keySize =
                themeLabs.value(QStringLiteral("legend.key.size"))
                    .toDouble(0.0);
            legend.keyScale = keySize > 0.0
                ? std::clamp(keySize / 16.0, 0.5, 3.0) : 1.0;
            legend.inside = legendInside;
            legend.anchorX = legendAnchorX;
            legend.anchorY = legendAnchorY;
            legend.justX = legendJustX;
            legend.justY = legendJustY;
            legend.reverse = legendReverse;
            legend.keyGlyph = legendKeyGlyph;
            legend.colorGuideType =
                colorGuide.value(QStringLiteral("type")).toString();
            legend.overrideAes = legendOverride;
            legend.horizontalLegend = horizontalLegend;
            legend.legendLeft = legendLeft;
            legend.legendBottom = legendBottom;
            legend.legendTop = legendTop;
            legend.hasColorLegend = hasColorLegend;
            legend.hasSizeLegend = hasSizeLegend;
            legend.hasAlphaLegend = hasAlphaLegend;
            legend.hasShapeLegend = hasShapeLegend;
            legend.hasLineTypeLegend = hasLineTypeLegend;
            legend.hasLineWidthLegend = hasLineWidthLegend;
            legend.hasCountLegend = hasCountLegend;
            legend.continuousColor = continuousColor;
            legend.right = right;
            legend.secondarySpace = secondarySpace;
            legend.legendPanel = legendPanel;
            legend.legendGap = legendGap;
            legend.legendColumns = legendColumns;
            legend.legendRows = legendRows;
            legend.legendEntryWidth = legendEntryWidth;
            legend.legendTitleSize = legendTitleSize;
            legend.legendHeight = legendHeight;
            legend.legendTitleHeight = legendTitleHeight;
            legend.colorBlockHeight = colorBlockHeight;
            legend.sizeTitleHeight = sizeTitleHeight;
            legend.sizeBlockHeight = sizeBlockHeight;
            legend.alphaTitleHeight = alphaTitleHeight;
            legend.alphaBlockHeight = alphaBlockHeight;
            legend.shapeTitleHeight = shapeTitleHeight;
            legend.shapeBlockHeight = shapeBlockHeight;
            legend.shapeColumns = shapeColumns;
            legend.shapeRows = shapeRows;
            legend.shapeEntryWidth = shapeEntryWidth;
            legend.lineTypeTitleHeight = lineTypeTitleHeight;
            legend.lineTypeBlockHeight = lineTypeBlockHeight;
            legend.lineTypeColumns = lineTypeColumns;
            legend.lineTypeRows = lineTypeRows;
            legend.lineTypeEntryWidth = lineTypeEntryWidth;
            legend.lineWidthTitleHeight = lineWidthTitleHeight;
            legend.lineWidthBlockHeight = lineWidthBlockHeight;
            legend.countTitleHeight = countTitleHeight;
            legend.countBlockHeight = countBlockHeight;
            legend.colorMinimum = colorMinimum;
            legend.colorMaximum = colorMaximum;
            legend.binCountMinimum = binCountMinimum;
            legend.binCountMaximum = binCountMaximum;
            legend.sizeMinimum = sizeMinimum;
            legend.sizeMaximum = sizeMaximum;
            legend.sizeLegendMax = sizeLegendMax;
            legend.alphaMinimum = alphaMinimum;
            legend.alphaMaximum = alphaMaximum;
            legend.scale = scale;
            legend.sizeManualLabels = prepared.sizeManualLabels;
            legend.alphaManualLabels = prepared.alphaManualLabels;
            legend.lineWidthManualLabels = prepared.lineWidthManualLabels;
            legend.sizeManualValues =
                sizeScale.value(QStringLiteral("values")).toArray();
            legend.alphaManualValues =
                alphaScale.value(QStringLiteral("values")).toArray();
            legend.lineWidthManualValues =
                lineWidthScale.value(QStringLiteral("values")).toArray();
            legend.binColorScale = binColorScale;
            legend.legendOrder = labs.value(QStringLiteral("legendOrder"));
            legend.legendTitle = legendTitle;
            legend.sizeLegendTitle = sizeLegendTitle;
            legend.alphaLegendTitle = alphaLegendTitle;
            legend.shapeLegendTitle = shapeLegendTitle;
            legend.lineTypeLegendTitle = lineTypeLegendTitle;
            legend.lineWidthLegendTitle = lineWidthLegendTitle;
            legend.countLegendTitle = countLegendTitle;
            legend.legendGroups = legendGroups;
            legend.shapeLabels = shapeLabels;
            legend.shapeCodes = prepared.shapeLegendCodes;
            legend.lineTypeLabels = lineTypeLabels;
            legend.lineTypeStyles = lineTypeStyles;
            legend.lineWidthScale = lineWidthScale;
            legend.lineWidthMinimum = lineWidthMinimum;
            legend.lineWidthMaximum = lineWidthMaximum;
            legend.lineWidthLegendMax = lineWidthLegendMax;
            legend.palette = palette;
            legend.sizeRadius = [&](double value, double configured) {
                return sizeRadius(value, configured);
            };
            legend.alphaLevel = [&](double value) {
                return alphaLevel(value);
            };
            paintLegend(legend);
        }
        if (!caption.isEmpty()) {
            QFont captionFont = font;
            const int captionSize =
                plotCaptionStyle.value(QStringLiteral("size")).toInt(0);
            if (captionSize > 0) captionFont.setPointSize(captionSize);
            if (plotCaptionStyle.value(QStringLiteral("face")).toString() ==
                QLatin1String("bold"))
                captionFont.setBold(true);
            painter.setFont(captionFont);
            painter.setPen(havePlotCaptionColor
                               ? plotCaptionColor
                               : QColor(ink.red(), ink.green(), ink.blue(), 170));
            painter.drawText(
                QRectF(10, size.height() - metrics.height() - 4,
                       size.width() - 20, metrics.height()),
                Qt::AlignRight | Qt::AlignVCenter,
                metrics.elidedText(caption, Qt::ElideRight,
                                   qMax(10, size.width() - 20)));
        }
        return true;
    }

private:
    struct HitPoint {
        QPointF screen;
        double x = 0.0;
        double y = 0.0;
        int row = -1;
    };
    HostContext* host_ = nullptr;
    mutable QRectF lastPanel_;
    mutable QSize lastPanelSize_;
    mutable double lastXMin_ = 0.0;
    mutable double lastXMax_ = 1.0;
    mutable double lastYMin_ = 0.0;
    mutable double lastYMax_ = 1.0;
    mutable int lastCoordXKind_ = 0;
    mutable int lastCoordYKind_ = 0;
    mutable int lastXTransKind_ = 0;
    mutable int lastYTransKind_ = 0;
    mutable bool lastFlip_ = false;
    mutable bool lastPolar_ = false;
    mutable bool lastXReverse_ = false;
    mutable bool lastYReverse_ = false;
    mutable bool lastCategoricalX_ = false;
    mutable bool lastCategoricalY_ = false;
    mutable bool lastXDate_ = false;
    mutable bool lastYDate_ = false;
    mutable QString lastXName_;
    mutable QString lastYName_;
    mutable QStringList lastXCategories_;
    mutable QStringList lastYCategories_;
    mutable QVector<HitPoint> lastHitPoints_;
    mutable QVector<HitPoint> facetHits_;
    mutable bool lastFacetMode_ = false;
};

#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_ggnative() {
    return new GgNativePlugin;
}
#endif

#include "ggnative.moc"