// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

// qnesto-daemon — headless project runner.
//
// Usage:
//   qnesto-daemon run project.json [--out DIR] [--json] [--quiet]
//   qnesto-daemon run project.json --render graph.pdf|svg|png [--backend PATH]
//
// The GUI-to-daemon socket protocol is the next layer; this entry point
// already exercises the same GraphRunner used by the canvas, so headless and
// interactive runs share ordering, feedback convergence and the Hay session.

#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPluginLoader>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <vector>
#if defined(__linux__) || defined(__APPLE__)
#include <sys/resource.h>
#include <unistd.h>
#endif
#include <cstdio>

#include "daemon_project.h"
#include "daemon_render.h"
#include "daemon_server.h"
#include "sdk/qnesto_plot.h"

using namespace econograph;
using qnesto::sdk::PlotBackendInterface;

namespace {

QString csvField(const QString& value) {
    if (!value.contains(QLatin1Char(',')) && !value.contains(QLatin1Char('"')) &&
        !value.contains(QLatin1Char('\n')))
        return value;
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

bool writeDataFrameCsv(const PortValue& value, const QString& path, QString* error) {
    const QJsonArray columns = value.rich.value(QStringLiteral("columns")).toArray();
    if (columns.isEmpty()) {
        if (error) *error = QStringLiteral("DataFrame has no columns");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = file.errorString();
        return false;
    }
    QTextStream out(&file);
    QStringList names;
    QVector<QJsonArray> values;
    int rows = 0;
    for (const QJsonValue& entry : columns) {
        const QJsonObject column = entry.toObject();
        names << csvField(column.value(QStringLiteral("name")).toString());
        const QJsonArray columnValues =
            column.value(QStringLiteral("values")).toArray();
        values << columnValues;
        rows = std::max(rows, int(columnValues.size()));
    }
    out << names.join(QLatin1Char(',')) << '\n';
    for (int row = 0; row < rows; ++row) {
        QStringList fields;
        for (const QJsonArray& column : values)
            fields << csvField(row < column.size()
                                   ? column.at(row).toVariant().toString()
                                   : QString());
        out << fields.join(QLatin1Char(',')) << '\n';
    }
    return out.status() == QTextStream::Ok;
}

QString safeName(const QString& text) {
    QString name;
    for (QChar c : text) {
        if (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_'))
            name += c;
        else
            name += QLatin1Char('_');
    }
    while (name.contains(QStringLiteral("__")))
        name.replace(QStringLiteral("__"), QStringLiteral("_"));
    name = name.trimmed();
    while (name.startsWith(QLatin1Char('_'))) name.remove(0, 1);
    while (name.endsWith(QLatin1Char('_'))) name.chop(1);
    return name.isEmpty() ? QStringLiteral("output") : name;
}

class ExportBackendHolder {
public:
    ~ExportBackendHolder() { delete loader; }
    PlotBackendInterface* get() {
        if (loader) return backend;
        const QString path = findBackendPlugin({});
        if (path.isEmpty()) {
            error = QStringLiteral("plot backend not found");
            return nullptr;
        }
        loader = new QPluginLoader(path);
        QObject* instance = loader->instance();
        backend = qobject_cast<PlotBackendInterface*>(instance);
        if (!backend) {
            error = loader->errorString();
            delete loader;
            loader = nullptr;
        }
        return backend;
    }
    QString error;
    QPluginLoader* loader = nullptr;
    PlotBackendInterface* backend = nullptr;
};

void configureGraphExports(GraphRunner* runner) {
    if (!runner) return;
    auto holder = std::make_shared<ExportBackendHolder>();
    runner->setGraphExportRenderer(
        [holder](const GraphSpec& spec, const PortValue& value,
                 const QString& path, QString* error) {
            PlotBackendInterface* backend = holder->get();
            if (!backend) {
                if (error)
                    *error = holder->error.isEmpty()
                        ? QStringLiteral("plot backend not found")
                        : holder->error;
                return false;
            }
            const bool dark = spec.theme == QLatin1String("dark");
            return exportGraphImage(spec, value, backend, QSize(960, 640),
                                    dark, path, error);
        });
}

} // namespace

int main(int argc, char* argv[]) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    // Deterministic PDF object order: Qt's PDF engine walks a QHash of font
    // resources, whose iteration order depends on the per-process seed. The
    // seed is read during Qt initialisation, so re-exec once with the
    // variable present instead of setting it after static initialisers ran.
    if (qEnvironmentVariableIsEmpty("QT_HASH_SEED") &&
        qEnvironmentVariableIsEmpty("QNESTO_HASH_SEED_READY")) {
        qputenv("QT_HASH_SEED", "0");
        qputenv("QNESTO_HASH_SEED_READY", "1");
#if defined(Q_OS_LINUX)
        std::vector<char*> args;
        args.reserve(argc + 1);
        for (int i = 0; i < argc; ++i) args.push_back(argv[i]);
        args.push_back(nullptr);
        execv("/proc/self/exe", args.data());
#elif defined(Q_OS_MACOS)
        std::vector<char*> args;
        args.reserve(argc + 1);
        for (int i = 0; i < argc; ++i) args.push_back(argv[i]);
        args.push_back(nullptr);
        execv(argv[0], args.data());
#endif
    }
    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("qnesto-daemon"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Headless project runner for QNesto."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("command"),
                                 QStringLiteral("Command: run or serve"));
    parser.addPositionalArgument(QStringLiteral("project"),
                                 QStringLiteral("Project JSON file"));
    QCommandLineOption outOption({QStringLiteral("o"), QStringLiteral("out")},
                                 QStringLiteral("Write DataFrames to this directory."),
                                 QStringLiteral("dir"));
    QCommandLineOption jsonOption(QStringLiteral("json"),
                                  QStringLiteral("Print output envelopes as JSON."));
    QCommandLineOption quietOption({QStringLiteral("q"), QStringLiteral("quiet")},
                                   QStringLiteral("Do not print execution logs."));
    QCommandLineOption projectOption(
        {QStringLiteral("p"), QStringLiteral("project")},
        QStringLiteral("Project JSON file."), QStringLiteral("path"));
    QCommandLineOption socketOption(
        QStringLiteral("socket"),
        QStringLiteral("Local socket name used by serve."), QStringLiteral("name"));
    QCommandLineOption renderOption(
        QStringLiteral("render"),
        QStringLiteral("Render a @GRAPH to PDF, SVG or PNG."), QStringLiteral("path"));
    QCommandLineOption nodeOption(
        QStringLiteral("node"),
        QStringLiteral("Node id for --render."), QStringLiteral("id"));
    QCommandLineOption portOption(
        QStringLiteral("port"),
        QStringLiteral("One-based output port for --render."),
        QStringLiteral("port"), QStringLiteral("1"));
    QCommandLineOption backendOption(
        QStringLiteral("backend"),
        QStringLiteral("Plot backend plugin path for --render."),
        QStringLiteral("path"));
    QCommandLineOption widthOption(
        QStringLiteral("width"),
        QStringLiteral("Render width in pixels."), QStringLiteral("px"),
        QStringLiteral("960"));
    QCommandLineOption heightOption(
        QStringLiteral("height"),
        QStringLiteral("Render height in pixels."), QStringLiteral("px"),
        QStringLiteral("640"));
    QCommandLineOption darkOption(
        QStringLiteral("dark"),
        QStringLiteral("Render the dark surface."));
    QCommandLineOption timeoutOption(
        QStringLiteral("timeout"),
        QStringLiteral("Timeout in seconds (0 disables)."),
        QStringLiteral("seconds"), QStringLiteral("300"));
    parser.addOption(outOption);
    parser.addOption(jsonOption);
    parser.addOption(quietOption);
    parser.addOption(projectOption);
    parser.addOption(socketOption);
    parser.addOption(renderOption);
    parser.addOption(nodeOption);
    parser.addOption(portOption);
    parser.addOption(backendOption);
    parser.addOption(widthOption);
    parser.addOption(heightOption);
    parser.addOption(darkOption);
    parser.addOption(timeoutOption);
    parser.process(app);

    const QStringList positional = parser.positionalArguments();
    if (positional.isEmpty()) parser.showHelp(2);
    const QString command = positional.first();
    if (command != QLatin1String("run") && command != QLatin1String("serve")) {
        std::fprintf(stderr, "qnesto-daemon: unknown command '%s'\n",
                     command.toUtf8().constData());
        return 2;
    }
    QString projectPath = parser.value(projectOption);
    if (projectPath.isEmpty() && positional.size() >= 2)
        projectPath = positional.at(1);

    if (command == QLatin1String("serve")) {
        DaemonProject serveProject;
        QString serveError;
        if (!projectPath.isEmpty() &&
            !serveProject.load(projectPath, &serveError)) {
            std::fprintf(stderr, "qnesto-daemon: %s\n",
                         serveError.toUtf8().constData());
            return 2;
        }
        configureGraphExports(serveProject.runner());
        DaemonServer server(&serveProject);
        const QString socketName = parser.value(socketOption).isEmpty()
            ? QStringLiteral("qnesto-%1").arg(QCoreApplication::applicationPid())
            : parser.value(socketOption);
        if (!server.listen(socketName, &serveError)) {
            std::fprintf(stderr, "qnesto-daemon: cannot listen on %s: %s\n",
                         socketName.toUtf8().constData(),
                         serveError.toUtf8().constData());
            return 2;
        }
        std::printf("{\"event\":\"listening\",\"socket\":\"%s\"}\n",
                    server.socketName().toUtf8().constData());
        std::fflush(stdout);
        return app.exec();
    }

    if (projectPath.isEmpty()) parser.showHelp(2);
    if (!QFileInfo::exists(projectPath)) {
        std::fprintf(stderr, "qnesto-daemon: project not found: %s\n",
                     projectPath.toUtf8().constData());
        return 2;
    }

    DaemonProject project;
    QString error;
    if (!project.load(projectPath, &error)) {
        std::fprintf(stderr, "qnesto-daemon: %s\n", error.toUtf8().constData());
        return 2;
    }
    GraphRunner* runner = project.runner();
    configureGraphExports(runner);
    const bool quiet = parser.isSet(quietOption);
    const bool asJson = parser.isSet(jsonOption);
    const bool writeFiles = parser.isSet(outOption);
    const QString outDir = parser.value(outOption);
    if (writeFiles && !QDir().mkpath(outDir)) {
        std::fprintf(stderr, "qnesto-daemon: cannot create %s\n",
                     outDir.toUtf8().constData());
        return 2;
    }

    QObject::connect(runner, &GraphRunner::logMessage, &app,
                     [quiet](const QString& text) {
                         if (!quiet)
                             std::fprintf(stderr, "%s\n", text.toUtf8().constData());
                     });

    bool finished = false;
    bool timedOut = false;
    auto finish = [&]() {
        if (finished) return;
        finished = true;
        QCoreApplication::quit();
    };
    QObject::connect(runner, &GraphRunner::debugFinished, &app, finish);
    QObject::connect(runner, &GraphRunner::runStateChanged, &app,
                     [runner, finish](bool running) {
                         if (!running && !runner->hasSession()) finish();
                     });

    const int timeoutSeconds = parser.value(timeoutOption).toInt();
    if (timeoutSeconds > 0) {
        QTimer::singleShot(timeoutSeconds * 1000, &app, [&]() {
            timedOut = true;
            runner->stopRun();
            finish();
        });
    }

    runner->startRun();
    if (!finished && (runner->hasSession() || runner->isRunning()))
        app.exec();

    Graph* graph = project.graph();
    bool failed = timedOut;
    if (timedOut)
        std::fprintf(stderr, "qnesto-daemon: timed out after %d s\n", timeoutSeconds);

    QJsonArray results;
    bool anyExecuted = false;
    for (const Node& node : graph->nodes) {
        if (node.executed) anyExecuted = true;
        const QString title = node.title.empty()
            ? QStringLiteral("node") : QString::fromStdString(node.title);
        if (!node.scriptError.empty()) {
            failed = true;
            std::fprintf(stderr, "qnesto-daemon: %s: %s\n",
                         title.toUtf8().constData(), node.scriptError.c_str());
        }
        for (int port = 0; port < int(node.outputs.size()); ++port) {
            const PortValue& value = node.outputs[port];
            if (!value.hasValue || portValueText(value).isEmpty()) continue;
            const QString label =
                port < int(node.outLabels.size()) && !node.outLabels[port].empty()
                    ? QString::fromStdString(node.outLabels[port])
                    : QString::number(port + 1);
            const QString text = portValueText(value);
            results.append(QJsonObject{{QStringLiteral("node"), node.id},
                                       {QStringLiteral("title"), title},
                                       {QStringLiteral("port"), port + 1},
                                       {QStringLiteral("label"), label},
                                       {QStringLiteral("value"),
                                        portValueEnvelope(value)}});
            if (!asJson)
                std::printf("%s / %s = %s\n", title.toUtf8().constData(),
                            label.toUtf8().constData(), text.toUtf8().constData());
            if (writeFiles && value.kind == PortKind::DataFrame) {
                const QString name = QStringLiteral("%1_%2.csv")
                                         .arg(node.id).arg(safeName(label));
                QString writeError;
                if (!writeDataFrameCsv(value, QDir(outDir).filePath(name),
                                       &writeError)) {
                    failed = true;
                    std::fprintf(stderr, "qnesto-daemon: %s: %s\n",
                                 name.toUtf8().constData(),
                                 writeError.toUtf8().constData());
                }
            }
        }
    }

    if (!anyExecuted) {
        failed = true;
        std::fprintf(stderr, "qnesto-daemon: no node executed\n");
    }
    if (parser.isSet(renderOption)) {
        QString renderError;
        const QString outputPath = parser.value(renderOption);
        GraphRenderOptions renderOptions;
        renderOptions.node = parser.value(nodeOption);
        renderOptions.port = parser.value(portOption).toInt();
        renderOptions.outputPath = outputPath;
        renderOptions.backend = parser.value(backendOption);
        if (parser.isSet(widthOption))
            renderOptions.width = parser.value(widthOption).toInt();
        if (parser.isSet(heightOption))
            renderOptions.height = parser.value(heightOption).toInt();
        renderOptions.dark = parser.isSet(darkOption);
        if (!renderGraph(project, renderOptions, &renderError)) {
            failed = true;
            std::fprintf(stderr, "qnesto-daemon: render: %s\n",
                         renderError.toUtf8().constData());
        } else {
            std::printf("Rendered %s\n", outputPath.toUtf8().constData());
        }
    }
    if (asJson && !results.isEmpty())
        std::printf("%s\n",
                    QJsonDocument(results).toJson(QJsonDocument::Indented)
                        .constData());
    if (writeFiles) {
        QFile file(QDir(outDir).filePath(QStringLiteral("results.json")));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
            file.write(QJsonDocument(results).toJson(QJsonDocument::Indented)) < 0) {
            failed = true;
            std::fprintf(stderr, "qnesto-daemon: cannot write results.json\n");
        }
    }
#if defined(__linux__) || defined(__APPLE__)
    if (qEnvironmentVariableIsSet("QNESTO_REPORT_RSS")) {
        struct rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(__APPLE__)
            const long rssKb = usage.ru_maxrss / 1024;
#else
            const long rssKb = usage.ru_maxrss;
#endif
            std::fprintf(stderr, "maxrss_kb=%ld\n", rssKb);
        }
    }
#endif
    return failed ? 1 : 0;
}
