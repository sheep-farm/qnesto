// SPDX-License-Identifier: LGPL-3.0-or-later
import QtQuick 2.15

Item {
    id: root
    anchors.fill: parent

    property string logText: "[sistema] terminal de observação iniciado\n" +
                             "[dica] digite help e pressione Enter\n"
    property string selecionado: "PETR4"
    property string ultimoPreco: "37.21"
    property bool selecaoManual: false
    property int observacoes: 0
    property var historico: ({})

    Component.onCompleted: {
        for (var i = 0; i < cotacoes.count; ++i) {
            var row = cotacoes.get(i);
            var candles = feed.initial_series(row.ticker)
            root.historico[row.ticker] = []
            for (var j = 0; j < candles.length; ++j)
                root.historico[row.ticker].push(candles[j])
        }
        root.observacoes = root.historico[root.selecionado]
                           ? root.historico[root.selecionado].length : 0
        grafico.requestPaint()
    }

    Rectangle {
        anchors.fill: parent
        color: theme && theme.dark ? "#0d1117" : "#f5f5f5"
    }

    Connections {
        target: feed
        function onQuote(ticker, open, high, low, close) {
            var preco = close.toFixed(2)
            var percent = ((close - open) / open * 100).toFixed(2)
            var texto = (close >= open ? "+" : "") + percent + "%"
            for (var i = 0; i < cotacoes.count; ++i) {
                if (cotacoes.get(i).ticker === ticker) {
                    cotacoes.set(i, { preco: preco, variacao: texto,
                                      subiu: close >= open })
                    break
                }
            }
            if (!root.historico[ticker])
                root.historico[ticker] = []
            root.historico[ticker].push({ o: open, h: high, l: low, c: close })
            if (root.historico[ticker].length > 120)
                root.historico[ticker].shift()
            root.observacoes = root.historico[ticker].length

            logText += "[" + Qt.formatTime(new Date(), "hh:mm:ss") + "] " +
                       ticker + "  " + preco + "  " + texto +
                       (close >= open ? "  ▲" : "  ▼") + "\n"
            if (logText.length > 4000)
                logText = logText.slice(logText.length - 4000)
            fita.append({ texto: ticker + " " + preco +
                                 (close >= open ? "  ▲" : "  ▼") })
            if (fita.count > 14)
                fita.remove(0)
            if (ticker === root.selecionado || !root.selecaoManual) {
                root.selecionado = ticker
                root.ultimoPreco = preco
                grafico.requestPaint()
            }
        }
    }

    function executar(comando) {
        var cmd = comando.trim().toLowerCase();
        if (cmd === "help") {
            logText += "comandos: help | clear | pause | resume | tickers\n";
        } else if (cmd === "clear") {
            logText = "";
        } else if (cmd === "pause") {
            feed.paused = true;
            logText += "feed pausado\n";
        } else if (cmd === "resume") {
            feed.paused = false;
            logText += "feed ativo\n";
        } else if (cmd === "tickers") {
            var nomes = [];
            for (var i = 0; i < cotacoes.count; ++i)
                nomes.push(cotacoes.get(i).ticker);
            logText += nomes.join("  ") + "\n";
        } else if (cmd.length > 0) {
            logText += "comando desconhecido: " + comando + "\n";
        }
    }

    Timer {
        interval: 1200
        running: !feed.paused
        repeat: true
        onTriggered: feed.tick()
    }

    // Header
    Rectangle {
        id: cabecalho
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 34
        color: "#161b22"
        Text {
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: "STOCKS OBSERVER  ·  feed simulado"
            color: "#c9d1d9"
            font.family: "Monospace"
            font.pixelSize: 13
            font.bold: true
        }
        Text {
            anchors.right: parent.right
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: feed.paused ? "● PAUSADO" : "● AO VIVO"
            color: feed.paused ? "#f85149" : "#3fb950"
            font.family: "Monospace"
            font.pixelSize: 12
        }
    }

    // Ticker tape
    Rectangle {
        id: fitaArea
        anchors.top: cabecalho.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 28
        color: "#010409"
        clip: true
        ListView {
            anchors.fill: parent
            model: fita
            orientation: ListView.Horizontal
            boundsBehavior: Flickable.StopAtBounds
            delegate: Text {
                text: model.texto + "      "
                color: "#3fb950"
                font.family: "Monospace"
                font.pixelSize: 12
            }
        }
    }
    ListModel { id: fita }

    // Quotes table header
    Row {
        id: cabecalhoTabela
        anchors.top: fitaArea.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 12
        height: 24
        Text { width: 110; text: "TICKER"; color: "#6e7681"; font.family: "Monospace"; font.pixelSize: 12 }
        Text { width: 110; text: "PREÇO"; color: "#6e7681"; font.family: "Monospace"; font.pixelSize: 12 }
        Text { width: 110; text: "VAR%"; color: "#6e7681"; font.family: "Monospace"; font.pixelSize: 12 }
        Text { width: 110; text: "SINAL"; color: "#6e7681"; font.family: "Monospace"; font.pixelSize: 12 }
    }

    ListView {
        id: tabela
        anchors.top: cabecalhoTabela.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        height: 176
        model: cotacoes
        clip: true
        delegate: Row {
            width: tabela.width
            height: 22
            Text { width: 110; text: model.ticker; color: "#c9d1d9"; font.family: "Monospace"; font.pixelSize: 12 }
            Text { width: 110; text: model.preco; color: "#e6edf3"; font.family: "Monospace"; font.pixelSize: 12 }
            Text { width: 110; text: model.variacao; color: model.subiu ? "#3fb950" : "#f85149"; font.family: "Monospace"; font.pixelSize: 12 }
            Text { width: 110; text: model.subiu ? "▲ alta" : "▼ baixa"; color: "#6e7681"; font.family: "Monospace"; font.pixelSize: 12 }
        }
    }

    ListModel {
        id: cotacoes
        ListElement { ticker: "PETR4"; preco: "37.21"; variacao: "0.00%"; subiu: true }
        ListElement { ticker: "VALE3"; preco: "61.44"; variacao: "0.00%"; subiu: true }
        ListElement { ticker: "ITUB4"; preco: "34.10"; variacao: "0.00%"; subiu: true }
        ListElement { ticker: "BBDC4"; preco: "28.55"; variacao: "0.00%"; subiu: true }
        ListElement { ticker: "ABEV3"; preco: "12.88"; variacao: "0.00%"; subiu: true }
        ListElement { ticker: "WEGE3"; preco: "106.30"; variacao: "0.00%"; subiu: true }
        ListElement { ticker: "MGLU3"; preco: "2.41"; variacao: "0.00%"; subiu: true }
        ListElement { ticker: "B3SA3"; preco: "11.75"; variacao: "0.00%"; subiu: true }
    }

    // Price chart — pure QML Canvas: no Qt Charts dependency.
    Rectangle {
        id: graficoArea
        anchors.top: tabela.bottom
        anchors.bottom: logArea.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        anchors.topMargin: 4
        color: "transparent"

        Item {
            anchors.left: parent.left
            anchors.right: parent.right
            height: 22
            Text {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: root.selecionado + "  ·  " + root.ultimoPreco +
                      "   ·   " + root.observacoes + " obs"
                color: "#c9d1d9"
                font.family: "Monospace"
                font.pixelSize: 12
                font.bold: true
            }
            Row {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                Repeater {
                    model: cotacoes
                    Rectangle {
                        width: 52
                        height: 18
                        color: root.selecionado === model.ticker ? "#1f6feb" : "#161b22"
                        Text {
                            anchors.centerIn: parent
                            text: model.ticker
                            color: root.selecionado === model.ticker ? "#ffffff" : "#8b949e"
                            font.family: "Monospace"
                            font.pixelSize: 10
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                root.selecaoManual = true
                                root.selecionado = model.ticker
                                root.ultimoPreco = cotacoes.get(index).preco
                                root.observacoes = root.historico[model.ticker]
                                                   ? root.historico[model.ticker].length : 0
                                grafico.requestPaint()
                            }
                        }
                    }
                }
            }
        }

        Canvas {
            id: grafico
            anchors.top: parent.top
            anchors.topMargin: 24
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            antialiasing: true
            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()

            onPaint: {
                var ctx = getContext("2d")
                ctx.clearRect(0, 0, width, height)
                if (width <= 0 || height <= 0)
                    return

                ctx.strokeStyle = "#21262d"
                ctx.lineWidth = 1
                for (var g = 1; g < 5; ++g) {
                    var gy = Math.round(height * g / 5) + 0.5
                    ctx.beginPath()
                    ctx.moveTo(0, gy)
                    ctx.lineTo(width, gy)
                    ctx.stroke()
                }
                for (var v = 1; v < 8; ++v) {
                    var vx = Math.round(width * v / 8) + 0.5
                    ctx.beginPath()
                    ctx.moveTo(vx, 0)
                    ctx.lineTo(vx, height)
                    ctx.stroke()
                }

                var serie = root.historico[root.selecionado] || []
                if (serie.length < 2)
                    return

                // Até 120 velas, a mais recente na borda direita.
                var total = Math.min(120, serie.length)
                var inicio = serie.length - total
                var min = serie[inicio].l, max = serie[inicio].h
                for (var i = inicio; i < serie.length; ++i) {
                    min = Math.min(min, serie[i].l)
                    max = Math.max(max, serie[i].h)
                }
                var span = Math.max(0.01, max - min)
                min -= span * 0.12
                max += span * 0.12
                span = max - min

                var passo = width / total
                var largura = Math.max(2, Math.min(9, passo * 0.62))
                function py(valor) { return height - (valor - min) / span * height }
                function px(n) { return (n + 0.5) * passo }

                for (var n = 0; n < total; ++n) {
                    var vela = serie[inicio + n]
                    var x = px(n)
                    var cor = vela.c >= vela.o ? "#3fb950" : "#f85149"

                    ctx.strokeStyle = cor
                    ctx.lineWidth = 1
                    ctx.beginPath()
                    ctx.moveTo(x, py(vela.h))
                    ctx.lineTo(x, py(vela.l))
                    ctx.stroke()

                    var aberta = py(vela.o)
                    var fechada = py(vela.c)
                    ctx.fillStyle = cor
                    ctx.fillRect(x - largura / 2, Math.min(aberta, fechada),
                                 largura, Math.max(1.5, Math.abs(fechada - aberta)))
                }
            }
        }
    }

    // Streaming log
    Rectangle {
        id: logArea
        anchors.bottom: entrada.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 130
        color: "#010409"
        Flickable {
            id: logFlick
            anchors.fill: parent
            anchors.margins: 6
            clip: true
            contentWidth: width
            contentHeight: logItem.height
            Text {
                id: logItem
                width: parent.width
                text: root.logText
                color: "#8b949e"
                font.family: "Monospace"
                font.pixelSize: 11
                wrapMode: Text.WrapAnywhere
            }
            Binding {
                target: logFlick
                property: "contentY"
                value: Math.max(0, logFlick.contentHeight - logFlick.height)
            }
        }
    }

    // Command line
    Rectangle {
        id: entrada
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 34
        color: "#161b22"
        Text {
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: ">"
            color: "#3fb950"
            font.family: "Monospace"
            font.pixelSize: 13
        }
        TextInput {
            id: comando
            anchors.left: parent.left
            anchors.leftMargin: 26
            anchors.right: parent.right
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            color: "#e6edf3"
            font.family: "Monospace"
            font.pixelSize: 13
            onAccepted: {
                var text = comando.text;
                root.logText += "> " + text + "\n";
                root.executar(text);
                comando.text = "";
            }
        }
    }
}
