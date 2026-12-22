// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QCoreApplication>
#include <set>
#include <QDebug>
#include <cstdio>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"
#include "econograph_engine.h"
#include "econograph_codeeditor.h"
#include "econograph_hayserver.h"
#include "econograph_canvas.h"
#include "econograph_inspector.h"
#include "econograph_runtime.h"
#include "econograph_liveview.h"
#include "econograph_graphview.h"
#include "econograph_theme.h"

#include <QJsonDocument>
#include <QKeyEvent>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTableView>
#include <QPlainTextEdit>
#include <QHeaderView>
#include <QImage>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QDir>
#include <QMouseEvent>
#include <QProcess>
#include <QWheelEvent>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextLayout>
#include <QTimer>
#include <QPluginLoader>

using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;

namespace {

int failures = 0;
HostContext* testHost = nullptr;
qnesto::sdk::PlotBackendInterface* plotBackend = nullptr;
QPluginLoader* plotBackendLoader = nullptr;

void loadPlotBackend(HostContext* host) {
    QString path = qEnvironmentVariable("ECONOGRAPH_GGNATIVE");
    if (path.isEmpty()) {
        const QString dir = QCoreApplication::applicationDirPath();
        for (const QString& candidate :
             {dir + QStringLiteral("/../haylang-studio/libggnative.so"),
              dir + QStringLiteral("/libggnative.so")}) {
            if (QFileInfo::exists(candidate)) { path = candidate; break; }
        }
    }
    if (path.isEmpty()) return;
    plotBackendLoader = new QPluginLoader(path);
    QObject* instance = plotBackendLoader->instance();
    plotBackend = qobject_cast<qnesto::sdk::PlotBackendInterface*>(instance);
    if (!plotBackend) {
        delete plotBackendLoader;
        plotBackendLoader = nullptr;
        return;
    }
    if (auto* aware = dynamic_cast<qnesto::sdk::PlotExtensionAware*>(plotBackend)) {
        static QList<QPluginLoader*> extensionLoaders;
        if (extensionLoaders.isEmpty()) {
            qnesto::sdk::PlotExtensionRegistry& extensions =
                host && host->shell()
                    ? host->shell()->plotExtensions()
                    : *new qnesto::sdk::PlotExtensionRegistry;
            const QDir dir = QFileInfo(path).absoluteDir();
            for (const QFileInfo& info : dir.entryInfoList(QDir::Files)) {
                const QString name = info.fileName();
                if (!name.startsWith(QStringLiteral("libplot_ext_")))
                    continue;
                auto* loader = new QPluginLoader(info.absoluteFilePath());
                QObject* object = loader->instance();
                auto* extension =
                    dynamic_cast<qnesto::sdk::PlotExtensionInterface*>(object);
                if (!extension) {
                    delete loader;
                    continue;
                }
                for (qnesto::sdk::GeomExtension* geometry : extension->geoms())
                    extensions.addGeom(geometry);
                for (qnesto::sdk::StatExtension* stat : extension->stats())
                    extensions.addStat(stat);
                for (qnesto::sdk::TransformExtension* transform :
                     extension->transforms())
                    extensions.addTransform(transform);
                for (qnesto::sdk::PaletteExtension* palette :
                     extension->palettes())
                    extensions.addPalette(palette);
                for (qnesto::sdk::ScaleExtension* scale : extension->scales())
                    extensions.addScale(scale);
                for (qnesto::sdk::ThemeExtension* theme : extension->themes())
                    extensions.addTheme(theme);
                for (qnesto::sdk::AnnotationExtension* annotation :
                     extension->annotations())
                    extensions.addAnnotation(annotation);
                extensionLoaders << loader;
            }
        }
        aware->setPlotExtensions(host && host->shell()
                                     ? &host->shell()->plotExtensions()
                                     : nullptr);
    }
    if (host && host->shell())
        host->shell()->plotBackends().add(plotBackend);
}

class CountingPlotBackend : public qnesto::sdk::PlotBackendInterface {
public:
    mutable int renders = 0;
    QString id() const override { return QStringLiteral("counting"); }
    QString title() const override { return QStringLiteral("Counting"); }
    QImage render(const QJsonObject&, const QJsonObject&, const QSize& size,
                  bool, QString*) override {
        ++renders;
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        image.fill(QColor("#334155"));
        return image;
    }
};

class FilePlotBackend : public qnesto::sdk::PlotBackendInterface {
public:
    mutable QString lastPath;
    mutable bool fileExisted = false;
    mutable int rows = 0;
    QString id() const override { return QStringLiteral("filebackend"); }
    QString title() const override { return QStringLiteral("File backend"); }
    bool prefersDataFile() const override { return true; }
    QImage render(const QJsonObject&, const QJsonObject&, const QSize& size,
                  bool, QString*) override {
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        image.fill(QColor("#0f172a"));
        return image;
    }
    QImage renderFile(const QJsonObject&, const QString& dataPath,
                      const QSize& size, bool dark, QString* error) override {
        lastPath = dataPath;
        fileExisted = QFile::exists(dataPath);
        const QJsonObject data = qnesto::sdk::readDataFile(dataPath, error);
        rows = data.value(QStringLiteral("n")).toInt();
        return render(QJsonObject(), data, size, dark, error);
    }
};

void check(bool condition, const char* name) {
    if (condition) {
        std::fprintf(stderr, "[PASS] %s\n", name);
    } else {
        ++failures;
        std::fprintf(stderr, "[FAIL] %s\n", name);
    }
}

econograph::Node scriptNode(const char* source) {
    econograph::Node node;
    node.id = 1;
    node.type = econograph::NodeType::Script;
    node.script = source;
    return node;
}

void runTests() {
    using namespace econograph;

    // Project option: run immediately when opened round-trips through JSON.
    {
        Graph flagGraph;
        check(!flagGraph.runOnOpen, "runOnOpen defaults to false");
        flagGraph.runOnOpen = true;
        Graph roundTrip;
        check(roundTrip.fromJson(flagGraph.toJson()) && roundTrip.runOnOpen,
              "runOnOpen round-trips through project JSON");
        Graph legacy;
        check(legacy.fromJson(QJsonObject{{"nodes", QJsonArray{}},
                                          {"edges", QJsonArray{}}}) &&
                  !legacy.runOnOpen,
              "projects without runOnOpen stay manual");
    }

    if (plotBackendLoader) {
        auto* capabilities =
            qobject_cast<qnesto::sdk::PlotCapabilitiesInterface*>(
                plotBackendLoader->instance());
        check(capabilities &&
                  capabilities->capabilities().value("backend").toString() ==
                      "ggnative" &&
                  capabilities->capabilities().value("geoms").toArray().size() >
                      20,
              "the ggnative backend reports capabilities");
    }
    // scriptProgram: @IN substitution and @OUT rewrite.
    {
        Graph graph;
        Node node = scriptNode("@IN[x,1]\n@OUT[y,1] = @IN[x,1] * 2");
        node.nIn = 1;
        node.inputs.resize(1);
        node.inputs[0].kind = PortKind::Number;
        node.inputs[0].number = 3.5;
        node.inputs[0].hasValue = true;
        const std::string program = graph.scriptProgram(node);
        check(program.find("print(\"OUT_1\", 3.5 * 2)") != std::string::npos,
              "scriptProgram substitutes inputs and rewrites outputs");

        std::vector<int> lineMap;
        const std::string debugProgram = graph.scriptProgramForDebug(node, &lineMap);
        check(debugProgram == program && lineMap.size() == 2 &&
                  lineMap[0] == 1 && lineMap[1] == 2,
              "scriptProgramForDebug keeps the generated program and source line map");
    }

    // Debug line mapping survives @SEED, metadata blocks and @GRAPH blocks.
    {
        Graph graph;
        Node node = scriptNode(
            "@IN[x,1]\n"
            "let a = 2\n"
            "@SEED(7)\n"
            "@OUT[y,1] = @IN[x,1] + a");
        node.nIn = 1;
        node.inputs.resize(1);
        node.inputs[0].kind = PortKind::Number;
        node.inputs[0].number = 5;
        node.inputs[0].hasValue = true;
        node.hasSeed = true;
        node.seed = 7;
        std::vector<int> lineMap;
        const std::string program = graph.scriptProgramForDebug(node, &lineMap);
        check(program.rfind("set_seed(7)\n", 0) == 0 && lineMap.size() == 5 &&
                  lineMap[0] == 0 && lineMap[1] == 1 && lineMap[2] == 2 &&
                  lineMap[3] == 3 && lineMap[4] == 4 &&
                  program.find("print(\"OUT_1\", 5 + a)") != std::string::npos,
              "scriptProgramForDebug maps @SEED padding and directives to source lines");
    }

    // applyScriptOutput parses the declared port.
    {
        Graph graph;
        Node node = scriptNode("");
        node.nOut = 1;
        node.outputs.resize(1);
        graph.applyScriptOutput(node, "OUT_1 7.25\n");
        check(node.outputs[0].hasValue &&
                  std::abs(node.outputs[0].number - 7.25) < 1e-12,
              "applyScriptOutput parses the declared port");
    }

    // @TRACE accepts port selectors and expressions.
    {
        Graph graph;
        Node node = scriptNode("@TRACE(data)\n@TRACE(df)\n@IN[data,1]");
        node.nIn = 1;
        node.nOut = 1;
        node.inLabels = {"data"};
        node.outLabels = {"out"};
        const std::string program = graph.scriptProgram(node);
        check(program.find("print((df))") != std::string::npos &&
                  program.find("print((data))") == std::string::npos,
              "@TRACE displays expressions but not port selectors");
    }

    // @SHOW rewrites to a fenced block that the canvas can log verbatim.
    {
        Graph graph;
        Node node = scriptNode("@SHOW(41 + 1)");
        const std::string program = graph.scriptProgram(node);
        check(program.find("ECONO_SHOW_BEGIN") != std::string::npos &&
                  program.find("ECONO_SHOW_END") != std::string::npos,
              "scriptProgram rewrites @SHOW");
        ScriptEvents events;
        graph.parseScriptEvents(
            "ECONO_SHOW_BEGIN\nline one\nline two\nECONO_SHOW_END\n"
            "ECONO_LOG note 7\nplain output\n",
            &events);
        check(events.console.contains(QStringLiteral("line one\nline two")) &&
                  events.console.contains(QStringLiteral("plain output")) &&
                  !events.console.contains(QStringLiteral("ECONO_")) &&
                  events.logs.size() == 1,
              "parseScriptEvents captures the whole console output");
    }

    // @OUT without an assignment only declares a port and must not reach
    // the language (it would be a lexer error).
    {
        Graph graph;
        Node node = scriptNode("@OUT[model,1,Model]\n@OUT[y,1] = 2");
        const std::string program = graph.scriptProgram(node);
        check(program.find("@OUT") == std::string::npos &&
                  program.find("print(\"OUT_1\", 2)") != std::string::npos,
              "declarations without assignment are stripped");
        const std::string bound =
            graph.scriptProgramBound(node, "__in_", "__inlist_", "__out_");
        check(bound.find("@OUT") == std::string::npos,
              "bound programs strip declarations without assignment");
    }

    // scriptProgramBound binds inputs and outputs to session variables.
    {
        Graph graph;
        Node node = scriptNode("@IN[x,1]\n@OUT[y,1] = @IN[x,1] * 2");
        const std::string program =
            graph.scriptProgramBound(node, "__in_", "__inlist_", "__out_");
        check(program.find("__in_1") != std::string::npos &&
                  program.find("__out_1 = __in_1 * 2") != std::string::npos,
              "scriptProgramBound names session variables");
    }

    // Export to Hayashi: topological variables, no engine directives.
    {
        Graph graph;
        const int dataId = graph.addNode(0, 0, NodeType::Script);
        Node* data = graph.find(dataId);
        data->title = "Data";
        data->script = "input df x y\n1 3\n2 5\n3 7\nend\n"
                       "@SHOW(nrow(df))\n@LOG(rows, nrow(df))\n"
                       "@OUT[data,1,DataFrame] = df";
        graph.setupHayScriptNode(*data);

        const int olsId = graph.addNode(200, 0, NodeType::Script);
        Node* ols = graph.find(olsId);
        ols->title = "OLS";
        ols->script = "@IN[data,1,DataFrame]\n"
                      "@OUT[model,1,Model] = ols(y ~ x, @IN[data,1])";
        graph.setupHayScriptNode(*ols);
        check(graph.connect(dataId, 0, olsId, 0), "export fixture connects");

        QString error;
        const QString script = graph.exportHayScript("Export test", &error);
        check(error.isEmpty() && !script.isEmpty(),
              "exportHayScript produces a script");
        check(script.contains(QStringLiteral("let n%1_in_1 = n%2_out_1")
                                  .arg(olsId).arg(dataId)),
              "export binds inputs from upstream outputs");
        check(script.contains(QStringLiteral("n%1_out_1 = df").arg(dataId)) &&
                  script.contains(QStringLiteral("n%1_out_1 = ols(y ~ x, n%1_in_1)")
                                      .arg(olsId)),
              "export rewrites @OUT to plain assignments");
        check(!script.contains(QStringLiteral("@IN")) &&
                  !script.contains(QStringLiteral("@OUT")) &&
                  !script.contains(QStringLiteral("ECONO_")),
              "export leaves no engine directives or control markers");
        check(script.contains(QStringLiteral("print((nrow(df)))")),
              "export turns @SHOW into a plain print");
        check(script.contains(QStringLiteral("print(\"rows\", \"=\", (nrow(df)))")),
              "export turns @LOG into a label/value print");

        const QString hay = QStandardPaths::findExecutable(QStringLiteral("hay"));
        if (!hay.isEmpty()) {
            QTemporaryFile file(QDir::tempPath() +
                                QStringLiteral("/econograph_export_XXXXXX.hay"));
            if (file.open()) {
                file.write(script.toUtf8());
                file.flush();
                QProcess process;
                process.start(hay, {file.fileName()});
                const bool finished = process.waitForFinished(30000);
                const QString output =
                    QString::fromUtf8(process.readAllStandardOutput());
                if (!(finished && process.exitCode() == 0 &&
                      output.contains(QLatin1String("rows = 3")))) {
                    std::fprintf(stderr,
                                 "[FAIL] exported script output: %s\n%s\n",
                                 process.readAllStandardError().constData(),
                                 output.toUtf8().constData());
                }
                check(finished && process.exitCode() == 0 &&
                          output.contains(QLatin1String("rows = 3")),
                      "exported script runs in hay");
            }
        }
    }

    // Export fan-in and @INLIST wrapping.
    {
        Graph graph;
        const int one = graph.addNode(0, 0, NodeType::Script);
        Node* n1 = graph.find(one);
        n1->title = "One";
        n1->script = "@OUT[a,1,Number] = 1";
        graph.setupHayScriptNode(*n1);
        const int two = graph.addNode(0, 0, NodeType::Script);
        Node* n2 = graph.find(two);
        n2->title = "Two";
        n2->script = "@OUT[b,1,Number] = 2";
        graph.setupHayScriptNode(*n2);
        const int fan = graph.addNode(0, 0, NodeType::Script);
        Node* nf = graph.find(fan);
        nf->title = "Fan";
        nf->script = "@IN[items,1,List<Number>]\n"
                     "@OUT[total,1,Number] = nrow(@IN[items,1])";
        graph.setupHayScriptNode(*nf);
        graph.connect(one, 0, fan, 0);
        graph.connect(two, 0, fan, 0);

        const int src = graph.addNode(0, 0, NodeType::Script);
        Node* ns = graph.find(src);
        ns->title = "Model";
        ns->script = "@OUT[m,1,Model] = nil";
        graph.setupHayScriptNode(*ns);
        const int listNode = graph.addNode(0, 0, NodeType::Script);
        Node* nl = graph.find(listNode);
        nl->title = "List";
        nl->script = "@INLIST[models,1,Model]\n@OUT[n,1,Number] = 1";
        graph.setupHayScriptNode(*nl);
        graph.connect(src, 0, listNode, 0);

        QString error;
        const QString script = graph.exportHayScript("Fan", &error);
        check(error.isEmpty() &&
                  script.contains(QStringLiteral("let n%1_in_1 = [n%2_out_1, n%3_out_1]")
                                      .arg(fan).arg(one).arg(two)),
              "export turns numeric fan-in into a list");
        check(script.contains(QStringLiteral("let n%1_inlist_1 = [n%2_out_1]")
                                  .arg(listNode).arg(src)),
              "export wraps a non-list @INLIST source");
    }

    // Feedback graphs have no single-script form yet.
    {
        Graph graph;
        const int a = graph.addNode(0, 0, NodeType::Script);
        Node* na = graph.find(a);
        na->title = "A";
        na->script = "@IN[b,1]\n@OUT[a,1] = @IN[b,1] + 1";
        graph.setupHayScriptNode(*na);
        const int b = graph.addNode(200, 0, NodeType::Script);
        Node* nb = graph.find(b);
        nb->title = "B";
        nb->script = "@IN[a,1]\n@OUT[b,1] = @IN[a,1] + 1";
        graph.setupHayScriptNode(*nb);
        graph.connect(a, 0, b, 0);
        graph.connect(b, 0, a, 0);
        QString error;
        const QString script = graph.exportHayScript("Cycle", &error);
        check(script.isEmpty() && error.contains(QStringLiteral("feedback")),
              "export refuses feedback graphs with a clear error");
    }

    // parseScriptEvents collects macro signals.
    {
        Graph graph;
        ScriptEvents events;
        graph.parseScriptEvents(
            "ECONO_ASSERT false \"must be positive\"\n"
            "ECONO_STOP true \"limit reached\"\n"
            "ECONO_LOG \"alpha\" 0.05\n"
            "ECONO_PAUSE true\n",
            &events);
        check(events.assertFailed && events.stopRequested &&
                  events.pauseRequested && events.logs.size() == 1 &&
                  events.logs[0].first == QStringLiteral("alpha"),
              "parseScriptEvents collects macro signals");
    }

    // Feedback edges read the previous snapshot and preserve the delay flag.
    {
        Graph graph;
        graph.nodes.resize(2);
        Node& source = graph.nodes[0];
        source.id = 1;
        source.nOut = 1;
        source.outputs.resize(1);
        source.outputs[0].number = 10;
        source.outputs[0].hasValue = true;

        Node& sink = graph.nodes[1];
        sink.id = 2;
        sink.nIn = 1;
        sink.inputs.resize(1);

        Edge edge;
        edge.from = 1;
        edge.to = 2;
        edge.feedback = true;
        graph.edges.push_back(edge);

        Graph::OutputSnapshot previous;
        std::vector<PortValue> previousOutputs(1);
        previousOutputs[0].kind = PortKind::Number;
        previousOutputs[0].number = 1;
        previousOutputs[0].hasValue = true;
        previous[1] = previousOutputs;

        Node& target = graph.nodes[1];
        graph.collectInputs(target, &previous);
        check(target.inputs[0].hasValue &&
                  std::abs(target.inputs[0].number - 1.0) < 1e-12 &&
                  target.inputs[0].delayed,
              "feedback inputs read the previous snapshot");
    }

    // Rich values keep their envelope and summary.
    {
        PortValue model;
        model.kind = PortKind::Model;
        model.rich = QJsonObject{{"kind", "model"}, {"modelType", "OlsResult"}};
        model.summary = QStringLiteral("OLS(k=2, n=4)");
        model.hasValue = true;
        check(portValueText(model) == QStringLiteral("OLS(k=2, n=4)"),
              "portValueText renders rich values by summary");
    }
}

void runServerTests() {
    econograph::HayServerClient client;
    if (!client.start()) {
        std::fprintf(stderr, "SKIP hay-server not available\n");
        return;
    }

    QJsonObject df;
    df["kind"] = "dataframe";
    df["n"] = 4;
    QJsonArray columns;
    columns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                               {"values", QJsonArray{1, 2, 3, 4}}});
    columns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                               {"values", QJsonArray{3, 5, 7, 9}}});
    df["columns"] = columns;

    QJsonObject inputs;
    inputs["df"] = QJsonObject{{"value", df}};

    QJsonObject first;
    QString firstError;
    {
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        guard.start(8000);
        client.execute("let m = ols(y ~ x, df)\n__out_1 = m",
                       inputs, {"__out_1"},
                       [&](const QJsonObject& result, const QString& error) {
                           first = result;
                           firstError = error;
                           loop.quit();
                       });
        loop.exec();
    }
    const QJsonObject model = first.value("outputs").toObject()
                                  .value("__out_1").toObject();
    check(firstError.isEmpty() && model.value("kind").toString() == "model" &&
              model.value("modelType").toString() == "OlsResult",
          "hay-server executes OLS and returns a model envelope");

    // A second run that produces no output must not resurrect the old value.
    QJsonObject second;
    QString secondError;
    {
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        guard.start(8000);
        client.execute("let z = 1", inputs, {"__out_1"},
                       [&](const QJsonObject& result, const QString& error) {
                           second = result;
                           secondError = error;
                           loop.quit();
                       });
        loop.exec();
    }
    check(secondError.isEmpty() &&
              !second.value("outputs").toObject().contains("__out_1"),
          "hay-server clears outputs missing from the new run");

    // @IN bindings are aliases: mutating one must leave the producer intact.
    auto run = [&client](const QString& source, const QJsonObject& inputs,
                         const QStringList& outputs) {
        QJsonObject result;
        QString error;
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        guard.start(8000);
        client.execute(source, inputs, outputs,
                       [&](const QJsonObject& response, const QString& message) {
                           result = response;
                           error = message;
                           loop.quit();
                       });
        loop.exec();
        return std::make_pair(result, error);
    };

    const auto [upstream, upstreamError] =
        run("__n1_out_1 = df", {}, {"__n1_out_1"});
    QJsonObject refInputs;
    refInputs["__n2_in_1"] = QJsonObject{{"ref", "__n1_out_1"}};
    const auto [mutated, mutatedError] =
        run("generate __n2_in_1 z = x + y\nreplace __n2_in_1 x = 99",
            refInputs, {});
    const auto [checked, checkedError] =
        run("__check = __n1_out_1", {}, {"__check"});
    const QJsonObject frame =
        checked.value("outputs").toObject().value("__check").toObject();
    const QJsonArray upstreamColumns = frame.value("columns").toArray();
    const QJsonArray upstreamX = upstreamColumns.isEmpty()
        ? QJsonArray{} : upstreamColumns.at(0).toObject().value("values").toArray();
    check(upstreamError.isEmpty() && mutatedError.isEmpty() &&
              checkedError.isEmpty() && upstreamColumns.size() == 2 &&
              upstreamX.size() == 4 && upstreamX.at(0).toDouble() == 1.0,
          "mutating an @IN binding leaves the producer unchanged");

    client.stop();
}

void runCanvasTests() {
    using namespace econograph;
    auto* graph = new Graph;
    const int a = graph->addNode(0, 0, NodeType::Script);
    Node* na = graph->find(a);
    na->title = "A";
    na->script = "@OUT[y,1] = 42";
    graph->setupHayScriptNode(*na);

    const int b = graph->addNode(0, 160, NodeType::Script);
    Node* nb = graph->find(b);
    nb->title = "B";
    nb->script = "@IN[x,1]\n@OUT[y,1] = @IN[x,1] + 1";
    graph->setupHayScriptNode(*nb);
    graph->connect(a, 0, b, 0);

    GraphCanvas canvas(graph);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(20000);
    canvas.startRun();
    loop.exec();
    const bool finished = !canvas.isRunning() && !canvas.hasSession();
    const Node* finishedB = graph->find(b);
    check(finished && finishedB &&
              finishedB->outputs[0].hasValue &&
              std::abs(finishedB->outputs[0].number - 43.0) < 1e-9,
          "canvas runs a wired graph through the data plane");
}

void runCanvasChainTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int a = graph->addNode(0, 0, NodeType::Script);
    Node* na = graph->find(a);
    na->script = "@OUT[y,1] = 10";
    graph->setupHayScriptNode(*na);
    const int b = graph->addNode(0, 160, NodeType::Script);
    Node* nb = graph->find(b);
    nb->script = "@IN[x,1]\n@OUT[y,1] = @IN[x,1] + 5";
    graph->setupHayScriptNode(*nb);
    const int c = graph->addNode(0, 320, NodeType::Script);
    Node* nc = graph->find(c);
    nc->script = "@IN[x,1]\n@OUT[y,1] = @IN[x,1] * 2";
    graph->setupHayScriptNode(*nc);
    graph->connect(a, 0, b, 0);
    graph->connect(b, 0, c, 0);

    GraphCanvas canvas(graph);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(20000);
    canvas.startRun();
    loop.exec();
    const Node* result = graph->find(c);
    check(result && result->outputs[0].hasValue &&
              std::abs(result->outputs[0].number - 30.0) < 1e-9,
          "canvas chains three session runs");
}

void runDaemonCanvasTest() {
    using namespace econograph;
    const QString daemon = qEnvironmentVariable("QNESTO_DAEMON");
    if (daemon.isEmpty() || !QFileInfo::exists(daemon)) return;

    auto* graph = new Graph;
    const int a = graph->addNode(0, 0, NodeType::Script);
    Node* na = graph->find(a);
    na->script = "@OUT[y,1] = 10";
    graph->setupHayScriptNode(*na);
    const int b = graph->addNode(0, 160, NodeType::Script);
    Node* nb = graph->find(b);
    nb->script = "@IN[x,1]\n@OUT[y,1] = @IN[x,1] + 5";
    graph->setupHayScriptNode(*nb);
    graph->connect(a, 0, b, 0);

    GraphCanvas canvas(graph);
    // A saved project is what enables the daemon in the real application.
    canvas.setProjectPath(QStringLiteral("daemon-probe"));
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(30000);
    canvas.startRun();
    loop.exec();

    const Node* result = graph->find(b);
    check(result && result->outputs[0].hasValue &&
              std::abs(result->outputs[0].number - 15.0) < 1e-9,
          "a saved project runs through qnesto-daemon");
    QElapsedTimer idleTimer;
    idleTimer.start();
    while ((canvas.isRunning() || canvas.hasSession()) &&
           idleTimer.elapsed() < 2000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    check(!canvas.isRunning() && !canvas.hasSession(),
          "the daemon leaves the canvas idle after a run");

    ModelRuntime runtime(&canvas);
    int versions = 0;
    QObject::connect(&runtime, &ModelRuntime::published,
                     [&versions](quint64) { ++versions; });
    QEventLoop publishLoop;
    QTimer publishGuard;
    publishGuard.setSingleShot(true);
    QObject::connect(&publishGuard, &QTimer::timeout, &publishLoop,
                     &QEventLoop::quit);
    QObject::connect(&runtime, &ModelRuntime::published, &publishLoop,
                     &QEventLoop::quit);
    publishGuard.start(30000);
    runtime.refreshNow();
    publishLoop.exec();
    check(versions == 1 && runtime.version() == 1 &&
              runtime.lastError().isEmpty(),
          "a live runtime publishes daemon outputs as a version");
}

void runCanvasFanInTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int a = graph->addNode(0, 0, NodeType::Script);
    Node* na = graph->find(a);
    na->script = "@OUT[y,1] = 1";
    graph->setupHayScriptNode(*na);
    const int b = graph->addNode(0, 0, NodeType::Script);
    Node* nb = graph->find(b);
    nb->script = "@OUT[y,1] = 2";
    graph->setupHayScriptNode(*nb);
    const int c = graph->addNode(0, 160, NodeType::Script);
    Node* nc = graph->find(c);
    nc->script = "@INLIST[x,1]\n@OUT[y,1] = @INLIST[x,1]";
    graph->setupHayScriptNode(*nc);
    graph->connect(a, 0, c, 0);
    graph->connect(b, 0, c, 0);

    GraphCanvas canvas(graph);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(20000);
    canvas.startRun();
    loop.exec();
    const Node* result = graph->find(c);
    check(result && result->outputs[0].hasValue &&
              result->outputs[0].kind == PortKind::List &&
              result->outputs[0].vec && result->outputs[0].vec->size() == 2 &&
              std::abs((*result->outputs[0].vec)[0] - 1.0) < 1e-9 &&
              std::abs((*result->outputs[0].vec)[1] - 2.0) < 1e-9,
          "canvas fans two sources into one list input");
}

void runCanvasDiamondTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int a = graph->addNode(0, 0, NodeType::Script);
    Node* na = graph->find(a);
    na->script = "@OUT[y,1] = 10";
    graph->setupHayScriptNode(*na);
    const int b = graph->addNode(0, 0, NodeType::Script);
    Node* nb = graph->find(b);
    nb->script = "@OUT[y,1] = 100";
    graph->setupHayScriptNode(*nb);
    const int c = graph->addNode(0, 160, NodeType::Script);
    Node* nc = graph->find(c);
    nc->script = "@IN[a,1]\n@IN[b,2]\n@OUT[y,1] = @IN[a,1] + @IN[b,2]";
    graph->setupHayScriptNode(*nc);
    graph->connect(a, 0, c, 0);
    graph->connect(b, 0, c, 1);

    GraphCanvas canvas(graph);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(20000);
    canvas.startRun();
    loop.exec();
    const Node* result = graph->find(c);
    check(result && result->outputs[0].hasValue &&
              std::abs(result->outputs[0].number - 110.0) < 1e-9,
          "canvas keeps one session variable per source node");
}

void runTypedPortsTest() {
    using namespace econograph;

    // Declaration parsing.
    {
        Graph graph;
        const int id = graph.addNode(0, 0, NodeType::Script);
        Node* node = graph.find(id);
        node->script = "@IN[data,1,DataFrame]\n@IN[x,2,0,Number]\n"
                       "@OUT[model,1,Model]";
        graph.setupHayScriptNode(*node);
        check(node->nIn == 2 && node->nOut == 1 &&
                  node->inTypes[0].kind == PortTypeKind::DataFrame &&
                  node->inTypes[1].kind == PortTypeKind::Number &&
                  node->inDefaults[1] == 0.0 &&
                  node->outTypes[0].kind == PortTypeKind::Model,
              "typed directives parse kinds, defaults and outputs");
    }
    {
        Graph graph;
        const int id = graph.addNode(0, 0, NodeType::Script);
        Node* node = graph.find(id);
        node->script = "@INLIST[ms,1,Model]\n@OUT[ok,1,Bool]";
        graph.setupHayScriptNode(*node);
        check(node->inListPorts[0] && node->inTypes[0].kind == PortTypeKind::List &&
                  node->inTypes[0].element == PortTypeKind::Model &&
                  node->outTypes[0].kind == PortTypeKind::Bool,
              "@INLIST declares List<element>");
    }
    {
        Graph graph;
        const int id = graph.addNode(0, 0, NodeType::Script);
        Node* node = graph.find(id);
        node->script = "@IN[x,1,Foo]";
        graph.setupHayScriptNode(*node);
        check(!node->typeError.empty() &&
                  QString::fromStdString(node->typeError).contains("unknown port type"),
              "unknown port types are declaration errors");
        node->script = "@IN[x,1,List<List<Number>>]";
        node->typeError.clear();
        graph.setupHayScriptNode(*node);
        check(!node->typeError.empty() &&
                  QString::fromStdString(node->typeError).contains("nested"),
              "nested lists are rejected");
    }

    // Compatibility matrix.
    PortType any;
    PortType number; number.kind = PortTypeKind::Number;
    PortType model; model.kind = PortTypeKind::Model;
    PortType listModel; listModel.kind = PortTypeKind::List;
    listModel.element = PortTypeKind::Model;
    PortType listNumber; listNumber.kind = PortTypeKind::List;
    listNumber.element = PortTypeKind::Number;
    PortType listAny; listAny.kind = PortTypeKind::List;
    PortType mixed; mixed.kind = PortTypeKind::List; mixed.elementMixed = true;
    check(portTypesCompatible(any, model) && portTypesCompatible(model, any) &&
              !portTypesCompatible(model, number) &&
              portTypesCompatible(listModel, listModel) &&
              !portTypesCompatible(listModel, listNumber) &&
              portTypesCompatible(listModel, listAny) &&
              !portTypesCompatible(mixed, listModel),
          "port type compatibility respects Any, lists and mixed elements");

    // Runtime validation of inputs and outputs.
    {
        Graph graph;
        const int id = graph.addNode(0, 0, NodeType::Script);
        Node* node = graph.find(id);
        node->script = "@IN[x,1,Number]\n@OUT[y,1,DataFrame] = 0";
        graph.setupHayScriptNode(*node);
        node->inputs.resize(1);
        node->inputs[0].kind = PortKind::Model;
        node->inputs[0].hasValue = true;
        QString error;
        check(!graph.validateInputTypes(*node, &error) &&
                  error.contains("expects Number"),
              "input type mismatch is reported");
        node->outputs.resize(1);
        node->outputs[0].kind = PortKind::Number;
        node->outputs[0].hasValue = true;
        check(!graph.validateOutputTypes(*node, &error) &&
                  error.contains("declared DataFrame"),
              "output type mismatch is reported");
    }

    // A numeric value into @INLIST becomes a numeric list.
    {
        Graph graph;
        const int a = graph.addNode(0, 0, NodeType::Script);
        int b = graph.addNode(0, 160, NodeType::Script);
        Node* source = graph.find(a);
        source->script = "@OUT[y,1,Number] = 5";
        graph.setupHayScriptNode(*source);
        source->outputs.resize(1);
        source->outputs[0].kind = PortKind::Number;
        source->outputs[0].number = 5.0;
        source->outputs[0].hasValue = true;
        Node* sink = graph.find(b);
        sink->script = "@INLIST[ms,1,Number]\n@OUT[y,1,Number] = 1";
        graph.setupHayScriptNode(*sink);
        graph.connect(a, 0, b, 0);
        graph.collectInputs(*sink);
        QString error;
        check(sink->inputs[0].kind == PortKind::List && sink->inputs[0].vec &&
                  sink->inputs[0].vec->size() == 1 &&
                  (*sink->inputs[0].vec)[0] == 5.0 &&
                  graph.validateInputTypes(*sink, &error),
              "@INLIST wraps a numeric value into a list");
    }

    // A model into @INLIST is rejected until reference lists exist.
    {
        Graph graph;
        const int a = graph.addNode(0, 0, NodeType::Script);
        int b = graph.addNode(0, 160, NodeType::Script);
        Node* source = graph.find(a);
        source->script = "@OUT[m,1,Model] = 1";
        graph.setupHayScriptNode(*source);
        source->outputs.resize(1);
        source->outputs[0].kind = PortKind::Model;
        source->outputs[0].rich = QJsonObject{{"kind", "model"}, {"modelType", "OlsResult"}};
        source->outputs[0].hasValue = true;
        Node* sink = graph.find(b);
        sink->script = "@INLIST[ms,1,Model]\n@OUT[y,1,Number] = 1";
        graph.setupHayScriptNode(*sink);
        graph.connect(a, 0, b, 0);
        graph.collectInputs(*sink);
        QString error;
        check(!graph.validateInputTypes(*sink, &error) &&
                  error.contains("List<Model>"),
              "a model list requires reference lists");
    }

    // Connection refusal and wiring dimming.
    {
        auto* graph = new Graph;
        const int modelNode = graph->addNode(0, 0, NodeType::Script);
        const int numberNode = graph->addNode(0, 160, NodeType::Script);
        const int modelSink = graph->addNode(240, 160, NodeType::Script);
        Node* source = graph->find(modelNode);
        source->script = "@OUT[m,1,Model] = 1";
        graph->setupHayScriptNode(*source);
        Node* numberTarget = graph->find(numberNode);
        numberTarget->script = "@IN[x,1,Number]";
        graph->setupHayScriptNode(*numberTarget);
        Node* modelTarget = graph->find(modelSink);
        modelTarget->script = "@IN[m,1,Model]";
        graph->setupHayScriptNode(*modelTarget);

        GraphCanvas canvas(graph);
        canvas.rebuildFromGraph();
        NodeItem* sourceItem = nullptr;
        NodeItem* numberItem = nullptr;
        NodeItem* modelItem = nullptr;
        for (QGraphicsItem* item : canvas.scene()->items()) {
            if (auto* ni = dynamic_cast<NodeItem*>(item)) {
                if (ni->nodeId() == modelNode) sourceItem = ni;
                if (ni->nodeId() == numberNode) numberItem = ni;
                if (ni->nodeId() == modelSink) modelItem = ni;
            }
        }
        check(sourceItem && numberItem && modelItem, "typed ports are created");
        if (sourceItem && numberItem && modelItem) {
            PortItem* out = sourceItem->outputPort(0);
            PortItem* numberIn = numberItem->inputPort(0);
            PortItem* modelIn = modelItem->inputPort(0);
            QString reason;
            check(!canvas.canConnectPorts(out, numberIn, &reason) &&
                      reason.contains("cannot feed"),
                  "incompatible connections are refused");
            check(canvas.canConnectPorts(out, modelIn),
                  "compatible connections are allowed");
            canvas.startWiring(out);
            check(numberIn->isDimmed() && !modelIn->isDimmed(),
                  "incompatible ports are dimmed while wiring");

            graph->connect(modelNode, 0, numberNode, 0);
            canvas.rebuildFromGraph();
            WireItem* invalidWire = nullptr;
            for (QGraphicsItem* item : canvas.scene()->items())
                if (auto* wire = dynamic_cast<WireItem*>(item))
                    invalidWire = wire;
            check(invalidWire && invalidWire->isInvalid(),
                  "existing incompatible wires are marked invalid");
        }
    }
}

void runInspectorTest() {
    using namespace econograph;

    PortValue frame;
    frame.kind = PortKind::DataFrame;
    frame.hasValue = true;
    frame.summary = QStringLiteral("DataFrame 250x2");
    QJsonArray columns;
    for (const char* name : {"x", "y"}) {
        QJsonArray values;
        for (int i = 0; i < 250; ++i)
            values.append(name[0] == 'x' ? i : i * 2);
        columns.append(QJsonObject{{"name", name}, {"type", "float"},
                                   {"values", values}});
    }
    frame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 250},
                             {"columns", columns}};

    QStringList tableColumns;
    const QVector<QStringList> tableRows = dataFrameTable(frame, &tableColumns);
    check(tableColumns == QStringList{QStringLiteral("x"), QStringLiteral("y")} &&
              tableRows.size() == 250 && tableRows[0].size() == 2 &&
              tableRows[0][0] == QStringLiteral("0") &&
              tableRows[249][1] == QStringLiteral("498"),
          "dataFrameTable projects the DataFrame envelope");

    ValueInspector inspector(frame);
    QTreeWidget* tree = inspector.tree();
    QTreeWidgetItem* root = tree->topLevelItem(0);
    QTreeWidgetItem* column = nullptr;
    if (root)
        for (int i = 0; i < root->childCount(); ++i)
            if (root->child(i)->text(0) == QStringLiteral("x"))
                column = root->child(i);
    check(root && root->text(0) == QStringLiteral("DataFrame") && column,
          "inspector lists DataFrame columns");

    if (column) {
        column->setExpanded(true);
        check(column->childCount() == 201,
              "inspector pages DataFrame column values");
        QTreeWidgetItem* more = column->child(200);
        inspector.activateItem(more);
        check(column->childCount() == 251 &&
                  column->child(0)->text(1) == QStringLiteral("0"),
              "inspector loads the next page on demand");
    }

    PortValue model;
    model.kind = PortKind::Model;
    model.hasValue = true;
    model.summary = QStringLiteral("OLS(k=2, n=4), R2=1.0000");
    model.rich = QJsonObject{
        {"kind", "model"},
        {"modelType", "OlsResult"},
        {"summary", model.summary},
        {"terms", QJsonArray{"_cons", "x"}},
        {"estimate", QJsonArray{1.0, 2.0}},
        {"stdError", QJsonArray{0.5, 0.1}},
        {"statistic", QJsonArray{2.0, 20.0}},
        {"pValue", QJsonArray{0.1, 0.001}},
        {"stats", QJsonObject{{"r2", QJsonObject{{"kind", "number"}, {"value", 1.0}}}}},
        {"residuals", QJsonArray{0.0, 0.0, 0.0, 0.0}},
    };
    ValueInspector modelInspector(model);
    root = modelInspector.tree()->topLevelItem(0);
    QTreeWidgetItem* coefficients = nullptr;
    if (root)
        for (int i = 0; i < root->childCount(); ++i)
            if (root->child(i)->text(0) == QStringLiteral("Coefficients"))
                coefficients = root->child(i);
    check(coefficients != nullptr, "inspector groups model coefficients");
    if (coefficients) {
        coefficients->setExpanded(true);
        check(coefficients->childCount() == 2 &&
                  coefficients->child(1)->text(0) == QStringLiteral("x") &&
                  coefficients->child(1)->text(1) == QStringLiteral("2") &&
                  coefficients->child(1)->text(2).contains(QStringLiteral("p=")),
              "inspector expands model terms with statistics");
    }
}

void runTypeErrorStopsRunTest() {
    using namespace econograph;

    // Input mismatch: a model arrives where a number is declared. The
    // consumer must not run and the session must stop.
    {
        auto* graph = new Graph;
        const int a = graph->addNode(0, 0, NodeType::Script);
        const int b = graph->addNode(0, 160, NodeType::Script);
        Node* source = graph->find(a);
        source->title = "Model";
        source->script =
            "input df x y\n"
            "1 3\n2 6\n3 7\n4 11\nend\n"
            "@OUT[m,1,Model] = ols(y ~ x, df)";
        graph->setupHayScriptNode(*source);
        Node* sink = graph->find(b);
        sink->title = "Number";
        sink->script = "@IN[x,1,Number]\n@OUT[y,1,Number] = @IN[x,1] + 1";
        graph->setupHayScriptNode(*sink);
        graph->connect(a, 0, b, 0);   // programmatic: bypasses the UI guard

        GraphCanvas canvas(graph);
        std::vector<int> steps;
        QObject::connect(&canvas, &GraphCanvas::stepExecuted,
                         [&steps](int nodeId, int, int, const QString&) {
                             steps.push_back(nodeId);
                         });
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&canvas, &GraphCanvas::debugStopped, &loop, &QEventLoop::quit);
        QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
        guard.start(20000);
        canvas.startRun();
        loop.exec();

        check(steps.size() == 1 && steps[0] == a &&
                  sink->scriptError.find("expects Number") != std::string::npos &&
                  sink->dirty,
              "an input type error stops the run before the node executes");
    }

    // Output mismatch: the script runs, but the declared kind is wrong.
    {
        auto* graph = new Graph;
        const int a = graph->addNode(0, 0, NodeType::Script);
        Node* node = graph->find(a);
        node->title = "WrongOutput";
        node->script = "@OUT[y,1,DataFrame] = 1";
        graph->setupHayScriptNode(*node);

        GraphCanvas canvas(graph);
        QStringList logs;
        QObject::connect(&canvas, &GraphCanvas::logMessage,
                         [&logs](const QString& text) { logs << text; });
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&canvas, &GraphCanvas::debugStopped, &loop, &QEventLoop::quit);
        QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
        guard.start(20000);
        canvas.startRun();
        loop.exec();

        check(node->scriptError.find("declared DataFrame") != std::string::npos,
              "an output type mismatch is a node error");
    }
}

void runCanvasIncrementalTest() {
    using namespace econograph;
    auto* graph = new Graph;
    // Node pointers must be taken after the vector stops growing.
    const int a = graph->addNode(0, 0, NodeType::Script);
    const int b = graph->addNode(0, 160, NodeType::Script);
    Node* na = graph->find(a);
    na->title = "A";
    na->script = "@OUT[y,1] = 1";
    graph->setupHayScriptNode(*na);
    Node* nb = graph->find(b);
    nb->title = "B";
    nb->script = "@IN[x,1]\n@OUT[y,1] = @IN[x,1] + 1";
    graph->setupHayScriptNode(*nb);
    graph->connect(a, 0, b, 0);

    GraphCanvas canvas(graph);
    std::vector<int> steps;
    QObject::connect(&canvas, &GraphCanvas::stepExecuted,
                     [&steps](int nodeId, int, int, const QString&) {
                         steps.push_back(nodeId);
                     });
    auto run = [&canvas]() {
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&canvas, &GraphCanvas::debugFinished,
                         &loop, &QEventLoop::quit);
        guard.start(20000);
        canvas.startDirtyRun();
        loop.exec();
    };

    auto runFull = [&canvas]() {
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&canvas, &GraphCanvas::debugFinished,
                         &loop, &QEventLoop::quit);
        guard.start(20000);
        canvas.startRun();
        loop.exec();
    };

    steps.clear();
    runFull();
    check(na->outputs[0].number == 1 && nb->outputs[0].number == 2 &&
              !canvas.hasDirtyNodes(),
          "full run clears the dirty flags");

    // F5 is a rebuild, not a cache: pressing it again with a clean graph
    // re-executes every node.
    steps.clear();
    runFull();
    check(steps.size() == 2, "full run re-executes clean nodes");

    // Nothing changed: an incremental run must do nothing.
    steps.clear();
    QObject::disconnect(&canvas, &GraphCanvas::debugFinished, nullptr, nullptr);
    canvas.startDirtyRun();
    check(steps.empty(), "incremental run skips a clean graph");

    // Only B changed: A keeps its output and is not re-executed.
    nb->script = "@IN[x,1]\n@OUT[y,1] = @IN[x,1] + 10";
    graph->setupHayScriptNode(*nb);
    canvas.markNodeDirty(b);
    steps.clear();
    run();
    check(steps.size() == 1 && steps[0] == b &&
              na->outputs[0].number == 1 && nb->outputs[0].number == 11,
          "incremental run re-executes only the changed node");

    // Changing A dirties its descendant B too.
    na->script = "@OUT[y,1] = 5";
    graph->setupHayScriptNode(*na);
    canvas.markNodeDirty(a);
    steps.clear();
    run();
    check(steps.size() == 2 && nb->outputs[0].number == 15 &&
              !canvas.hasDirtyNodes(),
          "incremental run re-executes descendants");

    // Feedback graphs are conservative: the whole graph runs. A needs an
    // input port for the cycle; its body ignores the delayed value.
    na->script = "@IN[x,1]\n@OUT[y,1] = 5";
    graph->setupHayScriptNode(*na);
    graph->connect(b, 0, a, 0);
    canvas.markNodeDirty(a);
    check(graph->hasFeedback(), "feedback edge closes the cycle");
    steps.clear();
    run();
    const std::set<int> ran(steps.begin(), steps.end());
    check(ran.size() == 2, "feedback graphs fall back to a full run");
}

void runCanvasRichValueTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int a = graph->addNode(0, 0, NodeType::Script);
    Node* na = graph->find(a);
    na->title = "Data";
    na->script =
        "input df x y\n"
        "  1 3\n"
        "  2 5\n"
        "  3 7\n"
        "  4 9\n"
        "end\n"
        "@OUT[data,1] = df";
    graph->setupHayScriptNode(*na);

    const int b = graph->addNode(0, 160, NodeType::Script);
    Node* nb = graph->find(b);
    nb->title = "OLS";
    nb->script = "@IN[data,1]\n@OUT[model,1] = ols(y ~ x, @IN[data,1])";
    graph->setupHayScriptNode(*nb);
    graph->connect(a, 0, b, 0);

    GraphCanvas canvas(graph);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(25000);
    canvas.startRun();
    loop.exec();

    const Node* data = graph->find(a);
    const Node* model = graph->find(b);
    check(data && data->outputs[0].hasValue &&
              data->outputs[0].kind == PortKind::DataFrame &&
              data->outputs[0].rich.value("n").toInt() == 4 &&
              !data->outputs[0].sessionRef.isEmpty(),
          "canvas exports a DataFrame with a session reference");
    check(model && model->outputs[0].hasValue &&
              model->outputs[0].kind == PortKind::Model &&
              model->outputs[0].rich.value("modelType").toString() == "OlsResult" &&
              model->outputs[0].rich.value("estimate").toArray().size() == 2,
          "canvas passes a DataFrame by reference into OLS");
}

void runLiveRuntimeTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int source = graph->addNode(0, 0, NodeType::Dedicated);
    Node* node = graph->find(source);
    node->title = "Live source";
    node->nOut = 1;
    node->outputs.assign(1, PortValue{});

    GraphCanvas canvas(graph);
    ModelRuntime runtime(&canvas);
    int runs = 0;
    node->execute = [&runs, &runtime](Node& n) {
        ++runs;
        if (runs == 1) runtime.refreshNow();   // request during a run
        PortValue value;
        value.kind = PortKind::Number;
        value.number = runs;
        value.hasValue = true;
        n.outputs[0] = value;
    };

    int publishes = 0;
    quint64 lastVersion = 0;
    QObject::connect(&runtime, &ModelRuntime::published,
                     [&publishes, &lastVersion](quint64 version) {
                         ++publishes;
                         lastVersion = version;
                     });

    runtime.refreshNow();
    check(publishes == 1 && lastVersion == 1 && runs == 1 &&
              runtime.version() == 1 && !canvas.hasDirtyNodes(),
          "runtime publishes the first version");
    check(runtime.updatedAt().isValid() && runtime.lastError().isEmpty(),
          "runtime records a clean publication");

    QCoreApplication::processEvents();
    check(publishes == 2 && lastVersion == 2 && runs == 2 &&
              runtime.version() == 2,
          "a refresh requested during a run is coalesced and published next");

    const int goodPublishes = publishes;
    const quint64 goodVersion = runtime.version();
    node->execute = [](Node& n) { n.scriptError = "boom"; };
    runtime.refreshNow();
    check(publishes == goodPublishes && runtime.version() == goodVersion &&
              !runtime.lastError().isEmpty(),
          "a failed run keeps the last good version and reports the error");

    node->execute = [](Node& n) {
        n.scriptError.clear();
        PortValue value;
        value.kind = PortKind::Number;
        value.number = 7;
        value.hasValue = true;
        n.outputs[0] = value;
    };
    runtime.refreshNow();
    check(publishes == goodPublishes + 1 &&
              runtime.version() == goodVersion + 1 &&
              runtime.lastError().isEmpty(),
          "a clean run publishes again and clears the error");

    // The table follows versions incrementally instead of rebuilding cells.
    PortValue frame;
    frame.kind = PortKind::DataFrame;
    frame.hasValue = true;
    QJsonArray columns;
    QJsonArray x{{1}, {2}};
    QJsonArray y{{10}, {20}};
    columns.append(QJsonObject{{"name", "x"}, {"type", "float"}, {"values", x}});
    columns.append(QJsonObject{{"name", "y"}, {"type", "float"}, {"values", y}});
    frame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 2},
                             {"columns", columns}};

    DataFrameTableModel model;
    int changes = 0;
    QObject::connect(&model, &QAbstractItemModel::dataChanged,
                     [&changes](const QModelIndex&, const QModelIndex&,
                                const QList<int>&) { ++changes; });
    model.setFrame(frame, 10);
    check(model.rowCount() == 2 && model.columnCount() == 2 &&
              model.data(model.index(1, 1)).toString() == QStringLiteral("20"),
          "DataFrame model exposes the projected table");

    QJsonArray changedY{{11}, {21}};
    columns[1] = QJsonObject{{"name", "y"}, {"type", "float"},
                             {"values", changedY}};
    frame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 2},
                             {"columns", columns}};
    model.setFrame(frame, 10);
    check(changes > 0 &&
              model.data(model.index(1, 1)).toString() == QStringLiteral("21"),
          "DataFrame model emits dataChanged for an incremental update");
}

void runUserMacroTest() {
    using namespace econograph;
    Graph graph;

    // Inline expression macro, default/named arguments and macro calling macro.
    Node math;
    math.type = NodeType::Script;
    math.script =
        "@MACRO[square](x) {\n"
        "  (($x) * ($x))\n"
        "}\n"
        "@MACRO[sumsq](a, b = 2) {\n"
        "  @[square]($a) + @[square]($b)\n"
        "}\n"
        "let z = @[sumsq](3)\n"
        "let w = @[sumsq](b = 5, a = 4)\n";
    graph.setupHayScriptNode(math);
    const std::string mathProgram = graph.scriptProgram(math);
    check(math.typeError.empty() &&
              mathProgram.find("let z = ((3) * (3)) + ((2) * (2))") != std::string::npos &&
              mathProgram.find("let w = ((4) * (4)) + ((5) * (5))") != std::string::npos &&
              mathProgram.find("@MACRO") == std::string::npos &&
              mathProgram.find("@[") == std::string::npos,
          "user macros expand expressions, defaults and calls to other macros");

    // Statement macro generating ports and a graph block, called through another macro.
    Node plot;
    plot.type = NodeType::Script;
    plot.script =
        "@MACRO[plot_fit](label, formula, title = \"Default\") {\n"
        "  @OUT[$label, 1, DataFrame] = $formula\n"
        "  @GRAPH($label) {\n"
        "    aes(x = x, y = y)\n"
        "    geom_point()\n"
        "    labs(title = $title)\n"
        "  }\n"
        "}\n"
        "@MACRO[run_plot](formula) {\n"
        "  @[plot_fit](fit, $formula, title = \"From macro\")\n"
        "}\n"
        "@[run_plot](x ~ y)\n";
    graph.setupHayScriptNode(plot);
    const std::string plotProgram = graph.scriptProgram(plot);
    check(plot.typeError.empty() && plot.nOut == 1 &&
              plot.outLabels.size() == 1 && plot.outLabels[0] == "fit" &&
              plot.outGraphs.size() == 1 && plot.outGraphs[0].present &&
              plot.outGraphs[0].labs.value("title").toString() ==
                  QStringLiteral("From macro"),
          "a user macro can declare ports and an @GRAPH block");
    check(plotProgram.find("print(\"OUT_1\", x ~ y)") != std::string::npos &&
              plotProgram.find("@GRAPH") == std::string::npos &&
              plotProgram.find("@[") == std::string::npos,
          "macro statements are rewritten like ordinary directives");

    // Braced placeholders, $$ escaping and calls inside literals/comments.
    Node text;
    text.type = NodeType::Script;
    text.script =
        "@MACRO[wrap](x) {\n"
        "  \"${x}-$x-$$\"\n"
        "}\n"
        "let s = @[wrap](v)\n"
        "print(\"@[wrap](literal)\")  # @[wrap](comment)\n";
    graph.setupHayScriptNode(text);
    const std::string textProgram = graph.scriptProgram(text);
    check(text.typeError.empty() &&
              textProgram.find("let s = \"v-v-$\"") != std::string::npos &&
              textProgram.find("print(\"@[wrap](literal)\")") != std::string::npos &&
              textProgram.find("# @[wrap](comment)") != std::string::npos,
          "macro substitution handles braces, escaping and leaves strings/comments alone");

    // External macro file loaded relative to the project directory, including
    // a nested @LOAD_MACRO and a macro calling a macro from the included file.
    QTemporaryDir temp;
    const QString baseFile = temp.filePath(QStringLiteral("base.mhay"));
    const QString helperFile = temp.filePath(QStringLiteral("helpers.mhay"));
    {
        QFile base(baseFile);
        base.open(QIODevice::WriteOnly);
        base.write(
            "// base helpers\n"
            "@MACRO[scale](x, factor = 2) {\n"
            "  (($x) * ($factor))\n"
            "}\n");
    }
    {
        QFile helper(helperFile);
        helper.open(QIODevice::WriteOnly);
        helper.write(
            "@LOAD_MACRO(\"base.mhay\")\n"
            "@MACRO[twice](x) {\n"
            "  @[scale]($x)\n"
            "}\n"
            "@MACRO[times](x, k) {\n"
            "  @[scale]($x, factor = $k)\n"
            "}\n");
    }
    Graph external;
    external.macroBaseDir = temp.path();
    Node ext;
    ext.type = NodeType::Script;
    ext.script =
        "@LOAD_MACRO(\"helpers.mhay\")\n"
        "let a = @[twice](4)\n"
        "let b = @[times](3, 5)\n"
        "a\n";
    external.setupHayScriptNode(ext);
    const std::string externalProgram = external.scriptProgram(ext);
    check(ext.typeError.empty() &&
              externalProgram.find("let a = ((4) * (2))") != std::string::npos &&
              externalProgram.find("let b = ((3) * (5))") != std::string::npos &&
              externalProgram.find("@LOAD_MACRO") == std::string::npos,
          "@LOAD_MACRO resolves files relative to the project and supports nested includes");

    // Error diagnostics: recursion, unknown macro, missing argument, bad file.
    Node recursive;
    recursive.type = NodeType::Script;
    recursive.script =
        "@MACRO[a]() { @[b]() }\n"
        "@MACRO[b]() { @[a]() }\n"
        "@[a]()\n";
    graph.setupHayScriptNode(recursive);
    const std::string recursiveProgram = graph.scriptProgram(recursive);
    check(QString::fromStdString(recursive.typeError)
              .contains(QStringLiteral("macro recursion")) &&
              recursiveProgram.find("ECONO_ASSERT") != std::string::npos,
          "recursive user macros are rejected and surface as an assertion");

    Node unknown;
    unknown.type = NodeType::Script;
    unknown.script = "let x = @[missing](1)\n";
    graph.setupHayScriptNode(unknown);
    check(QString::fromStdString(unknown.typeError)
              .contains(QStringLiteral("unknown macro")),
          "unknown user macros produce a clear error");

    Node missing;
    missing.type = NodeType::Script;
    missing.script =
        "@MACRO[need](ticker, start = \"2024-01-01\") { \"$ticker $start\" }\n"
        "let x = @[need]()\n";
    graph.setupHayScriptNode(missing);
    check(QString::fromStdString(missing.typeError)
              .contains(QStringLiteral("missing argument 'ticker'")),
          "missing macro arguments produce a clear error");

    Node badFile;
    badFile.type = NodeType::Script;
    badFile.script = "@LOAD_MACRO(\"does-not-exist.mhay\")\n";
    graph.setupHayScriptNode(badFile);
    check(QString::fromStdString(badFile.typeError)
              .contains(QStringLiteral("cannot open macro file")),
          "a missing macro file produces a clear error");

    Node duplicate;
    duplicate.type = NodeType::Script;
    duplicate.script =
        "@MACRO[dup]() { 1 }\n"
        "@MACRO[dup]() { 2 }\n"
        "let x = @[dup]()\n";
    graph.setupHayScriptNode(duplicate);
    check(QString::fromStdString(duplicate.typeError)
              .contains(QStringLiteral("already defined")),
          "duplicate macro definitions are rejected");

    Node wrongExtension;
    wrongExtension.type = NodeType::Script;
    wrongExtension.script = "@LOAD_MACRO(\"library.hay\")\n";
    graph.setupHayScriptNode(wrongExtension);
    check(QString::fromStdString(wrongExtension.typeError)
              .contains(QStringLiteral("must use the .mhay extension")),
          "macro libraries are required to use the .mhay extension");

    // Execute expanded macros on the real Hayashi runtime.
    HayServerClient client;
    if (!client.start()) {
        std::fprintf(stderr, "SKIP user macro execution: hay-server not available\n");
        return;
    }
    auto execute = [&client](const std::string& source, const QString& output) {
        QJsonObject result;
        QString error;
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        guard.start(8000);
        client.execute(QString::fromStdString(source), {}, {output},
                       [&](const QJsonObject& response, const QString& message) {
                           result = response;
                           error = message;
                           loop.quit();
                       });
        loop.exec();
        return std::make_pair(result.value(QStringLiteral("outputs")).toObject()
                                  .value(output).toObject(), error);
    };
    Node runNode;
    runNode.type = NodeType::Script;
    runNode.script =
        "@MACRO[square](x) { (($x) * ($x)) }\n"
        "@MACRO[sumsq](a, b = 2) { @[square]($a) + @[square]($b) }\n"
        "__out_1 = @[sumsq](3)\n";
    graph.setupHayScriptNode(runNode);
    const auto [value, error] = execute(graph.scriptProgram(runNode),
                                        QStringLiteral("__out_1"));
    check(error.isEmpty() && value.value(QStringLiteral("value")).toDouble() == 13.0,
          "hay-server executes an expanded user macro");

    // A user macro can own its data schema and emit a Hayashi SQLite load,
    // without any engine built-in knowing about that schema.
    const QString sqlite = QStandardPaths::findExecutable(QStringLiteral("sqlite3"));
    QTemporaryDir dbTemp;
    const QString dbPath = dbTemp.filePath(QStringLiteral("candles.db"));
    bool dbReady = false;
    if (!sqlite.isEmpty() && dbTemp.isValid()) {
        QProcess process;
        process.start(sqlite, {dbPath});
        process.write(
            "CREATE TABLE tickers (id INTEGER PRIMARY KEY, symbol TEXT);\n"
            "CREATE TABLE candles (ticker_id INTEGER, interval TEXT, ts INTEGER, close REAL);\n"
            "INSERT INTO tickers VALUES (1, 'AAPL');\n"
            "INSERT INTO candles VALUES (1, '1d', 1704067200, 105), (1, '1d', 1704153600, 112);\n");
        process.closeWriteChannel();
        process.waitForFinished(5000);
        dbReady = process.exitStatus() == QProcess::NormalExit &&
                  process.exitCode() == 0;
    }
    if (dbReady) {
        Node dataNode;
        dataNode.type = NodeType::Script;
        const std::string dbArg =
            "\"" + dbPath.toStdString() + "\"";
        dataNode.script =
            "@MACRO[candles](db, ticker, start=2024-01-01) {\n"
            "  load $db as prices, query=\"SELECT date(c.ts, 'unixepoch') AS date, "
            "c.close AS close FROM candles c JOIN tickers t ON t.id = c.ticker_id "
            "WHERE t.symbol = '$ticker' AND c.interval = '1d' "
            "AND date(c.ts, 'unixepoch') >= '$start' ORDER BY c.ts\"\n"
            "}\n"
            "@[candles](" + dbArg + ", AAPL)\n"
            "__out_1 = prices\n";
        graph.setupHayScriptNode(dataNode);
        const auto [frame, dataError] = execute(graph.scriptProgram(dataNode),
                                                QStringLiteral("__out_1"));
        QJsonArray closes;
        for (const QJsonValue& column : frame.value(QStringLiteral("columns")).toArray()) {
            const QJsonObject object = column.toObject();
            if (object.value(QStringLiteral("name")).toString() == QStringLiteral("close"))
                closes = object.value(QStringLiteral("values")).toArray();
        }
        check(dataNode.typeError.empty() && dataError.isEmpty() &&
                  frame.value(QStringLiteral("n")).toInt() == 2 &&
                  closes.size() == 2 && closes.at(1).toDouble() == 112.0,
              "a user macro can generate a SQLite load through Hayashi");

        // The shipped Quote Watch macro library runs against a full schema
        // fixture when the database path is overridden via db=.
        QStringList candidates{
            QDir::current().absoluteFilePath(
                QStringLiteral("../../examples/macros/quotewatch.mhay")),
            QDir(QCoreApplication::applicationDirPath())
                .absoluteFilePath(QStringLiteral("../haylang-studio/econograph/examples/macros/quotewatch.mhay"))
        };
        QString macroPath;
        for (const QString& candidate : candidates) {
            if (QFileInfo::exists(candidate)) { macroPath = candidate; break; }
        }
        QTemporaryDir qwTemp;
        const QString qwDb = qwTemp.filePath(QStringLiteral("quotewatch.db"));
        bool qwReady = false;
        if (!macroPath.isEmpty() && qwTemp.isValid()) {
            QProcess setup;
            setup.start(sqlite, {qwDb});
            setup.write(
                "CREATE TABLE tickers (id INTEGER PRIMARY KEY, symbol TEXT, name TEXT, "
                "note TEXT, enabled INTEGER, watched INTEGER, created_at INTEGER, updated_at INTEGER);\n"
                "CREATE TABLE candles (ticker_id INTEGER, interval TEXT, ts INTEGER, "
                "open REAL, high REAL, low REAL, close REAL, adj_close REAL, volume REAL, "
                "source TEXT, fetched_at INTEGER);\n"
                "INSERT INTO tickers VALUES (1, 'AAPL', 'Apple', '', 1, 1, 0, 0), "
                "(2, 'QQQ', 'Invesco QQQ', '', 1, 1, 0, 0);\n"
                "INSERT INTO candles VALUES "
                "(1, '1d', 1704067200, 100, 110, 90, 105, 104, 1000, 'yahoo', 0),"
                "(1, '1d', 1704153600, 105, 115, 95, 112, 111, 2000, 'yahoo', 0),"
                "(2, '1d', 1704067200, 200, 210, 190, 205, 204, 3000, 'yahoo', 0),"
                "(2, '1d', 1704153600, 205, 220, 200, 215, 214, 4000, 'yahoo', 0);\n");
            setup.closeWriteChannel();
            setup.waitForFinished(5000);
            qwReady = setup.exitStatus() == QProcess::NormalExit &&
                      setup.exitCode() == 0;
        }
        if (qwReady) {
            Node ohlcv;
            ohlcv.type = NodeType::Script;
            ohlcv.script =
                "@LOAD_MACRO(\"" + macroPath.toStdString() + "\")\n"
                "@[qw_ohlcv](prices, AAPL, start=2024-01-01, end=2024-01-02, "
                "db=\"" + qwDb.toStdString() + "\")\n"
                "__out_1 = prices\n";
            graph.setupHayScriptNode(ohlcv);
            const auto [ohlcvFrame, ohlcvError] = execute(
                graph.scriptProgram(ohlcv), QStringLiteral("__out_1"));
            check(ohlcv.typeError.empty() && ohlcvError.isEmpty() &&
                      ohlcvFrame.value(QStringLiteral("n")).toInt() == 2 &&
                      ohlcvFrame.value(QStringLiteral("columns")).toArray().size() == 7,
                  "the shipped Quote Watch macro library loads OHLCV candles");

            Node compare;
            compare.type = NodeType::Script;
            compare.script =
                "@LOAD_MACRO(\"" + macroPath.toStdString() + "\")\n"
                "@[qw_compare](pair, AAPL, QQQ, start=2024-01-01, end=2024-01-02, "
                "db=\"" + qwDb.toStdString() + "\")\n"
                "__out_1 = pair\n";
            graph.setupHayScriptNode(compare);
            const auto [pairFrame, pairError] = execute(
                graph.scriptProgram(compare), QStringLiteral("__out_1"));
            bool hasAapl = false, hasQqq = false;
            for (const QJsonValue& column : pairFrame.value(QStringLiteral("columns")).toArray()) {
                const QString name = column.toObject().value(QStringLiteral("name")).toString();
                if (name == QStringLiteral("AAPL_close")) hasAapl = true;
                if (name == QStringLiteral("QQQ_close")) hasQqq = true;
            }
            check(compare.typeError.empty() && pairError.isEmpty() &&
                      pairFrame.value(QStringLiteral("n")).toInt() == 2 &&
                      hasAapl && hasQqq,
                  "the shipped Quote Watch macro library builds a wide pair comparison");
        }
    }

    client.stop();
}

void runGraphSpecTest() {
    using namespace econograph;
    Graph graph;
    Node node;
    node.type = NodeType::Script;
    node.script =
        "@IN[data,1,DataFrame]\n"
        "@OUT[fit,1,DataFrame] = @IN[data,1]\n"
        "@GRAPH(fit) {\n"
        "  aes(x = educ, y = yhat, color = factor(region))\n"
        "  geom_point(alpha = 0.4, size = 2)\n"
        "  geom_smooth(method = ols,\n"
        "              se = false,\n"
        "              color = \"#e45756\")\n"
        "  labs(title = \"Fitted values\", x = \"Education\", y = \"Fitted wage\")\n"
        "  scale_color_brewer(palette = \"Dark2\")\n"
        "  scale_x_continuous(limits = [0, 20])\n"
        "  theme_minimal(base_size = 12)\n"
        "}\n";
    graph.setupHayScriptNode(node);
    check(node.nOut == 1 && node.outGraphs.size() == 1 &&
              node.outGraphs[0].present && node.outGraphs[0].error.isEmpty(),
          "@GRAPH binds to the named output");
    if (node.outGraphs.size() == 1) {
        const GraphSpec& spec = node.outGraphs[0];
        check(spec.aes.x == "educ" && spec.aes.y == "yhat" &&
                  spec.aes.color == "region",
              "@GRAPH parses global aesthetics and factor()");
        check(spec.layers.size() == 2 && spec.layers[0].geom == "point" &&
                  spec.layers[1].geom == "smooth" &&
                  spec.layers[1].params.value("method").toString() == "ols" &&
                  spec.layers[1].params.value("se").toBool() == false,
              "@GRAPH parses layers and parameters");
        check(spec.labs.value("title").toString() == "Fitted values" &&
                  spec.theme == "minimal" && spec.baseSize == 12,
              "@GRAPH parses labs and theme");
        check(spec.scales.value("color").toObject().value("palette").toString() == "Dark2" &&
                  spec.xScale.value("limits").toArray().size() == 2 &&
                  spec.toJson().value("layers").toArray().size() == 2,
              "@GRAPH parses scales and exports its spec");
    }
    const std::string program = graph.scriptProgram(node);
    const std::string bound = graph.scriptProgramBound(
        node, "__in_", "__inlist_", "__out_");
    check(program.find("@GRAPH") == std::string::npos &&
              program.find("geom_point") == std::string::npos &&
              bound.find("@GRAPH") == std::string::npos,
          "@GRAPH is stripped before Hayashi runs");

    Node bad;
    bad.type = NodeType::Script;
    bad.script = "@OUT[fit,1,DataFrame] = 1\n"
                 "@GRAPH(missing) { aes(x = a, y = b) geom_point() }";
    graph.setupHayScriptNode(bad);
    check(!bad.graphError.isEmpty(), "@GRAPH reports an unknown output");

    Node literal;
    literal.type = NodeType::Script;
    literal.script = "@OUT[fit,1,DataFrame] = 1\n"
                     "print(\"@GRAPH(fake) { not a graph }\")\n";
    graph.setupHayScriptNode(literal);
    check(literal.graphError.isEmpty() &&
              (literal.outGraphs.empty() || !literal.outGraphs[0].present),
          "@GRAPH inside a string is not parsed as a block");

    Node unsupported;
    unsupported.type = NodeType::Script;
    unsupported.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) { aes(x = a, y = b) geom_boxplot() }";
    graph.setupHayScriptNode(unsupported);
    check(unsupported.outGraphs.size() == 1 &&
              unsupported.outGraphs[0].present &&
              !unsupported.outGraphs[0].error.isEmpty(),
          "@GRAPH reports an unsupported geom");

    // A tiny grammar render should not crash and should respect the spec.
    PortValue frame;
    frame.kind = PortKind::DataFrame;
    frame.hasValue = true;
    QJsonArray columns;
    columns.append(QJsonObject{{"name", "educ"}, {"type", "float"},
                               {"values", QJsonArray{8, 12, 16}}});
    columns.append(QJsonObject{{"name", "yhat"}, {"type", "float"},
                               {"values", QJsonArray{1.0, 2.0, 2.8}}});
    columns.append(QJsonObject{{"name", "region"}, {"type", "string"},
                               {"values", QJsonArray{"A", "B", "A"}}});
    frame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 3},
                             {"columns", columns}};
    GraphSpec spec = node.outGraphs[0];
    GrammarPlot plot;
    plot.setBackend(plotBackend);
    plot.resize(420, 320);
    plot.setSpec(spec);
    plot.setFrame(frame);
    const QImage image = plot.grab().toImage();
    check(!image.isNull() && image.width() == 420 && plot.error().isEmpty(),
          "the grammar renderer draws a valid @GRAPH");

    GrammarPlot noBackend;
    noBackend.resize(420, 320);
    noBackend.setSpec(spec);
    noBackend.setFrame(frame);
    noBackend.grab();
    check(!noBackend.error().isEmpty(),
          "a graph without the ggnative backend reports an error");

    GraphSpec exportSpec = spec;
    exportSpec.labs[QStringLiteral("alt")] =
        QStringLiteral("Accessible chart description");
    plot.setSpec(exportSpec);
    plot.setFrame(frame);
    plot.grab();

    QTemporaryDir exportDir;
    const QString pdfPath = exportDir.filePath(QStringLiteral("graph.pdf"));
    QString exportError;
    const bool pdfSaved = plot.saveImage(pdfPath, &exportError);
    check(pdfSaved && QFile::exists(pdfPath),
          "the graph exports to a vector PDF");
    if (pdfSaved) {
        QFile pdf(pdfPath);
        const bool opened = pdf.open(QIODevice::ReadOnly);
        const QByteArray pdfBytes = opened ? pdf.readAll() : QByteArray();
        check(opened && pdfBytes.startsWith("%PDF"),
              "the PDF export carries a PDF header");
        check(!pdfBytes.contains("/Subtype /Image") &&
                  !pdfBytes.contains("/Subtype/Image") &&
                  pdfBytes.contains("Accessible chart description"),
              "the ggnative PDF export is vector and carries alt text");
    } else {
        std::fprintf(stderr, "[EXPORT] %s\n", exportError.toUtf8().constData());
    }
    const QString svgPath = exportDir.filePath(QStringLiteral("graph.svg"));
    const bool svgSaved = plot.saveImage(svgPath, &exportError);
    check(svgSaved && QFile::exists(svgPath),
          "the graph exports to SVG");
    if (svgSaved) {
        QFile svg(svgPath);
        const bool opened = svg.open(QIODevice::ReadOnly);
        const QByteArray svgBytes = opened ? svg.readAll() : QByteArray();
        check(svgBytes.contains("<svg") && !svgBytes.contains("<image") &&
                  svgBytes.contains("Accessible chart description"),
              "the ggnative SVG export is vector and carries alt text");
    } else {
        std::fprintf(stderr, "[EXPORT] %s\n", exportError.toUtf8().constData());
    }
    const QString pngPath = exportDir.filePath(QStringLiteral("graph.png"));
    check(plot.saveImage(pngPath, &exportError) && QFile::exists(pngPath),
          "the graph exports to PNG");

    Node backendNode;
    backendNode.type = NodeType::Script;
    backendNode.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit, backend = \"ggnative\") {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_point()\n"
                         "}\n";
    graph.setupHayScriptNode(backendNode);
    check(backendNode.outGraphs.size() == 1 &&
              backendNode.outGraphs[0].backend == "ggnative",
          "@GRAPH carries an optional backend id");

    Node exportSizeNode;
    exportSizeNode.type = NodeType::Script;
    exportSizeNode.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit, export_size = [1600, 900]) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point()\n"
                            "}\n";
    graph.setupHayScriptNode(exportSizeNode);
    check(exportSizeNode.outGraphs.size() == 1 &&
              exportSizeNode.outGraphs[0].error.isEmpty() &&
              exportSizeNode.outGraphs[0].exportWidth == 1600 &&
              exportSizeNode.outGraphs[0].exportHeight == 900 &&
              exportSizeNode.outGraphs[0].toJson()
                      .value("exportSize").toArray().size() == 2,
          "@GRAPH parses optional export_size dimensions");

    Node badExportSizeNode;
    badExportSizeNode.type = NodeType::Script;
    badExportSizeNode.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit, export_size = [0, 900]) {\n"
                               "  aes(x = x, y = y)\n"
                               "  geom_point()\n"
                               "}\n";
    graph.setupHayScriptNode(badExportSizeNode);
    check(badExportSizeNode.outGraphs.size() == 1 &&
              !badExportSizeNode.outGraphs[0].error.isEmpty(),
          "@GRAPH rejects invalid export_size dimensions");

    GraphSpec sizedSpec = spec;
    sizedSpec.exportWidth = 320;
    sizedSpec.exportHeight = 200;
    plot.setSpec(sizedSpec);
    plot.setFrame(frame);
    plot.grab();
    const QString sizedPngPath =
        exportDir.filePath(QStringLiteral("graph_sized.png"));
    const bool sizedPngSaved = plot.saveImage(sizedPngPath, &exportError);
    const QImage sizedPng(sizedPngPath);
    check(sizedPngSaved && sizedPng.size() == QSize(320, 200),
          "PNG export honors @GRAPH export_size dimensions");

    Node flipGraph;
    flipGraph.type = NodeType::Script;
    flipGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = group, y = value)\n"
                       "  geom_boxplot(notch = true, varwidth = true)\n"
                       "  coord_flip()\n"
                       "}\n";
    graph.setupHayScriptNode(flipGraph);
    check(flipGraph.outGraphs.size() == 1 &&
              flipGraph.outGraphs[0].error.isEmpty() &&
              flipGraph.outGraphs[0].coord == "flip",
          "@GRAPH parses coord_flip");

    Node polarGraph;
    polarGraph.type = NodeType::Script;
    polarGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y, fill = series)\n"
                        "  geom_col(width = 1.0)\n"
                        "  scale_x_discrete(labels = [\"\"])\n"
                        "  coord_polar(theta = \"y\", start = 90, direction = -1)\n"
                        "}\n";
    graph.setupHayScriptNode(polarGraph);
    check(polarGraph.outGraphs.size() == 1 &&
              polarGraph.outGraphs[0].error.isEmpty() &&
              polarGraph.outGraphs[0].coord == "polar" &&
              polarGraph.outGraphs[0].labs.value("polarTheta").toString() == "y" &&
              polarGraph.outGraphs[0].labs.value("polarStart").toDouble() == 90.0 &&
              polarGraph.outGraphs[0].labs.value("polarDirection").toDouble() == -1.0,
          "@GRAPH parses coord_polar");

    Node radialGraph;
    radialGraph.type = NodeType::Script;
    radialGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_line()\n"
                         "  coord_radial(theta = \"x\", start = 0, end = 300,\n"
                         "               direction = 1, inner.radius = 0.2)\n"
                         "}\n";
    graph.setupHayScriptNode(radialGraph);
    check(radialGraph.outGraphs.size() == 1 &&
              radialGraph.outGraphs[0].error.isEmpty() &&
              radialGraph.outGraphs[0].coord == "polar" &&
              radialGraph.outGraphs[0].labs.value("polarEnd").toDouble() ==
                  300.0 &&
              radialGraph.outGraphs[0].labs.value("polarInnerRadius")
                      .toDouble() == 0.2 &&
              radialGraph.outGraphs[0].labs.value("polarGrid").toBool(),
          "@GRAPH parses coord_radial end and inner radius");

    Node radialPolarGraph;
    radialPolarGraph.type = NodeType::Script;
    radialPolarGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y)\n"
                              "  geom_line()\n"
                              "  coord_polar(theta = \"x\")\n"
                              "}\n";
    graph.setupHayScriptNode(radialPolarGraph);

    Node polarCartesianGraph;
    polarCartesianGraph.type = NodeType::Script;
    polarCartesianGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x, y = y, fill = series)\n"
                                 "  geom_col(width = 1.0)\n"
                                 "  scale_x_discrete(labels = [\"\"])\n"
                                 "}\n";
    graph.setupHayScriptNode(polarCartesianGraph);

    Node dodgeGraph;
    dodgeGraph.type = NodeType::Script;
    dodgeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = group, y = value, color = series)\n"
                        "  geom_col(position = \"dodge\")\n"
                        "}\n";
    graph.setupHayScriptNode(dodgeGraph);
    check(dodgeGraph.outGraphs.size() == 1 &&
              dodgeGraph.outGraphs[0].error.isEmpty() &&
              dodgeGraph.outGraphs[0].layers.size() == 1 &&
              dodgeGraph.outGraphs[0].layers[0].params.value("position").toString() ==
                  "dodge",
          "@GRAPH parses dodged positions");

    Node positionGraph;
    positionGraph.type = NodeType::Script;
    positionGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = group, y = value, fill = series)\n"
                           "  geom_col(position = \"dodge2\", padding = 0.15)\n"
                           "  geom_point(position = \"jitterdodge\",\n"
                           "             width = 0.12, size = 2.5,\n"
                           "             aes(color = series))\n"
                           "}\n";
    graph.setupHayScriptNode(positionGraph);
    check(positionGraph.outGraphs.size() == 1 &&
              positionGraph.outGraphs[0].error.isEmpty() &&
              positionGraph.outGraphs[0].layers.size() == 2 &&
              positionGraph.outGraphs[0].layers[0].params.value("position")
                      .toString() == "dodge2" &&
              positionGraph.outGraphs[0].layers[1].params.value("position")
                      .toString() == "jitterdodge",
          "@GRAPH parses dodge2 and jitterdodge positions");

    Node positionCallGraph;
    positionCallGraph.type = NodeType::Script;
    positionCallGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
        "@GRAPH(fit) {\n"
        "  aes(x = group, y = value, fill = series)\n"
        "  geom_col(position = position_dodge(width = 0.9))\n"
        "  geom_point(position = position_jitter(width = 0.1,\n"
        "                                       height = 0.2), size = 2)\n"
        "}\n";
    graph.setupHayScriptNode(positionCallGraph);
    check(positionCallGraph.outGraphs.size() == 1 &&
              positionCallGraph.outGraphs[0].error.isEmpty() &&
              positionCallGraph.outGraphs[0].layers.size() == 2 &&
              positionCallGraph.outGraphs[0].layers[0].params
                      .value("position").toString() == "dodge" &&
              positionCallGraph.outGraphs[0].layers[0].params
                      .value("dodge_width").toDouble() == 0.9 &&
              positionCallGraph.outGraphs[0].layers[1].params
                      .value("position").toString() == "jitter" &&
              positionCallGraph.outGraphs[0].layers[1].params
                      .value("width").toDouble() == 0.1 &&
              positionCallGraph.outGraphs[0].layers[1].params
                      .value("height").toDouble() == 0.2,
          "@GRAPH parses position_* calls");

    Node positionCallBaseGraph;
    positionCallBaseGraph.type = NodeType::Script;
    positionCallBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
        "@GRAPH(fit) {\n"
        "  aes(x = group, y = value, fill = series)\n"
        "  geom_col()\n"
        "  geom_point(size = 2)\n"
        "}\n";
    graph.setupHayScriptNode(positionCallBaseGraph);

    Node statGraph;
    statGraph.type = NodeType::Script;
    statGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y)\n"
                       "  stat_summary(fun = \"mean\", error = \"se\")\n"
                       "  stat_summary(fun = \"median\", geom = \"point\", size = 5)\n"
                       "  stat_smooth(method = \"ols\", se = false)\n"
                       "}\n";
    graph.setupHayScriptNode(statGraph);
    check(statGraph.outGraphs.size() == 1 &&
              statGraph.outGraphs[0].error.isEmpty() &&
              statGraph.outGraphs[0].layers.size() == 3 &&
              statGraph.outGraphs[0].layers[0].geom == "summary" &&
              statGraph.outGraphs[0].layers[0].params.value("fun").toString() ==
                  "mean" &&
              statGraph.outGraphs[0].layers[1].geom == "summary" &&
              statGraph.outGraphs[0].layers[2].geom == "smooth",
          "@GRAPH parses independent stat_* layers");

    Node afterStatTermsGraph;
    afterStatTermsGraph.type = NodeType::Script;
    afterStatTermsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x)\n"
                                 "  geom_histogram(aes(y = stage(density)), bins = 8)\n"
                                 "}\n";
    graph.setupHayScriptNode(afterStatTermsGraph);
    check(afterStatTermsGraph.outGraphs.size() == 1 &&
              afterStatTermsGraph.outGraphs[0].error.isEmpty() &&
              afterStatTermsGraph.outGraphs[0].layers[0].aes.y ==
                  "__after_stat__density",
          "@GRAPH marks stage()/after_stat() terms");

    Node afterStatPropGraph;
    afterStatPropGraph.type = NodeType::Script;
    afterStatPropGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = category, y = after_stat(prop), fill = group)\n"
                                "  geom_bar(position = \"dodge\")\n"
                                "}\n";
    graph.setupHayScriptNode(afterStatPropGraph);
    check(afterStatPropGraph.outGraphs.size() == 1 &&
              afterStatPropGraph.outGraphs[0].error.isEmpty() &&
              afterStatPropGraph.outGraphs[0].aes.y ==
                  "__after_stat__prop",
          "@GRAPH marks after_stat(prop) on bars");

    Node afterStatCountGraph;
    afterStatCountGraph.type = NodeType::Script;
    afterStatCountGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x)\n"
                                 "  geom_histogram(bins = 8)\n"
                                 "}\n";
    graph.setupHayScriptNode(afterStatCountGraph);

    Node summaryBinGraph;
    summaryBinGraph.type = NodeType::Script;
    summaryBinGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  stat_summary_bin(bins = 5, fun = \"mean\",\n"
                             "                   error = \"se\")\n"
                             "}\n";
    graph.setupHayScriptNode(summaryBinGraph);
    check(summaryBinGraph.outGraphs.size() == 1 &&
              summaryBinGraph.outGraphs[0].error.isEmpty() &&
              summaryBinGraph.outGraphs[0].layers[0].geom == "summary_bin" &&
              summaryBinGraph.outGraphs[0].layers[0].params.value("bins")
                  .toInt() == 5,
          "@GRAPH parses stat_summary_bin");

    Node extensionGraph;
    extensionGraph.type = NodeType::Script;
    extensionGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, xend = xend, yend = yend,\n"
                            "      color = group)\n"
                            "  geom_range(size = 5, linewidth = 2)\n"
                            "  stat_trend(linewidth = 1.8)\n"
                            "}\n";
    graph.setupHayScriptNode(extensionGraph);
    check(extensionGraph.outGraphs.size() == 1 &&
              extensionGraph.outGraphs[0].error.isEmpty() &&
              extensionGraph.outGraphs[0].layers.size() == 2 &&
              extensionGraph.outGraphs[0].layers[0].geom == "range" &&
              extensionGraph.outGraphs[0].layers[1].geom == "trend",
          "@GRAPH accepts plugin geom_/stat_ ids");

    Node extensionBaseGraph;
    extensionBaseGraph.type = NodeType::Script;
    extensionBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y, color = group)\n"
                                "  geom_point()\n"
                                "}\n";
    graph.setupHayScriptNode(extensionBaseGraph);

    Node functionGraph;
    functionGraph.type = NodeType::Script;
    functionGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x)\n"
                           "  stat_function(fun = \"sin\", a = 2)\n"
                           "}\n";
    graph.setupHayScriptNode(functionGraph);
    check(functionGraph.outGraphs.size() == 1 &&
              functionGraph.outGraphs[0].error.isEmpty() &&
              functionGraph.outGraphs[0].layers[0].geom == "function",
          "@GRAPH parses stat_function");

    Node summary2dGraph;
    summary2dGraph.type = NodeType::Script;
    summary2dGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, z = z)\n"
                            "  stat_summary_2d(bins = 8, fun = \"mean\")\n"
                            "}\n";
    graph.setupHayScriptNode(summary2dGraph);
    check(summary2dGraph.outGraphs.size() == 1 &&
              summary2dGraph.outGraphs[0].error.isEmpty() &&
              summary2dGraph.outGraphs[0].layers[0].geom == "summary_2d",
          "@GRAPH parses stat_summary_2d");

    Node summaryHexGraph;
    summaryHexGraph.type = NodeType::Script;
    summaryHexGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, z = z)\n"
                             "  stat_summary_hex(bins = 8, fun = \"mean\")\n"
                             "}\n";
    graph.setupHayScriptNode(summaryHexGraph);
    check(summaryHexGraph.outGraphs.size() == 1 &&
              summaryHexGraph.outGraphs[0].error.isEmpty() &&
              summaryHexGraph.outGraphs[0].layers[0].geom == "summary_hex",
          "@GRAPH parses stat_summary_hex");

    Node uniqueGraph;
    uniqueGraph.type = NodeType::Script;
    uniqueGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  stat_unique()\n"
                         "}\n";
    graph.setupHayScriptNode(uniqueGraph);
    check(uniqueGraph.outGraphs.size() == 1 &&
              uniqueGraph.outGraphs[0].error.isEmpty() &&
              uniqueGraph.outGraphs[0].layers[0].geom == "point" &&
              uniqueGraph.outGraphs[0].layers[0].params.value("stat")
                      .toString() == "unique",
          "@GRAPH parses stat_unique");

    Node contourGraph;
    contourGraph.type = NodeType::Script;
    contourGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x, y = y, z = z)\n"
                          "  geom_contour(bins = 12, levels = 4)\n"
                          "}\n";
    graph.setupHayScriptNode(contourGraph);
    check(contourGraph.outGraphs.size() == 1 &&
              contourGraph.outGraphs[0].error.isEmpty() &&
              contourGraph.outGraphs[0].layers[0].geom == "contour",
          "@GRAPH parses geom_contour");

    Node contourBaseGraph;
    contourBaseGraph.type = NodeType::Script;
    contourBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y)\n"
                              "  geom_point()\n"
                              "}\n";
    graph.setupHayScriptNode(contourBaseGraph);

    Node quantileGraph;
    quantileGraph.type = NodeType::Script;
    quantileGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y)\n"
                           "  geom_point()\n"
                           "  geom_quantile(quantiles = c(0.1, 0.9))\n"
                           "}\n";
    graph.setupHayScriptNode(quantileGraph);
    check(quantileGraph.outGraphs.size() == 1 &&
              quantileGraph.outGraphs[0].error.isEmpty() &&
              quantileGraph.outGraphs[0].layers.size() == 2 &&
              quantileGraph.outGraphs[0].layers[1].geom == "quantile" &&
              quantileGraph.outGraphs[0].layers[1].params
                      .value("quantiles").toArray().size() == 2,
          "@GRAPH parses geom_quantile");

    Node quantileBaseGraph;
    quantileBaseGraph.type = NodeType::Script;
    quantileBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x, y = y)\n"
                               "  geom_point()\n"
                               "}\n";
    graph.setupHayScriptNode(quantileBaseGraph);

    Node insideLegendGraph;
    insideLegendGraph.type = NodeType::Script;
    insideLegendGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = value, y = score, color = group)\n"
                               "  geom_point()\n"
                               "  theme_minimal(legend.position = c(0.8, 0.2))\n"
                               "}\n";
    graph.setupHayScriptNode(insideLegendGraph);
    check(insideLegendGraph.outGraphs.size() == 1 &&
              insideLegendGraph.outGraphs[0].error.isEmpty() &&
              insideLegendGraph.outGraphs[0].labs.value("legendPosition")
                  .toArray().size() == 2,
          "@GRAPH parses an inside legend position");

    Node insideLegendBaseGraph;
    insideLegendBaseGraph.type = NodeType::Script;
    insideLegendBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                   "@GRAPH(fit) {\n"
                                   "  aes(x = value, y = score, color = group)\n"
                                   "  geom_point()\n"
                                   "  theme_minimal()\n"
                                   "}\n";
    graph.setupHayScriptNode(insideLegendBaseGraph);

    Node stackVjustGraph;
    stackVjustGraph.type = NodeType::Script;
    stackVjustGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, fill = group)\n"
                             "  geom_col()\n"
                             "  geom_text(position = position_stack(vjust = 0.5),\n"
                             "            stat = \"identity\")\n"
                             "}\n";
    graph.setupHayScriptNode(stackVjustGraph);
    check(stackVjustGraph.outGraphs.size() == 1 &&
              stackVjustGraph.outGraphs[0].error.isEmpty() &&
              stackVjustGraph.outGraphs[0].layers.size() == 2 &&
              stackVjustGraph.outGraphs[0].layers[1].params.value("position")
                  .toString() == "stack" &&
              stackVjustGraph.outGraphs[0].layers[1].params.value("vjust")
                  .toDouble() == 0.5,
          "@GRAPH parses position_stack vjust");

    Node afterStatGraph;
    afterStatGraph.type = NodeType::Script;
    afterStatGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = after_stat(count))\n"
                            "  stat_count(geom = \"col\")\n"
                            "  stat_count(geom = \"text\",\n"
                            "             aes(label = after_stat(count)))\n"
                            "}\n";
    graph.setupHayScriptNode(afterStatGraph);
    check(afterStatGraph.outGraphs.size() == 1 &&
              afterStatGraph.outGraphs[0].error.isEmpty() &&
              afterStatGraph.outGraphs[0].aes.y ==
                  "__after_stat__count" &&
              afterStatGraph.outGraphs[0].layers[1].aes.label ==
                  "__after_stat__count" &&
              afterStatGraph.outGraphs[0].layers.size() == 2 &&
              afterStatGraph.outGraphs[0].layers[0].geom == "bar" &&
              afterStatGraph.outGraphs[0].layers[1].geom == "text",
          "@GRAPH resolves after_stat() and stat_* aliases");

    Node stackBarGraph;
    stackBarGraph.type = NodeType::Script;
    stackBarGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = group, y = value, color = series)\n"
                           "  geom_col()\n"
                           "}\n";
    graph.setupHayScriptNode(stackBarGraph);

    Node fillBarGraph;
    fillBarGraph.type = NodeType::Script;
    fillBarGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = group, y = value, color = series)\n"
                          "  geom_col(position = \"fill\")\n"
                          "}\n";
    graph.setupHayScriptNode(fillBarGraph);

    Node flipBarGraph;
    flipBarGraph.type = NodeType::Script;
    flipBarGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = group, y = value, color = series)\n"
                          "  geom_col(position = \"dodge\")\n"
                          "  coord_flip()\n"
                          "}\n";
    graph.setupHayScriptNode(flipBarGraph);
    check(flipBarGraph.outGraphs.size() == 1 &&
              flipBarGraph.outGraphs[0].error.isEmpty() &&
              flipBarGraph.outGraphs[0].coord == "flip",
          "@GRAPH parses flipped bars");

    Node flipViolinGraph;
    flipViolinGraph.type = NodeType::Script;
    flipViolinGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = group, y = value)\n"
                             "  geom_violin()\n"
                             "  coord_flip()\n"
                             "}\n";
    graph.setupHayScriptNode(flipViolinGraph);
    check(flipViolinGraph.outGraphs.size() == 1 &&
              flipViolinGraph.outGraphs[0].error.isEmpty() &&
              flipViolinGraph.outGraphs[0].coord == "flip",
          "@GRAPH parses flipped violins");

    Node notchGraph;
    notchGraph.type = NodeType::Script;
    notchGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = group, y = value)\n"
                        "  geom_boxplot(notch = true, varwidth = true)\n"
                        "}\n";
    graph.setupHayScriptNode(notchGraph);
    check(notchGraph.outGraphs.size() == 1 &&
              notchGraph.outGraphs[0].error.isEmpty() &&
              notchGraph.outGraphs[0].layers[0].params
                      .value(QStringLiteral("notch")).toBool() &&
              notchGraph.outGraphs[0].layers[0].params
                      .value(QStringLiteral("varwidth")).toBool(),
          "@GRAPH parses notched boxplots");

    Node summaryGraph;
    summaryGraph.type = NodeType::Script;
    summaryGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = group, y = value)\n"
                          "  geom_summary(fun = \"median\", error = \"range\", size = 3)\n"
                          "}\n";
    graph.setupHayScriptNode(summaryGraph);
    check(summaryGraph.outGraphs.size() == 1 &&
              summaryGraph.outGraphs[0].error.isEmpty() &&
              summaryGraph.outGraphs[0].layers[0].params
                      .value(QStringLiteral("fun")).toString() == "median" &&
              summaryGraph.outGraphs[0].layers[0].params
                      .value(QStringLiteral("error")).toString() == "range",
          "@GRAPH parses geom_summary");

    Node summaryBoundsGraph;
    summaryBoundsGraph.type = NodeType::Script;
    summaryBoundsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = group, y = value)\n"
                                "  geom_summary(fun = \"mean\",\n"
                                "               fun.min = \"q1\",\n"
                                "               fun.max = \"q3\")\n"
                                "}\n";
    graph.setupHayScriptNode(summaryBoundsGraph);
    check(summaryBoundsGraph.outGraphs.size() == 1 &&
              summaryBoundsGraph.outGraphs[0].error.isEmpty() &&
              summaryBoundsGraph.outGraphs[0].layers[0].params
                      .value("fun.min").toString() == "q1" &&
              summaryBoundsGraph.outGraphs[0].layers[0].params
                      .value("fun.max").toString() == "q3",
          "@GRAPH parses summary bounds");

    Node summaryMeanGraph;
    summaryMeanGraph.type = NodeType::Script;
    summaryMeanGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = group, y = value)\n"
                              "  geom_summary(fun = \"mean\", error = \"se\")\n"
                              "}\n";
    graph.setupHayScriptNode(summaryMeanGraph);

    Node summaryBadBoundsGraph;
    summaryBadBoundsGraph.type = NodeType::Script;
    summaryBadBoundsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                   "@GRAPH(fit) {\n"
                                   "  aes(x = group, y = value)\n"
                                   "  geom_summary(fun.min = \"bogus\")\n"
                                   "}\n";
    graph.setupHayScriptNode(summaryBadBoundsGraph);
    check(summaryBadBoundsGraph.outGraphs.size() == 1 &&
              summaryBadBoundsGraph.outGraphs[0].error.contains(
                  QStringLiteral("fun.min must be")),
          "@GRAPH rejects unknown summary bounds");

    Node badSummaryGraph;
    badSummaryGraph.type = NodeType::Script;
    badSummaryGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = group, y = value)\n"
                             "  geom_summary(error = \"bogus\")\n"
                             "}\n";
    graph.setupHayScriptNode(badSummaryGraph);
    check(badSummaryGraph.outGraphs.size() == 1 &&
              badSummaryGraph.outGraphs[0].error.contains(
                  QStringLiteral("error = se")),
          "@GRAPH rejects unknown summary errors");

    Node freqpolyGraph;
    freqpolyGraph.type = NodeType::Script;
    freqpolyGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x)\n"
                           "  geom_freqpoly(binwidth = 1, boundary = 1,\n"
                           "                color = \"#e15759\")\n"
                           "}\n";
    graph.setupHayScriptNode(freqpolyGraph);
    check(freqpolyGraph.outGraphs.size() == 1 &&
              freqpolyGraph.outGraphs[0].error.isEmpty() &&
              freqpolyGraph.outGraphs[0].layers[0].geom == "freqpoly",
          "@GRAPH parses geom_freqpoly without y");

    Node autoLabelGraph;
    autoLabelGraph.type = NodeType::Script;
    autoLabelGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = group, y = value)\n"
                            "  geom_col(position = \"fill\", fill = \"#4e79a7\")\n"
                            "  geom_text(stat = \"percent\", position = \"fill\",\n"
                            "            color = \"white\", size = 9)\n"
                            "}\n";
    graph.setupHayScriptNode(autoLabelGraph);
    check(autoLabelGraph.outGraphs.size() == 1 &&
              autoLabelGraph.outGraphs[0].error.isEmpty() &&
              autoLabelGraph.outGraphs[0].layers[1].params
                      .value(QStringLiteral("stat")).toString() == "percent",
          "@GRAPH parses automatic percent labels");

    Node badLabelGraph;
    badLabelGraph.type = NodeType::Script;
    badLabelGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = group, y = value)\n"
                           "  geom_text(stat = \"bogus\")\n"
                           "}\n";
    graph.setupHayScriptNode(badLabelGraph);
    check(badLabelGraph.outGraphs.size() == 1 &&
              badLabelGraph.outGraphs[0].error.contains(
                  QStringLiteral("stat = identity")),
          "@GRAPH rejects unknown text stats");

    Node legendOrderBlocksGraph;
    legendOrderBlocksGraph.type = NodeType::Script;
    legendOrderBlocksGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                    "@GRAPH(fit) {\n"
                                    "  aes(x = value, y = score, color = group,\n"
                                    "      shape = group, size = score, alpha = score)\n"
                                    "  geom_point()\n"
                                    "  scale_shape_discrete(labels = [\"Alpha\", \"Beta\"])\n"
                                    "  theme_minimal(legend.order = [\"shape\", \"color\", \"size\", \"alpha\"],\n"
                                    "                legend.spacing = 16)\n"
                                    "}\n";
    graph.setupHayScriptNode(legendOrderBlocksGraph);
    check(legendOrderBlocksGraph.outGraphs.size() == 1 &&
              legendOrderBlocksGraph.outGraphs[0].error.isEmpty() &&
              legendOrderBlocksGraph.outGraphs[0].labs
                      .value("legendOrder").toArray().size() == 4 &&
              legendOrderBlocksGraph.outGraphs[0].labs
                      .value("legendSpacing").toInt() == 16,
          "@GRAPH parses legend order and spacing");

    Node legendOrderBlocksBaseGraph;
    legendOrderBlocksBaseGraph.type = NodeType::Script;
    legendOrderBlocksBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                        "@GRAPH(fit) {\n"
                                        "  aes(x = value, y = score, color = group,\n"
                                        "      shape = group, size = score, alpha = score)\n"
                                        "  geom_point()\n"
                                        "  scale_shape_discrete(labels = [\"Alpha\", \"Beta\"])\n"
                                        "  theme_minimal()\n"
                                        "}\n";
    graph.setupHayScriptNode(legendOrderBlocksBaseGraph);

    Node manualScaleGraph;
    manualScaleGraph.type = NodeType::Script;
    manualScaleGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = value, y = score, color = group)\n"
                              "  geom_point(size = 6)\n"
                              "  scale_color_manual(values = [\"#1f78b4\", \"#e31a1c\"],\n"
                              "                      limits = [\"B\", \"A\"],\n"
                              "                      labels = [\"Bee\", \"Ay\"],\n"
                              "                      title = \"Cohort\")\n"
                              "  scale_x_continuous(title = \"Value axis\")\n"
                              "}\n";
    graph.setupHayScriptNode(manualScaleGraph);
    check(manualScaleGraph.outGraphs.size() == 1 &&
              manualScaleGraph.outGraphs[0].error.isEmpty() &&
              manualScaleGraph.outGraphs[0].scales.value("color").toObject()
                      .value("limits").toArray().size() == 2 &&
              manualScaleGraph.outGraphs[0].scales.value("color").toObject()
                      .value("labels").toArray().size() == 2 &&
              manualScaleGraph.outGraphs[0].scales.value("color").toObject()
                      .value("title").toString() == "Cohort" &&
              manualScaleGraph.outGraphs[0].xScale
                      .value("title").toString() == "Value axis",
          "@GRAPH parses manual limits, labels and titles");

    Node manualScaleBaseGraph;
    manualScaleBaseGraph.type = NodeType::Script;
    manualScaleBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                  "@GRAPH(fit) {\n"
                                  "  aes(x = value, y = score, color = group)\n"
                                  "  geom_point(size = 6)\n"
                                  "}\n";
    graph.setupHayScriptNode(manualScaleBaseGraph);

    Node legendOrderGraph;
    legendOrderGraph.type = NodeType::Script;
    legendOrderGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = value, y = score)\n"
                              "  geom_point(aes(color = group))\n"
                              "  scale_color_discrete(limits = [\"C\", \"A\", \"B\"],\n"
                              "                       labels = [\"Third\", \"First\", \"Second\"])\n"
                              "  labs(color = \"Group\")\n"
                              "}\n";
    graph.setupHayScriptNode(legendOrderGraph);
    check(legendOrderGraph.outGraphs.size() == 1 &&
              legendOrderGraph.outGraphs[0].error.isEmpty() &&
              legendOrderGraph.outGraphs[0].scales.value("color").toObject()
                      .value("limits").toArray().size() == 3,
          "@GRAPH parses ordered legend limits and labels");

    Node violinGraph;
    violinGraph.type = NodeType::Script;
    violinGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = group, y = value)\n"
                         "  geom_violin()\n"
                         "}\n";
    graph.setupHayScriptNode(violinGraph);
    check(violinGraph.outGraphs.size() == 1 &&
              violinGraph.outGraphs[0].error.isEmpty() &&
              violinGraph.outGraphs[0].layers.size() == 1 &&
              violinGraph.outGraphs[0].layers[0].geom == "violin",
          "@GRAPH parses violin plots");

    Node boxGraph;
    boxGraph.type = NodeType::Script;
    boxGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                      "@GRAPH(fit) {\n"
                      "  aes(x = group, y = value)\n"
                      "  geom_boxplot()\n"
                      "}\n";
    graph.setupHayScriptNode(boxGraph);
    check(boxGraph.outGraphs.size() == 1 &&
              boxGraph.outGraphs[0].error.isEmpty() &&
              boxGraph.outGraphs[0].layers.size() == 1 &&
              boxGraph.outGraphs[0].layers[0].geom == "boxplot",
          "@GRAPH parses boxplots");

    Node layerAesGraph;
    layerAesGraph.type = NodeType::Script;
    layerAesGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = value, y = score)\n"
                           "  geom_point(aes(color = group))\n"
                           "  geom_line(aes(color = group))\n"
                           "}\n";
    graph.setupHayScriptNode(layerAesGraph);
    check(layerAesGraph.outGraphs.size() == 1 &&
              layerAesGraph.outGraphs[0].error.isEmpty() &&
              layerAesGraph.outGraphs[0].layers.size() == 2 &&
              layerAesGraph.outGraphs[0].layers[0].aes.color == "group" &&
              layerAesGraph.outGraphs[0].layers[1].aes.color == "group",
          "@GRAPH parses per-layer aes()");

    Node layerPositionAes;
    layerPositionAes.type = NodeType::Script;
    layerPositionAes.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = value, y = score, size = n)\n"
                              "  geom_point(aes(x = other, y = alt, size = weight),\n"
                              "             inherit.aes = false)\n"
                              "}\n";
    graph.setupHayScriptNode(layerPositionAes);
    check(layerPositionAes.outGraphs.size() == 1 &&
              layerPositionAes.outGraphs[0].error.isEmpty() &&
              layerPositionAes.outGraphs[0].layers[0].aes.x == "other" &&
              layerPositionAes.outGraphs[0].layers[0].aes.y == "alt" &&
              layerPositionAes.outGraphs[0].layers[0].aes.size == "weight" &&
              layerPositionAes.outGraphs[0].layers[0].params
                      .value("inherit.aes").toBool() == false,
          "per-layer x/y/size aes() and inherit.aes are parsed");

    Node layerPositionGraph;
    layerPositionGraph.type = NodeType::Script;
    layerPositionGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = value, y = score, color = group)\n"
                                "  geom_point(size = 2)\n"
                                "  geom_line(aes(y = alt), linewidth = 1.4)\n"
                                "}\n";
    graph.setupHayScriptNode(layerPositionGraph);

    Node layerPositionBaseGraph;
    layerPositionBaseGraph.type = NodeType::Script;
    layerPositionBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                    "@GRAPH(fit) {\n"
                                    "  aes(x = value, y = score, color = group)\n"
                                    "  geom_point(size = 2)\n"
                                    "}\n";
    graph.setupHayScriptNode(layerPositionBaseGraph);

    Node layerAngleRejected;
    layerAngleRejected.type = NodeType::Script;
    layerAngleRejected.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = value, y = score)\n"
                                "  geom_point(aes(angle = theta))\n"
                                "}\n";
    graph.setupHayScriptNode(layerAngleRejected);
    check(layerAngleRejected.outGraphs.size() == 1 &&
              !layerAngleRejected.outGraphs[0].error.isEmpty(),
          "per-layer angle/radius aes() is rejected with a clear error");

    Node annotateGraph;
    annotateGraph.type = NodeType::Script;
    annotateGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y)\n"
                           "  geom_point()\n"
                           "  annotate(\"text\", x = 1, y = 2, label = \"note\")\n"
                           "  annotate(\"rect\", xmin = 1, xmax = 2,\n"
                           "           ymin = 1, ymax = 3, fill = \"#eeeeee\")\n"
                           "  annotate(\"segment\", x = 1, y = 1, xend = 2,\n"
                           "           yend = 3, arrow = true)\n"
                           "  annotate(\"point\", x = 2, y = 2, size = 6)\n"
                           "}\n";
    graph.setupHayScriptNode(annotateGraph);
    check(annotateGraph.outGraphs.size() == 1 &&
              annotateGraph.outGraphs[0].error.isEmpty() &&
              annotateGraph.outGraphs[0].annotations.size() == 4 &&
              annotateGraph.outGraphs[0].annotations.at(0).toObject()
                      .value("type").toString() == "text" &&
              annotateGraph.outGraphs[0].annotations.at(1).toObject()
                      .value("type").toString() == "rect",
          "@GRAPH parses annotate() layers");

    Node annotateBaseGraph;
    annotateBaseGraph.type = NodeType::Script;
    annotateBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x, y = y)\n"
                               "  geom_point()\n"
                               "}\n";
    graph.setupHayScriptNode(annotateBaseGraph);

    Node badAnnotateGraph;
    badAnnotateGraph.type = NodeType::Script;
    badAnnotateGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y)\n"
                              "  geom_point()\n"
                              "  annotate(\"bogus\", x = 1, y = 2)\n"
                              "}\n";
    graph.setupHayScriptNode(badAnnotateGraph);
    check(badAnnotateGraph.outGraphs.size() == 1 &&
              badAnnotateGraph.outGraphs[0].error.isEmpty() &&
              badAnnotateGraph.outGraphs[0].annotations.size() == 1 &&
              badAnnotateGraph.outGraphs[0].annotations.at(0).toObject()
                      .value("type").toString() == "bogus",
          "@GRAPH keeps annotation types for extensions");

    Node postCoordTransGraph;
    postCoordTransGraph.type = NodeType::Script;
    postCoordTransGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x, y = y)\n"
                                 "  geom_line()\n"
                                 "  coord_trans(y = \"log10\")\n"
                                 "}\n";
    graph.setupHayScriptNode(postCoordTransGraph);
    check(postCoordTransGraph.outGraphs.size() == 1 &&
              postCoordTransGraph.outGraphs[0].error.isEmpty() &&
              postCoordTransGraph.outGraphs[0].labs
                      .value("coordTransY").toString() == "log10" &&
              postCoordTransGraph.outGraphs[0].yScale
                      .value("trans").toString().isEmpty(),
          "@GRAPH parses post-stat coord_trans");

    Node qqGraph;
    qqGraph.type = NodeType::Script;
    qqGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                     "@GRAPH(fit) {\n"
                     "  aes(sample = value)\n"
                     "  geom_qq()\n"
                     "  geom_qq_line()\n"
                     "}\n";
    graph.setupHayScriptNode(qqGraph);
    check(qqGraph.outGraphs.size() == 1 &&
              qqGraph.outGraphs[0].error.isEmpty() &&
              qqGraph.outGraphs[0].layers.size() == 2 &&
              qqGraph.outGraphs[0].layers[0].geom == "qq" &&
              qqGraph.outGraphs[0].layers[1].geom == "qq_line" &&
              qqGraph.outGraphs[0].aes.sample == "value",
          "@GRAPH parses geom_qq with the sample aesthetic");

    Node rasterGraph;
    rasterGraph.type = NodeType::Script;
    rasterGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y, fill = z)\n"
                         "  geom_raster()\n"
                         "}\n";
    graph.setupHayScriptNode(rasterGraph);
    check(rasterGraph.outGraphs.size() == 1 &&
              rasterGraph.outGraphs[0].error.isEmpty() &&
              rasterGraph.outGraphs[0].layers[0].geom == "raster",
          "@GRAPH parses geom_raster");

    Node countGraph;
    countGraph.type = NodeType::Script;
    countGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y)\n"
                        "  geom_count()\n"
                        "}\n";
    graph.setupHayScriptNode(countGraph);
    check(countGraph.outGraphs.size() == 1 &&
              countGraph.outGraphs[0].error.isEmpty() &&
              countGraph.outGraphs[0].layers[0].geom == "count",
          "@GRAPH parses geom_count");

    Node labelRepelGraph;
    labelRepelGraph.type = NodeType::Script;
    labelRepelGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, label = lab)\n"
                             "  geom_label_repel()\n"
                             "}\n";
    graph.setupHayScriptNode(labelRepelGraph);
    check(labelRepelGraph.outGraphs.size() == 1 &&
              labelRepelGraph.outGraphs[0].error.isEmpty() &&
              labelRepelGraph.outGraphs[0].layers[0].geom ==
                  "label_repel",
          "@GRAPH parses geom_label_repel");

    Node contourFilledGraph;
    contourFilledGraph.type = NodeType::Script;
    contourFilledGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y, z = z)\n"
                                "  geom_contour_filled()\n"
                                "}\n";
    graph.setupHayScriptNode(contourFilledGraph);
    check(contourFilledGraph.outGraphs.size() == 1 &&
              contourFilledGraph.outGraphs[0].error.isEmpty() &&
              contourFilledGraph.outGraphs[0].layers[0].geom ==
                  "contour_filled",
          "@GRAPH parses geom_contour_filled");

    Node blankGraph;
    blankGraph.type = NodeType::Script;
    blankGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y)\n"
                        "  geom_blank()\n"
                        "  geom_point()\n"
                        "}\n";
    graph.setupHayScriptNode(blankGraph);
    check(blankGraph.outGraphs.size() == 1 &&
              blankGraph.outGraphs[0].error.isEmpty() &&
              blankGraph.outGraphs[0].layers[0].geom == "blank",
          "@GRAPH parses geom_blank");

    Node logTicksGraph;
    logTicksGraph.type = NodeType::Script;
    logTicksGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y)\n"
                           "  geom_point()\n"
                           "  scale_y_log10()\n"
                           "  annotation_logticks(sides = \"bl\")\n"
                           "}\n";
    graph.setupHayScriptNode(logTicksGraph);
    check(logTicksGraph.outGraphs.size() == 1 &&
              logTicksGraph.outGraphs[0].error.isEmpty() &&
              logTicksGraph.outGraphs[0].annotations.size() == 1 &&
              logTicksGraph.outGraphs[0].annotations.at(0).toObject()
                      .value("type").toString() == "logticks",
          "@GRAPH parses annotation_logticks");

    Node sfGraph;
    sfGraph.type = NodeType::Script;
    sfGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                     "@GRAPH(fit) {\n"
                     "  aes(x = x, y = y, group = region, fill = region)\n"
                     "  geom_sf()\n"
                     "  coord_sf()\n"
                     "}\n";
    graph.setupHayScriptNode(sfGraph);
    check(sfGraph.outGraphs.size() == 1 &&
              sfGraph.outGraphs[0].error.isEmpty() &&
              sfGraph.outGraphs[0].layers.size() == 1 &&
              sfGraph.outGraphs[0].layers[0].geom == "sf" &&
              sfGraph.outGraphs[0].coord == "fixed",
          "@GRAPH parses geom_sf and coord_sf");

    Node mapGraph;
    mapGraph.type = NodeType::Script;
    mapGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                      "@GRAPH(fit) {\n"
                      "  aes(x = x, y = y, fill = value)\n"
                      "  geom_map(map_id = region)\n"
                      "}\n";
    graph.setupHayScriptNode(mapGraph);
    check(mapGraph.outGraphs.size() == 1 &&
              mapGraph.outGraphs[0].error.isEmpty() &&
              mapGraph.outGraphs[0].layers.size() == 1 &&
              mapGraph.outGraphs[0].layers[0].geom == "map" &&
              mapGraph.outGraphs[0].layers[0].aes.group == "region",
          "@GRAPH parses geom_map map_id grouping");

    Node repelGraph;
    repelGraph.type = NodeType::Script;
    repelGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y, label = lab)\n"
                        "  geom_point()\n"
                        "  geom_text_repel(size = 10)\n"
                        "}\n";
    graph.setupHayScriptNode(repelGraph);
    check(repelGraph.outGraphs.size() == 1 &&
              repelGraph.outGraphs[0].error.isEmpty() &&
              repelGraph.outGraphs[0].layers[1].geom == "text_repel",
          "@GRAPH parses geom_text_repel");

    Node repelBaseGraph;
    repelBaseGraph.type = NodeType::Script;
    repelBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, label = lab)\n"
                            "  geom_point()\n"
                            "  geom_text()\n"
                            "}\n";
    graph.setupHayScriptNode(repelBaseGraph);

    Node segmentGraph;
    segmentGraph.type = NodeType::Script;
    segmentGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x0, y = y0, xend = x1, yend = y1)\n"
                          "  geom_segment(linewidth = 2)\n"
                          "}\n";
    graph.setupHayScriptNode(segmentGraph);
    check(segmentGraph.outGraphs.size() == 1 &&
              segmentGraph.outGraphs[0].error.isEmpty() &&
              segmentGraph.outGraphs[0].layers[0].geom == "segment" &&
              segmentGraph.outGraphs[0].aes.xend == "x1" &&
              segmentGraph.outGraphs[0].aes.yend == "y1",
          "@GRAPH parses segments");

    Node coordGraph;
    coordGraph.type = NodeType::Script;
    coordGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = value, y = score)\n"
                        "  geom_point()\n"
                        "  coord_cartesian(xlim = [2, 4], ylim = [1, 3])\n"
                        "}\n";
    graph.setupHayScriptNode(coordGraph);
    check(coordGraph.outGraphs.size() == 1 &&
              coordGraph.outGraphs[0].error.isEmpty() &&
              coordGraph.outGraphs[0].xlim.size() == 2 &&
              coordGraph.outGraphs[0].ylim.size() == 2,
          "@GRAPH parses coord_cartesian limits");

    Node legendGraph;
    legendGraph.type = NodeType::Script;
    legendGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = value, y = score, color = group)\n"
                         "  geom_point()\n"
                         "  labs(color = \"Group\")\n"
                         "  theme_minimal(legend.position = \"none\")\n"
                         "}\n";
    graph.setupHayScriptNode(legendGraph);
    check(legendGraph.outGraphs.size() == 1 &&
              legendGraph.outGraphs[0].error.isEmpty() &&
              legendGraph.outGraphs[0].labs.value("legendPosition").toString() ==
                  "none" &&
              legendGraph.outGraphs[0].labs.value("color").toString() ==
                  "Group",
          "@GRAPH parses legend title and position");

    Node stackedAreaGraph;
    stackedAreaGraph.type = NodeType::Script;
    stackedAreaGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = value, y = score, fill = group)\n"
                              "  geom_area(alpha = 0.5)\n"
                              "}\n";
    graph.setupHayScriptNode(stackedAreaGraph);

    Node filledAreaGraph;
    filledAreaGraph.type = NodeType::Script;
    filledAreaGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = value, y = score, fill = group)\n"
                             "  geom_area(position = \"fill\", alpha = 0.6)\n"
                             "}\n";
    graph.setupHayScriptNode(filledAreaGraph);

    Node legendBottomGraph;
    legendBottomGraph.type = NodeType::Script;
    legendBottomGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = value, y = score, color = group)\n"
                               "  geom_point()\n"
                               "  labs(color = \"Group\")\n"
                               "  theme_minimal(legend.position = \"bottom\")\n"
                               "}\n";
    graph.setupHayScriptNode(legendBottomGraph);
    check(legendBottomGraph.outGraphs.size() == 1 &&
              legendBottomGraph.outGraphs[0].error.isEmpty() &&
              legendBottomGraph.outGraphs[0].labs
                      .value("legendPosition").toString() == "bottom",
          "@GRAPH parses a bottom legend position");

    Node legendTopGraph;
    legendTopGraph.type = NodeType::Script;
    legendTopGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = value, y = score, color = group)\n"
                            "  geom_point()\n"
                            "  theme_classic(legend.position = \"top\")\n"
                            "}\n";
    graph.setupHayScriptNode(legendTopGraph);
    check(legendTopGraph.outGraphs.size() == 1 &&
              legendTopGraph.outGraphs[0].error.isEmpty() &&
              legendTopGraph.outGraphs[0].labs
                      .value("legendPosition").toString() == "top",
          "@GRAPH parses a top legend position");

    Node legendLeftGraph;
    legendLeftGraph.type = NodeType::Script;
    legendLeftGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = value, y = score, color = group)\n"
                             "  geom_point()\n"
                             "  theme_minimal(legend.position = \"left\")\n"
                             "}\n";
    graph.setupHayScriptNode(legendLeftGraph);
    check(legendLeftGraph.outGraphs.size() == 1 &&
              legendLeftGraph.outGraphs[0].error.isEmpty() &&
              legendLeftGraph.outGraphs[0].labs
                      .value("legendPosition").toString() == "left",
          "@GRAPH parses a left legend position");

    Node reverseGraph;
    reverseGraph.type = NodeType::Script;
    reverseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x, y = y)\n"
                          "  geom_point(size = 6)\n"
                          "  scale_y_reverse()\n"
                          "}\n";
    graph.setupHayScriptNode(reverseGraph);
    check(reverseGraph.outGraphs.size() == 1 &&
              reverseGraph.outGraphs[0].error.isEmpty() &&
              reverseGraph.outGraphs[0].yScale
                      .value("reverse").toBool(),
          "@GRAPH parses reversed scales");

    Node fixedCoordGraph;
    fixedCoordGraph.type = NodeType::Script;
    fixedCoordGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  geom_point(size = 6)\n"
                             "  coord_fixed(ratio = 2)\n"
                             "}\n";
    graph.setupHayScriptNode(fixedCoordGraph);
    check(fixedCoordGraph.outGraphs.size() == 1 &&
              fixedCoordGraph.outGraphs[0].error.isEmpty() &&
              fixedCoordGraph.outGraphs[0].coord == "fixed" &&
              fixedCoordGraph.outGraphs[0].labs
                      .value("fixedRatio").toDouble() == 2.0,
          "@GRAPH parses coord_fixed ratios");

    Node secAxisGraph;
    secAxisGraph.type = NodeType::Script;
    secAxisGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x, y = y)\n"
                          "  geom_point(size = 6)\n"
                          "  scale_y_continuous(sec_axis = 2.54,\n"
                          "                     sec_title = \"cm\")\n"
                          "}\n";
    graph.setupHayScriptNode(secAxisGraph);
    check(secAxisGraph.outGraphs.size() == 1 &&
              secAxisGraph.outGraphs[0].error.isEmpty() &&
              secAxisGraph.outGraphs[0].yScale
                      .value("secAxis").toDouble() == 2.54 &&
              secAxisGraph.outGraphs[0].yScale
                      .value("secTitle").toString() == "cm",
          "@GRAPH parses a secondary y axis");

    Node secAxisXGraph;
    secAxisXGraph.type = NodeType::Script;
    secAxisXGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y)\n"
                           "  geom_point(size = 6)\n"
                           "  scale_x_continuous(sec_axis = -1,\n"
                           "                     sec_title = \"mirror\")\n"
                           "}\n";
    graph.setupHayScriptNode(secAxisXGraph);
    check(secAxisXGraph.outGraphs.size() == 1 &&
              secAxisXGraph.outGraphs[0].error.isEmpty() &&
              secAxisXGraph.outGraphs[0].xScale
                      .value("secAxis").toDouble() == -1.0,
          "@GRAPH parses a secondary x axis");

    Node secAxisFlipGraph;
    secAxisFlipGraph.type = NodeType::Script;
    secAxisFlipGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y)\n"
                              "  geom_point(size = 6)\n"
                              "  scale_y_continuous(sec_axis = 2.54,\n"
                              "                     sec_title = \"cm\")\n"
                              "  coord_flip()\n"
                              "}\n";
    graph.setupHayScriptNode(secAxisFlipGraph);

    Node secAxisLegendGraph;
    secAxisLegendGraph.type = NodeType::Script;
    secAxisLegendGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y, color = z)\n"
                                "  geom_point(size = 6)\n"
                                "  scale_y_continuous(sec_axis = 2.54,\n"
                                "                     sec_title = \"cm\")\n"
                                "}\n";
    graph.setupHayScriptNode(secAxisLegendGraph);

    Node customLabelsGraph;
    customLabelsGraph.type = NodeType::Script;
    customLabelsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x, y = y)\n"
                               "  geom_point(size = 6)\n"
                               "  scale_y_continuous(breaks = [1, 3, 5],\n"
                               "                     labels = [\"low\", \"mid\", \"high\"])\n"
                               "}\n";
    graph.setupHayScriptNode(customLabelsGraph);
    check(customLabelsGraph.outGraphs.size() == 1 &&
              customLabelsGraph.outGraphs[0].error.isEmpty() &&
              customLabelsGraph.outGraphs[0].yScale
                      .value("labels").toArray().size() == 3,
          "@GRAPH parses continuous tick labels");

    Node guidesGraph;
    guidesGraph.type = NodeType::Script;
    guidesGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y, color = z, size = z)\n"
                         "  geom_point()\n"
                         "  guides(color = guide_legend(title = \"Series\",\n"
                         "                              ncol = 2, reverse = true,\n"
                         "                              key_glyph = \"rect\",\n"
                         "                              override.aes = list(size = 9)),\n"
                         "         size = \"none\")\n"
                         "}\n";
    graph.setupHayScriptNode(guidesGraph);
    check(guidesGraph.outGraphs.size() == 1 &&
              guidesGraph.outGraphs[0].error.isEmpty() &&
              guidesGraph.outGraphs[0].guides.value("color").toObject()
                      .value("type").toString() == "guide_legend" &&
              guidesGraph.outGraphs[0].guides.value("color").toObject()
                      .value("title").toString() == "Series" &&
              guidesGraph.outGraphs[0].guides.value("color").toObject()
                      .value("ncol").toInt() == 2 &&
              guidesGraph.outGraphs[0].guides.value("color").toObject()
                      .value("reverse").toBool() == true &&
              guidesGraph.outGraphs[0].guides.value("color").toObject()
                      .value("key_glyph").toString() == "rect" &&
              guidesGraph.outGraphs[0].guides.value("color").toObject()
                      .value("override.aes").toObject()
                      .value("size").toInt() == 9 &&
              guidesGraph.outGraphs[0].guides.value("size").toString() ==
                  "none",
          "@GRAPH parses guides and guide_legend options");

    Node binsGuideGraph;
    binsGuideGraph.type = NodeType::Script;
    binsGuideGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, color = z)\n"
                            "  geom_point()\n"
                            "  scale_color_binned(bins = 4)\n"
                            "  guides(color = guide_bins())\n"
                            "}\n";
    graph.setupHayScriptNode(binsGuideGraph);
    check(binsGuideGraph.outGraphs.size() == 1 &&
              binsGuideGraph.outGraphs[0].error.isEmpty() &&
              binsGuideGraph.outGraphs[0].guides.value("color").toObject()
                      .value("type").toString() == "guide_bins" &&
              binsGuideGraph.outGraphs[0].scales.value("color").toObject()
                      .value("bins").toInt() == 4,
          "@GRAPH parses binned guides with interval labels");

    Node stepGuideGraph;
    stepGuideGraph.type = NodeType::Script;
    stepGuideGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, color = z)\n"
                            "  geom_point()\n"
                            "  scale_color_binned(bins = 5)\n"
                            "  guides(color = guide_coloursteps())\n"
                            "}\n";
    graph.setupHayScriptNode(stepGuideGraph);
    check(stepGuideGraph.outGraphs.size() == 1 &&
              stepGuideGraph.outGraphs[0].error.isEmpty() &&
              stepGuideGraph.outGraphs[0].guides.value("color").toObject()
                      .value("type").toString() == "guide_coloursteps" &&
              stepGuideGraph.outGraphs[0].scales.value("color").toObject()
                      .value("bins").toInt() == 5,
          "@GRAPH parses stepped colour guides");

    Node axisGuideGraph;
    axisGuideGraph.type = NodeType::Script;
    axisGuideGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_col()\n"
                            "  scale_x_discrete(labels = [\"A\", \"B\", \"C\"])\n"
                            "  guides(x = guide_axis(angle = 45, n.dodge = 2,\n"
                            "                      check.overlap = true),\n"
                            "         y = \"none\")\n"
                            "}\n";
    graph.setupHayScriptNode(axisGuideGraph);
    check(axisGuideGraph.outGraphs.size() == 1 &&
              axisGuideGraph.outGraphs[0].error.isEmpty() &&
              axisGuideGraph.outGraphs[0].guides.value("x").toObject()
                      .value("type").toString() == "guide_axis" &&
              axisGuideGraph.outGraphs[0].guides.value("x").toObject()
                      .value("angle").toInt() == 45 &&
              axisGuideGraph.outGraphs[0].guides.value("x").toObject()
                      .value("n.dodge").toInt() == 2 &&
              axisGuideGraph.outGraphs[0].guides.value("x").toObject()
                      .value("check.overlap").toBool() == true &&
              axisGuideGraph.outGraphs[0].guides.value("y").toString() ==
                  "none",
          "@GRAPH parses guide_axis options");

    Node axisGuideBaseGraph;
    axisGuideBaseGraph.type = NodeType::Script;
    axisGuideBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y)\n"
                                "  geom_col()\n"
                                "  scale_x_discrete(labels = [\"A\", \"B\", \"C\"])\n"
                                "}\n";
    graph.setupHayScriptNode(axisGuideBaseGraph);

    Node guidesBaseGraph;
    guidesBaseGraph.type = NodeType::Script;
    guidesBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, color = z, size = z)\n"
                             "  geom_point()\n"
                             "}\n";
    graph.setupHayScriptNode(guidesBaseGraph);

    Node panelOptionsGraph;
    panelOptionsGraph.type = NodeType::Script;
    panelOptionsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x, y = y)\n"
                               "  geom_point(size = 6)\n"
                               "  theme_minimal(panel.grid = \"none\",\n"
                               "                axis.line = false,\n"
                               "                panel.border = true)\n"
                               "}\n";
    graph.setupHayScriptNode(panelOptionsGraph);
    check(panelOptionsGraph.outGraphs.size() == 1 &&
              panelOptionsGraph.outGraphs[0].error.isEmpty() &&
              panelOptionsGraph.outGraphs[0].labs
                      .value("panelGrid").toString() == "none" &&
              panelOptionsGraph.outGraphs[0].labs
                      .value("axisLine").toBool() == false &&
              panelOptionsGraph.outGraphs[0].labs
                      .value("panelBorder").toBool() == true,
          "@GRAPH parses panel and axis options");

    Node themeElementsGraph;
    themeElementsGraph.type = NodeType::Script;
    themeElementsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
        "@GRAPH(fit) {\n"
        "  aes(x = x, y = y, color = region)\n"
        "  geom_point(size = 4)\n"
        "  facet_wrap(region, ncol = 2)\n"
        "  theme_minimal()\n"
        "  theme(panel.background = element_rect(fill = \"#f7f7f7\"),\n"
        "        strip.background = element_rect(fill = \"#4e79a7\"),\n"
        "        strip.text = element_text(color = \"#ffffff\"),\n"
        "        panel.grid.major = element_line(color = \"#dddddd\"),\n"
        "        panel.grid.minor = element_line(color = \"#eeeeee\"),\n"
        "        panel.grid.major.x = element_blank(),\n"
        "        panel.grid.major.y = element_line(color = \"#d0d0d0\"),\n"
        "        panel.border = element_rect(color = \"#666666\"),\n"
        "        legend.background = element_rect(fill = \"#f0f0f0\"),\n"
        "        legend.key.size = 24,\n"
        "        legend.margin = 6,\n"
        "        plot.title = element_text(color = \"#2b2b2b\", size = 13),\n"
        "        axis.text = element_text(size = 10, color = \"#444444\"),\n"
        "        axis.title = element_text(size = 11),\n"
        "        axis.ticks = element_line(color = \"#666666\", linewidth = 1),\n"
        "        axis.ticks.length = 5,\n"
        "        panel.spacing = 14,\n"
        "        plot.margin = c(8, 12, 8, 12))\n"
        "}\n";
    graph.setupHayScriptNode(themeElementsGraph);
    check(themeElementsGraph.outGraphs.size() == 1 &&
              themeElementsGraph.outGraphs[0].error.isEmpty() &&
              themeElementsGraph.outGraphs[0].labs
                      .value("panel.background").toObject()
                      .value("fill").toString() == "#f7f7f7" &&
              themeElementsGraph.outGraphs[0].labs
                      .value("strip.text").toObject()
                      .value("color").toString() == "#ffffff" &&
              themeElementsGraph.outGraphs[0].labs
                      .value("legend.key.size").toDouble() == 24.0 &&
              themeElementsGraph.outGraphs[0].labs
                      .value("legend.margin").toInt() == 6 &&
              themeElementsGraph.outGraphs[0].labs
                      .value("axis.text").toObject()
                      .value("size").toInt() == 10 &&
              themeElementsGraph.outGraphs[0].labs
                      .value("axis.ticks.length").toInt() == 5 &&
              themeElementsGraph.outGraphs[0].labs
                      .value("panel.spacing").toInt() == 14 &&
              themeElementsGraph.outGraphs[0].labs
                      .value("panel.grid.minor").toObject()
                      .value("color").toString() == "#eeeeee" &&
              themeElementsGraph.outGraphs[0].labs
                      .value("plot.margin").toArray().size() == 4 &&
              themeElementsGraph.outGraphs[0].labs
                      .value("panel.grid.major.x").toBool() == false &&
              themeElementsGraph.outGraphs[0].labs
                      .value("panel.grid.major.y").toObject()
                      .value("color").toString() == "#d0d0d0",
          "@GRAPH parses theme elements");

    Node relThemeGraph;
    relThemeGraph.type = NodeType::Script;
    relThemeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y)\n"
                           "  geom_point()\n"
                           "  theme_minimal(base_size = 12,\n"
                           "                axis.text = element_text(size = rel(1.25)),\n"
                           "                plot.title = element_text(size = rel(1.6)))\n"
                           "}\n";
    graph.setupHayScriptNode(relThemeGraph);
    check(relThemeGraph.outGraphs.size() == 1 &&
              relThemeGraph.outGraphs[0].error.isEmpty() &&
              relThemeGraph.outGraphs[0].labs.value("axis.text").toObject()
                      .value("size").toInt() == 15 &&
              relThemeGraph.outGraphs[0].labs.value("plot.title").toObject()
                      .value("size").toInt() == 19,
          "@GRAPH resolves rel() theme sizes against base_size");

    Node themeUnitGraph;
    themeUnitGraph.type = NodeType::Script;
    themeUnitGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point()\n"
                            "  theme_set(theme_dark(base_size = 13))\n"
                            "  theme(plot.margin = unit(10, \"mm\"),\n"
                            "        axis.ticks.length = unit(6, \"pt\"),\n"
                            "        complete = true)\n"
                            "}\n";
    graph.setupHayScriptNode(themeUnitGraph);
    check(themeUnitGraph.outGraphs.size() == 1 &&
              themeUnitGraph.outGraphs[0].error.isEmpty() &&
              themeUnitGraph.outGraphs[0].theme == "dark" &&
              themeUnitGraph.outGraphs[0].baseSize == 13 &&
              qRound(themeUnitGraph.outGraphs[0].labs.value("plot.margin")
                         .toDouble()) == 28 &&
              themeUnitGraph.outGraphs[0].labs.value("axis.ticks.length")
                      .toInt() == 6,
          "@GRAPH parses theme_set, unit() and complete");

    Node stripSidesGraph;
    stripSidesGraph.type = NodeType::Script;
    stripSidesGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  geom_point()\n"
                             "  facet_grid(region ~ year, switch = \"both\")\n"
                             "  theme(strip.background.bottom = element_rect(fill = \"#4e79a7\"),\n"
                             "        strip.text.bottom = element_text(color = \"#ffffff\"),\n"
                             "        strip.background.left = element_rect(fill = \"#e15759\"),\n"
                             "        strip.text.left = element_text(color = \"#ffffff\"))\n"
                             "}\n";
    graph.setupHayScriptNode(stripSidesGraph);
    check(stripSidesGraph.outGraphs.size() == 1 &&
              stripSidesGraph.outGraphs[0].error.isEmpty() &&
              stripSidesGraph.outGraphs[0].labs
                      .value("strip.background.bottom").toObject()
                      .value("fill").toString() == "#4e79a7" &&
              stripSidesGraph.outGraphs[0].labs
                      .value("strip.background.left").toObject()
                      .value("fill").toString() == "#e15759",
          "@GRAPH parses per-side strip elements");

    Node legendJustGraph;
    legendJustGraph.type = NodeType::Script;
    legendJustGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, color = g)\n"
                             "  geom_point()\n"
                             "  theme(legend.position = c(0.98, 0.98),\n"
                             "        legend.justification = c(1, 1))\n"
                             "}\n";
    graph.setupHayScriptNode(legendJustGraph);
    const QJsonArray legendJust = legendJustGraph.outGraphs.size() == 1
        ? legendJustGraph.outGraphs[0].labs
              .value("legend.justification").toArray()
        : QJsonArray();
    check(legendJustGraph.outGraphs.size() == 1 &&
              legendJustGraph.outGraphs[0].error.isEmpty() &&
              legendJust.size() == 2 &&
              legendJust.at(0).toDouble() == 1.0 &&
              legendJust.at(1).toDouble() == 1.0,
          "@GRAPH parses legend justification");

    Node legendDirectionGraph;
    legendDirectionGraph.type = NodeType::Script;
    legendDirectionGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                  "@GRAPH(fit) {\n"
                                  "  aes(x = x, y = y, color = g)\n"
                                  "  geom_point()\n"
                                  "  theme(legend.direction = \"horizontal\")\n"
                                  "}\n";
    graph.setupHayScriptNode(legendDirectionGraph);
    check(legendDirectionGraph.outGraphs.size() == 1 &&
              legendDirectionGraph.outGraphs[0].error.isEmpty() &&
              legendDirectionGraph.outGraphs[0].labs
                      .value("legend.direction").toString() == "horizontal",
          "@GRAPH parses legend direction");

    Node fillStatGraph;
    fillStatGraph.type = NodeType::Script;
    fillStatGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, fill = after_stat(count))\n"
                           "  geom_histogram(bins = 5)\n"
                           "}\n";
    graph.setupHayScriptNode(fillStatGraph);
    Node fillFixedGraph;
    fillFixedGraph.type = NodeType::Script;
    fillFixedGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x)\n"
                            "  geom_histogram(bins = 5, fill = \"#4e79a7\")\n"
                            "}\n";
    graph.setupHayScriptNode(fillFixedGraph);
    check(fillStatGraph.outGraphs.size() == 1 &&
              fillStatGraph.outGraphs[0].error.isEmpty() &&
              fillStatGraph.outGraphs[0].aes.fill.find(
                  "after_stat") != std::string::npos,
          "@GRAPH parses computed fill aesthetics");

    Node customGuideGraph;
    customGuideGraph.type = NodeType::Script;
    customGuideGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y, color = z)\n"
                              "  geom_point()\n"
                              "  scale_color_gradient(extension = \"guide_demo\",\n"
                              "                       low = \"#132b43\", high = \"#56b1f7\")\n"
                              "}\n";
    graph.setupHayScriptNode(customGuideGraph);
    Node plainGradientGraph;
    plainGradientGraph.type = NodeType::Script;
    plainGradientGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y, color = z)\n"
                                "  geom_point()\n"
                                "  scale_color_gradient()\n"
                                "}\n";
    graph.setupHayScriptNode(plainGradientGraph);
    check(customGuideGraph.outGraphs.size() == 1 &&
              customGuideGraph.outGraphs[0].error.isEmpty() &&
              customGuideGraph.outGraphs[0].scales.value("color")
                      .toObject().value("extension").toString() ==
                  "guide_demo",
          "@GRAPH parses custom guide extensions");

    Node extensionThemeGraph;
    extensionThemeGraph.type = NodeType::Script;
    extensionThemeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x, y = y)\n"
                                 "  geom_point()\n"
                                 "  annotate(\"star\", x = 0.8, y = 0.9, size = 10,\n"
                                 "           color = \"#e9c46a\")\n"
                                 "  theme(theme.extension = \"mono_dark\")\n"
                                 "}\n";
    graph.setupHayScriptNode(extensionThemeGraph);
    check(extensionThemeGraph.outGraphs.size() == 1 &&
              extensionThemeGraph.outGraphs[0].error.isEmpty() &&
              extensionThemeGraph.outGraphs[0].labs
                      .value("theme.extension").toString() == "mono_dark" &&
              extensionThemeGraph.outGraphs[0].annotations.size() == 1 &&
              extensionThemeGraph.outGraphs[0].annotations.at(0).toObject()
                      .value("type").toString() == "star",
          "@GRAPH accepts extension themes and annotations");

    Node manualNumericScaleGraph;
    manualNumericScaleGraph.type = NodeType::Script;
    manualNumericScaleGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                     "@GRAPH(fit) {\n"
                                     "  aes(x = x, y = y, size = g, alpha = g)\n"
                                     "  geom_point()\n"
                                     "  scale_size_manual(values = [3, 6, 10],\n"
                                     "                     labels = [\"S\", \"M\", \"L\"])\n"
                                     "  scale_alpha_manual(values = [0.35, 0.65, 1])\n"
                                     "}\n";
    graph.setupHayScriptNode(manualNumericScaleGraph);
    check(manualNumericScaleGraph.outGraphs.size() == 1 &&
              manualNumericScaleGraph.outGraphs[0].error.isEmpty() &&
              manualNumericScaleGraph.outGraphs[0].scales.value("size")
                      .toObject().value("type").toString() == "manual" &&
              manualNumericScaleGraph.outGraphs[0].scales.value("size")
                      .toObject().value("values").toArray().size() == 3 &&
              manualNumericScaleGraph.outGraphs[0].scales.value("size")
                      .toObject().value("labels").toArray().size() == 3 &&
              manualNumericScaleGraph.outGraphs[0].scales.value("alpha")
                      .toObject().value("values").toArray().size() == 3,
          "@GRAPH parses manual size and alpha scales");

    Node binnedScaleGraph;
    binnedScaleGraph.type = NodeType::Script;
    binnedScaleGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y, size = z)\n"
                              "  geom_point()\n"
                              "  scale_size_binned(bins = 3, range = [3, 11])\n"
                              "}\n";
    graph.setupHayScriptNode(binnedScaleGraph);
    check(binnedScaleGraph.outGraphs.size() == 1 &&
              binnedScaleGraph.outGraphs[0].error.isEmpty() &&
              binnedScaleGraph.outGraphs[0].scales.value("size")
                      .toObject().value("type").toString() == "binned" &&
              binnedScaleGraph.outGraphs[0].scales.value("size")
                      .toObject().value("bins").toInt() == 3,
          "@GRAPH parses binned size scales");

    Node viewGraph;
    viewGraph.type = NodeType::Script;
    viewGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit, interactive = true) {\n"
                       "  aes(x = x, y = y)\n"
                       "  geom_point()\n"
                       "}\n";
    graph.setupHayScriptNode(viewGraph);
    check(viewGraph.outGraphs.size() == 1 &&
              viewGraph.outGraphs[0].interactive &&
              viewGraph.outGraphs[0].toJson()
                  .value("interactive").toBool(),
          "@GRAPH enables interaction explicitly");

    Node staticGraph;
    staticGraph.type = NodeType::Script;
    staticGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_point()\n"
                         "}\n";
    graph.setupHayScriptNode(staticGraph);
    check(staticGraph.outGraphs.size() == 1 &&
              !staticGraph.outGraphs[0].interactive &&
              !staticGraph.outGraphs[0].toJson()
                   .value("interactive").toBool(),
          "graphs are static unless interactive = true");

    Node advancedStyleGraph;
    advancedStyleGraph.type = NodeType::Script;
    advancedStyleGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y, color = z)\n"
                                "  geom_line(linewidth = 2, linetype = \"dash:8,4\")\n"
                                "  annotate(\"label\", x = 2, y = 3,\n"
                                "           label = \"**Bold** normal\")\n"
                                "  scale_color_gradient(low = \"#0072B2\", high = \"#D55E00\")\n"
                                "  theme_minimal(base_size = 11,\n"
                                "                font.family = \"DejaVu Serif\",\n"
                                "                axis.line.bottom = element_blank(),\n"
                                "                axis.line.right = element_line(color = \"#D55E00\"))\n"
                                "}\n";
    graph.setupHayScriptNode(advancedStyleGraph);
    check(advancedStyleGraph.outGraphs.size() == 1 &&
              advancedStyleGraph.outGraphs[0].error.isEmpty() &&
              advancedStyleGraph.outGraphs[0].labs
                      .value("font.family").toString() == "DejaVu Serif" &&
              advancedStyleGraph.outGraphs[0].labs
                      .value("axis.line.bottom").toBool() == false &&
              advancedStyleGraph.outGraphs[0].layers[0].params
                      .value("linetype").toString() == "dash:8,4",
          "@GRAPH parses fonts, per-side axis lines and dash patterns");

    Node themeElementsBaseGraph;
    themeElementsBaseGraph.type = NodeType::Script;
    themeElementsBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
        "@GRAPH(fit) {\n"
        "  aes(x = x, y = y, color = region)\n"
        "  geom_point(size = 4)\n"
        "  facet_wrap(region, ncol = 2)\n"
        "  theme_minimal()\n"
        "}\n";
    graph.setupHayScriptNode(themeElementsBaseGraph);

    Node panelBaseGraph;
    panelBaseGraph.type = NodeType::Script;
    panelBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point(size = 6)\n"
                            "  theme_minimal()\n"
                            "}\n";
    graph.setupHayScriptNode(panelBaseGraph);

    Node captionGraph;
    captionGraph.type = NodeType::Script;
    captionGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x, y = y)\n"
                          "  geom_point(size = 6)\n"
                          "  labs(title = \"Caption test\",\n"
                          "       caption = \"Source: probe frame\")\n"
                          "}\n";
    graph.setupHayScriptNode(captionGraph);

    Node captionBaseGraph;
    captionBaseGraph.type = NodeType::Script;
    captionBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y)\n"
                              "  geom_point(size = 6)\n"
                              "  labs(title = \"Caption test\")\n"
                              "}\n";
    graph.setupHayScriptNode(captionBaseGraph);

    Node themeGrayGraph;
    themeGrayGraph.type = NodeType::Script;
    themeGrayGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point(size = 6)\n"
                            "  theme_gray()\n"
                            "}\n";
    graph.setupHayScriptNode(themeGrayGraph);
    check(themeGrayGraph.outGraphs.size() == 1 &&
              themeGrayGraph.outGraphs[0].error.isEmpty() &&
              themeGrayGraph.outGraphs[0].theme == "gray",
          "@GRAPH parses gray themes");

    Node themeLightGraph;
    themeLightGraph.type = NodeType::Script;
    themeLightGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  geom_point(size = 6)\n"
                             "  theme_light()\n"
                             "}\n";
    graph.setupHayScriptNode(themeLightGraph);

    Node themeVoidGraph;
    themeVoidGraph.type = NodeType::Script;
    themeVoidGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point(size = 6)\n"
                            "  theme_void()\n"
                            "}\n";
    graph.setupHayScriptNode(themeVoidGraph);

    Node themeTuningGraph;
    themeTuningGraph.type = NodeType::Script;
    themeTuningGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = value, y = score, color = group)\n"
                              "  geom_point()\n"
                              "  labs(title = \"Tuned theme\", color = \"Group\")\n"
                              "  theme_minimal(axis.text.size = 13,\n"
                              "                axis.text.angle = -30,\n"
                              "                legend.title.size = 12,\n"
                              "                plot.title.size = 18)\n"
                              "}\n";
    graph.setupHayScriptNode(themeTuningGraph);
    check(themeTuningGraph.outGraphs.size() == 1 &&
              themeTuningGraph.outGraphs[0].error.isEmpty() &&
              themeTuningGraph.outGraphs[0].labs
                      .value("axisTextSize").toInt() == 13 &&
              themeTuningGraph.outGraphs[0].labs
                      .value("axisTextAngle").toInt() == -30 &&
              themeTuningGraph.outGraphs[0].labs
                      .value("legendTitleSize").toInt() == 12 &&
              themeTuningGraph.outGraphs[0].labs
                      .value("titleSize").toInt() == 18,
          "@GRAPH parses theme text sizes and angles");

    Node themeBaseGraph;
    themeBaseGraph.type = NodeType::Script;
    themeBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = value, y = score, color = group)\n"
                            "  geom_point()\n"
                            "  labs(title = \"Tuned theme\", color = \"Group\")\n"
                            "  theme_minimal()\n"
                            "}\n";
    graph.setupHayScriptNode(themeBaseGraph);

    Node coordCategoricalGraph;
    coordCategoricalGraph.type = NodeType::Script;
    coordCategoricalGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                   "@GRAPH(fit) {\n"
                                   "  aes(x = group, y = value)\n"
                                   "  geom_col()\n"
                                   "  coord_cartesian(xlim = [\"B\", \"A\"])\n"
                                   "}\n";
    graph.setupHayScriptNode(coordCategoricalGraph);
    check(coordCategoricalGraph.outGraphs.size() == 1 &&
              coordCategoricalGraph.outGraphs[0].error.isEmpty() &&
              coordCategoricalGraph.outGraphs[0].xlim.size() == 2,
          "@GRAPH parses categorical coord_cartesian limits");

    Node weightedHistogramGraph;
    weightedHistogramGraph.type = NodeType::Script;
    weightedHistogramGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                    "@GRAPH(fit) {\n"
                                    "  aes(x = wage, weight = w)\n"
                                    "  geom_histogram(bins = 5)\n"
                                    "}\n";
    graph.setupHayScriptNode(weightedHistogramGraph);
    check(weightedHistogramGraph.outGraphs.size() == 1 &&
              weightedHistogramGraph.outGraphs[0].error.isEmpty() &&
              weightedHistogramGraph.outGraphs[0].aes.weight == "w",
          "@GRAPH parses histogram weights");

    Node tileGraph;
    tileGraph.type = NodeType::Script;
    tileGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = region, y = year, fill = value)\n"
                       "  geom_tile()\n"
                       "  scale_fill_gradient(low = \"#132b43\", high = \"#56b1f7\")\n"
                       "}\n";
    graph.setupHayScriptNode(tileGraph);
    check(tileGraph.outGraphs.size() == 1 &&
              tileGraph.outGraphs[0].error.isEmpty() &&
              tileGraph.outGraphs[0].layers[0].geom == "tile",
          "@GRAPH parses heatmap tiles");

    Node histogramGraph;
    histogramGraph.type = NodeType::Script;
    histogramGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = wage)\n"
                            "  geom_histogram(bins = 10)\n"
                            "}\n";
    graph.setupHayScriptNode(histogramGraph);
    check(histogramGraph.outGraphs.size() == 1 &&
              histogramGraph.outGraphs[0].error.isEmpty() &&
              histogramGraph.outGraphs[0].layers.size() == 1 &&
              histogramGraph.outGraphs[0].layers[0].geom == "histogram",
          "@GRAPH parses y-less histograms");

    Node discreteScaleGraph;
    discreteScaleGraph.type = NodeType::Script;
    discreteScaleGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = group, y = value)\n"
                                "  geom_col()\n"
                                "  scale_x_discrete(limits = [\"B\", \"A\"],\n"
                                "                     labels = [\"Bee\", \"Ay\"])\n"
                                "}\n";
    graph.setupHayScriptNode(discreteScaleGraph);
    check(discreteScaleGraph.outGraphs.size() == 1 &&
              discreteScaleGraph.outGraphs[0].error.isEmpty() &&
              discreteScaleGraph.outGraphs[0].xScale
                      .value(QStringLiteral("type")).toString() == "discrete" &&
              discreteScaleGraph.outGraphs[0].xScale
                      .value(QStringLiteral("limits")).toArray().size() == 2,
          "@GRAPH parses discrete x scales");

    Node colorScaleGraph;
    colorScaleGraph.type = NodeType::Script;
    colorScaleGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = group, y = value, color = series)\n"
                             "  geom_col()\n"
                             "  scale_color_discrete(limits = [\"Y\", \"X\"],\n"
                             "                      labels = [\"Why\", \"Ex\"])\n"
                             "}\n";
    graph.setupHayScriptNode(colorScaleGraph);
    check(colorScaleGraph.outGraphs.size() == 1 &&
              colorScaleGraph.outGraphs[0].error.isEmpty() &&
              colorScaleGraph.outGraphs[0].scales.value("color").toObject()
                      .value("type").toString() == "discrete" &&
              colorScaleGraph.outGraphs[0].scales.value("color").toObject()
                      .value("limits").toArray().size() == 2,
          "@GRAPH parses discrete color scales");

    Node yDiscreteGraph;
    yDiscreteGraph.type = NodeType::Script;
    yDiscreteGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = region, y = year, fill = value)\n"
                            "  geom_tile()\n"
                            "  scale_y_discrete(limits = [\"2021\", \"2020\"],\n"
                            "                   labels = [\"Y21\", \"Y20\"])\n"
                            "}\n";
    graph.setupHayScriptNode(yDiscreteGraph);
    check(yDiscreteGraph.outGraphs.size() == 1 &&
              yDiscreteGraph.outGraphs[0].error.isEmpty() &&
              yDiscreteGraph.outGraphs[0].yScale
                      .value("type").toString() == "discrete" &&
              yDiscreteGraph.outGraphs[0].yScale
                      .value("limits").toArray().size() == 2,
          "@GRAPH parses discrete y scales");

    Node stackHistogramGraph;
    stackHistogramGraph.type = NodeType::Script;
    stackHistogramGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = value, color = series)\n"
                                 "  geom_histogram(bins = 2)\n"
                                 "}\n";
    graph.setupHayScriptNode(stackHistogramGraph);

    Node fillHistogramGraph;
    fillHistogramGraph.type = NodeType::Script;
    fillHistogramGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = value, color = series)\n"
                                "  geom_histogram(bins = 2, position = \"fill\")\n"
                                "}\n";
    graph.setupHayScriptNode(fillHistogramGraph);

    Node dodgeHistogramGraph;
    dodgeHistogramGraph.type = NodeType::Script;
    dodgeHistogramGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = value, color = series)\n"
                                 "  geom_histogram(bins = 2, position = \"dodge\")\n"
                                 "}\n";
    graph.setupHayScriptNode(dodgeHistogramGraph);

    Node closedLeftGraph;
    closedLeftGraph.type = NodeType::Script;
    closedLeftGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x)\n"
                             "  geom_histogram(binwidth = 1, boundary = 0,\n"
                             "                 closed = \"left\")\n"
                             "}\n";
    graph.setupHayScriptNode(closedLeftGraph);

    Node closedRightGraph;
    closedRightGraph.type = NodeType::Script;
    closedRightGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x)\n"
                              "  geom_histogram(binwidth = 1, boundary = 0,\n"
                              "                 closed = \"right\")\n"
                              "}\n";
    graph.setupHayScriptNode(closedRightGraph);
    check(closedRightGraph.outGraphs.size() == 1 &&
              closedRightGraph.outGraphs[0].error.isEmpty() &&
              closedRightGraph.outGraphs[0].layers[0].params
                      .value("closed").toString() == "right",
          "@GRAPH parses closed histogram bins");

    Node badClosedGraph;
    badClosedGraph.type = NodeType::Script;
    badClosedGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x)\n"
                            "  geom_histogram(closed = \"bogus\")\n"
                            "}\n";
    graph.setupHayScriptNode(badClosedGraph);
    check(badClosedGraph.outGraphs.size() == 1 &&
              badClosedGraph.outGraphs[0].error.contains(
                  QStringLiteral("closed must be left or right")),
          "@GRAPH rejects unknown histogram closure");

    Node rectGraph;
    rectGraph.type = NodeType::Script;
    rectGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(xmin = xmin, xmax = xmax, ymin = ymin, ymax = ymax)\n"
                       "  geom_rect(fill = \"#4e79a7\", alpha = 0.25,\n"
                       "            color = \"#1f4e79\")\n"
                       "}\n";
    graph.setupHayScriptNode(rectGraph);
    check(rectGraph.outGraphs.size() == 1 &&
              rectGraph.outGraphs[0].error.isEmpty() &&
              rectGraph.outGraphs[0].layers[0].geom == "rect" &&
              rectGraph.outGraphs[0].aes.x.empty() &&
              rectGraph.outGraphs[0].aes.y.empty(),
          "@GRAPH parses annotation-only rectangles");

    Node segmentLabelGraph;
    segmentLabelGraph.type = NodeType::Script;
    segmentLabelGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x0, y = y0, xend = x1, yend = y1)\n"
                               "  geom_segment(linewidth = 2, label = \"Market\",\n"
                               "               label_pos = 0.5, label.size = 10)\n"
                               "}\n";
    graph.setupHayScriptNode(segmentLabelGraph);

    Node ablineLabelGraph;
    ablineLabelGraph.type = NodeType::Script;
    ablineLabelGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y)\n"
                              "  geom_point()\n"
                              "  geom_abline(slope = 1, intercept = 0,\n"
                              "              label = \"y = x\", label_x = 3)\n"
                              "}\n";
    graph.setupHayScriptNode(ablineLabelGraph);

    Node segmentArrowGraph;
    segmentArrowGraph.type = NodeType::Script;
    segmentArrowGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x0, y = y0, xend = x1, yend = y1)\n"
                               "  geom_segment(linewidth = 2, arrow = true,\n"
                               "               arrow.size = 12)\n"
                               "}\n";
    graph.setupHayScriptNode(segmentArrowGraph);

    Node curveGraph;
    curveGraph.type = NodeType::Script;
    curveGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x0, y = y0, xend = x1, yend = y1)\n"
                        "  geom_curve(curvature = 0.6, arrow = true,\n"
                        "             linewidth = 2)\n"
                        "}\n";
    graph.setupHayScriptNode(curveGraph);
    check(curveGraph.outGraphs.size() == 1 &&
              curveGraph.outGraphs[0].error.isEmpty() &&
              curveGraph.outGraphs[0].layers[0].geom == "curve",
          "@GRAPH parses curved arrows");

    Node binnedDateGraph;
    binnedDateGraph.type = NodeType::Script;
    binnedDateGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = date, y = value)\n"
                             "  geom_point(size = 6)\n"
                             "  scale_x_binned(bins = 3)\n"
                             "}\n";
    graph.setupHayScriptNode(binnedDateGraph);

    Node binnedDecimalGraph;
    binnedDecimalGraph.type = NodeType::Script;
    binnedDecimalGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y)\n"
                                "  geom_point(size = 6)\n"
                                "  scale_x_binned(bins = 3, date = true)\n"
                                "}\n";
    graph.setupHayScriptNode(binnedDecimalGraph);
    check(binnedDecimalGraph.outGraphs.size() == 1 &&
              binnedDecimalGraph.outGraphs[0].error.isEmpty() &&
              binnedDecimalGraph.outGraphs[0].xScale
                      .value("date").toBool(),
          "@GRAPH parses binned date scales");

    Node binnedDecimalBaseGraph;
    binnedDecimalBaseGraph.type = NodeType::Script;
    binnedDecimalBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                    "@GRAPH(fit) {\n"
                                    "  aes(x = x, y = y)\n"
                                    "  geom_point(size = 6)\n"
                                    "  scale_x_binned(bins = 3)\n"
                                    "}\n";
    graph.setupHayScriptNode(binnedDecimalBaseGraph);

    Node sqrtGraph;
    sqrtGraph.type = NodeType::Script;
    sqrtGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y)\n"
                       "  geom_point(size = 6)\n"
                       "  scale_y_sqrt()\n"
                       "}\n";
    graph.setupHayScriptNode(sqrtGraph);
    check(sqrtGraph.outGraphs.size() == 1 &&
              sqrtGraph.outGraphs[0].error.isEmpty() &&
              sqrtGraph.outGraphs[0].yScale
                      .value("trans").toString() == "sqrt",
          "@GRAPH parses sqrt scales");

    Node manualScalesGraph;
    manualScalesGraph.type = NodeType::Script;
    manualScalesGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x, y = y, color = group,\n"
                               "      shape = group, linetype = group,\n"
                               "      size = weight)\n"
                               "  geom_line()\n"
                               "  geom_point()\n"
                               "  scale_color_manual(values = [\"#4e79a7\", \"#e15759\"])\n"
                               "  scale_shape_manual(values = [16, 17])\n"
                               "  scale_linetype_manual(values = [\"solid\", \"dashed\"])\n"
                               "  scale_size_area(max_size = 9)\n"
                               "}\n";
    graph.setupHayScriptNode(manualScalesGraph);
    check(manualScalesGraph.outGraphs.size() == 1 &&
              manualScalesGraph.outGraphs[0].error.isEmpty() &&
              manualScalesGraph.outGraphs[0].scales.value("shape")
                      .toObject().value("type").toString() == "manual" &&
              manualScalesGraph.outGraphs[0].scales.value("shape")
                      .toObject().value("values").toArray().size() == 2 &&
              manualScalesGraph.outGraphs[0].scales.value("linetype")
                      .toObject().value("type").toString() == "manual" &&
              manualScalesGraph.outGraphs[0].scales.value("size")
                      .toObject().value("type").toString() == "area" &&
              manualScalesGraph.outGraphs[0].scales.value("size")
                      .toObject().value("max_size").toDouble() == 9.0,
          "@GRAPH parses manual shape/linetype and size-area scales");

    Node scaleExtensionBreaksGraph;
    scaleExtensionBreaksGraph.type = NodeType::Script;
    scaleExtensionBreaksGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                       "@GRAPH(fit) {\n"
                                       "  aes(x = x, y = y)\n"
                                       "  geom_point()\n"
                                       "  scale_y_continuous(extension = \"percent\",\n"
                                       "                     limits = [0, 1])\n"
                                       "}\n";
    graph.setupHayScriptNode(scaleExtensionBreaksGraph);
    check(scaleExtensionBreaksGraph.outGraphs.size() == 1 &&
              scaleExtensionBreaksGraph.outGraphs[0].error.isEmpty() &&
              scaleExtensionBreaksGraph.outGraphs[0].yScale
                      .value("extension").toString() == "percent",
          "@GRAPH parses extension scale breaks");

    Node statPipelineGraph;
    statPipelineGraph.type = NodeType::Script;
    statPipelineGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x, y = y, color = group)\n"
                               "  geom_point()\n"
                               "  stat_trend(geom = \"line\",\n"
                               "             aes(y = after_stat(trend)))\n"
                               "}\n";
    graph.setupHayScriptNode(statPipelineGraph);
    check(statPipelineGraph.outGraphs.size() == 1 &&
              statPipelineGraph.outGraphs[0].error.isEmpty() &&
              statPipelineGraph.outGraphs[0].layers.size() == 2 &&
              statPipelineGraph.outGraphs[0].layers[1].geom == "line" &&
              statPipelineGraph.outGraphs[0].layers[1].params
                      .value("stat").toString() == "trend" &&
              statPipelineGraph.outGraphs[0].layers[1].aes.y ==
                  "__after_stat__trend",
          "@GRAPH wires extension stats into after_stat");

    Node statPipelineBaseGraph;
    statPipelineBaseGraph.type = NodeType::Script;
    statPipelineBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                   "@GRAPH(fit) {\n"
                                   "  aes(x = x, y = y, color = group)\n"
                                   "  geom_point()\n"
                                   "  geom_line()\n"
                                   "}\n";
    graph.setupHayScriptNode(statPipelineBaseGraph);

    Node discreteScaleExtensionGraph;
    discreteScaleExtensionGraph.type = NodeType::Script;
    discreteScaleExtensionGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                         "@GRAPH(fit) {\n"
                                         "  aes(x = x, y = y, color = group)\n"
                                         "  geom_point()\n"
                                         "  scale_color_brewer(palette = \"ocean\",\n"
                                         "                     extension = \"ocean_order\")\n"
                                         "}\n";
    graph.setupHayScriptNode(discreteScaleExtensionGraph);
    check(discreteScaleExtensionGraph.outGraphs.size() == 1 &&
              discreteScaleExtensionGraph.outGraphs[0].error.isEmpty() &&
              discreteScaleExtensionGraph.outGraphs[0].scales.value("color")
                      .toObject().value("extension").toString() ==
                  "ocean_order",
          "@GRAPH parses discrete scale extensions");

    Node discreteScaleBaseGraph;
    discreteScaleBaseGraph.type = NodeType::Script;
    discreteScaleBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                    "@GRAPH(fit) {\n"
                                    "  aes(x = x, y = y, color = group)\n"
                                    "  geom_point()\n"
                                    "}\n";
    graph.setupHayScriptNode(discreteScaleBaseGraph);

    Node identityScalesGraph;
    identityScalesGraph.type = NodeType::Script;
    identityScalesGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x, y = y, size = size,\n"
                                 "      alpha = alpha, linewidth = linewidth)\n"
                                 "  geom_line()\n"
                                 "  geom_point()\n"
                                 "  scale_size_identity()\n"
                                 "  scale_alpha_identity()\n"
                                 "  scale_linewidth_identity()\n"
                                 "}\n";
    graph.setupHayScriptNode(identityScalesGraph);
    check(identityScalesGraph.outGraphs.size() == 1 &&
              identityScalesGraph.outGraphs[0].error.isEmpty() &&
              identityScalesGraph.outGraphs[0].scales.value("size")
                      .toObject().value("type").toString() == "identity" &&
              identityScalesGraph.outGraphs[0].scales.value("alpha")
                      .toObject().value("type").toString() == "identity" &&
              identityScalesGraph.outGraphs[0].scales.value("linewidth")
                      .toObject().value("type").toString() == "identity",
          "@GRAPH parses size/alpha/linewidth identity scales");

    Node scaleGuideGraph;
    scaleGuideGraph.type = NodeType::Script;
    scaleGuideGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, color = region)\n"
                             "  geom_point()\n"
                             "  scale_color_discrete(guide = \"none\")\n"
                             "  scale_x_continuous(guide = \"none\")\n"
                             "}\n";
    graph.setupHayScriptNode(scaleGuideGraph);
    check(scaleGuideGraph.outGraphs.size() == 1 &&
              scaleGuideGraph.outGraphs[0].error.isEmpty() &&
              scaleGuideGraph.outGraphs[0].scales.value("color")
                      .toObject().value("guide").toString() == "none" &&
              scaleGuideGraph.outGraphs[0].xScale.value("guide")
                      .toString() == "none",
          "@GRAPH parses guide per scale");

    Node scaleGuideBaseGraph;
    scaleGuideBaseGraph.type = NodeType::Script;
    scaleGuideBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x, y = y, color = region)\n"
                                 "  geom_point()\n"
                                 "}\n";
    graph.setupHayScriptNode(scaleGuideBaseGraph);

    Node extensionScalesGraph;
    extensionScalesGraph.type = NodeType::Script;
    extensionScalesGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                  "@GRAPH(fit) {\n"
                                  "  aes(x = x, y = y, color = group)\n"
                                  "  geom_point()\n"
                                  "  scale_x_continuous(trans = \"asinh\")\n"
                                  "  scale_color_brewer(palette = \"ocean\")\n"
                                  "}\n";
    graph.setupHayScriptNode(extensionScalesGraph);
    check(extensionScalesGraph.outGraphs.size() == 1 &&
              extensionScalesGraph.outGraphs[0].error.isEmpty() &&
              extensionScalesGraph.outGraphs[0].xScale.value("trans")
                      .toString() == "asinh" &&
              extensionScalesGraph.outGraphs[0].scales.value("color")
                      .toObject().value("palette").toString() == "ocean",
          "@GRAPH parses extension transform and palette names");

    Node semanticsGraph;
    semanticsGraph.type = NodeType::Script;
    semanticsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, color = color)\n"
                            "  geom_point()\n"
                            "  scale_x_continuous(limits = [2, 5],\n"
                            "                     oob = \"squish\",\n"
                            "                     expand = c(0.1, 1))\n"
                            "  scale_color_identity()\n"
                            "}\n";
    graph.setupHayScriptNode(semanticsGraph);
    check(semanticsGraph.outGraphs.size() == 1 &&
              semanticsGraph.outGraphs[0].error.isEmpty() &&
              semanticsGraph.outGraphs[0].xScale.value("oob")
                      .toString() == "squish" &&
              semanticsGraph.outGraphs[0].xScale.value("expand")
                      .toArray().size() == 2 &&
              semanticsGraph.outGraphs[0].scales.value("color").toObject()
                      .value("type").toString() == "identity",
          "@GRAPH parses oob, expand and identity scales");

    Node limitsGraph;
    limitsGraph.type = NodeType::Script;
    limitsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_point()\n"
                         "  xlim(0, 10)\n"
                         "  ylim([2, 8])\n"
                         "}\n";
    graph.setupHayScriptNode(limitsGraph);
    const QJsonArray xLimits =
        limitsGraph.outGraphs.empty() ? QJsonArray()
            : limitsGraph.outGraphs[0].xScale.value("limits").toArray();
    const QJsonArray yLimits =
        limitsGraph.outGraphs.empty() ? QJsonArray()
            : limitsGraph.outGraphs[0].yScale.value("limits").toArray();
    check(limitsGraph.outGraphs.size() == 1 &&
              limitsGraph.outGraphs[0].error.isEmpty() &&
              xLimits.size() == 2 && xLimits.at(0).toDouble() == 0.0 &&
              xLimits.at(1).toDouble() == 10.0 &&
              yLimits.size() == 2 && yLimits.at(0).toDouble() == 2.0 &&
              yLimits.at(1).toDouble() == 8.0,
          "@GRAPH parses xlim() and ylim() limits");

    Node coordTransGraph;
    coordTransGraph.type = NodeType::Script;
    coordTransGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  geom_point()\n"
                             "  coord_trans(x = \"log10\", y = \"sqrt\")\n"
                             "}\n";
    graph.setupHayScriptNode(coordTransGraph);
    check(coordTransGraph.outGraphs.size() == 1 &&
              coordTransGraph.outGraphs[0].error.isEmpty() &&
              coordTransGraph.outGraphs[0].labs
                      .value("coordTransX").toString() == "log10" &&
              coordTransGraph.outGraphs[0].labs
                      .value("coordTransY").toString() == "sqrt",
          "@GRAPH parses coord_trans");

    Node moreTransformsGraph;
    moreTransformsGraph.type = NodeType::Script;
    moreTransformsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x, y = y)\n"
                                 "  geom_point()\n"
                                 "  scale_x_log2()\n"
                                 "  scale_y_ln()\n"
                                 "}\n";
    graph.setupHayScriptNode(moreTransformsGraph);
    check(moreTransformsGraph.outGraphs.size() == 1 &&
              moreTransformsGraph.outGraphs[0].error.isEmpty() &&
              moreTransformsGraph.outGraphs[0].xScale
                      .value("trans").toString() == "log2" &&
              moreTransformsGraph.outGraphs[0].yScale
                      .value("trans").toString() == "ln",
          "@GRAPH parses log2 and natural-log scales");

    Node timeScalesGraph;
    timeScalesGraph.type = NodeType::Script;
    timeScalesGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = t, y = d)\n"
                             "  geom_line()\n"
                             "  scale_x_time()\n"
                             "  scale_y_datetime(timezone = \"America/Sao_Paulo\")\n"
                             "}\n";
    graph.setupHayScriptNode(timeScalesGraph);
    check(timeScalesGraph.outGraphs.size() == 1 &&
              timeScalesGraph.outGraphs[0].error.isEmpty() &&
              timeScalesGraph.outGraphs[0].xScale.value("time").toBool() &&
              timeScalesGraph.outGraphs[0].yScale.value("date").toBool() &&
              timeScalesGraph.outGraphs[0].yScale.value("timezone")
                      .toString() == "America/Sao_Paulo",
          "@GRAPH parses time and datetime scales");

    Node binnedGraph;
    binnedGraph.type = NodeType::Script;
    binnedGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_point(size = 6)\n"
                         "  scale_x_binned(bins = 4)\n"
                         "}\n";
    graph.setupHayScriptNode(binnedGraph);
    check(binnedGraph.outGraphs.size() == 1 &&
              binnedGraph.outGraphs[0].error.isEmpty() &&
              binnedGraph.outGraphs[0].xScale
                      .value("type").toString() == "binned",
          "@GRAPH parses binned x scales");

    Node density2dBaseGraph;
    density2dBaseGraph.type = NodeType::Script;
    density2dBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y)\n"
                                "  geom_point(size = 6)\n"
                                "}\n";
    graph.setupHayScriptNode(density2dBaseGraph);

    Node spokeGraph;
    spokeGraph.type = NodeType::Script;
    spokeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y, angle = angle, radius = radius)\n"
                        "  geom_spoke(linewidth = 2, arrow = true)\n"
                        "}\n";
    graph.setupHayScriptNode(spokeGraph);
    check(spokeGraph.outGraphs.size() == 1 &&
              spokeGraph.outGraphs[0].error.isEmpty() &&
              spokeGraph.outGraphs[0].aes.angle == "angle" &&
              spokeGraph.outGraphs[0].aes.radius == "radius",
          "@GRAPH parses spokes");

    Node spokeBaseGraph;
    spokeBaseGraph.type = NodeType::Script;
    spokeBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point(size = 6)\n"
                            "}\n";
    graph.setupHayScriptNode(spokeBaseGraph);

    Node filledBaseGraph;
    filledBaseGraph.type = NodeType::Script;
    filledBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  geom_point(size = 6)\n"
                             "}\n";
    graph.setupHayScriptNode(filledBaseGraph);

    Node filledGraph;
    filledGraph.type = NodeType::Script;
    filledGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_density_2d_filled(bins = 24, levels = 4)\n"
                         "}\n";
    graph.setupHayScriptNode(filledGraph);
    check(filledGraph.outGraphs.size() == 1 &&
              filledGraph.outGraphs[0].error.isEmpty() &&
              filledGraph.outGraphs[0].layers[0].geom == "density_2d_filled",
          "@GRAPH parses filled density contours");

    Node density2dGraph;
    density2dGraph.type = NodeType::Script;
    density2dGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_density_2d(bins = 30, levels = 4)\n"
                            "}\n";
    graph.setupHayScriptNode(density2dGraph);
    check(density2dGraph.outGraphs.size() == 1 &&
              density2dGraph.outGraphs[0].error.isEmpty() &&
              density2dGraph.outGraphs[0].layers[0].geom == "density_2d",
          "@GRAPH parses 2D density contours");

    Node lineWidthGraph;
    lineWidthGraph.type = NodeType::Script;
    lineWidthGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = value, color = group, linewidth = score)\n"
                            "  geom_ecdf(linewidth = 2)\n"
                            "  scale_linewidth_continuous(range = [1, 4])\n"
                            "}\n";
    graph.setupHayScriptNode(lineWidthGraph);
    check(lineWidthGraph.outGraphs.size() == 1 &&
              lineWidthGraph.outGraphs[0].error.isEmpty() &&
              lineWidthGraph.outGraphs[0].aes.linewidth == "score" &&
              lineWidthGraph.outGraphs[0].scales.value("linewidth").toObject()
                      .value("range").toArray().size() == 2,
          "@GRAPH parses linewidth mappings");

    Node lineTypeGraph;
    lineTypeGraph.type = NodeType::Script;
    lineTypeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = value, color = group, linetype = group)\n"
                           "  geom_ecdf(linewidth = 2)\n"
                           "  scale_linetype_discrete(labels = [\"Alpha\", \"Beta\"])\n"
                           "}\n";
    graph.setupHayScriptNode(lineTypeGraph);
    check(lineTypeGraph.outGraphs.size() == 1 &&
              lineTypeGraph.outGraphs[0].error.isEmpty() &&
              lineTypeGraph.outGraphs[0].aes.linetype == "group" &&
              lineTypeGraph.outGraphs[0].scales.value("linetype").toObject()
                      .value("labels").toArray().size() == 2,
          "@GRAPH parses linetype mappings");

    Node ecdfGraph;
    ecdfGraph.type = NodeType::Script;
    ecdfGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = value, color = group)\n"
                       "  geom_ecdf(linewidth = 2)\n"
                       "}\n";
    graph.setupHayScriptNode(ecdfGraph);
    check(ecdfGraph.outGraphs.size() == 1 &&
              ecdfGraph.outGraphs[0].error.isEmpty() &&
              ecdfGraph.outGraphs[0].layers[0].geom == "ecdf",
          "@GRAPH parses y-less ECDFs");

    Node ecdfMonoGraph;
    ecdfMonoGraph.type = NodeType::Script;
    ecdfMonoGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = value)\n"
                           "  geom_ecdf(linewidth = 2)\n"
                           "}\n";
    graph.setupHayScriptNode(ecdfMonoGraph);

    Node densityGraph;
    densityGraph.type = NodeType::Script;
    densityGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = wage)\n"
                          "  geom_density()\n"
                          "}\n";
    graph.setupHayScriptNode(densityGraph);
    check(densityGraph.outGraphs.size() == 1 &&
              densityGraph.outGraphs[0].error.isEmpty() &&
              densityGraph.outGraphs[0].layers.size() == 1 &&
              densityGraph.outGraphs[0].layers[0].geom == "density",
          "@GRAPH parses y-less densities");

    Node countBarGraph;
    countBarGraph.type = NodeType::Script;
    countBarGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = group)\n"
                           "  geom_bar(stat = \"count\", fill = \"#4e79a7\")\n"
                           "  geom_text(stat = \"count\", size = 9)\n"
                           "}\n";
    graph.setupHayScriptNode(countBarGraph);
    check(countBarGraph.outGraphs.size() == 1 &&
              countBarGraph.outGraphs[0].error.isEmpty() &&
              countBarGraph.outGraphs[0].layers[0].geom == "bar" &&
              countBarGraph.outGraphs[0].layers[0].params
                      .value("stat").toString() == "count" &&
              countBarGraph.outGraphs[0].layers.size() == 2,
          "@GRAPH parses count bars and labels without y");

    Node jitterGraph;
    jitterGraph.type = NodeType::Script;
    jitterGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_jitter(size = 6, width = 0.4, height = 0.4)\n"
                         "}\n";
    graph.setupHayScriptNode(jitterGraph);
    check(jitterGraph.outGraphs.size() == 1 &&
              jitterGraph.outGraphs[0].error.isEmpty() &&
              jitterGraph.outGraphs[0].layers[0].geom == "jitter" &&
              jitterGraph.outGraphs[0].layers[0].params
                      .value("width").toDouble() == 0.4,
          "@GRAPH parses jittered points");

    Node rugGraph;
    rugGraph.type = NodeType::Script;
    rugGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                      "@GRAPH(fit) {\n"
                      "  aes(x = x, y = y)\n"
                      "  geom_point(size = 6)\n"
                      "  geom_rug(sides = \"bl\", alpha = 0.4)\n"
                      "}\n";
    graph.setupHayScriptNode(rugGraph);
    check(rugGraph.outGraphs.size() == 1 &&
              rugGraph.outGraphs[0].error.isEmpty() &&
              rugGraph.outGraphs[0].layers[1].geom == "rug",
          "@GRAPH parses marginal rugs");

    Node hbarGraph;
    hbarGraph.type = NodeType::Script;
    hbarGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y, xmin = lo, xmax = hi)\n"
                       "  geom_errorbarh(height = 0.25, linetype = \"dashed\")\n"
                       "}\n";
    graph.setupHayScriptNode(hbarGraph);
    check(hbarGraph.outGraphs.size() == 1 &&
              hbarGraph.outGraphs[0].error.isEmpty() &&
              hbarGraph.outGraphs[0].layers[0].geom == "errorbarh",
          "@GRAPH parses horizontal error bars");

    Node crossbarGraph;
    crossbarGraph.type = NodeType::Script;
    crossbarGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y, ymin = lo, ymax = hi)\n"
                           "  geom_crossbar(width = 0.5)\n"
                           "}\n";
    graph.setupHayScriptNode(crossbarGraph);
    check(crossbarGraph.outGraphs.size() == 1 &&
              crossbarGraph.outGraphs[0].error.isEmpty() &&
              crossbarGraph.outGraphs[0].layers[0].geom == "crossbar",
          "@GRAPH parses geom_crossbar");

    Node dotplotGraph;
    dotplotGraph.type = NodeType::Script;
    dotplotGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x)\n"
                          "  geom_dotplot(bins = 8, size = 6)\n"
                          "}\n";
    graph.setupHayScriptNode(dotplotGraph);
    check(dotplotGraph.outGraphs.size() == 1 &&
              dotplotGraph.outGraphs[0].error.isEmpty() &&
              dotplotGraph.outGraphs[0].layers[0].geom == "dotplot",
          "@GRAPH parses geom_dotplot without y");

    Node ellipseGraph;
    ellipseGraph.type = NodeType::Script;
    ellipseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = value, y = score, color = group)\n"
                          "  geom_point()\n"
                          "  stat_ellipse(level = 0.9)\n"
                          "}\n";
    graph.setupHayScriptNode(ellipseGraph);
    check(ellipseGraph.outGraphs.size() == 1 &&
              ellipseGraph.outGraphs[0].error.isEmpty() &&
              ellipseGraph.outGraphs[0].layers.size() == 2 &&
              ellipseGraph.outGraphs[0].layers[1].geom == "ellipse",
          "@GRAPH parses stat_ellipse");

    Node pointrangeGraph;
    pointrangeGraph.type = NodeType::Script;
    pointrangeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, ymin = lo, ymax = hi)\n"
                             "  geom_pointrange(color = \"#4e79a7\", size = 4)\n"
                             "}\n";
    graph.setupHayScriptNode(pointrangeGraph);
    check(pointrangeGraph.outGraphs.size() == 1 &&
              pointrangeGraph.outGraphs[0].error.isEmpty() &&
              pointrangeGraph.outGraphs[0].layers[0].geom == "pointrange",
          "@GRAPH parses point and line ranges");

    Node linerangeGraph;
    linerangeGraph.type = NodeType::Script;
    linerangeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, ymin = lo, ymax = hi)\n"
                            "  geom_linerange(color = \"#4e79a7\")\n"
                            "}\n";
    graph.setupHayScriptNode(linerangeGraph);

    Node loessGraph;
    loessGraph.type = NodeType::Script;
    loessGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y)\n"
                        "  geom_smooth(method = \"loess\", span = 0.6, se = true)\n"
                        "}\n";
    graph.setupHayScriptNode(loessGraph);
    check(loessGraph.outGraphs.size() == 1 &&
              loessGraph.outGraphs[0].error.isEmpty() &&
              loessGraph.outGraphs[0].layers[0].params
                      .value("method").toString() == "loess" &&
              loessGraph.outGraphs[0].layers[0].params
                      .value("span").toDouble() == 0.6,
          "@GRAPH parses loess smooths");

    Node olsSmoothGraph;
    olsSmoothGraph.type = NodeType::Script;
    olsSmoothGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_smooth(method = \"ols\", se = true)\n"
                            "}\n";
    graph.setupHayScriptNode(olsSmoothGraph);

    Node shapeGraph;
    shapeGraph.type = NodeType::Script;
    shapeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y)\n"
                        "  geom_point(size = 6, shape = \"diamond\")\n"
                        "}\n";
    graph.setupHayScriptNode(shapeGraph);
    check(shapeGraph.outGraphs.size() == 1 &&
              shapeGraph.outGraphs[0].error.isEmpty() &&
              shapeGraph.outGraphs[0].layers[0].params
                      .value("shape").toString() == "diamond",
          "@GRAPH parses point shapes");

    Node circleGraph;
    circleGraph.type = NodeType::Script;
    circleGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_point(size = 6)\n"
                         "}\n";
    graph.setupHayScriptNode(circleGraph);

    Node ablineGraph;
    ablineGraph.type = NodeType::Script;
    ablineGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_point()\n"
                         "  geom_abline(slope = 1, intercept = 0,\n"
                         "              linetype = \"dashed\", color = \"#e15759\")\n"
                         "}\n";
    graph.setupHayScriptNode(ablineGraph);
    check(ablineGraph.outGraphs.size() == 1 &&
              ablineGraph.outGraphs[0].error.isEmpty() &&
              ablineGraph.outGraphs[0].layers[1].geom == "abline",
          "@GRAPH parses geom_abline");

    Node thresholdLineGraph;
    thresholdLineGraph.type = NodeType::Script;
    thresholdLineGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y)\n"
                                "  geom_line(threshold = 3, color.above = \"#e15759\",\n"
                                "            color.below = \"#0072B2\")\n"
                                "  theme_minimal()\n"
                                "  theme(line.threshold = 3,\n"
                                "        line.below = element_line(color = \"#00ff00\"),\n"
                                "        line.above = \"#ff00ff\")\n"
                                "}\n";
    graph.setupHayScriptNode(thresholdLineGraph);
    check(thresholdLineGraph.outGraphs.size() == 1 &&
              thresholdLineGraph.outGraphs[0].error.isEmpty() &&
              thresholdLineGraph.outGraphs[0].layers[0].params
                      .value("threshold").toDouble() == 3.0 &&
              thresholdLineGraph.outGraphs[0].layers[0].params
                      .value("color").toString() == "#e15759" &&
              thresholdLineGraph.outGraphs[0].layers[0].params
                      .value("color.below").toString() == "#0072B2" &&
              thresholdLineGraph.outGraphs[0].labs
                      .value("line.threshold").toDouble() == 3.0 &&
              thresholdLineGraph.outGraphs[0].labs
                      .value("line.below").toObject()
                      .value("color").toString() == "#00ff00" &&
              thresholdLineGraph.outGraphs[0].labs
                      .value("line.above").toString() == "#ff00ff",
          "@GRAPH parses threshold line colors (layer and theme)");

    Node constLineGraph;
    constLineGraph.type = NodeType::Script;
    constLineGraph.script = "const ts = 8.3\n"
                            "const cut = ts + 0.2\n"
                            "const below = \"#0072B2\"\n"
                            "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_line(threshold = $ts, color.above = \"#59a14f\",\n"
                            "            color.below = $below)\n"
                            "  geom_hline(yintercept = $cut, linetype = \"dashed\")\n"
                            "  labs(x = ts, y = urate)\n"
                            "}\n";
    graph.setupHayScriptNode(constLineGraph);
    check(constLineGraph.outGraphs.size() == 1 &&
              constLineGraph.outGraphs[0].error.isEmpty() &&
              constLineGraph.outGraphs[0].layers.size() == 2 &&
              std::abs(constLineGraph.outGraphs[0].layers[0].params
                      .value("threshold").toDouble() - 8.3) < 1e-9 &&
              constLineGraph.outGraphs[0].layers[0].params
                      .value("color").toString() == "#59a14f" &&
              constLineGraph.outGraphs[0].layers[0].params
                      .value("color.below").toString() == "#0072B2" &&
              std::abs(constLineGraph.outGraphs[0].layers[1].params
                      .value("yintercept").toDouble() - 8.5) < 1e-9 &&
              constLineGraph.outGraphs[0].labs.value("x").toString() ==
                  QLatin1String("ts"),
          "@GRAPH resolves $const script values without touching bare names");

    Node stringConstGraph;
    stringConstGraph.type = NodeType::Script;
    stringConstGraph.script = "const benchmark = \"SPY\"\n"
                              "const ticker = \"BTC-USD\"\n"
                              "const title = ticker + \" rolling beta vs \" + benchmark\n"
                              "const implicit = ticker \" vs \" benchmark\n"
                              "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y)\n"
                              "  geom_line()\n"
                              "  labs(title = $title, subtitle = $implicit)\n"
                              "}\n";
    graph.setupHayScriptNode(stringConstGraph);
    check(stringConstGraph.outGraphs.size() == 1 &&
              stringConstGraph.outGraphs[0].error.isEmpty() &&
              stringConstGraph.outGraphs[0].labs.value("title").toString() ==
                  QStringLiteral("BTC-USD rolling beta vs SPY") &&
              stringConstGraph.outGraphs[0].labs.value("subtitle").toString() ==
                  QStringLiteral("BTC-USD vs SPY"),
          "@GRAPH resolves $const text concatenation in graph labels");

    Node dataFrameViewsGraph;
    dataFrameViewsGraph.type = NodeType::Script;
    dataFrameViewsGraph.script =
        "const label = \"Returns\"\n"
        "@OUT[df,1,DataFrame] = 1\n"
        "@DATAFRAME(df)\n"
        "@DATAFRAME(df, title = $label, view = \"chart\", limit = 250)\n"
        "@DATAFRAME(1) {\n"
        "  title = \"Returns table\"\n"
        "  view = \"table\"\n"
        "  limit = 100\n"
        "}\n";
    graph.setupHayScriptNode(dataFrameViewsGraph);
    const std::string dataFrameProgram = graph.scriptProgram(dataFrameViewsGraph);
    check(dataFrameViewsGraph.dataFrameError.isEmpty() &&
              dataFrameViewsGraph.dataFrameViews.size() == 3 &&
              dataFrameViewsGraph.dataFrameViews[0].port == 0 &&
              dataFrameViewsGraph.dataFrameViews[0].title.isEmpty() &&
              !dataFrameViewsGraph.dataFrameViews[0].chart &&
              dataFrameViewsGraph.dataFrameViews[0].limit == 5000 &&
              dataFrameViewsGraph.dataFrameViews[1].title ==
                  QStringLiteral("Returns") &&
              dataFrameViewsGraph.dataFrameViews[1].chart &&
              dataFrameViewsGraph.dataFrameViews[1].limit == 250 &&
              dataFrameViewsGraph.dataFrameViews[2].title ==
                  QStringLiteral("Returns table") &&
              !dataFrameViewsGraph.dataFrameViews[2].chart &&
              dataFrameViewsGraph.dataFrameViews[2].limit == 100,
          "@DATAFRAME exposes table/chart views with title and row limit");
    check(dataFrameProgram.find("@DATAFRAME") == std::string::npos &&
              dataFrameProgram.find("Returns table") == std::string::npos,
          "@DATAFRAME metadata is stripped before Hayashi runs");

    Node badDataFrameView;
    badDataFrameView.type = NodeType::Script;
    badDataFrameView.script =
        "@OUT[count,1,Number] = 1\n"
        "@DATAFRAME(count)\n";
    graph.setupHayScriptNode(badDataFrameView);
    check(badDataFrameView.dataFrameError.contains(QStringLiteral("DataFrame")),
          "@DATAFRAME rejects non-DataFrame outputs");

    Node textViewsGraph;
    textViewsGraph.type = NodeType::Script;
    textViewsGraph.script =
        "const heading = \"OLS summary\"\n"
        "@OUT[fit,1,Model] = 1\n"
        "@OUT[summary,2,Text] = 2\n"
        "@TEXT(summary)\n"
        "@TEXT(summary, title = $heading, wrap = true)\n"
        "@TEXT(2) {\n"
        "  title = \"Block summary\"\n"
        "  wrap = false\n"
        "}\n";
    graph.setupHayScriptNode(textViewsGraph);
    const std::string textProgram = graph.scriptProgram(textViewsGraph);
    check(textViewsGraph.textError.isEmpty() &&
              textViewsGraph.textViews.size() == 3 &&
              textViewsGraph.textViews[0].port == 1 &&
              textViewsGraph.textViews[0].title.isEmpty() &&
              !textViewsGraph.textViews[0].wrap &&
              textViewsGraph.textViews[1].title ==
                  QStringLiteral("OLS summary") &&
              textViewsGraph.textViews[1].wrap &&
              textViewsGraph.textViews[2].title ==
                  QStringLiteral("Block summary") &&
              !textViewsGraph.textViews[2].wrap,
          "@TEXT exposes Text outputs with title and wrap options");
    check(textProgram.find("@TEXT") == std::string::npos &&
              textProgram.find("Block summary") == std::string::npos,
          "@TEXT metadata is stripped before Hayashi runs");

    Node badTextView;
    badTextView.type = NodeType::Script;
    badTextView.script =
        "@OUT[fit,1,Model] = 1\n"
        "@TEXT(fit)\n";
    graph.setupHayScriptNode(badTextView);
    check(badTextView.textError.contains(QStringLiteral("Text")),
          "@TEXT rejects non-Text outputs");

    Node stackedDensityGraph;
    stackedDensityGraph.type = NodeType::Script;
    stackedDensityGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = value, color = group)\n"
                                 "  geom_density(position = \"stack\")\n"
                                 "}\n";
    graph.setupHayScriptNode(stackedDensityGraph);
    check(stackedDensityGraph.outGraphs.size() == 1 &&
              stackedDensityGraph.outGraphs[0].error.isEmpty() &&
              stackedDensityGraph.outGraphs[0].layers[0].params
                      .value("position").toString() == "stack",
          "@GRAPH parses stacked densities");

    Node filledDensityGraph;
    filledDensityGraph.type = NodeType::Script;
    filledDensityGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = value, color = group)\n"
                                "  geom_density(position = \"fill\")\n"
                                "}\n";
    graph.setupHayScriptNode(filledDensityGraph);

    Node labelStyledGraph;
    labelStyledGraph.type = NodeType::Script;
    labelStyledGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y, label = lab)\n"
                              "  geom_label(fill = \"#fff3bf\", color = \"#7a4f01\",\n"
                              "             label.padding = 8, label.radius = 6)\n"
                              "}\n";
    graph.setupHayScriptNode(labelStyledGraph);

    Node tagGraph;
    tagGraph.type = NodeType::Script;
    tagGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                      "@GRAPH(fit) {\n"
                      "  aes(x = x, y = y)\n"
                      "  geom_point(size = 6)\n"
                      "  labs(tag = \"A\", title = \"Tagged panel\")\n"
                      "}\n";
    graph.setupHayScriptNode(tagGraph);
    check(tagGraph.outGraphs.size() == 1 &&
              tagGraph.outGraphs[0].error.isEmpty() &&
              tagGraph.outGraphs[0].labs.value("tag").toString() == "A",
          "@GRAPH parses panel tags");

    Node tagBaseGraph;
    tagBaseGraph.type = NodeType::Script;
    tagBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x, y = y)\n"
                          "  geom_point(size = 6)\n"
                          "  labs(title = \"Tagged panel\")\n"
                          "}\n";
    graph.setupHayScriptNode(tagBaseGraph);

    Node labelTextGraph;
    labelTextGraph.type = NodeType::Script;
    labelTextGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, label = lab)\n"
                            "  geom_text(size = 10)\n"
                            "}\n";
    graph.setupHayScriptNode(labelTextGraph);

    Node labelPlacementGraph;
    labelPlacementGraph.type = NodeType::Script;
    labelPlacementGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x, y = y, label = lab)\n"
                                 "  geom_text(size = 10, nudge_x = 10,\n"
                                 "            nudge_y = -12, angle = -20,\n"
                                 "            hjust = \"center\", vjust = \"middle\")\n"
                                 "}\n";
    graph.setupHayScriptNode(labelPlacementGraph);
    check(labelPlacementGraph.outGraphs.size() == 1 &&
              labelPlacementGraph.outGraphs[0].error.isEmpty() &&
              labelPlacementGraph.outGraphs[0].layers[0].params
                      .value("angle").toDouble() == -20.0,
          "@GRAPH parses label placement options");

    Node boxCoefGraph;
    boxCoefGraph.type = NodeType::Script;
    boxCoefGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = group, y = value)\n"
                          "  geom_boxplot(coef = 0.5, outlier.color = \"#e15759\")\n"
                          "}\n";
    graph.setupHayScriptNode(boxCoefGraph);

    Node stepVhGraph;
    stepVhGraph.type = NodeType::Script;
    stepVhGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_step(direction = \"vh\")\n"
                         "}\n";
    graph.setupHayScriptNode(stepVhGraph);

    Node violinAdjustGraph;
    violinAdjustGraph.type = NodeType::Script;
    violinAdjustGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = group, y = value)\n"
                               "  geom_violin(adjust = 2)\n"
                               "}\n";
    graph.setupHayScriptNode(violinAdjustGraph);

    Node labelGraph;
    labelGraph.type = NodeType::Script;
    labelGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y, label = lab)\n"
                        "  geom_label()\n"
                        "}\n";
    graph.setupHayScriptNode(labelGraph);
    check(labelGraph.outGraphs.size() == 1 &&
              labelGraph.outGraphs[0].error.isEmpty() &&
              labelGraph.outGraphs[0].layers[0].geom == "label",
          "@GRAPH parses geom_label");

    Node layerMixGraph;
    layerMixGraph.type = NodeType::Script;
    layerMixGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y)\n"
                           "  geom_point(aes(color = a))\n"
                           "  geom_line(aes(color = b))\n"
                           "  geom_text(aes(label = a))\n"
                           "}\n";
    graph.setupHayScriptNode(layerMixGraph);
    check(layerMixGraph.outGraphs.size() == 1 &&
              layerMixGraph.outGraphs[0].error.isEmpty() &&
              layerMixGraph.outGraphs[0].layers.size() == 3,
          "@GRAPH parses per-layer color and label overrides");

    Node dateGraph;
    dateGraph.type = NodeType::Script;
    dateGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = date, y = value)\n"
                       "  geom_line()\n"
                       "  scale_x_date(title = \"Date\")\n"
                       "}\n";
    graph.setupHayScriptNode(dateGraph);
    check(dateGraph.outGraphs.size() == 1 &&
              dateGraph.outGraphs[0].error.isEmpty() &&
              dateGraph.outGraphs[0].xScale.value("type").toString() == "date",
          "@GRAPH parses date axes");

    Node dateBreaksGraph;
    dateBreaksGraph.type = NodeType::Script;
    dateBreaksGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = date, y = value)\n"
                             "  geom_line()\n"
                             "  scale_x_date(date_breaks = \"1 day\",\n"
                             "               date_labels = \"%b %d\")\n"
                             "}\n";
    graph.setupHayScriptNode(dateBreaksGraph);
    check(dateBreaksGraph.outGraphs.size() == 1 &&
              dateBreaksGraph.outGraphs[0].error.isEmpty() &&
              dateBreaksGraph.outGraphs[0].xScale.value("date_breaks")
                      .toString() == "1 day" &&
              dateBreaksGraph.outGraphs[0].xScale.value("date_labels")
                      .toString() == "%b %d",
          "@GRAPH parses date breaks and labels");

    Node gradient;
    gradient.type = NodeType::Script;
    gradient.script = "@OUT[fit,1,DataFrame] = 1\n"
                      "@GRAPH(fit) {\n"
                      "  aes(x = x, y = y, color = z)\n"
                      "  geom_point()\n"
                      "  scale_color_gradient(low = \"#132b43\", high = \"#56b1f7\")\n"
                      "}\n";
    graph.setupHayScriptNode(gradient);
    check(gradient.outGraphs.size() == 1 &&
              gradient.outGraphs[0].error.isEmpty() &&
              gradient.outGraphs[0].scales.value("color").toObject()
                      .value("type").toString() == "gradient",
          "@GRAPH parses continuous color scales");

    Node sizeGraph;
    sizeGraph.type = NodeType::Script;
    sizeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y, size = z)\n"
                       "  geom_point(size = 8, alpha = 0.6)\n"
                       "}\n";
    graph.setupHayScriptNode(sizeGraph);
    check(sizeGraph.outGraphs.size() == 1 &&
              sizeGraph.outGraphs[0].error.isEmpty() &&
              sizeGraph.outGraphs[0].aes.size == "z",
          "@GRAPH parses size aesthetics");

    Node sizeRangeGraph;
    sizeRangeGraph.type = NodeType::Script;
    sizeRangeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, size = z)\n"
                            "  geom_point(size = 8, alpha = 0.6)\n"
                            "  scale_size_continuous(range = [2, 12])\n"
                            "}\n";
    graph.setupHayScriptNode(sizeRangeGraph);
    check(sizeRangeGraph.outGraphs.size() == 1 &&
              sizeRangeGraph.outGraphs[0].error.isEmpty() &&
              sizeRangeGraph.outGraphs[0].scales.value("size").toObject()
                      .value("range").toArray().size() == 2,
          "@GRAPH parses size scale ranges");

    Node bin2dGraph;
    bin2dGraph.type = NodeType::Script;
    bin2dGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y)\n"
                        "  geom_bin2d(bins = 10)\n"
                        "}\n";
    graph.setupHayScriptNode(bin2dGraph);
    check(bin2dGraph.outGraphs.size() == 1 &&
              bin2dGraph.outGraphs[0].error.isEmpty() &&
              bin2dGraph.outGraphs[0].layers[0].geom == "bin2d" &&
              bin2dGraph.outGraphs[0].layers[0].params
                      .value("bins").toInt() == 10,
          "@GRAPH parses bin2d layers");

    Node bin2dBottomGraph;
    bin2dBottomGraph.type = NodeType::Script;
    bin2dBottomGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y)\n"
                              "  geom_bin2d(bins = 10)\n"
                              "  theme_minimal(legend.position = \"bottom\")\n"
                              "}\n";
    graph.setupHayScriptNode(bin2dBottomGraph);

    Node hexGraph;
    hexGraph.type = NodeType::Script;
    hexGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                      "@GRAPH(fit) {\n"
                      "  aes(x = x, y = y)\n"
                      "  geom_hex(bins = 12)\n"
                      "}\n";
    graph.setupHayScriptNode(hexGraph);
    check(hexGraph.outGraphs.size() == 1 &&
              hexGraph.outGraphs[0].error.isEmpty() &&
              hexGraph.outGraphs[0].layers[0].geom == "hex" &&
              hexGraph.outGraphs[0].layers[0].params
                      .value("bins").toInt() == 12,
          "@GRAPH parses hex layers");

    Node hexBottomGraph;
    hexBottomGraph.type = NodeType::Script;
    hexBottomGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_hex(bins = 12)\n"
                            "  theme_minimal(legend.position = \"bottom\")\n"
                            "}\n";
    graph.setupHayScriptNode(hexBottomGraph);

    Node cappedPointsGraph;
    cappedPointsGraph.type = NodeType::Script;
    cappedPointsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = x, y = y)\n"
                               "  geom_point(size = 2, max_points = 50)\n"
                               "}\n";
    graph.setupHayScriptNode(cappedPointsGraph);
    check(cappedPointsGraph.outGraphs.size() == 1 &&
              cappedPointsGraph.outGraphs[0].error.isEmpty() &&
              cappedPointsGraph.outGraphs[0].layers[0].params
                      .value("max_points").toInt() == 50,
          "@GRAPH parses point caps");

    Node fullPointsGraph;
    fullPointsGraph.type = NodeType::Script;
    fullPointsGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  geom_point(size = 2)\n"
                             "}\n";
    graph.setupHayScriptNode(fullPointsGraph);

    Node shapeMapGraph;
    shapeMapGraph.type = NodeType::Script;
    shapeMapGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = value, y = group, shape = group)\n"
                           "  geom_point(size = 7)\n"
                           "  scale_shape_discrete(labels = [\"Alpha\", \"Beta\"])\n"
                           "}\n";
    graph.setupHayScriptNode(shapeMapGraph);
    check(shapeMapGraph.outGraphs.size() == 1 &&
              shapeMapGraph.outGraphs[0].error.isEmpty() &&
              shapeMapGraph.outGraphs[0].aes.shape == "group" &&
              shapeMapGraph.outGraphs[0].scales.value("shape").toObject()
                      .value("labels").toArray().size() == 2,
          "@GRAPH parses shape aesthetics and labels");

    Node shapeMapBaseGraph;
    shapeMapBaseGraph.type = NodeType::Script;
    shapeMapBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                               "@GRAPH(fit) {\n"
                               "  aes(x = value, y = group)\n"
                               "  geom_point(size = 7)\n"
                               "}\n";
    graph.setupHayScriptNode(shapeMapBaseGraph);

    Node alphaGraph;
    alphaGraph.type = NodeType::Script;
    alphaGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y, alpha = z)\n"
                        "  geom_point(size = 6)\n"
                        "}\n";
    graph.setupHayScriptNode(alphaGraph);
    check(alphaGraph.outGraphs.size() == 1 &&
              alphaGraph.outGraphs[0].error.isEmpty() &&
              alphaGraph.outGraphs[0].aes.alpha == "z",
          "@GRAPH parses alpha aesthetics");

    Node alphaBaseGraph;
    alphaBaseGraph.type = NodeType::Script;
    alphaBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point(size = 6)\n"
                            "}\n";
    graph.setupHayScriptNode(alphaBaseGraph);

    Node alphaRangeGraph;
    alphaRangeGraph.type = NodeType::Script;
    alphaRangeGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, alpha = z)\n"
                             "  geom_point(size = 6)\n"
                             "  scale_alpha_continuous(range = [0.2, 0.6])\n"
                             "}\n";
    graph.setupHayScriptNode(alphaRangeGraph);
    check(alphaRangeGraph.outGraphs.size() == 1 &&
              alphaRangeGraph.outGraphs[0].error.isEmpty() &&
              alphaRangeGraph.outGraphs[0].scales.value("alpha").toObject()
                      .value("range").toArray().size() == 2,
          "@GRAPH parses alpha scale ranges");

    Node alphaAllGraph;
    alphaAllGraph.type = NodeType::Script;
    alphaAllGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y, color = z, size = z, alpha = z)\n"
                           "  geom_point(size = 8)\n"
                           "}\n";
    graph.setupHayScriptNode(alphaAllGraph);

    Node sizeColorGraph;
    sizeColorGraph.type = NodeType::Script;
    sizeColorGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y, color = z, size = z)\n"
                            "  geom_point(size = 8)\n"
                            "}\n";
    graph.setupHayScriptNode(sizeColorGraph);

    Node sizeBottomGraph;
    sizeBottomGraph.type = NodeType::Script;
    sizeBottomGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, size = z)\n"
                             "  geom_point(size = 8)\n"
                             "  theme_minimal(legend.position = \"bottom\")\n"
                             "}\n";
    graph.setupHayScriptNode(sizeBottomGraph);

    Node binnedColorGraph;
    binnedColorGraph.type = NodeType::Script;
    binnedColorGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                              "@GRAPH(fit) {\n"
                              "  aes(x = x, y = y, color = z)\n"
                              "  geom_point(size = 6)\n"
                              "  scale_color_binned(bins = 3, low = \"#132b43\",\n"
                              "                     high = \"#56b1f7\")\n"
                              "}\n";
    graph.setupHayScriptNode(binnedColorGraph);
    check(binnedColorGraph.outGraphs.size() == 1 &&
              binnedColorGraph.outGraphs[0].error.isEmpty() &&
              binnedColorGraph.outGraphs[0].scales.value("color").toObject()
                      .value("bins").toInt() == 3,
          "@GRAPH parses binned color scales");

    Node binnedFillGraph;
    binnedFillGraph.type = NodeType::Script;
    binnedFillGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  geom_bin2d(bins = 8)\n"
                             "  scale_fill_binned(bins = 3, low = \"#132b43\",\n"
                             "                    high = \"#56b1f7\")\n"
                             "}\n";
    graph.setupHayScriptNode(binnedFillGraph);
    check(binnedFillGraph.outGraphs.size() == 1 &&
              binnedFillGraph.outGraphs[0].error.isEmpty() &&
              binnedFillGraph.outGraphs[0].scales.value("fill").toObject()
                      .value("bins").toInt() == 3,
          "@GRAPH parses binned count colors");

    Node gradientn;
    gradientn.type = NodeType::Script;
    gradientn.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y, color = z)\n"
                       "  geom_point()\n"
                       "  scale_color_gradientn(colors = [\"#2166ac\", \"#f7f7f7\", \"#b2182b\"],\n"
                       "                        values = [0, 0.4, 1])\n"
                       "}\n";
    graph.setupHayScriptNode(gradientn);
    check(gradientn.outGraphs.size() == 1 &&
              gradientn.outGraphs[0].error.isEmpty() &&
              gradientn.outGraphs[0].scales.value("color").toObject()
                      .value("colors").toArray().size() == 3,
          "@GRAPH parses multi-stop gradients");

    Node diverging;
    diverging.type = NodeType::Script;
    diverging.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y, color = z)\n"
                       "  geom_point()\n"
                       "  scale_color_gradient2(low = \"#2166ac\", mid = \"#f7f7f7\",\n"
                       "                        high = \"#b2182b\", midpoint = 0)\n"
                       "}\n";
    graph.setupHayScriptNode(diverging);
    check(diverging.outGraphs.size() == 1 &&
              diverging.outGraphs[0].error.isEmpty() &&
              diverging.outGraphs[0].scales.value("color").toObject()
                      .value("type").toString() == "gradient" &&
              diverging.outGraphs[0].scales.value("color").toObject()
                      .value("midpoint").toDouble() == 0.0,
          "@GRAPH parses diverging gradients");

    Node gradientFacet;
    gradientFacet.type = NodeType::Script;
    gradientFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                           "@GRAPH(fit) {\n"
                           "  aes(x = x, y = y, color = z)\n"
                           "  geom_point()\n"
                           "  scale_color_gradient(low = \"#132b43\", high = \"#56b1f7\")\n"
                           "  facet_wrap(region)\n"
                           "}\n";
    graph.setupHayScriptNode(gradientFacet);
    check(gradientFacet.outGraphs.size() == 1 &&
              gradientFacet.outGraphs[0].error.isEmpty() &&
              !gradientFacet.outGraphs[0].facet.isEmpty(),
          "@GRAPH parses continuous color with facets");

    Node freeFacet;
    freeFacet.type = NodeType::Script;
    freeFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y)\n"
                       "  geom_point()\n"
                       "  facet_wrap(by = region, ncol = 2, scales = \"free_y\")\n"
                       "}\n";
    graph.setupHayScriptNode(freeFacet);
    check(freeFacet.outGraphs.size() == 1 &&
              freeFacet.outGraphs[0].error.isEmpty() &&
              freeFacet.outGraphs[0].facet.value("scales").toString() ==
                  "free_y",
          "@GRAPH parses free facet scales");

    Node formulaFacet;
    formulaFacet.type = NodeType::Script;
    formulaFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x, y = y)\n"
                          "  geom_point()\n"
                          "  facet_wrap(~ region, ncol = 2)\n"
                          "}\n";
    graph.setupHayScriptNode(formulaFacet);
    check(formulaFacet.outGraphs.size() == 1 &&
              formulaFacet.outGraphs[0].error.isEmpty() &&
              formulaFacet.outGraphs[0].facet.value("by").toString() ==
                  "region" &&
              formulaFacet.outGraphs[0].facet.value("ncol").toInt() == 2,
          "@GRAPH parses facet_wrap formulas");

    Node formulaGrid;
    formulaGrid.type = NodeType::Script;
    formulaGrid.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_point()\n"
                         "  facet_grid(region ~ year)\n"
                         "}\n";
    graph.setupHayScriptNode(formulaGrid);
    check(formulaGrid.outGraphs.size() == 1 &&
              formulaGrid.outGraphs[0].error.isEmpty() &&
              formulaGrid.outGraphs[0].facet.value("rows").toString() ==
                  "region" &&
              formulaGrid.outGraphs[0].facet.value("cols").toString() ==
                  "year",
          "@GRAPH parses facet_grid formulas");

    Node multiFacet;
    multiFacet.type = NodeType::Script;
    multiFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y)\n"
                        "  geom_point()\n"
                        "  facet_wrap(~ region + year, ncol = 2,\n"
                        "             labeller = \"label_both\")\n"
                        "}\n";
    graph.setupHayScriptNode(multiFacet);
    check(multiFacet.outGraphs.size() == 1 &&
              multiFacet.outGraphs[0].error.isEmpty() &&
              multiFacet.outGraphs[0].facet.value("by").toArray().size() == 2 &&
              multiFacet.outGraphs[0].facet.value("labeller").toString() ==
                  "label_both",
          "@GRAPH parses multi-variable facet_wrap and labellers");

    Node parsedLabellerFacet;
    parsedLabellerFacet.type = NodeType::Script;
    parsedLabellerFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                                 "@GRAPH(fit) {\n"
                                 "  aes(x = x, y = y)\n"
                                 "  geom_point()\n"
                                 "  facet_wrap(~ region, ncol = 2,\n"
                                 "             labels = [\"alpha[1]\", \"beta^2\"],\n"
                                 "             labeller = \"label_parsed\")\n"
                                 "}\n";
    graph.setupHayScriptNode(parsedLabellerFacet);
    check(parsedLabellerFacet.outGraphs.size() == 1 &&
              parsedLabellerFacet.outGraphs[0].error.isEmpty() &&
              parsedLabellerFacet.outGraphs[0].facet.value("labels")
                      .toArray().size() == 2 &&
              parsedLabellerFacet.outGraphs[0].facet.value("labeller")
                      .toString() == "label_parsed",
          "@GRAPH parses explicit facet labels and plotmath labeller");

    Node wrappedLabellerFacet;
    wrappedLabellerFacet.type = NodeType::Script;
    wrappedLabellerFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                                  "@GRAPH(fit) {\n"
                                  "  aes(x = x, y = y)\n"
                                  "  geom_point()\n"
                                  "  facet_wrap(~ region, ncol = 2,\n"
                                  "             labels = [\"Northern region\",\n"
                                  "                       \"Southern region\"],\n"
                                  "             labeller = \"label_wrap\",\n"
                                  "             labeller.width = 9)\n"
                                  "}\n";
    graph.setupHayScriptNode(wrappedLabellerFacet);
    check(wrappedLabellerFacet.outGraphs.size() == 1 &&
              wrappedLabellerFacet.outGraphs[0].error.isEmpty() &&
              wrappedLabellerFacet.outGraphs[0].facet
                      .value("labeller.width").toInt() == 9,
          "@GRAPH parses facet label wrapping width");

    Node multiGrid;
    multiGrid.type = NodeType::Script;
    multiGrid.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y)\n"
                       "  geom_point()\n"
                       "  facet_grid(region + year ~ .,\n"
                       "             labeller = \"label_value\")\n"
                       "}\n";
    graph.setupHayScriptNode(multiGrid);
    check(multiGrid.outGraphs.size() == 1 &&
              multiGrid.outGraphs[0].error.isEmpty() &&
              multiGrid.outGraphs[0].facet.value("rows").toArray().size() == 2 &&
              multiGrid.outGraphs[0].facet.value("labeller").toString() ==
                  "label_value",
          "@GRAPH parses multi-variable facet_grid");

    Node switchFacet;
    switchFacet.type = NodeType::Script;
    switchFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                         "@GRAPH(fit) {\n"
                         "  aes(x = x, y = y)\n"
                         "  geom_point()\n"
                         "  facet_wrap(~ region, switch = \"x\")\n"
                         "}\n";
    graph.setupHayScriptNode(switchFacet);
    check(switchFacet.outGraphs.size() == 1 &&
              switchFacet.outGraphs[0].error.isEmpty() &&
              switchFacet.outGraphs[0].facet.value("switch").toString() == "x",
          "@GRAPH parses facet switch");

    Node dropFacet;
    dropFacet.type = NodeType::Script;
    dropFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y)\n"
                       "  geom_point()\n"
                       "  facet_grid(region ~ year, drop = false)\n"
                       "}\n";
    graph.setupHayScriptNode(dropFacet);
    check(dropFacet.outGraphs.size() == 1 &&
              dropFacet.outGraphs[0].error.isEmpty() &&
              dropFacet.outGraphs[0].facet.value("drop").toBool() == false,
          "@GRAPH parses facet drop");

    Node nullFacet;
    nullFacet.type = NodeType::Script;
    nullFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                       "@GRAPH(fit) {\n"
                       "  aes(x = x, y = y)\n"
                       "  geom_point()\n"
                       "  facet_wrap(~ region)\n"
                       "  facet_null()\n"
                       "}\n";
    graph.setupHayScriptNode(nullFacet);
    check(nullFacet.outGraphs.size() == 1 &&
              nullFacet.outGraphs[0].error.isEmpty() &&
              nullFacet.outGraphs[0].facet.isEmpty(),
          "@GRAPH parses facet_null");

    Node spaceFacet;
    spaceFacet.type = NodeType::Script;
    spaceFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                        "@GRAPH(fit) {\n"
                        "  aes(x = x, y = y)\n"
                        "  geom_point()\n"
                        "  facet_grid(region ~ year, scales = \"free\",\n"
                        "             space = \"free\")\n"
                        "}\n";
    graph.setupHayScriptNode(spaceFacet);
    check(spaceFacet.outGraphs.size() == 1 &&
              spaceFacet.outGraphs[0].error.isEmpty() &&
              spaceFacet.outGraphs[0].facet.value("space").toString() ==
                  "free",
          "@GRAPH parses facet space");

    Node spaceFacetBase;
    spaceFacetBase.type = NodeType::Script;
    spaceFacetBase.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point()\n"
                            "  facet_grid(region ~ year, scales = \"free\")\n"
                            "}\n";
    graph.setupHayScriptNode(spaceFacetBase);

    Node asTableFacet;
    asTableFacet.type = NodeType::Script;
    asTableFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                          "@GRAPH(fit) {\n"
                          "  aes(x = x, y = y)\n"
                          "  geom_point()\n"
                          "  facet_grid(region ~ year, as.table = false)\n"
                          "}\n";
    graph.setupHayScriptNode(asTableFacet);
    check(asTableFacet.outGraphs.size() == 1 &&
              asTableFacet.outGraphs[0].error.isEmpty() &&
              asTableFacet.outGraphs[0].facet.value("as.table").toBool() ==
                  false,
          "@GRAPH parses facet as.table");

    Node stripPositionFacet;
    stripPositionFacet.type = NodeType::Script;
    stripPositionFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y)\n"
                                "  geom_point()\n"
                                "  facet_wrap(~ region, strip.position = \"bottom\")\n"
                                "}\n";
    graph.setupHayScriptNode(stripPositionFacet);
    check(stripPositionFacet.outGraphs.size() == 1 &&
              stripPositionFacet.outGraphs[0].error.isEmpty() &&
              stripPositionFacet.outGraphs[0].facet.value("switch")
                      .toString() == "x",
          "@GRAPH maps strip.position to facet switch");

    Node rightStripFacet;
    rightStripFacet.type = NodeType::Script;
    rightStripFacet.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y)\n"
                             "  geom_point()\n"
                             "  facet_wrap(~ region, ncol = 1,\n"
                             "             strip.position = \"right\")\n"
                             "}\n";
    graph.setupHayScriptNode(rightStripFacet);
    check(rightStripFacet.outGraphs.size() == 1 &&
              rightStripFacet.outGraphs[0].error.isEmpty() &&
              rightStripFacet.outGraphs[0].facet
                      .value("strip.position").toString() == "right",
          "@GRAPH parses right-side facet strips");

    Node badFacetScales;
    badFacetScales.type = NodeType::Script;
    badFacetScales.script = "@OUT[fit,1,DataFrame] = 1\n"
                            "@GRAPH(fit) {\n"
                            "  aes(x = x, y = y)\n"
                            "  geom_point()\n"
                            "  facet_wrap(by = region, scales = \"bogus\")\n"
                            "}\n";
    graph.setupHayScriptNode(badFacetScales);
    check(badFacetScales.outGraphs.size() == 1 &&
              badFacetScales.outGraphs[0].error.contains(
                  QStringLiteral("facet scales")),
          "@GRAPH rejects unknown facet scales");

    Node grid;
    grid.type = NodeType::Script;
    grid.script = "@OUT[fit,1,DataFrame] = 1\n"
                  "@GRAPH(fit) {\n"
                  "  aes(x = x, y = y)\n"
                  "  geom_point()\n"
                  "  facet_grid(rows = region, cols = year)\n"
                  "}\n";
    graph.setupHayScriptNode(grid);
    check(grid.outGraphs.size() == 1 &&
              grid.outGraphs[0].error.isEmpty() &&
              grid.outGraphs[0].facet.value("type").toString() == "grid" &&
              grid.outGraphs[0].facet.value("rows").toString() == "region" &&
              grid.outGraphs[0].facet.value("cols").toString() == "year",
          "@GRAPH parses facet_grid rows and columns");

    Node ribbonOutlineGraph;
    ribbonOutlineGraph.type = NodeType::Script;
    ribbonOutlineGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                                "@GRAPH(fit) {\n"
                                "  aes(x = x, y = y, ymin = lo, ymax = hi)\n"
                                "  geom_ribbon(fill = \"#4e79a7\", alpha = 0.3,\n"
                                "              color = \"#1f4e79\", linetype = \"dashed\")\n"
                                "}\n";
    graph.setupHayScriptNode(ribbonOutlineGraph);

    Node ribbonBaseGraph;
    ribbonBaseGraph.type = NodeType::Script;
    ribbonBaseGraph.script = "@OUT[fit,1,DataFrame] = 1\n"
                             "@GRAPH(fit) {\n"
                             "  aes(x = x, y = y, ymin = lo, ymax = hi)\n"
                             "  geom_ribbon(fill = \"#4e79a7\", alpha = 0.3)\n"
                             "}\n";
    graph.setupHayScriptNode(ribbonBaseGraph);

    Node advanced;
    advanced.type = NodeType::Script;
    advanced.script =
        "@OUT[fit,1,DataFrame] = 1\n"
        "@GRAPH(fit) {\n"
        "  aes(x = x, y = y, ymin = lo, ymax = hi, label = lab, color = region)\n"
        "  geom_col(fill = \"#4e79a7\")\n"
        "  geom_errorbar(width = 4)\n"
        "  geom_hline(yintercept = 1)\n"
        "  geom_ribbon(alpha = 0.25)\n"
        "  geom_area(alpha = 0.2)\n"
        "  geom_text(size = 8)\n"
        "  facet_wrap(by = region, ncol = 2)\n"
        "  scale_y_log10()\n"
        "  scale_color_manual(values = [\"#1f78b4\", \"#e31a1c\"])\n"
        "}\n";
    graph.setupHayScriptNode(advanced);
    check(advanced.outGraphs.size() == 1 &&
              advanced.outGraphs[0].error.isEmpty() &&
              advanced.outGraphs[0].facet.value("type").toString() == "wrap" &&
              advanced.outGraphs[0].layers.size() == 6 &&
              advanced.outGraphs[0].scales.value("color").toObject()
                      .value("type").toString() == "manual",
          "@GRAPH parses facets, annotations and manual palettes");

    PortValue advancedFrame;
    advancedFrame.kind = PortKind::DataFrame;
    advancedFrame.hasValue = true;
    QJsonArray advancedColumns;
    advancedColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 3, 4}}});
    advancedColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                       {"values", QJsonArray{2, 3, 5, 7}}});
    advancedColumns.append(QJsonObject{{"name", "lo"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 4, 6}}});
    advancedColumns.append(QJsonObject{{"name", "hi"}, {"type", "float"},
                                       {"values", QJsonArray{3, 4, 6, 8}}});
    advancedColumns.append(QJsonObject{{"name", "lab"}, {"type", "string"},
                                       {"values", QJsonArray{"a", "b", "c", "d"}}});
    advancedColumns.append(QJsonObject{{"name", "region"}, {"type", "string"},
                                       {"values", QJsonArray{"A", "B", "A", "B"}}});
    advancedColumns.append(QJsonObject{{"name", "year"}, {"type", "int"},
                                       {"values", QJsonArray{2020, 2020, 2021, 2021}}});
    advancedFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                     {"columns", advancedColumns}};
    GrammarPlot advancedPlot;
    advancedPlot.setBackend(plotBackend);
    advancedPlot.resize(520, 360);
    advancedPlot.setSpec(advanced.outGraphs[0]);
    advancedPlot.setFrame(advancedFrame);
    const QImage advancedImage = advancedPlot.grab().toImage();
    check(!advancedImage.isNull() && advancedPlot.error().isEmpty(),
          "facets, bars, errorbars, annotations and log scales render");

    GrammarPlot ribbonOutlinePlot;
    ribbonOutlinePlot.setBackend(plotBackend);
    ribbonOutlinePlot.resize(420, 320);
    ribbonOutlinePlot.setSpec(ribbonOutlineGraph.outGraphs[0]);
    ribbonOutlinePlot.setFrame(advancedFrame);
    const QImage ribbonOutlineImage = ribbonOutlinePlot.grab().toImage();
    GrammarPlot ribbonBasePlot;
    ribbonBasePlot.setBackend(plotBackend);
    ribbonBasePlot.resize(420, 320);
    ribbonBasePlot.setSpec(ribbonBaseGraph.outGraphs[0]);
    ribbonBasePlot.setFrame(advancedFrame);
    const QImage ribbonBaseImage = ribbonBasePlot.grab().toImage();
    check(!ribbonOutlineImage.isNull() && !ribbonBaseImage.isNull() &&
              ribbonOutlinePlot.error().isEmpty() &&
              ribbonBasePlot.error().isEmpty() &&
              ribbonOutlineImage != ribbonBaseImage,
          "ggnative outlines ribbons and areas");

    QJsonArray gradientColumns;
    gradientColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 3, 4}}});
    gradientColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 2, 4}}});
    gradientColumns.append(QJsonObject{{"name", "z"}, {"type", "float"},
                                       {"values", QJsonArray{10, 20, 30, 40}}});
    PortValue gradientFrame;
    gradientFrame.kind = PortKind::DataFrame;
    gradientFrame.hasValue = true;
    gradientFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                     {"columns", gradientColumns}};
    GrammarPlot gradientPlot;
    gradientPlot.setBackend(plotBackend);
    gradientPlot.resize(420, 320);
    gradientPlot.setSpec(gradient.outGraphs[0]);
    gradientPlot.setFrame(gradientFrame);
    const QImage gradientImage = gradientPlot.grab().toImage();
    check(!gradientImage.isNull() && gradientPlot.error().isEmpty(),
          "continuous color renders with a gradient legend");

    GrammarPlot binnedColorPlot;
    binnedColorPlot.setBackend(plotBackend);
    binnedColorPlot.resize(420, 320);
    binnedColorPlot.setSpec(binnedColorGraph.outGraphs[0]);
    binnedColorPlot.setFrame(gradientFrame);
    const QImage binnedColorImage = binnedColorPlot.grab().toImage();
    check(!binnedColorImage.isNull() && !gradientImage.isNull() &&
              binnedColorPlot.error().isEmpty() &&
              binnedColorImage != gradientImage,
          "ggnative steps continuous colors into bins");

    QJsonArray divergingColumns;
    divergingColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                        {"values", QJsonArray{1, 2, 3, 4, 5}}});
    divergingColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                        {"values", QJsonArray{1, 2, 1, 2, 1}}});
    divergingColumns.append(QJsonObject{{"name", "z"}, {"type", "float"},
                                        {"values", QJsonArray{-2, -1, 0, 1, 2}}});
    PortValue divergingFrame;
    divergingFrame.kind = PortKind::DataFrame;
    divergingFrame.hasValue = true;
    divergingFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 5},
                                      {"columns", divergingColumns}};
    GrammarPlot divergingPlot;
    divergingPlot.setBackend(plotBackend);
    divergingPlot.resize(420, 320);
    divergingPlot.setSpec(diverging.outGraphs[0]);
    divergingPlot.setFrame(divergingFrame);
    const QImage divergingImage = divergingPlot.grab().toImage();
    GrammarPlot gradientnPlot;
    gradientnPlot.setBackend(plotBackend);
    gradientnPlot.resize(420, 320);
    gradientnPlot.setSpec(gradientn.outGraphs[0]);
    gradientnPlot.setFrame(divergingFrame);
    const QImage gradientnImage = gradientnPlot.grab().toImage();
    check(!gradientnImage.isNull() && !divergingImage.isNull() &&
              gradientnPlot.error().isEmpty() &&
              gradientnImage != divergingImage,
          "ggnative renders multi-stop gradients");

    check(!divergingImage.isNull() && divergingPlot.error().isEmpty(),
          "ggnative renders diverging gradients");

    QJsonArray gradientFacetColumns;
    gradientFacetColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                            {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    gradientFacetColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                            {"values", QJsonArray{1, 2, 2, 4, 3, 5}}});
    gradientFacetColumns.append(QJsonObject{{"name", "z"}, {"type", "float"},
                                            {"values", QJsonArray{10, 20, 30, 40, 50, 60}}});
    gradientFacetColumns.append(QJsonObject{{"name", "region"}, {"type", "string"},
                                            {"values", QJsonArray{"A", "A", "A",
                                                                  "B", "B", "B"}}});
    PortValue gradientFacetFrame;
    gradientFacetFrame.kind = PortKind::DataFrame;
    gradientFacetFrame.hasValue = true;
    gradientFacetFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                          {"columns", gradientFacetColumns}};
    GrammarPlot gradientFacetPlot;
    gradientFacetPlot.setBackend(plotBackend);
    gradientFacetPlot.resize(520, 360);
    gradientFacetPlot.setSpec(gradientFacet.outGraphs[0]);
    gradientFacetPlot.setFrame(gradientFacetFrame);
    const QImage gradientFacetImage = gradientFacetPlot.grab().toImage();
    check(!gradientFacetImage.isNull() && gradientFacetPlot.error().isEmpty(),
          "continuous color renders inside facets");

    GrammarPlot sizePlot;
    sizePlot.setBackend(plotBackend);
    sizePlot.resize(420, 320);
    sizePlot.setSpec(sizeGraph.outGraphs[0]);
    sizePlot.setFrame(gradientFacetFrame);
    const QImage sizeImage = sizePlot.grab().toImage();
    GrammarPlot sizeColorPlot;
    sizeColorPlot.setBackend(plotBackend);
    sizeColorPlot.resize(420, 320);
    sizeColorPlot.setSpec(sizeColorGraph.outGraphs[0]);
    sizeColorPlot.setFrame(gradientFacetFrame);
    const QImage sizeColorImage = sizeColorPlot.grab().toImage();
    GrammarPlot sizeBottomPlot;
    sizeBottomPlot.setBackend(plotBackend);
    sizeBottomPlot.resize(420, 320);
    sizeBottomPlot.setSpec(sizeBottomGraph.outGraphs[0]);
    sizeBottomPlot.setFrame(gradientFacetFrame);
    sizeBottomPlot.grab();
    check(sizeBottomPlot.error().isEmpty(),
          "ggnative places a size legend below the plot");

    GrammarPlot sizeRangePlot;
    sizeRangePlot.setBackend(plotBackend);
    sizeRangePlot.resize(420, 320);
    sizeRangePlot.setSpec(sizeRangeGraph.outGraphs[0]);
    sizeRangePlot.setFrame(gradientFacetFrame);
    const QImage sizeRangeImage = sizeRangePlot.grab().toImage();
    check(!sizeRangeImage.isNull() && !sizeImage.isNull() &&
              sizeRangePlot.error().isEmpty() &&
              sizeRangeImage != sizeImage,
          "ggnative applies a custom size range");

    QJsonArray bigX;
    QJsonArray bigY;
    for (int i = 0; i < 500; ++i) {
        bigX.append(i % 50);
        bigY.append((i * 37) % 100 / 10.0);
    }
    QJsonArray bigColumns;
    bigColumns.append(QJsonObject{{"name", "x"}, {"type", "int"},
                                  {"values", bigX}});
    bigColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                  {"values", bigY}});
    PortValue bigFrame;
    bigFrame.kind = PortKind::DataFrame;
    bigFrame.hasValue = true;
    bigFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 500},
                                {"columns", bigColumns}};
    GrammarPlot cappedPointsPlot;
    cappedPointsPlot.setBackend(plotBackend);
    cappedPointsPlot.resize(420, 320);
    cappedPointsPlot.setSpec(cappedPointsGraph.outGraphs[0]);
    cappedPointsPlot.setFrame(bigFrame);
    const QImage cappedPointsImage = cappedPointsPlot.grab().toImage();
    GrammarPlot fullPointsPlot;
    fullPointsPlot.setBackend(plotBackend);
    fullPointsPlot.resize(420, 320);
    fullPointsPlot.setSpec(fullPointsGraph.outGraphs[0]);
    fullPointsPlot.setFrame(bigFrame);
    const QImage fullPointsImage = fullPointsPlot.grab().toImage();
    GrammarPlot binnedFillPlot;
    binnedFillPlot.setBackend(plotBackend);
    binnedFillPlot.resize(420, 320);
    binnedFillPlot.setSpec(binnedFillGraph.outGraphs[0]);
    binnedFillPlot.setFrame(bigFrame);
    const QImage binnedFillImage = binnedFillPlot.grab().toImage();
    GrammarPlot bin2dDefaultPlot;
    bin2dDefaultPlot.setBackend(plotBackend);
    bin2dDefaultPlot.resize(420, 320);
    bin2dDefaultPlot.setSpec(bin2dGraph.outGraphs[0]);
    bin2dDefaultPlot.setFrame(bigFrame);
    const QImage bin2dDefaultImage = bin2dDefaultPlot.grab().toImage();
    check(!binnedFillImage.isNull() && !bin2dDefaultImage.isNull() &&
              binnedFillPlot.error().isEmpty() &&
              binnedFillPlot.error().isEmpty() &&
              binnedFillImage != bin2dDefaultImage,
          "ggnative uses binned fill colors for bin counts");

    GrammarPlot bin2dPlot;
    bin2dPlot.setBackend(plotBackend);
    bin2dPlot.resize(420, 320);
    bin2dPlot.setSpec(bin2dGraph.outGraphs[0]);
    bin2dPlot.setFrame(bigFrame);
    const QImage bin2dImage = bin2dPlot.grab().toImage();
    GrammarPlot hexPlot;
    hexPlot.setBackend(plotBackend);
    hexPlot.resize(420, 320);
    hexPlot.setSpec(hexGraph.outGraphs[0]);
    hexPlot.setFrame(bigFrame);
    const QImage hexImage = hexPlot.grab().toImage();
    check(!hexImage.isNull() && hexPlot.error().isEmpty() &&
              hexImage != bin2dImage,
          "ggnative bins dense points in hexagons");

    GrammarPlot hexBottomPlot;
    hexBottomPlot.setBackend(plotBackend);
    hexBottomPlot.resize(420, 320);
    hexBottomPlot.setSpec(hexBottomGraph.outGraphs[0]);
    hexBottomPlot.setFrame(bigFrame);
    hexBottomPlot.grab();
    check(hexBottomPlot.error().isEmpty(),
          "ggnative places a hex count legend below the plot");

    check(!bin2dImage.isNull() && bin2dPlot.error().isEmpty() &&
              bin2dImage != fullPointsImage,
          "ggnative bins dense points in two dimensions");

    GrammarPlot bin2dBottomPlot;
    bin2dBottomPlot.setBackend(plotBackend);
    bin2dBottomPlot.resize(420, 320);
    bin2dBottomPlot.setSpec(bin2dBottomGraph.outGraphs[0]);
    bin2dBottomPlot.setFrame(bigFrame);
    bin2dBottomPlot.grab();
    check(bin2dBottomPlot.error().isEmpty(),
          "ggnative places a count legend below the plot");

    check(!cappedPointsImage.isNull() && !fullPointsImage.isNull() &&
              cappedPointsPlot.error().isEmpty() &&
              fullPointsPlot.error().isEmpty() &&
              cappedPointsImage != fullPointsImage,
          "ggnative caps the number of drawn points");

    GrammarPlot alphaPlot;
    alphaPlot.setBackend(plotBackend);
    alphaPlot.resize(420, 320);
    alphaPlot.setSpec(alphaGraph.outGraphs[0]);
    alphaPlot.setFrame(gradientFacetFrame);
    const QImage alphaImage = alphaPlot.grab().toImage();
    GrammarPlot alphaBasePlot;
    alphaBasePlot.setBackend(plotBackend);
    alphaBasePlot.resize(420, 320);
    alphaBasePlot.setSpec(alphaBaseGraph.outGraphs[0]);
    alphaBasePlot.setFrame(gradientFacetFrame);
    const QImage alphaBaseImage = alphaBasePlot.grab().toImage();
    GrammarPlot alphaRangePlot;
    alphaRangePlot.setBackend(plotBackend);
    alphaRangePlot.resize(420, 320);
    alphaRangePlot.setSpec(alphaRangeGraph.outGraphs[0]);
    alphaRangePlot.setFrame(gradientFacetFrame);
    const QImage alphaRangeImage = alphaRangePlot.grab().toImage();
    check(!alphaRangeImage.isNull() && !alphaImage.isNull() &&
              alphaRangePlot.error().isEmpty() &&
              alphaRangeImage != alphaImage,
          "ggnative applies a custom alpha range");

    check(!alphaImage.isNull() && !alphaBaseImage.isNull() &&
              alphaPlot.error().isEmpty() && alphaBasePlot.error().isEmpty() &&
              alphaImage != alphaBaseImage,
          "ggnative maps point alpha values");

    GrammarPlot alphaAllPlot;
    alphaAllPlot.setBackend(plotBackend);
    alphaAllPlot.resize(420, 320);
    alphaAllPlot.setSpec(alphaAllGraph.outGraphs[0]);
    alphaAllPlot.setFrame(gradientFacetFrame);
    alphaAllPlot.grab();
    check(alphaAllPlot.error().isEmpty(),
          "ggnative draws color, size and alpha legends together");

    check(!sizeImage.isNull() && !sizeColorImage.isNull() &&
              sizePlot.error().isEmpty() && sizeColorPlot.error().isEmpty() &&
              sizeImage != sizeColorImage,
          "ggnative draws sized points with color and size legends");


    GrammarPlot freeFacetPlot;
    freeFacetPlot.setBackend(plotBackend);
    freeFacetPlot.resize(520, 360);
    freeFacetPlot.setSpec(freeFacet.outGraphs[0]);
    freeFacetPlot.setFrame(gradientFacetFrame);
    const QImage freeFacetImage = freeFacetPlot.grab().toImage();
    check(!freeFacetImage.isNull() && freeFacetPlot.error().isEmpty() &&
              freeFacetImage != gradientFacetImage,
          "ggnative gives free facet scales their own ranges");

    QJsonArray boxColumns;
    boxColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                  {"values", QJsonArray{"A", "A", "A", "A",
                                                        "B", "B", "B", "B"}}});
    boxColumns.append(QJsonObject{{"name", "value"}, {"type", "float"},
                                  {"values", QJsonArray{1, 2, 3, 4,
                                                        2, 4, 5, 9}}});
    PortValue boxFrame;
    boxFrame.kind = PortKind::DataFrame;
    boxFrame.hasValue = true;
    boxFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 8},
                                {"columns", boxColumns}};
    GrammarPlot boxPlot;
    boxPlot.setBackend(plotBackend);
    boxPlot.resize(420, 320);
    boxPlot.setSpec(boxGraph.outGraphs[0]);
    boxPlot.setFrame(boxFrame);
    const QImage boxImage = boxPlot.grab().toImage();
    check(boxPlot.error().isEmpty(),
          "ggnative renders categorical boxplots");

    GrammarPlot boxCoefPlot;
    boxCoefPlot.setBackend(plotBackend);
    boxCoefPlot.resize(420, 320);
    boxCoefPlot.setSpec(boxCoefGraph.outGraphs[0]);
    boxCoefPlot.setFrame(boxFrame);
    const QImage boxCoefImage = boxCoefPlot.grab().toImage();
    check(!boxCoefImage.isNull() && !boxImage.isNull() &&
              boxCoefPlot.error().isEmpty() && boxCoefImage != boxImage,
          "ggnative applies the boxplot whisker coefficient");

    GrammarPlot shapeMapPlot;
    shapeMapPlot.setBackend(plotBackend);
    shapeMapPlot.resize(420, 320);
    shapeMapPlot.setSpec(shapeMapGraph.outGraphs[0]);
    shapeMapPlot.setFrame(boxFrame);
    const QImage shapeMapImage = shapeMapPlot.grab().toImage();
    GrammarPlot shapeMapBasePlot;
    shapeMapBasePlot.setBackend(plotBackend);
    shapeMapBasePlot.resize(420, 320);
    shapeMapBasePlot.setSpec(shapeMapBaseGraph.outGraphs[0]);
    shapeMapBasePlot.setFrame(boxFrame);
    const QImage shapeMapBaseImage = shapeMapBasePlot.grab().toImage();
    check(!shapeMapImage.isNull() && !shapeMapBaseImage.isNull() &&
              shapeMapPlot.error().isEmpty() &&
              shapeMapBasePlot.error().isEmpty() &&
              shapeMapImage != shapeMapBaseImage,
          "ggnative maps point shapes with a legend");


    GrammarPlot stepVhPlot;
    stepVhPlot.setBackend(plotBackend);
    stepVhPlot.resize(420, 320);
    stepVhPlot.setSpec(stepVhGraph.outGraphs[0]);
    stepVhPlot.setFrame(gradientFacetFrame);
    stepVhPlot.grab();
    check(stepVhPlot.error().isEmpty(),
          "ggnative draws vertical-then-horizontal steps");

    GrammarPlot violinAdjustPlot;
    violinAdjustPlot.setBackend(plotBackend);
    violinAdjustPlot.resize(420, 320);
    violinAdjustPlot.setSpec(violinAdjustGraph.outGraphs[0]);
    violinAdjustPlot.setFrame(boxFrame);
    violinAdjustPlot.grab();
    check(violinAdjustPlot.error().isEmpty(),
          "ggnative adjusts violin bandwidth");

    GrammarPlot autoLabelPlot;
    autoLabelPlot.setBackend(plotBackend);
    autoLabelPlot.resize(420, 320);
    autoLabelPlot.setSpec(autoLabelGraph.outGraphs[0]);
    autoLabelPlot.setFrame(boxFrame);
    autoLabelPlot.grab();
    check(autoLabelPlot.error().isEmpty(),
          "ggnative draws automatic percent labels");

    GrammarPlot freqpolyPlot;
    freqpolyPlot.setBackend(plotBackend);
    freqpolyPlot.resize(420, 320);
    freqpolyPlot.setSpec(freqpolyGraph.outGraphs[0]);
    freqpolyPlot.setFrame(gradientFacetFrame);
    freqpolyPlot.grab();
    check(freqpolyPlot.error().isEmpty(),
          "ggnative renders frequency polygons");

    GrammarPlot summaryBoundsPlot;
    summaryBoundsPlot.setBackend(plotBackend);
    summaryBoundsPlot.resize(420, 320);
    summaryBoundsPlot.setSpec(summaryBoundsGraph.outGraphs[0]);
    summaryBoundsPlot.setFrame(boxFrame);
    const QImage summaryBoundsImage = summaryBoundsPlot.grab().toImage();
    GrammarPlot summaryMeanPlot;
    summaryMeanPlot.setBackend(plotBackend);
    summaryMeanPlot.resize(420, 320);
    summaryMeanPlot.setSpec(summaryMeanGraph.outGraphs[0]);
    summaryMeanPlot.setFrame(boxFrame);
    const QImage summaryMeanImage = summaryMeanPlot.grab().toImage();
    check(!summaryBoundsImage.isNull() && !summaryMeanImage.isNull() &&
              summaryBoundsPlot.error().isEmpty() &&
              summaryMeanPlot.error().isEmpty() &&
              summaryBoundsImage != summaryMeanImage,
          "ggnative uses explicit summary bounds");

    GrammarPlot summaryPlot;
    summaryPlot.setBackend(plotBackend);
    summaryPlot.resize(420, 320);
    summaryPlot.setSpec(summaryGraph.outGraphs[0]);
    summaryPlot.setFrame(boxFrame);
    summaryPlot.grab();
    check(summaryPlot.error().isEmpty(),
          "ggnative renders summary points with error bars");

    GrammarPlot notchPlot;
    notchPlot.setBackend(plotBackend);
    notchPlot.resize(420, 320);
    notchPlot.setSpec(notchGraph.outGraphs[0]);
    notchPlot.setFrame(boxFrame);
    notchPlot.grab();
    check(notchPlot.error().isEmpty(),
          "ggnative renders notched boxes with variable width");

    GrammarPlot flipPlot;
    flipPlot.setBackend(plotBackend);
    flipPlot.resize(420, 320);
    flipPlot.setSpec(flipGraph.outGraphs[0]);
    flipPlot.setFrame(boxFrame);
    flipPlot.grab();
    check(flipPlot.error().isEmpty(),
          "ggnative renders horizontal boxplots");

    QJsonArray dodgeColumns;
    dodgeColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                    {"values", QJsonArray{"A", "A", "B", "B"}}});
    dodgeColumns.append(QJsonObject{{"name", "value"}, {"type", "float"},
                                    {"values", QJsonArray{1, 2, 3, 4}}});
    dodgeColumns.append(QJsonObject{{"name", "series"}, {"type", "string"},
                                    {"values", QJsonArray{"X", "Y", "X", "Y"}}});
    PortValue dodgeFrame;
    dodgeFrame.kind = PortKind::DataFrame;
    dodgeFrame.hasValue = true;
    dodgeFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                  {"columns", dodgeColumns}};
    GrammarPlot dodgePlot;
    dodgePlot.setBackend(plotBackend);
    dodgePlot.resize(420, 320);
    dodgePlot.setSpec(dodgeGraph.outGraphs[0]);
    dodgePlot.setFrame(dodgeFrame);
    dodgePlot.grab();
    check(dodgePlot.error().isEmpty(),
          "ggnative renders dodged bars");

    QJsonArray polarColumns;
    polarColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                    {"values", QJsonArray{1, 1, 1}}});
    polarColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                    {"values", QJsonArray{30, 45, 25}}});
    polarColumns.append(QJsonObject{{"name", "series"}, {"type", "string"},
                                    {"values", QJsonArray{"A", "B", "C"}}});
    PortValue polarFrame;
    polarFrame.kind = PortKind::DataFrame;
    polarFrame.hasValue = true;
    polarFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 3},
                                  {"columns", polarColumns}};
    GrammarPlot polarPlot;
    polarPlot.setBackend(plotBackend);
    polarPlot.resize(420, 320);
    polarPlot.setSpec(polarGraph.outGraphs[0]);
    polarPlot.setFrame(polarFrame);
    const QImage polarImage = polarPlot.grab().toImage();
    GrammarPlot polarCartesianPlot;
    polarCartesianPlot.setBackend(plotBackend);
    polarCartesianPlot.resize(420, 320);
    polarCartesianPlot.setSpec(polarCartesianGraph.outGraphs[0]);
    polarCartesianPlot.setFrame(polarFrame);
    const QImage polarCartesianImage = polarCartesianPlot.grab().toImage();
    check(polarPlot.error().isEmpty() && polarCartesianPlot.error().isEmpty() &&
              !polarImage.isNull() && !polarCartesianImage.isNull() &&
              polarImage != polarCartesianImage,
          "ggnative renders polar wedges");

    GrammarPlot radialPlot;
    radialPlot.setBackend(plotBackend);
    radialPlot.resize(420, 320);
    radialPlot.setSpec(radialGraph.outGraphs[0]);
    radialPlot.setFrame(gradientFacetFrame);
    const QImage radialImage = radialPlot.grab().toImage();
    GrammarPlot radialPolarPlot;
    radialPolarPlot.setBackend(plotBackend);
    radialPolarPlot.resize(420, 320);
    radialPolarPlot.setSpec(radialPolarGraph.outGraphs[0]);
    radialPolarPlot.setFrame(gradientFacetFrame);
    const QImage radialPolarImage = radialPolarPlot.grab().toImage();
    check(radialPlot.error().isEmpty() && radialPolarPlot.error().isEmpty() &&
              !radialImage.isNull() && !radialPolarImage.isNull() &&
              radialImage != radialPolarImage,
          "ggnative renders radial grids, end angles and inner radius");

    GrammarPlot positionCallPlot;
    positionCallPlot.setBackend(plotBackend);
    positionCallPlot.resize(420, 320);
    positionCallPlot.setSpec(positionCallGraph.outGraphs[0]);
    positionCallPlot.setFrame(dodgeFrame);
    const QImage positionCallImage = positionCallPlot.grab().toImage();
    GrammarPlot positionCallBasePlot;
    positionCallBasePlot.setBackend(plotBackend);
    positionCallBasePlot.resize(420, 320);
    positionCallBasePlot.setSpec(positionCallBaseGraph.outGraphs[0]);
    positionCallBasePlot.setFrame(dodgeFrame);
    const QImage positionCallBaseImage =
        positionCallBasePlot.grab().toImage();
    check(positionCallPlot.error().isEmpty() &&
              positionCallBasePlot.error().isEmpty() &&
              !positionCallImage.isNull() && !positionCallBaseImage.isNull() &&
              positionCallImage != positionCallBaseImage,
          "ggnative renders position_dodge and position_jitter calls");

    GrammarPlot positionPlot;
    positionPlot.setBackend(plotBackend);
    positionPlot.resize(420, 320);
    positionPlot.setSpec(positionGraph.outGraphs[0]);
    positionPlot.setFrame(dodgeFrame);
    const QImage positionImage = positionPlot.grab().toImage();
    check(positionPlot.error().isEmpty() && !positionImage.isNull() &&
              positionImage != dodgePlot.grab().toImage(),
          "ggnative renders dodge2 bars with jitterdodge points");

    QJsonArray statLayerColumns;
    statLayerColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                   {"values", QJsonArray{1, 1, 2, 2, 3, 3}}});
    statLayerColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                   {"values", QJsonArray{1, 3, 2, 4, 3, 5}}});
    PortValue statLayerFrame;
    statLayerFrame.kind = PortKind::DataFrame;
    statLayerFrame.hasValue = true;
    statLayerFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                 {"columns", statLayerColumns}};
    GrammarPlot statPlot;
    statPlot.setBackend(plotBackend);
    statPlot.resize(420, 320);
    statPlot.setSpec(statGraph.outGraphs[0]);
    statPlot.setFrame(statLayerFrame);
    const QImage statImage = statPlot.grab().toImage();
    check(statPlot.error().isEmpty() && !statImage.isNull(),
          "ggnative renders independent stat layers");

    QJsonArray afterStatColumns;
    afterStatColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                        {"values", QJsonArray{1, 1.2, 1.4, 1.8, 2,
                                                              2.1, 2.3, 2.6, 2.9, 3,
                                                              3.2, 3.5, 3.8, 4,
                                                              4.2, 4.5, 4.8, 5}}});
    PortValue afterStatFrame;
    afterStatFrame.kind = PortKind::DataFrame;
    afterStatFrame.hasValue = true;
    afterStatFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 18},
                                      {"columns", afterStatColumns}};
    GrammarPlot afterStatTermsPlot;
    afterStatTermsPlot.setBackend(plotBackend);
    afterStatTermsPlot.resize(420, 320);
    afterStatTermsPlot.setSpec(afterStatTermsGraph.outGraphs[0]);
    afterStatTermsPlot.setFrame(afterStatFrame);
    const QImage afterStatTermsImage = afterStatTermsPlot.grab().toImage();
    GrammarPlot afterStatCountPlot;
    afterStatCountPlot.setBackend(plotBackend);
    afterStatCountPlot.resize(420, 320);
    afterStatCountPlot.setSpec(afterStatCountGraph.outGraphs[0]);
    afterStatCountPlot.setFrame(afterStatFrame);
    const QImage afterStatCountImage = afterStatCountPlot.grab().toImage();
    check(afterStatTermsPlot.error().isEmpty() &&
              afterStatCountPlot.error().isEmpty() &&
              !afterStatTermsImage.isNull() && !afterStatCountImage.isNull() &&
              afterStatTermsImage != afterStatCountImage,
          "ggnative renders histogram after_stat(density)");

    QJsonArray afterStatPropColumns;
    afterStatPropColumns.append(QJsonObject{{"name", "category"}, {"type", "float"},
                                            {"values", QJsonArray{1, 1, 1, 1, 1,
                                                                  2, 2, 2, 2, 2}}});
    afterStatPropColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                            {"values", QJsonArray{"A", "A", "B", "B", "B",
                                                                  "A", "A", "A", "B", "B"}}});
    PortValue afterStatPropFrame;
    afterStatPropFrame.kind = PortKind::DataFrame;
    afterStatPropFrame.hasValue = true;
    afterStatPropFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 10},
                                          {"columns", afterStatPropColumns}};
    GrammarPlot afterStatPropPlot;
    afterStatPropPlot.setBackend(plotBackend);
    afterStatPropPlot.resize(420, 320);
    afterStatPropPlot.setSpec(afterStatPropGraph.outGraphs[0]);
    afterStatPropPlot.setFrame(afterStatPropFrame);
    check(afterStatPropPlot.error().isEmpty() &&
              !afterStatPropPlot.grab().toImage().isNull(),
          "ggnative renders bar after_stat(prop)");

    GrammarPlot summaryBinPlot;
    summaryBinPlot.setBackend(plotBackend);
    summaryBinPlot.resize(420, 320);
    summaryBinPlot.setSpec(summaryBinGraph.outGraphs[0]);
    summaryBinPlot.setFrame(statLayerFrame);
    const QImage summaryBinImage = summaryBinPlot.grab().toImage();
    check(summaryBinPlot.error().isEmpty() && !summaryBinImage.isNull() &&
              summaryBinImage != statImage,
          "ggnative renders binned summaries");

    QJsonArray stackColumns;
    stackColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                    {"values", QJsonArray{1, 1, 2, 2}}});
    stackColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                    {"values", QJsonArray{2, 3, 4, 2}}});
    stackColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                    {"values", QJsonArray{"A", "B", "A", "B"}}});
    PortValue stackFrame;
    stackFrame.kind = PortKind::DataFrame;
    stackFrame.hasValue = true;
    stackFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                  {"columns", stackColumns}};
    QJsonArray extensionColumns;
    extensionColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                        {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    extensionColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                        {"values", QJsonArray{2, 4, 3, 5, 4, 6}}});
    extensionColumns.append(QJsonObject{{"name", "xend"}, {"type", "float"},
                                        {"values", QJsonArray{3, 4, 5, 6, 7, 8}}});
    extensionColumns.append(QJsonObject{{"name", "yend"}, {"type", "float"},
                                        {"values", QJsonArray{5, 6, 7, 8, 8, 9}}});
    extensionColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                        {"values", QJsonArray{"A", "A", "A",
                                                              "B", "B", "B"}}});
    PortValue extensionFrame;
    extensionFrame.kind = PortKind::DataFrame;
    extensionFrame.hasValue = true;
    extensionFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                      {"columns", extensionColumns}};
    GrammarPlot extensionPlot;
    extensionPlot.setBackend(plotBackend);
    extensionPlot.resize(460, 340);
    extensionPlot.setSpec(extensionGraph.outGraphs[0]);
    extensionPlot.setFrame(extensionFrame);
    const QImage extensionImage = extensionPlot.grab().toImage();
    GrammarPlot extensionBasePlot;
    extensionBasePlot.setBackend(plotBackend);
    extensionBasePlot.resize(460, 340);
    extensionBasePlot.setSpec(extensionBaseGraph.outGraphs[0]);
    extensionBasePlot.setFrame(extensionFrame);
    const QImage extensionBaseImage = extensionBasePlot.grab().toImage();
    check(extensionPlot.error().isEmpty() && extensionBasePlot.error().isEmpty() &&
              !extensionImage.isNull() && !extensionBaseImage.isNull() &&
              extensionImage != extensionBaseImage,
          "ggnative renders plugin geoms and stats");

    QJsonArray contourColumns;
    QJsonArray contourX, contourY, contourZ;
    for (int y = 1; y <= 6; ++y) {
        for (int x = 1; x <= 6; ++x) {
            contourX.append(x);
            contourY.append(y);
            contourZ.append((x - 3.5) * (x - 3.5) + (y - 3.5) * (y - 3.5));
        }
    }
    contourColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                      {"values", contourX}});
    contourColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                      {"values", contourY}});
    contourColumns.append(QJsonObject{{"name", "z"}, {"type", "float"},
                                      {"values", contourZ}});
    PortValue contourFrame;
    contourFrame.kind = PortKind::DataFrame;
    contourFrame.hasValue = true;
    contourFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 36},
                                    {"columns", contourColumns}};
    QJsonArray functionColumns;
    functionColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                       {"values", QJsonArray{0, 1, 2, 3, 4, 5, 6}}});
    PortValue functionFrame;
    functionFrame.kind = PortKind::DataFrame;
    functionFrame.hasValue = true;
    functionFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 7},
                                     {"columns", functionColumns}};
    GrammarPlot functionPlot;
    functionPlot.setBackend(plotBackend);
    functionPlot.resize(460, 340);
    functionPlot.setSpec(functionGraph.outGraphs[0]);
    functionPlot.setFrame(functionFrame);
    check(functionPlot.error().isEmpty() &&
              !functionPlot.grab().toImage().isNull(),
          "ggnative renders stat_function curves");

    GrammarPlot summary2dPlot;
    summary2dPlot.setBackend(plotBackend);
    summary2dPlot.resize(460, 340);
    summary2dPlot.setSpec(summary2dGraph.outGraphs[0]);
    summary2dPlot.setFrame(contourFrame);
    const QImage summary2dImage = summary2dPlot.grab().toImage();
    check(summary2dPlot.error().isEmpty() && !summary2dImage.isNull(),
          "ggnative renders 2D summaries");

    GrammarPlot summaryHexPlot;
    summaryHexPlot.setBackend(plotBackend);
    summaryHexPlot.resize(460, 340);
    summaryHexPlot.setSpec(summaryHexGraph.outGraphs[0]);
    summaryHexPlot.setFrame(contourFrame);
    const QImage summaryHexImage = summaryHexPlot.grab().toImage();
    check(summaryHexPlot.error().isEmpty() && !summaryHexImage.isNull() &&
              summaryHexImage != summary2dImage,
          "ggnative renders hex summaries");

    QJsonArray uniqueColumns;
    uniqueColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                     {"values", QJsonArray{1, 1, 2, 2, 2, 3}}});
    uniqueColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                     {"values", QJsonArray{2, 2, 4, 4, 4, 3}}});
    PortValue uniqueFrame;
    uniqueFrame.kind = PortKind::DataFrame;
    uniqueFrame.hasValue = true;
    uniqueFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                   {"columns", uniqueColumns}};
    GrammarPlot uniquePlot;
    uniquePlot.setBackend(plotBackend);
    uniquePlot.resize(420, 320);
    uniquePlot.setSpec(uniqueGraph.outGraphs[0]);
    uniquePlot.setFrame(uniqueFrame);
    const QImage uniqueImage = uniquePlot.grab().toImage();
    check(uniquePlot.error().isEmpty() && !uniqueImage.isNull(),
          "ggnative renders unique points");

    GrammarPlot contourPlot;
    contourPlot.setBackend(plotBackend);
    contourPlot.resize(460, 340);
    contourPlot.setSpec(contourGraph.outGraphs[0]);
    contourPlot.setFrame(contourFrame);
    const QImage contourImage = contourPlot.grab().toImage();
    GrammarPlot contourBasePlot;
    contourBasePlot.setBackend(plotBackend);
    contourBasePlot.resize(460, 340);
    contourBasePlot.setSpec(contourBaseGraph.outGraphs[0]);
    contourBasePlot.setFrame(contourFrame);
    const QImage contourBaseImage = contourBasePlot.grab().toImage();
    check(contourPlot.error().isEmpty() && contourBasePlot.error().isEmpty() &&
              !contourImage.isNull() && !contourBaseImage.isNull() &&
              contourImage != contourBaseImage,
          "ggnative renders contour lines");

    GrammarPlot quantilePlot;
    quantilePlot.setBackend(plotBackend);
    quantilePlot.resize(420, 320);
    quantilePlot.setSpec(quantileGraph.outGraphs[0]);
    quantilePlot.setFrame(statLayerFrame);
    const QImage quantileImage = quantilePlot.grab().toImage();
    GrammarPlot quantileBasePlot;
    quantileBasePlot.setBackend(plotBackend);
    quantileBasePlot.resize(420, 320);
    quantileBasePlot.setSpec(quantileBaseGraph.outGraphs[0]);
    quantileBasePlot.setFrame(statLayerFrame);
    const QImage quantileBaseImage = quantileBasePlot.grab().toImage();
    check(quantilePlot.error().isEmpty() && quantileBasePlot.error().isEmpty() &&
              !quantileImage.isNull() && !quantileBaseImage.isNull() &&
              quantileImage != quantileBaseImage,
          "ggnative renders quantile regression lines");

    GrammarPlot stackVjustPlot;
    stackVjustPlot.setBackend(plotBackend);
    stackVjustPlot.resize(420, 320);
    stackVjustPlot.setSpec(stackVjustGraph.outGraphs[0]);
    stackVjustPlot.setFrame(stackFrame);
    const QImage stackVjustImage = stackVjustPlot.grab().toImage();
    check(stackVjustPlot.error().isEmpty() && !stackVjustImage.isNull(),
          "ggnative renders stacked labels with vjust");

    GrammarPlot afterStatPlot;
    afterStatPlot.setBackend(plotBackend);
    afterStatPlot.resize(420, 320);
    afterStatPlot.setSpec(afterStatGraph.outGraphs[0]);
    afterStatPlot.setFrame(statLayerFrame);
    const QImage afterStatImage = afterStatPlot.grab().toImage();
    check(afterStatPlot.error().isEmpty() && !afterStatImage.isNull() &&
              afterStatImage != statImage,
          "ggnative renders after_stat() counts");

    GrammarPlot stackPlot;
    stackPlot.setBackend(plotBackend);
    stackPlot.resize(420, 320);
    stackPlot.setSpec(stackBarGraph.outGraphs[0]);
    stackPlot.setFrame(dodgeFrame);
    stackPlot.grab();
    check(stackPlot.error().isEmpty(),
          "ggnative stacks grouped bars by default");

    GrammarPlot fillPlot;
    fillPlot.setBackend(plotBackend);
    fillPlot.resize(420, 320);
    fillPlot.setSpec(fillBarGraph.outGraphs[0]);
    fillPlot.setFrame(dodgeFrame);
    fillPlot.grab();
    check(fillPlot.error().isEmpty(),
          "ggnative fills grouped bars to a unit scale");

    GrammarPlot flipBarPlot;
    flipBarPlot.setBackend(plotBackend);
    flipBarPlot.resize(420, 320);
    flipBarPlot.setSpec(flipBarGraph.outGraphs[0]);
    flipBarPlot.setFrame(dodgeFrame);
    flipBarPlot.grab();
    check(flipBarPlot.error().isEmpty(),
          "ggnative renders horizontal dodged bars");

    GrammarPlot flipViolinPlot;
    flipViolinPlot.setBackend(plotBackend);
    flipViolinPlot.resize(420, 320);
    flipViolinPlot.setSpec(flipViolinGraph.outGraphs[0]);
    flipViolinPlot.setFrame(boxFrame);
    flipViolinPlot.grab();
    check(flipViolinPlot.error().isEmpty(),
          "ggnative renders horizontal violins");

    GrammarPlot violinPlot;
    violinPlot.setBackend(plotBackend);
    violinPlot.resize(420, 320);
    violinPlot.setSpec(violinGraph.outGraphs[0]);
    violinPlot.setFrame(boxFrame);
    violinPlot.grab();
    check(violinPlot.error().isEmpty(),
          "ggnative renders categorical violins");

    QJsonArray layerAesColumns;
    layerAesColumns.append(QJsonObject{{"name", "value"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    layerAesColumns.append(QJsonObject{{"name", "score"}, {"type", "float"},
                                       {"values", QJsonArray{1, 4, 2, 5, 3, 6}}});
    layerAesColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                       {"values", QJsonArray{"A", "A", "A",
                                                             "B", "B", "B"}}});
    PortValue layerAesFrame;
    layerAesFrame.kind = PortKind::DataFrame;
    layerAesFrame.hasValue = true;
    layerAesFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                     {"columns", layerAesColumns}};
    GrammarPlot layerAesPlot;
    layerAesPlot.setBackend(plotBackend);
    layerAesPlot.resize(420, 320);
    layerAesPlot.setSpec(layerAesGraph.outGraphs[0]);
    layerAesPlot.setFrame(layerAesFrame);
    layerAesPlot.grab();
    check(layerAesPlot.error().isEmpty(),
          "ggnative renders per-layer color mappings");

    QJsonArray layerPositionColumns;
    layerPositionColumns.append(QJsonObject{{"name", "value"}, {"type", "float"},
                                            {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    layerPositionColumns.append(QJsonObject{{"name", "score"}, {"type", "float"},
                                            {"values", QJsonArray{1, 4, 2, 5, 3, 6}}});
    layerPositionColumns.append(QJsonObject{{"name", "alt"}, {"type", "float"},
                                            {"values", QJsonArray{3, 2, 5, 4, 6, 5}}});
    layerPositionColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                            {"values", QJsonArray{"A", "A", "A",
                                                                  "B", "B", "B"}}});
    PortValue layerPositionFrame;
    layerPositionFrame.kind = PortKind::DataFrame;
    layerPositionFrame.hasValue = true;
    layerPositionFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                          {"columns", layerPositionColumns}};
    GrammarPlot layerPositionPlot;
    layerPositionPlot.setBackend(plotBackend);
    layerPositionPlot.resize(420, 320);
    layerPositionPlot.setSpec(layerPositionGraph.outGraphs[0]);
    layerPositionPlot.setFrame(layerPositionFrame);
    const QImage layerPositionImage = layerPositionPlot.grab().toImage();
    GrammarPlot layerPositionBasePlot;
    layerPositionBasePlot.setBackend(plotBackend);
    layerPositionBasePlot.resize(420, 320);
    layerPositionBasePlot.setSpec(layerPositionBaseGraph.outGraphs[0]);
    layerPositionBasePlot.setFrame(layerPositionFrame);
    const QImage layerPositionBaseImage =
        layerPositionBasePlot.grab().toImage();
    check(layerPositionPlot.error().isEmpty() &&
              layerPositionBasePlot.error().isEmpty() &&
              !layerPositionImage.isNull() &&
              !layerPositionBaseImage.isNull() &&
              layerPositionImage != layerPositionBaseImage,
          "ggnative renders per-layer x/y mappings");

    GrammarPlot legendOrderBlocksPlot;
    legendOrderBlocksPlot.setBackend(plotBackend);
    legendOrderBlocksPlot.resize(420, 360);
    legendOrderBlocksPlot.setSpec(legendOrderBlocksGraph.outGraphs[0]);
    legendOrderBlocksPlot.setFrame(layerAesFrame);
    const QImage legendOrderBlocksImage =
        legendOrderBlocksPlot.grab().toImage();
    GrammarPlot legendOrderBlocksBasePlot;
    legendOrderBlocksBasePlot.setBackend(plotBackend);
    legendOrderBlocksBasePlot.resize(420, 360);
    legendOrderBlocksBasePlot.setSpec(legendOrderBlocksBaseGraph.outGraphs[0]);
    legendOrderBlocksBasePlot.setFrame(layerAesFrame);
    const QImage legendOrderBlocksBaseImage =
        legendOrderBlocksBasePlot.grab().toImage();
    check(!legendOrderBlocksImage.isNull() &&
              !legendOrderBlocksBaseImage.isNull() &&
              legendOrderBlocksPlot.error().isEmpty() &&
              legendOrderBlocksBasePlot.error().isEmpty() &&
              legendOrderBlocksImage != legendOrderBlocksBaseImage,
          "ggnative orders and spaces legend blocks");

    GrammarPlot manualScalePlot;
    manualScalePlot.setBackend(plotBackend);
    manualScalePlot.resize(420, 320);
    manualScalePlot.setSpec(manualScaleGraph.outGraphs[0]);
    manualScalePlot.setFrame(layerAesFrame);
    const QImage manualScaleImage = manualScalePlot.grab().toImage();
    GrammarPlot manualScaleBasePlot;
    manualScaleBasePlot.setBackend(plotBackend);
    manualScaleBasePlot.resize(420, 320);
    manualScaleBasePlot.setSpec(manualScaleBaseGraph.outGraphs[0]);
    manualScaleBasePlot.setFrame(layerAesFrame);
    const QImage manualScaleBaseImage = manualScaleBasePlot.grab().toImage();
    check(!manualScaleImage.isNull() && !manualScaleBaseImage.isNull() &&
              manualScalePlot.error().isEmpty() &&
              manualScaleBasePlot.error().isEmpty() &&
              manualScaleImage != manualScaleBaseImage,
          "ggnative applies manual scale values, order and titles");

    GrammarPlot legendOrderPlot;
    legendOrderPlot.setBackend(plotBackend);
    legendOrderPlot.resize(420, 320);
    legendOrderPlot.setSpec(legendOrderGraph.outGraphs[0]);
    legendOrderPlot.setFrame(layerAesFrame);
    legendOrderPlot.grab();
    check(legendOrderPlot.error().isEmpty(),
          "ggnative orders and relabels legend entries");


    QJsonArray segmentColumns;
    segmentColumns.append(QJsonObject{{"name", "x0"}, {"type", "float"},
                                      {"values", QJsonArray{1, 2, 3}}});
    segmentColumns.append(QJsonObject{{"name", "y0"}, {"type", "float"},
                                      {"values", QJsonArray{1, 3, 2}}});
    segmentColumns.append(QJsonObject{{"name", "x1"}, {"type", "float"},
                                      {"values", QJsonArray{4, 5, 6}}});
    segmentColumns.append(QJsonObject{{"name", "y1"}, {"type", "float"},
                                      {"values", QJsonArray{4, 1, 5}}});
    PortValue segmentFrame;
    segmentFrame.kind = PortKind::DataFrame;
    segmentFrame.hasValue = true;
    segmentFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 3},
                                    {"columns", segmentColumns}};
    GrammarPlot segmentPlot;
    segmentPlot.setBackend(plotBackend);
    segmentPlot.resize(420, 320);
    segmentPlot.setSpec(segmentGraph.outGraphs[0]);
    segmentPlot.setFrame(segmentFrame);
    const QImage segmentImage = segmentPlot.grab().toImage();
    check(segmentPlot.error().isEmpty(),
          "ggnative renders segments");

    QJsonArray rectColumns;
    rectColumns.append(QJsonObject{{"name", "xmin"}, {"type", "float"},
                                   {"values", QJsonArray{1, 3}}});
    rectColumns.append(QJsonObject{{"name", "xmax"}, {"type", "float"},
                                   {"values", QJsonArray{2, 4}}});
    rectColumns.append(QJsonObject{{"name", "ymin"}, {"type", "float"},
                                   {"values", QJsonArray{1, 2}}});
    rectColumns.append(QJsonObject{{"name", "ymax"}, {"type", "float"},
                                   {"values", QJsonArray{3, 5}}});
    PortValue rectFrame;
    rectFrame.kind = PortKind::DataFrame;
    rectFrame.hasValue = true;
    rectFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 2},
                                 {"columns", rectColumns}};
    GrammarPlot rectPlot;
    rectPlot.setBackend(plotBackend);
    rectPlot.resize(420, 320);
    rectPlot.setSpec(rectGraph.outGraphs[0]);
    rectPlot.setFrame(rectFrame);
    rectPlot.grab();
    check(rectPlot.error().isEmpty(),
          "ggnative renders rectangles without x/y");

    GrammarPlot segmentLabelPlot;
    segmentLabelPlot.setBackend(plotBackend);
    segmentLabelPlot.resize(420, 320);
    segmentLabelPlot.setSpec(segmentLabelGraph.outGraphs[0]);
    segmentLabelPlot.setFrame(segmentFrame);
    const QImage segmentLabelImage = segmentLabelPlot.grab().toImage();
    check(!segmentLabelImage.isNull() && !segmentImage.isNull() &&
              segmentLabelPlot.error().isEmpty() &&
              segmentLabelImage != segmentImage,
          "ggnative labels connector lines");

    GrammarPlot ablineLabelPlot;
    ablineLabelPlot.setBackend(plotBackend);
    ablineLabelPlot.resize(420, 320);
    ablineLabelPlot.setSpec(ablineLabelGraph.outGraphs[0]);
    ablineLabelPlot.setFrame(gradientFacetFrame);
    const QImage ablineLabelImage = ablineLabelPlot.grab().toImage();
    GrammarPlot ablineBasePlot;
    ablineBasePlot.setBackend(plotBackend);
    ablineBasePlot.resize(420, 320);
    ablineBasePlot.setSpec(ablineGraph.outGraphs[0]);
    ablineBasePlot.setFrame(gradientFacetFrame);
    const QImage ablineBaseImage = ablineBasePlot.grab().toImage();
    check(!ablineLabelImage.isNull() && !ablineBaseImage.isNull() &&
              ablineLabelPlot.error().isEmpty() &&
              ablineBasePlot.error().isEmpty() &&
              ablineLabelImage != ablineBaseImage,
          "ggnative labels reference lines");

    GrammarPlot segmentArrowPlot;
    segmentArrowPlot.setBackend(plotBackend);
    segmentArrowPlot.resize(420, 320);
    segmentArrowPlot.setSpec(segmentArrowGraph.outGraphs[0]);
    segmentArrowPlot.setFrame(segmentFrame);
    const QImage segmentArrowImage = segmentArrowPlot.grab().toImage();
    check(!segmentArrowImage.isNull() && !segmentImage.isNull() &&
              segmentArrowPlot.error().isEmpty() &&
              segmentArrowImage != segmentImage,
          "ggnative draws segment arrowheads");

    GrammarPlot curvePlot;
    curvePlot.setBackend(plotBackend);
    curvePlot.resize(420, 320);
    curvePlot.setSpec(curveGraph.outGraphs[0]);
    curvePlot.setFrame(segmentFrame);
    const QImage curveImage = curvePlot.grab().toImage();
    check(!curveImage.isNull() && !segmentImage.isNull() &&
              curvePlot.error().isEmpty() && curveImage != segmentImage,
          "ggnative renders curved connectors");

    QJsonArray tileColumns;
    tileColumns.append(QJsonObject{{"name", "region"}, {"type", "string"},
                                   {"values", QJsonArray{"A", "A", "B", "B"}}});
    tileColumns.append(QJsonObject{{"name", "year"}, {"type", "string"},
                                   {"values", QJsonArray{"2020", "2021",
                                                         "2020", "2021"}}});
    tileColumns.append(QJsonObject{{"name", "value"}, {"type", "float"},
                                   {"values", QJsonArray{1, 2, 3, 4}}});
    PortValue tileFrame;
    tileFrame.kind = PortKind::DataFrame;
    tileFrame.hasValue = true;
    tileFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                 {"columns", tileColumns}};
    GrammarPlot tilePlot;
    tilePlot.setBackend(plotBackend);
    tilePlot.resize(420, 320);
    tilePlot.setSpec(tileGraph.outGraphs[0]);
    tilePlot.setFrame(tileFrame);
    tilePlot.grab();
    check(tilePlot.error().isEmpty(),
          "ggnative renders categorical heatmaps");

    QJsonArray weightedColumns;
    weightedColumns.append(QJsonObject{{"name", "wage"}, {"type", "float"},
                                       {"values", QJsonArray{1.2, 1.8, 2.1, 2.4,
                                                             2.9, 3.2, 3.6, 4.1}}});
    weightedColumns.append(QJsonObject{{"name", "w"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 1, 3,
                                                             1, 2, 1, 4}}});
    PortValue weightedFrame;
    weightedFrame.kind = PortKind::DataFrame;
    weightedFrame.hasValue = true;
    weightedFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 8},
                                     {"columns", weightedColumns}};
    GrammarPlot coordPlot;
    coordPlot.setBackend(plotBackend);
    coordPlot.resize(420, 320);
    coordPlot.setSpec(coordGraph.outGraphs[0]);
    coordPlot.setFrame(layerAesFrame);
    coordPlot.grab();
    check(coordPlot.error().isEmpty(),
          "ggnative applies coord_cartesian zoom");

    GrammarPlot legendPlot;
    legendPlot.setBackend(plotBackend);
    legendPlot.resize(420, 320);
    legendPlot.setSpec(legendGraph.outGraphs[0]);
    legendPlot.setFrame(layerAesFrame);
    legendPlot.grab();
    check(legendPlot.error().isEmpty(),
          "ggnative renders a titled or hidden legend");

    GrammarPlot insideLegendPlot;
    insideLegendPlot.setBackend(plotBackend);
    insideLegendPlot.resize(460, 340);
    insideLegendPlot.setSpec(insideLegendGraph.outGraphs[0]);
    insideLegendPlot.setFrame(layerAesFrame);
    const QImage insideLegendImage = insideLegendPlot.grab().toImage();
    GrammarPlot insideLegendBasePlot;
    insideLegendBasePlot.setBackend(plotBackend);
    insideLegendBasePlot.resize(460, 340);
    insideLegendBasePlot.setSpec(insideLegendBaseGraph.outGraphs[0]);
    insideLegendBasePlot.setFrame(layerAesFrame);
    const QImage insideLegendBaseImage =
        insideLegendBasePlot.grab().toImage();
    check(insideLegendPlot.error().isEmpty() &&
              insideLegendBasePlot.error().isEmpty() &&
              !insideLegendImage.isNull() &&
              !insideLegendBaseImage.isNull() &&
              insideLegendImage != insideLegendBaseImage,
          "ggnative renders a legend inside the panel");

    GrammarPlot stackedAreaPlot;
    stackedAreaPlot.setBackend(plotBackend);
    stackedAreaPlot.resize(420, 320);
    stackedAreaPlot.setSpec(stackedAreaGraph.outGraphs[0]);
    stackedAreaPlot.setFrame(layerAesFrame);
    stackedAreaPlot.grab();
    check(stackedAreaPlot.error().isEmpty(),
          "ggnative stacks grouped areas");

    GrammarPlot filledAreaPlot;
    filledAreaPlot.setBackend(plotBackend);
    filledAreaPlot.resize(420, 320);
    filledAreaPlot.setSpec(filledAreaGraph.outGraphs[0]);
    filledAreaPlot.setFrame(layerAesFrame);
    filledAreaPlot.grab();
    check(filledAreaPlot.error().isEmpty(),
          "ggnative fills grouped areas");

    GrammarPlot legendBottomPlot;
    legendBottomPlot.setBackend(plotBackend);
    legendBottomPlot.resize(420, 320);
    legendBottomPlot.setSpec(legendBottomGraph.outGraphs[0]);
    legendBottomPlot.setFrame(layerAesFrame);
    legendBottomPlot.grab();
    check(legendBottomPlot.error().isEmpty(),
          "ggnative renders a bottom legend");

    GrammarPlot legendTopPlot;
    legendTopPlot.setBackend(plotBackend);
    legendTopPlot.resize(420, 320);
    legendTopPlot.setSpec(legendTopGraph.outGraphs[0]);
    legendTopPlot.setFrame(layerAesFrame);
    legendTopPlot.grab();
    check(legendTopPlot.error().isEmpty(),
          "ggnative renders a top legend");

    GrammarPlot legendLeftPlot;
    legendLeftPlot.setBackend(plotBackend);
    legendLeftPlot.resize(420, 320);
    legendLeftPlot.setSpec(legendLeftGraph.outGraphs[0]);
    legendLeftPlot.setFrame(layerAesFrame);
    legendLeftPlot.grab();
    check(legendLeftPlot.error().isEmpty(),
          "ggnative renders a left legend");

    GrammarPlot themeTuningPlot;
    themeTuningPlot.setBackend(plotBackend);
    themeTuningPlot.resize(420, 320);
    themeTuningPlot.setSpec(themeTuningGraph.outGraphs[0]);
    themeTuningPlot.setFrame(layerAesFrame);
    const QImage themeTuningImage = themeTuningPlot.grab().toImage();
    GrammarPlot themeBasePlot;
    themeBasePlot.setBackend(plotBackend);
    themeBasePlot.resize(420, 320);
    themeBasePlot.setSpec(themeBaseGraph.outGraphs[0]);
    themeBasePlot.setFrame(layerAesFrame);
    const QImage themeBaseImage = themeBasePlot.grab().toImage();
    check(!themeTuningImage.isNull() && !themeBaseImage.isNull() &&
              themeTuningPlot.error().isEmpty() && themeBasePlot.error().isEmpty() &&
              themeTuningImage != themeBaseImage,
          "ggnative applies theme text sizes and angles");

    GrammarPlot coordCategoricalPlot;
    coordCategoricalPlot.setBackend(plotBackend);
    coordCategoricalPlot.resize(420, 320);
    coordCategoricalPlot.setSpec(coordCategoricalGraph.outGraphs[0]);
    coordCategoricalPlot.setFrame(boxFrame);
    coordCategoricalPlot.grab();
    check(coordCategoricalPlot.error().isEmpty(),
          "ggnative zooms categorical axes with coord_cartesian");

    GrammarPlot weightedPlot;
    weightedPlot.setBackend(plotBackend);
    weightedPlot.resize(420, 320);
    weightedPlot.setSpec(weightedHistogramGraph.outGraphs[0]);
    weightedPlot.setFrame(weightedFrame);
    weightedPlot.grab();
    check(weightedPlot.error().isEmpty(),
          "ggnative renders weighted histograms");

    QJsonArray statColumns;
    statColumns.append(QJsonObject{{"name", "wage"}, {"type", "float"},
                                   {"values", QJsonArray{1.2, 1.8, 2.1, 2.4,
                                                         2.9, 3.2, 3.6, 4.1,
                                                         4.4, 5.0, 5.7, 6.3}}});
    PortValue statFrame;
    statFrame.kind = PortKind::DataFrame;
    statFrame.hasValue = true;
    statFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 12},
                                 {"columns", statColumns}};
    GrammarPlot histogramPlot;
    histogramPlot.setBackend(plotBackend);
    histogramPlot.resize(420, 320);
    histogramPlot.setSpec(histogramGraph.outGraphs[0]);
    histogramPlot.setFrame(statFrame);
    histogramPlot.grab();
    check(histogramPlot.error().isEmpty(),
          "ggnative renders histograms without y");

    QJsonArray edgeColumns;
    edgeColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                   {"values", QJsonArray{0, 1, 2, 3}}});
    PortValue edgeFrame;
    edgeFrame.kind = PortKind::DataFrame;
    edgeFrame.hasValue = true;
    edgeFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                 {"columns", edgeColumns}};
    GrammarPlot closedLeftPlot;
    closedLeftPlot.setBackend(plotBackend);
    closedLeftPlot.resize(420, 320);
    closedLeftPlot.setSpec(closedLeftGraph.outGraphs[0]);
    closedLeftPlot.setFrame(edgeFrame);
    const QImage closedLeftImage = closedLeftPlot.grab().toImage();
    GrammarPlot closedRightPlot;
    closedRightPlot.setBackend(plotBackend);
    closedRightPlot.resize(420, 320);
    closedRightPlot.setSpec(closedRightGraph.outGraphs[0]);
    closedRightPlot.setFrame(edgeFrame);
    const QImage closedRightImage = closedRightPlot.grab().toImage();
    check(!closedLeftImage.isNull() && !closedRightImage.isNull() &&
              closedLeftPlot.error().isEmpty() &&
              closedRightPlot.error().isEmpty() &&
              closedLeftImage != closedRightImage,
          "ggnative shifts counts for right-closed bins");

    GrammarPlot discreteXPlot;
    discreteXPlot.setBackend(plotBackend);
    discreteXPlot.resize(420, 320);
    discreteXPlot.setSpec(discreteScaleGraph.outGraphs[0]);
    discreteXPlot.setFrame(dodgeFrame);
    discreteXPlot.grab();
    check(discreteXPlot.error().isEmpty(),
          "ggnative applies discrete x limits and labels");

    GrammarPlot colorScalePlot;
    colorScalePlot.setBackend(plotBackend);
    colorScalePlot.resize(420, 320);
    colorScalePlot.setSpec(colorScaleGraph.outGraphs[0]);
    colorScalePlot.setFrame(dodgeFrame);
    colorScalePlot.grab();
    check(colorScalePlot.error().isEmpty(),
          "ggnative applies discrete color limits and labels");

    GrammarPlot yDiscretePlot;
    yDiscretePlot.setBackend(plotBackend);
    yDiscretePlot.resize(420, 320);
    yDiscretePlot.setSpec(yDiscreteGraph.outGraphs[0]);
    yDiscretePlot.setFrame(tileFrame);
    yDiscretePlot.grab();
    check(yDiscretePlot.error().isEmpty(),
          "ggnative applies discrete y limits and labels");

    GrammarPlot stackHistogramPlot;
    stackHistogramPlot.setBackend(plotBackend);
    stackHistogramPlot.resize(420, 320);
    stackHistogramPlot.setSpec(stackHistogramGraph.outGraphs[0]);
    stackHistogramPlot.setFrame(dodgeFrame);
    stackHistogramPlot.grab();
    check(stackHistogramPlot.error().isEmpty(),
          "ggnative stacks grouped histograms");

    GrammarPlot fillHistogramPlot;
    fillHistogramPlot.setBackend(plotBackend);
    fillHistogramPlot.resize(420, 320);
    fillHistogramPlot.setSpec(fillHistogramGraph.outGraphs[0]);
    fillHistogramPlot.setFrame(dodgeFrame);
    fillHistogramPlot.grab();
    check(fillHistogramPlot.error().isEmpty(),
          "ggnative fills grouped histograms");

    GrammarPlot dodgeHistogramPlot;
    dodgeHistogramPlot.setBackend(plotBackend);
    dodgeHistogramPlot.resize(420, 320);
    dodgeHistogramPlot.setSpec(dodgeHistogramGraph.outGraphs[0]);
    dodgeHistogramPlot.setFrame(dodgeFrame);
    dodgeHistogramPlot.grab();
    check(dodgeHistogramPlot.error().isEmpty(),
          "ggnative dodges grouped histograms");

    QJsonArray spokeColumns;
    spokeColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                    {"values", QJsonArray{1, 2, 3, 4}}});
    spokeColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                    {"values", QJsonArray{1, 2, 1, 2}}});
    spokeColumns.append(QJsonObject{{"name", "angle"}, {"type", "float"},
                                    {"values", QJsonArray{0, 1.5708, 3.1416,
                                                          0}}});
    spokeColumns.append(QJsonObject{{"name", "radius"}, {"type", "float"},
                                    {"values", QJsonArray{1, 1, 1, 2}}});
    PortValue spokeFrame;
    spokeFrame.kind = PortKind::DataFrame;
    spokeFrame.hasValue = true;
    spokeFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                  {"columns", spokeColumns}};
    GrammarPlot spokePlot;
    spokePlot.setBackend(plotBackend);
    spokePlot.resize(420, 320);
    spokePlot.setSpec(spokeGraph.outGraphs[0]);
    spokePlot.setFrame(spokeFrame);
    const QImage spokeImage = spokePlot.grab().toImage();
    GrammarPlot spokeBasePlot;
    spokeBasePlot.setBackend(plotBackend);
    spokeBasePlot.resize(420, 320);
    spokeBasePlot.setSpec(spokeBaseGraph.outGraphs[0]);
    spokeBasePlot.setFrame(spokeFrame);
    const QImage spokeBaseImage = spokeBasePlot.grab().toImage();
    check(!spokeImage.isNull() && !spokeBaseImage.isNull() &&
              spokePlot.error().isEmpty() && spokeBasePlot.error().isEmpty() &&
              spokeImage != spokeBaseImage,
          "ggnative renders spokes");

    GrammarPlot filledPlot;
    filledPlot.setBackend(plotBackend);
    filledPlot.resize(420, 320);
    filledPlot.setSpec(filledGraph.outGraphs[0]);
    filledPlot.setFrame(gradientFacetFrame);
    const QImage filledImage = filledPlot.grab().toImage();
    GrammarPlot filledBasePlot;
    filledBasePlot.setBackend(plotBackend);
    filledBasePlot.resize(420, 320);
    filledBasePlot.setSpec(filledBaseGraph.outGraphs[0]);
    filledBasePlot.setFrame(gradientFacetFrame);
    const QImage filledBaseImage = filledBasePlot.grab().toImage();
    check(!filledImage.isNull() && !filledBaseImage.isNull() &&
              filledPlot.error().isEmpty() && filledBasePlot.error().isEmpty() &&
              filledImage != filledBaseImage,
          "ggnative renders filled density contours");

    GrammarPlot density2dPlot;
    density2dPlot.setBackend(plotBackend);
    density2dPlot.resize(420, 320);
    density2dPlot.setSpec(density2dGraph.outGraphs[0]);
    density2dPlot.setFrame(gradientFacetFrame);
    const QImage density2dImage = density2dPlot.grab().toImage();
    GrammarPlot density2dBasePlot;
    density2dBasePlot.setBackend(plotBackend);
    density2dBasePlot.resize(420, 320);
    density2dBasePlot.setSpec(density2dBaseGraph.outGraphs[0]);
    density2dBasePlot.setFrame(gradientFacetFrame);
    const QImage density2dBaseImage = density2dBasePlot.grab().toImage();
    QJsonArray decimalColumns;
    decimalColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                      {"values", QJsonArray{1996.50, 1997.25,
                                                            1998.75}}});
    decimalColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                      {"values", QJsonArray{1, 2, 3}}});
    PortValue decimalFrame;
    decimalFrame.kind = PortKind::DataFrame;
    decimalFrame.hasValue = true;
    decimalFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 3},
                                    {"columns", decimalColumns}};
    GrammarPlot binnedDecimalPlot;
    binnedDecimalPlot.setBackend(plotBackend);
    binnedDecimalPlot.resize(420, 320);
    binnedDecimalPlot.setSpec(binnedDecimalGraph.outGraphs[0]);
    binnedDecimalPlot.setFrame(decimalFrame);
    const QImage binnedDecimalImage = binnedDecimalPlot.grab().toImage();
    GrammarPlot binnedDecimalBasePlot;
    binnedDecimalBasePlot.setBackend(plotBackend);
    binnedDecimalBasePlot.resize(420, 320);
    binnedDecimalBasePlot.setSpec(binnedDecimalBaseGraph.outGraphs[0]);
    binnedDecimalBasePlot.setFrame(decimalFrame);
    const QImage binnedDecimalBaseImage = binnedDecimalBasePlot.grab().toImage();
    check(!binnedDecimalImage.isNull() && !binnedDecimalBaseImage.isNull() &&
              binnedDecimalPlot.error().isEmpty() &&
              binnedDecimalBasePlot.error().isEmpty() &&
              binnedDecimalImage != binnedDecimalBaseImage,
          "ggnative formats decimal-year axes as dates");

    QJsonArray repelColumns;
    repelColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                    {"values", QJsonArray{1, 1.1, 1.2, 1.15, 2, 2.1, 3}}});
    repelColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                    {"values", QJsonArray{2, 2.05, 1.95, 2.1, 3, 3.05, 4}}});
    repelColumns.append(QJsonObject{{"name", "lab"}, {"type", "string"},
                                    {"values", QJsonArray{"1", "2", "3", "4",
                                                          "5", "6", "7"}}});
    PortValue repelFrame;
    repelFrame.kind = PortKind::DataFrame;
    repelFrame.hasValue = true;
    repelFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 7},
                                  {"columns", repelColumns}};
    GrammarPlot repelPlot;
    repelPlot.setBackend(plotBackend);
    repelPlot.resize(460, 340);
    repelPlot.setSpec(repelGraph.outGraphs[0]);
    repelPlot.setFrame(repelFrame);
    const QImage repelImage = repelPlot.grab().toImage();
    GrammarPlot repelBasePlot;
    repelBasePlot.setBackend(plotBackend);
    repelBasePlot.resize(460, 340);
    repelBasePlot.setSpec(repelBaseGraph.outGraphs[0]);
    repelBasePlot.setFrame(repelFrame);
    const QImage repelBaseImage = repelBasePlot.grab().toImage();
    check(repelPlot.error().isEmpty() && repelBasePlot.error().isEmpty() &&
              !repelImage.isNull() && !repelBaseImage.isNull() &&
              repelImage != repelBaseImage,
          "ggnative repels overlapping text labels");

    QJsonArray mapColumns;
    mapColumns.append(QJsonObject{{"name", "region"}, {"type", "int"},
                                  {"values", QJsonArray{1, 1, 1, 1, 2, 2, 2, 2}}});
    mapColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                  {"values", QJsonArray{0, 1, 1, 0, 2, 3, 3, 2}}});
    mapColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                  {"values", QJsonArray{0, 0, 1, 1, 0, 0, 1, 1}}});
    mapColumns.append(QJsonObject{{"name", "value"}, {"type", "float"},
                                  {"values", QJsonArray{10, 10, 10, 10, 20, 20, 20, 20}}});
    PortValue mapFrame;
    mapFrame.kind = PortKind::DataFrame;
    mapFrame.hasValue = true;
    mapFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 8},
                                {"columns", mapColumns}};
    QJsonArray coordTransColumns;
    coordTransColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                         {"values", QJsonArray{1, 2, 3, 4}}});
    coordTransColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                         {"values", QJsonArray{1, 10, 100, 1000}}});
    PortValue coordTransFrame;
    coordTransFrame.kind = PortKind::DataFrame;
    coordTransFrame.hasValue = true;
    coordTransFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                       {"columns", coordTransColumns}};
    GrammarPlot coordTransPlot;
    coordTransPlot.setBackend(plotBackend);
    coordTransPlot.resize(480, 360);
    coordTransPlot.setSpec(postCoordTransGraph.outGraphs[0]);
    coordTransPlot.setFrame(coordTransFrame);
    check(coordTransPlot.error().isEmpty() &&
              !coordTransPlot.grab().toImage().isNull(),
          "ggnative renders post-stat coord_trans");

    GrammarPlot sfPlot;
    sfPlot.setBackend(plotBackend);
    sfPlot.resize(480, 360);
    sfPlot.setSpec(sfGraph.outGraphs[0]);
    sfPlot.setFrame(mapFrame);
    GrammarPlot mapPlot;
    mapPlot.setBackend(plotBackend);
    mapPlot.resize(480, 360);
    mapPlot.setSpec(mapGraph.outGraphs[0]);
    mapPlot.setFrame(mapFrame);
    check(sfPlot.error().isEmpty() && mapPlot.error().isEmpty() &&
              !sfPlot.grab().toImage().isNull() &&
              !mapPlot.grab().toImage().isNull() &&
              sfPlot.grab().toImage() != mapPlot.grab().toImage(),
          "ggnative renders polygon, sf and map geoms");

    QJsonArray qqColumns;
    qqColumns.append(QJsonObject{{"name", "value"}, {"type", "float"},
                                 {"values", QJsonArray{-1.2, -0.7, -0.3, 0.0,
                                                       0.2, 0.6, 1.0, 1.6}}});
    PortValue qqFrame;
    qqFrame.kind = PortKind::DataFrame;
    qqFrame.hasValue = true;
    qqFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 8},
                               {"columns", qqColumns}};
    GrammarPlot qqPlot;
    qqPlot.setBackend(plotBackend);
    qqPlot.resize(460, 340);
    qqPlot.setSpec(qqGraph.outGraphs[0]);
    qqPlot.setFrame(qqFrame);
    check(qqPlot.error().isEmpty() && !qqPlot.grab().toImage().isNull(),
          "ggnative renders quantum-quantile layers");

    QJsonArray gridColumns;
    gridColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                   {"values", QJsonArray{0, 1, 2, 0, 1, 2, 0, 1, 2}}});
    gridColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                   {"values", QJsonArray{0, 0, 0, 1, 1, 1, 2, 2, 2}}});
    gridColumns.append(QJsonObject{{"name", "z"}, {"type", "float"},
                                   {"values", QJsonArray{1, 2, 3, 2, 4, 2, 3, 2, 1}}});
    gridColumns.append(QJsonObject{{"name", "lab"}, {"type", "int"},
                                   {"values", QJsonArray{1, 2, 3, 4, 5, 6, 7, 8, 9}}});
    PortValue gridFrame;
    gridFrame.kind = PortKind::DataFrame;
    gridFrame.hasValue = true;
    gridFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 9},
                                 {"columns", gridColumns}};
    GrammarPlot rasterPlot;
    rasterPlot.setBackend(plotBackend);
    rasterPlot.resize(460, 340);
    rasterPlot.setSpec(rasterGraph.outGraphs[0]);
    rasterPlot.setFrame(gridFrame);
    GrammarPlot contourFilledPlot;
    contourFilledPlot.setBackend(plotBackend);
    contourFilledPlot.resize(460, 340);
    contourFilledPlot.setSpec(contourFilledGraph.outGraphs[0]);
    contourFilledPlot.setFrame(gridFrame);
    check(rasterPlot.error().isEmpty() &&
              contourFilledPlot.error().isEmpty() &&
              !rasterPlot.grab().toImage().isNull() &&
              !contourFilledPlot.grab().toImage().isNull() &&
              rasterPlot.grab().toImage() !=
                  contourFilledPlot.grab().toImage(),
          "ggnative renders raster and filled contours");

    QJsonArray countColumns;
    countColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                    {"values", QJsonArray{1, 1, 1, 2, 2, 3}}});
    countColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                    {"values", QJsonArray{1, 1, 1, 2, 2, 3}}});
    countColumns.append(QJsonObject{{"name", "lab"}, {"type", "int"},
                                    {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    PortValue countFrame;
    countFrame.kind = PortKind::DataFrame;
    countFrame.hasValue = true;
    countFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                  {"columns", countColumns}};
    GrammarPlot countPlot;
    countPlot.setBackend(plotBackend);
    countPlot.resize(460, 340);
    countPlot.setSpec(countGraph.outGraphs[0]);
    countPlot.setFrame(countFrame);
    GrammarPlot labelRepelPlot;
    labelRepelPlot.setBackend(plotBackend);
    labelRepelPlot.resize(460, 340);
    labelRepelPlot.setSpec(labelRepelGraph.outGraphs[0]);
    labelRepelPlot.setFrame(countFrame);
    GrammarPlot blankPlot;
    blankPlot.setBackend(plotBackend);
    blankPlot.resize(460, 340);
    blankPlot.setSpec(blankGraph.outGraphs[0]);
    blankPlot.setFrame(countFrame);
    GrammarPlot logTicksPlot;
    logTicksPlot.setBackend(plotBackend);
    logTicksPlot.resize(460, 340);
    logTicksPlot.setSpec(logTicksGraph.outGraphs[0]);
    logTicksPlot.setFrame(countFrame);
    check(countPlot.error().isEmpty() &&
              labelRepelPlot.error().isEmpty() &&
              blankPlot.error().isEmpty() &&
              logTicksPlot.error().isEmpty() &&
              !countPlot.grab().toImage().isNull() &&
              !labelRepelPlot.grab().toImage().isNull() &&
              !blankPlot.grab().toImage().isNull() &&
              !logTicksPlot.grab().toImage().isNull(),
          "ggnative renders count, label repel, blank and log ticks");

    GrammarPlot annotatePlot;
    annotatePlot.setBackend(plotBackend);
    annotatePlot.resize(460, 340);
    annotatePlot.setSpec(annotateGraph.outGraphs[0]);
    annotatePlot.setFrame(gradientFacetFrame);
    const QImage annotateImage = annotatePlot.grab().toImage();
    GrammarPlot annotateBasePlot;
    annotateBasePlot.setBackend(plotBackend);
    annotateBasePlot.resize(460, 340);
    annotateBasePlot.setSpec(annotateBaseGraph.outGraphs[0]);
    annotateBasePlot.setFrame(gradientFacetFrame);
    const QImage annotateBaseImage = annotateBasePlot.grab().toImage();
    check(annotatePlot.error().isEmpty() && annotateBasePlot.error().isEmpty() &&
              !annotateImage.isNull() && !annotateBaseImage.isNull() &&
              annotateImage != annotateBaseImage,
          "ggnative renders annotate() layers");

    GrammarPlot sqrtPlot;
    sqrtPlot.setBackend(plotBackend);
    sqrtPlot.resize(420, 320);
    sqrtPlot.setSpec(sqrtGraph.outGraphs[0]);
    sqrtPlot.setFrame(gradientFacetFrame);
    const QImage sqrtImage = sqrtPlot.grab().toImage();
    check(!sqrtImage.isNull() && !density2dBaseImage.isNull() &&
              sqrtPlot.error().isEmpty() && sqrtImage != density2dBaseImage,
          "ggnative applies sqrt transforms");

    QJsonArray identityColumns;
    identityColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 3, 4}}});
    identityColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                       {"values", QJsonArray{2, 4, 3, 5}}});
    identityColumns.append(QJsonObject{{"name", "color"}, {"type", "string"},
                                       {"values", QJsonArray{
                                           "#e15759", "#4e79a7",
                                           "#59a14f", "#f28e2b"}}});
    PortValue identityFrame;
    identityFrame.kind = PortKind::DataFrame;
    identityFrame.hasValue = true;
    identityFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                     {"columns", identityColumns}};
    GrammarPlot identityPlot;
    identityPlot.setBackend(plotBackend);
    identityPlot.resize(420, 320);
    identityPlot.setSpec(semanticsGraph.outGraphs[0]);
    identityPlot.setFrame(identityFrame);
    const QImage identityImage = identityPlot.grab().toImage();
    check(!identityImage.isNull() && identityPlot.error().isEmpty(),
          "ggnative renders identity color scales");

    QJsonArray manualColumns;
    manualColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                     {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    manualColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                     {"values", QJsonArray{2, 4, 3, 6, 5, 7}}});
    manualColumns.append(QJsonObject{{"name", "group"}, {"type", "float"},
                                     {"values", QJsonArray{1, 2, 1, 2, 1, 2}}});
    manualColumns.append(QJsonObject{{"name", "weight"}, {"type", "float"},
                                     {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    PortValue manualFrame;
    manualFrame.kind = PortKind::DataFrame;
    manualFrame.hasValue = true;
    manualFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                   {"columns", manualColumns}};
    QJsonArray extensionScaleColumns;
    extensionScaleColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                             {"values", QJsonArray{-8, -4, -1, 0, 1, 4, 8}}});
    extensionScaleColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                             {"values", QJsonArray{2, 3, 4, 5, 4, 3, 2}}});
    extensionScaleColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                             {"values", QJsonArray{"A", "A", "A", "A",
                                                                   "B", "B", "B"}}});
    PortValue extensionScaleFrame;
    extensionScaleFrame.kind = PortKind::DataFrame;
    extensionScaleFrame.hasValue = true;
    extensionScaleFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 7},
                                           {"columns", extensionScaleColumns}};
    QJsonArray percentColumns;
    percentColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                      {"values", QJsonArray{1, 2, 3, 4}}});
    percentColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                      {"values", QJsonArray{0.12, 0.34, 0.58, 0.91}}});
    PortValue percentFrame;
    percentFrame.kind = PortKind::DataFrame;
    percentFrame.hasValue = true;
    percentFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                    {"columns", percentColumns}};
    QJsonArray statPipelineColumns;
    statPipelineColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                           {"values", QJsonArray{1, 2, 3, 4, 1, 2, 3, 4}}});
    statPipelineColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                           {"values", QJsonArray{2, 4, 3, 7, 4, 5, 7, 9}}});
    statPipelineColumns.append(QJsonObject{{"name", "group"}, {"type", "string"},
                                           {"values", QJsonArray{"A", "A", "A", "A",
                                                                 "B", "B", "B", "B"}}});
    PortValue statPipelineFrame;
    statPipelineFrame.kind = PortKind::DataFrame;
    statPipelineFrame.hasValue = true;
    statPipelineFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 8},
                                         {"columns", statPipelineColumns}};
    GrammarPlot statPipelinePlot;
    statPipelinePlot.setBackend(plotBackend);
    statPipelinePlot.resize(460, 340);
    statPipelinePlot.setSpec(statPipelineGraph.outGraphs[0]);
    statPipelinePlot.setFrame(statPipelineFrame);
    const QImage statPipelineImage = statPipelinePlot.grab().toImage();
    GrammarPlot statPipelineBasePlot;
    statPipelineBasePlot.setBackend(plotBackend);
    statPipelineBasePlot.resize(460, 340);
    statPipelineBasePlot.setSpec(statPipelineBaseGraph.outGraphs[0]);
    statPipelineBasePlot.setFrame(statPipelineFrame);
    const QImage statPipelineBaseImage =
        statPipelineBasePlot.grab().toImage();
    check(statPipelinePlot.error().isEmpty() &&
              statPipelineBasePlot.error().isEmpty() &&
              !statPipelineImage.isNull() && !statPipelineBaseImage.isNull() &&
              statPipelineImage != statPipelineBaseImage,
          "ggnative renders extension stat columns through after_stat");

    QJsonArray discreteScaleColumns;
    discreteScaleColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                            {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    discreteScaleColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                            {"values", QJsonArray{2, 4, 3, 5, 4, 6}}});
    discreteScaleColumns.append(QJsonObject{{"name", "group"}, {"type", "float"},
                                            {"values", QJsonArray{1, 2, 3, 1, 2, 3}}});
    PortValue discreteScaleFrame;
    discreteScaleFrame.kind = PortKind::DataFrame;
    discreteScaleFrame.hasValue = true;
    discreteScaleFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                          {"columns", discreteScaleColumns}};
    GrammarPlot extScaleDiscPlot;
    extScaleDiscPlot.setBackend(plotBackend);
    extScaleDiscPlot.resize(460, 340);
    extScaleDiscPlot.setSpec(discreteScaleExtensionGraph.outGraphs[0]);
    extScaleDiscPlot.setFrame(discreteScaleFrame);
    const QImage extScaleDiscImage = extScaleDiscPlot.grab().toImage();
    GrammarPlot extScaleDiscBasePlot;
    extScaleDiscBasePlot.setBackend(plotBackend);
    extScaleDiscBasePlot.resize(460, 340);
    extScaleDiscBasePlot.setSpec(discreteScaleBaseGraph.outGraphs[0]);
    extScaleDiscBasePlot.setFrame(discreteScaleFrame);
    const QImage extScaleDiscBaseImage =
        extScaleDiscBasePlot.grab().toImage();
    check(extScaleDiscPlot.error().isEmpty() &&
              extScaleDiscBasePlot.error().isEmpty() &&
              !extScaleDiscImage.isNull() &&
              !extScaleDiscBaseImage.isNull() &&
              extScaleDiscImage != extScaleDiscBaseImage,
          "ggnative renders discrete scale extensions");

    GrammarPlot scaleExtensionBreaksPlot;
    scaleExtensionBreaksPlot.setBackend(plotBackend);
    scaleExtensionBreaksPlot.resize(460, 340);
    scaleExtensionBreaksPlot.setSpec(
        scaleExtensionBreaksGraph.outGraphs[0]);
    scaleExtensionBreaksPlot.setFrame(percentFrame);
    check(scaleExtensionBreaksPlot.error().isEmpty() &&
              !scaleExtensionBreaksPlot.grab().toImage().isNull(),
          "ggnative renders extension scale breaks and labels");

    QJsonArray axisGuideColumns;
    axisGuideColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                        {"values", QJsonArray{1, 2, 3}}});
    axisGuideColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                        {"values", QJsonArray{4, 6, 5}}});
    PortValue axisGuideFrame;
    axisGuideFrame.kind = PortKind::DataFrame;
    axisGuideFrame.hasValue = true;
    axisGuideFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 3},
                                      {"columns", axisGuideColumns}};
    GrammarPlot binsGuidePlot;
    binsGuidePlot.setBackend(plotBackend);
    binsGuidePlot.resize(460, 340);
    binsGuidePlot.setSpec(binsGuideGraph.outGraphs[0]);
    binsGuidePlot.setFrame(gradientFacetFrame);
    const QImage binsGuideImage = binsGuidePlot.grab().toImage();
    GrammarPlot binsGuideStepsPlot;
    binsGuideStepsPlot.setBackend(plotBackend);
    binsGuideStepsPlot.resize(460, 340);
    binsGuideStepsPlot.setSpec(stepGuideGraph.outGraphs[0]);
    binsGuideStepsPlot.setFrame(gradientFacetFrame);
    const QImage binsGuideStepsImage =
        binsGuideStepsPlot.grab().toImage();
    check(binsGuidePlot.error().isEmpty() &&
              !binsGuideImage.isNull() &&
              !binsGuideStepsImage.isNull() &&
              binsGuideImage != binsGuideStepsImage,
          "ggnative renders binned guides with interval labels");

    GrammarPlot stepGuidePlot;
    stepGuidePlot.setBackend(plotBackend);
    stepGuidePlot.resize(460, 340);
    stepGuidePlot.setSpec(stepGuideGraph.outGraphs[0]);
    stepGuidePlot.setFrame(gradientFacetFrame);
    check(stepGuidePlot.error().isEmpty() &&
              !stepGuidePlot.grab().toImage().isNull(),
          "ggnative renders stepped colour guides");

    GrammarPlot axisGuidePlot;
    axisGuidePlot.setBackend(plotBackend);
    axisGuidePlot.resize(460, 340);
    axisGuidePlot.setSpec(axisGuideGraph.outGraphs[0]);
    axisGuidePlot.setFrame(axisGuideFrame);
    const QImage axisGuideImage = axisGuidePlot.grab().toImage();
    GrammarPlot axisGuideBasePlot;
    axisGuideBasePlot.setBackend(plotBackend);
    axisGuideBasePlot.resize(460, 340);
    axisGuideBasePlot.setSpec(axisGuideBaseGraph.outGraphs[0]);
    axisGuideBasePlot.setFrame(axisGuideFrame);
    const QImage axisGuideBaseImage = axisGuideBasePlot.grab().toImage();
    check(axisGuidePlot.error().isEmpty() &&
              axisGuideBasePlot.error().isEmpty() &&
              !axisGuideImage.isNull() && !axisGuideBaseImage.isNull() &&
              axisGuideImage != axisGuideBaseImage,
          "ggnative applies guide_axis angle and hidden axes");

    QJsonArray identityScaleColumns;
    identityScaleColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                            {"values", QJsonArray{1, 2, 3, 4, 5}}});
    identityScaleColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                            {"values", QJsonArray{2, 4, 3, 6, 5}}});
    identityScaleColumns.append(QJsonObject{{"name", "size"}, {"type", "float"},
                                            {"values", QJsonArray{6, 10, 8, 14, 7}}});
    identityScaleColumns.append(QJsonObject{{"name", "alpha"}, {"type", "float"},
                                            {"values", QJsonArray{0.35, 0.55, 0.75, 0.9, 0.65}}});
    identityScaleColumns.append(QJsonObject{{"name", "linewidth"}, {"type", "float"},
                                            {"values", QJsonArray{1, 1.5, 2, 2.5, 1.2}}});
    PortValue identityScaleFrame;
    identityScaleFrame.kind = PortKind::DataFrame;
    identityScaleFrame.hasValue = true;
    identityScaleFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 5},
                                          {"columns", identityScaleColumns}};
    GrammarPlot identityScalesPlot;
    identityScalesPlot.setBackend(plotBackend);
    identityScalesPlot.resize(460, 340);
    identityScalesPlot.setSpec(identityScalesGraph.outGraphs[0]);
    identityScalesPlot.setFrame(identityScaleFrame);
    check(identityScalesPlot.error().isEmpty() &&
              !identityScalesPlot.grab().toImage().isNull(),
          "ggnative renders size/alpha/linewidth identity scales");

    GrammarPlot scaleGuidePlot;
    scaleGuidePlot.setBackend(plotBackend);
    scaleGuidePlot.resize(460, 340);
    scaleGuidePlot.setSpec(scaleGuideGraph.outGraphs[0]);
    scaleGuidePlot.setFrame(gradientFacetFrame);
    const QImage scaleGuideImage = scaleGuidePlot.grab().toImage();
    GrammarPlot scaleGuideBasePlot;
    scaleGuideBasePlot.setBackend(plotBackend);
    scaleGuideBasePlot.resize(460, 340);
    scaleGuideBasePlot.setSpec(scaleGuideBaseGraph.outGraphs[0]);
    scaleGuideBasePlot.setFrame(gradientFacetFrame);
    const QImage scaleGuideBaseImage =
        scaleGuideBasePlot.grab().toImage();
    check(scaleGuidePlot.error().isEmpty() &&
              scaleGuideBasePlot.error().isEmpty() &&
              !scaleGuideImage.isNull() && !scaleGuideBaseImage.isNull() &&
              scaleGuideImage != scaleGuideBaseImage,
          "ggnative applies guide per scale");

    GrammarPlot extensionScalesPlot;
    extensionScalesPlot.setBackend(plotBackend);
    extensionScalesPlot.resize(460, 340);
    extensionScalesPlot.setSpec(extensionScalesGraph.outGraphs[0]);
    extensionScalesPlot.setFrame(extensionScaleFrame);
    const QImage extensionScalesImage = extensionScalesPlot.grab().toImage();
    check(extensionScalesPlot.error().isEmpty() &&
              !extensionScalesImage.isNull(),
          "ggnative renders plugin transforms and palettes");

    GrammarPlot manualScalesPlot;
    manualScalesPlot.setBackend(plotBackend);
    manualScalesPlot.resize(460, 340);
    manualScalesPlot.setSpec(manualScalesGraph.outGraphs[0]);
    manualScalesPlot.setFrame(manualFrame);
    const QImage manualScalesImage = manualScalesPlot.grab().toImage();
    check(!manualScalesImage.isNull() &&
              manualScalesPlot.error().isEmpty(),
          "ggnative renders manual shape/linetype and size-area scales");

    GrammarPlot moreTransformsPlot;
    moreTransformsPlot.setBackend(plotBackend);
    moreTransformsPlot.resize(420, 320);
    moreTransformsPlot.setSpec(moreTransformsGraph.outGraphs[0]);
    moreTransformsPlot.setFrame(gradientFacetFrame);
    const QImage moreTransformsImage = moreTransformsPlot.grab().toImage();
    check(!moreTransformsImage.isNull() &&
              moreTransformsPlot.error().isEmpty() &&
              moreTransformsImage != sqrtImage,
          "ggnative applies log2 and ln transforms");

    QJsonArray timeColumns;
    timeColumns.append(QJsonObject{{"name", "t"}, {"type", "float"},
                                   {"values", QJsonArray{0, 28800, 57600, 86400}}});
    timeColumns.append(QJsonObject{{"name", "d"}, {"type", "float"},
                                   {"values", QJsonArray{2023.999, 2024.0,
                                                         2024.001, 2024.002}}});
    PortValue timeFrame;
    timeFrame.kind = PortKind::DataFrame;
    timeFrame.hasValue = true;
    timeFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                 {"columns", timeColumns}};
    GrammarPlot timeScalesPlot;
    timeScalesPlot.setBackend(plotBackend);
    timeScalesPlot.resize(460, 340);
    timeScalesPlot.setSpec(timeScalesGraph.outGraphs[0]);
    timeScalesPlot.setFrame(timeFrame);
    const QImage timeScalesImage = timeScalesPlot.grab().toImage();
    check(!timeScalesImage.isNull() && timeScalesPlot.error().isEmpty(),
          "ggnative renders time and timezone datetime axes");

    GrammarPlot binnedPlot;
    binnedPlot.setBackend(plotBackend);
    binnedPlot.resize(420, 320);
    binnedPlot.setSpec(binnedGraph.outGraphs[0]);
    binnedPlot.setFrame(gradientFacetFrame);
    const QImage binnedImage = binnedPlot.grab().toImage();
    check(!binnedImage.isNull() && !density2dBaseImage.isNull() &&
              binnedPlot.error().isEmpty() &&
              binnedImage != density2dBaseImage,
          "ggnative binned axes replace continuous ticks");

    check(!density2dImage.isNull() && !density2dBaseImage.isNull() &&
              density2dPlot.error().isEmpty() &&
              density2dBasePlot.error().isEmpty() &&
              density2dImage != density2dBaseImage,
          "ggnative renders 2D density contours");

    GrammarPlot ecdfPlot;
    ecdfPlot.setBackend(plotBackend);
    ecdfPlot.resize(420, 320);
    ecdfPlot.setSpec(ecdfGraph.outGraphs[0]);
    ecdfPlot.setFrame(layerAesFrame);
    const QImage ecdfImage = ecdfPlot.grab().toImage();
    GrammarPlot lineWidthPlot;
    lineWidthPlot.setBackend(plotBackend);
    lineWidthPlot.resize(420, 320);
    lineWidthPlot.setSpec(lineWidthGraph.outGraphs[0]);
    lineWidthPlot.setFrame(layerAesFrame);
    const QImage lineWidthImage = lineWidthPlot.grab().toImage();
    check(!lineWidthImage.isNull() && !ecdfImage.isNull() &&
              lineWidthPlot.error().isEmpty() && lineWidthImage != ecdfImage,
          "ggnative maps line widths and draws their legend");

    GrammarPlot lineTypePlot;
    lineTypePlot.setBackend(plotBackend);
    lineTypePlot.resize(420, 320);
    lineTypePlot.setSpec(lineTypeGraph.outGraphs[0]);
    lineTypePlot.setFrame(layerAesFrame);
    const QImage lineTypeImage = lineTypePlot.grab().toImage();
    check(!lineTypeImage.isNull() && !ecdfImage.isNull() &&
              lineTypePlot.error().isEmpty() && lineTypeImage != ecdfImage,
          "ggnative maps line types and draws their legend");

    GrammarPlot ecdfMonoPlot;
    ecdfMonoPlot.setBackend(plotBackend);
    ecdfMonoPlot.resize(420, 320);
    ecdfMonoPlot.setSpec(ecdfMonoGraph.outGraphs[0]);
    ecdfMonoPlot.setFrame(layerAesFrame);
    const QImage ecdfMonoImage = ecdfMonoPlot.grab().toImage();
    check(!ecdfImage.isNull() && !ecdfMonoImage.isNull() &&
              ecdfPlot.error().isEmpty() && ecdfMonoPlot.error().isEmpty() &&
              ecdfImage != ecdfMonoImage,
          "ggnative renders grouped ECDFs without y");

    GrammarPlot densityPlot;
    densityPlot.setBackend(plotBackend);
    densityPlot.resize(420, 320);
    densityPlot.setSpec(densityGraph.outGraphs[0]);
    densityPlot.setFrame(statFrame);
    densityPlot.grab();
    check(densityPlot.error().isEmpty(),
          "ggnative renders densities without y");

    GrammarPlot loessPlot;
    loessPlot.setBackend(plotBackend);
    loessPlot.resize(420, 320);
    loessPlot.setSpec(loessGraph.outGraphs[0]);
    loessPlot.setFrame(gradientFacetFrame);
    const QImage loessImage = loessPlot.grab().toImage();
    GrammarPlot olsSmoothPlot;
    olsSmoothPlot.setBackend(plotBackend);
    olsSmoothPlot.resize(420, 320);
    olsSmoothPlot.setSpec(olsSmoothGraph.outGraphs[0]);
    olsSmoothPlot.setFrame(gradientFacetFrame);
    const QImage olsSmoothImage = olsSmoothPlot.grab().toImage();
    check(!loessImage.isNull() && !olsSmoothImage.isNull() &&
              loessPlot.error().isEmpty() && olsSmoothPlot.error().isEmpty() &&
              loessImage != olsSmoothImage,
          "ggnative draws loess curves differently from OLS lines");

    GrammarPlot shapePlot;
    shapePlot.setBackend(plotBackend);
    shapePlot.resize(420, 320);
    shapePlot.setSpec(shapeGraph.outGraphs[0]);
    shapePlot.setFrame(gradientFacetFrame);
    const QImage shapeImage = shapePlot.grab().toImage();
    GrammarPlot circlePlot;
    circlePlot.setBackend(plotBackend);
    circlePlot.resize(420, 320);
    circlePlot.setSpec(circleGraph.outGraphs[0]);
    circlePlot.setFrame(gradientFacetFrame);
    const QImage circleImage = circlePlot.grab().toImage();
    QJsonArray rangeColumns;
    rangeColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                    {"values", QJsonArray{1, 2, 3}}});
    rangeColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                    {"values", QJsonArray{2, 3, 4}}});
    rangeColumns.append(QJsonObject{{"name", "lo"}, {"type", "float"},
                                    {"values", QJsonArray{1, 2, 3}}});
    rangeColumns.append(QJsonObject{{"name", "hi"}, {"type", "float"},
                                    {"values", QJsonArray{3, 4, 5}}});
    PortValue rangeFrame;
    rangeFrame.kind = PortKind::DataFrame;
    rangeFrame.hasValue = true;
    rangeFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 3},
                                  {"columns", rangeColumns}};
    GrammarPlot hbarPlot;
    hbarPlot.setBackend(plotBackend);
    hbarPlot.resize(420, 320);
    hbarPlot.setSpec(hbarGraph.outGraphs[0]);
    hbarPlot.setFrame(rangeFrame);
    const QImage hbarImage = hbarPlot.grab().toImage();
    GrammarPlot hbarBasePlot;
    hbarBasePlot.setBackend(plotBackend);
    hbarBasePlot.resize(420, 320);
    hbarBasePlot.setSpec(spokeBaseGraph.outGraphs[0]);
    hbarBasePlot.setFrame(rangeFrame);
    const QImage hbarBaseImage = hbarBasePlot.grab().toImage();
    check(!hbarImage.isNull() && !hbarBaseImage.isNull() &&
              hbarPlot.error().isEmpty() && hbarBasePlot.error().isEmpty() &&
              hbarImage != hbarBaseImage,
          "ggnative renders horizontal error bars");

    GrammarPlot pointrangePlot;
    pointrangePlot.setBackend(plotBackend);
    pointrangePlot.resize(420, 320);
    pointrangePlot.setSpec(pointrangeGraph.outGraphs[0]);
    pointrangePlot.setFrame(rangeFrame);
    const QImage pointrangeImage = pointrangePlot.grab().toImage();
    GrammarPlot linerangePlot;
    linerangePlot.setBackend(plotBackend);
    linerangePlot.resize(420, 320);
    linerangePlot.setSpec(linerangeGraph.outGraphs[0]);
    linerangePlot.setFrame(rangeFrame);
    const QImage linerangeImage = linerangePlot.grab().toImage();
    GrammarPlot crossbarPlot;
    crossbarPlot.setBackend(plotBackend);
    crossbarPlot.resize(420, 320);
    crossbarPlot.setSpec(crossbarGraph.outGraphs[0]);
    crossbarPlot.setFrame(rangeFrame);
    const QImage crossbarImage = crossbarPlot.grab().toImage();
    check(!crossbarImage.isNull() && crossbarPlot.error().isEmpty() &&
              crossbarImage != linerangeImage,
          "ggnative renders crossbars");

    GrammarPlot dotplotPlot;
    dotplotPlot.setBackend(plotBackend);
    dotplotPlot.resize(420, 320);
    dotplotPlot.setSpec(dotplotGraph.outGraphs[0]);
    dotplotPlot.setFrame(rangeFrame);
    const QImage dotplotImage = dotplotPlot.grab().toImage();
    check(!dotplotImage.isNull() && dotplotPlot.error().isEmpty(),
          "ggnative renders dotplots");

    GrammarPlot ellipsePlot;
    ellipsePlot.setBackend(plotBackend);
    ellipsePlot.resize(420, 320);
    ellipsePlot.setSpec(ellipseGraph.outGraphs[0]);
    ellipsePlot.setFrame(layerAesFrame);
    const QImage ellipseImage = ellipsePlot.grab().toImage();
    check(!ellipseImage.isNull() && ellipsePlot.error().isEmpty() &&
              ellipseImage != layerAesPlot.grab().toImage(),
          "ggnative renders confidence ellipses");

    check(!pointrangeImage.isNull() && !linerangeImage.isNull() &&
              pointrangePlot.error().isEmpty() &&
              linerangePlot.error().isEmpty() &&
              pointrangeImage != linerangeImage,
          "ggnative draws point ranges and line ranges");

    GrammarPlot countBarPlot;
    countBarPlot.setBackend(plotBackend);
    countBarPlot.resize(420, 320);
    countBarPlot.setSpec(countBarGraph.outGraphs[0]);
    countBarPlot.setFrame(boxFrame);
    const QImage countBarImage = countBarPlot.grab().toImage();
    check(!countBarImage.isNull() && countBarPlot.error().isEmpty(),
          "ggnative counts bars without y");

    GrammarPlot jitterPlot;
    jitterPlot.setBackend(plotBackend);
    jitterPlot.resize(420, 320);
    jitterPlot.setSpec(jitterGraph.outGraphs[0]);
    jitterPlot.setFrame(gradientFacetFrame);
    const QImage jitterImage = jitterPlot.grab().toImage();
    check(!jitterImage.isNull() && !circleImage.isNull() &&
              jitterPlot.error().isEmpty() && jitterImage != circleImage,
          "ggnative jitters points deterministically");

    GrammarPlot rugPlot;
    rugPlot.setBackend(plotBackend);
    rugPlot.resize(420, 320);
    rugPlot.setSpec(rugGraph.outGraphs[0]);
    rugPlot.setFrame(gradientFacetFrame);
    const QImage rugImage = rugPlot.grab().toImage();
    check(!rugImage.isNull() && !circleImage.isNull() &&
              rugPlot.error().isEmpty() && rugImage != circleImage,
          "ggnative draws marginal rugs");

    GrammarPlot secAxisPlot;
    secAxisPlot.setBackend(plotBackend);
    secAxisPlot.resize(420, 320);
    secAxisPlot.setSpec(secAxisGraph.outGraphs[0]);
    secAxisPlot.setFrame(gradientFacetFrame);
    const QImage secAxisImage = secAxisPlot.grab().toImage();
    check(!secAxisImage.isNull() && !circleImage.isNull() &&
              secAxisPlot.error().isEmpty() && secAxisImage != circleImage,
          "ggnative draws a secondary y axis");

    GrammarPlot secAxisXPlot;
    secAxisXPlot.setBackend(plotBackend);
    secAxisXPlot.resize(420, 320);
    secAxisXPlot.setSpec(secAxisXGraph.outGraphs[0]);
    secAxisXPlot.setFrame(gradientFacetFrame);
    const QImage secAxisXImage = secAxisXPlot.grab().toImage();
    check(!secAxisXImage.isNull() && !circleImage.isNull() &&
              secAxisXPlot.error().isEmpty() &&
              secAxisXImage != circleImage,
          "ggnative draws a secondary x axis");

    GrammarPlot secAxisFlipPlot;
    secAxisFlipPlot.setBackend(plotBackend);
    secAxisFlipPlot.resize(420, 320);
    secAxisFlipPlot.setSpec(secAxisFlipGraph.outGraphs[0]);
    secAxisFlipPlot.setFrame(gradientFacetFrame);
    secAxisFlipPlot.grab();
    check(secAxisFlipPlot.error().isEmpty(),
          "ggnative moves a secondary axis with coord_flip");

    GrammarPlot secAxisLegendPlot;
    secAxisLegendPlot.setBackend(plotBackend);
    secAxisLegendPlot.resize(420, 320);
    secAxisLegendPlot.setSpec(secAxisLegendGraph.outGraphs[0]);
    secAxisLegendPlot.setFrame(gradientFacetFrame);
    secAxisLegendPlot.grab();
    check(secAxisLegendPlot.error().isEmpty(),
          "ggnative keeps a secondary axis clear of the legend");

    GrammarPlot customLabelsPlot;
    customLabelsPlot.setBackend(plotBackend);
    customLabelsPlot.resize(420, 320);
    customLabelsPlot.setSpec(customLabelsGraph.outGraphs[0]);
    customLabelsPlot.setFrame(gradientFacetFrame);
    const QImage customLabelsImage = customLabelsPlot.grab().toImage();
    check(!customLabelsImage.isNull() && !circleImage.isNull() &&
              customLabelsPlot.error().isEmpty() &&
              customLabelsImage != circleImage,
          "ggnative applies continuous tick labels");

    GrammarPlot panelOptionsPlot;
    panelOptionsPlot.setBackend(plotBackend);
    panelOptionsPlot.resize(420, 320);
    panelOptionsPlot.setSpec(panelOptionsGraph.outGraphs[0]);
    panelOptionsPlot.setFrame(gradientFacetFrame);
    const QImage panelOptionsImage = panelOptionsPlot.grab().toImage();
    GrammarPlot panelBasePlot;
    panelBasePlot.setBackend(plotBackend);
    panelBasePlot.resize(420, 320);
    panelBasePlot.setSpec(panelBaseGraph.outGraphs[0]);
    panelBasePlot.setFrame(gradientFacetFrame);
    const QImage panelBaseImage = panelBasePlot.grab().toImage();
    check(!panelOptionsImage.isNull() && !panelBaseImage.isNull() &&
              panelOptionsPlot.error().isEmpty() &&
              panelBasePlot.error().isEmpty() &&
              panelOptionsImage != panelBaseImage,
          "ggnative applies panel and axis options");

    GrammarPlot guidesPlot;
    guidesPlot.setBackend(plotBackend);
    guidesPlot.resize(520, 360);
    guidesPlot.setSpec(guidesGraph.outGraphs[0]);
    guidesPlot.setFrame(gradientFacetFrame);
    const QImage guidesImage = guidesPlot.grab().toImage();
    GrammarPlot guidesBasePlot;
    guidesBasePlot.setBackend(plotBackend);
    guidesBasePlot.resize(520, 360);
    guidesBasePlot.setSpec(guidesBaseGraph.outGraphs[0]);
    guidesBasePlot.setFrame(gradientFacetFrame);
    const QImage guidesBaseImage = guidesBasePlot.grab().toImage();
    check(!guidesImage.isNull() && !guidesBaseImage.isNull() &&
              guidesPlot.error().isEmpty() &&
              guidesBasePlot.error().isEmpty() &&
              guidesImage != guidesBaseImage,
          "ggnative applies guide titles and hides guides");

    GrammarPlot themeElementsPlot;
    themeElementsPlot.setBackend(plotBackend);
    themeElementsPlot.resize(520, 360);
    themeElementsPlot.setSpec(themeElementsGraph.outGraphs[0]);
    themeElementsPlot.setFrame(gradientFacetFrame);
    const QImage themeElementsImage = themeElementsPlot.grab().toImage();
    GrammarPlot relThemePlot;
    relThemePlot.setBackend(plotBackend);
    relThemePlot.resize(520, 360);
    relThemePlot.setSpec(relThemeGraph.outGraphs[0]);
    relThemePlot.setFrame(gradientFacetFrame);
    check(relThemePlot.error().isEmpty() &&
              !relThemePlot.grab().toImage().isNull(),
          "ggnative renders relative theme sizes");

    GrammarPlot themeUnitPlot;
    themeUnitPlot.setBackend(plotBackend);
    themeUnitPlot.resize(520, 360);
    themeUnitPlot.setSpec(themeUnitGraph.outGraphs[0]);
    themeUnitPlot.setFrame(gradientFacetFrame);
    check(themeUnitPlot.error().isEmpty() &&
              !themeUnitPlot.grab().toImage().isNull(),
          "ggnative renders theme units and theme_set");

    GrammarPlot stripSidesPlot;
    stripSidesPlot.setBackend(plotBackend);
    stripSidesPlot.resize(560, 400);
    stripSidesPlot.setSpec(stripSidesGraph.outGraphs[0]);
    stripSidesPlot.setFrame(advancedFrame);
    check(stripSidesPlot.error().isEmpty() &&
              !stripSidesPlot.grab().toImage().isNull(),
          "ggnative renders per-side strip elements");

    GrammarPlot legendJustPlot;
    legendJustPlot.setBackend(plotBackend);
    legendJustPlot.resize(520, 360);
    legendJustPlot.setSpec(legendJustGraph.outGraphs[0]);
    legendJustPlot.setFrame(advancedFrame);
    check(legendJustPlot.error().isEmpty() &&
              !legendJustPlot.grab().toImage().isNull(),
          "ggnative renders legend justification");

    GrammarPlot legendDirectionPlot;
    legendDirectionPlot.setBackend(plotBackend);
    legendDirectionPlot.resize(520, 360);
    legendDirectionPlot.setSpec(legendDirectionGraph.outGraphs[0]);
    legendDirectionPlot.setFrame(advancedFrame);
    check(legendDirectionPlot.error().isEmpty() &&
              !legendDirectionPlot.grab().toImage().isNull(),
          "ggnative renders horizontal legend keys");

    QJsonArray fillStatColumns;
    fillStatColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                       {"values", QJsonArray{1, 1, 1, 2, 2, 3}}});
    PortValue fillStatFrame;
    fillStatFrame.kind = PortKind::DataFrame;
    fillStatFrame.hasValue = true;
    fillStatFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                     {"columns", fillStatColumns}};
    GrammarPlot fillStatPlot;
    fillStatPlot.setBackend(plotBackend);
    fillStatPlot.resize(520, 360);
    fillStatPlot.setSpec(fillStatGraph.outGraphs[0]);
    fillStatPlot.setFrame(fillStatFrame);
    GrammarPlot fillFixedPlot;
    fillFixedPlot.setBackend(plotBackend);
    fillFixedPlot.resize(520, 360);
    fillFixedPlot.setSpec(fillFixedGraph.outGraphs[0]);
    fillFixedPlot.setFrame(fillStatFrame);
    check(fillStatPlot.error().isEmpty() &&
              fillFixedPlot.error().isEmpty() &&
              !fillStatPlot.grab().toImage().isNull() &&
              fillStatPlot.grab().toImage() !=
                  fillFixedPlot.grab().toImage(),
          "ggnative renders computed fill aesthetics");

    GrammarPlot extensionThemePlot;
    extensionThemePlot.setBackend(plotBackend);
    extensionThemePlot.resize(520, 360);
    extensionThemePlot.setSpec(extensionThemeGraph.outGraphs[0]);
    extensionThemePlot.setFrame(advancedFrame);
    GraphSpec plainLabsSpec = extensionThemeGraph.outGraphs[0];
    plainLabsSpec.labs.remove(QStringLiteral("theme.extension"));
    plainLabsSpec.annotations = QJsonArray();
    GrammarPlot plainLabsPlot;
    plainLabsPlot.setBackend(plotBackend);
    plainLabsPlot.resize(520, 360);
    plainLabsPlot.setSpec(plainLabsSpec);
    plainLabsPlot.setFrame(advancedFrame);
    check(extensionThemePlot.error().isEmpty() &&
              plainLabsPlot.error().isEmpty() &&
              !extensionThemePlot.grab().toImage().isNull() &&
              extensionThemePlot.grab().toImage() !=
                  plainLabsPlot.grab().toImage(),
          "ggnative renders extension themes and annotations");

    GrammarPlot customGuidePlot;
    customGuidePlot.setBackend(plotBackend);
    customGuidePlot.resize(520, 360);
    customGuidePlot.setSpec(customGuideGraph.outGraphs[0]);
    customGuidePlot.setFrame(gradientFacetFrame);
    GrammarPlot plainGradientPlot;
    plainGradientPlot.setBackend(plotBackend);
    plainGradientPlot.resize(520, 360);
    plainGradientPlot.setSpec(plainGradientGraph.outGraphs[0]);
    plainGradientPlot.setFrame(gradientFacetFrame);
    check(customGuidePlot.error().isEmpty() &&
              plainGradientPlot.error().isEmpty() &&
              !customGuidePlot.grab().toImage().isNull() &&
              customGuidePlot.grab().toImage() !=
                  plainGradientPlot.grab().toImage(),
          "ggnative renders custom guide extensions");

    QJsonArray scaleStepColumns;
    scaleStepColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                        {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    scaleStepColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                        {"values", QJsonArray{2, 4, 3, 6, 5, 7}}});
    scaleStepColumns.append(QJsonObject{{"name", "g"}, {"type", "int"},
                                        {"values", QJsonArray{1, 2, 3, 1, 2, 3}}});
    scaleStepColumns.append(QJsonObject{{"name", "z"}, {"type", "float"},
                                        {"values", QJsonArray{1, 3, 5, 7, 9, 10}}});
    PortValue scaleStepFrame;
    scaleStepFrame.kind = PortKind::DataFrame;
    scaleStepFrame.hasValue = true;
    scaleStepFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                      {"columns", scaleStepColumns}};
    GrammarPlot manualNumericScalePlot;
    manualNumericScalePlot.setBackend(plotBackend);
    manualNumericScalePlot.resize(520, 360);
    manualNumericScalePlot.setSpec(manualNumericScaleGraph.outGraphs[0]);
    manualNumericScalePlot.setFrame(scaleStepFrame);
    GrammarPlot binnedNumericScalePlot;
    binnedNumericScalePlot.setBackend(plotBackend);
    binnedNumericScalePlot.resize(520, 360);
    binnedNumericScalePlot.setSpec(binnedScaleGraph.outGraphs[0]);
    binnedNumericScalePlot.setFrame(scaleStepFrame);
    check(manualNumericScalePlot.error().isEmpty() &&
              binnedNumericScalePlot.error().isEmpty() &&
              !manualNumericScalePlot.grab().toImage().isNull() &&
              manualNumericScalePlot.grab().toImage() !=
                  binnedNumericScalePlot.grab().toImage(),
          "ggnative renders manual and binned size scales");

    QJsonArray viewColumns;
    viewColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                   {"values", QJsonArray{1, 2, 3}}});
    viewColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                   {"values", QJsonArray{2, 4, 3}}});
    PortValue viewFrame;
    viewFrame.kind = PortKind::DataFrame;
    viewFrame.hasValue = true;
    viewFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 3},
                                 {"columns", viewColumns}};
    auto* viewInterface =
        dynamic_cast<qnesto::sdk::PlotViewInterface*>(plotBackend);
    auto* hitInterface =
        dynamic_cast<qnesto::sdk::PlotHitTestInterface*>(plotBackend);
    GrammarPlot viewPlot;
    viewPlot.setBackend(plotBackend);
    viewPlot.resize(400, 300);
    viewPlot.setSpec(viewGraph.outGraphs[0]);
    viewPlot.setFrame(viewFrame);
    viewPlot.grab();
    const QJsonObject viewInfo =
        viewInterface ? viewInterface->viewRanges(
                            viewGraph.outGraphs[0].toJson(),
                            portValueEnvelope(viewFrame), QSize(400, 300))
                      : QJsonObject();
    const QJsonObject viewPanel =
        viewInfo.value(QStringLiteral("panel")).toObject();
    bool hitOk = false;
    if (hitInterface && viewInfo.value("enabled").toBool()) {
        const double xMin = viewInfo.value("xMin").toDouble();
        const double xMax = viewInfo.value("xMax").toDouble();
        const double yMin = viewInfo.value("yMin").toDouble();
        const double yMax = viewInfo.value("yMax").toDouble();
        const double px = viewPanel.value("x").toDouble() +
                          (2.0 - xMin) / (xMax - xMin) *
                              viewPanel.value("width").toDouble();
        const double py = viewPanel.value("y").toDouble() +
                          viewPanel.value("height").toDouble() -
                          (4.0 - yMin) / (yMax - yMin) *
                              viewPanel.value("height").toDouble();
        const QJsonObject hitInfo = hitInterface->hitTest(
            viewGraph.outGraphs[0].toJson(), portValueEnvelope(viewFrame),
            QSize(400, 300), QPointF(px, py));
        hitOk = hitInfo.value("hit").toBool() &&
                std::abs(hitInfo.value("x").toDouble() - 2.0) < 1e-6 &&
                std::abs(hitInfo.value("y").toDouble() - 4.0) < 1e-6;
    }
    GrammarPlot staticPlot;
    staticPlot.setBackend(plotBackend);
    staticPlot.resize(400, 300);
    staticPlot.setSpec(staticGraph.outGraphs[0]);
    staticPlot.setFrame(viewFrame);
    staticPlot.grab();
    QWheelEvent staticWheel(QPointF(200, 150), QPointF(200, 150),
                            QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
                            Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&staticPlot, &staticWheel);
    QMouseEvent staticPress(QEvent::MouseButtonPress, QPointF(120, 120),
                            QPointF(120, 120), Qt::LeftButton,
                            Qt::LeftButton, Qt::ShiftModifier);
    QMouseEvent staticMove(QEvent::MouseMove, QPointF(250, 200),
                           QPointF(250, 200), Qt::NoButton,
                           Qt::LeftButton, Qt::ShiftModifier);
    QMouseEvent staticRelease(QEvent::MouseButtonRelease, QPointF(250, 200),
                              QPointF(250, 200), Qt::LeftButton,
                              Qt::NoButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&staticPlot, &staticPress);
    QCoreApplication::sendEvent(&staticPlot, &staticMove);
    QCoreApplication::sendEvent(&staticPlot, &staticRelease);
    staticPlot.grab();
    check(std::abs(staticPlot.viewScale() - 1.0) < 1e-9 &&
              staticPlot.selectedRows().isEmpty(),
          "static graphs ignore zoom, pan and selection gestures");

    check(viewInterface && hitInterface &&
              viewInfo.value("enabled").toBool() &&
              viewPanel.value("width").toDouble() > 10.0 &&
              viewInfo.value("xMin").toDouble() < 1.0 &&
              viewInfo.value("xMax").toDouble() > 3.0 && hitOk,
          "ggnative exposes view ranges and hit testing");

    const double originalSpan =
        viewInfo.value("xMax").toDouble() -
        viewInfo.value("xMin").toDouble();
    QWheelEvent wheel(QPointF(200, 150), QPointF(200, 150), QPoint(0, 0),
                      QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&viewPlot, &wheel);
    viewPlot.grab();
    const double zoomedScale = viewPlot.viewScale();
    const QJsonObject zoomedInfo = viewInterface->viewRanges(
        viewGraph.outGraphs[0].toJson(), portValueEnvelope(viewFrame),
        QSize(400, 300));
    const double zoomedSpan =
        zoomedInfo.value("xMax").toDouble() -
        zoomedInfo.value("xMin").toDouble();
    QMouseEvent doubleClick(QEvent::MouseButtonDblClick, QPointF(200, 150),
                            QPointF(200, 150), Qt::LeftButton,
                            Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewPlot, &doubleClick);
    viewPlot.grab();
    const QJsonObject resetInfo = viewInterface->viewRanges(
        viewGraph.outGraphs[0].toJson(), portValueEnvelope(viewFrame),
        QSize(400, 300));
    const double resetSpan =
        resetInfo.value("xMax").toDouble() -
        resetInfo.value("xMin").toDouble();
    check(originalSpan > 0.0 && zoomedSpan > 0.0 &&
              zoomedSpan < originalSpan * 0.95 &&
              zoomedScale > 1.05 &&
              std::abs(resetSpan - originalSpan) < originalSpan * 0.01 &&
              std::abs(viewPlot.viewScale() - 1.0) < 1e-6,
          "the grammar plot zooms and resets its view");

    QKeyEvent plusKey(QEvent::KeyPress, Qt::Key_Plus, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewPlot, &plusKey);
    viewPlot.grab();
    const double keyboardZoom = viewPlot.viewScale();
    QKeyEvent escapeKey(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewPlot, &escapeKey);
    check(keyboardZoom > 1.05 &&
              std::abs(viewPlot.viewScale() - 1.0) < 1e-6,
          "the grammar plot zooms and resets from the keyboard");

    const QImage baseViewImage = viewPlot.grab().toImage();
    GraphSpec scaledSpec = viewGraph.outGraphs[0];
    scaledSpec.labs[QStringLiteral("viewScale")] = 2.0;
    GrammarPlot scaledViewPlot;
    scaledViewPlot.setBackend(plotBackend);
    scaledViewPlot.resize(400, 300);
    scaledViewPlot.setSpec(scaledSpec);
    scaledViewPlot.setFrame(viewFrame);
    const QImage scaledViewImage = scaledViewPlot.grab().toImage();
    check(!baseViewImage.isNull() && !scaledViewImage.isNull() &&
              baseViewImage != scaledViewImage,
          "ggnative scales point markers with the zoom factor");

    GraphSpec focusSpec = viewGraph.outGraphs[0];
    focusSpec.labs[QStringLiteral("selectionActive")] = true;
    focusSpec.labs[QStringLiteral("selectionRows")] = QJsonArray{1};
    GrammarPlot focusPlot;
    focusPlot.setBackend(plotBackend);
    focusPlot.resize(400, 300);
    focusPlot.setSpec(focusSpec);
    focusPlot.setFrame(viewFrame);
    const QImage focusImage = focusPlot.grab().toImage();
    check(!focusImage.isNull() && focusImage != baseViewImage,
          "ggnative dims points outside the selection");

    auto* selectionGraph = new Graph;
    const int selectionNode =
        selectionGraph->addNode(0, 0, NodeType::Dedicated);
    Node* selection = selectionGraph->find(selectionNode);
    selection->title = "selection source";
    selection->nOut = 1;
    selection->outLabels = {"df"};
    selection->outTypes = {PortType{PortTypeKind::DataFrame}};
    selection->outputs.assign(1, viewFrame);
    selection->outGraphs.assign(1, GraphSpec{});
    selection->execute = [viewFrame](Node& node) {
        node.outputs[0] = viewFrame;
    };
    const int consumerId = selectionGraph->addNode(420, 0,
                                                   NodeType::Dedicated);
    Node* consumer = selectionGraph->find(consumerId);
    consumer->title = "selected rows";
    consumer->nIn = 1;
    consumer->nOut = 1;
    consumer->inLabels = {"selection"};
    consumer->outLabels = {"selected"};
    consumer->inTypes = {PortType{PortTypeKind::DataFrame}};
    consumer->outTypes = {PortType{PortTypeKind::DataFrame}};
    consumer->inputs.assign(1, PortValue{});
    consumer->outputs.assign(1, PortValue{});
    consumer->outGraphs.assign(1, GraphSpec{});
    consumer->execute = [](Node& node) {
        if (!node.inputs.empty()) node.outputs[0] = node.inputs[0];
    };
    selectionGraph->edges.push_back(Edge{
        selectionNode, 1, consumerId, 0, false});
    auto* selectionCanvas = new GraphCanvas(selectionGraph);
    selectionCanvas->addSelectionOutput(selectionNode);
    selectionCanvas->setSelection(selectionNode, 0, QList<int>{0, 2});
    const Node* selected =
        selectionCanvas->graph()->find(selectionNode);
    const PortValue selectionValue =
        selected && selected->outputs.size() > 1
            ? selected->outputs[1] : PortValue{};
    const Node* selectedConsumer =
        selectionCanvas->graph()->find(consumerId);
    const PortValue consumerValue =
        selectedConsumer && !selectedConsumer->outputs.empty()
            ? selectedConsumer->outputs[0] : PortValue{};
    check(selectionValue.hasValue &&
              selectionValue.kind == PortKind::DataFrame &&
              selectionValue.rich.value("n").toInt() == 2 &&
              selectionValue.rich.value("columns").toArray().size() == 2 &&
              consumerValue.hasValue &&
              consumerValue.kind == PortKind::DataFrame &&
              consumerValue.rich.value("n").toInt() == 2,
          "a selection output carries the selected rows downstream");
    selectionCanvas->startRun();
    const Node* rerunConsumer =
        selectionCanvas->graph()->find(consumerId);
    check(rerunConsumer && !rerunConsumer->outputs.empty() &&
              rerunConsumer->outputs[0].hasValue &&
              rerunConsumer->outputs[0].kind == PortKind::DataFrame &&
              rerunConsumer->outputs[0].rich.value("n").toInt() == 2,
          "a full run keeps the selection output alive");

    const QString demoPath =
        plotBackendLoader
            ? QFileInfo(plotBackendLoader->fileName()).absolutePath() +
                  QStringLiteral("/econograph/examples/selection_demo.json")
            : QString();
    QFile demoFile(demoPath);
    if (demoFile.open(QIODevice::ReadOnly)) {
        Graph* demoGraph = new Graph;
        if (demoGraph->fromJson(
                QJsonDocument::fromJson(demoFile.readAll()).object())) {
            auto* demoCanvas = new GraphCanvas(demoGraph);
            QEventLoop firstRun;
            QObject::connect(demoCanvas, &GraphCanvas::debugFinished,
                             &firstRun, &QEventLoop::quit);
            QTimer::singleShot(10000, &firstRun, &QEventLoop::quit);
            demoCanvas->startRun();
            firstRun.exec();
            Node* scriptConsumer = demoGraph->find(2);
            const bool initialOk =
                scriptConsumer && scriptConsumer->scriptError.empty() &&
                !scriptConsumer->outputs.empty() &&
                scriptConsumer->outputs[0].hasValue &&
                scriptConsumer->outputs[0].kind == PortKind::DataFrame;
            QEventLoop selectionRun;
            QObject::connect(demoCanvas, &GraphCanvas::debugFinished,
                             &selectionRun, &QEventLoop::quit);
            QTimer::singleShot(10000, &selectionRun, &QEventLoop::quit);
            demoCanvas->setSelection(1, 0, QList<int>{0, 2});
            selectionRun.exec();
            Node* selectedConsumer = demoGraph->find(2);
            check(initialOk && selectedConsumer &&
                      !selectedConsumer->scriptError.empty() == false &&
                      !selectedConsumer->outputs.empty() &&
                      selectedConsumer->outputs[0].hasValue &&
                      selectedConsumer->outputs[0].kind ==
                          PortKind::DataFrame &&
                      selectedConsumer->outputs[0].rich.value("n").toInt() == 2,
                  "the selection demo updates a script consumer");
            delete demoCanvas;
        } else {
            delete demoGraph;
        }
    }

    const QRectF brushRect(viewPanel.value("x").toDouble() + 1.0,
                           viewPanel.value("y").toDouble() + 1.0,
                           viewPanel.value("width").toDouble() - 2.0,
                           viewPanel.value("height").toDouble() - 2.0);
    const QJsonArray rectHits = hitInterface->hitTestRect(
        viewGraph.outGraphs[0].toJson(), portValueEnvelope(viewFrame),
        QSize(400, 300), brushRect);
    QList<int> brushedRows;
    viewPlot.setSelectionCallback(
        [&brushedRows](const QList<int>& rows) { brushedRows = rows; });
    QMouseEvent brushPress(QEvent::MouseButtonPress, brushRect.topLeft(),
                           brushRect.topLeft(), Qt::LeftButton,
                           Qt::LeftButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&viewPlot, &brushPress);
    QMouseEvent brushMove(QEvent::MouseMove, brushRect.bottomRight(),
                          brushRect.bottomRight(), Qt::NoButton,
                          Qt::LeftButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&viewPlot, &brushMove);
    QMouseEvent brushRelease(QEvent::MouseButtonRelease,
                             brushRect.bottomRight(),
                             brushRect.bottomRight(), Qt::LeftButton,
                             Qt::NoButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&viewPlot, &brushRelease);
    check(rectHits.size() == 3 && brushedRows.size() == 3,
          "the grammar plot brushes points into a selection");

    QJsonArray uiStyleColumns;
    uiStyleColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 3, 4, 5, 6}}});
    uiStyleColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                       {"values", QJsonArray{2, 4, 3, 6, 5, 7}}});
    uiStyleColumns.append(QJsonObject{{"name", "z"}, {"type", "float"},
                                       {"values", QJsonArray{1, 3, 5, 7, 9, 10}}});
    PortValue uiStyleFrame;
    uiStyleFrame.kind = PortKind::DataFrame;
    uiStyleFrame.hasValue = true;
    uiStyleFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 6},
                                     {"columns", uiStyleColumns}};
    GrammarPlot advancedStylePlot;
    advancedStylePlot.setBackend(plotBackend);
    advancedStylePlot.resize(480, 360);
    advancedStylePlot.setSpec(advancedStyleGraph.outGraphs[0]);
    advancedStylePlot.setFrame(advancedFrame);
    QTemporaryDir advancedDir;
    const QString advancedSvg =
        advancedDir.filePath(QStringLiteral("advanced.svg"));
    QString advancedError;
    const bool advancedSaved =
        advancedStylePlot.saveImage(advancedSvg, &advancedError);
    QFile advancedFile(advancedSvg);
    const QByteArray advancedBytes =
        advancedFile.open(QIODevice::ReadOnly)
            ? advancedFile.readAll() : QByteArray();
    check(advancedSaved && !advancedStylePlot.error().isEmpty() == false &&
              advancedBytes.contains("DejaVu Serif") &&
              advancedBytes.contains("stroke-dasharray") &&
              advancedBytes.contains("Bold"),
          "advanced styles render fonts, dashes and rich labels");

    GraphSpec styleBase = advancedStyleGraph.outGraphs[0];
    QJsonObject styleOverride{
        {QStringLiteral("labs"),
         QJsonObject{{QStringLiteral("title"), QStringLiteral("Styled")}}},
        {QStringLiteral("theme"),
         QJsonObject{{QStringLiteral("panel.background"),
                      QStringLiteral("#101010")}}},
        {QStringLiteral("layers"),
         QJsonObject{{QStringLiteral("0"),
                      QJsonObject{{QStringLiteral("linewidth"), 4.0},
                                  {QStringLiteral("color"),
                                   QStringLiteral("#E69F00")}}}}}};
    const GraphSpec styled = applyStyleOverrides(styleBase, styleOverride);
    check(styled.labs.value("title").toString() == "Styled" &&
              styled.labs.value("panel.background").toString() == "#101010" &&
              styled.layers[0].params.value("linewidth").toDouble() == 4.0 &&
              styled.layers[0].params.value("color").toString() == "#E69F00",
          "style overrides merge labs, themes and layer params");

    Graph styleGraph;
    const int styledNode = styleGraph.addNode(0, 0, NodeType::Script);
    Node* styledNodePtr = styleGraph.find(styledNode);
    QJsonObject savedLabs{{QStringLiteral("title"),
                           QStringLiteral("Saved")}};
    QJsonObject savedPort{{QStringLiteral("labs"), savedLabs}};
    QJsonObject savedPorts{{QStringLiteral("0"), savedPort}};
    styledNodePtr->style = QJsonObject{{QStringLiteral("ports"), savedPorts}};
    Graph loadedGraph;
    const bool styleLoaded =
        loadedGraph.fromJson(styleGraph.toJson()) &&
        loadedGraph.find(styledNode) &&
        loadedGraph.find(styledNode)->style.value("ports").toObject()
                .value("0").toObject().value("labs").toObject()
                .value("title").toString() == "Saved";
    check(styleLoaded, "style overrides persist with the project");

    GrammarPlot themeElementsBasePlot;
    themeElementsBasePlot.setBackend(plotBackend);
    themeElementsBasePlot.resize(520, 360);
    themeElementsBasePlot.setSpec(themeElementsBaseGraph.outGraphs[0]);
    themeElementsBasePlot.setFrame(gradientFacetFrame);
    const QImage themeElementsBaseImage = themeElementsBasePlot.grab().toImage();
    check(!themeElementsImage.isNull() && !themeElementsBaseImage.isNull() &&
              themeElementsPlot.error().isEmpty() &&
              themeElementsBasePlot.error().isEmpty() &&
              themeElementsImage != themeElementsBaseImage,
          "ggnative renders theme elements, strips and legend keys");

    GrammarPlot captionPlot;
    captionPlot.setBackend(plotBackend);
    captionPlot.resize(420, 320);
    captionPlot.setSpec(captionGraph.outGraphs[0]);
    captionPlot.setFrame(gradientFacetFrame);
    const QImage captionImage = captionPlot.grab().toImage();
    GrammarPlot captionBasePlot;
    captionBasePlot.setBackend(plotBackend);
    captionBasePlot.resize(420, 320);
    captionBasePlot.setSpec(captionBaseGraph.outGraphs[0]);
    captionBasePlot.setFrame(gradientFacetFrame);
    const QImage captionBaseImage = captionBasePlot.grab().toImage();
    check(!captionImage.isNull() && !captionBaseImage.isNull() &&
              captionPlot.error().isEmpty() &&
              captionBasePlot.error().isEmpty() &&
              captionImage != captionBaseImage,
          "ggnative draws plot captions");

    GrammarPlot themeGrayPlot;
    themeGrayPlot.setBackend(plotBackend);
    themeGrayPlot.resize(420, 320);
    themeGrayPlot.setSpec(themeGrayGraph.outGraphs[0]);
    themeGrayPlot.setFrame(gradientFacetFrame);
    const QImage themeGrayImage = themeGrayPlot.grab().toImage();
    check(!themeGrayImage.isNull() && !circleImage.isNull() &&
              themeGrayPlot.error().isEmpty() &&
              themeGrayImage != circleImage,
          "ggnative renders a gray panel theme");

    GrammarPlot themeLightPlot;
    themeLightPlot.setBackend(plotBackend);
    themeLightPlot.resize(420, 320);
    themeLightPlot.setSpec(themeLightGraph.outGraphs[0]);
    themeLightPlot.setFrame(gradientFacetFrame);
    const QImage themeLightImage = themeLightPlot.grab().toImage();
    check(!themeLightImage.isNull() && !circleImage.isNull() &&
              themeLightPlot.error().isEmpty() &&
              themeLightImage != circleImage,
          "ggnative renders a light panel theme");

    GrammarPlot themeVoidPlot;
    themeVoidPlot.setBackend(plotBackend);
    themeVoidPlot.resize(420, 320);
    themeVoidPlot.setSpec(themeVoidGraph.outGraphs[0]);
    themeVoidPlot.setFrame(gradientFacetFrame);
    const QImage themeVoidImage = themeVoidPlot.grab().toImage();
    check(!themeVoidImage.isNull() && !circleImage.isNull() &&
              themeVoidPlot.error().isEmpty() &&
              themeVoidImage != circleImage,
          "ggnative renders the void theme");

    check(!shapeImage.isNull() && !circleImage.isNull() &&
              shapePlot.error().isEmpty() && circlePlot.error().isEmpty() &&
              shapeImage != circleImage,
          "ggnative draws diamond points differently from circles");

    GrammarPlot reversePlot;
    reversePlot.setBackend(plotBackend);
    reversePlot.resize(420, 320);
    reversePlot.setSpec(reverseGraph.outGraphs[0]);
    reversePlot.setFrame(gradientFacetFrame);
    const QImage reverseImage = reversePlot.grab().toImage();
    check(!reverseImage.isNull() && !circleImage.isNull() &&
              reversePlot.error().isEmpty() && reverseImage != circleImage,
          "ggnative reverses the requested axis");

    GrammarPlot fixedCoordPlot;
    fixedCoordPlot.setBackend(plotBackend);
    fixedCoordPlot.resize(420, 320);
    fixedCoordPlot.setSpec(fixedCoordGraph.outGraphs[0]);
    fixedCoordPlot.setFrame(gradientFacetFrame);
    const QImage fixedCoordImage = fixedCoordPlot.grab().toImage();
    check(!fixedCoordImage.isNull() && !circleImage.isNull() &&
              fixedCoordPlot.error().isEmpty() &&
              fixedCoordImage != circleImage,
          "ggnative fixes the data aspect ratio");


    GrammarPlot ablinePlot;
    ablinePlot.setBackend(plotBackend);
    ablinePlot.resize(420, 320);
    ablinePlot.setSpec(ablineGraph.outGraphs[0]);
    ablinePlot.setFrame(gradientFacetFrame);
    ablinePlot.grab();
    check(ablinePlot.error().isEmpty(),
          "ggnative renders slope/intercept lines");

    GrammarPlot thresholdLinePlot;
    thresholdLinePlot.setBackend(plotBackend);
    thresholdLinePlot.resize(420, 320);
    thresholdLinePlot.setSpec(thresholdLineGraph.outGraphs[0]);
    thresholdLinePlot.setFrame(gradientFacetFrame);
    const QImage thresholdLineImage = thresholdLinePlot.grab().toImage();
    check(!thresholdLineImage.isNull() && thresholdLinePlot.error().isEmpty(),
          "ggnative renders threshold-colored line segments");

    GrammarPlot stackedDensityPlot;
    stackedDensityPlot.setBackend(plotBackend);
    stackedDensityPlot.resize(420, 320);
    stackedDensityPlot.setSpec(stackedDensityGraph.outGraphs[0]);
    stackedDensityPlot.setFrame(layerAesFrame);
    const QImage stackedDensityImage = stackedDensityPlot.grab().toImage();
    check(!stackedDensityImage.isNull() &&
              stackedDensityPlot.error().isEmpty(),
          "ggnative stacks grouped densities");

    GrammarPlot filledDensityPlot;
    filledDensityPlot.setBackend(plotBackend);
    filledDensityPlot.resize(420, 320);
    filledDensityPlot.setSpec(filledDensityGraph.outGraphs[0]);
    filledDensityPlot.setFrame(layerAesFrame);
    const QImage filledDensityImage = filledDensityPlot.grab().toImage();
    check(!filledDensityImage.isNull() &&
              filledDensityPlot.error().isEmpty() &&
              filledDensityImage != stackedDensityImage,
          "ggnative fills grouped densities");

    QJsonArray labelColumns;
    labelColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                    {"values", QJsonArray{1, 2, 3}}});
    labelColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                    {"values", QJsonArray{2, 3, 2.5}}});
    labelColumns.append(QJsonObject{{"name", "lab"}, {"type", "string"},
                                    {"values", QJsonArray{"A", "B", "C"}}});
    PortValue labelFrame;
    labelFrame.kind = PortKind::DataFrame;
    labelFrame.hasValue = true;
    labelFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 3},
                                  {"columns", labelColumns}};
    GrammarPlot labelRender;
    labelRender.setBackend(plotBackend);
    labelRender.resize(420, 320);
    labelRender.setSpec(labelGraph.outGraphs[0]);
    labelRender.setFrame(labelFrame);
    labelRender.grab();
    check(labelRender.error().isEmpty(),
          "ggnative renders boxed labels");

    GrammarPlot labelStyledPlot;
    labelStyledPlot.setBackend(plotBackend);
    labelStyledPlot.resize(420, 320);
    labelStyledPlot.setSpec(labelStyledGraph.outGraphs[0]);
    labelStyledPlot.setFrame(labelFrame);
    const QImage labelStyledImage = labelStyledPlot.grab().toImage();
    const QImage labelDefaultImage = labelRender.grab().toImage();
    check(!labelStyledImage.isNull() && !labelDefaultImage.isNull() &&
              labelStyledPlot.error().isEmpty() &&
              labelStyledImage != labelDefaultImage,
          "ggnative styles label backgrounds and padding");

    GrammarPlot tagPlot;
    tagPlot.setBackend(plotBackend);
    tagPlot.resize(420, 320);
    tagPlot.setSpec(tagGraph.outGraphs[0]);
    tagPlot.setFrame(gradientFacetFrame);
    const QImage tagImage = tagPlot.grab().toImage();
    GrammarPlot tagBasePlot;
    tagBasePlot.setBackend(plotBackend);
    tagBasePlot.resize(420, 320);
    tagBasePlot.setSpec(tagBaseGraph.outGraphs[0]);
    tagBasePlot.setFrame(gradientFacetFrame);
    const QImage tagBaseImage = tagBasePlot.grab().toImage();
    check(!tagImage.isNull() && !tagBaseImage.isNull() &&
              tagPlot.error().isEmpty() && tagBasePlot.error().isEmpty() &&
              tagImage != tagBaseImage,
          "ggnative draws panel tags");

    GrammarPlot labelTextPlot;
    labelTextPlot.setBackend(plotBackend);
    labelTextPlot.resize(420, 320);
    labelTextPlot.setSpec(labelTextGraph.outGraphs[0]);
    labelTextPlot.setFrame(labelFrame);
    const QImage labelTextImage = labelTextPlot.grab().toImage();
    GrammarPlot labelPlacementPlot;
    labelPlacementPlot.setBackend(plotBackend);
    labelPlacementPlot.resize(420, 320);
    labelPlacementPlot.setSpec(labelPlacementGraph.outGraphs[0]);
    labelPlacementPlot.setFrame(labelFrame);
    const QImage labelPlacementImage = labelPlacementPlot.grab().toImage();
    check(!labelTextImage.isNull() && !labelPlacementImage.isNull() &&
              labelTextPlot.error().isEmpty() &&
              labelPlacementPlot.error().isEmpty() &&
              labelTextImage != labelPlacementImage,
          "ggnative nudges and rotates text labels");

    QJsonArray layerMixColumns;
    layerMixColumns.append(QJsonObject{{"name", "x"}, {"type", "float"},
                                       {"values", QJsonArray{1, 2, 3, 4}}});
    layerMixColumns.append(QJsonObject{{"name", "y"}, {"type", "float"},
                                       {"values", QJsonArray{2, 4, 3, 5}}});
    layerMixColumns.append(QJsonObject{{"name", "a"}, {"type", "string"},
                                       {"values", QJsonArray{"A", "A", "B", "B"}}});
    layerMixColumns.append(QJsonObject{{"name", "b"}, {"type", "string"},
                                       {"values", QJsonArray{"X", "Y", "X", "Y"}}});
    PortValue layerMixFrame;
    layerMixFrame.kind = PortKind::DataFrame;
    layerMixFrame.hasValue = true;
    layerMixFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 4},
                                     {"columns", layerMixColumns}};
    GrammarPlot layerMixPlot;
    layerMixPlot.setBackend(plotBackend);
    layerMixPlot.resize(420, 320);
    layerMixPlot.setSpec(layerMixGraph.outGraphs[0]);
    layerMixPlot.setFrame(layerMixFrame);
    layerMixPlot.grab();
    check(layerMixPlot.error().isEmpty(),
          "ggnative uses different mappings per layer");

    QJsonArray dateColumns;
    dateColumns.append(QJsonObject{{"name", "date"}, {"type", "date"},
                                   {"values", QJsonArray{"2020-01-01", "2020-01-02",
                                                         "2020-01-03", "2020-01-04",
                                                         "2020-01-05"}}});
    dateColumns.append(QJsonObject{{"name", "value"}, {"type", "float"},
                                   {"values", QJsonArray{1, 2, 1.5, 3, 2.5}}});
    PortValue dateFrame;
    dateFrame.kind = PortKind::DataFrame;
    dateFrame.hasValue = true;
    dateFrame.rich = QJsonObject{{"kind", "dataframe"}, {"n", 5},
                                 {"columns", dateColumns}};
    GrammarPlot dateBreaksPlot;
    dateBreaksPlot.setBackend(plotBackend);
    dateBreaksPlot.resize(460, 340);
    dateBreaksPlot.setSpec(dateBreaksGraph.outGraphs[0]);
    dateBreaksPlot.setFrame(dateFrame);
    check(dateBreaksPlot.error().isEmpty() &&
              !dateBreaksPlot.grab().toImage().isNull(),
          "ggnative renders date breaks and labels");

    GrammarPlot datePlot;
    datePlot.setBackend(plotBackend);
    datePlot.resize(420, 320);
    datePlot.setSpec(dateGraph.outGraphs[0]);
    datePlot.setFrame(dateFrame);
    const QImage dateImage = datePlot.grab().toImage();
    GrammarPlot binnedDatePlot;
    binnedDatePlot.setBackend(plotBackend);
    binnedDatePlot.resize(420, 320);
    binnedDatePlot.setSpec(binnedDateGraph.outGraphs[0]);
    binnedDatePlot.setFrame(dateFrame);
    const QImage binnedDateImage = binnedDatePlot.grab().toImage();
    check(!binnedDateImage.isNull() && datePlot.error().isEmpty() &&
              binnedDatePlot.error().isEmpty() &&
              binnedDateImage != dateImage,
          "ggnative formats date columns when axes are binned");

    check(!dateImage.isNull() && datePlot.error().isEmpty(),
          "date axes render with date tick labels");

    if (plotBackend) {
        QString backendError;
        const QImage dateBackend = plotBackend->render(
            dateGraph.outGraphs[0].toJson(), portValueEnvelope(dateFrame),
            QSize(640, 420), false, &backendError);
        check(!dateBackend.isNull(), "ggnative renders date axes");
        if (dateBackend.isNull())
            std::fprintf(stderr, "[GGNATIVE] %s\n",
                         backendError.toUtf8().constData());
        QString facetError;
        const QImage facetBackend = plotBackend->render(
            gradientFacet.outGraphs[0].toJson(),
            portValueEnvelope(gradientFacetFrame), QSize(640, 420),
            false, &facetError);
        check(!facetBackend.isNull(),
              "ggnative renders continuous color inside facets");
        if (facetBackend.isNull())
            std::fprintf(stderr, "[GGNATIVE] %s\n",
                         facetError.toUtf8().constData());
    }

    CountingPlotBackend counting;
    GrammarPlot cachedPlot;
    cachedPlot.resize(420, 320);
    cachedPlot.setSpec(spec);
    cachedPlot.setFrame(frame);
    cachedPlot.setBackend(&counting);
    cachedPlot.grab();
    cachedPlot.grab();
    check(counting.renders == 1,
          "backend renders are cached until the data or size changes");
    cachedPlot.setFrame(frame);
    cachedPlot.grab();
    check(counting.renders == 2,
          "a new frame invalidates the backend image cache");

    FilePlotBackend fileBackend;
    GrammarPlot filePlot;
    filePlot.resize(420, 320);
    filePlot.setSpec(spec);
    filePlot.setFrame(frame);
    filePlot.setBackend(&fileBackend);
    const QImage fileImage = filePlot.grab().toImage();
    check(!fileImage.isNull() && fileBackend.fileExisted &&
              fileBackend.lastPath.endsWith(QStringLiteral(".qdf")) &&
              fileBackend.rows > 0,
          "backends that prefer a data file receive a columnar snapshot");

    GrammarPlot gridPlot;
    gridPlot.setBackend(plotBackend);
    gridPlot.resize(520, 360);
    gridPlot.setSpec(grid.outGraphs[0]);
    gridPlot.setFrame(advancedFrame);
    const QImage gridImage = gridPlot.grab().toImage();
    check(!gridImage.isNull() && gridPlot.error().isEmpty(),
          "facet_grid renders rows and columns");

    GrammarPlot asTableFacetPlot;
    asTableFacetPlot.setBackend(plotBackend);
    asTableFacetPlot.resize(620, 420);
    asTableFacetPlot.setSpec(asTableFacet.outGraphs[0]);
    asTableFacetPlot.setFrame(advancedFrame);
    check(asTableFacetPlot.error().isEmpty() &&
              !asTableFacetPlot.grab().toImage().isNull(),
          "ggnative renders facet as.table ordering");

    GrammarPlot spaceFacetPlot;
    spaceFacetPlot.setBackend(plotBackend);
    spaceFacetPlot.resize(620, 420);
    spaceFacetPlot.setSpec(spaceFacet.outGraphs[0]);
    spaceFacetPlot.setFrame(advancedFrame);
    const QImage spaceFacetImage = spaceFacetPlot.grab().toImage();
    GrammarPlot spaceFacetBasePlot;
    spaceFacetBasePlot.setBackend(plotBackend);
    spaceFacetBasePlot.resize(620, 420);
    spaceFacetBasePlot.setSpec(spaceFacetBase.outGraphs[0]);
    spaceFacetBasePlot.setFrame(advancedFrame);
    const QImage spaceFacetBaseImage =
        spaceFacetBasePlot.grab().toImage();
    check(spaceFacetPlot.error().isEmpty() &&
              spaceFacetBasePlot.error().isEmpty() &&
              !spaceFacetImage.isNull() && !spaceFacetBaseImage.isNull() &&
              spaceFacetImage != spaceFacetBaseImage,
          "ggnative renders free facet space");

    GrammarPlot switchFacetPlot;
    switchFacetPlot.setBackend(plotBackend);
    switchFacetPlot.resize(520, 360);
    switchFacetPlot.setSpec(switchFacet.outGraphs[0]);
    switchFacetPlot.setFrame(advancedFrame);
    check(switchFacetPlot.error().isEmpty() &&
              !switchFacetPlot.grab().toImage().isNull(),
          "ggnative renders bottom facet strips");

    GrammarPlot rightStripFacetPlot;
    rightStripFacetPlot.setBackend(plotBackend);
    rightStripFacetPlot.resize(520, 360);
    rightStripFacetPlot.setSpec(rightStripFacet.outGraphs[0]);
    rightStripFacetPlot.setFrame(advancedFrame);
    const QImage rightStripImage = rightStripFacetPlot.grab().toImage();
    GrammarPlot rightStripBasePlot;
    rightStripBasePlot.setBackend(plotBackend);
    rightStripBasePlot.resize(520, 360);
    rightStripBasePlot.setSpec(switchFacet.outGraphs[0]);
    rightStripBasePlot.setFrame(advancedFrame);
    const QImage rightStripBaseImage = rightStripBasePlot.grab().toImage();
    check(rightStripFacetPlot.error().isEmpty() &&
              !rightStripImage.isNull() && !rightStripBaseImage.isNull() &&
              rightStripImage != rightStripBaseImage,
          "ggnative renders right-side facet strips");

    GrammarPlot parsedLabellerPlot;
    parsedLabellerPlot.setBackend(plotBackend);
    parsedLabellerPlot.resize(520, 360);
    parsedLabellerPlot.setSpec(parsedLabellerFacet.outGraphs[0]);
    parsedLabellerPlot.setFrame(advancedFrame);
    const QImage parsedLabellerImage =
        parsedLabellerPlot.grab().toImage();
    GrammarPlot wrappedLabellerPlot;
    wrappedLabellerPlot.setBackend(plotBackend);
    wrappedLabellerPlot.resize(520, 360);
    wrappedLabellerPlot.setSpec(wrappedLabellerFacet.outGraphs[0]);
    wrappedLabellerPlot.setFrame(advancedFrame);
    const QImage wrappedLabellerImage =
        wrappedLabellerPlot.grab().toImage();
    check(parsedLabellerPlot.error().isEmpty() &&
              wrappedLabellerPlot.error().isEmpty() &&
              !parsedLabellerImage.isNull() &&
              !wrappedLabellerImage.isNull() &&
              parsedLabellerImage != wrappedLabellerImage,
          "ggnative renders parsed and wrapped facet labels");

    GrammarPlot dropFacetPlot;
    dropFacetPlot.setBackend(plotBackend);
    dropFacetPlot.resize(520, 360);
    dropFacetPlot.setSpec(dropFacet.outGraphs[0]);
    dropFacetPlot.setFrame(advancedFrame);
    check(dropFacetPlot.error().isEmpty() &&
              !dropFacetPlot.grab().toImage().isNull(),
          "ggnative keeps empty facet combinations with drop = false");

    GrammarPlot multiFacetPlot;
    multiFacetPlot.setBackend(plotBackend);
    multiFacetPlot.resize(520, 360);
    multiFacetPlot.setSpec(multiFacet.outGraphs[0]);
    multiFacetPlot.setFrame(advancedFrame);
    const QImage multiFacetImage = multiFacetPlot.grab().toImage();
    check(!multiFacetImage.isNull() && multiFacetPlot.error().isEmpty() &&
              multiFacetImage != gridImage,
          "ggnative renders multi-variable facet strips and labellers");

    auto* facetHitBackend =
        dynamic_cast<qnesto::sdk::PlotHitTestInterface*>(plotBackend);
    const QJsonArray facetHits =
        facetHitBackend ? facetHitBackend->hitTestRect(
                              multiFacet.outGraphs[0].toJson(),
                              portValueEnvelope(advancedFrame),
                              QSize(520, 360),
                              QRectF(0, 0, 520, 360))
                        : QJsonArray();
    check(facetHits.size() > 0,
          "facet panels expose hit testing");

    auto* liveGraph = new Graph;
    const int liveId = liveGraph->addNode(0, 0, NodeType::Dedicated);
    Node* liveNode = liveGraph->find(liveId);
    liveNode->title = "Live grammar";
    liveNode->nOut = 1;
    liveNode->outLabels = {"fit"};
    liveNode->outTypes = {PortType{PortTypeKind::DataFrame}};
    liveNode->outputs.assign(1, frame);
    liveNode->outGraphs.assign(1, spec);
    GraphCanvas canvas(liveGraph);
    canvas.setHost(testHost);
    LiveGraphView view(&canvas, liveId, 0);
    view.resize(420, 320);
    const QImage liveImage = view.grab().toImage();
    check(!liveImage.isNull() && liveImage.width() >= 420,
          "the live graph panel renders an @GRAPH output");
    check(!view.findChild<QComboBox*>(QStringLiteral("econographGraphBackend")) &&
              !view.findChild<QComboBox*>(QStringLiteral("econographGraphInterval")) &&
              !view.findChild<QPushButton*>(QStringLiteral("econographGraphRefresh")) &&
              !view.findChild<QPushButton*>(QStringLiteral("econographGraphStyle")) &&
              !view.findChild<QPushButton*>(QStringLiteral("econographGraphExport")) &&
              !view.findChild<QLabel*>(QStringLiteral("econographGraphStatus")),
          "the live graph panel has no style/export/status controls and uses the Graph menu refresh policy");
}

void runLiveViewTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int source = graph->addNode(0, 0, NodeType::Dedicated);
    Node* node = graph->find(source);
    node->title = "Live table";
    node->nOut = 1;
    node->outputs.assign(1, PortValue{});
    int runs = 0;
    node->execute = [&runs](Node& n) {
        ++runs;
        const int rows = 1 + runs;
        PortValue frame;
        frame.kind = PortKind::DataFrame;
        frame.hasValue = true;
        QJsonArray values;
        for (int i = 0; i < rows; ++i) values.append(i * 10);
        frame.rich = QJsonObject{
            {"kind", "dataframe"},
            {"n", rows},
            {"columns", QJsonArray{QJsonObject{{"name", "x"},
                                               {"type", "float"},
                                               {"values", values}}}}};
        n.outputs[0] = frame;
    };

    GraphCanvas canvas(graph);
    canvas.liveRuntime()->refreshNow();
    LiveDataFrameView view(&canvas, source, 0, QStringLiteral("Live table"),
                           false);
    auto* table = view.findChild<QTableView*>(
        QStringLiteral("econographDataFrameTable"));
    check(view.property("econographDataFrameView").toBool() && table &&
              table->model() && table->model()->rowCount() == 2,
          "live view starts from the current model output");
    check(table && !table->horizontalHeader()->stretchLastSection(),
          "live table does not stretch its last column");
    check(!view.findChild<QComboBox*>(QStringLiteral("econographLiveInterval")) &&
              !view.findChild<QComboBox*>(QStringLiteral("econographChartStyle")) &&
              !view.findChild<QPushButton*>(QStringLiteral("econographLiveRefresh")) &&
              !view.findChild<QPushButton*>(
                  QStringLiteral("econographDataFrameExport")) &&
              !view.findChild<QLabel*>(QStringLiteral("econographLiveStatus")),
          "dataframe header has no style/export/status controls and uses the Graph menu refresh policy");

    canvas.liveRuntime()->refreshNow();
    check(table && table->model() && table->model()->rowCount() == 3,
          "published versions update the dataframe view even with refresh Off");
    view.applyRefreshInterval(1000);
    QTimer* refreshTimer = view.findChild<QTimer*>();
    check(refreshTimer && refreshTimer->isActive(),
          "global refresh policy applies to the dataframe view");
    view.applyRefreshInterval(0);
    check(refreshTimer && !refreshTimer->isActive(),
          "turning refresh policy off stops the dataframe view timer");

    LiveDataFrameView chartView(&canvas, source, 0,
                                QStringLiteral("Live chart"), true);
    check(!chartView.findChild<QComboBox*>(
               QStringLiteral("econographChartStyle")) &&
              !chartView.findChild<QPushButton*>(
                  QStringLiteral("econographDataFrameExport")),
          "chart dataframe view also has no style/export controls");

    LiveDataFrameView limitedView(&canvas, source, 0,
                                  QStringLiteral("Limited table"), false,
                                  nullptr, 1);
    auto* limitedTable = limitedView.findChild<QTableView*>(
        QStringLiteral("econographDataFrameTable"));
    check(limitedTable && limitedTable->model() &&
              limitedTable->model()->rowCount() == 1 &&
              limitedView.property("econographDataFrameMaxRows").toInt() == 1,
          "@DATAFRAME row limit caps the projected table");

    auto* textGraph = new Graph;
    const int textId = textGraph->addNode(0, 0, NodeType::Dedicated);
    Node* textNode = textGraph->find(textId);
    textNode->nIn = 0;
    textNode->nOut = 1;
    textNode->outputs.assign(1, PortValue{});
    textNode->outputs[0].kind = PortKind::Text;
    textNode->outputs[0].hasValue = true;
    textNode->outputs[0].text = QStringLiteral("OLS summary\nR2 = 0.81");
    GraphCanvas textCanvas(textGraph);
    LiveTextView textView(&textCanvas, textId, 0,
                          QStringLiteral("OLS summary"), false);
    auto* textEdit = textView.findChild<QPlainTextEdit*>(
        QStringLiteral("econographTextView"));
    check(textView.property("econographTextView").toBool() && textEdit &&
              textEdit->isReadOnly() &&
              textEdit->toPlainText().contains(QStringLiteral("R2 = 0.81")) &&
              textEdit->lineWrapMode() == QPlainTextEdit::NoWrap,
          "@TEXT view displays a read-only Text output without wrapping");
    LiveTextView wrappingTextView(&textCanvas, textId, 0,
                                  QStringLiteral("Wrapped summary"), true);
    auto* wrappedEdit = wrappingTextView.findChild<QPlainTextEdit*>(
        QStringLiteral("econographTextView"));
    check(wrappedEdit &&
              wrappedEdit->lineWrapMode() == QPlainTextEdit::WidgetWidth,
          "@TEXT wrap option enables word wrapping");
}

void runLoadedProjectTest() {
    const QByteArray path = qgetenv("ECONOGRAPH_PROJECT");
    if (path.isEmpty()) return;
    using namespace econograph;
    auto* graph = new Graph;
    if (!graph->loadFromFile(QString::fromLocal8Bit(path))) {
        std::fprintf(stderr, "[FAIL] load project %s\n", path.constData());
        delete graph;
        ++failures;
        return;
    }

    bool declarationsOk = true;
    for (const Node& node : graph->nodes) {
        if (!node.typeError.empty()) {
            declarationsOk = false;
            std::fprintf(stderr, "[PROJECT] %s declaration error: %s\n",
                         node.title.c_str(), node.typeError.c_str());
        }
        QStringList inNames;
        for (const auto& type : node.inTypes) inNames << portTypeName(type);
        QStringList outNames;
        for (const auto& type : node.outTypes) outNames << portTypeName(type);
        std::fprintf(stderr, "[PROJECT] %s: %d in [%s] -> %d out [%s]\n",
                     node.title.c_str(), node.nIn,
                     inNames.join(", ").toUtf8().constData(), node.nOut,
                     outNames.join(", ").toUtf8().constData());
    }
    check(declarationsOk, "project port declarations are valid");
    bool expectsGraph = false;
    bool hasGraph = false;
    for (const Node& node : graph->nodes) {
        if (node.script.find("@GRAPH") != std::string::npos) expectsGraph = true;
        for (const GraphSpec& spec : node.outGraphs)
            if (spec.present) hasGraph = true;
    }
    if (expectsGraph)
        check(hasGraph, "loaded project exposes its @GRAPH specs");

    if (qEnvironmentVariableIsSet("ECONOGRAPH_VALIDATE_ONLY")) {
        GraphCanvas canvas(graph);
        canvas.rebuildFromGraph();
        int invalidWires = 0;
        for (QGraphicsItem* item : canvas.scene()->items())
            if (auto* wire = dynamic_cast<WireItem*>(item))
                if (wire->isInvalid()) ++invalidWires;
        check(invalidWires == 0, "project wiring is type-compatible");
        return;
    }

    GraphCanvas canvas(graph);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::logMessage, [](const QString& text) {
        std::fprintf(stderr, "[LOG] %s\n", text.toUtf8().constData());
    });
    guard.start(30000);
    canvas.startRun();
    loop.exec();
    bool clean = true;
    for (const Node& node : graph->nodes) {
        if (!node.scriptError.empty()) {
            clean = false;
            std::fprintf(stderr, "[PROJECT] %s error: %s\n", node.title.c_str(),
                         node.scriptError.c_str());
        }
        for (int i = 0; i < node.nOut; ++i) {
            if (i >= (int)node.outputs.size()) continue;
            std::fprintf(stderr, "[PROJECT] %s / output %d = %s\n",
                         node.title.c_str(), i + 1,
                         portValueText(node.outputs[i]).toUtf8().constData());
        }
    }
    check(clean, "loaded project runs without errors");

    check(plotBackend != nullptr, "ggnative plugin loads for backend test");
    if (plotBackend) {
        qnesto::sdk::PlotBackendInterface* backend = plotBackend;
        {
            for (const Node& node : graph->nodes) {
                for (int port = 0; port < (int)node.outGraphs.size(); ++port) {
                    if (!node.outGraphs[port].present) continue;
                    QString backendError;
                    const QImage image = backend->render(
                        node.outGraphs[port].toJson(), portValueEnvelope(node.outputs[port]),
                        QSize(640, 420), true, &backendError);
                    check(!image.isNull(),
                          "ggnative renders the loaded project graph");
                    if (image.isNull())
                        std::fprintf(stderr, "[GGNATIVE] %s\n",
                                     backendError.toUtf8().constData());
                }
            }
        }
    }

    // Typed projects must not show invalid wires and same kinds must share
    // the same port color.
    int invalidWires = 0;
    std::map<int, QColor> typeColors;
    bool colorsConsistent = true;
    for (QGraphicsItem* item : canvas.scene()->items()) {
        if (auto* wire = dynamic_cast<WireItem*>(item))
            if (wire->isInvalid()) ++invalidWires;
        if (auto* ni = dynamic_cast<NodeItem*>(item)) {
            for (int i = 0; i < ni->node()->nIn; ++i) {
                if (auto* port = ni->inputPort(i)) {
                    const PortType type = port->declaredType();
                    if (type.kind == PortTypeKind::Any) continue;
                    const QColor color = port->brush().color();
                    auto it = typeColors.find((int)type.kind);
                    if (it == typeColors.end()) typeColors[(int)type.kind] = color;
                    else if (it->second != color) colorsConsistent = false;
                }
            }
            for (int i = 0; i < ni->node()->nOut; ++i) {
                if (auto* port = ni->outputPort(i)) {
                    const PortType type = port->declaredType();
                    if (type.kind == PortTypeKind::Any) continue;
                    const QColor color = port->brush().color();
                    auto it = typeColors.find((int)type.kind);
                    if (it == typeColors.end()) typeColors[(int)type.kind] = color;
                    else if (it->second != color) colorsConsistent = false;
                }
            }
        }
    }
    check(invalidWires == 0, "typed wiring has no invalid edges");
    check(colorsConsistent, "ports of the same type share one color");

    // Sidecar <project>.expected.json maps node title -> list of output
    // summaries. The same file becomes the golden baseline for the wasm
    // backend, which must produce identical results.
    const QString expectedPath =
        QString::fromLocal8Bit(path).replace(QStringLiteral(".json"),
                                             QStringLiteral(".expected.json"));
    QFile expectedFile(expectedPath);
    if (!expectedFile.exists())
        return;
    if (!expectedFile.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "[FAIL] cannot read %s\n",
                     expectedPath.toUtf8().constData());
        ++failures;
        return;
    }
    const QJsonObject expected =
        QJsonDocument::fromJson(expectedFile.readAll()).object();
    bool matches = true;
    for (auto it = expected.begin(); it != expected.end(); ++it) {
        const Node* node = nullptr;
        for (const Node& candidate : graph->nodes)
            if (QString::fromStdString(candidate.title) == it.key()) {
                node = &candidate;
                break;
            }
        if (!node) {
            std::fprintf(stderr, "[FAIL] expected node '%s' is missing\n",
                         it.key().toUtf8().constData());
            matches = false;
            continue;
        }
        const QJsonArray values = it.value().toArray();
        for (int i = 0; i < values.size(); ++i) {
            const QString actual = i < (int)node->outputs.size()
                ? portValueText(node->outputs[i]) : QString();
            const QString wanted = values.at(i).toString();
            if (actual != wanted) {
                std::fprintf(stderr,
                             "[FAIL] %s / output %d: expected '%s', got '%s'\n",
                             it.key().toUtf8().constData(), i + 1,
                             wanted.toUtf8().constData(),
                             actual.toUtf8().constData());
                matches = false;
            }
        }
    }
    check(matches, "loaded project matches its expected outputs");
}

void runExportDirectiveTest() {
    using namespace econograph;
    // Parsing: extension maps to the target type and attached @GRAPH.
    Graph parsed;
    Node node;
    node.type = NodeType::Script;
    node.script =
        "input df x y\n"
        "1 2\n"
        "2 4\n"
        "end\n"
        "@OUT[fit,1,DataFrame] = df\n"
        "@OUT[summary,2,Text] = \"hello\"\n"
        "@GRAPH(fit) {\n"
        "  aes(x = x, y = y)\n"
        "  geom_line()\n"
        "}\n"
        "@EXPORT(fit, \"out/data.csv\")\n"
        "@EXPORT(fit, \"out/data.json\")\n"
        "@EXPORT(summary, \"out/summary.txt\")\n"
        "@EXPORT(fit, \"out/chart.png\")\n";
    parsed.setupHayScriptNode(node);
    check(node.exportError.isEmpty() && node.exports.size() == 4 &&
              node.exports[0].format == "csv" && !node.exports[0].graph &&
              node.exports[1].format == "json" &&
              node.exports[2].format == "txt" &&
              node.exports[3].format == "png" && node.exports[3].graph,
          "@EXPORT parses context-sensitive data, text and graph exports");
    check(parsed.scriptProgram(node).find("@EXPORT") == std::string::npos,
          "@EXPORT is stripped before Hayashi runs");

    Node mismatch;
    mismatch.type = NodeType::Script;
    mismatch.script =
        "@OUT[summary,1,Text] = \"hello\"\n"
        "@EXPORT(summary, \"out.csv\")\n";
    parsed.setupHayScriptNode(mismatch);
    check(!mismatch.exportError.isEmpty() &&
              mismatch.exportError.contains("DataFrame"),
          "@EXPORT rejects .csv on a non-DataFrame output");

    Node noGraph;
    noGraph.type = NodeType::Script;
    noGraph.script =
        "@OUT[fit,1,DataFrame] = 1\n"
        "@EXPORT(fit, \"out.png\")\n";
    parsed.setupHayScriptNode(noGraph);
    check(!noGraph.exportError.isEmpty() &&
              noGraph.exportError.contains("@GRAPH"),
          "@EXPORT rejects graph images without an @GRAPH spec");

    // Runtime: local run writes CSV/TSV/JSON/TXT and renders the @GRAPH PNG.
    QTemporaryDir outDir;
    auto* graph = new Graph;
    graph->macroBaseDir = outDir.path();
    const int id = graph->addNode(0, 0, NodeType::Script);
    Node* exportNode = graph->find(id);
    exportNode->title = "Exporter";
    exportNode->script =
        "input df x y\n"
        "1 2\n"
        "2 4\n"
        "end\n"
        "@OUT[fit,1,DataFrame] = df\n"
        "@OUT[summary,2,Text] = \"hello export\"\n"
        "@GRAPH(fit, export_size = [320, 200]) {\n"
        "  aes(x = x, y = y)\n"
        "  geom_line()\n"
        "}\n"
        "@EXPORT(fit, \"numbers.csv\")\n"
        "@EXPORT(fit, \"numbers.tsv\")\n"
        "@EXPORT(fit, \"numbers.json\")\n"
        "@EXPORT(summary, \"summary.txt\")\n"
        "@EXPORT(fit, \"chart.png\")\n"
        "@EXPORT(fit, \"~/qnesto_export_probe_" + QString::number(QCoreApplication::applicationPid()).toStdString() + ".csv\")\n";
    graph->setupHayScriptNode(*exportNode);

    GraphCanvas canvas(graph);
    canvas.setHost(testHost);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(25000);
    canvas.startRun();
    loop.exec();

    const QString csvPath = QDir(outDir.path()).filePath("numbers.csv");
    const QString tsvPath = QDir(outDir.path()).filePath("numbers.tsv");
    const QString jsonPath = QDir(outDir.path()).filePath("numbers.json");
    const QString txtPath = QDir(outDir.path()).filePath("summary.txt");
    const QString pngPath = QDir(outDir.path()).filePath("chart.png");
    QFile csv(csvPath);
    QFile json(jsonPath);
    QFile txt(txtPath);
    const bool csvOk = csv.open(QIODevice::ReadOnly);
    const bool jsonOk = json.open(QIODevice::ReadOnly);
    const bool txtOk = txt.open(QIODevice::ReadOnly);
    check(csvOk && csv.readAll().contains("1,2") &&
              QFileInfo::exists(tsvPath),
          "@EXPORT writes DataFrame CSV and TSV files");
    check(jsonOk && json.readAll().contains("\"kind\": \"dataframe\""),
          "@EXPORT writes the structured JSON envelope");
    check(txtOk && txt.readAll().trimmed() == "hello export",
          "@EXPORT writes full Text output as txt");
    const QImage chart(pngPath);
    check(chart.size() == QSize(320, 200),
          "@EXPORT renders the attached @GRAPH at export_size");
    const QString tildeName = QStringLiteral("qnesto_export_probe_%1.csv")
                                  .arg(QCoreApplication::applicationPid());
    const QString homeExport = QDir(QDir::homePath()).filePath(tildeName);
    check(QFileInfo::exists(homeExport) &&
              !QFileInfo::exists(QDir(outDir.path()).filePath(
                  QStringLiteral("~/") + tildeName)),
          "@EXPORT expands ~/ against the home directory");
    QFile::remove(homeExport);
    if (exportNode) {
        check(exportNode->scriptError.empty(),
              "@EXPORT run completes without script errors");
    }
}

void runCanvasShowTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int a = graph->addNode(0, 0, NodeType::Script);
    Node* na = graph->find(a);
    na->title = "Show";
    na->script = "@SHOW(42)\n@OUT[y,1] = 1";
    graph->setupHayScriptNode(*na);

    GraphCanvas canvas(graph);
    QStringList logs;
    QObject::connect(&canvas, &GraphCanvas::logMessage,
                     [&logs](const QString& text) { logs << text; });
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(20000);
    canvas.startRun();
    loop.exec();

    bool found = false;
    for (const QString& text : logs)
        if (text.contains(QStringLiteral("[Show]")) && text.contains(QStringLiteral("42")))
            found = true;
    check(found, "canvas logs console output");
}

void runSelectiveMaterializationTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int unobserved = graph->addNode(0, 0, NodeType::Script);
    Node* hidden = graph->find(unobserved);
    hidden->title = "Hidden data";
    hidden->script =
        "input df x y\n"
        "  1 3\n"
        "  2 5\n"
        "  3 7\n"
        "  4 9\n"
        "end\n"
        "@OUT[data,1,DataFrame] = df";
    graph->setupHayScriptNode(*hidden);

    const int observed = graph->addNode(0, 220, NodeType::Script);
    Node* shown = graph->find(observed);
    shown->title = "Shown data";
    shown->script =
        "input df x y\n"
        "  1 10\n"
        "  2 20\n"
        "end\n"
        "@OUT[data,1,DataFrame] = df\n"
        "@DATAFRAME(data)";
    graph->setupHayScriptNode(*shown);

    const int scalarNode = graph->addNode(0, 320, NodeType::Script);
    Node* scalar = graph->find(scalarNode);
    scalar->title = "Scalar";
    scalar->script = "@OUT[value,1] = 42";
    graph->setupHayScriptNode(*scalar);

    GraphCanvas canvas(graph);
    canvas.setHost(testHost);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::debugFinished, &loop, &QEventLoop::quit);
    guard.start(25000);
    canvas.startRun();
    loop.exec();

    const Node* scalarResult = graph->find(scalarNode);
    check(scalarResult && scalarResult->outputs[0].hasValue &&
              scalarResult->outputs[0].materialized &&
              std::abs(scalarResult->outputs[0].number - 42.0) < 1e-9,
          "unobserved scalar outputs are still materialized eagerly");
    const Node* hiddenNode = graph->find(unobserved);
    const Node* shownNode = graph->find(observed);
    check(hiddenNode && hiddenNode->outputs[0].hasValue &&
              hiddenNode->outputs[0].kind == PortKind::DataFrame &&
              !hiddenNode->outputs[0].materialized &&
              !hiddenNode->outputs[0].sessionRef.isEmpty() &&
              hiddenNode->outputs[0].summary.contains(QStringLiteral("DataFrame")),
          "unobserved DataFrame keeps only a session reference and descriptor");
    check(shownNode && shownNode->outputs[0].hasValue &&
              shownNode->outputs[0].materialized &&
              shownNode->outputs[0].rich.value("n").toInt() == 2,
          "@DATAFRAME output is materialized for observation");

    QEventLoop materializeLoop;
    QTimer materializeGuard;
    materializeGuard.setSingleShot(true);
    QObject::connect(&materializeGuard, &QTimer::timeout,
                     &materializeLoop, &QEventLoop::quit);
    QObject::connect(&canvas, &GraphCanvas::outputMaterialized,
                     &materializeLoop,
                     [&](int nodeId, int port) {
                         if (nodeId == unobserved && port == 0)
                             materializeLoop.quit();
                     });
    materializeGuard.start(10000);
    canvas.ensureOutputMaterialized(unobserved, 0);
    materializeLoop.exec();
    hiddenNode = graph->find(unobserved);
    check(hiddenNode && hiddenNode->outputs[0].materialized &&
              hiddenNode->outputs[0].rich.value("n").toInt() == 4 &&
              !hiddenNode->outputs[0].sessionRef.isEmpty(),
          "an unobserved rich output materializes on demand from the session");
}

void runNodeStyleTest() {
    using namespace econograph;
    auto* graph = new Graph;
    const int id = graph->addNode(80, 80, NodeType::Script);
    Node* node = graph->find(id);
    node->title = "Styled node";
    node->nIn = 0;
    node->nOut = 1;
    node->outputs.assign(1, PortValue{});
    GraphCanvas canvas(graph);
    canvas.resize(420, 300);
    const QImage defaultImage = canvas.grab().toImage();
    node->style = QJsonObject{
        {QStringLiteral("node"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#f8fafc")},
                     {QStringLiteral("border"), QStringLiteral("#dc2626")},
                     {QStringLiteral("title"), QStringLiteral("#111827")},
                     {QStringLiteral("subtitle"), QStringLiteral("#475569")}}}};
    canvas.rebuildFromGraph();
    const QImage styledImage = canvas.grab().toImage();
    check(!defaultImage.isNull() && !styledImage.isNull() &&
              defaultImage != styledImage,
          "custom node colors repaint the canvas node");
    const QJsonObject saved = graph->toJson();
    Graph loaded;
    const bool loadedOk = loaded.fromJson(saved);
    const Node* reloaded = loaded.find(id);
    check(loadedOk && reloaded &&
              reloaded->style.value(QStringLiteral("node")).toObject()
                      .value(QStringLiteral("background")).toString() ==
                  QStringLiteral("#f8fafc"),
          "custom node colors persist in the project JSON");
}

void runCanvasAppearanceTest() {
    using namespace econograph;
    econograph::theme::setGlobalAppearance(QJsonObject{
        {QStringLiteral("canvas"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#102030")},
                     {QStringLiteral("gridMinor"), QStringLiteral("#203040")},
                     {QStringLiteral("gridMajor"), QStringLiteral("#405060")}}},
        {QStringLiteral("node"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#abcdef")},
                     {QStringLiteral("border"), QStringLiteral("#123456")}}}});
    auto* graph = new Graph;
    const int id = graph->addNode(80, 80, NodeType::Script);
    Node* node = graph->find(id);
    node->title = "Appearance";
    node->nIn = 0;
    node->nOut = 1;
    node->outputs.assign(1, PortValue{});
    GraphCanvas canvas(graph);
    canvas.resize(420, 300);
    const QImage globalImage = canvas.grab().toImage();
    check(!globalImage.isNull() &&
              globalImage.pixelColor(6, 6) == QColor(QStringLiteral("#102030")),
          "global theme canvas colors apply without project overrides");

    graph->style = QJsonObject{
        {QStringLiteral("node"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#112233")}}},
        {QStringLiteral("canvas"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#ff00ff")}}},
        {QStringLiteral("text"), QJsonObject{{QStringLiteral("background"), QStringLiteral("#00ff00")}}},
        {QStringLiteral("editor"), QJsonObject{{QStringLiteral("background"), QStringLiteral("#0000ff")}}},
        {QStringLiteral("console"), QJsonObject{{QStringLiteral("background"), QStringLiteral("#ffff00")}}}};
    canvas.rebuildFromGraph();
    const QImage projectNodeImage = canvas.grab().toImage();
    check(projectNodeImage != globalImage &&
              projectNodeImage.pixelColor(6, 6) == QColor(QStringLiteral("#102030")),
          "project node defaults override the theme while canvas overrides are ignored");
    node->style = QJsonObject{
        {QStringLiteral("node"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#445566")}}}};
    canvas.rebuildFromGraph();
    const QImage overrideImage = canvas.grab().toImage();
    check(overrideImage != projectNodeImage,
          "a node override takes precedence over the project node defaults");

    const QJsonObject saved = graph->toJson();
    Graph loaded;
    const bool loadedOk = loaded.fromJson(saved);
    const QJsonObject loadedStyle = loaded.style;
    check(loadedOk &&
              loadedStyle.value(QStringLiteral("node")).toObject()
                      .value(QStringLiteral("background")).toString() ==
                  QStringLiteral("#112233") &&
              !loadedStyle.contains(QStringLiteral("canvas")) &&
              !loadedStyle.contains(QStringLiteral("text")) &&
              !loadedStyle.contains(QStringLiteral("editor")) &&
              !loadedStyle.contains(QStringLiteral("console")),
          "only project node defaults persist in the project JSON");
    econograph::theme::setGlobalAppearance(QJsonObject{});
}

void runTextViewAppearanceTest() {
    using namespace econograph;
    const QString family =
        QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    econograph::theme::setGlobalAppearance(QJsonObject{
        {QStringLiteral("text"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#102030")},
                     {QStringLiteral("text"), QStringLiteral("#f0f0f0")},
                     {QStringLiteral("heading"), QStringLiteral("#ff8800")},
                     {QStringLiteral("status"), QStringLiteral("#00aa88")},
                     {QStringLiteral("fontFamily"), family},
                     {QStringLiteral("fontSize"), 14}}}});
    auto* graph = new Graph;
    graph->style = QJsonObject{
        {QStringLiteral("text"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#999999")}}}};
    const int id = graph->addNode(0, 0, NodeType::Dedicated);
    Node* node = graph->find(id);
    node->nIn = 0;
    node->nOut = 1;
    node->outputs.assign(1, PortValue{});
    node->outputs[0].kind = PortKind::Text;
    node->outputs[0].hasValue = true;
    node->outputs[0].text = QStringLiteral("OLS summary\nR2 = 0.81");
    GraphCanvas canvas(graph);
    LiveTextView view(&canvas, id, 0, QStringLiteral("OLS summary"), false);
    auto* textEdit = view.findChild<QPlainTextEdit*>(
        QStringLiteral("econographTextView"));
    auto* heading = view.findChild<QLabel*>(
        QStringLiteral("econographTextHeading"));
    auto* status = view.findChild<QLabel*>(
        QStringLiteral("econographTextStatus"));
    check(textEdit && textEdit->font().pointSize() == 14 &&
              textEdit->font().family() == family &&
              textEdit->styleSheet().contains(QStringLiteral("#102030")) &&
              textEdit->styleSheet().contains(QStringLiteral("#f0f0f0")),
          "Text output applies global theme colors and font");
    check(heading && heading->styleSheet().contains(QStringLiteral("#ff8800")) &&
              status && status->styleSheet().contains(QStringLiteral("#00aa88")) &&
              view.styleSheet().contains(QStringLiteral("#102030")),
          "Text output applies global theme heading, status and background");

    econograph::theme::setGlobalAppearance(QJsonObject{
        {QStringLiteral("text"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#010203")},
                     {QStringLiteral("fontSize"), 18}}}});
    view.refreshAppearance();
    check(textEdit && textEdit->font().pointSize() == 18 &&
              textEdit->styleSheet().contains(QStringLiteral("#010203")),
          "open Text views follow global theme changes live");
    econograph::theme::setGlobalAppearance(QJsonObject{});
}

void runCodeEditorAppearanceTest() {
    using namespace econograph;
    const QString fixedFamily =
        QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    const QString source = QStringLiteral(
        "@IN[x,1]\n"
        "@OUT[y,1] = x + 1\n"
        "let s = \"@TEXT\"\n"
        "# @GRAPH comment\n");
    QJsonObject style{
        {QStringLiteral("background"), QStringLiteral("#010101")},
        {QStringLiteral("text"), QStringLiteral("#fafafa")},
        {QStringLiteral("gutterBackground"), QStringLiteral("#020202")},
        {QStringLiteral("gutterText"), QStringLiteral("#030303")},
        {QStringLiteral("currentLine"), QStringLiteral("#040404")},
        {QStringLiteral("keyword"), QStringLiteral("#445566")},
        {QStringLiteral("directive"), QStringLiteral("#112233")},
        {QStringLiteral("string"), QStringLiteral("#778899")},
        {QStringLiteral("number"), QStringLiteral("#ddeeff")},
        {QStringLiteral("comment"), QStringLiteral("#aabbcc")},
        {QStringLiteral("fontFamily"), fixedFamily},
        {QStringLiteral("fontSize"), 14}};
    econograph::theme::setGlobalAppearance(QJsonObject{
        {QStringLiteral("editor"), style}});
    CodeEditor editor;
    editor.applyAppearance();
    editor.setPlainText(source);
    QCoreApplication::processEvents();
    auto colorAt = [&editor](int pos) {
        const QTextBlock block = editor.document()->findBlock(pos);
        const int relative = pos - block.position();
        if (!block.isValid() || !block.layout()) return QString();
        for (const QTextLayout::FormatRange& range : block.layout()->formats()) {
            if (relative >= range.start &&
                relative < range.start + range.length) {
                return range.format.foreground().color().name();
            }
        }
        return QString();
    };
    const int atIn = source.indexOf(QStringLiteral("@IN"));
    const int atOut = source.indexOf(QStringLiteral("@OUT"));
    const int atText = source.indexOf(QStringLiteral("@TEXT"));
    const int atGraph = source.indexOf(QStringLiteral("@GRAPH"));
    const int letPos = source.indexOf(QStringLiteral("let"));
    const int numberPos = source.indexOf(QStringLiteral("1"));
    check(editor.font().pointSize() == 14 &&
              editor.font().family() == fixedFamily &&
              editor.styleSheet().contains(QStringLiteral("#010101")) &&
              editor.styleSheet().contains(QStringLiteral("#fafafa")),
          "code editor applies global theme background, text color and font");
    check(!editor.toPlainText().isEmpty() && atIn >= 0 && atOut >= 0 &&
              colorAt(atIn) == QStringLiteral("#112233") &&
              colorAt(atOut) == QStringLiteral("#112233"),
          "@ directives use the global theme directive highlight color");
    check(atText >= 0 && colorAt(atText) == QStringLiteral("#778899") &&
              atGraph >= 0 && colorAt(atGraph) == QStringLiteral("#aabbcc") &&
              colorAt(letPos) == QStringLiteral("#445566") &&
              colorAt(numberPos) == QStringLiteral("#ddeeff"),
          "strings, comments, keywords and numbers keep their own highlights");

    QJsonObject changed = style;
    changed[QStringLiteral("directive")] = QStringLiteral("#abcdef");
    changed[QStringLiteral("fontSize")] = 16;
    econograph::theme::setGlobalAppearance(QJsonObject{
        {QStringLiteral("editor"), changed}});
    editor.applyAppearance();
    QCoreApplication::processEvents();
    check(editor.font().pointSize() == 16 &&
              colorAt(atIn) == QStringLiteral("#abcdef"),
          "code editor reapplies global theme appearance live");
    econograph::theme::setGlobalAppearance(QJsonObject{});
}

void runConsoleAppearanceTest() {
    using namespace econograph;
    const QString family =
        QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    econograph::theme::setGlobalAppearance(QJsonObject{
        {QStringLiteral("console"),
         QJsonObject{{QStringLiteral("background"), QStringLiteral("#111213")},
                     {QStringLiteral("text"), QStringLiteral("#e1e2e3")},
                     {QStringLiteral("selection"), QStringLiteral("#445566")},
                     {QStringLiteral("fontFamily"), family},
                     {QStringLiteral("fontSize"), 13}}}});
    const QJsonObject style = econograph::theme::appearanceSection("console");
    QPlainTextEdit log;
    log.setFont(econograph::theme::consoleFont(style));
    log.setStyleSheet(econograph::theme::consoleStyleSheet(log.palette(), style));
    check(log.font().pointSize() == 13 && log.font().family() == family &&
              log.styleSheet().contains(QStringLiteral("#111213")) &&
              log.styleSheet().contains(QStringLiteral("#e1e2e3")) &&
              log.styleSheet().contains(QStringLiteral("#445566")),
          "Console applies global theme background, text, selection and font");
    econograph::theme::setGlobalAppearance(QJsonObject{});
}

void runGraphModificationTest() {
    using namespace econograph;
    auto* graph = new Graph;
    GraphCanvas canvas(graph);
    int changed = 0;
    QObject::connect(&canvas, &GraphCanvas::graphChanged,
                     [&changed]() { ++changed; });
    check(!canvas.isModified(), "fresh canvas starts unmodified");
    canvas.addNode(NodeType::Script, 20, 30);
    check(changed == 1 && canvas.isModified(),
          "adding a node emits graphChanged and marks modified");
    canvas.markSaved();
    check(!canvas.isModified(), "markSaved clears the modified state");
    Node* node = graph->nodes.empty() ? nullptr : &graph->nodes.back();
    if (!node) {
        check(false, "added node exists");
        return;
    }
    node->style[QStringLiteral("node")] =
        QJsonObject{{QStringLiteral("background"), QStringLiteral("#112233")}};
    canvas.notifyGraphChanged();
    check(changed == 2 && canvas.isModified(),
          "style changes can notify and mark modified");
    canvas.markSaved();
    node->executed = true;
    node->outputs.resize(node->nOut);
    check(!canvas.isModified(),
          "runtime-only node state does not mark the project modified");
}

class ProbePlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "probe.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        testHost = host;
        loadPlotBackend(host);
        runTests();
        runServerTests();
        runCanvasTests();
        runNodeStyleTest();
        runCanvasAppearanceTest();
        runTextViewAppearanceTest();
        runCodeEditorAppearanceTest();
        runConsoleAppearanceTest();
        runSelectiveMaterializationTest();
        runGraphModificationTest();
        runCanvasChainTest();
        runDaemonCanvasTest();
        runCanvasFanInTest();
        runCanvasDiamondTest();
        runCanvasRichValueTest();
        runTypedPortsTest();
        runInspectorTest();
        runCanvasIncrementalTest();
        runLiveRuntimeTest();
        runLiveViewTest();
        runGraphSpecTest();
        runExportDirectiveTest();
        runUserMacroTest();
        runTypeErrorStopsRunTest();
        runCanvasShowTest();
        runLoadedProjectTest();
        std::fprintf(stderr, "PROBE_FAILURES=%d\n", failures);
        const int code = failures == 0 ? 0 : 1;
        // initialize() runs before the application event loop starts.
        QTimer::singleShot(0, qApp, [code]() { QCoreApplication::exit(code); });
    }
    QList<QObject*> extensions() override { return {}; }
};

} // namespace

#include "probe.moc"
