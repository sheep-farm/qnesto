// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "ggnative_util.h"

#include "ggnative_extensions.h"

#include <QDate>
#include <QDateTime>
#include <QRegularExpression>
#include <QTextDocument>
#include <QJsonArray>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace ggnative {

const int kLegendShapes[7] = {16, 17, 15, 18, 8, 3, 4};

QVector<QColor> defaultPalette() {
    // Okabe-Ito: distinguishable under the common colour-vision deficiencies.
    return {QColor("#0072B2"), QColor("#E69F00"), QColor("#009E73"),
            QColor("#D55E00"), QColor("#CC79A7"), QColor("#56B4E9"),
            QColor("#F0E442"), QColor("#999999")};
}

QVector<QColor> namedPalette(const QString& name) {
    if (name == QLatin1String("OkabeIto") ||
        name == QLatin1String("okabe_ito") ||
        name == QLatin1String("colorblind")) {
        return {QColor("#0072B2"), QColor("#E69F00"), QColor("#009E73"),
                QColor("#D55E00"), QColor("#CC79A7"), QColor("#56B4E9"),
                QColor("#F0E442"), QColor("#999999")};
    }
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
    if (qnesto::sdk::PaletteExtension* palette =
            findPaletteExtension(name)) {
        QVector<QColor> colors;
        for (const QColor& color : palette->colors())
            if (color.isValid()) colors << color;
        if (!colors.isEmpty()) return colors;
    }
    return defaultPalette();
}

bool number(const QJsonValue& value, double* out) {
    if (!value.isDouble()) return false;
    *out = value.toDouble();
    return std::isfinite(*out);
}

QString columnName(const QJsonObject& aes, const char* key) {
    return aes.value(QString::fromLatin1(key)).toString();
}

QColor gradientColor(double value, double minimum, double maximum,
                     const QJsonObject& scale) {
    const QJsonArray stops = scale.value(QStringLiteral("colors")).toArray();
    if (stops.size() >= 2) {
        QVector<QPair<double, QColor>> colors;
        const QJsonArray positions =
            scale.value(QStringLiteral("values")).toArray();
        for (int i = 0; i < stops.size(); ++i) {
            const QColor color(stops.at(i).toString());
            if (!color.isValid()) continue;
            const double position = positions.size() == stops.size()
                ? positions.at(i).toDouble()
                : double(i) / (stops.size() - 1);
            colors << qMakePair(std::clamp(position, 0.0, 1.0), color);
        }
        if (colors.size() >= 2) {
            std::sort(colors.begin(), colors.end(),
                      [](const QPair<double, QColor>& a,
                         const QPair<double, QColor>& b) {
                          return a.first < b.first;
                      });
            double t = maximum > minimum
                ? std::clamp((value - minimum) / (maximum - minimum), 0.0, 1.0)
                : 0.0;
            if (t <= colors.first().first) return colors.first().second;
            for (int i = 1; i < colors.size(); ++i) {
                if (t > colors[i].first) continue;
                const double span = colors[i].first - colors[i - 1].first;
                const double u = span > 0.0
                    ? (t - colors[i - 1].first) / span : 0.0;
                const QColor& a = colors[i - 1].second;
                const QColor& b = colors[i].second;
                return QColor::fromRgbF(a.redF() * (1 - u) + b.redF() * u,
                                        a.greenF() * (1 - u) + b.greenF() * u,
                                        a.blueF() * (1 - u) + b.blueF() * u);
            }
            return colors.last().second;
        }
    }
    const QColor low(scale.value(QStringLiteral("low")).toString());
    const QColor high(scale.value(QStringLiteral("high")).toString());
    const QColor mid(scale.value(QStringLiteral("mid")).toString());
    const QColor lowColor = low.isValid() ? low : QColor("#132b43");
    const QColor highColor = high.isValid() ? high : QColor("#56b1f7");
    if (maximum <= minimum) return lowColor;
    double t = std::clamp((value - minimum) / (maximum - minimum), 0.0, 1.0);
    if (mid.isValid() && scale.contains(QStringLiteral("midpoint"))) {
        const double midpoint =
            scale.value(QStringLiteral("midpoint")).toDouble();
        if (midpoint > minimum && midpoint < maximum) {
            t = value <= midpoint
                ? 0.5 * (value - minimum) / (midpoint - minimum)
                : 0.5 + 0.5 * (value - midpoint) / (maximum - midpoint);
            t = std::clamp(t, 0.0, 1.0);
        }
    }
    if (scale.contains(QStringLiteral("bins"))) {
        const int bins = std::clamp(
            scale.value(QStringLiteral("bins")).toInt(5), 1, 20);
        t = bins <= 1 ? 0.0
                      : std::floor(t * bins) / double(bins - 1);
        t = std::clamp(t, 0.0, 1.0);
    }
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

QString format(double value, double span) {
    if (std::abs(value) < 1e-10) return QStringLiteral("0");
    const int digits = span < 1.0 ? 3 : span < 10.0 ? 2 : span < 100.0 ? 1 : 0;
    return QString::number(value, 'f', digits);
}

int transKind(const QJsonObject& scale) {
    const QString trans = scale.value(QStringLiteral("trans")).toString().toLower();
    if (trans == QLatin1String("log") || trans == QLatin1String("log10"))
        return 1;
    if (trans == QLatin1String("sqrt")) return 2;
    if (trans == QLatin1String("log2")) return 3;
    if (trans == QLatin1String("ln") || trans == QLatin1String("natural"))
        return 4;
    if (trans == QLatin1String("reciprocal") ||
        trans == QLatin1String("inverse"))
        return 5;
    if (trans == QLatin1String("exp")) return 6;
    if (!trans.isEmpty()) {
        const int extension = extensionTransformKind(trans);
        if (extension != 0) return extension;
    }
    return 0;
}

bool transDomain(double value, int kind) {
    if (kind >= 1000) {
        const auto* extension = transformExtensionForKind(kind);
        return extension ? extension->domain(value) : std::isfinite(value);
    }
    if (kind == 1 || kind == 3 || kind == 4) return value > 0.0;
    if (kind == 5) return value != 0.0;
    return std::isfinite(value);
}

bool parseDashPattern(const QString& text, QVector<qreal>* pattern) {
    if (!pattern) return false;
    QString body = text.trimmed().toLower();
    const int colon = body.indexOf(QLatin1Char(':'));
    if (colon >= 0) {
        const QString prefix = body.left(colon);
        if (prefix != QLatin1String("dash") &&
            prefix != QLatin1String("custom") &&
            prefix != QLatin1String("pattern"))
            return false;
        body = body.mid(colon + 1);
    }
    if (body.isEmpty()) return false;
    QStringList parts = body.split(
        QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    if (parts.size() < 2) return false;
    QVector<qreal> values;
    for (const QString& part : parts) {
        bool ok = false;
        const double value = part.toDouble(&ok);
        if (!ok || value <= 0.0) return false;
        values << value;
    }
    *pattern = values;
    return true;
}

bool hasRichMarkup(const QString& text) {
    return text.contains(QStringLiteral("**")) ||
           text.contains(QStringLiteral("<b>")) ||
           text.contains(QStringLiteral("<i>")) ||
           text.contains(QStringLiteral("<span")) ||
           text.contains(QStringLiteral("<br"));
}

void drawRichText(QPainter& painter, const QRectF& rect, const QString& text,
                  const QFont& font, const QColor& color,
                  Qt::Alignment alignment) {
    if (!hasRichMarkup(text)) {
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(rect, alignment, text);
        return;
    }
    QString html = text;
    if (!html.contains(QLatin1Char('<'))) {
        html = html.toHtmlEscaped();
        html.replace(QStringLiteral("\n"), QStringLiteral("<br/>"));
        QRegularExpression bold(QStringLiteral("\\*\\*(.+?)\\*\\*"));
        html.replace(bold, QStringLiteral("<b>\\1</b>"));
        QRegularExpression italic(QStringLiteral("\\*(.+?)\\*"));
        html.replace(italic, QStringLiteral("<i>\\1</i>"));
    }
    QString align = QStringLiteral("left");
    if (alignment & Qt::AlignHCenter) align = QStringLiteral("center");
    else if (alignment & Qt::AlignRight) align = QStringLiteral("right");
    html = QStringLiteral("<div style=\"color:%1; text-align:%2\">%3</div>")
               .arg(color.name(), align, html);
    QTextDocument document;
    document.setDefaultFont(font);
    document.setDocumentMargin(0);
    document.setHtml(html);
    document.setTextWidth(std::max(1.0, rect.width()));
    const double height = document.size().height();
    double offset = 0.0;
    if (alignment & Qt::AlignVCenter)
        offset = (rect.height() - height) / 2.0;
    else if (alignment & Qt::AlignBottom)
        offset = rect.height() - height;
    painter.save();
    painter.translate(rect.left(), rect.top() + offset);
    document.drawContents(&painter, QRectF(0, 0, rect.width(), height));
    painter.restore();
}

double transform(double value, int kind) {
    if (kind >= 1000) {
        const auto* extension = transformExtensionForKind(kind);
        return extension ? extension->transform(value) : value;
    }
    if (kind == 1) return std::log10(value);
    if (kind == 2) return std::sqrt(value);
    if (kind == 3) return std::log2(value);
    if (kind == 4) return std::log(value);
    if (kind == 5) return 1.0 / value;
    if (kind == 6) return std::exp(value);
    return value;
}

double untransform(double value, int kind) {
    if (kind >= 1000) {
        const auto* extension = transformExtensionForKind(kind);
        return extension ? extension->untransform(value) : value;
    }
    if (kind == 1) return std::pow(10.0, value);
    if (kind == 2) return value * value;
    if (kind == 3) return std::exp2(value);
    if (kind == 4) return std::exp(value);
    if (kind == 5) return value == 0.0 ? 0.0 : 1.0 / value;
    if (kind == 6) return std::log(value);
    return value;
}

bool dateDays(const QJsonValue& value, double* days) {
    if (value.isDouble()) {
        const double numberValue = value.toDouble();
        if (numberValue > 1000.0 && numberValue < 3000.0) {
            const int year = int(std::floor(numberValue));
            const double fraction = numberValue - year;
            const QDate start(year, 1, 1);
            const QDate next(year + 1, 1, 1);
            if (start.isValid() && next.isValid()) {
                *days = start.toJulianDay() +
                        fraction * (next.toJulianDay() - start.toJulianDay());
                return std::isfinite(*days);
            }
        }
        *days = numberValue;
        return std::isfinite(*days);
    }
    const QString text = value.toString().trimmed();
    if (text.isEmpty()) return false;
    QDate date = QDate::fromString(text, Qt::ISODate);
    if (!date.isValid()) date = QDate::fromString(text.left(10), Qt::ISODate);
    if (!date.isValid()) {
        for (const char* pattern : {"yyyy/MM/dd", "MM/dd/yyyy", "dd/MM/yyyy",
                                    "yyyy-MM", "yyyy"}) {
            date = QDate::fromString(text, QString::fromLatin1(pattern));
            if (date.isValid()) break;
        }
    }
    if (!date.isValid()) return false;
    *days = double(date.toJulianDay());
    return true;
}

namespace {
double dateOffsetDays(const QJsonObject& scale) {
    const QJsonValue offset = scale.value(QStringLiteral("dateOffset"));
    if (offset.isDouble()) return offset.toDouble() / 24.0;
    return 0.0;
}

QDateTime dateTimeAt(double days, const QJsonObject& scale) {
    const double whole = std::floor(days);
    const double fraction = std::clamp(days - whole, 0.0, 0.999999);
    QDateTime utc(QDate::fromJulianDay(qint64(whole)),
                  QTime::fromMSecsSinceStartOfDay(
                      int(fraction * 86400000.0)),
                  Qt::UTC);
    if (!utc.isValid()) return utc;
    const QString zoneName =
        scale.value(QStringLiteral("timezone")).toString();
    const QString tz =
        zoneName.isEmpty() ? scale.value(QStringLiteral("tz")).toString()
                           : zoneName;
    if (!tz.isEmpty()) {
        const QTimeZone zone(tz.toUtf8());
        if (zone.isValid()) return utc.toTimeZone(zone);
    }
    return utc.addSecs(qint64(dateOffsetDays(scale) * 86400.0));
}

double rawDaysForLocal(double localDays, const QJsonObject& scale) {
    const double whole = std::floor(localDays);
    const double fraction = std::clamp(localDays - whole, 0.0, 0.999999);
    const QString zoneName =
        scale.value(QStringLiteral("timezone")).toString();
    const QString tz =
        zoneName.isEmpty() ? scale.value(QStringLiteral("tz")).toString()
                           : zoneName;
    if (!tz.isEmpty()) {
        const QTimeZone zone(tz.toUtf8());
        if (zone.isValid()) {
            QDateTime zoned(QDate::fromJulianDay(qint64(whole)),
                            QTime::fromMSecsSinceStartOfDay(
                                int(fraction * 86400000.0)),
                            zone);
            return zoned.toUTC().toMSecsSinceEpoch() / 86400000.0 +
                   2440587.5;
        }
    }
    return localDays - dateOffsetDays(scale);
}
} // namespace

namespace {
QString qtDateFormat(const QString& pattern) {
    if (!pattern.contains(QLatin1Char('%'))) return pattern;
    QString result;
    for (int i = 0; i < pattern.size(); ++i) {
        if (pattern.at(i) != QLatin1Char('%') || i + 1 >= pattern.size()) {
            result += pattern.at(i);
            continue;
        }
        const QChar code = pattern.at(++i);
        if (code == QLatin1Char('Y')) result += QStringLiteral("yyyy");
        else if (code == QLatin1Char('y')) result += QStringLiteral("yy");
        else if (code == QLatin1Char('m')) result += QStringLiteral("MM");
        else if (code == QLatin1Char('d')) result += QStringLiteral("dd");
        else if (code == QLatin1Char('H')) result += QStringLiteral("HH");
        else if (code == QLatin1Char('M')) result += QStringLiteral("mm");
        else if (code == QLatin1Char('S')) result += QStringLiteral("ss");
        else if (code == QLatin1Char('b')) result += QStringLiteral("MMM");
        else if (code == QLatin1Char('B')) result += QStringLiteral("MMMM");
        else if (code == QLatin1Char('e')) result += QStringLiteral("d");
        else result += code;
    }
    return result;
}
} // namespace

QString dateLabel(double days, double span, const QJsonObject& scale) {
    const QDateTime local = dateTimeAt(days, scale);
    if (!local.isValid()) return QString::number(days, 'f', 0);
    const QString configured = scale.value(QStringLiteral("date_labels"))
                                   .toString();
    if (!configured.isEmpty())
        return local.toString(qtDateFormat(configured));
    const QString pattern = span < 0.5 ? QStringLiteral("HH:mm")
        : span < 3.0 ? QStringLiteral("MM-dd HH:mm")
        : span > 365.0 * 3.0 ? QStringLiteral("yyyy")
        : span > 120.0 ? QStringLiteral("yyyy-MM")
                       : QStringLiteral("yyyy-MM-dd");
    return local.toString(pattern);
}

QString timeLabel(double seconds, double span) {
    const qint64 total = qRound64(seconds);
    const qint64 hours = total / 3600;
    const qint64 minutes = (total % 3600) / 60;
    const qint64 secs = total % 60;
    if (span < 60.0)
        return QStringLiteral("%1s").arg(total);
    if (span < 3600.0)
        return QStringLiteral("%1:%2").arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2").arg(hours, 2, 10, QLatin1Char('0'))
        .arg(minutes, 2, 10, QLatin1Char('0'));
}

QVector<double> dateTicks(const QJsonObject& scale, double lo, double hi) {
    QVector<double> ticks;
    const QJsonArray breaks = scale.value(QStringLiteral("breaks")).toArray();
    if (breaks.size() >= 2) {
        for (const QJsonValue& entry : breaks) {
            double day = 0.0;
            if (!dateDays(entry, &day)) continue;
            if (day >= lo && day <= hi) ticks << day;
        }
        if (ticks.size() >= 2) return ticks;
        ticks.clear();
    }
    const double localLo = lo + dateOffsetDays(scale);
    const double localHi = hi + dateOffsetDays(scale);
    const QDate start = QDate::fromJulianDay(qRound64(localLo));
    const QDate end = QDate::fromJulianDay(qRound64(localHi));
    if (!start.isValid() || !end.isValid() || start > end) return ticks;
    auto append = [&](double localDay) {
        const double raw = rawDaysForLocal(localDay, scale);
        if (raw >= lo && raw <= hi) ticks << raw;
    };
    const QString dateBreaks =
        scale.value(QStringLiteral("date_breaks")).toString().trimmed();
    if (!dateBreaks.isEmpty()) {
        const QStringList parts = dateBreaks.split(
            QRegularExpression(QStringLiteral("\\s+")),
            Qt::SkipEmptyParts);
        int count = 1;
        QString unit;
        if (parts.size() >= 2) {
            bool numeric = false;
            const int value = parts.at(0).toInt(&numeric);
            if (numeric) { count = std::max(1, value); unit = parts.at(1); }
            else unit = parts.at(0);
        } else if (!parts.isEmpty()) {
            bool numeric = false;
            const int value = parts.at(0).toInt(&numeric);
            if (numeric) count = std::max(1, value);
            else unit = parts.at(0);
        }
        unit = unit.toLower();
        if (unit.endsWith(QLatin1Char('s'))) unit.chop(1);
        QVector<double> localTicks;
        if (unit == QLatin1String("day") || unit == QLatin1String("week")) {
            const int step = count * (unit == QLatin1String("week") ? 7 : 1);
            for (QDate date = start; date <= end; date = date.addDays(step))
                localTicks << date.toJulianDay();
        } else if (unit == QLatin1String("month")) {
            QDate date(start.year(), start.month(), 1);
            while (date <= end) {
                localTicks << date.toJulianDay();
                date = date.addMonths(count);
            }
        } else if (unit == QLatin1String("year")) {
            for (int year = start.year(); year <= end.year(); year += count)
                localTicks << QDate(year, 1, 1).toJulianDay();
        } else if (unit == QLatin1String("hour")) {
            const double step = double(count) / 24.0;
            double value = std::floor(localLo);
            while (value <= localHi) {
                localTicks << value;
                value += step;
            }
        }
        for (double localTick : localTicks) append(localTick);
        if (!ticks.isEmpty()) return ticks;
    }
    const int span = start.daysTo(end);
    if (span > 365 * 3) {
        for (int year = start.year(); year <= end.year(); ++year)
            append(QDate(year, 1, 1).toJulianDay());
    } else if (span > 120) {
        QDate date(start.year(), start.month(), 1);
        while (date <= end) {
            append(date.toJulianDay());
            date = date.addMonths(1);
        }
    } else {
        const int stepDays = qMax(1, span / 6);
        for (QDate date = start; date <= end; date = date.addDays(stepDays))
            append(date.toJulianDay());
    }
    if (ticks.size() < 2) ticks = {lo, hi};
    return ticks;
}

QStringList scaleExtensionLabels(const QJsonObject& scale,
                                 const QVector<double>& ticks, int kind) {
    QStringList labels;
    const QString extensionId =
        scale.value(QStringLiteral("extension")).toString();
    if (extensionId.isEmpty()) return labels;
    qnesto::sdk::ScaleExtension* extension = findScaleExtension(extensionId);
    if (!extension) return labels;
    QList<double> values;
    for (double tick : ticks) values << untransform(tick, kind);
    labels = extension->labels(values);
    if (labels.size() != ticks.size()) labels.clear();
    return labels;
}

QString axisText(double value, int kind, double span) {
    if (kind != 0) return QString::number(untransform(value, kind), 'g', 4);
    return format(value, span);
}

QVector<double> ticksFor(const QJsonObject& scale, int kind, double lo, double hi) {
    QVector<double> ticks;
    const QJsonArray breaks = scale.value(QStringLiteral("breaks")).toArray();
    if (breaks.size() >= 2) {
        for (const QJsonValue& entry : breaks) {
            double value = entry.toDouble();
            if (!transDomain(value, kind)) continue;
            value = transform(value, kind);
            if (value >= lo && value <= hi) ticks << value;
        }
        if (ticks.size() >= 2) return ticks;
    }
    const QString extensionId =
        scale.value(QStringLiteral("extension")).toString();
    if (!extensionId.isEmpty()) {
        if (qnesto::sdk::ScaleExtension* extension =
                findScaleExtension(extensionId)) {
            const QList<double> breaks = extension->breaks(
                untransform(lo, kind), untransform(hi, kind));
            for (double raw : breaks) {
                if (!transDomain(raw, kind)) continue;
                const double value = transform(raw, kind);
                if (value >= lo && value <= hi) ticks << value;
            }
            if (ticks.size() >= 2) return ticks;
            ticks.clear();
        }
    }
    if (kind == 1) {
        const int first = int(std::ceil(lo));
        const int last = int(std::floor(hi));
        for (int i = first; i <= last; ++i) ticks << i;
        if (ticks.size() >= 2) return ticks;
    }
    ticks.clear();
    for (int i = 0; i <= 5; ++i)
        ticks << lo + (hi - lo) * i / 5;
    return ticks;
}

bool dateLimitsFor(const QJsonObject& scale, double* lo, double* hi) {
    const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
    if (limits.size() < 2) return false;
    double low = 0.0, high = 0.0;
    if (!dateDays(limits.at(0), &low) || !dateDays(limits.at(1), &high))
        return false;
    if (!std::isfinite(low) || !std::isfinite(high) || low == high) return false;
    *lo = std::min(low, high);
    *hi = std::max(low, high);
    return true;
}

bool limitsFor(const QJsonObject& scale, int kind, double* lo, double* hi) {
    const QJsonArray limits = scale.value(QStringLiteral("limits")).toArray();
    if (limits.size() < 2) return false;
    double low = limits.at(0).toDouble();
    double high = limits.at(1).toDouble();
    if (!transDomain(low, kind) || !transDomain(high, kind)) return false;
    low = transform(low, kind);
    high = transform(high, kind);
    if (!std::isfinite(low) || !std::isfinite(high) || low == high) return false;
    *lo = std::min(low, high);
    *hi = std::max(low, high);
    return true;
}



Fit fit(const QVector<Point>& points) {
    Fit result;
    if (points.size() < 2) return result;
    double sumX = 0.0, sumY = 0.0;
    for (const Point& point : points) { sumX += point.x; sumY += point.y; }
    const double mx = sumX / points.size();
    const double my = sumY / points.size();
    double sxx = 0.0, sxy = 0.0;
    for (const Point& point : points) {
        sxx += (point.x - mx) * (point.x - mx);
        sxy += (point.x - mx) * (point.y - my);
    }
    if (sxx <= 0.0) return result;
    result.valid = true;
    result.meanX = mx;
    result.sxx = sxx;
    result.slope = sxy / sxx;
    result.intercept = my - result.slope * mx;
    result.n = points.size();
    double sse = 0.0;
    for (const Point& point : points) {
        const double residual = point.y - result.at(point.x);
        sse += residual * residual;
    }
    result.sigma = result.n > 2 ? std::sqrt(sse / (result.n - 2)) : 0.0;
    return result;
}

bool evaluateFunction(const QString& name, double x, double a, double b,
                      double c, double* y) {
    const double u = b * x;
    double value = 0.0;
    const QString function = name.toLower();
    if (function == QLatin1String("identity") ||
        function == QLatin1String("linear")) {
        value = u;
    } else if (function == QLatin1String("sin")) {
        value = std::sin(u);
    } else if (function == QLatin1String("cos")) {
        value = std::cos(u);
    } else if (function == QLatin1String("tan")) {
        value = std::tan(u);
    } else if (function == QLatin1String("exp")) {
        value = std::exp(u);
    } else if (function == QLatin1String("log") ||
               function == QLatin1String("ln")) {
        if (u <= 0.0) return false;
        value = std::log(u);
    } else if (function == QLatin1String("log10")) {
        if (u <= 0.0) return false;
        value = std::log10(u);
    } else if (function == QLatin1String("sqrt")) {
        if (u < 0.0) return false;
        value = std::sqrt(u);
    } else if (function == QLatin1String("square")) {
        value = u * u;
    } else if (function == QLatin1String("cube")) {
        value = u * u * u;
    } else if (function == QLatin1String("abs")) {
        value = std::abs(u);
    } else if (function == QLatin1String("inverse")) {
        if (u == 0.0) return false;
        value = 1.0 / u;
    } else {
        return false;
    }
    *y = c + a * value;
    return std::isfinite(*y);
}

int parsePointShape(const QJsonObject& params) {
    const QString shapeName =
        params.value(QStringLiteral("shape")).toString().toLower();
    bool numericShape = false;
    int shape = shapeName.toInt(&numericShape);
    if (numericShape) return shape;
    if (shapeName == QLatin1String("square")) return 15;
    if (shapeName == QLatin1String("triangle")) return 17;
    if (shapeName == QLatin1String("diamond")) return 18;
    if (shapeName == QLatin1String("plus")) return 3;
    if (shapeName == QLatin1String("cross")) return 4;
    if (shapeName == QLatin1String("star")) return 8;
    if (shapeName == QLatin1String("open_circle") ||
        shapeName == QLatin1String("circle_open"))
        return 1;
    if (shapeName == QLatin1String("open_square") ||
        shapeName == QLatin1String("square_open"))
        return 0;
    if (shapeName == QLatin1String("open_triangle") ||
        shapeName == QLatin1String("triangle_open"))
        return 2;
    if (shapeName == QLatin1String("open_diamond") ||
        shapeName == QLatin1String("diamond_open"))
        return 5;
    return 16;
}

void drawPointMarker(QPainter& painter, const QPointF& center, int shape,
                     const QColor& color, double radius) {
    const bool filled = shape >= 15 && shape <= 20;
    const bool stroke = shape == 3 || shape == 4 || shape == 8;
    const double r = stroke ? radius * 1.6 : radius;
    painter.setPen(QPen(color.darker(125),
                        stroke ? std::max(1.2, radius * 0.45) : 0.8));
    painter.setBrush(filled ? color : Qt::NoBrush);
    switch (shape) {
    case 0:
    case 15:
        painter.drawRect(QRectF(center.x() - r, center.y() - r, 2 * r,
                                2 * r));
        break;
    case 1:
    case 16:
        painter.drawEllipse(center, r, r);
        break;
    case 2:
    case 17: {
        QPolygonF triangle;
        triangle << QPointF(center.x(), center.y() - r * 1.15)
                 << QPointF(center.x() - r, center.y() + r * 0.85)
                 << QPointF(center.x() + r, center.y() + r * 0.85);
        painter.drawPolygon(triangle);
        break;
    }
    case 5:
    case 18: {
        QPolygonF diamond;
        diamond << QPointF(center.x(), center.y() - r * 1.2)
                << QPointF(center.x() + r * 1.2, center.y())
                << QPointF(center.x(), center.y() + r * 1.2)
                << QPointF(center.x() - r * 1.2, center.y());
        painter.drawPolygon(diamond);
        break;
    }
    case 3:
        painter.drawLine(QPointF(center.x() - r, center.y()),
                         QPointF(center.x() + r, center.y()));
        painter.drawLine(QPointF(center.x(), center.y() - r),
                         QPointF(center.x(), center.y() + r));
        break;
    case 4:
        painter.drawLine(QPointF(center.x() - r, center.y() - r),
                         QPointF(center.x() + r, center.y() + r));
        painter.drawLine(QPointF(center.x() - r, center.y() + r),
                         QPointF(center.x() + r, center.y() - r));
        break;
    case 8:
        painter.drawLine(QPointF(center.x() - r, center.y()),
                         QPointF(center.x() + r, center.y()));
        painter.drawLine(QPointF(center.x(), center.y() - r),
                         QPointF(center.x(), center.y() + r));
        painter.drawLine(QPointF(center.x() - r * 0.7, center.y() - r * 0.7),
                         QPointF(center.x() + r * 0.7, center.y() + r * 0.7));
        painter.drawLine(QPointF(center.x() - r * 0.7, center.y() + r * 0.7),
                         QPointF(center.x() + r * 0.7, center.y() - r * 0.7));
        break;
    default:
        painter.drawEllipse(center, r, r);
        break;
    }
}

void drawArrowHead(QPainter& painter, const QPointF& tip,
                   const QPointF& from, double size, const QColor& color) {
    const double dx = tip.x() - from.x();
    const double dy = tip.y() - from.y();
    const double length = std::hypot(dx, dy);
    if (length <= 0.0 || size <= 0.0) return;
    const double ux = dx / length;
    const double uy = dy / length;
    const double nx = -uy;
    const double ny = ux;
    const double half = size * 0.45;
    QPolygonF head;
    head << tip
         << QPointF(tip.x() - ux * size + nx * half,
                    tip.y() - uy * size + ny * half)
         << QPointF(tip.x() - ux * size - nx * half,
                    tip.y() - uy * size - ny * half);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPolygon(head);
}

double jitterUnit(int index, double salt) {
    const double value =
        std::sin(double(index) * 12.9898 + salt) * 43758.5453;
    return (value - std::floor(value)) * 2.0 - 1.0;
}


// Local linear regression with tricube weights, evaluated on a grid. The
// standard errors use the global residual variance from the OLS fit.
LoessCurve loessFit(const QVector<Point>& points, double span, double xMin,
                    double xMax) {
    LoessCurve result;
    const int n = points.size();
    if (n < 3 || !(xMax > xMin)) return result;
    span = std::clamp(span, 0.05, 1.0);
    int neighbors = std::max(3, int(std::ceil(span * n)));
    neighbors = std::min(neighbors, n);
    const Fit global = fit(points);
    const double sigma2 = global.sigma * global.sigma;
    const int steps = 80;
    result.x.resize(steps + 1);
    result.y.resize(steps + 1);
    result.se.resize(steps + 1);
    std::vector<std::pair<double, int>> distances(n);
    for (int step = 0; step <= steps; ++step) {
        const double target = xMin + (xMax - xMin) * step / steps;
        for (int i = 0; i < n; ++i)
            distances[i] = {std::abs(points[i].x - target), i};
        std::partial_sort(distances.begin(), distances.begin() + neighbors,
                          distances.end());
        const double maxDistance = std::max(1e-12, distances[neighbors - 1].first);
        double s00 = 0.0, s01 = 0.0, s11 = 0.0;
        double sy = 0.0, sxy = 0.0;
        for (int i = 0; i < neighbors; ++i) {
            const int index = distances[i].second;
            const double u = distances[i].first / maxDistance;
            double weight = std::pow(1.0 - u * u * u, 3.0);
            if (!(weight > 0.0)) weight = 1e-9;
            const double x = points[index].x;
            const double y = points[index].y;
            s00 += weight;
            s01 += weight * x;
            s11 += weight * x * x;
            sy += weight * y;
            sxy += weight * x * y;
        }
        double a = 0.0, b = 0.0, variance = 0.0;
        const double det = s00 * s11 - s01 * s01;
        if (std::abs(det) > 1e-12) {
            a = (s11 * sy - s01 * sxy) / det;
            b = (s00 * sxy - s01 * sy) / det;
            variance = sigma2 * (s11 - 2.0 * target * s01 +
                                 target * target * s00) / det;
        } else {
            a = s00 > 0.0 ? sy / s00 : 0.0;
            variance = s00 > 0.0 ? sigma2 / s00 : 0.0;
        }
        result.x[step] = target;
        result.y[step] = a + b * target;
        result.se[step] = std::sqrt(std::max(0.0, variance));
    }
    result.valid = true;
    return result;
}
} // namespace ggnative
