// SPDX-License-Identifier: LGPL-3.0-or-later
#include "icons.h"

#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>

#include <functional>

namespace {

// Drawn on a 32x32 image shown at 2x device ratio = crisp 16x16 logical
// pixels on both hidpi and normal screens.
QIcon from_paint(const std::function<void(QPainter&)>& draw) {
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    draw(p);
    return QIcon(pm);
}

const QColor kInk(0xd4, 0xd4, 0xd4); // palette text color, hardcoded to theme

QPen pen(qreal width = 1.4) {
    QPen p(kInk, width);
    p.setCapStyle(Qt::RoundCap);
    p.setJoinStyle(Qt::RoundJoin);
    return p;
}

} // namespace

namespace qnesto::icons {

QIcon terminal() {
    return from_paint([](QPainter& p) {
        p.setPen(pen());
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(1.5, 2.5, 13, 11), 2, 2);
        p.drawLine(QPointF(4.5, 6), QPointF(6.5, 8));
        p.drawLine(QPointF(6.5, 8), QPointF(4.5, 10));
        p.drawLine(QPointF(8.5, 10.5), QPointF(11.5, 10.5));
    });
}

QIcon folder() {
    return from_paint([](QPainter& p) {
        p.setPen(pen());
        p.setBrush(Qt::NoBrush);
        QPainterPath tab;
        tab.moveTo(2, 5);
        tab.lineTo(4.5, 2.5);
        tab.lineTo(8, 2.5);
        p.drawPath(tab);
        p.drawRoundedRect(QRectF(2, 4.8, 12, 8.7), 1.5, 1.5);
    });
}

QIcon graph() {
    return from_paint([](QPainter& p) {
        p.setPen(pen(1.2));
        p.drawLine(QPointF(4.5, 11), QPointF(11.5, 4.5));
        p.drawLine(QPointF(4.5, 11), QPointF(11.5, 11.5));
        p.setBrush(kInk);
        p.drawEllipse(QPointF(4.5, 11), 1.6, 1.6);
        p.drawEllipse(QPointF(11.5, 4.5), 1.6, 1.6);
        p.drawEllipse(QPointF(11.5, 11.5), 1.6, 1.6);
    });
}

QIcon chart() {
    return from_paint([](QPainter& p) {
        p.setPen(Qt::NoPen);
        p.setBrush(kInk);
        p.drawRect(QRectF(3, 9, 2.5, 5));
        p.drawRect(QRectF(7, 5.5, 2.5, 8.5));
        p.drawRect(QRectF(11, 3.5, 2.5, 10.5));
    });
}

QIcon panel_bottom(bool closed) {
    // Split-icon family: rounded rect + divider near the base. The
    // chevron points where the panel goes — down to push it away
    // (panel visible), up to pull it back in (panel hidden).
    return from_paint([closed](QPainter& p) {
        p.setPen(pen());
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2, 3, 12, 10), 2, 2);
        p.drawLine(QPointF(2, 10.2), QPointF(14, 10.2));
        if (closed) {
            p.drawLine(QPointF(5, 8.4), QPointF(8, 5.4));
            p.drawLine(QPointF(8, 5.4), QPointF(11, 8.4));
        } else {
            p.drawLine(QPointF(5, 5.2), QPointF(8, 8.2));
            p.drawLine(QPointF(8, 8.2), QPointF(11, 5.2));
        }
    });
}

QIcon panel_right(bool closed) {
    // Divider near the right edge; chevron right to push the panel
    // away, left to bring it back.
    return from_paint([closed](QPainter& p) {
        p.setPen(pen());
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2, 3, 12, 10), 2, 2);
        p.drawLine(QPointF(11.2, 3), QPointF(11.2, 13));
        if (closed) {
            p.drawLine(QPointF(8.5, 5), QPointF(5.5, 8));
            p.drawLine(QPointF(5.5, 8), QPointF(8.5, 11));
        } else {
            p.drawLine(QPointF(5.7, 5), QPointF(8.7, 8));
            p.drawLine(QPointF(8.7, 8), QPointF(5.7, 11));
        }
    });
}

QIcon split() {
    return from_paint([](QPainter& p) {
        p.setPen(pen());
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2, 3, 12, 10), 2, 2);
        p.drawLine(QPointF(8, 3), QPointF(8, 13));
        p.drawLine(QPointF(4.6, 6.2), QPointF(6.4, 8));
        p.drawLine(QPointF(6.4, 8), QPointF(4.6, 9.8));
        p.drawLine(QPointF(11.4, 6.2), QPointF(9.6, 8));
        p.drawLine(QPointF(9.6, 8), QPointF(11.4, 9.8));
    });
}

QIcon chevron_up() {
    return from_paint([](QPainter& p) {
        p.setPen(pen(1.6));
        p.drawLine(QPointF(4, 10), QPointF(8, 6));
        p.drawLine(QPointF(8, 6), QPointF(12, 10));
    });
}
QIcon chevron_down() {
    return from_paint([](QPainter& p) {
        p.setPen(pen(1.6));
        p.drawLine(QPointF(4, 6), QPointF(8, 10));
        p.drawLine(QPointF(8, 10), QPointF(12, 6));
    });
}

QIcon run_green() {
    return from_paint([](QPainter& p) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x3f, 0xb9, 0x50)); // Qt Creator run green
        QPolygonF triangle;
        triangle << QPointF(3, 2) << QPointF(13, 8) << QPointF(3, 14);
        p.drawPolygon(triangle);
        p.setPen(QPen(QColor(0x22, 0x66, 0x2e), 0.9));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(triangle);
    });
}

QIcon close() {
    return from_paint([](QPainter& p) {
        p.setPen(pen(1.6));
        p.drawLine(QPointF(5, 5), QPointF(11, 11));
        p.drawLine(QPointF(11, 5), QPointF(5, 11));
    });
}

} // namespace qnesto::icons
