// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <QColor>
#include <QFont>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QPainter>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace ggnative {

struct LegendState {
    QPainter* painter = nullptr;
    QRectF plot;
    QFont font;
    QColor ink;
    QColor background;
    int margin = 0;
    QColor titleColor;
    bool inside = false;
    double anchorX = 1.0;
    double anchorY = 1.0;
    double justX = 0.5;
    double justY = 0.5;
    double keyScale = 1.0;
    bool reverse = false;
    QString keyGlyph;
    QString colorGuideType;
    QJsonObject overrideAes;
    bool horizontalLegend = false;
    bool legendLeft = false;
    bool legendBottom = false;
    bool legendTop = false;
    bool hasColorLegend = false;
    bool hasSizeLegend = false;
    bool hasAlphaLegend = false;
    bool hasShapeLegend = false;
    bool hasLineTypeLegend = false;
    bool hasLineWidthLegend = false;
    bool hasCountLegend = false;
    bool continuousColor = false;
    int right = 12;
    int secondarySpace = 0;
    int legendPanel = 140;
    int legendGap = 8;
    int legendColumns = 1;
    int legendRows = 0;
    int legendEntryWidth = 0;
    int legendTitleSize = 0;
    int legendHeight = 0;
    int legendTitleHeight = 0;
    int colorBlockHeight = 0;
    int sizeTitleHeight = 0;
    int sizeBlockHeight = 0;
    int alphaTitleHeight = 0;
    int alphaBlockHeight = 0;
    int shapeTitleHeight = 0;
    int shapeBlockHeight = 0;
    int shapeColumns = 1;
    int shapeRows = 0;
    int shapeEntryWidth = 0;
    int lineTypeTitleHeight = 0;
    int lineTypeBlockHeight = 0;
    int lineTypeColumns = 1;
    int lineTypeRows = 0;
    int lineTypeEntryWidth = 0;
    int lineWidthTitleHeight = 0;
    int lineWidthBlockHeight = 0;
    int countTitleHeight = 0;
    int countBlockHeight = 0;
    double colorMinimum = 0.0;
    double colorMaximum = 1.0;
    double binCountMinimum = 0.0;
    double binCountMaximum = 0.0;
    double sizeMinimum = 0.0;
    double sizeMaximum = 1.0;
    double sizeLegendMax = 8.0;
    double alphaMinimum = 0.0;
    double alphaMaximum = 1.0;
    QJsonObject scale;
    QJsonObject binColorScale;
    QJsonValue legendOrder;
    QString legendTitle;
    QString sizeLegendTitle;
    QString alphaLegendTitle;
    QString shapeLegendTitle;
    QString lineTypeLegendTitle;
    QString lineWidthLegendTitle;
    QString countLegendTitle;
    QStringList legendGroups;
    QStringList sizeManualLabels;
    QStringList alphaManualLabels;
    QStringList lineWidthManualLabels;
    QJsonArray sizeManualValues;
    QJsonArray alphaManualValues;
    QJsonArray lineWidthManualValues;
    QStringList shapeLabels;
    QVector<int> shapeCodes;
    QStringList lineTypeLabels;
    QVector<int> lineTypeStyles;
    QJsonObject lineWidthScale;
    double lineWidthMinimum = 0.0;
    double lineWidthMaximum = 1.0;
    double lineWidthLegendMax = 0.0;
    QVector<QColor> palette;
    std::function<double(double, double)> sizeRadius;
    std::function<double(double)> alphaLevel;
};

void paintLegend(LegendState& state);

} // namespace ggnative
