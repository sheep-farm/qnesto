#include "econograph_graphview.h"

#include "econograph_canvas.h"
#include "econograph_inspector.h"
#include "econograph_runtime.h"
#include "sdk/qnesto_plot.h"

#include <QComboBox>
#include <QDate>
#include <QDateTime>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QPageSize>
#include <QPdfWriter>
#include <QStandardPaths>
#include <map>
#include <set>
#include <utility>
#include <cmath>

namespace econograph {

namespace {

constexpr int kMaxPlotRows = 5000;

const QColor kPalette[] = {
    QColor("#4e79a7"), QColor("#f28e2b"), QColor("#e15759"),
    QColor("#76b7b2"), QColor("#59a14f"), QColor("#edc948"),
    QColor("#b07aa1"), QColor("#ff9da7")};
constexpr int kPaletteCount = int(sizeof(kPalette) / sizeof(kPalette[0]));

QVector<QColor> namedPalette(const QString& name) {
    if (name == QLatin1String("Dark2")) {
        return {QColor("#1b9e77"), QColor("#d95f02"), QColor("#7570b3"),
                QColor("#e7298a"), QColor("#66a61e"), QColor("#e6ab02"),
                QColor("#a6761d"), QColor("#666666")};
    }
    if (name == QLatin1String("Set1")) {
        return {QColor("#e41a1c"), QColor("#377eb8"), QColor("#4daf4a"),
                QColor("#984ea3"), QColor("#ff7f00"), QColor("#ffff33"),
                QColor("#a65628"), QColor("#f781bf"), QColor("#999999")};
    }
    if (name == QLatin1String("Set2")) {
        return {QColor("#66c2a5"), QColor("#fc8d62"), QColor("#8da0cb"),
                QColor("#e78ac3"), QColor("#a6d854"), QColor("#ffd92f"),
                QColor("#e5c494"), QColor("#b3b3b3")};
    }
    if (name == QLatin1String("Paired")) {
        return {QColor("#a6cee3"), QColor("#1f78b4"), QColor("#b2df8a"),
                QColor("#33a02c"), QColor("#fb9a99"), QColor("#e31a1c"),
                QColor("#fdbf6f"), QColor("#ff7f00"), QColor("#cab2d6"),
                QColor("#6a3d9a"), QColor("#ffff99"), QColor("#b15928")};
    }
    return {std::begin(kPalette), std::end(kPalette)};
}

struct PlotPoint {
    double x = 0.0;
    double y = 0.0;
    int group = -1;
};

int columnIndex(const QStringList& columns, const QString& name) {
    for (int i = 0; i < columns.size(); ++i)
        if (columns[i] == name) return i;
    for (int i = 0; i < columns.size(); ++i)
        if (columns[i].compare(name, Qt::CaseInsensitive) == 0) return i;
    return -1;
}

bool toNumber(const QString& text, double* out) {
    if (text.isEmpty()) return false;
    bool ok = false;
    const double value = text.toDouble(&ok);
    if (!ok || !std::isfinite(value)) return false;
    *out = value;
    return true;
}

QString valueOf(const QStringList& row, int column) {
    return column >= 0 && column < row.size() ? row[column] : QString();
}

double jsonNumber(const QJsonObject& object, const char* key, double fallback) {
    const QJsonValue value = object.value(QString::fromLatin1(key));
    return value.isDouble() ? value.toDouble() : fallback;
}

bool jsonBool(const QJsonObject& object, const char* key, bool fallback) {
    const QJsonValue value = object.value(QString::fromLatin1(key));
    return value.isBool() ? value.toBool() : fallback;
}

QString jsonString(const QJsonObject& object, const char* key) {
    const QJsonValue value = object.value(QString::fromLatin1(key));
    return value.isString() ? value.toString() : QString();
}

QColor gradientColor(double value, double minimum, double maximum,
                     const QJsonObject& scale) {
    const QColor low(scale.value(QStringLiteral("low")).toString());
    const QColor high(scale.value(QStringLiteral("high")).toString());
    const QColor mid(scale.value(QStringLiteral("mid")).toString());
    const QColor lowColor = low.isValid() ? low : QColor("#132b43");
    const QColor highColor = high.isValid() ? high : QColor("#56b1f7");
    if (maximum <= minimum) return lowColor;
    const double t = std::clamp((value - minimum) / (maximum - minimum), 0.0, 1.0);
    if (mid.isValid()) {
        if (t <= 0.5) {
            const double u = t * 2.0;
            return QColor::fromRgbF(lowColor.redF() * (1 - u) + mid.redF() * u,
                                    lowColor.greenF() * (1 - u) + mid.greenF() * u,
                                    lowColor.blueF() * (1 - u) + mid.blueF() * u);
        }
        const double u = (t - 0.5) * 2.0;
        return QColor::fromRgbF(mid.redF() * (1 - u) + highColor.redF() * u,
                                mid.greenF() * (1 - u) + highColor.greenF() * u,
                                mid.blueF() * (1 - u) + highColor.blueF() * u);
    }
    return QColor::fromRgbF(lowColor.redF() * (1 - t) + highColor.redF() * t,
                            lowColor.greenF() * (1 - t) + highColor.greenF() * t,
                            lowColor.blueF() * (1 - t) + highColor.blueF() * t);
}

QColor colorFromParam(const QJsonObject& params, const QColor& fallback) {
    const QString text = jsonString(params, "color");
    if (text.isEmpty()) return fallback;
    const QColor color(text);
    return color.isValid() ? color : fallback;
}

QString formatTick(double value, double span) {
    if (std::abs(value) < 1e-10) return QStringLiteral("0");
    const int digits = span < 1.0 ? 3 : span < 10.0 ? 2 : span < 100.0 ? 1 : 0;
    return QString::number(value, 'f', digits);
}

bool parseDateValue(const QString& text, double* days) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) return false;
    QDate date = QDate::fromString(trimmed, Qt::ISODate);
    if (!date.isValid()) date = QDate::fromString(trimmed.left(10), Qt::ISODate);
    if (!date.isValid()) {
        for (const char* format : {"yyyy/MM/dd", "MM/dd/yyyy", "dd/MM/yyyy",
                                   "yyyy-MM", "yyyy"}) {
            date = QDate::fromString(trimmed, QString::fromLatin1(format));
            if (date.isValid()) break;
        }
    }
    if (!date.isValid()) return false;
    *days = double(date.toJulianDay());
    return true;
}

QString dateLabel(double days, double span) {
    const QDate date = QDate::fromJulianDay(qRound64(days));
    if (!date.isValid()) return QString::number(days, 'f', 0);
    if (span > 365.0 * 3.0) return date.toString(QStringLiteral("yyyy"));
    if (span > 120.0) return date.toString(QStringLiteral("yyyy-MM"));
    return date.toString(QStringLiteral("yyyy-MM-dd"));
}

QVector<double> dateTicks(const QJsonObject& scale, double lo, double hi) {
    QVector<double> ticks;
    const QJsonArray breaks = scale.value(QStringLiteral("breaks")).toArray();
    if (breaks.size() >= 2) {
        for (const QJsonValue& entry : breaks) {
            double day = 0.0;
            if (entry.isDouble()) day = entry.toDouble();
            else if (!parseDateValue(entry.toString(), &day)) continue;
            if (day >= lo && day <= hi) ticks << day;
        }
        if (ticks.size() >= 2) return ticks;
        ticks.clear();
    }
    QDate start = QDate::fromJulianDay(qRound64(lo));
    QDate end = QDate::fromJulianDay(qRound64(hi));
    if (!start.isValid() || !end.isValid() || start > end) return ticks;
    const int span = start.daysTo(end);
    if (span > 365 * 3) {
        for (int year = start.year(); year <= end.year(); ++year) {
            const QDate date(year, 1, 1);
            const double day = date.toJulianDay();
            if (day >= lo && day <= hi) ticks << day;
        }
    } else if (span > 120) {
        QDate date(start.year(), start.month(), 1);
        while (date <= end) {
            const double day = date.toJulianDay();
            if (day >= lo && day <= hi) ticks << day;
            date = date.addMonths(1);
        }
    } else {
        const int stepDays = qMax(1, span / 6);
        for (QDate date = start; date <= end; date = date.addDays(stepDays)) {
            const double day = date.toJulianDay();
            if (day >= lo && day <= hi) ticks << day;
        }
    }
    if (ticks.size() < 2) ticks = {lo, hi};
    return ticks;
}

void addLimit(QJsonObject scale, double* min, double* max, bool* hasLimit) {
    const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
    if (limits.size() < 2) return;
    const double low = limits.at(0).toDouble();
    const double high = limits.at(1).toDouble();
    if (!std::isfinite(low) || !std::isfinite(high) || low == high) return;
    *min = std::min(low, high);
    *max = std::max(low, high);
    *hasLimit = true;
}

struct OLSFit {
    bool valid = false;
    double slope = 0.0;
    double intercept = 0.0;
    double meanX = 0.0;
    double sxx = 0.0;
    double sigma = 0.0;
    int n = 0;

    double at(double x) const { return intercept + slope * x; }
    double seAt(double x) const {
        if (n < 3 || sxx <= 0.0) return 0.0;
        return sigma * std::sqrt(1.0 / n + (x - meanX) * (x - meanX) / sxx);
    }
};

OLSFit fitOls(const QVector<PlotPoint>& points) {
    OLSFit fit;
    if (points.size() < 2) return fit;
    double sumX = 0.0, sumY = 0.0;
    for (const PlotPoint& p : points) { sumX += p.x; sumY += p.y; }
    const double meanX = sumX / points.size();
    const double meanY = sumY / points.size();
    double sxx = 0.0, sxy = 0.0;
    for (const PlotPoint& p : points) {
        sxx += (p.x - meanX) * (p.x - meanX);
        sxy += (p.x - meanX) * (p.y - meanY);
    }
    if (sxx <= 0.0) return fit;
    fit.valid = true;
    fit.meanX = meanX;
    fit.sxx = sxx;
    fit.slope = sxy / sxx;
    fit.intercept = meanY - fit.slope * meanX;
    fit.n = points.size();
    double sse = 0.0;
    for (const PlotPoint& p : points) {
        const double residual = p.y - fit.at(p.x);
        sse += residual * residual;
    }
    fit.sigma = fit.n > 2 ? std::sqrt(sse / (fit.n - 2)) : 0.0;
    return fit;
}

} // namespace

GrammarPlot::GrammarPlot(QWidget* parent) : QWidget(parent) {
    setMinimumSize(240, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

GrammarPlot::~GrammarPlot() {
    if (!backendDataPath_.isEmpty()) QFile::remove(backendDataPath_);
}

void GrammarPlot::setSpec(const GraphSpec& spec) {
    spec_ = spec;
    backendImageValid_ = false;
    backendDataValid_ = false;
    update();
}

void GrammarPlot::setFrame(const PortValue& value) {
    value_ = value;
    backendImageValid_ = false;
    backendDataValid_ = false;
    update();
}

void GrammarPlot::setDataError(const QString& error) {
    dataError_ = error;
    backendImageValid_ = false;
    update();
}

void GrammarPlot::setBackend(qnesto::sdk::PlotBackendInterface* backend) {
    if (backend_ == backend) return;
    backend_ = backend;
    backendImageValid_ = false;
    update();
}

bool GrammarPlot::saveImage(const QString& path, QString* error) {
    if (path.isEmpty()) {
        if (error) *error = QStringLiteral("empty file name");
        return false;
    }
    if (path.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
        const double scale = 2.0;
        QPdfWriter writer(path);
        writer.setResolution(96);
        writer.setPageSize(QPageSize(QSizeF(size()) * scale * 0.75,
                                     QPageSize::Point, QString()));
        writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
        writer.setTitle(title().isEmpty() ? QStringLiteral("Graph") : title());
        writer.setCreator(QStringLiteral("QNesto Econograph"));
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
    if (image.isNull() || !image.save(path)) {
        if (error) *error = QStringLiteral("could not write the image");
        return false;
    }
    return true;
}

QString GrammarPlot::title() const {
    return spec_.labs.value(QStringLiteral("title")).toString();
}

QString GrammarPlot::error() const {
    return !spec_.error.isEmpty() ? spec_.error : dataError_;
}

void GrammarPlot::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor window = palette().color(QPalette::Window);
    QColor base = palette().color(QPalette::Base);
    if (spec_.theme == QLatin1String("dark")) base = QColor("#0d1117");
    const QColor text = palette().color(QPalette::Text);
    const QColor grid = QColor(text.red(), text.green(), text.blue(), 34);
    const bool drawGrid = spec_.theme != QLatin1String("classic");
    painter.fillRect(rect(), window);

    QFont baseFont = font();
    baseFont.setPointSize(qMax(8, spec_.baseSize));
    painter.setFont(baseFont);
    const QFontMetrics metrics(baseFont);

    auto drawMessage = [&](const QString& message, const QColor& color) {
        painter.setPen(color);
        painter.drawText(rect().adjusted(16, 16, -16, -16),
                         Qt::AlignCenter | Qt::TextWordWrap, message);
    };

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
    const bool flip = spec_.coord == QLatin1String("flip");
    auto validTrans = [](const QString& trans) {
        return trans.isEmpty() || trans == QLatin1String("linear") ||
               trans == QLatin1String("identity") || trans == QLatin1String("log") ||
               trans == QLatin1String("log10");
    };
    if (!validTrans(jsonString(spec_.xScale, "trans").toLower()) ||
        !validTrans(jsonString(spec_.yScale, "trans").toLower())) {
        drawMessage(QStringLiteral("Unsupported scale transformation"), QColor("#f0a35e"));
        return;
    }
    auto transKind = [](const QJsonObject& scale) {
        const QString trans = jsonString(scale, "trans").toLower();
        return (trans == QLatin1String("log") || trans == QLatin1String("log10")) ? 1 : 0;
    };
    const bool xDate = spec_.xScale.value(QStringLiteral("type")).toString() == QLatin1String("date");
    const bool yDate = spec_.yScale.value(QStringLiteral("type")).toString() == QLatin1String("date");
    const int xTrans = transKind(spec_.xScale);
    const int yTrans = transKind(spec_.yScale);
    if ((xDate && xTrans == 1) || (yDate && yTrans == 1)) {
        drawMessage(QStringLiteral("Date axes cannot be logarithmic"), QColor("#f0a35e"));
        return;
    }
    auto transform = [](double value, int kind) {
        return kind == 1 ? std::log10(value) : value;
    };
    auto untransform = [](double value, int kind) {
        return kind == 1 ? std::pow(10.0, value) : value;
    };
    auto axisLabel = [&](double value, int kind, double span) {
        if (kind == 1) {
            const double original = untransform(value, kind);
            return QString::number(original, 'g', 4);
        }
        return formatTick(value, span);
    };
    if (!value_.hasValue || value_.kind != PortKind::DataFrame) {
        drawMessage(QStringLiteral("Run the node to produce a DataFrame"), text);
        return;
    }
    if (backend_) {
        const bool dark = spec_.theme == QLatin1String("dark") ||
                          palette().color(QPalette::Window).lightness() < 128;
        if (backendImageValid_ && backendImageSize_ == size() &&
            backendImageDark_ == dark) {
            painter.drawImage(rect(), backendImage_);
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
                image = backend_->renderFile(spec_.toJson(), backendDataPath_,
                                             size(), dark, &backendError);
            else
                image = backend_->render(spec_.toJson(), portValueEnvelope(value_),
                                         size(), dark, &backendError);
        } catch (...) {
            image = QImage();
        }
        if (!image.isNull()) {
            backendImage_ = image;
            backendImageSize_ = size();
            backendImageDark_ = dark;
            backendImageValid_ = true;
            painter.drawImage(rect(), image);
            return;
        }
        // A backend that cannot draw this spec falls back to the native
        // grammar; backendError is intentionally not fatal.
        backendImageValid_ = false;
    }

    QStringList columns;
    const QVector<QStringList> rawRows =
        dataFrameTable(value_, &columns, kMaxPlotRows);
    const int xColumn = columnIndex(columns, QString::fromStdString(spec_.aes.x));
    const int yColumn = columnIndex(columns, QString::fromStdString(spec_.aes.y));
    if (xColumn < 0 || yColumn < 0) {
        drawMessage(QStringLiteral("Column '%1' or '%2' not found in the DataFrame")
                        .arg(QString::fromStdString(spec_.aes.x),
                             QString::fromStdString(spec_.aes.y)),
                    QColor("#f0a35e"));
        return;
    }
    int colorColumn = columnIndex(columns, QString::fromStdString(spec_.aes.color));
    if (colorColumn < 0)
        colorColumn = columnIndex(columns, QString::fromStdString(spec_.aes.fill));
    const int groupColumn = columnIndex(columns, QString::fromStdString(spec_.aes.group));
    const int yminColumn = columnIndex(columns, QString::fromStdString(spec_.aes.ymin));
    const int ymaxColumn = columnIndex(columns, QString::fromStdString(spec_.aes.ymax));
    const int xminColumn = columnIndex(columns, QString::fromStdString(spec_.aes.xmin));
    const int xmaxColumn = columnIndex(columns, QString::fromStdString(spec_.aes.xmax));
    const int labelColumn = columnIndex(columns, QString::fromStdString(spec_.aes.label));

    const QString facetType = spec_.facet.value(QStringLiteral("type")).toString();
    const QString facetBy = spec_.facet.value(QStringLiteral("by")).toString();
    const QString facetRows = spec_.facet.value(QStringLiteral("rows")).toString();
    const QString facetCols = spec_.facet.value(QStringLiteral("cols")).toString();
    const int facetByColumn = columnIndex(columns, facetBy);
    const int facetRowColumn = columnIndex(columns, facetRows);
    const int facetColColumn = columnIndex(columns, facetCols);
    const bool faceted = !facetType.isEmpty();
    if (faceted && facetType == QLatin1String("wrap") && facetByColumn < 0) {
        drawMessage(QStringLiteral("facet_wrap column '%1' not found").arg(facetBy),
                    QColor("#f0a35e"));
        return;
    }
    if (faceted && facetType == QLatin1String("grid") &&
        facetRowColumn < 0 && facetColColumn < 0) {
        drawMessage(QStringLiteral("facet_grid needs existing rows/cols columns"),
                    QColor("#f0a35e"));
        return;
    }

    // Validate bounds before doing layout, so an error does not leave a
    // half-drawn chart behind.
    for (const GraphLayer& layer : spec_.layers) {
        if ((layer.geom == "errorbar" || layer.geom == "ribbon") &&
            (yminColumn < 0 || ymaxColumn < 0)) {
            drawMessage(QStringLiteral("geom_%1 needs aes(ymin = ..., ymax = ...)")
                            .arg(QString::fromStdString(layer.geom)),
                        QColor("#f0a35e"));
            return;
        }
        if (layer.geom == "text" && labelColumn < 0 &&
            !layer.params.contains(QStringLiteral("label"))) {
            drawMessage(QStringLiteral("geom_text needs aes(label = ...)"),
                        QColor("#f0a35e"));
            return;
        }
    }

    QJsonObject colorScale = spec_.scales.value(QStringLiteral("color")).toObject();
    if (colorScale.isEmpty())
        colorScale = spec_.scales.value(QStringLiteral("fill")).toObject();
    const bool continuousColor =
        colorScale.value(QStringLiteral("type")).toString() == QLatin1String("gradient");

    struct RowData {
        double x = 0.0;
        double y = 0.0;
        double lo = 0.0;
        double hi = 0.0;
        bool hasLo = false;
        bool hasHi = false;
        double colorValue = 0.0;
        bool hasColor = false;
        QString label;
        int group = -1;
        int sourceRow = -1;
        QString facetA;
        QString facetB;
    };
    QVector<RowData> rows;
    QStringList groupNames;
    QHash<QString, int> groupIndex;
    auto groupFor = [&](const QStringList& row) {
        if (continuousColor) return 0;
        QString key;
        if (colorColumn >= 0) key = valueOf(row, colorColumn);
        else if (groupColumn >= 0) key = valueOf(row, groupColumn);
        if (!groupIndex.contains(key)) {
            groupIndex[key] = groupNames.size();
            groupNames << key;
        }
        return groupIndex.value(key);
    };

    bool categoricalX = false;
    QStringList xCategories;
    QHash<QString, int> xCategoryIndex;
    if (!xDate) {
        int total = 0, numeric = 0;
        for (const QStringList& raw : rawRows) {
            const QString text = valueOf(raw, xColumn);
            if (text.isEmpty()) continue;
            ++total;
            double value = 0.0;
            if (toNumber(text, &value)) ++numeric;
        }
        categoricalX = total > 0 && numeric * 2 < total;
    }
    if (categoricalX && xTrans == 1) {
        drawMessage(QStringLiteral("A categorical x axis cannot be logarithmic"),
                    QColor("#f0a35e"));
        return;
    }

    for (int rawIndex = 0; rawIndex < rawRows.size(); ++rawIndex) {
        const QStringList& raw = rawRows[rawIndex];
        double x = 0.0, y = 0.0;
        const QString xText = valueOf(raw, xColumn);
        const QString yText = valueOf(raw, yColumn);
        if (xDate) {
            if (!parseDateValue(xText, &x)) continue;
        } else if (categoricalX) {
            if (xText.isEmpty()) continue;
            if (!xCategoryIndex.contains(xText)) {
                xCategoryIndex[xText] = xCategories.size();
                xCategories << xText;
            }
            x = xCategoryIndex.value(xText);
        } else if (!toNumber(xText, &x)) {
            continue;
        }
        if (yDate) {
            if (!parseDateValue(yText, &y)) continue;
        } else if (!toNumber(yText, &y)) {
            continue;
        }
        if ((xTrans == 1 && x <= 0.0) || (yTrans == 1 && y <= 0.0))
            continue;
        RowData row;
        row.x = transform(x, xTrans);
        row.y = transform(y, yTrans);
        row.sourceRow = rawIndex;
        row.group = groupFor(raw);
        row.label = valueOf(raw, labelColumn);
        if (colorColumn >= 0) {
            double colorValue = 0.0;
            if (toNumber(valueOf(raw, colorColumn), &colorValue)) {
                row.colorValue = colorValue;
                row.hasColor = true;
            }
        }
        if (yminColumn >= 0 && ymaxColumn >= 0) {
            double lo = 0.0, hi = 0.0;
            if (toNumber(valueOf(raw, yminColumn), &lo) &&
                toNumber(valueOf(raw, ymaxColumn), &hi) &&
                !(yTrans == 1 && (lo <= 0.0 || hi <= 0.0))) {
                row.lo = transform(lo, yTrans);
                row.hi = transform(hi, yTrans);
                row.hasLo = row.hasHi = true;
            }
        }
        if (faceted) {
            if (facetType == QLatin1String("wrap"))
                row.facetA = valueOf(raw, facetByColumn);
            else {
                row.facetA = valueOf(raw, facetRowColumn);
                row.facetB = valueOf(raw, facetColColumn);
            }
        }
        rows << row;
    }
    if (rows.isEmpty()) {
        drawMessage(QStringLiteral("No numeric rows for x/y"), text);
        return;
    }
    if (continuousColor)
        groupNames = QStringList{QString()};

    // Per-layer mappings override color/fill/group/label on top of the global
    // aes(). Group ids are local to the layer so a layer that colors by a
    // different column does not disturb the others.
    struct LayerGrouping {
        QVector<int> groupOf;
        QStringList names;
        QVector<double> colorValues;
        QVector<char> hasColor;
        int labelColumn = -1;
    };
    QVector<LayerGrouping> layerGroupings;
    bool anyLayerColor = false;
    auto columnExists = [&](const std::string& name) {
        return name.empty() ||
               columnIndex(columns, QString::fromStdString(name)) >= 0;
    };
    for (const GraphLayer& layer : spec_.layers) {
        LayerGrouping grouping;
        if (!columnExists(layer.aes.color) || !columnExists(layer.aes.fill) ||
            !columnExists(layer.aes.group) || !columnExists(layer.aes.label)) {
            drawMessage(
                QStringLiteral("Per-layer aes() names a column that is not in the DataFrame"),
                QColor("#f0a35e"));
            return;
        }
        auto pick = [](const std::string& local, const std::string& global) {
            return !local.empty() ? QString::fromStdString(local)
                                  : QString::fromStdString(global);
        };
        QString colorName = pick(layer.aes.color, spec_.aes.color);
        if (colorName.isEmpty()) colorName = pick(layer.aes.fill, spec_.aes.fill);
        const QString groupName = pick(layer.aes.group, spec_.aes.group);
        const int layerColor = columnIndex(columns, colorName);
        const int layerGroup = columnIndex(columns, groupName);
        grouping.labelColumn = columnIndex(columns, pick(layer.aes.label, spec_.aes.label));
        grouping.groupOf.resize(rawRows.size());
        grouping.colorValues.resize(rawRows.size());
        grouping.hasColor.resize(rawRows.size());
        QHash<QString, int> index;
        for (int r = 0; r < rawRows.size(); ++r) {
            int group = 0;
            if (!continuousColor) {
                const QString key = layerColor >= 0 ? valueOf(rawRows[r], layerColor)
                                   : layerGroup >= 0 ? valueOf(rawRows[r], layerGroup)
                                                     : QString();
                if (!index.contains(key)) {
                    index[key] = grouping.names.size();
                    grouping.names << key;
                }
                group = index.value(key);
            }
            grouping.groupOf[r] = group;
            if (layerColor >= 0) {
                double value = 0.0;
                if (toNumber(valueOf(rawRows[r], layerColor), &value)) {
                    grouping.colorValues[r] = value;
                    grouping.hasColor[r] = 1;
                }
            }
        }
        if (grouping.names.size() > 1) anyLayerColor = true;
        layerGroupings << grouping;
    }
    if (colorColumn < 0 && groupColumn < 0) {
        for (const LayerGrouping& grouping : layerGroupings) {
            if (grouping.names.size() > 1) {
                groupNames = grouping.names;
                break;
            }
        }
    }

    double colorMinimum = 0.0, colorMaximum = 1.0;
    if (continuousColor) {
        bool first = true;
        for (const RowData& row : rows) {
            if (!row.hasColor) continue;
            if (first) {
                colorMinimum = colorMaximum = row.colorValue;
                first = false;
            } else {
                colorMinimum = std::min(colorMinimum, row.colorValue);
                colorMaximum = std::max(colorMaximum, row.colorValue);
            }
        }
    }

    QVector<QColor> palette(kPalette, kPalette + kPaletteCount);
    if (colorScale.value(QStringLiteral("type")).toString() == QLatin1String("brewer"))
        palette = namedPalette(colorScale.value(QStringLiteral("palette")).toString());
    else if (colorScale.value(QStringLiteral("type")).toString() == QLatin1String("manual")) {
        QVector<QColor> manual;
        for (const QJsonValue& value : colorScale.value(QStringLiteral("values")).toArray()) {
            const QColor color(value.toString());
            if (color.isValid()) manual << color;
        }
        if (!manual.isEmpty()) palette = manual;
    }
    if (palette.isEmpty()) palette << QColor("#4e79a7");

    double xMin = rows.first().x, xMax = rows.first().x;
    double yMin = rows.first().y, yMax = rows.first().y;
    bool hasBar = false;
    for (const RowData& row : rows) {
        xMin = std::min(xMin, row.x); xMax = std::max(xMax, row.x);
        yMin = std::min(yMin, row.y); yMax = std::max(yMax, row.y);
        if (row.hasLo) yMin = std::min(yMin, row.lo);
        if (row.hasHi) yMax = std::max(yMax, row.hi);
    }
    for (const GraphLayer& layer : spec_.layers) {
        if (layer.geom == "bar" || layer.geom == "col") hasBar = true;
        if (layer.geom == "hline") {
            const double value = layer.params.value(QStringLiteral("yintercept")).toDouble();
            const double transformed = transform(value, yTrans);
            yMin = std::min(yMin, transformed); yMax = std::max(yMax, transformed);
        } else if (layer.geom == "vline") {
            const double value = layer.params.value(QStringLiteral("xintercept")).toDouble();
            const double transformed = transform(value, xTrans);
            xMin = std::min(xMin, transformed); xMax = std::max(xMax, transformed);
        }
    }
    if (categoricalX) {
        xMin = -0.5;
        xMax = qMax(0.5, xCategories.size() - 0.5);
    }
    if (hasBar && yTrans == 0) {
        yMin = std::min(yMin, 0.0);
        yMax = std::max(yMax, 0.0);
    }

    auto applyLimits = [&](const QJsonObject& scale, int kind,
                           double* lo, double* hi) {
        const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
        if (limits.size() < 2) return false;
        double low = limits.at(0).toDouble();
        double high = limits.at(1).toDouble();
        if (kind == 1 && (low <= 0.0 || high <= 0.0)) return false;
        low = transform(low, kind);
        high = transform(high, kind);
        if (!std::isfinite(low) || !std::isfinite(high) || low == high) return false;
        *lo = std::min(low, high);
        *hi = std::max(low, high);
        return true;
    };
    auto applyDateLimits = [&](const QJsonObject& scale, double* lo, double* hi) {
        const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
        if (limits.size() < 2) return false;
        double low = 0.0, high = 0.0;
        const QString lowText = limits.at(0).toString();
        const QString highText = limits.at(1).toString();
        if (!parseDateValue(lowText, &low) || !parseDateValue(highText, &high))
            return false;
        *lo = std::min(low, high);
        *hi = std::max(low, high);
        return true;
    };
    const bool xLimited = categoricalX
        ? false
        : (xDate ? applyDateLimits(spec_.xScale, &xMin, &xMax)
                 : applyLimits(spec_.xScale, xTrans, &xMin, &xMax));
    const bool yLimited = yDate ? applyDateLimits(spec_.yScale, &yMin, &yMax)
                                : applyLimits(spec_.yScale, yTrans, &yMin, &yMax);
    auto pad = [](double* lo, double* hi, bool limited) {
        if (limited) return;
        double span = *hi - *lo;
        if (span <= 0.0) span = std::max(1.0, std::abs(*hi) * 0.1);
        *lo -= span * 0.05;
        *hi += span * 0.05;
    };
    if (!categoricalX) pad(&xMin, &xMax, xLimited);
    pad(&yMin, &yMax, yLimited);
    if (xMin == xMax) { xMin -= 1.0; xMax += 1.0; }
    if (yMin == yMax) { yMin -= 1.0; yMax += 1.0; }

    auto tickValues = [&](const QJsonObject& scale, int kind,
                          double lo, double hi) {
        QVector<double> ticks;
        const QJsonArray breaks = scale.value(QStringLiteral("breaks")).toArray();
        if (breaks.size() >= 2) {
            for (const QJsonValue& entry : breaks) {
                double value = entry.toDouble();
                if (kind == 1 && value <= 0.0) continue;
                value = transform(value, kind);
                if (value >= lo && value <= hi) ticks << value;
            }
            if (ticks.size() >= 2) return ticks;
        }
        if (kind == 1) {
            const int first = int(std::ceil(lo));
            const int last = int(std::floor(hi));
            for (int i = first; i <= last; ++i) ticks << i;
            if (ticks.size() >= 2) return ticks;
        }
        ticks.clear();
        const int count = 5;
        for (int i = 0; i <= count; ++i)
            ticks << lo + (hi - lo) * i / count;
        return ticks;
    };
    auto tickLabels = [&](const QJsonObject& scale, int kind,
                          const QVector<double>& ticks) {
        QStringList labels;
        const QJsonArray configured = scale.value(QStringLiteral("labels")).toArray();
        if (configured.size() == ticks.size()) {
            for (const QJsonValue& value : configured) labels << value.toString();
            return labels;
        }
        for (double value : ticks)
            labels << axisLabel(value, kind, ticks.last() - ticks.first());
        return labels;
    };
    QVector<double> xTicks = xDate ? dateTicks(spec_.xScale, xMin, xMax)
                                   : tickValues(spec_.xScale, xTrans, xMin, xMax);
    const QVector<double> yTicks = yDate ? dateTicks(spec_.yScale, yMin, yMax)
                                        : tickValues(spec_.yScale, yTrans, yMin, yMax);
    if (categoricalX) {
        xTicks.clear();
        for (int i = 0; i < xCategories.size(); ++i) xTicks << i;
    }
    QStringList xTickLabels = (xDate || categoricalX) ? QStringList()
                                                      : tickLabels(spec_.xScale, xTrans, xTicks);
    QStringList yTickLabels = yDate ? QStringList() : tickLabels(spec_.yScale, yTrans, yTicks);
    if (categoricalX) {
        const QJsonArray configured = spec_.xScale.value(QStringLiteral("labels")).toArray();
        for (int i = 0; i < xCategories.size(); ++i)
            xTickLabels << (configured.size() == xCategories.size()
                                ? configured.at(i).toString()
                                : xCategories[i]);
    }
    if (xDate) {
        const QJsonArray configured = spec_.xScale.value(QStringLiteral("labels")).toArray();
        for (double tick : xTicks)
            xTickLabels << (configured.size() == xTicks.size()
                                ? configured.at(xTicks.indexOf(tick)).toString()
                                : dateLabel(tick, xMax - xMin));
    }
    if (yDate) {
        const QJsonArray configured = spec_.yScale.value(QStringLiteral("labels")).toArray();
        for (double tick : yTicks)
            yTickLabels << (configured.size() == yTicks.size()
                                ? configured.at(yTicks.indexOf(tick)).toString()
                                : dateLabel(tick, yMax - yMin));
    }

    // Facet panels.
    struct PanelData {
        QString label;
        QVector<int> rows;
        int row = 0;
        int col = 0;
    };
    QVector<PanelData> panels;
    int panelCols = 1, panelRows = 1;
    if (faceted && facetType == QLatin1String("wrap")) {
        QStringList keys;
        QHash<QString, int> keyIndex;
        for (int i = 0; i < rows.size(); ++i) {
            const QString key = rows[i].facetA;
            if (!keyIndex.contains(key)) {
                keyIndex[key] = keys.size();
                keys << key;
            }
        }
        panelCols = spec_.facet.value(QStringLiteral("ncol")).toInt(0);
        if (panelCols <= 0)
            panelCols = qMax(1, int(std::ceil(std::sqrt(double(keys.size())))));
        panelRows = qMax(1, (keys.size() + panelCols - 1) / panelCols);
        for (int i = 0; i < keys.size(); ++i) {
            PanelData panel;
            panel.label = facetBy.isEmpty() ? keys[i]
                                            : facetBy + QStringLiteral(": ") + keys[i];
            panel.row = i / panelCols;
            panel.col = i % panelCols;
            panels << panel;
        }
        for (int i = 0; i < rows.size(); ++i)
            panels[keyIndex.value(rows[i].facetA)].rows << i;
    } else if (faceted && facetType == QLatin1String("grid")) {
        QStringList rowKeys, colKeys;
        QHash<QString, int> rowIndex, colIndex;
        if (facetRowColumn >= 0) {
            for (const RowData& row : rows) {
                if (rowIndex.contains(row.facetA)) continue;
                rowIndex[row.facetA] = rowKeys.size();
                rowKeys << row.facetA;
            }
        }
        if (facetColColumn >= 0) {
            for (const RowData& row : rows) {
                if (colIndex.contains(row.facetB)) continue;
                colIndex[row.facetB] = colKeys.size();
                colKeys << row.facetB;
            }
        }
        if (rowKeys.isEmpty()) rowKeys << QString();
        if (colKeys.isEmpty()) colKeys << QString();
        panelRows = rowKeys.size();
        panelCols = colKeys.size();
        QHash<QString, int> panelIndex;
        for (int r = 0; r < panelRows; ++r) {
            for (int c = 0; c < panelCols; ++c) {
                PanelData panel;
                panel.row = r;
                panel.col = c;
                if (facetRowColumn >= 0 && facetColColumn >= 0)
                    panel.label = rowKeys.value(r) + QStringLiteral(" / ") +
                                  colKeys.value(c);
                else if (facetRowColumn >= 0)
                    panel.label = rowKeys.value(r);
                else
                    panel.label = colKeys.value(c);
                panelIndex[QString::number(r) + QLatin1Char('/') +
                           QString::number(c)] = panels.size();
                panels << panel;
            }
        }
        for (int i = 0; i < rows.size(); ++i) {
            const int r = facetRowColumn >= 0 ? rowIndex.value(rows[i].facetA) : 0;
            const int c = facetColColumn >= 0 ? colIndex.value(rows[i].facetB) : 0;
            const QString key = QString::number(r) + QLatin1Char('/') +
                                QString::number(c);
            if (panelIndex.contains(key)) panels[panelIndex[key]].rows << i;
        }
    } else {
        PanelData panel;
        panel.rows.reserve(rows.size());
        for (int i = 0; i < rows.size(); ++i) panel.rows << i;
        panels << panel;
    }

    const QString title = spec_.labs.value(QStringLiteral("title")).toString();
    const QString subtitle = spec_.labs.value(QStringLiteral("subtitle")).toString();
    const QString xTitle = spec_.xScale.value(QStringLiteral("title")).toString().isEmpty()
        ? spec_.labs.value(QStringLiteral("x")).toString()
        : spec_.xScale.value(QStringLiteral("title")).toString();
    const QString yTitle = spec_.yScale.value(QStringLiteral("title")).toString().isEmpty()
        ? spec_.labs.value(QStringLiteral("y")).toString()
        : spec_.yScale.value(QStringLiteral("title")).toString();
    const QString xLabel = xTitle.isEmpty() ? QString::fromStdString(spec_.aes.x) : xTitle;
    const QString yLabel = yTitle.isEmpty() ? QString::fromStdString(spec_.aes.y) : yTitle;
    const QString leftLabel = flip ? xLabel : yLabel;
    const QString bottomLabel = flip ? yLabel : xLabel;
    QString legendTitle = spec_.labs.value(QStringLiteral("color")).toString();
    if (legendTitle.isEmpty()) legendTitle = QString::fromStdString(spec_.aes.color);
    if (legendTitle.isEmpty()) legendTitle = QString::fromStdString(spec_.aes.fill);
    if (legendTitle.isEmpty()) legendTitle = QString::fromStdString(spec_.aes.group);
    if (legendTitle.isEmpty() && anyLayerColor) {
        for (const GraphLayer& layer : spec_.layers) {
            if (!layer.aes.color.empty()) { legendTitle = QString::fromStdString(layer.aes.color); break; }
            if (!layer.aes.fill.empty()) { legendTitle = QString::fromStdString(layer.aes.fill); break; }
            if (!layer.aes.group.empty()) { legendTitle = QString::fromStdString(layer.aes.group); break; }
        }
    }
    const bool hasLegend = continuousColor ||
                           ((colorColumn >= 0 || groupColumn >= 0 || anyLayerColor) &&
                            groupNames.size() > 1);
    const int legendWidth = hasLegend ? qMin(150, width() / 3) : 0;
    const int top = 8 + (title.isEmpty() ? 0 : metrics.height() + 8) +
                    (subtitle.isEmpty() ? 0 : metrics.height() + 2);
    const int bottom = 12 + metrics.height() * 2 + 8;
    const int yTitleSpace = leftLabel.isEmpty() ? 0 : metrics.height() + 6;
    const int tickSpace = metrics.horizontalAdvance(QStringLiteral("000000")) + 10;
    const int left = 8 + yTitleSpace + tickSpace + 8;
    const int right = 12 + legendWidth;
    const QRectF area(rect().left() + left, rect().top() + top,
                      rect().width() - left - right,
                      rect().height() - top - bottom);
    if (area.width() < 80 || area.height() < 60) {
        drawMessage(QStringLiteral("Panel too small for a graph"), text);
        return;
    }
    const int gap = 8;
    const int stripHeight = faceted ? metrics.height() + 4 : 0;
    const double panelWidth = (area.width() - gap * (panelCols - 1)) / panelCols;
    const double panelHeight = (area.height() - gap * (panelRows - 1)) / panelRows;
    if (panelWidth < 50 || panelHeight < 50) {
        drawMessage(QStringLiteral("Panel too small for facets"), text);
        return;
    }

    auto mapX = [&](double x, const QRectF& rect) {
        return rect.left() + (x - xMin) / (xMax - xMin) * rect.width();
    };
    auto mapY = [&](double y, const QRectF& rect) {
        return rect.bottom() - (y - yMin) / (yMax - yMin) * rect.height();
    };
    auto mapH = [&](double y, const QRectF& rect) {
        return rect.left() + (y - yMin) / (yMax - yMin) * rect.width();
    };
    auto mapV = [&](double x, const QRectF& rect) {
        return rect.bottom() - (x - xMin) / (xMax - xMin) * rect.height();
    };
    auto mapPoint = [&](double x, double y, const QRectF& rect) {
        return flip ? QPointF(mapH(y, rect), mapV(x, rect))
                    : QPointF(mapX(x, rect), mapY(y, rect));
    };
    auto paletteColor = [&](int group) {
        return palette[(group < 0 ? 0 : group) % palette.size()];
    };
    auto fixedOrPalette = [&](const GraphLayer& layer, int group,
                              const char* key = "color") {
        QColor color = paletteColor(group);
        const QString fixed = jsonString(layer.params, key);
        if (!fixed.isEmpty()) {
            const QColor candidate(fixed);
            if (candidate.isValid()) color = candidate;
        }
        return color;
    };
    auto penStyle = [](const GraphLayer& layer) {
        const QString lineType = jsonString(layer.params, "linetype").toLower();
        if (lineType == QLatin1String("dashed")) return Qt::DashLine;
        if (lineType == QLatin1String("dotted")) return Qt::DotLine;
        return Qt::SolidLine;
    };

    for (const PanelData& panel : panels) {
        const QRectF frame(area.left() + panel.col * (panelWidth + gap),
                           area.top() + panel.row * (panelHeight + gap),
                           panelWidth, panelHeight);
        const QRectF plot = frame.adjusted(0, stripHeight, 0, 0);
        if (plot.width() < 20 || plot.height() < 20) continue;
        painter.fillRect(plot, base);

        if (faceted) {
            QColor strip = base.lighter(spec_.theme == QLatin1String("dark") ? 125 : 108);
            painter.fillRect(QRectF(frame.left(), frame.top(), frame.width(),
                                    stripHeight), strip);
            painter.setPen(text);
            painter.drawText(QRectF(frame.left() + 4, frame.top(),
                                    frame.width() - 8, stripHeight),
                             Qt::AlignLeft | Qt::AlignVCenter, panel.label);
        }

        if (flip) {
            for (double tick : xTicks) {
                const double y = mapV(tick, plot);
                if (drawGrid) {
                    painter.setPen(QPen(grid, 1, Qt::DotLine));
                    painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
                }
                if (panel.col == 0) {
                    painter.setPen(text);
                    painter.drawText(QRectF(area.left() - tickSpace - 4,
                                            y - metrics.height() / 2.0,
                                            tickSpace, metrics.height()),
                                     Qt::AlignRight | Qt::AlignVCenter,
                                     xTickLabels.value(xTicks.indexOf(tick)));
                }
            }
            for (double tick : yTicks) {
                const double x = mapH(tick, plot);
                if (drawGrid) {
                    painter.setPen(QPen(grid, 1, Qt::DotLine));
                    painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
                }
                if (panel.row == panelRows - 1) {
                    painter.setPen(text);
                    painter.drawText(QRectF(x - 50, plot.bottom() + 4, 100,
                                            metrics.height()),
                                     Qt::AlignHCenter | Qt::AlignTop,
                                     yTickLabels.value(yTicks.indexOf(tick)));
                }
            }
        } else {
            for (double tick : yTicks) {
                const double y = mapY(tick, plot);
                if (drawGrid) {
                    painter.setPen(QPen(grid, 1, Qt::DotLine));
                    painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
                }
                if (panel.col == 0) {
                    painter.setPen(text);
                    painter.drawText(QRectF(area.left() - tickSpace - 4,
                                            y - metrics.height() / 2.0,
                                            tickSpace, metrics.height()),
                                     Qt::AlignRight | Qt::AlignVCenter,
                                     yTickLabels.value(yTicks.indexOf(tick)));
                }
            }
            for (double tick : xTicks) {
                const double x = mapX(tick, plot);
                if (drawGrid) {
                    painter.setPen(QPen(grid, 1, Qt::DotLine));
                    painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
                }
                if (panel.row == panelRows - 1) {
                    painter.setPen(text);
                    painter.drawText(QRectF(x - 50, plot.bottom() + 4, 100,
                                            metrics.height()),
                                     Qt::AlignHCenter | Qt::AlignTop,
                                     xTickLabels.value(xTicks.indexOf(tick)));
                }
            }
        }
        painter.setPen(QPen(QColor(text.red(), text.green(), text.blue(), 90), 1));
        painter.drawLine(plot.bottomLeft(), plot.bottomRight());
        painter.drawLine(plot.topLeft(), plot.bottomLeft());

        painter.save();
        painter.setClipRect(plot);
        for (int layerIndex = 0; layerIndex < int(spec_.layers.size()); ++layerIndex) {
            const GraphLayer& layer = spec_.layers[layerIndex];
            const LayerGrouping& grouping = layerGroupings[layerIndex];
            auto groupOf = [&](int rowIndex) {
                const int source = rows[rowIndex].sourceRow;
                return (source >= 0 && source < grouping.groupOf.size())
                    ? grouping.groupOf[source] : rows[rowIndex].group;
            };
            auto colorOf = [&](int rowIndex) {
                const int source = rows[rowIndex].sourceRow;
                if (continuousColor && source >= 0 &&
                    source < grouping.hasColor.size() && grouping.hasColor[source])
                    return gradientColor(grouping.colorValues[source],
                                         colorMinimum, colorMaximum, colorScale);
                return fixedOrPalette(layer, groupOf(rowIndex));
            };
            auto labelOf = [&](int rowIndex) {
                const int source = rows[rowIndex].sourceRow;
                if (grouping.labelColumn >= 0 && source >= 0 &&
                    source < rawRows.size())
                    return valueOf(rawRows[source], grouping.labelColumn);
                return rows[rowIndex].label;
            };
            QVector<QVector<PlotPoint>> grouped(
                qMax(groupNames.size(), grouping.names.size()));
            for (int index : panel.rows) {
                const RowData& row = rows[index];
                PlotPoint point;
                point.x = row.x; point.y = row.y; point.group = groupOf(index);
                if (point.group >= 0 && point.group < grouped.size())
                    grouped[point.group] << point;
            }
            if (layer.geom == "point") {
                const double size = std::clamp(jsonNumber(layer.params, "size", 4.0), 1.0, 14.0);
                const double alpha = std::clamp(jsonNumber(layer.params, "alpha", 0.85), 0.05, 1.0);
                for (int index : panel.rows) {
                    const RowData& row = rows[index];
                    QColor color = colorOf(index);
                    color.setAlphaF(alpha);
                    painter.setPen(QPen(color.darker(125), 0.8));
                    painter.setBrush(color);
                    painter.drawEllipse(mapPoint(row.x, row.y, plot), size / 2.0, size / 2.0);
                }
            } else if (layer.geom == "boxplot") {
                const bool dodge = jsonString(layer.params, "position") == QLatin1String("dodge") &&
                                   grouping.names.size() > 1;
                std::map<std::pair<double, int>, QVector<int>> boxes;
                for (int index : panel.rows)
                    boxes[{rows[index].x, dodge ? groupOf(index) : 0}] << index;
                if (boxes.empty()) continue;
                std::map<double, std::set<int>> xGroups;
                if (dodge)
                    for (int index : panel.rows) xGroups[rows[index].x].insert(groupOf(index));
                QVector<double> xPositions;
                for (const auto& entry : boxes)
                    if (xPositions.isEmpty() || xPositions.last() != entry.first.first)
                        xPositions << entry.first.first;
                double boxWidth = 0.8;
                if (!categoricalX) {
                    double step = 0.0;
                    for (int i = 1; i < xPositions.size(); ++i) {
                        const double delta = xPositions[i] - xPositions[i - 1];
                        if (delta > 0.0 && (step == 0.0 || delta < step)) step = delta;
                    }
                    boxWidth = step > 0.0
                        ? std::clamp(step * 0.7, (xMax - xMin) / 200.0,
                                     (xMax - xMin) / 3.0)
                        : std::clamp((xMax - xMin) / 20.0,
                                     (xMax - xMin) / 200.0,
                                     (xMax - xMin) / 3.0);
                }
                auto quantile = [](const QVector<double>& sorted, double p) {
                    if (sorted.isEmpty()) return 0.0;
                    const double position = (sorted.size() - 1) * p;
                    const int lower = int(std::floor(position));
                    const int upper = int(std::ceil(position));
                    return sorted[lower] + (sorted[upper] - sorted[lower]) *
                                               (position - lower);
                };
                for (const auto& entry : boxes) {
                    QVector<double> values;
                    for (int index : entry.second) values << rows[index].y;
                    std::sort(values.begin(), values.end());
                    if (values.isEmpty()) continue;
                    const double xPos = entry.first.first;
                    double slot = boxWidth;
                    double centerPos = xPos;
                    if (dodge) {
                        const std::set<int>& set = xGroups.at(xPos);
                        const int count = int(set.size());
                        const int position = int(std::distance(set.begin(),
                                                               set.find(entry.first.second)));
                        slot = boxWidth / qMax(1, count);
                        centerPos = xPos + (position - (count - 1) / 2.0) * slot;
                    }
                    const double q1 = quantile(values, 0.25);
                    const double median = quantile(values, 0.5);
                    const double q3 = quantile(values, 0.75);
                    const double iqr = q3 - q1;
                    const double fenceLow = q1 - 1.5 * iqr;
                    const double fenceHigh = q3 + 1.5 * iqr;
                    double whiskerLow = values.first();
                    double whiskerHigh = values.last();
                    for (double value : values) {
                        if (value >= fenceLow) { whiskerLow = value; break; }
                    }
                    for (int i = values.size() - 1; i >= 0; --i) {
                        if (values[i] <= fenceHigh) { whiskerHigh = values[i]; break; }
                    }
                    const int firstIndex = entry.second.first();
                    QColor color = continuousColor
                        ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                        colorMinimum, colorMaximum, colorScale)
                        : fixedOrPalette(layer, groupOf(firstIndex),
                                         layer.params.contains(QStringLiteral("fill"))
                                             ? "fill" : "color");
                    const QColor line = color.darker(135);
                    QColor fill = color;
                    fill.setAlphaF(0.55);
                    painter.setPen(QPen(line, 1.1));
                    painter.setBrush(fill);
                    if (flip) {
                        const double center = mapV(centerPos, plot);
                        const double half = std::abs(mapV(centerPos - slot / 2.0, plot) -
                                                     mapV(centerPos + slot / 2.0, plot)) / 2.0;
                        const double left = mapH(q1, plot);
                        const double right = mapH(q3, plot);
                        const double cap = half / 2.0;
                        painter.drawRect(QRectF(QPointF(std::min(left, right), center - half),
                                                QPointF(std::max(left, right), center + half)));
                        painter.setPen(QPen(line, 1.6));
                        painter.drawLine(QPointF(mapH(median, plot), center - half),
                                         QPointF(mapH(median, plot), center + half));
                        painter.setPen(QPen(line, 1.1));
                        painter.drawLine(QPointF(mapH(q3, plot), center),
                                         QPointF(mapH(whiskerHigh, plot), center));
                        painter.drawLine(QPointF(mapH(q1, plot), center),
                                         QPointF(mapH(whiskerLow, plot), center));
                        painter.drawLine(QPointF(mapH(whiskerHigh, plot), center - cap),
                                         QPointF(mapH(whiskerHigh, plot), center + cap));
                        painter.drawLine(QPointF(mapH(whiskerLow, plot), center - cap),
                                         QPointF(mapH(whiskerLow, plot), center + cap));
                        painter.setBrush(color);
                        painter.setPen(QPen(line, 0.8));
                        for (double value : values) {
                            if (value >= fenceLow && value <= fenceHigh) continue;
                            painter.drawEllipse(QPointF(mapH(value, plot), center), 2.2, 2.2);
                        }
                    } else {
                        const double left = mapX(centerPos - slot / 2.0, plot);
                        const double right = mapX(centerPos + slot / 2.0, plot);
                        const double top = mapY(q3, plot);
                        const double bottom = mapY(q1, plot);
                        painter.drawRect(QRectF(QPointF(left, std::min(top, bottom)),
                                                QPointF(right, std::max(top, bottom))));
                        painter.setPen(QPen(line, 1.6));
                        painter.drawLine(QPointF(left, mapY(median, plot)),
                                         QPointF(right, mapY(median, plot)));
                        const double center = mapX(centerPos, plot);
                        const double cap = (right - left) / 4.0;
                        painter.setPen(QPen(line, 1.1));
                        painter.drawLine(QPointF(center, mapY(q3, plot)),
                                         QPointF(center, mapY(whiskerHigh, plot)));
                        painter.drawLine(QPointF(center, mapY(q1, plot)),
                                         QPointF(center, mapY(whiskerLow, plot)));
                        painter.drawLine(QPointF(center - cap, mapY(whiskerHigh, plot)),
                                         QPointF(center + cap, mapY(whiskerHigh, plot)));
                        painter.drawLine(QPointF(center - cap, mapY(whiskerLow, plot)),
                                         QPointF(center + cap, mapY(whiskerLow, plot)));
                        painter.setBrush(color);
                        painter.setPen(QPen(line, 0.8));
                        for (double value : values) {
                            if (value >= fenceLow && value <= fenceHigh) continue;
                            painter.drawEllipse(QPointF(center, mapY(value, plot)), 2.2, 2.2);
                        }
                    }
                }
            } else if (layer.geom == "violin") {
                const bool dodge = jsonString(layer.params, "position") == QLatin1String("dodge") &&
                                   grouping.names.size() > 1;
                std::map<std::pair<double, int>, QVector<int>> groups;
                for (int index : panel.rows)
                    groups[{rows[index].x, dodge ? groupOf(index) : 0}] << index;
                if (groups.empty()) continue;
                std::map<double, std::set<int>> xGroups;
                if (dodge)
                    for (int index : panel.rows) xGroups[rows[index].x].insert(groupOf(index));
                QVector<double> xPositions;
                for (const auto& entry : groups)
                    if (xPositions.isEmpty() || xPositions.last() != entry.first.first)
                        xPositions << entry.first.first;
                double width = 0.8;
                if (!categoricalX) {
                    double step = 0.0;
                    for (int i = 1; i < xPositions.size(); ++i) {
                        const double delta = xPositions[i] - xPositions[i - 1];
                        if (delta > 0.0 && (step == 0.0 || delta < step)) step = delta;
                    }
                    width = step > 0.0
                        ? std::clamp(step * 0.8, (xMax - xMin) / 200.0,
                                     (xMax - xMin) / 3.0)
                        : std::clamp((xMax - xMin) / 20.0,
                                     (xMax - xMin) / 200.0,
                                     (xMax - xMin) / 3.0);
                }
                const double alpha = std::clamp(
                    jsonNumber(layer.params, "alpha", 0.45), 0.05, 1.0);
                for (const auto& entry : groups) {
                    QVector<double> values;
                    for (int index : entry.second) values << rows[index].y;
                    if (values.size() < 2) continue;
                    const double xPos = entry.first.first;
                    double slot = width;
                    double centerPos = xPos;
                    if (dodge) {
                        const std::set<int>& set = xGroups.at(xPos);
                        const int count = int(set.size());
                        const int position = int(std::distance(set.begin(),
                                                               set.find(entry.first.second)));
                        slot = width / qMax(1, count);
                        centerPos = xPos + (position - (count - 1) / 2.0) * slot;
                    }
                    std::sort(values.begin(), values.end());
                    double sum = 0.0;
                    for (double value : values) sum += value;
                    const double mean = sum / values.size();
                    double variance = 0.0;
                    for (double value : values) variance += (value - mean) * (value - mean);
                    variance /= std::max(1, int(values.size()) - 1);
                    double bandwidth = 1.06 * std::sqrt(variance) *
                                       std::pow(double(values.size()), -0.2);
                    if (!(bandwidth > 0.0))
                        bandwidth = std::max(1e-9, (values.last() - values.first()) / 5.0);
                    double low = values.first() - 2.0 * bandwidth;
                    double high = values.last() + 2.0 * bandwidth;
                    if (low == high) { low -= 1.0; high += 1.0; }
                    const int steps = 64;
                    QVector<double> density(steps + 1);
                    double maximum = 0.0;
                    for (int i = 0; i <= steps; ++i) {
                        const double y = low + (high - low) * i / steps;
                        double sumDensity = 0.0;
                        for (double value : values) {
                            const double z = (y - value) / bandwidth;
                            sumDensity += std::exp(-0.5 * z * z);
                        }
                        density[i] = sumDensity /
                                     (values.size() * bandwidth * 2.50662827463);
                        maximum = std::max(maximum, density[i]);
                    }
                    if (maximum <= 0.0) continue;
                    const int firstIndex = entry.second.first();
                    QColor color = continuousColor
                        ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                        colorMinimum, colorMaximum, colorScale)
                        : fixedOrPalette(layer, groupOf(firstIndex),
                                         layer.params.contains(QStringLiteral("fill"))
                                             ? "fill" : "color");
                    QPolygonF polygon;
                    const double center = flip ? mapV(centerPos, plot)
                                               : mapX(centerPos, plot);
                    const double half = flip
                        ? std::abs(mapV(centerPos - slot / 2.0, plot) -
                                   mapV(centerPos + slot / 2.0, plot)) / 2.0
                        : std::abs(mapX(centerPos + slot / 2.0, plot) - center);
                    for (int i = 0; i <= steps; ++i) {
                        const double y = low + (high - low) * i / steps;
                        const double offset = half * density[i] / maximum;
                        polygon << (flip
                            ? QPointF(mapH(y, plot), center + offset)
                            : QPointF(center + offset, mapY(y, plot)));
                    }
                    for (int i = steps; i >= 0; --i) {
                        const double y = low + (high - low) * i / steps;
                        const double offset = half * density[i] / maximum;
                        polygon << (flip
                            ? QPointF(mapH(y, plot), center - offset)
                            : QPointF(center - offset, mapY(y, plot)));
                    }
                    QColor fill = color;
                    fill.setAlphaF(alpha);
                    painter.setPen(QPen(color.darker(135),
                                        std::clamp(jsonNumber(layer.params, "linewidth", 1.0),
                                                   0.5, 4.0)));
                    painter.setBrush(fill);
                    painter.drawPolygon(polygon);
                }
            } else if (layer.geom == "line" || layer.geom == "path" ||
                       layer.geom == "step") {
                const double width = std::clamp(jsonNumber(layer.params, "linewidth", 1.6),
                                                0.5, 6.0);
                for (int group = 0; group < grouped.size(); ++group) {
                    QVector<PlotPoint> line = grouped[group];
                    if (line.size() < 2) continue;
                    if (layer.geom != "path")
                        std::sort(line.begin(), line.end(),
                                  [](const PlotPoint& a, const PlotPoint& b) {
                                      return a.x < b.x;
                                  });
                    QColor color = continuousColor
                        ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                        colorMinimum, colorMaximum, colorScale)
                        : fixedOrPalette(layer, group);
                    painter.setPen(QPen(color, width, penStyle(layer),
                                        Qt::RoundCap, Qt::RoundJoin));
                    QPainterPath path;
                    path.moveTo(mapPoint(line[0].x, line[0].y, plot));
                    for (int i = 1; i < line.size(); ++i) {
                        if (layer.geom == "step") {
                            path.lineTo(mapPoint(line[i].x, line[i - 1].y, plot));
                            path.lineTo(mapPoint(line[i].x, line[i].y, plot));
                        } else {
                            path.lineTo(mapPoint(line[i].x, line[i].y, plot));
                        }
                    }
                    painter.drawPath(path);
                }
            } else if (layer.geom == "area" || layer.geom == "ribbon") {
                const bool ribbon = layer.geom == "ribbon";
                const double baseline = (yTrans == 0 && yMin <= 0.0 && yMax >= 0.0)
                    ? 0.0 : yMin;
                const double alpha = std::clamp(
                    jsonNumber(layer.params, "alpha", 0.35), 0.05, 1.0);
                const bool byGroup = grouping.names.size() > 1;
                const int groups = byGroup ? int(grouping.names.size()) : 1;
                for (int group = 0; group < groups; ++group) {
                    QVector<int> indices;
                    for (int index : panel.rows) {
                        if (byGroup && groupOf(index) != group) continue;
                        if (ribbon && (!rows[index].hasLo || !rows[index].hasHi)) continue;
                        indices << index;
                    }
                    std::sort(indices.begin(), indices.end(),
                              [&](int a, int b) { return rows[a].x < rows[b].x; });
                    if (indices.size() < 2) continue;
                    QPolygonF polygon;
                    for (int index : indices)
                        polygon << mapPoint(rows[index].x,
                                            ribbon ? rows[index].hi : rows[index].y,
                                            plot);
                    for (int i = indices.size() - 1; i >= 0; --i) {
                        const RowData& row = rows[indices[i]];
                        polygon << mapPoint(row.x, ribbon ? row.lo : baseline, plot);
                    }
                    QColor color = continuousColor
                        ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                        colorMinimum, colorMaximum, colorScale)
                        : fixedOrPalette(layer, group,
                                         layer.params.contains(QStringLiteral("fill"))
                                             ? "fill" : "color");
                    color.setAlphaF(alpha);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(color);
                    painter.drawPolygon(polygon);
                }
            } else if (layer.geom == "smooth") {
                const bool byGroup = grouping.names.size() > 1;
                const int groups = byGroup ? grouped.size() : 1;
                for (int group = 0; group < groups; ++group) {
                    QVector<PlotPoint> set = byGroup ? grouped[group] : QVector<PlotPoint>();
                    if (!byGroup)
                        for (int index : panel.rows) {
                            const RowData& row = rows[index];
                            set << PlotPoint{row.x, row.y, groupOf(index)};
                        }
                    const OLSFit fit = fitOls(set);
                    if (!fit.valid) continue;
                    QColor color = continuousColor
                        ? gradientColor((colorMinimum + colorMaximum) / 2.0,
                                        colorMinimum, colorMaximum, colorScale)
                        : fixedOrPalette(layer, group);
                    const bool se = jsonBool(layer.params, "se", true);
                    if (se && fit.n > 2) {
                        QPainterPath band;
                        const int steps = 60;
                        QVector<QPointF> lower, upper;
                        for (int i = 0; i <= steps; ++i) {
                            const double x = xMin + (xMax - xMin) * i / steps;
                            const double y = fit.at(x);
                            const double width = 1.96 * fit.seAt(x);
                            lower << mapPoint(x, y - width, plot);
                            upper << mapPoint(x, y + width, plot);
                        }
                        band.moveTo(lower.first());
                        for (int i = 1; i < lower.size(); ++i) band.lineTo(lower[i]);
                        for (int i = upper.size() - 1; i >= 0; --i) band.lineTo(upper[i]);
                        band.closeSubpath();
                        QColor fill = color;
                        fill.setAlpha(42);
                        painter.setPen(Qt::NoPen);
                        painter.setBrush(fill);
                        painter.drawPath(band);
                    }
                    painter.setPen(QPen(color, std::clamp(
                        jsonNumber(layer.params, "linewidth", 2.0), 0.5, 6.0),
                        penStyle(layer), Qt::RoundCap));
                    painter.drawLine(mapPoint(xMin, fit.at(xMin), plot),
                                     mapPoint(xMax, fit.at(xMax), plot));
                }
            } else if (layer.geom == "bar" || layer.geom == "col") {
                QVector<double> xs;
                for (int index : panel.rows) xs << rows[index].x;
                std::sort(xs.begin(), xs.end());
                double step = 0.0;
                for (int i = 1; i < xs.size(); ++i) {
                    const double delta = xs[i] - xs[i - 1];
                    if (delta > 0.0 && (step == 0.0 || delta < step)) step = delta;
                }
                double width = step > 0.0 ? step * 0.8 : (xMax - xMin) / 20.0;
                width = std::clamp(width, (xMax - xMin) / 200.0, (xMax - xMin) / 3.0);
                const double baseline = (yTrans == 0 && yMin <= 0.0 && yMax >= 0.0)
                    ? 0.0 : yMin;
                const double alpha = std::clamp(jsonNumber(layer.params, "alpha", 0.85), 0.05, 1.0);
                const bool dodge = jsonString(layer.params, "position") == QLatin1String("dodge") &&
                                   grouping.names.size() > 1;
                std::map<double, std::set<int>> xGroups;
                if (dodge)
                    for (int index : panel.rows) xGroups[rows[index].x].insert(groupOf(index));
                for (int index : panel.rows) {
                    const RowData& row = rows[index];
                    double center = row.x;
                    double slot = width;
                    if (dodge) {
                        const std::set<int>& set = xGroups[row.x];
                        const int count = int(set.size());
                        const int position = int(std::distance(set.begin(), set.find(groupOf(index))));
                        slot = width / qMax(1, count);
                        center = row.x + (position - (count - 1) / 2.0) * slot;
                    }
                    QColor color = colorOf(index);
                    color.setAlphaF(alpha);
                    painter.setPen(QPen(color.darker(120), 0.8));
                    painter.setBrush(color);
                    if (flip) {
                        const double x0 = mapH(baseline, plot);
                        const double x1 = mapH(row.y, plot);
                        const double py = mapV(center, plot);
                        const double half = std::abs(mapV(center - slot / 2.0, plot) -
                                                     mapV(center + slot / 2.0, plot)) / 2.0;
                        painter.drawRect(QRectF(QPointF(std::min(x0, x1), py - half),
                                                QPointF(std::max(x0, x1), py + half)));
                    } else {
                        const double x0 = mapX(center - slot / 2.0, plot);
                        const double x1 = mapX(center + slot / 2.0, plot);
                        const double y0 = mapY(baseline, plot);
                        const double y1 = mapY(row.y, plot);
                        painter.drawRect(QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)),
                                                QPointF(std::max(x0, x1), std::max(y0, y1))));
                    }
                }
            } else if (layer.geom == "errorbar") {
                const double width = std::clamp(jsonNumber(layer.params, "width", 5.0), 1.0, 16.0);
                for (int index : panel.rows) {
                    const RowData& row = rows[index];
                    if (!row.hasLo || !row.hasHi) continue;
                    QColor color = colorOf(index);
                    painter.setPen(QPen(color, std::clamp(
                        jsonNumber(layer.params, "linewidth", 1.2), 0.5, 4.0),
                        penStyle(layer)));
                    const QPointF top = mapPoint(row.x, row.hi, plot);
                    const QPointF bottom = mapPoint(row.x, row.lo, plot);
                    painter.drawLine(top, bottom);
                    if (flip) {
                        painter.drawLine(QPointF(top.x(), top.y() - width),
                                         QPointF(top.x(), top.y() + width));
                        painter.drawLine(QPointF(bottom.x(), bottom.y() - width),
                                         QPointF(bottom.x(), bottom.y() + width));
                    } else {
                        painter.drawLine(QPointF(top.x() - width, top.y()),
                                         QPointF(top.x() + width, top.y()));
                        painter.drawLine(QPointF(bottom.x() - width, bottom.y()),
                                         QPointF(bottom.x() + width, bottom.y()));
                    }
                }
            } else if (layer.geom == "hline" || layer.geom == "vline") {
                const bool horizontal = layer.geom == "hline";
                const double raw = horizontal
                    ? layer.params.value(QStringLiteral("yintercept")).toDouble()
                    : layer.params.value(QStringLiteral("xintercept")).toDouble();
                if ((horizontal ? yTrans : xTrans) == 1 && raw <= 0.0) continue;
                const double value = transform(raw, horizontal ? yTrans : xTrans);
                QColor color = fixedOrPalette(layer, 0);
                painter.setPen(QPen(color, std::clamp(
                    jsonNumber(layer.params, "linewidth", 1.2), 0.5, 4.0),
                    penStyle(layer)));
                if (flip) {
                    if (horizontal)
                        painter.drawLine(QPointF(mapH(value, plot), plot.top()),
                                         QPointF(mapH(value, plot), plot.bottom()));
                    else
                        painter.drawLine(QPointF(plot.left(), mapV(value, plot)),
                                         QPointF(plot.right(), mapV(value, plot)));
                } else if (horizontal) {
                    painter.drawLine(QPointF(plot.left(), mapY(value, plot)),
                                     QPointF(plot.right(), mapY(value, plot)));
                } else {
                    painter.drawLine(QPointF(mapX(value, plot), plot.top()),
                                     QPointF(mapX(value, plot), plot.bottom()));
                }
            } else if (layer.geom == "text") {
                const double size = std::clamp(jsonNumber(layer.params, "size", 9.0), 6.0, 24.0);
                QFont textFont = baseFont;
                textFont.setPointSizeF(size);
                painter.setFont(textFont);
                for (int index : panel.rows) {
                    const RowData& row = rows[index];
                    QString label = labelOf(index);
                    if (label.isEmpty())
                        label = jsonString(layer.params, "label");
                    if (label.isEmpty()) continue;
                    painter.setPen(colorOf(index));
                    painter.drawText(mapPoint(row.x, row.y, plot) + QPointF(4, -4),
                                     label);
                }
                painter.setFont(baseFont);
            }
        }
        painter.restore();
    }

    if (!title.isEmpty()) {
        QFont titleFont = baseFont;
        titleFont.setBold(true);
        titleFont.setPointSize(baseFont.pointSize() + 2);
        painter.setFont(titleFont);
        painter.setPen(text);
        painter.drawText(QRectF(rect().left() + 12, rect().top() + 4,
                                rect().width() - 24, metrics.height() + 6),
                         Qt::AlignLeft | Qt::AlignVCenter, title);
        painter.setFont(baseFont);
    }
    if (!subtitle.isEmpty()) {
        painter.setPen(QColor(text.red(), text.green(), text.blue(), 170));
        painter.drawText(QRectF(rect().left() + 12,
                                rect().top() + 4 + (title.isEmpty() ? 0 : metrics.height() + 8),
                                rect().width() - 24, metrics.height()),
                         Qt::AlignLeft | Qt::AlignVCenter, subtitle);
    }
    painter.setPen(text);
    painter.drawText(QRectF(area.left(), area.bottom() + 4 + metrics.height(),
                            area.width(), metrics.height()),
                     Qt::AlignHCenter | Qt::AlignTop, bottomLabel);
    if (!leftLabel.isEmpty()) {
        painter.save();
        painter.translate(rect().left() + 2, area.center().y());
        painter.rotate(-90);
        const QString visible = metrics.elidedText(
            leftLabel, Qt::ElideRight, int(area.height()));
        painter.drawText(QRectF(-area.height() / 2.0, 0,
                                area.height(), yTitleSpace - 2),
                         Qt::AlignCenter, visible);
        painter.restore();
    }

    if (hasLegend) {
        const int x = qRound(area.right() + 12);
        int y = qRound(area.top());
        painter.setPen(text);
        QFont legendFont = baseFont;
        legendFont.setBold(true);
        painter.setFont(legendFont);
        painter.drawText(QRectF(x, y, legendWidth - 4, metrics.height()),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         legendTitle.isEmpty() ? QStringLiteral("group") : legendTitle);
        painter.setFont(baseFont);
        y += metrics.height() + 6;
        if (continuousColor) {
            const int barHeight = qMin(120, int(area.height() / 2));
            const QRectF bar(x, y, 12, barHeight);
            for (int i = 0; i < barHeight; ++i) {
                const double t = 1.0 - double(i) / qMax(1, barHeight - 1);
                painter.setPen(gradientColor(colorMinimum + (colorMaximum - colorMinimum) * t,
                                             colorMinimum, colorMaximum, colorScale));
                painter.drawLine(QPointF(bar.left(), bar.top() + i),
                                 QPointF(bar.right(), bar.top() + i));
            }
            painter.setPen(text);
            painter.drawText(QRectF(x + 18, y, legendWidth - 22, metrics.height()),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             formatTick(colorMaximum, colorMaximum - colorMinimum));
            painter.drawText(QRectF(x + 18, y + barHeight - metrics.height(),
                                    legendWidth - 22, metrics.height()),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             formatTick(colorMinimum, colorMaximum - colorMinimum));
        } else {
            const int count = std::min(8, int(groupNames.size()));
            for (int i = 0; i < count; ++i) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(palette[i % palette.size()]);
                painter.drawEllipse(QPointF(x + 5, y + metrics.height() / 2.0), 4, 4);
                painter.setPen(text);
                painter.drawText(QRectF(x + 14, y, legendWidth - 18, metrics.height()),
                                 Qt::AlignLeft | Qt::AlignVCenter, groupNames[i]);
                y += metrics.height() + 3;
            }
            if (groupNames.size() > count) {
                painter.setPen(QColor(text.red(), text.green(), text.blue(), 150));
                painter.drawText(QRectF(x + 14, y, legendWidth - 18, metrics.height()),
                                 Qt::AlignLeft | Qt::AlignVCenter,
                                 QStringLiteral("+%1 more").arg(groupNames.size() - count));
            }
        }
    }
}

// ── Live panel ──────────────────────────────────────────────────────────────

QWidget* createLiveGraphView(GraphCanvas* source, int nodeId, int port) {
    return new LiveGraphView(source, nodeId, port);
}

LiveGraphView::LiveGraphView(GraphCanvas* source, int nodeId, int port,
                             QWidget* parent)
    : QWidget(parent), source_(source), nodeId_(nodeId), port_(port) {
    setProperty("econographGraphView", true);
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
    backendBox_->addItem(QStringLiteral("Native"), QStringLiteral("__native__"));
    if (source_ && source_->host() && source_->host()->shell()) {
        for (qnesto::sdk::PlotBackendInterface* candidate :
             source_->host()->shell()->plotBackends().backends()) {
            if (!candidate) continue;
            backendBox_->addItem(candidate->title(), candidate->id());
        }
    }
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

    auto* exportButton = new QPushButton(QStringLiteral("Export"), this);
    exportButton->setObjectName(QStringLiteral("econographGraphExport"));
    exportButton->setToolTip(QStringLiteral("Export this graph as PDF or PNG"));
    exportButton->setAccessibleName(QStringLiteral("Export graph"));
    header->addWidget(exportButton);
    layout->addLayout(header);

    plot_ = new GrammarPlot(this);
    layout->addWidget(plot_, 1);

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
    connect(exportButton, &QPushButton::clicked, this, [this]() {
        exportGraph();
    });

    loadBackend();
    loadInterval();
    applyFrame();
    lastVersion_ = runtime_ ? runtime_->version() : 0;
    updateStatus();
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
        QStringLiteral("PDF (*.pdf);;PNG image (*.png)"));
    if (path.isEmpty()) return;
    if (!path.contains(QLatin1Char('.'))) path += QStringLiteral(".pdf");
    QString error;
    if (!plot_->saveImage(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("Export failed"), error);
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
        int index = selected.isEmpty()
            ? backendBox_->findData(QStringLiteral("__native__"))
            : backendBox_->findData(selected);
        if (index < 0) index = 0;
        backendBox_->setCurrentIndex(index);
    }
    plot_->setBackend(backend);
    plot_->setSpec(spec);
    heading_->setText(graphTitle(spec));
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
    if (backendOverride_ == QLatin1String("__native__")) return QString();
    return backendOverride_.isEmpty() ? spec.backend : backendOverride_;
}

} // namespace econograph
