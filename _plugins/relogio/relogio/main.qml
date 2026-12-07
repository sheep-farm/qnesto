// SPDX-License-Identifier: LGPL-3.0-or-later
// main.qml — the analog face. No Qt Widgets here: the C++ side just
// embeds this document in a QQuickWidget and returns it as a QWidget.
// The seconds hand sweeps smoothly (16 ms timer, milliseconds included).

import QtQuick 2.15

Item {
    id: root
    anchors.fill: parent

    property var agora: new Date()
    property int diametro: Math.max(140, Math.min(width, height) * 0.72)

    Rectangle {
        anchors.fill: parent
        color: theme && theme.dark ? "#1e1e1e" : "#f5f5f5"
    }

    Timer {
        interval: 16
        running: true
        repeat: true
        onTriggered: root.agora = new Date()
    }

    Item {
        id: face
        width: root.diametro
        height: root.diametro
        anchors.centerIn: parent

        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: theme && theme.dark ? "#262626" : "#ffffff"
            border.color: theme && theme.dark ? "#4b5263" : "#cccccc"
            border.width: 2
        }

        // Twelve ticks; every third one is the hour marker.
        Repeater {
            model: 12
            Item {
                anchors.centerIn: parent
                width: 1
                height: 1
                rotation: index * 30
                Rectangle {
                    x: -width / 2
                    y: -face.height / 2 + 18
                    width: index % 3 === 0 ? 3 : 1
                    height: index % 3 === 0 ? 16 : 9
                    color: index % 3 === 0 ? "#c0caf5" : "#6b7280"
                }
            }
        }

        // Hour hand — tracks hours AND minutes (no jump at the hour).
        Item {
            anchors.centerIn: parent
            width: 1
            height: 1
            rotation: (root.agora.getHours() % 12 +
                       root.agora.getMinutes() / 60.0) * 30
            Rectangle {
                x: -width / 2
                y: -face.height * 0.27 + 14
                width: 7
                height: face.height * 0.27
                radius: 3
                color: "#c0caf5"
                antialiasing: true
            }
        }

        // Minute hand — tracks minutes AND seconds.
        Item {
            anchors.centerIn: parent
            width: 1
            height: 1
            rotation: (root.agora.getMinutes() +
                       root.agora.getSeconds() / 60.0) * 6
            Rectangle {
                x: -width / 2
                y: -face.height * 0.38 + 10
                width: 5
                height: face.height * 0.38
                radius: 2
                color: "#9ece6a"
                antialiasing: true
            }
        }

        // Second hand — smooth sweep, milliseconds included.
        Item {
            anchors.centerIn: parent
            width: 1
            height: 1
            rotation: (root.agora.getSeconds() +
                       root.agora.getMilliseconds() / 1000.0) * 6
            Rectangle {
                x: -width / 2
                y: -face.height * 0.42 + 18
                width: 2
                height: face.height * 0.42
                color: "#e0af68"
                antialiasing: true
            }
        }

        Rectangle {
            width: 12
            height: 12
            anchors.centerIn: parent
            radius: 6
            color: "#7aa2f7"
        }
    }

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: face.bottom
        anchors.topMargin: 16
        text: Qt.formatTime(root.agora, "hh:mm:ss")
        color: "#a9b1d6"
        font.family: "Monospace"
        font.pixelSize: 16
    }
}
