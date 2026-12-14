// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <QString>
#include <QVector>

namespace ggnative {

struct Point {
    double x = 0.0;
    double y = 0.0;
    double lo = 0.0;
    double hi = 0.0;
    bool hasLo = false;
    bool hasHi = false;
    double xlo = 0.0;
    double xhi = 0.0;
    bool hasXRange = false;
    double xend = 0.0;
    double yend = 0.0;
    bool hasEnd = false;
    double colorValue = 0.0;
    bool hasColor = false;
    QString colorText;
    bool hasColorText = false;
    int group = -1;
    int sourceRow = -1;
    int index = -1;
    double weight = 1.0;
    double zValue = 0.0;
    bool hasZ = false;
    double sizeValue = 0.0;
    bool hasSize = false;
    double alphaValue = 0.0;
    bool hasAlpha = false;
    QString shapeValue;
    int shapeCode = 16;
    bool hasShapeCode = false;
    bool hasShape = false;
    int lineType = -1;
    QVector<qreal> dashPattern;
    QString lineTypeValue;
    double lineWidthValue = 0.0;
    bool hasLineWidth = false;
    QString label;
};

struct Fit {
    bool valid = false;
    double slope = 0.0;
    double intercept = 0.0;
    double meanX = 0.0;
    double sxx = 0.0;
    double sigma = 0.0;
    int n = 0;
    double at(double x) const { return intercept + slope * x; }
    double se(double x) const {
        if (n < 3 || sxx <= 0.0) return 0.0;
        return sigma * std::sqrt(1.0 / n + (x - meanX) * (x - meanX) / sxx);
    }
};

struct LoessCurve {
    bool valid = false;
    QVector<double> x;
    QVector<double> y;
    QVector<double> se;
};

} // namespace ggnative
