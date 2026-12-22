// econograph — node graph engine for econometrics
// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QSize>
#include <QString>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QVariant>
#include <QtGlobal>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace qnesto::sdk {
class PlotBackendInterface;
}

namespace econograph {

// Stable identity for an output port (zero-based port index). Used by the
// observation materialization filter shared by GraphRunner, GraphCanvas and
// the project daemon.
inline quint64 outputKey(int nodeId, int port) {
    return (quint64(quint32(nodeId)) << 32) | quint32(port);
}

// Generous but finite: directives and project files cannot allocate an
// unbounded number of ports.
inline constexpr int kMaxPorts = 64;

enum class PortKind {
    Number, Text, List, Matrix, Bool, Series, DataFrame, Model, Json
};

// Declared port contract. Any accepts every value; List may carry an element
// type, e.g. List<Model>. Nested lists are not supported yet.
enum class PortTypeKind {
    Any, Number, Bool, Text, List, Matrix, DataFrame, Series, Model, Json
};

struct PortType {
    PortTypeKind kind = PortTypeKind::Any;
    PortTypeKind element = PortTypeKind::Any;  // meaningful only for List
    bool elementMixed = false;                 // list with heterogeneous elements
    bool operator==(const PortType& other) const {
        return kind == other.kind && element == other.element &&
               elementMixed == other.elementMixed;
    }
    bool operator!=(const PortType& other) const { return !(*this == other); }
};

QString portTypeName(const PortType& type);
bool parsePortType(const QString& text, PortType* out, QString* error = nullptr);
bool portTypesCompatible(const PortType& source, const PortType& target);

struct PortValue {
    PortKind kind = PortKind::Number;
    double number = 0.0;
    bool boolean = false;
    QString text;
    std::shared_ptr<const std::vector<double>> vec;
    int rows = 0, cols = 0;
    bool hasValue = false;   // false until a run actually produces/copies a value
    // False when only the lightweight descriptor (kind/summary/sessionRef) was
    // delivered; the full rich envelope stays in the Hay session and can be
    // fetched on demand. Always true for locally produced values.
    bool materialized = true;
    QJsonObject rich;        // DataFrame/Model/Series envelope from the runtime
    QString summary;         // display text for rich values
    QString sessionRef;      // variable holding the object in the Hay session
    bool delayed = false;    // value came from a feedback edge (snapshot only)
};

// JSON envelope used by the data plane and the inspector.
QJsonObject portValueEnvelope(const PortValue& value);
// Inverse of portValueEnvelope for values coming back from hay-server.
PortValue portFromEnvelope(const QJsonObject& envelope);
// Wraps a scalar/list value in the envelope used by @INLIST bindings.
QJsonObject listEnvelope(const PortValue& value);

// Human-readable rendering of a port value (empty when it has no value).
QString portValueText(const PortValue& value);

// Declarative file export attached to an output by an @EXPORT directive.
struct ExportSpec {
    int port = -1;            // zero-based output port
    QString path;             // path as written (relative paths use the project dir)
    QString format;           // lower-case extension: csv/tsv/json/txt/md/png/svg/pdf
    bool graph = false;       // image export through the output's @GRAPH spec
    QString error;            // semantic/parse error for this export
};

// Declarative graph attached to a DataFrame output by an @GRAPH block.
// The script text remains the source of truth; this structure is derived by
// setupHayScriptNode() and consumed by the grammar renderer.
struct GraphAes {
    std::string x;
    std::string y;
    std::string color;
    std::string fill;
    std::string group;
    std::string label;
    std::string size;
    std::string alpha;
    std::string shape;
    std::string linetype;
    std::string linewidth;
    std::string angle;
    std::string radius;
    std::string ymin;
    std::string ymax;
    std::string xmin;
    std::string xmax;
    std::string xend;
    std::string yend;
    std::string weight;
    std::string z;
    std::string sample;
};

// Human-readable description for export metadata (labs(alt), else titles).
QString graphDescription(const QJsonObject& spec);

struct GraphLayer {
    std::string geom;        // point, line, path, step, smooth
    GraphAes aes;            // per-layer overrides on top of GraphSpec::aes
    QJsonObject params;      // fixed aesthetics and options
};

struct GraphSpec {
    bool present = false;
    int port = -1;           // zero-based output port
    GraphAes aes;
    std::vector<GraphLayer> layers;
    QJsonObject labs;        // title, subtitle, x, y, caption, ...
    QJsonObject xScale;      // title, limits, trans
    QJsonObject yScale;
    QJsonObject scales;      // color/fill palette settings
    QJsonObject guides;      // guide_legend/guide_colorbar per aesthetic
    QJsonArray annotations;  // annotate() layers
    QJsonObject facet;       // wrap/grid settings
    QString backend;         // optional plot backend id, e.g. "ggnative"
    bool interactive = false; // opt-in zoom/pan/selection for this graph
    int exportWidth = 0;     // optional export width in pixels (0 = default)
    int exportHeight = 0;    // optional export height in pixels (0 = default)
    QJsonArray xlim;         // coord_cartesian limits
    QJsonArray ylim;
    QString coord = QStringLiteral("cartesian");
    QString theme = QStringLiteral("minimal");
    int baseSize = 11;
    QString error;           // parse/semantic error for this graph

    QJsonObject toJson() const;
};

// Renders a DataFrame output with its attached @GRAPH to PNG, SVG or PDF.
// Export dimensions come from @GRAPH export_size when present, else
// defaultSize. Used by @EXPORT from both the interactive canvas and the daemon.
bool exportGraphImage(const GraphSpec& spec, const PortValue& value,
                      qnesto::sdk::PlotBackendInterface* backend,
                      const QSize& defaultSize, bool dark,
                      const QString& path, QString* error = nullptr);

// Merge persisted style overrides (labs/theme/layer params) into a spec.
GraphSpec applyStyleOverrides(const GraphSpec& spec, const QJsonObject& style);

// Declarative live DataFrame view attached to an output by @DATAFRAME.
// Like @GRAPH, the script remains the source of truth and the spec is parsed
// from the script metadata. Options are intentionally kept in a spec object
// so new view capabilities can be added without changing the directive
// grammar.
struct DataFrameViewSpec {
    int port = -1;            // zero-based output port
    QString title;            // optional custom view/tab title
    bool chart = false;       // false = table, true = chart
    int limit = 5000;         // maximum rows displayed (and charted)
    QJsonObject options;      // parsed options, kept for future extensions
    QString error;            // parse/semantic error for this view
};

// Declarative read-only text view attached to a Text output by @TEXT.
// Intended for estimator summaries (str(model)) and other textual outputs.
struct TextViewSpec {
    int port = -1;
    QString title;
    bool wrap = false;        // summaries keep fixed-width alignment by default
    QJsonObject options;
    QString error;
};

enum class NodeType { Dedicated = 0, Script = 1, Scope = 2, Mux = 3 };

// Runtime signals produced by graph macros embedded in a script.
struct ScriptEvents {
    bool stopRequested = false;
    bool pauseRequested = false;
    bool assertFailed = false;
    QString stopReason;
    QString assertMessage;
    std::vector<std::pair<QString, QString>> logs;
    QString console;   // everything the script printed, minus control lines
};

struct Node {
    int id = -1;
    float x = 0, y = 0;
    float width = 120, height = 80;
    NodeType type = NodeType::Dedicated;
    std::string title;
    std::string pluginType;
    int nIn = 1;
    int nOut = 1;
    std::vector<std::string> inLabels;   // labels for input ports (empty = no label)
    std::vector<std::string> outLabels;  // labels for output ports (empty = no label)
    std::vector<double> inDefaults;      // default values for input ports (0 = no default)
    std::vector<PortValue> outputs;   // sized to nOut
    std::vector<PortValue> inputs;    // sized to nIn
    std::vector<PortType> inTypes;    // declared input contracts, sized to nIn
    std::vector<PortType> outTypes;   // declared output contracts, sized to nOut
    std::vector<bool> inListPorts;    // @INLIST: the bound value is always a list
    std::string typeError;            // declaration error, empty when valid
    std::string script;
    QJsonObject style;   // persisted visual overrides from the style editor
    std::string scriptError;
    std::vector<PortValue> initialOutputs;   // @INIT seeds, sized to nOut
    std::vector<GraphSpec> outGraphs;        // @GRAPH views, sized to nOut
    QString graphError;                       // bad @GRAPH selector/block
    std::vector<DataFrameViewSpec> dataFrameViews;  // @DATAFRAME views
    QString dataFrameError;                   // bad @DATAFRAME selector/block
    std::vector<TextViewSpec> textViews;      // @TEXT views
    QString textError;                        // bad @TEXT selector/block
    std::vector<ExportSpec> exports;          // @EXPORT file outputs
    QString exportError;                      // bad @EXPORT directive
    bool traceAll = false;                    // @TRACE without a filter
    std::vector<std::string> traceTokens;     // @TRACE(in1, out2, ...)
    bool hasSeed = false;                     // @SEED(n)
    int seed = 0;
    std::function<void(Node&)> execute;
    std::string state;
    bool executed = false;    // runtime: already visited in the current debug session
    bool breakpoint = false;  // runtime: pause before executing this node in a debug run
    bool dirty = true;        // runtime: must run in the next incremental run
    std::set<int> debugBreakpoints;  // runtime: source lines debugged with hay dap
};

struct Edge {
    int from = -1;
    int fromPort = 0;
    int to = -1;
    int toPort = 0;
    bool feedback = false;   // unit-delay edge: reads the previous iteration
};

struct StepOptions {
    bool converge = false;
    double tolerance = 1e-9;
    int maxIterations = 64;
    bool events = false;
};

struct Graph {
    using OutputSnapshot = std::map<int, std::vector<PortValue>>;

    std::vector<Node> nodes;
    std::vector<Edge> edges;
    int nextId = 0;
    int maxIterations = 64;
    double tolerance = 1e-6;
    // Project option: run all nodes automatically when the project opens.
    bool runOnOpen = false;
    // Project-local appearance override (only node color):
    //   style.node = default palette for nodes without per-node overrides
    QJsonObject style;
    // Directory of the project file, used to resolve relative @LOAD_MACRO
    // paths. Incidental context, not serialized into the project JSON.
    mutable QString macroBaseDir;

    Node* find(int id);
    const Node* find(int id) const;
    int addNode(float x, float y, NodeType t = NodeType::Dedicated);
    bool connect(int from, int fromPort, int to, int toPort);
    void removeNode(int id);
    void removeEdge(int from, int fromPort, int to, int toPort);
    // Drops edges with missing endpoints, out-of-range ports, duplicates and
    // inputs already fed by another wire; marks cycle-closing edges as
    // feedback so the graph stays evaluable.
    void pruneInvalidEdges();
    std::vector<int> topologicalOrder() const;
    // Topological order of the non-feedback edges. Equals the node count when
    // every cycle is broken by at least one feedback edge.
    std::vector<int> evaluationOrder() const;
    bool hasCycle() const;
    bool hasFeedback() const;
    OutputSnapshot snapshotOutputs() const;
    // Largest output change against a previous snapshot; infinite when a
    // value appeared/disappeared or changed kind.
    double outputDelta(const OutputSnapshot& previous) const;
    // Copies the current upstream outputs into this node's input ports and
    // applies declared defaults. Feedback edges read from `previous`.
    void collectInputs(Node& node, const OutputSnapshot* previous = nullptr);
    void step();
    void step(const StepOptions& opt);
    void clear();
    // Parses @IN/@OUT declarations into ports, labels and defaults.
    void setupHayScriptNode(Node& node);
    // Turns a script node into the Hay program for its current inputs.
    std::string scriptProgram(const Node& node) const;
    // Debugging variant: same program plus a line map. sourceLines[i] is the
    // 1-based original script line for generated line i+1 (0 = synthetic,
    // e.g. the injected @SEED line).
    std::string scriptProgramForDebug(const Node& node,
                                      std::vector<int>* sourceLines = nullptr) const;
    // How engine macros are rewritten when binding to variables. Canvas
    // mode keeps ECONO_* control prints for the runtime; Export mode emits
    // plain Hayashi (asserts and prints) for a standalone script.
    enum class BoundMacroStyle { Canvas, Export };

    // Same, but binds inputs/outputs to session variables (hay-server).
    std::string scriptProgramBound(const Node& node,
                                   const std::string& inputPrefix,
                                   const std::string& inputListPrefix,
                                   const std::string& outputPrefix,
                                   BoundMacroStyle style = BoundMacroStyle::Canvas) const;
    // Collects ECONO_* macro events without touching the outputs.
    void parseScriptEvents(const QString& stdoutText, ScriptEvents* events) const;
    // Checks collected inputs and produced outputs against the declared port
    // contracts. The error is empty when everything matches.
    bool validateInputTypes(Node& node, QString* error) const;
    bool validateOutputTypes(const Node& node, QString* error) const;
    // Applies "OUT_n value" lines from a finished run to the node outputs and
    // collects any ECONO_* macro signals.
    void applyScriptOutput(Node& node, const QString& stdoutText,
                          ScriptEvents* events = nullptr);
    // Standalone Hayashi reproduction of the graph, in evaluation order.
    // Empty on error; feedback graphs and non-numeric fan-in are refused.
    QString exportHayScript(const QString& title, QString* error = nullptr) const;

    QJsonObject toJson() const;
    bool fromJson(const QJsonObject& obj);
    bool saveToFile(const QString& path) const;
    bool loadFromFile(const QString& path);
};

} // namespace econograph
