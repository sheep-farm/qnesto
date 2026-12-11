// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <QJsonObject>
#include <QPainter>
#include <QSize>
#include <QString>

#include <functional>

namespace ggnative {

using PaintCallback = std::function<bool(
    QPainter&, const QJsonObject&, const QJsonObject&, const QSize&, bool,
    QString*)>;

bool paintFacetWrap(QPainter& painter, const QJsonObject& spec,
                    const QJsonObject& data, const QSize& size, bool dark,
                    QString* error, const PaintCallback& paint);
bool paintFacetGrid(QPainter& painter, const QJsonObject& spec,
                    const QJsonObject& data, const QSize& size, bool dark,
                    QString* error, const PaintCallback& paint);

} // namespace ggnative
