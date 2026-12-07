// SPDX-License-Identifier: LGPL-3.0-or-later
import QtQuick 2.15
import QtLocation 6.2
import QtPositioning 6.2

Item {
    id: root
    anchors.fill: parent

    Map {
        id: map
        anchors.fill: parent
        plugin: Plugin { name: "osm" }
        center: QtPositioning.coordinate(-8, -50)
        zoomLevel: 4

        Repeater {
            model: mapData ? mapData : []
            delegate: Item {
                // Polygon
                MapPolygon {
                    visible: modelData.type === "polygon"
                    path: {
                        var p = []
                        for (var i = 0; i < modelData.coords.length; i++)
                            p.push(QtPositioning.coordinate(modelData.coords[i].lat, modelData.coords[i].lon))
                        return p
                    }
                    color: "steelblue"
                    border.color: "white"
                    border.width: 1
                    opacity: 0.6
                }
                // Polyline
                MapPolyline {
                    visible: modelData.type === "line"
                    path: {
                        var p = []
                        for (var i = 0; i < modelData.coords.length; i++)
                            p.push(QtPositioning.coordinate(modelData.coords[i].lat, modelData.coords[i].lon))
                        return p
                    }
                    line.color: "limegreen"
                    line.width: 3
                }
            }
        }
    }
}
