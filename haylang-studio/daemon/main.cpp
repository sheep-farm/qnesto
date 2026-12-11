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
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPluginLoader>
#include <QSvgGenerator>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <cstdio>

#include "daemon_project.h"
#include "daemon_server.h"
#include "sdk/qnesto_plot.h"

using namespace econograph;
using qnesto::sdk::PlotBackendInterface;
using qnesto::sdk::VectorPlotBackendInterface;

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

QString findBackendPlugin(const QString& requested) {
    if (!requested.isEmpty()) return requested;
    const QString env = qEnvironmentVariable("QNESTO_GGNATIVE");
    if (!env.isEmpty()) return env;
    const QString dir = QCoreApplication::applicationDirPath();
    for (const QString& candidate :
         {dir + QStringLiteral("/libggnative.so"),
          dir + QStringLiteral("/../haylang-studio/libggnative.so"),
          dir + QStringLiteral("/../libggnative.so")}) {
        if (QFileInfo::exists(candidate)) return candidate;
    }
    return {};
}

bool renderGraph(DaemonProject& project, const QString& nodeArg,
                 int portNumber, const QString& outputPath,
                 const QString& backendArg, int width, int height, bool dark,
                 QString* error) {
    if (outputPath.isEmpty()) {
        if (error) *error = QStringLiteral("empty output path");
        return false;
    }
    Graph* graph = project.graph();
    if (!graph) {
        if (error) *error = QStringLiteral("no project graph");
        return false;
    }
    const int portIndex = std::max(0, portNumber - 1);
    Node* node = nullptr;
    if (!nodeArg.isEmpty()) {
        bool numeric = false;
        const int id = nodeArg.toInt(&numeric);
        if (numeric) node = graph->find(id);
        if (!node) {
            if (error) *error = QStringLiteral("node '%1' not found").arg(nodeArg);
            return false;
        }
    } else {
        for (Node& candidate : graph->nodes) {
            if (portIndex < int(candidate.outGraphs.size()) &&
                candidate.outGraphs[portIndex].present) {
                node = &candidate;
                break;
            }
        }
        if (!node) {
            for (Node& candidate : graph->nodes) {
                if (!candidate.outGraphs.empty()) {
                    node = &candidate;
                    break;
                }
            }
        }
    }
    if (!node) {
        if (error) *error = QStringLiteral("no @GRAPH output found");
        return false;
    }
    if (portIndex >= int(node->outGraphs.size()) ||
        !node->outGraphs[portIndex].present) {
        if (error)
            *error = QStringLiteral("node %1 has no @GRAPH on output %2")
                         .arg(node->id).arg(portNumber);
        return false;
    }
    if (portIndex >= int(node->outputs.size()) ||
        !node->outputs[portIndex].hasValue) {
        if (error)
            *error = QStringLiteral("node %1 output %2 has no value")
                         .arg(node->id).arg(portNumber);
        return false;
    }
    const GraphSpec& spec = node->outGraphs[portIndex];
    const QJsonObject data = portValueEnvelope(node->outputs[portIndex]);
    const QString suffix = QFileInfo(outputPath).suffix().toLower();
    if (suffix != QLatin1String("pdf") && suffix != QLatin1String("svg") &&
        suffix != QLatin1String("png")) {
        if (error)
            *error = QStringLiteral("use a .pdf, .svg or .png output");
        return false;
    }
    QDir().mkpath(QFileInfo(outputPath).absolutePath());
    const QString backendPath = findBackendPlugin(backendArg);
    if (backendPath.isEmpty()) {
        if (error) *error = QStringLiteral("ggnative backend not found");
        return false;
    }
    QPluginLoader loader(backendPath);
    QObject* instance = loader.instance();
    auto* backend = qobject_cast<PlotBackendInterface*>(instance);
    if (!backend) {
        if (error)
            *error = QStringLiteral("cannot load backend '%1': %2")
                         .arg(backendPath, loader.errorString());
        return false;
    }
    const QSize size(std::max(80, width), std::max(60, height));
    const bool darkSurface = dark || spec.theme == QLatin1String("dark");
    QString renderError;
    if (suffix == QLatin1String("png")) {
        const QImage image =
            backend->render(spec.toJson(), data, size, darkSurface, &renderError);
        if (image.isNull() || !image.save(outputPath)) {
            if (error)
                *error = renderError.isEmpty()
                    ? QStringLiteral("could not write the PNG")
                    : renderError;
            return false;
        }
        return true;
    }
    auto* vector = dynamic_cast<VectorPlotBackendInterface*>(backend);
    if (!vector) {
        if (error)
            *error = QStringLiteral("backend does not support vector export");
        return false;
    }
    if (suffix == QLatin1String("pdf")) {
        QPdfWriter writer(outputPath);
        writer.setResolution(96);
        writer.setPageSize(QPageSize(QSizeF(size) * 0.75,
                                     QPageSize::Point, QString()));
        writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
        writer.setTitle(spec.labs.value(QStringLiteral("title")).toString());
        writer.setCreator(QStringLiteral("QNesto Econograph"));
        QPainter painter;
        if (!painter.begin(&writer)) {
            if (error) *error = QStringLiteral("could not open the PDF");
            return false;
        }
        const bool ok = vector->renderTo(&painter, spec.toJson(), data, size,
                                         darkSurface, &renderError);
        painter.end();
        if (!ok) {
            QFile::remove(outputPath);
            if (error) *error = renderError;
            return false;
        }
        return true;
    }
    QSvgGenerator generator;
    generator.setFileName(outputPath);
    generator.setSize(size);
    generator.setViewBox(QRect(0, 0, size.width(), size.height()));
    generator.setTitle(spec.labs.value(QStringLiteral("title")).toString());
    generator.setDescription(QStringLiteral("QNesto Econograph export"));
    QPainter painter;
    if (!painter.begin(&generator)) {
        if (error) *error = QStringLiteral("could not open the SVG");
        return false;
    }
    const bool ok = vector->renderTo(&painter, spec.toJson(), data, size,
                                     darkSurface, &renderError);
    painter.end();
    if (!ok) {
        QFile::remove(outputPath);
        if (error) *error = renderError;
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char* argv[]) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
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
        if (!renderGraph(project, parser.value(nodeOption),
                         parser.value(portOption).toInt(), outputPath,
                         parser.value(backendOption),
                         parser.value(widthOption).toInt(),
                         parser.value(heightOption).toInt(),
                         parser.isSet(darkOption), &renderError)) {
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
    return failed ? 1 : 0;
}
