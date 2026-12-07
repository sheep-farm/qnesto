// SPDX-License-Identifier: LGPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    anchors.fill: parent
    property string chartType: "candle"
    function mapRange(label) {
        if (label === "1M") return "1m"
        if (label === "6M") return "6m"
        if (label === "YTD") return "ytd"
        if (label === "1Y") return "1y"
        if (label === "5Y") return "5y"
        return label.toLowerCase()
    }

    Rectangle {
        anchors.fill: parent
        color: "#0d1117"
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 5

        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Text {
                text: feed ? (feed.selectedSymbol || "") : ""
                color: "#d4d4d4"
                font.pixelSize: 20
                font.bold: true
            }
            Text {
                text: feed ? feed.price.toFixed(2) : ""
                color: "#d4d4d4"
                font.pixelSize: 20
            }
            Text {
                text: feed ? ((feed.percent >= 0 ? "+" : "") + feed.percent.toFixed(2) + "%") : ""
                color: feed && feed.percent >= 0 ? "#3fb950" : "#f85149"
                font.pixelSize: 14
            }
            Item { Layout.fillWidth: true }
            Button {
                text: feed && feed.loading ? "..." : "Refresh"
                onClicked: feed.refresh()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 4

            Repeater {
                model: ["1d", "5d", "1m", "6m", "YTD", "1y", "5y"]
                delegate: Button {
                    text: modelData
                    flat: true
                    highlighted: feed && feed.chartRange === root.mapRange(modelData)
                    onClicked: if (feed) feed.setChartRange(root.mapRange(modelData))
                }
            }

            Item { Layout.fillWidth: true }

            Button {
                text: root.chartType === "candle" ? "Candle" : "Line"
                onClicked: root.chartType = root.chartType === "candle" ? "line" : "candle"
            }
        }

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: chartCanvas.width
            contentHeight: height
            clip: true
            flickableDirection: Flickable.HorizontalFlick

            Canvas {
                id: chartCanvas
                width: Math.max(flick.width, (feed && feed.chartPoints ? feed.chartPoints.length * 4 : 0))
                height: flick.height

                onPaint: {
                    var ctx = getContext("2d")
                    ctx.reset()
                    ctx.fillStyle = "#0d1117"
                    ctx.fillRect(0, 0, width, height)

                    var pts = feed ? feed.chartPoints : []
                    if (!pts || pts.length < 2) {
                        ctx.fillStyle = "#8a8a8a"
                        ctx.font = "14px sans-serif"
                        ctx.textAlign = "center"
                        ctx.fillText(feed && feed.loading ? "Carregando..." : "Sem dados", width/2, height/2)
                        return
                    }

                    var minV = pts[0].l, maxV = pts[0].h
                    for (var i = 1; i < pts.length; i++) {
                        if (pts[i].l < minV) minV = pts[i].l
                        if (pts[i].h > maxV) maxV = pts[i].h
                    }
                    var range = maxV - minV
                    if (range === 0) range = 1

                    // Grid
                    ctx.strokeStyle = "#30363d"
                    ctx.lineWidth = 1
                    for (var g = 0; g <= 4; g++) {
                        var gy = 10 + (g / 4) * (height - 20)
                        ctx.beginPath()
                        ctx.moveTo(0, gy)
                        ctx.lineTo(width, gy)
                        ctx.stroke()
                    }

                    if (root.chartType === "candle") {
                        // Candlesticks
                        var barWidth = Math.max(2, (width / pts.length) * 0.7)
                        for (var i = 0; i < pts.length; i++) {
                            var c = pts[i]
                            var x = 10 + (i / (pts.length - 1)) * (width - 20)
                            var oY = height - 10 - ((c.o - minV) / range) * (height - 20)
                            var cY = height - 10 - ((c.c - minV) / range) * (height - 20)
                            var hY = height - 10 - ((c.h - minV) / range) * (height - 20)
                            var lY = height - 10 - ((c.l - minV) / range) * (height - 20)
                            // wick
                            ctx.strokeStyle = c.c >= c.o ? "#3fb950" : "#f85149"
                            ctx.lineWidth = 1
                            ctx.beginPath()
                            ctx.moveTo(x, hY)
                            ctx.lineTo(x, lY)
                            ctx.stroke()
                            // body
                            var bodyTop = Math.min(oY, cY)
                            var bodyH = Math.max(1, Math.abs(oY - cY))
                            ctx.fillStyle = c.c >= c.o ? "#3fb950" : "#f85149"
                            ctx.fillRect(x - barWidth/2, bodyTop, barWidth, bodyH)
                        }
                    } else {
                        // Line
                        ctx.strokeStyle = "#58a6ff"
                        ctx.lineWidth = 2
                        ctx.beginPath()
                        for (var i = 0; i < pts.length; i++) {
                            var x = 10 + (i / (pts.length - 1)) * (width - 20)
                            var y = height - 10 - ((pts[i].c - minV) / range) * (height - 20)
                            if (i === 0) ctx.moveTo(x, y)
                            else ctx.lineTo(x, y)
                        }
                        ctx.stroke()
                    }

                    // Labels
                    ctx.fillStyle = "#8a8a8a"
                    ctx.font = "11px sans-serif"
                    ctx.textAlign = "left"
                    ctx.fillText(maxV.toFixed(2), 5, 12)
                    ctx.fillText(minV.toFixed(2), 5, height - 3)
                }

                Connections {
                    target: feed
                    function onDataChanged() { chartCanvas.requestPaint() }
                }
                Connections {
                    target: root
                    function onChartTypeChanged() { chartCanvas.requestPaint() }
                }
            }
        }
    }
}
