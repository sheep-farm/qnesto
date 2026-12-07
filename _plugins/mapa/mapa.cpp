// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QColor>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QObject>
#include <QPainter>
#include <QPaintEvent>
#include <QString>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QPointer>
#include <QFileDialog>
#include <QWidget>

#include <vector>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_topcomponent.h"
#include "sdk/qnesto_menu.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::MenuAction;
using qnesto::sdk::TopComponent;
using qnesto::sdk::register_top_components;
namespace caps = qnesto::sdk::caps;

namespace {

struct Ring { std::vector<QPointF> pts; };

struct Feature {
    QString name;
    std::vector<Ring> rings;
    std::vector<std::vector<QPointF>> lines;
    bool isLine = false;
};

struct MapWidget : public QWidget {
    std::vector<Feature> features;
    double scale = 1.0;
    QPointF offset{0, 0};
    int hover = -1;
    bool fitted = false;

    MapWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(300, 200);
        setMouseTracking(true);
    }

    bool loadGeoJson(const QString& path) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return false;
        auto doc = QJsonDocument::fromJson(f.readAll());
        if (!doc.isObject()) return false;
        auto feats = doc.object().value("features").toArray();
        features.clear();
        double minx=1e9,miny=1e9,maxx=-1e9,maxy=-1e9;
        for (const auto& fv : feats) {
            auto fobj = fv.toObject();
            auto props = fobj.value("properties").toObject();
            QString name = props.value("nome").toString();
            if (name.isEmpty()) name = props.value("name").toString();
            auto geom = fobj.value("geometry").toObject();
            QString type = geom.value("type").toString();
            Feature feat; feat.name = name;
            if (type == "Polygon") {
                auto rings = geom.value("coordinates").toArray();
                for (const auto& r : rings) {
                    Ring ring;
                    for (const auto& pt : r.toArray()) {
                        auto arr = pt.toArray();
                        double x = arr[0].toDouble();
                        double y = arr[1].toDouble();
                        ring.pts.push_back(QPointF(x, y));
                        minx = std::min(minx, x); maxx = std::max(maxx, x);
                        miny = std::min(miny, y); maxy = std::max(maxy, y);
                    }
                    feat.rings.push_back(ring);
                }
            } else if (type == "LineString") {
                feat.isLine = true;
                std::vector<QPointF> line;
                for (const auto& pt : geom.value("coordinates").toArray()) {
                    auto arr = pt.toArray();
                    double x = arr[0].toDouble();
                    double y = arr[1].toDouble();
                    line.push_back(QPointF(x, y));
                    minx = std::min(minx, x); maxx = std::max(maxx, x);
                    miny = std::min(miny, y); maxy = std::max(maxy, y);
                }
                feat.lines.push_back(line);
            } else if (type == "MultiLineString") {
                feat.isLine = true;
                for (const auto& ls : geom.value("coordinates").toArray()) {
                    std::vector<QPointF> line;
                    for (const auto& pt : ls.toArray()) {
                        auto arr = pt.toArray();
                        double x = arr[0].toDouble();
                        double y = arr[1].toDouble();
                        line.push_back(QPointF(x, y));
                        minx = std::min(minx, x); maxx = std::max(maxx, x);
                        miny = std::min(miny, y); maxy = std::max(maxy, y);
                    }
                    feat.lines.push_back(line);
                }
            }
            features.push_back(feat);
        }
        fitted = false;
        update();
        return true;
    }

    QPointF worldToScreen(double x, double y) const {
        return QPointF(x * scale + offset.x(), -y * scale + offset.y());
    }

    void paintEvent(QPaintEvent*) override {
        if (!fitted && !features.empty()) {
            double minx=1e9,miny=1e9,maxx=-1e9,maxy=-1e9;
            for (const auto& f : features) {
                for (const auto& ring : f.rings)
                    for (const auto& pt : ring.pts) { minx=std::min(minx,pt.x()); maxx=std::max(maxx,pt.x()); miny=std::min(miny,pt.y()); maxy=std::max(maxy,pt.y()); }
                for (const auto& line : f.lines)
                    for (const auto& pt : line) { minx=std::min(minx,pt.x()); maxx=std::max(maxx,pt.x()); miny=std::min(miny,pt.y()); maxy=std::max(maxy,pt.y()); }
            }
            double w = maxx - minx, h = maxy - miny;
            if (w > 0 && h > 0 && width() > 0 && height() > 0) {
                double sx = (width() - 40) / w;
                double sy = (height() - 40) / h;
                scale = std::min(sx, sy);
                offset = QPointF(-(minx + maxx) / 2.0 * scale + width() / 2.0,
                                (miny + maxy) / 2.0 * scale + height() / 2.0);
                fitted = true;
            }
        }
        QPainter p(this);
        p.fillRect(rect(), QColor("#1e1e1e"));
        p.setRenderHint(QPainter::Antialiasing);
        for (size_t i = 0; i < features.size(); ++i) {
            const auto& f = features[i];
            bool isHover = (int)i == hover;
            if (f.isLine) {
                for (const auto& line : f.lines) {
                    if (line.empty()) continue;
                    QPolygonF poly;
                    for (const auto& pt : line)
                        poly << worldToScreen(pt.x(), pt.y());
                    p.setPen(QPen(isHover ? QColor("#f7768e") : QColor("#9ece6a"), 2));
                    p.drawPolyline(poly);
                }
            } else {
                for (const auto& ring : f.rings) {
                    if (ring.pts.empty()) continue;
                    QPolygonF poly;
                    for (const auto& pt : ring.pts)
                        poly << worldToScreen(pt.x(), pt.y());
                    p.setBrush(isHover ? QColor(80, 120, 200, 160) : QColor(60, 90, 150, 120));
                    p.setPen(QPen(QColor("#4b5263"), 1));
                    p.drawPolygon(poly);
                }
            }
            if (!f.rings.empty() && !f.rings[0].pts.empty() && !f.isLine) {
                double cx = 0, cy = 0;
                for (const auto& pt : f.rings[0].pts) { cx += pt.x(); cy += pt.y(); }
                cx /= f.rings[0].pts.size();
                cy /= f.rings[0].pts.size();
                auto sp = worldToScreen(cx, cy);
                p.setPen(QColor("#d4d4d4"));
                p.drawText(sp, f.name);
            }
        }
    }

    void wheelEvent(QWheelEvent* e) override {
        double factor = e->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
        scale *= factor;
        update();
    }
};

struct Controller {
    HostContext* host = nullptr;
    QPointer<QWidget> viewWidget_;
    [[=TopComponent{"center", "Mapa", caps::Closeable}]]
    QWidget* createMap() {
        auto* w = new MapWidget;
        viewWidget_ = w;
        return w;
    }

    [[=MenuAction{"view/mapa_open", "Open GeoJSON...", "", 1}]]
    void openMap() {
        if (!viewWidget_) createMap();
        auto* map = dynamic_cast<MapWidget*>(viewWidget_.data());
        if (!map) return;
        const QString path = QFileDialog::getOpenFileName(
            viewWidget_, "Open GeoJSON", QString(),
            "GeoJSON (*.geojson *.json);;All files (*)");
        if (!path.isEmpty())
            map->loadGeoJson(path);
    }

    [[=MenuAction{"view/mapa", "Mapa", "", 0}]]
    void viewMapa() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs || !viewWidget_) return;
        int idx = tabs->indexOf(viewWidget_);
        if (idx >= 0) {
            host->shell()->closeTab(viewWidget_);
        } else {
            tabs->addTab(viewWidget_, "Mapa");
            tabs->setCurrentWidget(viewWidget_);
        }
        syncChecked();
    }

    void syncCheckedLater() { QTimer::singleShot(0, [this]() { syncChecked(); }); }
    void syncChecked() {
        if (!host || !host->shell()) return;
        auto* action = host->shell()->menuRegistry().action("view/mapa");
        if (!action) return;
        action->setCheckable(true);
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        bool present = tabs && tabs->indexOf(viewWidget_) >= 0;
        action->setChecked(present);
    }
};
}

class MapaPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "mapa.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host && host->shell()) {
            host->shell()->menuRegistry().registrar(controller_);
            register_top_components(controller_, host);
            auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
            if (tabs) {
                QObject::connect(tabs, &QTabWidget::tabCloseRequested, [this](int) { controller_.syncCheckedLater(); });
                QObject::connect(tabs, &QTabWidget::currentChanged, [this](int) { controller_.syncCheckedLater(); });
            }
            QTimer::singleShot(0, [this]() { controller_.syncChecked(); });
        }
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#include "mapa.moc"
