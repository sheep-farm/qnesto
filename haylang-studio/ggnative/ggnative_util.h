// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "ggnative_types.h"

#include <QColor>
#include <QJsonObject>
#include <QJsonValue>
#include <QPainter>
#include <QPointF>
#include <QColor>
#include <QFont>
#include <QPainter>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QVector>

namespace ggnative {

extern const int kLegendShapes[7];
constexpr int kLegendShapeCount = 7;

QVector<QColor> defaultPalette();
QVector<QColor> namedPalette(const QString& name);
bool number(const QJsonValue& value, double* out);
QString columnName(const QJsonObject& aes, const char* key);
QColor gradientColor(double value, double minimum, double maximum,
                     const QJsonObject& scale);
QString format(double value, double span);
int transKind(const QJsonObject& scale);
bool parseDashPattern(const QString& text, QVector<qreal>* pattern);
bool hasRichMarkup(const QString& text);
void drawRichText(QPainter& painter, const QRectF& rect, const QString& text,
                  const QFont& font, const QColor& color,
                  Qt::Alignment alignment);
double transform(double value, int kind);
double untransform(double value, int kind);
bool transDomain(double value, int kind);
bool dateDays(const QJsonValue& value, double* days);
QString dateLabel(double days, double span,
                  const QJsonObject& scale = QJsonObject());
QVector<double> dateTicks(const QJsonObject& scale, double lo, double hi);
QString timeLabel(double seconds, double span);
QString axisText(double value, int kind, double span);
QVector<double> ticksFor(const QJsonObject& scale, int kind, double lo,
                         double hi);
QStringList scaleExtensionLabels(const QJsonObject& scale,
                                 const QVector<double>& ticks, int kind);
bool dateLimitsFor(const QJsonObject& scale, double* lo, double* hi);
bool limitsFor(const QJsonObject& scale, int kind, double* lo, double* hi);
bool evaluateFunction(const QString& name, double x, double a, double b,
                      double c, double* y);
int parsePointShape(const QJsonObject& params);
void drawPointMarker(QPainter& painter, const QPointF& center, int shape,
                     const QColor& color, double radius);
void drawArrowHead(QPainter& painter, const QPointF& tip, const QPointF& from,
                   double size, const QColor& color);
double jitterUnit(int index, double salt);
Fit fit(const QVector<Point>& points);
LoessCurve loessFit(const QVector<Point>& points, double span, double xMin,
                    double xMax);

} // namespace ggnative
