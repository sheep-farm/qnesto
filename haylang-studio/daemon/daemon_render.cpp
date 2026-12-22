// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "daemon_render.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QImage>
#include <QImageWriter>
#include <QJsonObject>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPluginLoader>
#include <QSvgGenerator>

#include <algorithm>
#include <memory>
#include <vector>

#include "daemon_project.h"
#include "sdk/qnesto_plot.h"

using qnesto::sdk::PlotBackendInterface;
using qnesto::sdk::VectorPlotBackendInterface;

namespace econograph {
namespace {

QString stablePdfFamily() {
    const QStringList families = QFontDatabase::families();
    for (const char* candidate : {"DejaVu Sans", "Noto Sans",
                                  "Liberation Sans", "FreeSans"}) {
        const QString name = QString::fromLatin1(candidate);
        if (families.contains(name, Qt::CaseInsensitive)) return name;
    }
    return {};
}

void normalizePdfMetadata(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite)) return;
    QByteArray data = file.readAll();
    for (const char* marker : {"/CreationDate (D:", "/ModDate (D:"}) {
        int position = 0;
        const QByteArray needle(marker);
        while ((position = data.indexOf(needle, position)) >= 0) {
            const int start = position + needle.size();
            for (int i = start; i < start + 14 && i < data.size(); ++i)
                if (data.at(i) >= '0' && data.at(i) <= '9')
                    data[i] = '0';
            position = start + 14;
        }
    }
    const QByteArray fixedDate("2000-01-01T00:00:00+00:00");
    for (const char* marker : {"xmp:CreateDate=\"", "xmp:ModifyDate=\"",
                               "xmp:MetadataDate=\""}) {
        int position = 0;
        const QByteArray needle(marker);
        while ((position = data.indexOf(needle, position)) >= 0) {
            const int start = position + needle.size();
            for (int i = 0; i < fixedDate.size() &&
                            start + i < data.size(); ++i)
                data[start + i] = fixedDate.at(i);
            position = start + fixedDate.size();
        }
    }
    int uuid = 0;
    const QByteArray uuidNeedle("uuid:");
    while ((uuid = data.indexOf(uuidNeedle, uuid)) >= 0) {
        const int start = uuid + uuidNeedle.size();
        for (int i = 0; i < 36 && start + i < data.size(); ++i) {
            const char c = data.at(start + i);
            if (c != '-') data[start + i] = '0';
        }
        uuid = start + 36;
    }
    int id = 0;
    const QByteArray idNeedle("/ID [");
    while ((id = data.indexOf(idNeedle, id)) >= 0) {
        int position = id + idNeedle.size();
        while (position < data.size() && data.at(position) != ']') {
            const char c = data.at(position);
            const bool hex = (c >= '0' && c <= '9') ||
                             (c >= 'a' && c <= 'f') ||
                             (c >= 'A' && c <= 'F');
            if (hex) data[position] = '0';
            ++position;
        }
        id = position + 1;
    }
    file.seek(0);
    file.write(data);
    file.resize(data.size());
}

} // namespace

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

bool renderGraph(DaemonProject& project, const GraphRenderOptions& options,
                 QString* error, QSize* renderedSize) {
    if (options.outputPath.isEmpty()) {
        if (error) *error = QStringLiteral("empty output path");
        return false;
    }
    Graph* graph = project.graph();
    if (!graph) {
        if (error) *error = QStringLiteral("no project graph");
        return false;
    }
    const int portNumber = options.port;
    const int portIndex = std::max(0, portNumber - 1);
    Node* node = nullptr;
    if (!options.node.isEmpty()) {
        bool numeric = false;
        const int id = options.node.toInt(&numeric);
        if (numeric) node = graph->find(id);
        if (!node) {
            if (error)
                *error = QStringLiteral("node '%1' not found").arg(options.node);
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
    const GraphSpec spec = applyStyleOverrides(
        node->outGraphs[portIndex],
        node->style.value(QStringLiteral("ports")).toObject()
            .value(QString::number(portIndex)).toObject());
    const QJsonObject data = portValueEnvelope(node->outputs[portIndex]);
    const QString outputPath = options.outputPath;
    const QString suffix = QFileInfo(outputPath).suffix().toLower();
    if (suffix != QLatin1String("pdf") && suffix != QLatin1String("svg") &&
        suffix != QLatin1String("png")) {
        if (error)
            *error = QStringLiteral("use a .pdf, .svg or .png output");
        return false;
    }
    QDir().mkpath(QFileInfo(outputPath).absolutePath());
    const QString backendPath = findBackendPlugin(options.backend);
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
    qnesto::sdk::PlotExtensionRegistry extensions;
    std::vector<std::unique_ptr<QPluginLoader>> extensionLoaders;
    const QDir pluginDir = QFileInfo(backendPath).absoluteDir();
    for (const QFileInfo& info : pluginDir.entryInfoList(QDir::Files)) {
        const QString path = info.absoluteFilePath();
        if (path == backendPath) continue;
        const QString name = info.fileName();
        if (!name.contains(QLatin1String(".so")) &&
            !name.contains(QLatin1String(".dll")) &&
            !name.contains(QLatin1String(".dylib")))
            continue;
        auto loader = std::make_unique<QPluginLoader>(path);
        QObject* instance = loader->instance();
        auto* extension =
            dynamic_cast<qnesto::sdk::PlotExtensionInterface*>(instance);
        if (!extension) continue;
        for (qnesto::sdk::GeomExtension* geometry : extension->geoms())
            extensions.addGeom(geometry);
        for (qnesto::sdk::StatExtension* stat : extension->stats())
            extensions.addStat(stat);
        for (qnesto::sdk::TransformExtension* transform :
             extension->transforms())
            extensions.addTransform(transform);
        for (qnesto::sdk::PaletteExtension* palette : extension->palettes())
            extensions.addPalette(palette);
        for (qnesto::sdk::ScaleExtension* scale : extension->scales())
            extensions.addScale(scale);
        for (qnesto::sdk::ThemeExtension* theme : extension->themes())
            extensions.addTheme(theme);
        for (qnesto::sdk::AnnotationExtension* annotation :
             extension->annotations())
            extensions.addAnnotation(annotation);
        extensionLoaders.push_back(std::move(loader));
    }
    if (auto* aware = dynamic_cast<qnesto::sdk::PlotExtensionAware*>(backend))
        aware->setPlotExtensions(&extensions);

    const int requestedWidth = options.width > 0
        ? options.width
        : (spec.exportWidth > 0 ? spec.exportWidth : 960);
    const int requestedHeight = options.height > 0
        ? options.height
        : (spec.exportHeight > 0 ? spec.exportHeight : 640);
    const QSize size(std::max(80, requestedWidth),
                     std::max(60, requestedHeight));
    if (renderedSize) *renderedSize = size;
    const bool darkSurface = options.dark || spec.theme == QLatin1String("dark");
    QString renderError;
    if (suffix == QLatin1String("png")) {
        const QImage image =
            backend->render(spec.toJson(), data, size, darkSurface, &renderError);
        QImageWriter pngWriter(outputPath);
        pngWriter.setText(QStringLiteral("Title"),
                          spec.labs.value(QStringLiteral("title")).toString());
        pngWriter.setText(QStringLiteral("Description"),
                          graphDescription(spec.toJson()));
        if (image.isNull() || !pngWriter.write(image)) {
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
        {
            QPdfWriter writer(outputPath);
            writer.setResolution(96);
            writer.setPageSize(QPageSize(QSizeF(size) * 0.75,
                                         QPageSize::Point, QString()));
            writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
            writer.setTitle(graphDescription(spec.toJson()));
            writer.setCreator(QStringLiteral("QNesto Econograph"));
            QPainter painter;
            if (!painter.begin(&writer)) {
                if (error) *error = QStringLiteral("could not open the PDF");
                return false;
            }
            const QString family = stablePdfFamily();
            if (!family.isEmpty()) {
                QFont stable = painter.font();
                stable.setFamily(family);
                painter.setFont(stable);
                // Register both faces in a fixed order before any plot text.
                // Qt's PDF engine assigns font resources on first use, and
                // without this the regular/bold order varies between runs.
                painter.save();
                QFont probe = stable;
                probe.setBold(false);
                painter.setFont(probe);
                painter.drawText(QPointF(-1000, -1000),
                                 QStringLiteral("A"));
                probe.setBold(true);
                painter.setFont(probe);
                painter.drawText(QPointF(-1000, -1000),
                                 QStringLiteral("A"));
                painter.restore();
            }
            const bool ok =
                vector->renderTo(&painter, spec.toJson(), data, size,
                                 darkSurface, &renderError);
            painter.end();
            if (!ok) {
                QFile::remove(outputPath);
                if (error) *error = renderError;
                return false;
            }
        }
        normalizePdfMetadata(outputPath);
        return true;
    }
    QSvgGenerator generator;
    generator.setFileName(outputPath);
    generator.setSize(size);
    generator.setViewBox(QRect(0, 0, size.width(), size.height()));
    generator.setTitle(spec.labs.value(QStringLiteral("title")).toString());
    generator.setDescription(graphDescription(spec.toJson()));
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

} // namespace econograph
