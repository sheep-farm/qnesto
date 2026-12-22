// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_engine.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cmath>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QImage>
#include <QImageWriter>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#if !defined(Q_OS_WASM)
#include <QSvgGenerator>
#endif
#include <QStringList>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <limits>

#include "sdk/qnesto_plot.h"
#include <map>
#include <queue>
#include <set>

namespace econograph {

static PortType portTypeOfValue(const PortValue& value);

namespace {

std::string trimCopy(std::string text) {
    while (!text.empty() && std::isspace((unsigned char)text.front())) text.erase(text.begin());
    while (!text.empty() && std::isspace((unsigned char)text.back())) text.pop_back();
    return text;
}

std::string unquoteCopy(std::string text) {
    text = trimCopy(text);
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        text = text.substr(1, text.size() - 2);
        std::string unescaped;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '\\' && i + 1 < text.size()) unescaped += text[++i];
            else unescaped += text[i];
        }
        return unescaped;
    }
    return text;
}

std::string quoteHay(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '\\' || c == '"') out += '\\';
        out += c;
    }
    out += '"';
    return out;
}

size_t findClosing(const std::string& text, size_t openIndex) {
    if (openIndex >= text.size()) return std::string::npos;
    const char open = text[openIndex];
    const char close = open == '(' ? ')' : ']';
    int depth = 0;
    bool quoted = false;
    for (size_t i = openIndex; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') { quoted = true; continue; }
        if (c == open) ++depth;
        else if (c == close && --depth == 0) return i;
    }
    return std::string::npos;
}

std::vector<std::string> splitArguments(const std::string& text) {
    std::vector<std::string> args;
    std::string current;
    int paren = 0, bracket = 0;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            current += c;
            if (c == '\\' && i + 1 < text.size()) current += text[++i];
            else if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') { quoted = true; current += c; continue; }
        if (c == '(') ++paren;
        if (c == ')') --paren;
        if (c == '[') ++bracket;
        if (c == ']') --bracket;
        if (c == ',' && paren == 0 && bracket == 0) {
            args.push_back(trimCopy(current));
            current.clear();
            continue;
        }
        current += c;
    }
    if (!trimCopy(current).empty() || !args.empty()) args.push_back(trimCopy(current));
    return args;
}

struct DirectiveCall {
    size_t begin = std::string::npos;
    size_t end = std::string::npos;
    bool hasArgs = false;
    std::vector<std::string> args;
};

bool scanDirective(const std::string& text, const std::string& name,
                   size_t from, DirectiveCall& call) {
    size_t pos = text.find(name, from);
    while (pos != std::string::npos) {
        const size_t after = pos + name.size();
        if (after >= text.size() ||
            (!std::isalnum((unsigned char)text[after]) && text[after] != '_')) {
            call.begin = pos;
            if (after < text.size() && (text[after] == '(' || text[after] == '[')) {
                const size_t close = findClosing(text, after);
                if (close != std::string::npos) {
                    call.hasArgs = true;
                    call.args = splitArguments(text.substr(after + 1, close - after - 1));
                    call.end = close + 1;
                    return true;
                }
            }
            call.hasArgs = false;
            call.args.clear();
            call.end = after;
            return true;
        }
        pos = text.find(name, after);
    }
    return false;
}

std::string valueToHay(const PortValue& value) {
    if (!value.hasValue) return "0";
    switch (value.kind) {
    case PortKind::Number:
        return QString::number(value.number, 'g', 17).toStdString();
    case PortKind::Bool:
        return value.boolean ? "true" : "false";
    case PortKind::Text:
        return quoteHay(value.text.toStdString());
    case PortKind::List: {
        if (!value.vec) return "[]";
        std::string text = "[";
        for (size_t i = 0; i < value.vec->size(); ++i) {
            if (i) text += ", ";
            text += QString::number((*value.vec)[i], 'g', 17).toStdString();
        }
        return text + "]";
    }
    case PortKind::Matrix:
    case PortKind::Series:
    case PortKind::DataFrame:
    case PortKind::Model:
    case PortKind::Json:
        return "0";
    }
    return "0";
}

std::string stripDirectives(std::string text, const std::string& name) {
    DirectiveCall call;
    size_t from = 0;
    while (scanDirective(text, name, from, call)) {
        text.erase(call.begin, call.end - call.begin);
        from = call.begin;
    }
    return text;
}

bool reachesForward(const std::vector<Edge>& edges, int start, int goal) {
    if (start == goal) return true;
    std::vector<int> stack{start};
    std::set<int> seen{start};
    while (!stack.empty()) {
        const int current = stack.back();
        stack.pop_back();
        for (const auto& edge : edges) {
            if (edge.feedback || edge.from != current) continue;
            if (edge.to == goal) return true;
            if (seen.insert(edge.to).second) stack.push_back(edge.to);
        }
    }
    return false;
}

bool traceTokenIsPort(const Node& node, const std::string& token) {
    if (token == "all" || token == "in" || token == "out") return true;
    for (const auto& label : node.inLabels)
        if (!label.empty() && token == label) return true;
    for (const auto& label : node.outLabels)
        if (!label.empty() && token == label) return true;
    try {
        const int index = std::stoi(token);
        return index >= 1 && index <= std::max(node.nIn, node.nOut);
    } catch (...) {
        return false;
    }
}

// @TRACE(port, ...) selects ports; anything else is an expression and is
// displayed at runtime, like the language's own display facilities.
std::string rewriteTraceExpressions(const Node& node, std::string text) {
    size_t from = 0;
    DirectiveCall call;
    while (scanDirective(text, "@TRACE", from, call)) {
        std::string replacement;
        for (const auto& arg : call.args) {
            if (traceTokenIsPort(node, unquoteCopy(arg))) continue;
            if (!replacement.empty()) replacement += "\n";
            replacement += "print((" + arg + "))";
        }
        text.replace(call.begin, call.end - call.begin, replacement);
        from = call.begin + replacement.size();
    }
    return text;
}


// ── User-defined macros ────────────────────────────────────────────────────
// @MACRO[name](params) { body } defines a textual macro written in Hayashi.
// @[name](args) expands it; @LOAD_MACRO("file") loads definitions from a file.
// Definitions are removed before execution and invocations are expanded before
// @GRAPH parsing, directive scanning and the language runtime.

struct MacroParam {
    std::string name;
    bool hasDefault = false;
    std::string defaultValue;
};

struct MacroDefinition {
    std::string name;
    std::vector<MacroParam> params;
    std::string body;
    std::string source;
    int line = 1;
};

struct MacroRegistry {
    std::map<std::string, MacroDefinition> definitions;
};

size_t findGraphBrace(const std::string& text, size_t openIndex);

bool isMacroIdentifier(const std::string& name) {
    if (name.empty()) return false;
    if (!(std::isalpha((unsigned char)name[0]) || name[0] == '_')) return false;
    for (size_t i = 1; i < name.size(); ++i) {
        if (!(std::isalnum((unsigned char)name[i]) || name[i] == '_')) return false;
    }
    return true;
}

int macroLineAt(const std::string& text, size_t offset) {
    int line = 1;
    const size_t limit = std::min(offset, text.size());
    for (size_t i = 0; i < limit; ++i)
        if (text[i] == '\n') ++line;
    return line;
}

std::string macroNewlinePad(const std::string& text, size_t begin, size_t end) {
    int newlines = 0;
    for (size_t i = begin; i < end && i < text.size(); ++i)
        if (text[i] == '\n') ++newlines;
    return std::string(newlines, '\n');
}

std::string macroErrorAssert(const std::string& message) {
    return "@ASSERT(0, " + quoteHay(message) + ")";
}

bool parseMacroParams(const std::string& raw,
                      std::vector<MacroParam>* params, std::string* error) {
    params->clear();
    if (trimCopy(raw).empty()) return true;
    for (const std::string& rawPart : splitArguments(raw)) {
        const std::string part = trimCopy(rawPart);
        if (part.empty()) {
            *error = "empty macro parameter";
            return false;
        }
        MacroParam param;
        const size_t equals = part.find('=');
        if (equals != std::string::npos) {
            param.name = trimCopy(part.substr(0, equals));
            param.hasDefault = true;
            param.defaultValue = trimCopy(part.substr(equals + 1));
        } else {
            param.name = part;
        }
        if (!isMacroIdentifier(param.name)) {
            *error = "invalid parameter name '" + param.name + "'";
            return false;
        }
        if (param.hasDefault && param.defaultValue.empty()) {
            *error = "parameter '" + param.name + "' has an empty default";
            return false;
        }
        for (const MacroParam& existing : *params) {
            if (existing.name == param.name) {
                *error = "parameter '" + param.name + "' is repeated";
                return false;
            }
        }
        params->push_back(param);
    }
    return true;
}

// A call argument is named only when it starts with a bare identifier followed
// by a single '='; comparisons (==, !=, <=, >=) and quoted text stay positional.
bool namedMacroArgument(const std::string& arg, std::string* name,
                        std::string* value) {
    int paren = 0, bracket = 0;
    bool quoted = false;
    for (size_t i = 0; i < arg.size(); ++i) {
        const char c = arg[i];
        if (quoted) {
            if (c == '\\') ++i;
            else if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') { quoted = true; continue; }
        if (c == '(') ++paren;
        else if (c == ')') --paren;
        else if (c == '[') ++bracket;
        else if (c == ']') --bracket;
        if (c != '=' || paren != 0 || bracket != 0) continue;
        if (i + 1 < arg.size() && arg[i + 1] == '=') continue;
        if (i > 0 && (arg[i - 1] == '=' || arg[i - 1] == '!' ||
                      arg[i - 1] == '<' || arg[i - 1] == '>'))
            continue;
        const std::string lhs = trimCopy(arg.substr(0, i));
        if (!isMacroIdentifier(lhs)) continue;
        *name = lhs;
        *value = trimCopy(arg.substr(i + 1));
        return true;
    }
    return false;
}

bool bindMacroArguments(const MacroDefinition& definition,
                        const std::string& rawArgs,
                        std::vector<std::string>* values, std::string* error) {
    values->assign(definition.params.size(), std::string());
    std::vector<bool> bound(definition.params.size(), false);
    size_t positional = 0;
    const std::vector<std::string> args = splitArguments(rawArgs);
    for (const std::string& rawArg : args) {
        const std::string arg = trimCopy(rawArg);
        if (arg.empty()) {
            *error = "empty argument";
            return false;
        }
        std::string key, value;
        if (namedMacroArgument(arg, &key, &value)) {
            int index = -1;
            for (size_t p = 0; p < definition.params.size(); ++p)
                if (definition.params[p].name == key) index = int(p);
            if (index < 0) {
                *error = "unknown parameter '" + key + "'";
                return false;
            }
            if (value.empty()) {
                *error = "parameter '" + key + "' has no value";
                return false;
            }
            if (bound[index]) {
                *error = "parameter '" + key + "' is given twice";
                return false;
            }
            (*values)[index] = value;
            bound[index] = true;
        } else {
            while (positional < definition.params.size() && bound[positional])
                ++positional;
            if (positional >= definition.params.size()) {
                *error = "too many arguments";
                return false;
            }
            (*values)[positional] = arg;
            bound[positional] = true;
            ++positional;
        }
    }
    for (size_t p = 0; p < definition.params.size(); ++p) {
        if (bound[p]) continue;
        if (!definition.params[p].hasDefault) {
            *error = "missing argument '" + definition.params[p].name + "'";
            return false;
        }
        (*values)[p] = definition.params[p].defaultValue;
    }
    return true;
}

std::string substituteMacroParams(const std::string& body,
                                  const MacroDefinition& definition,
                                  const std::vector<std::string>& values) {
    std::string out;
    out.reserve(body.size());
    size_t i = 0;
    while (i < body.size()) {
        if (body[i] == '$' && i + 1 < body.size() && body[i + 1] == '$') {
            out += '$';
            i += 2;
            continue;
        }
        std::string name;
        size_t next = i;
        if (body[i] == '$' && i + 1 < body.size() && body[i + 1] == '{') {
            const size_t close = body.find('}', i + 2);
            if (close != std::string::npos) {
                name = trimCopy(body.substr(i + 2, close - i - 2));
                next = close + 1;
            }
        } else if (body[i] == '$' && i + 1 < body.size() &&
                   (std::isalpha((unsigned char)body[i + 1]) || body[i + 1] == '_')) {
            size_t end = i + 1;
            while (end < body.size() &&
                   (std::isalnum((unsigned char)body[end]) || body[end] == '_'))
                ++end;
            name = body.substr(i + 1, end - i - 1);
            next = end;
        }
        if (!name.empty() && next != i) {
            bool replaced = false;
            for (size_t p = 0; p < definition.params.size(); ++p) {
                if (definition.params[p].name != name) continue;
                out += values[p];
                replaced = true;
                break;
            }
            if (replaced) {
                i = next;
                continue;
            }
            if (body[i + 1] == '{') {
                // Unknown braced placeholder stays as written.
                out.append(body, i, next - i);
                i = next;
                continue;
            }
        }
        out += body[i++];
    }
    return out;
}

QString resolveMacroPath(const QString& raw, const QString& baseDir) {
    QString path = raw.trimmed();
    if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/")))
        path = QDir::homePath() + path.mid(1);
    const QFileInfo info(path);
    if (info.isRelative() && !baseDir.isEmpty())
        return QDir(baseDir).absoluteFilePath(path);
    return info.absoluteFilePath();
}

std::string collectMacros(const std::string& text, const QString& baseDir,
                          bool fileOnly, const QString& sourceName,
                          MacroRegistry& registry, int depth,
                          std::string& error);

bool loadMacroFile(const QString& path, MacroRegistry& registry, int depth,
                   std::string* error) {
    if (depth > 16) {
        *error = "macro include depth exceeded";
        return false;
    }
    if (!path.endsWith(QStringLiteral(".mhay"), Qt::CaseInsensitive)) {
        *error = QStringLiteral("macro file '%1' must use the .mhay extension")
                     .arg(path).toStdString();
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("cannot open macro file '%1': %2")
                     .arg(path, file.errorString()).toStdString();
        return false;
    }
    const std::string content = QString::fromUtf8(file.readAll()).toStdString();
    std::string localError;
    collectMacros(content, QFileInfo(path).absolutePath(), true, path,
                  registry, depth, localError);
    if (!localError.empty()) {
        *error = localError;
        return false;
    }
    return true;
}

std::string collectMacros(const std::string& text, const QString& baseDir,
                          bool fileOnly, const QString& sourceName,
                          MacroRegistry& registry, int depth,
                          std::string& error) {
    std::string out;
    auto report = [&error](const std::string& message) {
        if (error.empty()) error = message;
    };
    auto location = [&text, &sourceName](size_t pos) {
        std::string loc = "line " + std::to_string(macroLineAt(text, pos));
        if (!sourceName.isEmpty()) loc = sourceName.toStdString() + ":" + loc;
        return loc;
    };
    auto atBoundary = [&text](size_t pos, const char* word) {
        const size_t length = std::strlen(word);
        if (text.compare(pos, length, word) != 0) return false;
        const size_t after = pos + length;
        return after >= text.size() ||
               (!std::isalnum((unsigned char)text[after]) && text[after] != '_');
    };
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '#' || (c == '/' && i + 1 < text.size() && text[i + 1] == '/')) {
            size_t end = text.find('\n', i);
            if (end == std::string::npos) end = text.size();
            if (!fileOnly) out.append(text, i, end - i);
            i = end;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            size_t end = text.find("*/", i + 2);
            end = end == std::string::npos ? text.size() : end + 2;
            if (!fileOnly) out.append(text, i, end - i);
            i = end;
            continue;
        }
        if (c == '"') {
            size_t end = i + 1;
            while (end < text.size()) {
                if (text[end] == '\\' && end + 1 < text.size()) { end += 2; continue; }
                if (text[end++] == '"') break;
            }
            if (fileOnly)
                report(location(i) +
                       ": unexpected content in macro file (only @MACRO and @LOAD_MACRO are allowed)");
            else
                out.append(text, i, end - i);
            i = end;
            continue;
        }
        if (c == '@' && atBoundary(i, "@MACRO")) {
            const size_t directiveStart = i;
            size_t cursor = i + 6;
            while (cursor < text.size() &&
                   (text[cursor] == ' ' || text[cursor] == '\t'))
                ++cursor;
            bool ok = true;
            std::string parseError;
            size_t consumed = i + 6;
            MacroDefinition definition;
            definition.source = sourceName.toStdString();
            definition.line = macroLineAt(text, i);
            if (cursor >= text.size() || text[cursor] != '[') {
                ok = false;
                parseError = "@MACRO expects [name]";
            } else {
                const size_t close = text.find(']', cursor + 1);
                if (close == std::string::npos) {
                    ok = false;
                    parseError = "@MACRO name is not closed";
                } else {
                    definition.name = trimCopy(text.substr(cursor + 1, close - cursor - 1));
                    consumed = close + 1;
                    cursor = close + 1;
                    if (!isMacroIdentifier(definition.name)) {
                        ok = false;
                        parseError = "@MACRO name '" + definition.name + "' is invalid";
                    }
                }
            }
            std::string paramsRaw;
            if (ok) {
                while (cursor < text.size() &&
                       (text[cursor] == ' ' || text[cursor] == '\t'))
                    ++cursor;
                if (cursor < text.size() && text[cursor] == '(') {
                    const size_t close = findClosing(text, cursor);
                    if (close == std::string::npos) {
                        ok = false;
                        parseError = "@MACRO parameter list is not closed";
                    } else {
                        paramsRaw = text.substr(cursor + 1, close - cursor - 1);
                        consumed = close + 1;
                        cursor = close + 1;
                    }
                }
            }
            if (ok) {
                std::string paramError;
                if (!parseMacroParams(paramsRaw, &definition.params, &paramError)) {
                    ok = false;
                    parseError = "@MACRO '" + definition.name + "': " + paramError;
                }
            }
            if (ok) {
                while (cursor < text.size() &&
                       (text[cursor] == ' ' || text[cursor] == '\t' ||
                        text[cursor] == '\r' || text[cursor] == '\n'))
                    ++cursor;
                if (cursor >= text.size() || text[cursor] != '{') {
                    ok = false;
                    parseError = "@MACRO '" + definition.name +
                                 "' must be followed by a { ... } body";
                } else {
                    const size_t close = findGraphBrace(text, cursor);
                    if (close == std::string::npos) {
                        ok = false;
                        parseError = "@MACRO '" + definition.name + "' body is not closed";
                    } else {
                        definition.body = trimCopy(
                            text.substr(cursor + 1, close - cursor - 1));
                        consumed = close + 1;
                    }
                }
            }
            if (!ok) {
                const std::string message = location(directiveStart) + ": " + parseError;
                report(message);
                if (!fileOnly) out += macroErrorAssert(message);
                i = std::max(directiveStart + 6, consumed);
                continue;
            }
            if (registry.definitions.count(definition.name)) {
                const std::string message = location(directiveStart) + ": macro '" +
                                            definition.name + "' is already defined";
                report(message);
                if (!fileOnly) out += macroErrorAssert(message);
            } else {
                registry.definitions.emplace(definition.name, definition);
            }
            if (!fileOnly)
                out += macroNewlinePad(text, directiveStart, consumed);
            i = consumed;
            continue;
        }
        if (c == '@' && atBoundary(i, "@LOAD_MACRO")) {
            const size_t directiveStart = i;
            size_t cursor = i + 11;
            while (cursor < text.size() &&
                   (text[cursor] == ' ' || text[cursor] == '\t'))
                ++cursor;
            bool ok = true;
            std::string parseError;
            std::string argsRaw;
            size_t consumed = i + 11;
            if (cursor >= text.size() || text[cursor] != '(') {
                ok = false;
                parseError = "@LOAD_MACRO expects (\"path\")";
            } else {
                const size_t close = findClosing(text, cursor);
                if (close == std::string::npos) {
                    ok = false;
                    parseError = "@LOAD_MACRO is not closed";
                } else {
                    argsRaw = text.substr(cursor + 1, close - cursor - 1);
                    consumed = close + 1;
                }
            }
            std::string loadError;
            if (ok) {
                const std::vector<std::string> args = splitArguments(argsRaw);
                if (args.empty()) {
                    ok = false;
                    loadError = "expected at least one macro file path";
                } else {
                    for (const std::string& rawArg : args) {
                        const std::string pathText = unquoteCopy(rawArg);
                        if (pathText.empty()) {
                            ok = false;
                            loadError = "empty macro file path";
                            break;
                        }
                        const QString resolved = resolveMacroPath(
                            QString::fromStdString(pathText), baseDir);
                        if (!loadMacroFile(resolved, registry, depth + 1, &loadError)) {
                            ok = false;
                            break;
                        }
                    }
                }
            }
            if (!ok) {
                std::string detail = parseError;
                if (detail.empty()) detail = loadError;
                else if (!loadError.empty()) detail += ": " + loadError;
                const std::string message = location(directiveStart) + ": " + detail;
                report(message);
                if (!fileOnly) out += macroErrorAssert(message);
                i = std::max(directiveStart + 11, consumed);
                continue;
            }
            if (!fileOnly)
                out += macroNewlinePad(text, directiveStart, consumed);
            i = consumed;
            continue;
        }
        if (fileOnly) {
            if (!std::isspace((unsigned char)c)) {
                report(location(i) +
                       ": unexpected content in macro file (only @MACRO and @LOAD_MACRO are allowed)");
                size_t end = text.find('\n', i);
                if (end == std::string::npos) break;
                i = end;
                continue;
            }
            ++i;
            continue;
        }
        out += c;
        ++i;
    }
    return out;
}

std::string expandMacroInvocations(const std::string& text,
                                   const MacroRegistry& registry,
                                   std::vector<std::string>& stack,
                                   int depth, std::string& error,
                                   std::vector<int>* outLineMap = nullptr) {
    std::string out;
    out.reserve(text.size());
    if (outLineMap) {
        outLineMap->clear();
        outLineMap->push_back(1);
    }
    auto appendCopy = [&](size_t begin, size_t length) {
        if (!outLineMap) {
            out.append(text, begin, length);
            return;
        }
        int line = macroLineAt(text, begin);
        out.append(text, begin, length);
        for (size_t k = begin; k < begin + length; ++k) {
            if (text[k] == '\n') outLineMap->push_back(++line);
        }
    };
    auto appendGenerated = [&](const std::string& generated, int originLine) {
        out += generated;
        if (!outLineMap) return;
        size_t breaks = 0;
        for (char ch : generated)
            if (ch == '\n') ++breaks;
        outLineMap->insert(outLineMap->end(), breaks, originLine);
    };
    auto report = [&error](const std::string& message) {
        if (error.empty()) error = message;
    };
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '"') {
            size_t end = i + 1;
            while (end < text.size()) {
                if (text[end] == '\\' && end + 1 < text.size()) { end += 2; continue; }
                if (text[end++] == '"') break;
            }
            appendCopy(i, end - i);
            i = end;
            continue;
        }
        if (c == '#' || (c == '/' && i + 1 < text.size() && text[i + 1] == '/')) {
            size_t end = text.find('\n', i);
            if (end == std::string::npos) end = text.size();
            appendCopy(i, end - i);
            i = end;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            size_t end = text.find("*/", i + 2);
            end = end == std::string::npos ? text.size() : end + 2;
            appendCopy(i, end - i);
            i = end;
            continue;
        }
        if (c == '@' && i + 1 < text.size() && text[i + 1] == '[') {
            const size_t closeName = text.find(']', i + 2);
            if (closeName == std::string::npos) {
                appendCopy(i, 1);
                ++i;
                continue;
            }
            const std::string name = trimCopy(text.substr(i + 2, closeName - i - 2));
            if (!isMacroIdentifier(name)) {
                appendCopy(i, 1);
                ++i;
                continue;
            }
            size_t cursor = closeName + 1;
            while (cursor < text.size() &&
                   (text[cursor] == ' ' || text[cursor] == '\t'))
                ++cursor;
            std::string argsRaw;
            size_t end = closeName + 1;
            if (cursor < text.size() && text[cursor] == '(') {
                const size_t closeArgs = findClosing(text, cursor);
                if (closeArgs == std::string::npos) {
                    const std::string message = "line " +
                        std::to_string(macroLineAt(text, i)) +
                        ": macro call '@[" + name + "]' is not closed";
                    report(message);
                    appendGenerated(macroErrorAssert(message), macroLineAt(text, i));
                    i = text.size();
                    continue;
                }
                argsRaw = text.substr(cursor + 1, closeArgs - cursor - 1);
                end = closeArgs + 1;
            }
            const std::string location = "line " + std::to_string(macroLineAt(text, i));
            const auto it = registry.definitions.find(name);
            if (it == registry.definitions.end()) {
                const std::string message =
                    location + ": unknown macro '@[" + name + "]'";
                report(message);
                appendGenerated(macroErrorAssert(message), macroLineAt(text, i));
                i = end;
                continue;
            }
            const MacroDefinition& definition = it->second;
            if (std::find(stack.begin(), stack.end(), name) != stack.end()) {
                std::string chain;
                for (const std::string& entry : stack) chain += entry + " -> ";
                chain += name;
                const std::string message = location + ": macro recursion: " + chain;
                report(message);
                appendGenerated(macroErrorAssert(message), macroLineAt(text, i));
                i = end;
                continue;
            }
            if (depth >= 32) {
                const std::string message = location + ": macro expansion too deep";
                report(message);
                appendGenerated(macroErrorAssert(message), macroLineAt(text, i));
                i = end;
                continue;
            }
            std::vector<std::string> values;
            std::string bindError;
            if (!bindMacroArguments(definition, argsRaw, &values, &bindError)) {
                const std::string message = location + ": macro '" + name + "': " + bindError;
                report(message);
                appendGenerated(macroErrorAssert(message), macroLineAt(text, i));
                i = end;
                continue;
            }
            std::string body = substituteMacroParams(definition.body, definition, values);
            if (body.size() > 1000000) {
                const std::string message = location + ": macro '" + name +
                                            "' expansion exceeds 1 MB";
                report(message);
                appendGenerated(macroErrorAssert(message), macroLineAt(text, i));
                i = end;
                continue;
            }
            stack.push_back(name);
            std::string expanded = expandMacroInvocations(body, registry, stack,
                                                           depth + 1, error);
            stack.pop_back();
            appendGenerated(expanded, macroLineAt(text, i));
            if (out.size() > 1000000) {
                const std::string message = location + ": macro expansion exceeds 1 MB";
                report(message);
                appendGenerated(macroErrorAssert(message), macroLineAt(text, i));
                i = text.size();
                continue;
            }
            i = end;
            continue;
        }
        appendCopy(i, 1);
        ++i;
    }
    return out;
}

std::string expandUserMacros(const std::string& script, const QString& baseDir,
                             std::string* errorOut,
                             std::vector<int>* lineMap = nullptr) {
    if (errorOut) errorOut->clear();
    if (lineMap) lineMap->clear();
    if (script.find("@MACRO") == std::string::npos &&
        script.find("@LOAD_MACRO") == std::string::npos &&
        script.find("@[") == std::string::npos) {
        if (lineMap) {
            int line = 1;
            lineMap->push_back(line);
            for (char c : script)
                if (c == '\n') lineMap->push_back(++line);
        }
        return script;
    }
    MacroRegistry registry;
    std::string error;
    const std::string cleaned = collectMacros(script, baseDir, false, QString(),
                                              registry, 0, error);
    std::vector<std::string> stack;
    std::string expanded = expandMacroInvocations(cleaned, registry, stack, 0,
                                                  error, lineMap);
    if (errorOut) *errorOut = error;
    return expanded;
}

// ── @GRAPH block parser ────────────────────────────────────────────────────
// The block is studio metadata, not Hayashi code. It is parsed here and
// stripped from the program before the interpreter sees it.

size_t findGraphBrace(const std::string& text, size_t openIndex) {
    int depth = 0;
    bool quoted = false;
    bool lineComment = false;
    bool blockComment = false;
    for (size_t i = openIndex; i < text.size(); ++i) {
        const char c = text[i];
        if (lineComment) {
            if (c == '\n') lineComment = false;
            continue;
        }
        if (blockComment) {
            if (c == '*' && i + 1 < text.size() && text[i + 1] == '/') {
                blockComment = false;
                ++i;
            }
            continue;
        }
        if (quoted) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') { quoted = true; continue; }
        if (c == '#' || (c == '/' && i + 1 < text.size() && text[i + 1] == '/')) {
            lineComment = true;
            if (c == '/') ++i;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            blockComment = true;
            ++i;
            continue;
        }
        if (c == '{') ++depth;
        else if (c == '}' && --depth == 0) return i;
    }
    return std::string::npos;
}

size_t findAtToken(const std::string& text, size_t from,
                   const std::string& token) {
    bool quoted = false;
    bool lineComment = false;
    bool blockComment = false;
    for (size_t i = from; i < text.size(); ++i) {
        const char c = text[i];
        if (lineComment) {
            if (c == '\n') lineComment = false;
            continue;
        }
        if (blockComment) {
            if (c == '*' && i + 1 < text.size() && text[i + 1] == '/') {
                blockComment = false;
                ++i;
            }
            continue;
        }
        if (quoted) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') { quoted = true; continue; }
        if (c == '#' || (c == '/' && i + 1 < text.size() && text[i + 1] == '/')) {
            lineComment = true;
            if (c == '/') ++i;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            blockComment = true;
            ++i;
            continue;
        }
        if (c == '@' && text.compare(i, token.size(), token) == 0) {
            const size_t after = i + token.size();
            if (after >= text.size() ||
                (!std::isalnum((unsigned char)text[after]) && text[after] != '_'))
                return i;
        }
    }
    return std::string::npos;
}

size_t findGraphToken(const std::string& text, size_t from) {
    return findAtToken(text, from, "@GRAPH");
}

bool scanGraphBlock(const std::string& text, size_t from, size_t& begin,
                    size_t& end, std::string& selector, std::string& body,
                    std::string& error) {
    begin = end = std::string::npos;
    error.clear();
    const size_t pos = findGraphToken(text, from);
    if (pos == std::string::npos) return false;
    begin = pos;
    size_t cursor = pos + 6;
    while (cursor < text.size() &&
           (text[cursor] == ' ' || text[cursor] == '\t'))
        ++cursor;
    if (cursor < text.size() && text[cursor] == '(') {
        const size_t close = findClosing(text, cursor);
        if (close == std::string::npos) {
            end = text.size();
            error = "@GRAPH selector is not closed";
            return true;
        }
        selector = trimCopy(text.substr(cursor + 1, close - cursor - 1));
        cursor = close + 1;
    } else {
        error = "@GRAPH needs an output selector, e.g. @GRAPH(fit)";
    }
    while (cursor < text.size() &&
           (text[cursor] == ' ' || text[cursor] == '\t' ||
            text[cursor] == '\r' || text[cursor] == '\n'))
        ++cursor;
    if (cursor >= text.size() || text[cursor] != '{') {
        end = cursor;
        if (error.empty()) error = "@GRAPH must be followed by a { ... } block";
        return true;
    }
    const size_t close = findGraphBrace(text, cursor);
    if (close == std::string::npos) {
        body = text.substr(cursor + 1);
        end = text.size();
        if (error.empty()) error = "@GRAPH block is not closed";
        return true;
    }
    body = text.substr(cursor + 1, close - cursor - 1);
    end = close + 1;
    return true;
}

bool scanDataFrameDirective(const std::string& text, size_t from, size_t& begin,
                            size_t& end, std::string& selector, std::string& body,
                            bool& hasBody, std::string& error) {
    begin = end = std::string::npos;
    error.clear();
    hasBody = false;
    const size_t pos = findAtToken(text, from, "@DATAFRAME");
    if (pos == std::string::npos) return false;
    begin = pos;
    size_t cursor = pos + 10;
    while (cursor < text.size() &&
           (text[cursor] == ' ' || text[cursor] == '\t'))
        ++cursor;
    if (cursor < text.size() && text[cursor] == '(') {
        const size_t close = findClosing(text, cursor);
        if (close == std::string::npos) {
            end = text.size();
            error = "@DATAFRAME selector is not closed";
            return true;
        }
        selector = trimCopy(text.substr(cursor + 1, close - cursor - 1));
        cursor = close + 1;
    } else {
        end = cursor;
        error = "@DATAFRAME needs an output selector, e.g. @DATAFRAME(fit)";
        return true;
    }
    size_t lookahead = cursor;
    while (lookahead < text.size() &&
           (text[lookahead] == ' ' || text[lookahead] == '\t' ||
            text[lookahead] == '\r' || text[lookahead] == '\n'))
        ++lookahead;
    if (lookahead < text.size() && text[lookahead] == '{') {
        hasBody = true;
        const size_t close = findGraphBrace(text, lookahead);
        if (close == std::string::npos) {
            body = text.substr(lookahead + 1);
            end = text.size();
            error = "@DATAFRAME block is not closed";
            return true;
        }
        body = text.substr(lookahead + 1, close - lookahead - 1);
        end = close + 1;
    } else {
        end = cursor;
    }
    return true;
}

void stripMetadataBlockRange(std::string& text, size_t begin, size_t end,
                             size_t& from) {
    int newlines = 0;
    for (size_t i = begin; i < end && i < text.size(); ++i)
        if (text[i] == '\n') ++newlines;
    text.replace(begin, end - begin, std::string(newlines, '\n'));
    from = begin + newlines;
}

std::string stripGraphBlocks(std::string text) {
    size_t from = 0;
    size_t begin = 0, end = 0;
    std::string selector, body, error;
    while (scanGraphBlock(text, from, begin, end, selector, body, error)) {
        if (begin == std::string::npos) break;
        stripMetadataBlockRange(text, begin, end, from);
    }
    return text;
}

std::string stripDataFrameDirectives(std::string text) {
    size_t from = 0;
    size_t begin = 0, end = 0;
    std::string selector, body, error;
    bool hasBody = false;
    while (scanDataFrameDirective(text, from, begin, end, selector, body,
                                  hasBody, error)) {
        if (begin == std::string::npos) break;
        if (end <= begin) end = begin + 10;
        stripMetadataBlockRange(text, begin, end, from);
    }
    return text;
}

bool scanTextDirective(const std::string& text, size_t from, size_t& begin,
                       size_t& end, std::string& selector, std::string& body,
                       bool& hasBody, std::string& error) {
    begin = end = std::string::npos;
    error.clear();
    hasBody = false;
    const size_t pos = findAtToken(text, from, "@TEXT");
    if (pos == std::string::npos) return false;
    begin = pos;
    size_t cursor = pos + 5;
    while (cursor < text.size() &&
           (text[cursor] == ' ' || text[cursor] == '\t'))
        ++cursor;
    if (cursor < text.size() && text[cursor] == '(') {
        const size_t close = findClosing(text, cursor);
        if (close == std::string::npos) {
            end = text.size();
            error = "@TEXT selector is not closed";
            return true;
        }
        selector = trimCopy(text.substr(cursor + 1, close - cursor - 1));
        cursor = close + 1;
    } else {
        end = cursor;
        error = "@TEXT needs an output selector, e.g. @TEXT(summary)";
        return true;
    }
    size_t lookahead = cursor;
    while (lookahead < text.size() &&
           (text[lookahead] == ' ' || text[lookahead] == '\t' ||
            text[lookahead] == '\r' || text[lookahead] == '\n'))
        ++lookahead;
    if (lookahead < text.size() && text[lookahead] == '{') {
        hasBody = true;
        const size_t close = findGraphBrace(text, lookahead);
        if (close == std::string::npos) {
            body = text.substr(lookahead + 1);
            end = text.size();
            error = "@TEXT block is not closed";
            return true;
        }
        body = text.substr(lookahead + 1, close - lookahead - 1);
        end = close + 1;
    } else {
        end = cursor;
    }
    return true;
}

std::string stripTextDirectives(std::string text) {
    size_t from = 0;
    size_t begin = 0, end = 0;
    std::string selector, body, error;
    bool hasBody = false;
    while (scanTextDirective(text, from, begin, end, selector, body, hasBody,
                             error)) {
        if (begin == std::string::npos) break;
        if (end <= begin) end = begin + 5;
        stripMetadataBlockRange(text, begin, end, from);
    }
    return text;
}

bool scanExportDirective(const std::string& text, size_t from, size_t& begin,
                         size_t& end, std::string& selector, std::string& error) {
    begin = end = std::string::npos;
    error.clear();
    const size_t pos = findAtToken(text, from, "@EXPORT");
    if (pos == std::string::npos) return false;
    begin = pos;
    size_t cursor = pos + 7;
    while (cursor < text.size() &&
           (text[cursor] == ' ' || text[cursor] == '\t'))
        ++cursor;
    if (cursor >= text.size() || text[cursor] != '(') {
        end = cursor;
        error = "@EXPORT needs a target and a path, e.g. @EXPORT(fit, \"out.csv\")";
        return true;
    }
    const size_t close = findClosing(text, cursor);
    if (close == std::string::npos) {
        end = text.size();
        error = "@EXPORT arguments are not closed";
        return true;
    }
    selector = trimCopy(text.substr(cursor + 1, close - cursor - 1));
    end = close + 1;
    return true;
}

std::string stripExportDirectives(std::string text) {
    size_t from = 0;
    size_t begin = 0, end = 0;
    std::string selector, error;
    while (scanExportDirective(text, from, begin, end, selector, error)) {
        if (begin == std::string::npos) break;
        if (end <= begin) end = begin + 7;
        stripMetadataBlockRange(text, begin, end, from);
    }
    return text;
}

std::string stripMetadataDirectives(std::string text) {
    return stripExportDirectives(stripTextDirectives(
        stripDataFrameDirectives(stripGraphBlocks(std::move(text)))));
}

struct GraphConstant {
    enum class Kind { Number, Text, Bool };
    Kind kind = Kind::Number;
    double number = 0.0;
    std::string text;
    bool boolean = false;

    std::string literal() const {
        if (kind == Kind::Number) {
            return QString::number(number, 'g', 17).toStdString();
        }
        if (kind == Kind::Bool) return boolean ? "true" : "false";
        std::string escaped;
        for (char c : text) {
            if (c == '\\' || c == '"') escaped += '\\';
            if (c == '\n') { escaped += "\\n"; continue; }
            if (c == '\t') { escaped += "\\t"; continue; }
            if (c == '\r') { escaped += "\\r"; continue; }
            escaped += c;
        }
        return "\"" + escaped + "\"";
    }
};

class GraphConstantExpr {
public:
    GraphConstantExpr(const std::string& text,
                      const std::map<std::string, GraphConstant>& constants)
        : text_(text), constants_(constants) {}

    bool parse(GraphConstant* out) {
        GraphConstant value = parseAdd();
        skipSpace();
        if (!ok_ || pos_ != text_.size()) return false;
        if (out) *out = value;
        return true;
    }

private:
    void skipSpace() {
        while (pos_ < text_.size() &&
               std::isspace((unsigned char)text_[pos_]))
            ++pos_;
    }

    bool startsImplicitTextOperand() const {
        if (pos_ >= text_.size()) return false;
        const unsigned char c = (unsigned char)text_[pos_];
        return c == '"' || c == '\'' || c == '(' ||
               std::isalpha(c) || c == '_';
    }

    GraphConstant parseAdd() {
        GraphConstant left = parseMul();
        while (ok_) {
            skipSpace();
            if (pos_ >= text_.size()) break;
            const char c = text_[pos_];
            if (c == '+' || c == '-') {
                const char op = c;
                ++pos_;
                const GraphConstant right = parseMul();
                if (!ok_) return left;
                if (left.kind == GraphConstant::Kind::Text &&
                    right.kind == GraphConstant::Kind::Text && op == '+') {
                    left.text += right.text;
                    continue;
                }
                if (left.kind != GraphConstant::Kind::Number ||
                    right.kind != GraphConstant::Kind::Number) {
                    ok_ = false;
                    return left;
                }
                left.number = op == '+' ? left.number + right.number
                                        : left.number - right.number;
                continue;
            }
            // Hayashi allows juxtaposed text constants in @GRAPH constants
            // (for example _ticker " vs " _benchmark). Accept the same
            // concatenation here so graph titles interpolate consistently.
            if (left.kind == GraphConstant::Kind::Text &&
                startsImplicitTextOperand()) {
                const GraphConstant right = parseMul();
                if (!ok_ || right.kind != GraphConstant::Kind::Text) {
                    ok_ = false;
                    return left;
                }
                left.text += right.text;
                continue;
            }
            break;
        }
        return left;
    }

    GraphConstant parseMul() {
        GraphConstant left = parseUnary();
        while (ok_) {
            skipSpace();
            if (pos_ >= text_.size() ||
                (text_[pos_] != '*' && text_[pos_] != '/'))
                break;
            const char op = text_[pos_++];
            const GraphConstant right = parseUnary();
            if (!ok_ || left.kind != GraphConstant::Kind::Number ||
                right.kind != GraphConstant::Kind::Number) {
                ok_ = false;
                return left;
            }
            if (op == '/' && right.number == 0.0) {
                ok_ = false;
                return left;
            }
            left.number = op == '*' ? left.number * right.number
                                    : left.number / right.number;
        }
        return left;
    }

    GraphConstant parseUnary() {
        skipSpace();
        if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
            const char op = text_[pos_++];
            GraphConstant value = parseUnary();
            if (!ok_ || value.kind != GraphConstant::Kind::Number) {
                ok_ = false;
                return value;
            }
            if (op == '-') value.number = -value.number;
            return value;
        }
        return parsePrimary();
    }

    GraphConstant parsePrimary() {
        skipSpace();
        GraphConstant value;
        if (pos_ >= text_.size()) {
            ok_ = false;
            return value;
        }
        if (text_[pos_] == '(') {
            ++pos_;
            value = parseAdd();
            skipSpace();
            if (pos_ >= text_.size() || text_[pos_] != ')') {
                ok_ = false;
                return value;
            }
            ++pos_;
            return value;
        }
        if (text_[pos_] == '"' || text_[pos_] == '\'') {
            const char quote = text_[pos_++];
            std::string text;
            while (pos_ < text_.size() && text_[pos_] != quote) {
                char c = text_[pos_++];
                if (c == '\\' && pos_ < text_.size()) {
                    const char next = text_[pos_++];
                    if (next == 'n') text += '\n';
                    else if (next == 't') text += '\t';
                    else if (next == 'r') text += '\r';
                    else text += next;
                } else {
                    text += c;
                }
            }
            if (pos_ >= text_.size() || text_[pos_] != quote) {
                ok_ = false;
                return value;
            }
            ++pos_;
            value.kind = GraphConstant::Kind::Text;
            value.text = text;
            return value;
        }
        if (std::isdigit((unsigned char)text_[pos_]) ||
            (text_[pos_] == '.' && pos_ + 1 < text_.size() &&
             std::isdigit((unsigned char)text_[pos_ + 1]))) {
            const size_t start = pos_;
            while (pos_ < text_.size() &&
                   std::isdigit((unsigned char)text_[pos_]))
                ++pos_;
            if (pos_ < text_.size() && text_[pos_] == '.') {
                ++pos_;
                while (pos_ < text_.size() &&
                       std::isdigit((unsigned char)text_[pos_]))
                    ++pos_;
            }
            if (pos_ < text_.size() &&
                (text_[pos_] == 'e' || text_[pos_] == 'E')) {
                const size_t exponentStart = pos_;
                ++pos_;
                if (pos_ < text_.size() &&
                    (text_[pos_] == '+' || text_[pos_] == '-'))
                    ++pos_;
                const size_t digitsStart = pos_;
                while (pos_ < text_.size() &&
                       std::isdigit((unsigned char)text_[pos_]))
                    ++pos_;
                if (digitsStart == pos_) pos_ = exponentStart;
            }
            bool numeric = false;
            const double parsed = QString::fromStdString(
                                      text_.substr(start, pos_ - start))
                                      .toDouble(&numeric);
            if (!numeric || !std::isfinite(parsed)) {
                ok_ = false;
                return value;
            }
            value.kind = GraphConstant::Kind::Number;
            value.number = parsed;
            return value;
        }
        if (std::isalpha((unsigned char)text_[pos_]) || text_[pos_] == '_') {
            const size_t start = pos_;
            while (pos_ < text_.size() &&
                   (std::isalnum((unsigned char)text_[pos_]) ||
                    text_[pos_] == '_'))
                ++pos_;
            const std::string name = text_.substr(start, pos_ - start);
            if (name == "true" || name == "false") {
                value.kind = GraphConstant::Kind::Bool;
                value.boolean = name == "true";
                return value;
            }
            const auto it = constants_.find(name);
            if (it != constants_.end()) return it->second;
        }
        ok_ = false;
        return value;
    }

    const std::string& text_;
    const std::map<std::string, GraphConstant>& constants_;
    size_t pos_ = 0;
    bool ok_ = true;
};

std::string stripGraphLineComment(const std::string& line) {
    bool quoted = false;
    char quote = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '\\') ++i;
            else if (c == quote) quoted = false;
            continue;
        }
        if (c == '"' || c == '\'') {
            quoted = true;
            quote = c;
        } else if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            return line.substr(0, i);
        }
    }
    return line;
}

std::map<std::string, GraphConstant> extractGraphConstants(
    const std::string& script) {
    std::map<std::string, GraphConstant> constants;
    const std::string masked = stripMetadataDirectives(script);
    size_t lineStart = 0;
    while (lineStart <= masked.size()) {
        size_t lineEnd = masked.find('\n', lineStart);
        if (lineEnd == std::string::npos) lineEnd = masked.size();
        std::string line = trimCopy(stripGraphLineComment(
            masked.substr(lineStart, lineEnd - lineStart)));
        if (line.rfind("const", 0) == 0 &&
            (line.size() == 5 ||
             std::isspace((unsigned char)line[5]))) {
            size_t pos = 5;
            while (pos < line.size() &&
                   std::isspace((unsigned char)line[pos]))
                ++pos;
            const size_t nameStart = pos;
            if (pos < line.size() &&
                (std::isalpha((unsigned char)line[pos]) || line[pos] == '_')) {
                while (pos < line.size() &&
                       (std::isalnum((unsigned char)line[pos]) ||
                        line[pos] == '_'))
                    ++pos;
                const std::string name = line.substr(nameStart, pos - nameStart);
                while (pos < line.size() &&
                       std::isspace((unsigned char)line[pos]))
                    ++pos;
                if (pos < line.size() && line[pos] == '=') {
                    ++pos;
                    std::string rhs = trimCopy(line.substr(pos));
                    while (!rhs.empty() &&
                           (rhs.back() == ';' || rhs.back() == '\r'))
                        rhs.pop_back();
                    rhs = trimCopy(rhs);
                    if (!rhs.empty()) {
                        GraphConstant value;
                        GraphConstantExpr parser(rhs, constants);
                        if (parser.parse(&value)) constants[name] = value;
                    }
                }
            }
        }
        if (lineEnd >= masked.size()) break;
        lineStart = lineEnd + 1;
    }
    return constants;
}

std::string substituteGraphConstants(
    const std::string& body,
    const std::map<std::string, GraphConstant>& constants) {
    if (constants.empty()) return body;
    std::string out;
    out.reserve(body.size());
    size_t i = 0;
    while (i < body.size()) {
        const char c = body[i];
        if (c == '"' || c == '\'') {
            const char quote = c;
            out += c;
            ++i;
            while (i < body.size()) {
                const char q = body[i];
                out += q;
                if (q == '\\' && i + 1 < body.size()) {
                    out += body[i + 1];
                    i += 2;
                    continue;
                }
                ++i;
                if (q == quote) break;
            }
            continue;
        }
        if (c == '/' && i + 1 < body.size() && body[i + 1] == '/') {
            const size_t end = body.find('\n', i);
            const size_t stop = end == std::string::npos ? body.size() : end;
            out.append(body, i, stop - i);
            i = stop;
            continue;
        }
        if (c == '$' && i + 1 < body.size() &&
            (std::isalpha((unsigned char)body[i + 1]) ||
             body[i + 1] == '_')) {
            size_t end = i + 1;
            while (end < body.size() &&
                   (std::isalnum((unsigned char)body[end]) || body[end] == '_'))
                ++end;
            const std::string token = body.substr(i + 1, end - i - 1);
            const auto it = constants.find(token);
            if (it != constants.end())
                out += it->second.literal();
            else
                out.append(body, i, end - i);
            i = end;
            continue;
        }
        out += c;
        ++i;
    }
    return out;
}

QJsonValue parseGraphValue(const std::string& raw, QString* error) {
    const std::string value = trimCopy(raw);
    if (value.empty()) return QJsonValue();
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        return QJsonValue(QString::fromStdString(unquoteCopy(value)));
    if (value.size() >= 2 && value.front() == '\'' && value.back() == '\'')
        return QJsonValue(QString::fromStdString(value.substr(1, value.size() - 2)));
    auto innerOf = [&value](const char* name) -> std::string {
        const std::string prefix = std::string(name) + "(";
        if (value.rfind(prefix, 0) != 0 || value.back() != ')') return {};
        return value.substr(prefix.size(), value.size() - prefix.size() - 1);
    };
    for (const char* fn : {"factor", "as.factor", "as_factor"}) {
        const std::string inner = innerOf(fn);
        if (!inner.empty()) return parseGraphValue(inner, error);
    }
    if (const std::string inner = innerOf("c"); !inner.empty()) {
        QJsonArray array;
        for (const std::string& item : splitArguments(inner))
            array.append(parseGraphValue(item, error));
        return array;
    }
    if (value.size() >= 2 && value.front() == '[' && value.back() == ']') {
        QJsonArray array;
        for (const std::string& item :
             splitArguments(value.substr(1, value.size() - 2)))
            array.append(parseGraphValue(item, error));
        return array;
    }
    if (value == "true") return true;
    if (value == "false") return false;
    bool numeric = false;
    const double number = QString::fromStdString(value).toDouble(&numeric);
    if (numeric) return number;
    return QJsonValue(QString::fromStdString(value));
}

bool splitNamedGraphArg(const std::string& raw, std::string* key,
                        std::string* value);

QJsonValue parseThemeValue(const std::string& raw, QString* error) {
    const std::string text = trimCopy(raw);
    if (text.rfind("rel(", 0) == 0 && !text.empty() &&
        text.back() == ')') {
        const std::string inner =
            trimCopy(text.substr(4, text.size() - 5));
        bool ok = false;
        const double factor = QString::fromStdString(inner).toDouble(&ok);
        if (ok) return QJsonObject{{QStringLiteral("rel"), factor}};
    }
    if (text.rfind("unit(", 0) == 0 && !text.empty() &&
        text.back() == ')') {
        const std::string inner =
            trimCopy(text.substr(5, text.size() - 6));
        const std::vector<std::string> parts = splitArguments(inner);
        if (!parts.empty()) {
            bool ok = false;
            double value =
                QString::fromStdString(trimCopy(parts.front())).toDouble(&ok);
            if (ok) {
                QString unit = parts.size() > 1
                    ? QString::fromStdString(trimCopy(parts.at(1)))
                          .remove(QLatin1Char('"'))
                          .toLower()
                    : QStringLiteral("pt");
                if (unit == QLatin1String("mm")) value *= 72.0 / 25.4;
                else if (unit == QLatin1String("cm")) value *= 72.0 / 2.54;
                else if (unit == QLatin1String("in")) value *= 72.0;
                else if (unit == QLatin1String("px")) value *= 72.0 / 96.0;
                return value;
            }
        }
    }
    return parseGraphValue(raw, error);
}

QJsonValue parseThemeElement(const std::string& raw, QString* error) {
    const std::string text = trimCopy(raw);
    auto element = [&](const char* type, const char* prefix) -> QJsonValue {
        if (text.rfind(prefix, 0) != 0 || text.back() != ')')
            return QJsonValue();
        QJsonObject object{{QStringLiteral("type"),
                            QString::fromLatin1(type)}};
        const std::string inner =
            text.substr(std::strlen(prefix),
                        text.size() - std::strlen(prefix) - 1);
        for (const std::string& arg : splitArguments(inner)) {
            std::string key, value;
            if (!splitNamedGraphArg(arg, &key, &value)) continue;
            object[QString::fromStdString(key)] = parseThemeValue(value, error);
        }
        return object;
    };
    for (const char* prefix : {"element_blank(", "element_rect(",
                               "element_line(", "element_text("}) {
        if (text.rfind(prefix, 0) != 0) continue;
        if (QString::fromLatin1(prefix) == QLatin1String("element_blank("))
            return false;
        const QJsonValue parsed = element(
            std::strstr(prefix, "rect") ? "rect"
                : std::strstr(prefix, "line") ? "line" : "text",
            prefix);
        if (parsed.isObject()) return parsed;
    }
    return parseThemeValue(raw, error);
}

QJsonValue parseGuideSpec(const std::string& raw, QString* error) {
    const std::string text = trimCopy(raw);
    const size_t open = text.find('(');
    if (open == std::string::npos || text.back() != ')')
        return parseGraphValue(raw, error);
    const std::string name = trimCopy(text.substr(0, open));
    static const std::set<std::string> guides = {
        "guide_legend", "guide_colorbar", "guide_colourbar",
        "guide_axis", "guide_none", "guide_bins",
        "guide_coloursteps", "guide_colorsteps"};
    if (!guides.count(name)) return parseGraphValue(raw, error);
    QJsonObject object{{QStringLiteral("type"),
                        name == "guide_none" ? QStringLiteral("none")
                                             : QString::fromStdString(name)}};
    const std::string inner = text.substr(open + 1, text.size() - open - 2);
    for (const std::string& arg : splitArguments(inner)) {
        std::string key, value;
        if (!splitNamedGraphArg(arg, &key, &value)) continue;
        if (key == "override.aes") {
            const std::string overrideText = trimCopy(value);
            if (overrideText.rfind("list(", 0) == 0 &&
                overrideText.back() == ')') {
                QJsonObject overrides;
                const std::string overrideInner = overrideText.substr(
                    5, overrideText.size() - 6);
                for (const std::string& overrideArg :
                     splitArguments(overrideInner)) {
                    std::string overrideKey, overrideValue;
                    if (!splitNamedGraphArg(overrideArg, &overrideKey,
                                            &overrideValue))
                        continue;
                    overrides[QString::fromStdString(overrideKey)] =
                        parseGraphValue(overrideValue, error);
                }
                object[QString::fromStdString(key)] = overrides;
                continue;
            }
        }
        object[QString::fromStdString(key)] = parseGraphValue(value, error);
    }
    if (name == "guide_none") object[QStringLiteral("type")] =
        QStringLiteral("none");
    return object;
}

bool splitNamedGraphArg(const std::string& raw, std::string* key,
                        std::string* value) {
    const std::string text = trimCopy(raw);
    int paren = 0, bracket = 0;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '\\') { ++i; continue; }
            if (c == '"' || c == '\'') quoted = false;
            continue;
        }
        if (c == '"' || c == '\'') { quoted = true; continue; }
        if (c == '(') ++paren;
        else if (c == ')') --paren;
        else if (c == '[') ++bracket;
        else if (c == ']') --bracket;
        else if (c == '=' && paren == 0 && bracket == 0) {
            *key = trimCopy(text.substr(0, i));
            *value = trimCopy(text.substr(i + 1));
            return !key->empty() && !value->empty();
        }
    }
    return false;
}

std::string graphAesText(const std::string& raw) {
    std::string text = trimCopy(raw);
    if (text.size() > 2 && text.front() == '"' && text.back() == '"')
        text = trimCopy(text.substr(1, text.size() - 2));
    auto unwrap = [&](const std::string& prefix) {
        if (text.rfind(prefix, 0) != 0 || text.back() != ')') return false;
        text = trimCopy(text.substr(prefix.size(),
                                    text.size() - prefix.size() - 1));
        if (text.size() > 2 && text.front() == '"' && text.back() == '"')
            text = trimCopy(text.substr(1, text.size() - 2));
        return true;
    };
    bool statWrapped = unwrap("after_stat(") || unwrap("stat(") ||
                       unwrap("stage(");
    if (!statWrapped) {
        unwrap("factor(");
        unwrap("as.factor(");
        unwrap("as_factor(");
    }
    if (text.size() > 4 && text.rfind("..", 0) == 0 &&
        text.compare(text.size() - 2, 2, "..") == 0)
        text = text.substr(2, text.size() - 4);
    static const std::set<std::string> computed = {
        "count", "n", "density", "prop", "sum", "mean", "median",
        "ecdf", "q1", "q3", "sd", "se", "min", "max"};
    if (statWrapped || computed.count(text))
        return "__after_stat__" + text;
    return text;
}

bool parseGraphAes(const std::string& content, GraphAes& aes, QString* error) {
    for (const std::string& arg : splitArguments(content)) {
        std::string key, raw;
        if (!splitNamedGraphArg(arg, &key, &raw)) {
            *error = QStringLiteral("aes() expects name = column arguments");
            return false;
        }
        const QJsonValue value = parseGraphValue(raw, error);
        Q_UNUSED(value);
        const QString text = QString::fromStdString(graphAesText(raw));
        const std::string name = trimCopy(key);
        if (name == "x") aes.x = text.toStdString();
        else if (name == "y") aes.y = text.toStdString();
        else if (name == "color" || name == "colour") aes.color = text.toStdString();
        else if (name == "fill") aes.fill = text.toStdString();
        else if (name == "group") aes.group = text.toStdString();
        else if (name == "label") aes.label = text.toStdString();
        else if (name == "size") aes.size = text.toStdString();
        else if (name == "alpha") aes.alpha = text.toStdString();
        else if (name == "shape") aes.shape = text.toStdString();
        else if (name == "linetype" || name == "line_type")
            aes.linetype = text.toStdString();
        else if (name == "linewidth" || name == "line_width")
            aes.linewidth = text.toStdString();
        else if (name == "angle") aes.angle = text.toStdString();
        else if (name == "radius") aes.radius = text.toStdString();
        else if (name == "ymin") aes.ymin = text.toStdString();
        else if (name == "ymax") aes.ymax = text.toStdString();
        else if (name == "xmin") aes.xmin = text.toStdString();
        else if (name == "xmax") aes.xmax = text.toStdString();
        else if (name == "xend") aes.xend = text.toStdString();
        else if (name == "yend") aes.yend = text.toStdString();
        else if (name == "weight") aes.weight = text.toStdString();
        else if (name == "z") aes.z = text.toStdString();
        else if (name == "sample") aes.sample = text.toStdString();
        else {
            *error = QStringLiteral("unsupported aesthetic '%1'").arg(QString::fromStdString(name));
            return false;
        }
    }
    return true;
}

std::string stripGraphComment(const std::string& line) {
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') { quoted = true; continue; }
        if (c == '#') return trimCopy(line.substr(0, i));
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '/')
            return trimCopy(line.substr(0, i));
    }
    return trimCopy(line);
}

void parseGraphCall(const std::string& rawLine, GraphSpec& spec, QString* error,
                    int lineNumber) {
    std::string line = trimCopy(rawLine);
    while (!line.empty() && line.front() == '+') line = trimCopy(line.substr(1));
    while (!line.empty() && (line.back() == ',' || line.back() == ';'))
        line.pop_back();
    line = trimCopy(line);
    if (line.empty()) return;
    const size_t open = line.find('(');
    if (open == std::string::npos || line.back() != ')') {
        *error = QStringLiteral("line %1: expected a call like geom_point(...)").arg(lineNumber);
        return;
    }
    const std::string name = trimCopy(line.substr(0, open));
    const std::string content = line.substr(open + 1, line.size() - open - 2);
    const std::vector<std::string> args = splitArguments(content);

    if (name == "aes") {
        parseGraphAes(content, spec.aes, error);
        return;
    }
    if (name == "labs") {
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            spec.labs[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "guides") {
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            QString aesthetic = QString::fromStdString(key).toLower();
            if (aesthetic == QLatin1String("colour"))
                aesthetic = QStringLiteral("color");
            spec.guides[aesthetic] = parseGuideSpec(raw, error);
        }
        return;
    }
    if (name == "annotation_logticks") {
        QJsonObject annotation{
            {QStringLiteral("type"), QStringLiteral("logticks")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            annotation[QString::fromStdString(key)] =
                parseGraphValue(raw, error);
        }
        spec.annotations.append(annotation);
        return;
    }
    if (name == "annotate") {
        QJsonObject annotation;
        for (const std::string& arg : args) {
            std::string key, raw;
            if (splitNamedGraphArg(arg, &key, &raw)) {
                annotation[QString::fromStdString(key)] =
                    parseGraphValue(raw, error);
                continue;
            }
            if (!annotation.contains(QStringLiteral("type")))
                annotation[QStringLiteral("type")] =
                    parseGraphValue(arg, error);
        }
        const QString type =
            annotation.value(QStringLiteral("type")).toString().toLower();
        if (type.isEmpty()) {
            *error = QStringLiteral("line %1: annotate() needs a type")
                         .arg(lineNumber);
            return;
        }
        // Unknown types are kept: they may be provided by an annotation
        // extension loaded in the shell. The renderer draws the built-in
        // types and delegates the rest to the extension registry.
        spec.annotations.append(annotation);
        return;
    }
    if (name == "theme_minimal" || name == "theme_classic" ||
        name == "theme_dark" || name == "theme_gray" ||
        name == "theme_grey" || name == "theme_light" ||
        name == "theme_void") {
        spec.theme = QString::fromStdString(name.substr(6));
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "base_size" || key == "baseSize")
                spec.baseSize = qMax(6, QJsonValue(parseGraphValue(raw, error)).toInt(11));
            else if (key == "legend.position" || key == "legend_position")
                spec.labs[QStringLiteral("legendPosition")] =
                    parseGraphValue(raw, error);
            else if (key == "axis.text.size" || key == "axis_text_size")
                spec.labs[QStringLiteral("axisTextSize")] =
                    parseGraphValue(raw, error);
            else if (key == "axis.text.angle" || key == "axis_text_angle")
                spec.labs[QStringLiteral("axisTextAngle")] =
                    parseGraphValue(raw, error);
            else if (key == "legend.title.size" || key == "legend_title_size")
                spec.labs[QStringLiteral("legendTitleSize")] =
                    parseGraphValue(raw, error);
            else if (key == "plot.title.size" || key == "plot_title_size")
                spec.labs[QStringLiteral("titleSize")] =
                    parseGraphValue(raw, error);
            else if (key == "panel.grid" || key == "panel_grid")
                spec.labs[QStringLiteral("panelGrid")] =
                    parseGraphValue(raw, error);
            else if (key == "axis.line" || key == "axis_line")
                spec.labs[QStringLiteral("axisLine")] =
                    parseGraphValue(raw, error);
            else if (key == "panel.border" || key == "panel_border")
                spec.labs[QStringLiteral("panelBorder")] =
                    parseGraphValue(raw, error);
            else if (key == "legend.spacing" || key == "legend_spacing")
                spec.labs[QStringLiteral("legendSpacing")] =
                    parseGraphValue(raw, error);
            else if (key == "legend.order" || key == "legend_order")
                spec.labs[QStringLiteral("legendOrder")] =
                    parseGraphValue(raw, error);
            else
                spec.labs[QString::fromStdString(key)] =
                    parseThemeElement(raw, error);
        }
        return;
    }
    if (name == "theme") {
        static const std::set<QString> knownElements = {
            QStringLiteral("panel.background"),
            QStringLiteral("panel.border"),
            QStringLiteral("panel.grid"),
            QStringLiteral("panel.grid.major"),
            QStringLiteral("panel.grid.major.x"),
            QStringLiteral("panel.grid.major.y"),
            QStringLiteral("panel.grid.minor"),
            QStringLiteral("panel.grid.minor.x"),
            QStringLiteral("panel.grid.minor.y"),
            QStringLiteral("panel.spacing"),
            QStringLiteral("plot.background"),
            QStringLiteral("plot.title"),
            QStringLiteral("plot.subtitle"),
            QStringLiteral("plot.caption"),
            QStringLiteral("plot.margin"),
            QStringLiteral("plot.title.size"),
            QStringLiteral("axis.line"),
            QStringLiteral("axis.line.x"),
            QStringLiteral("axis.line.y"),
            QStringLiteral("axis.line.top"),
            QStringLiteral("axis.line.bottom"),
            QStringLiteral("axis.line.left"),
            QStringLiteral("axis.line.right"),
            QStringLiteral("axis.text"),
            QStringLiteral("axis.text.x"),
            QStringLiteral("axis.text.y"),
            QStringLiteral("axis.text.size"),
            QStringLiteral("axis.text.angle"),
            QStringLiteral("axis.title"),
            QStringLiteral("axis.title.x"),
            QStringLiteral("axis.title.y"),
            QStringLiteral("axis.ticks"),
            QStringLiteral("axis.ticks.length"),
            QStringLiteral("axis.ticks.x"),
            QStringLiteral("axis.ticks.y"),
            QStringLiteral("legend.background"),
            QStringLiteral("legend.key.size"),
            QStringLiteral("legend.margin"),
            QStringLiteral("legend.position"),
            QStringLiteral("legend.direction"),
            QStringLiteral("legend.justification"),
            QStringLiteral("legend.title"),
            QStringLiteral("legend.title.size"),
            QStringLiteral("legend.text"),
            QStringLiteral("legend.spacing"),
            QStringLiteral("legend.order"),
            QStringLiteral("legend.box"),
            QStringLiteral("strip.background"),
            QStringLiteral("strip.text"),
            QStringLiteral("line.threshold"),
            QStringLiteral("line.below"),
            QStringLiteral("line.above"),
            QStringLiteral("theme.extension")};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "complete")
                continue; // elements always merge over the active base theme
            const QString name = QString::fromStdString(key);
            const bool sideElement =
                name.startsWith(QStringLiteral("strip.text.")) ||
                name.startsWith(QStringLiteral("strip.background.")) ||
                name.startsWith(QStringLiteral("axis.text.")) ||
                name.startsWith(QStringLiteral("axis.title.")) ||
                name.startsWith(QStringLiteral("axis.ticks.")) ||
                name.startsWith(QStringLiteral("panel.grid.")) ||
                name.startsWith(QStringLiteral("legend.text."));
            if (!knownElements.count(name) && !sideElement) {
                *error = QStringLiteral(
                             "line %1: unknown theme element '%2'")
                             .arg(lineNumber)
                             .arg(name);
                return;
            }
            spec.labs[name] = parseThemeElement(raw, error);
        }
        return;
    }
    if (name == "theme_set") {
        for (const std::string& arg : args) {
            const std::string inner = trimCopy(arg);
            if (inner.rfind("theme", 0) == 0 &&
                inner.find('(') != std::string::npos) {
                parseGraphCall(inner, spec, error, lineNumber);
                return;
            }
        }
        *error = QStringLiteral(
                     "line %1: theme_set() needs a theme_*() preset")
                     .arg(lineNumber);
        return;
    }
    if (name == "coord_flip") {
        spec.coord = QStringLiteral("flip");
        return;
    }
    if (name == "coord_polar" || name == "coord_radial") {
        spec.coord = QStringLiteral("polar");
        QString theta = QStringLiteral("x");
        double start = 0.0;
        double end = 360.0;
        double direction = 1.0;
        double innerRadius = 0.0;
        bool radialGrid = name == "coord_radial";
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            const QJsonValue value = parseGraphValue(raw, error);
            if (key == "theta") {
                theta = value.toString().toLower();
                if (theta != QLatin1String("x") &&
                    theta != QLatin1String("y")) {
                    *error = QStringLiteral(
                                 "line %1: coord_polar theta must be x or y")
                                 .arg(lineNumber);
                    return;
                }
            } else if (key == "start") {
                if (value.isDouble()) start = value.toDouble();
            } else if (key == "end") {
                if (value.isDouble()) end = value.toDouble();
            } else if (key == "inner.radius" || key == "inner_radius") {
                if (value.isDouble())
                    innerRadius = std::clamp(value.toDouble(), 0.0, 0.95);
            } else if (key == "direction") {
                const QString text = value.toVariant().toString().toLower();
                if (value.isDouble()) direction = value.toDouble() < 0 ? -1.0 : 1.0;
                else if (text == QLatin1String("-1") ||
                         text == QLatin1String("clockwise") ||
                         text == QLatin1String("cw")) direction = -1.0;
                else direction = 1.0;
            }
        }
        spec.labs[QStringLiteral("polarTheta")] = theta;
        spec.labs[QStringLiteral("polarStart")] = start;
        spec.labs[QStringLiteral("polarEnd")] = end;
        spec.labs[QStringLiteral("polarDirection")] = direction;
        spec.labs[QStringLiteral("polarInnerRadius")] = innerRadius;
        spec.labs[QStringLiteral("polarGrid")] = radialGrid;
        return;
    }
    if (name == "coord_sf") {
        spec.coord = QStringLiteral("fixed");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            const QJsonValue value = parseGraphValue(raw, error);
            if (key == "xlim") spec.xlim = value.toArray();
            else if (key == "ylim") spec.ylim = value.toArray();
        }
        return;
    }
    if (name == "coord_fixed" || name == "coord_equal") {
        spec.coord = QStringLiteral("fixed");
        double ratio = 1.0;
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "ratio") {
                const QJsonValue value = parseGraphValue(raw, error);
                if (value.isDouble() && value.toDouble() > 0.0)
                    ratio = value.toDouble();
            }
        }
        spec.labs[QStringLiteral("fixedRatio")] = ratio;
        return;
    }
    if (name == "coord_cartesian") {
        spec.coord = QStringLiteral("cartesian");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            const QJsonValue value = parseGraphValue(raw, error);
            if (key == "xlim") spec.xlim = value.toArray();
            else if (key == "ylim") spec.ylim = value.toArray();
        }
        return;
    }
    if (name == "coord_trans") {
        spec.coord = QStringLiteral("cartesian");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            const QJsonValue value = parseGraphValue(raw, error);
            if (key == "x")
                spec.labs[QStringLiteral("coordTransX")] = value;
            else if (key == "y")
                spec.labs[QStringLiteral("coordTransY")] = value;
            else if (key == "xlim")
                spec.xlim = value.toArray();
            else if (key == "ylim")
                spec.ylim = value.toArray();
        }
        return;
    }
    if (name == "scale_x_date" || name == "scale_y_date") {
        QJsonObject& scale = name == "scale_x_date" ? spec.xScale : spec.yScale;
        scale[QStringLiteral("date")] = true;
        if (scale.value(QStringLiteral("type")).toString() !=
            QLatin1String("binned"))
            scale[QStringLiteral("type")] = QStringLiteral("date");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name")
                scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits")
                scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide")
                scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "breaks")
                scale[QStringLiteral("breaks")] = parseGraphValue(raw, error);
            else if (key == "labels")
                scale[QStringLiteral("labels")] = parseGraphValue(raw, error);
            else if (key == "date_breaks" || key == "date_labels")
                scale[QString::fromStdString(key)] = parseGraphValue(raw, error);
            else if (key == "oob" || key == "na.rm" || key == "expand")
                scale[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_x_discrete" || name == "scale_y_discrete") {
        QJsonObject& scale = name == "scale_x_discrete" ? spec.xScale : spec.yScale;
        scale[QStringLiteral("type")] = QStringLiteral("discrete");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name")
                scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits")
                scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide")
                scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "labels")
                scale[QStringLiteral("labels")] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_color_discrete" || name == "scale_fill_discrete" ||
        name == "scale_colour_discrete") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("discrete")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "limits")
                value[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "labels")
                value[QStringLiteral("labels")] = parseGraphValue(raw, error);
            else if (key == "guide")
                value[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                value[QStringLiteral("extension")] = parseGraphValue(raw, error);
        }
        spec.scales[name == "scale_fill_discrete" ? QStringLiteral("fill")
                                                  : QStringLiteral("color")] = value;
        return;
    }
    if (name == "scale_alpha_continuous" || name == "scale_alpha") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("continuous")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "range" || key == "limits" || key == "breaks" ||
                key == "labels" || key == "title" || key == "name" ||
                key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[QStringLiteral("alpha")] = value;
        return;
    }
    if (name == "scale_linewidth_continuous" || name == "scale_linewidth") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("continuous")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "range" || key == "limits" || key == "breaks" ||
                key == "labels" || key == "title" || key == "name" ||
                key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[QStringLiteral("linewidth")] = value;
        return;
    }
    if (name == "scale_linetype_discrete" || name == "scale_linetype") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("discrete")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "limits" || key == "labels" || key == "title" ||
                key == "name" || key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[QStringLiteral("linetype")] = value;
        return;
    }
    if (name == "scale_shape_discrete" || name == "scale_shape") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("discrete")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "limits" || key == "labels" || key == "title" ||
                key == "name" || key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[QStringLiteral("shape")] = value;
        return;
    }
    if (name == "scale_linetype_manual") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("manual")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "values" || key == "limits" || key == "labels" ||
                key == "title" || key == "name" || key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[QStringLiteral("linetype")] = value;
        return;
    }
    if (name == "scale_shape_manual") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("manual")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "values" || key == "limits" || key == "labels" ||
                key == "title" || key == "name" || key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[QStringLiteral("shape")] = value;
        return;
    }
    if (name == "scale_size_identity" || name == "scale_alpha_identity" ||
        name == "scale_linewidth_identity") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("identity")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "guide" || key == "title" || key == "name")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        const QString aesthetic = name.find("size") != std::string::npos
            ? QStringLiteral("size")
            : name.find("alpha") != std::string::npos
                ? QStringLiteral("alpha") : QStringLiteral("linewidth");
        spec.scales[aesthetic] = value;
        return;
    }
    if (name == "scale_size_area") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("area")},
                          {QStringLiteral("max_size"), 8.0}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "max_size" || key == "range" || key == "limits" ||
                key == "breaks" || key == "labels" || key == "title" ||
                key == "name" || key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[QStringLiteral("size")] = value;
        return;
    }
    if (name == "scale_size_continuous" || name == "scale_size") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("continuous")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "range" || key == "limits" || key == "breaks" ||
                key == "labels" || key == "title" || key == "name" ||
                key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[QStringLiteral("size")] = value;
        return;
    }
    if (name == "scale_size_manual" || name == "scale_alpha_manual" ||
        name == "scale_linewidth_manual") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("manual")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "values" || key == "labels" || key == "limits" ||
                key == "breaks" || key == "title" || key == "name" ||
                key == "guide")
                value[QString::fromStdString(key)] =
                    parseGraphValue(raw, error);
        }
        const QString aesthetic =
            name.find("size") != std::string::npos
                ? QStringLiteral("size")
                : name.find("alpha") != std::string::npos
                      ? QStringLiteral("alpha")
                      : QStringLiteral("linewidth");
        spec.scales[aesthetic] = value;
        return;
    }
    if (name == "scale_size_binned" || name == "scale_alpha_binned" ||
        name == "scale_linewidth_binned") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("binned")},
                          {QStringLiteral("bins"), 4}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "bins" || key == "range" || key == "limits" ||
                key == "breaks" || key == "labels" || key == "title" ||
                key == "name" || key == "guide")
                value[QString::fromStdString(key)] =
                    parseGraphValue(raw, error);
        }
        const QString aesthetic =
            name.find("size") != std::string::npos
                ? QStringLiteral("size")
                : name.find("alpha") != std::string::npos
                      ? QStringLiteral("alpha")
                      : QStringLiteral("linewidth");
        spec.scales[aesthetic] = value;
        return;
    }
    if (name == "scale_x_binned" || name == "scale_y_binned") {
        QJsonObject& scale =
            name == "scale_x_binned" ? spec.xScale : spec.yScale;
        if (scale.value(QStringLiteral("type")).toString() ==
                QLatin1String("date") ||
            scale.value(QStringLiteral("date")).toBool(false))
            scale[QStringLiteral("date")] = true;
        scale[QStringLiteral("type")] = QStringLiteral("binned");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "bins" || key == "breaks" || key == "labels" ||
                key == "limits" || key == "title" || key == "name" ||
                key == "date")
                scale[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "xlim" || name == "ylim") {
        QJsonArray limits;
        for (const std::string& arg : args) {
            const QJsonValue value = parseGraphValue(arg, error);
            if (value.isArray()) {
                for (const QJsonValue& entry : value.toArray())
                    limits.append(entry);
            } else if (!value.isNull() && !value.isUndefined()) {
                limits.append(value);
            }
        }
        if (limits.size() < 2 || limits.size() > 2) {
            *error = QStringLiteral(
                         "line %1: %2 needs exactly two limits")
                         .arg(lineNumber).arg(QString::fromStdString(name));
            return;
        }
        QJsonObject& scale = name == "xlim" ? spec.xScale : spec.yScale;
        scale[QStringLiteral("limits")] = limits;
        return;
    }
    if (name == "scale_x_reverse" || name == "scale_y_reverse") {
        QJsonObject& scale =
            name == "scale_x_reverse" ? spec.xScale : spec.yScale;
        scale[QStringLiteral("reverse")] = true;
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name")
                scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits")
                scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide")
                scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "breaks")
                scale[QStringLiteral("breaks")] = parseGraphValue(raw, error);
            else if (key == "labels")
                scale[QStringLiteral("labels")] = parseGraphValue(raw, error);
            else if (key == "oob" || key == "na.rm" || key == "expand")
                scale[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_x_continuous" || name == "scale_y_continuous") {
        QJsonObject& scale = name == "scale_x_continuous" ? spec.xScale : spec.yScale;
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name") scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits") scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide") scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension" || key == "scale")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "trans") scale[QStringLiteral("trans")] = parseGraphValue(raw, error);
            else if (key == "oob" || key == "na.rm" || key == "expand")
                scale[QString::fromStdString(key)] = parseGraphValue(raw, error);
            else if (key == "breaks") scale[QStringLiteral("breaks")] = parseGraphValue(raw, error);
            else if (key == "labels") scale[QStringLiteral("labels")] = parseGraphValue(raw, error);
            else if (key == "sec_axis") scale[QStringLiteral("secAxis")] = parseGraphValue(raw, error);
            else if (key == "sec_offset") scale[QStringLiteral("secOffset")] = parseGraphValue(raw, error);
            else if (key == "sec_title") scale[QStringLiteral("secTitle")] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_color_brewer" || name == "scale_fill_brewer" ||
        name == "scale_colour_brewer") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("brewer")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "palette")
                value[QStringLiteral("palette")] = parseGraphValue(raw, error);
            else if (key == "limits" || key == "labels" || key == "title" ||
                     key == "name" || key == "guide" ||
                     key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        const QString key = name == "scale_fill_brewer" ? QStringLiteral("fill")
                                                         : QStringLiteral("color");
        spec.scales[key] = value;
        return;
    }
    if (name == "scale_x_sqrt" || name == "scale_y_sqrt") {
        QJsonObject& scale = name == "scale_x_sqrt" ? spec.xScale : spec.yScale;
        scale[QStringLiteral("trans")] = QStringLiteral("sqrt");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name")
                scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits")
                scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide")
                scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "oob" || key == "na.rm" || key == "expand")
                scale[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_x_log10" || name == "scale_y_log10") {
        QJsonObject& scale = name == "scale_x_log10" ? spec.xScale : spec.yScale;
        scale[QStringLiteral("trans")] = QStringLiteral("log10");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name")
                scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits")
                scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide")
                scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "oob" || key == "na.rm" || key == "expand")
                scale[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_x_log2" || name == "scale_y_log2" ||
        name == "scale_x_ln" || name == "scale_y_ln" ||
        name == "scale_x_reciprocal" || name == "scale_y_reciprocal" ||
        name == "scale_x_exp" || name == "scale_y_exp") {
        QJsonObject& scale = name.find("_x_") != std::string::npos
            ? spec.xScale : spec.yScale;
        const QString trans = name.find("log2") != std::string::npos
            ? QStringLiteral("log2")
            : name.find("_ln") != std::string::npos ? QStringLiteral("ln")
            : name.find("reciprocal") != std::string::npos
                ? QStringLiteral("reciprocal")
                : QStringLiteral("exp");
        scale[QStringLiteral("trans")] = trans;
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name")
                scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits")
                scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide")
                scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "oob" || key == "na.rm" || key == "expand")
                scale[QString::fromStdString(key)] = parseGraphValue(raw, error);
            else if (key == "breaks")
                scale[QStringLiteral("breaks")] = parseGraphValue(raw, error);
            else if (key == "labels")
                scale[QStringLiteral("labels")] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_x_time" || name == "scale_y_time") {
        QJsonObject& scale = name == "scale_x_time" ? spec.xScale : spec.yScale;
        scale[QStringLiteral("time")] = true;
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name")
                scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits")
                scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide")
                scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "breaks")
                scale[QStringLiteral("breaks")] = parseGraphValue(raw, error);
            else if (key == "labels")
                scale[QStringLiteral("labels")] = parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_x_datetime" || name == "scale_y_datetime") {
        QJsonObject& scale = name == "scale_x_datetime" ? spec.xScale : spec.yScale;
        scale[QStringLiteral("date")] = true;
        scale[QStringLiteral("type")] = QStringLiteral("date");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "title" || key == "name")
                scale[QStringLiteral("title")] = parseGraphValue(raw, error);
            else if (key == "limits")
                scale[QStringLiteral("limits")] = parseGraphValue(raw, error);
            else if (key == "guide")
                scale[QStringLiteral("guide")] = parseGraphValue(raw, error);
            else if (key == "extension")
                scale[QStringLiteral("extension")] = parseGraphValue(raw, error);
            else if (key == "breaks")
                scale[QStringLiteral("breaks")] = parseGraphValue(raw, error);
            else if (key == "labels")
                scale[QStringLiteral("labels")] = parseGraphValue(raw, error);
            else if (key == "timezone" || key == "tz")
                scale[QStringLiteral("timezone")] =
                    parseGraphValue(raw, error);
            else if (key == "date_breaks" || key == "date_labels")
                scale[QString::fromStdString(key)] =
                    parseGraphValue(raw, error);
            else if (key == "offset" || key == "date_offset")
                scale[QStringLiteral("dateOffset")] =
                    parseGraphValue(raw, error);
        }
        return;
    }
    if (name == "scale_color_identity" || name == "scale_fill_identity" ||
        name == "scale_colour_identity") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("identity")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "guide" || key == "extension" || key == "title" || key == "name")
                value[QString::fromStdString(key)] =
                    parseGraphValue(raw, error);
        }
        spec.scales[name.find("fill") != std::string::npos
                        ? QStringLiteral("fill") : QStringLiteral("color")] =
            value;
        return;
    }
    if (name == "scale_color_gradient" || name == "scale_fill_gradient" ||
        name == "scale_colour_gradient" || name == "scale_color_continuous" ||
        name == "scale_fill_continuous" || name == "scale_color_viridis" ||
        name == "scale_fill_viridis") {
        const bool viridis = name.find("viridis") != std::string::npos;
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("gradient")},
                          {QStringLiteral("low"), viridis ? QStringLiteral("#440154")
                                                          : QStringLiteral("#132b43")},
                          {QStringLiteral("high"), viridis ? QStringLiteral("#fde725")
                                                           : QStringLiteral("#56b1f7")}};
        if (viridis)
            value[QStringLiteral("mid")] = QStringLiteral("#21918c");
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "low" || key == "high" || key == "mid" ||
                key == "limits" || key == "labels" || key == "guide")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
            else if (key == "extension" || key == "scale")
                value[QStringLiteral("extension")] = parseGraphValue(raw, error);
        }
        spec.scales[name.find("fill") != std::string::npos ? QStringLiteral("fill")
                                                           : QStringLiteral("color")] = value;
        return;
    }
    if (name == "scale_color_binned" || name == "scale_fill_binned" ||
        name == "scale_colour_binned" || name == "scale_color_steps" ||
        name == "scale_fill_steps") {
        QJsonObject value{
            {QStringLiteral("type"), QStringLiteral("gradient")},
            {QStringLiteral("low"), QStringLiteral("#132b43")},
            {QStringLiteral("high"), QStringLiteral("#56b1f7")},
            {QStringLiteral("bins"), 5}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "low" || key == "high" || key == "mid" ||
                key == "bins" || key == "limits")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[name.find("fill") != std::string::npos
                        ? QStringLiteral("fill") : QStringLiteral("color")] =
            value;
        return;
    }
    if (name == "scale_color_gradient2" || name == "scale_fill_gradient2" ||
        name == "scale_colour_gradient2") {
        QJsonObject value{
            {QStringLiteral("type"), QStringLiteral("gradient")},
            {QStringLiteral("low"), QStringLiteral("#2166ac")},
            {QStringLiteral("mid"), QStringLiteral("#f7f7f7")},
            {QStringLiteral("high"), QStringLiteral("#b2182b")},
            {QStringLiteral("midpoint"), 0.0}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "low" || key == "mid" || key == "high" ||
                key == "midpoint")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[name.find("fill") != std::string::npos
                        ? QStringLiteral("fill") : QStringLiteral("color")] =
            value;
        return;
    }
    if (name == "scale_color_gradientn" || name == "scale_fill_gradientn" ||
        name == "scale_colour_gradientn") {
        QJsonObject value{
            {QStringLiteral("type"), QStringLiteral("gradient")},
            {QStringLiteral("colors"),
             QJsonArray{QStringLiteral("#440154"), QStringLiteral("#21918c"),
                       QStringLiteral("#fde725")}}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "colors" || key == "values")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[name.find("fill") != std::string::npos
                        ? QStringLiteral("fill") : QStringLiteral("color")] =
            value;
        return;
    }
    if (name == "scale_color_manual" || name == "scale_fill_manual" ||
        name == "scale_colour_manual") {
        QJsonObject value{{QStringLiteral("type"), QStringLiteral("manual")}};
        for (const std::string& arg : args) {
            std::string key, raw;
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            if (key == "values" || key == "limits" || key == "labels" ||
                key == "title" || key == "name" || key == "guide" || key == "extension")
                value[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        spec.scales[name == "scale_fill_manual" ? QStringLiteral("fill")
                                                : QStringLiteral("color")] = value;
        return;
    }
    if (name == "facet_null") {
        spec.facet = QJsonObject();
        return;
    }
    if (name == "facet_wrap" || name == "facet_grid") {
        QJsonObject facet{{QStringLiteral("type"),
                           name == "facet_wrap" ? QStringLiteral("wrap")
                                                : QStringLiteral("grid")}};
        auto varsJson = [](const std::string& text) -> QJsonValue {
            std::vector<std::string> vars;
            for (const std::string& part : splitArguments(
                     QString::fromStdString(text).replace('+', ',').toStdString())) {
                std::string name = trimCopy(part);
                if (!name.empty() && name.front() == '~')
                    name = trimCopy(name.substr(1));
                if (name.empty() || name == ".") continue;
                vars.push_back(name);
            }
            if (vars.empty()) return QJsonValue();
            if (vars.size() == 1)
                return QJsonValue(QString::fromStdString(vars.front()));
            QJsonArray array;
            for (const std::string& var : vars)
                array.append(QString::fromStdString(var));
            return array;
        };
        for (const std::string& arg : args) {
            std::string key, raw;
            if (splitNamedGraphArg(arg, &key, &raw)) {
                if (key == "by" || key == "rows" || key == "cols") {
                    const QJsonValue value = trimCopy(raw).find('+') !=
                        std::string::npos
                        ? varsJson(raw) : parseGraphValue(raw, error);
                    if (!value.isUndefined() && !value.isNull()) {
                        if (key == "as_table")
                            facet[QStringLiteral("as.table")] = value;
                        else
                            facet[QString::fromStdString(key)] = value;
                    }
                } else if (key == "ncol" || key == "nrow" ||
                           key == "scales" || key == "labeller" ||
                           key == "drop" || key == "switch" ||
                           key == "space" || key == "as.table" ||
                           key == "as_table" || key == "strip.position" ||
                           key == "strip_position" || key == "labeller.width" ||
                           key == "labeller_width" || key == "labels") {
                    QJsonValue value = parseGraphValue(raw, error);
                    if (key == "labeller") {
                        QString labeller = value.toString().toLower();
                        if (labeller == QLatin1String("both"))
                            labeller = QStringLiteral("label_both");
                        else if (labeller == QLatin1String("value"))
                            labeller = QStringLiteral("label_value");
                        value = labeller;
                    }
                    if (key == "as_table")
                        facet[QStringLiteral("as.table")] = value;
                    else if (key == "strip_position")
                        facet[QStringLiteral("strip.position")] = value;
                    else if (key == "labeller_width")
                        facet[QStringLiteral("labeller.width")] = value;
                    else
                        facet[QString::fromStdString(key)] = value;
                }
            } else if (!arg.empty()) {
                std::string formula = trimCopy(arg);
                if (!formula.empty() && formula.front() == '~')
                    formula = trimCopy(formula.substr(1));
                const size_t tilde = formula.find('~');
                if (tilde != std::string::npos) {
                    const QJsonValue rows = varsJson(formula.substr(0, tilde));
                    const QJsonValue cols = varsJson(formula.substr(tilde + 1));
                    if (!rows.isUndefined() && !rows.isNull())
                        facet[QStringLiteral("rows")] = rows;
                    if (!cols.isUndefined() && !cols.isNull())
                        facet[QStringLiteral("cols")] = cols;
                } else {
                    const QJsonValue by = varsJson(formula);
                    if (!by.isUndefined() && !by.isNull())
                        facet[QStringLiteral("by")] = by;
                }
            }
        }
        if (name == "facet_grid" && !facet.contains(QStringLiteral("rows")) &&
            !facet.contains(QStringLiteral("cols")) &&
            facet.contains(QStringLiteral("by"))) {
            facet[QStringLiteral("rows")] = facet.value(QStringLiteral("by"));
            facet.remove(QStringLiteral("by"));
        }
        if (name == "facet_wrap" && !facet.contains(QStringLiteral("by"))) {
            if (facet.contains(QStringLiteral("rows")))
                facet[QStringLiteral("by")] = facet.value(QStringLiteral("rows"));
            else if (facet.contains(QStringLiteral("cols")))
                facet[QStringLiteral("by")] = facet.value(QStringLiteral("cols"));
        }
        if (facet.contains(QStringLiteral("labeller"))) {
            const QString labeller =
                facet.value(QStringLiteral("labeller")).toString().toLower();
            if (labeller != QLatin1String("label_value") &&
                labeller != QLatin1String("label_both") &&
                labeller != QLatin1String("label_parsed") &&
                labeller != QLatin1String("label_wrap")) {
                *error = QStringLiteral(
                             "line %1: facet labeller must be label_value, label_both, label_parsed or label_wrap")
                             .arg(lineNumber);
                return;
            }
        }
        if (facet.contains(QStringLiteral("strip.position"))) {
            const QString position =
                facet.value(QStringLiteral("strip.position"))
                    .toString().toLower();
            static const std::set<QString> positions = {
                QStringLiteral("top"), QStringLiteral("bottom"),
                QStringLiteral("left"), QStringLiteral("right")};
            if (!positions.count(position)) {
                *error = QStringLiteral(
                             "line %1: strip.position must be top, bottom or left")
                             .arg(lineNumber);
                return;
            }
            if (!facet.contains(QStringLiteral("switch"))) {
                if (position == QLatin1String("bottom"))
                    facet[QStringLiteral("switch")] = QStringLiteral("x");
                else if (position == QLatin1String("left"))
                    facet[QStringLiteral("switch")] = QStringLiteral("y");
            }
        }
        if (facet.contains(QStringLiteral("switch"))) {
            const QString mode =
                facet.value(QStringLiteral("switch")).toString().toLower();
            if (mode != QLatin1String("x") && mode != QLatin1String("y") &&
                mode != QLatin1String("both") &&
                mode != QLatin1String("none")) {
                *error = QStringLiteral(
                             "line %1: facet switch must be x, y, both or none")
                             .arg(lineNumber);
                return;
            }
        }
        if (facet.contains(QStringLiteral("space"))) {
            const QString space =
                facet.value(QStringLiteral("space")).toString().toLower();
            if (space != QLatin1String("fixed") &&
                space != QLatin1String("free") &&
                space != QLatin1String("free_x") &&
                space != QLatin1String("free_y")) {
                *error = QStringLiteral(
                             "line %1: facet space must be fixed, free, free_x or free_y")
                             .arg(lineNumber);
                return;
            }
        }
        if (facet.contains(QStringLiteral("scales"))) {
            const QString scales =
                facet.value(QStringLiteral("scales")).toString().toLower();
            if (scales != QLatin1String("fixed") &&
                scales != QLatin1String("free") &&
                scales != QLatin1String("free_x") &&
                scales != QLatin1String("free_y")) {
                *error = QStringLiteral(
                             "line %1: facet scales must be fixed, free, free_x or free_y")
                             .arg(lineNumber);
                return;
            }
        }
        if (!facet.contains(QStringLiteral("by")) &&
            !facet.contains(QStringLiteral("rows")) &&
            !facet.contains(QStringLiteral("cols"))) {
            *error = QStringLiteral("line %1: %2 needs a column (by/rows/cols)")
                         .arg(lineNumber).arg(QString::fromStdString(name));
            return;
        }
        spec.facet = facet;
        return;
    }

    static const std::set<std::string> geoms = {
        "geom_point", "geom_line", "geom_path", "geom_step", "geom_smooth",
        "geom_bar", "geom_col", "geom_errorbar", "geom_hline", "geom_vline",
        "geom_text", "geom_label", "geom_area", "geom_ribbon",
        "geom_boxplot", "geom_violin", "geom_histogram", "geom_density",
        "geom_tile", "geom_segment", "geom_summary", "geom_freqpoly",
        "geom_abline", "geom_pointrange", "geom_linerange", "geom_rug",
        "geom_jitter", "geom_bin2d", "geom_hex", "geom_ecdf",
        "geom_curve", "geom_rect", "geom_density_2d", "geom_spoke",
        "geom_density_2d_filled", "geom_errorbarh", "geom_crossbar",
        "geom_dotplot", "geom_quantile", "geom_contour",
        "geom_function", "geom_text_repel", "geom_polygon",
        "geom_sf", "geom_map", "geom_blank", "geom_raster",
        "geom_label_repel", "geom_contour_filled", "geom_count",
        "geom_qq", "geom_qq_line"};
    static const std::map<std::string, std::string> statGeoms = {
        {"stat_identity", "point"}, {"stat_count", "bar"},
        {"stat_summary_bin", "summary_bin"},
        {"stat_quantile", "quantile"},
        {"stat_contour", "contour"},
        {"stat_contour_filled", "contour_filled"},
        {"stat_sum", "count"},
        {"stat_qq", "qq"}, {"stat_qq_line", "qq_line"},
        {"stat_unique", "point"},
        {"stat_summary_2d", "summary_2d"},
        {"stat_summary_hex", "summary_hex"},
        {"stat_function", "function"},
        {"stat_bin", "histogram"}, {"stat_summary", "summary"},
        {"stat_sum", "summary"}, {"stat_smooth", "smooth"},
        {"stat_ecdf", "ecdf"}, {"stat_density", "density"},
        {"stat_boxplot", "boxplot"}, {"stat_ydensity", "violin"},
        {"stat_density_2d", "density_2d"},
        {"stat_density_2d_filled", "density_2d_filled"},
        {"stat_bin2d", "bin2d"}, {"stat_bin_2d", "bin2d"},
        {"stat_binhex", "hex"}, {"stat_bin_hex", "hex"},
        {"stat_ellipse", "ellipse"}};
    const bool isStat = statGeoms.count(name) > 0;
    const bool isExtension =
        (name.rfind("geom_", 0) == 0 || name.rfind("stat_", 0) == 0) &&
        !geoms.count(name) && !isStat;
    if (geoms.count(name) || isStat || isExtension) {
        GraphLayer layer;
        layer.geom = isStat ? statGeoms.at(name) : name.substr(5);
        for (const std::string& arg : args) {
            std::string key, raw;
            if (arg.rfind("aes(", 0) == 0 && arg.back() == ')') {
                const std::string inner =
                    trimCopy(arg.substr(4, arg.size() - 5));
                GraphAes layerAes;
                QString aesError;
                if (!parseGraphAes(inner, layerAes, &aesError)) {
                    *error = QStringLiteral("line %1: %2").arg(lineNumber).arg(aesError);
                    return;
                }
                if (!layerAes.angle.empty() || !layerAes.radius.empty()) {
                    *error = QStringLiteral(
                                 "line %1: per-layer aes() does not support angle or radius")
                                 .arg(lineNumber);
                    return;
                }
                layer.aes = layerAes;
                continue;
            }
            if (!splitNamedGraphArg(arg, &key, &raw)) continue;
            // On line-like geoms, color.below sets the under-threshold
            // color and color.above is a shortcut for color= (the base
            // line color, which applies above the threshold as well).
            if (layer.geom == "line" || layer.geom == "path" ||
                layer.geom == "step") {
                if (key == "color.above" || key == "color_above" ||
                    key == "above_color")
                    key = "color";
                else if (key == "color.below" || key == "color_below" ||
                         key == "below_color")
                    key = "color.below";
            }
            if (key == "position") {
                const std::string positionText = trimCopy(raw);
                if (positionText.rfind("position_", 0) == 0 &&
                    positionText.back() == ')') {
                    const size_t open = positionText.find('(');
                    if (open != std::string::npos) {
                        const std::string positionName =
                            positionText.substr(9, open - 9);
                        QString mapped = QString::fromStdString(positionName);
                        if (mapped == QLatin1String("dodge"))
                            mapped = QStringLiteral("dodge");
                        else if (mapped == QLatin1String("dodge2"))
                            mapped = QStringLiteral("dodge2");
                        else if (mapped == QLatin1String("jitter"))
                            mapped = QStringLiteral("jitter");
                        else if (mapped == QLatin1String("jitterdodge"))
                            mapped = QStringLiteral("jitterdodge");
                        else if (mapped == QLatin1String("stack"))
                            mapped = QStringLiteral("stack");
                        else if (mapped == QLatin1String("fill"))
                            mapped = QStringLiteral("fill");
                        else if (mapped == QLatin1String("identity"))
                            mapped = QStringLiteral("identity");
                        else {
                            *error = QStringLiteral(
                                         "line %1: unsupported %2")
                                         .arg(lineNumber)
                                         .arg(QString::fromStdString(positionText));
                            return;
                        }
                        layer.params[QStringLiteral("position")] = mapped;
                        const std::string inner = positionText.substr(
                            open + 1, positionText.size() - open - 2);
                        for (const std::string& positionArg :
                             splitArguments(inner)) {
                            std::string positionKey, positionValue;
                            if (!splitNamedGraphArg(positionArg, &positionKey,
                                                    &positionValue))
                                continue;
                            QString target =
                                QString::fromStdString(positionKey);
                            const bool dodgePosition =
                                mapped == QLatin1String("dodge") ||
                                mapped == QLatin1String("dodge2");
                            if (target == QLatin1String("dodge.width") ||
                                (dodgePosition &&
                                 target == QLatin1String("width")))
                                target = QStringLiteral("dodge_width");
                            else if (target == QLatin1String("jitter.width"))
                                target = QStringLiteral("width");
                            else if (target == QLatin1String("jitter.height"))
                                target = QStringLiteral("height");
                            layer.params[target] =
                                parseGraphValue(positionValue, error);
                        }
                        continue;
                    }
                }
            }
            if (name == "geom_map" && key == "map_id") {
                layer.aes.group =
                    parseGraphValue(raw, error).toString().toStdString();
                continue;
            }
            layer.params[QString::fromStdString(key)] = parseGraphValue(raw, error);
        }
        if (isStat) {
            QString geomName =
                layer.params.value(QStringLiteral("geom")).toString();
            if (!geomName.isEmpty()) {
                if (geomName.startsWith(QLatin1String("geom_")))
                    geomName = geomName.mid(5);
                const std::string target = geomName.toStdString();
                if (!geoms.count("geom_" + target)) {
                    *error = QStringLiteral(
                                 "line %1: stat_* geom '%2' is not supported")
                                 .arg(lineNumber).arg(geomName);
                    return;
                }
                const bool countText =
                    name == "stat_count" &&
                    (target == "text" || target == "label");
                const bool countBar =
                    name == "stat_count" &&
                    (target == "bar" || target == "col");
                const bool summaryPoint =
                    (name == "stat_summary" || name == "stat_sum" ||
                     name == "stat_summary_bin") &&
                    target == "point";
                if (countText) {
                    layer.geom = target;
                    layer.params[QStringLiteral("stat")] =
                        QStringLiteral("count");
                } else if (countBar) {
                    // The natural bar geom already counts rows.
                } else if (summaryPoint) {
                    layer.params[QStringLiteral("error")] =
                        QStringLiteral("none");
                } else {
                    layer.geom = target;
                }
            }
        }
        if (name == "stat_unique")
            layer.params[QStringLiteral("stat")] = QStringLiteral("unique");
        if (isExtension && name.rfind("stat_", 0) == 0) {
            const QString id = QString::fromStdString(name.substr(5));
            layer.params[QStringLiteral("stat")] = id;
            QString geomName =
                layer.params.value(QStringLiteral("geom")).toString();
            if (!geomName.isEmpty()) {
                if (geomName.startsWith(QLatin1String("geom_")))
                    geomName = geomName.mid(5);
                layer.geom = geomName.toStdString();
            }
        }
        if (layer.geom == "smooth") {
            const QString method = layer.params.value(QStringLiteral("method")).toString();
            if (!method.isEmpty() && method != QLatin1String("ols") &&
                method != QLatin1String("lm") &&
                method != QLatin1String("loess")) {
                *error = QStringLiteral(
                             "line %1: geom_smooth supports method = ols or loess")
                             .arg(lineNumber);
                return;
            }
        }
        if (layer.geom == "text" || layer.geom == "label") {
            const QString stat =
                layer.params.value(QStringLiteral("stat")).toString().toLower();
            if (!stat.isEmpty() && stat != QLatin1String("count") &&
                stat != QLatin1String("percent") &&
                stat != QLatin1String("identity")) {
                *error = QStringLiteral(
                             "line %1: geom_text supports stat = identity, count or percent")
                             .arg(lineNumber);
                return;
            }
        }
        if (layer.geom == "histogram" || layer.geom == "freqpoly") {
            const QString closed =
                layer.params.value(QStringLiteral("closed")).toString().toLower();
            if (!closed.isEmpty() && closed != QLatin1String("left") &&
                closed != QLatin1String("right")) {
                *error = QStringLiteral(
                             "line %1: closed must be left or right")
                             .arg(lineNumber);
                return;
            }
        }
        if (layer.geom == "summary" || layer.geom == "summary_bin") {
            const QString fun = layer.params.contains(QStringLiteral("fun"))
                ? layer.params.value(QStringLiteral("fun")).toString()
                : layer.params.value(QStringLiteral("method")).toString();
            static const std::set<QString> functions = {
                QStringLiteral("mean"), QStringLiteral("median"),
                QStringLiteral("q1"), QStringLiteral("q3"),
                QStringLiteral("sum"), QStringLiteral("min"),
                QStringLiteral("max"), QStringLiteral("sd"),
                QStringLiteral("se")};
            if (!fun.isEmpty() && !functions.count(fun.toLower())) {
                *error = QStringLiteral(
                             "line %1: geom_summary supports mean, median, q1, q3, sum, min, max, sd or se")
                             .arg(lineNumber);
                return;
            }
            for (const char* key : {"fun.min", "fun.max"}) {
                const QString bound = layer.params
                    .value(QString::fromLatin1(key)).toString();
                if (!bound.isEmpty() && !functions.count(bound.toLower())) {
                    *error = QStringLiteral(
                                 "line %1: %2 must be mean, median, q1, q3, sum, min, max, sd or se")
                                 .arg(lineNumber)
                                 .arg(QString::fromLatin1(key));
                    return;
                }
            }
            const QString summaryError =
                layer.params.value(QStringLiteral("error")).toString();
            static const std::set<QString> errors = {
                QStringLiteral("se"), QStringLiteral("sd"),
                QStringLiteral("range"), QStringLiteral("none")};
            if (!summaryError.isEmpty() &&
                !errors.count(summaryError.toLower())) {
                *error = QStringLiteral(
                             "line %1: geom_summary supports error = se, sd, range or none")
                             .arg(lineNumber);
                return;
            }
        }
        if ((layer.geom == "hline" || layer.geom == "vline") &&
            !layer.params.contains(QStringLiteral("yintercept")) &&
            !layer.params.contains(QStringLiteral("xintercept"))) {
            *error = QStringLiteral("line %1: %2 needs an intercept")
                         .arg(lineNumber).arg(QString::fromStdString(name));
            return;
        }
        spec.layers.push_back(std::move(layer));
        return;
    }
    *error = QStringLiteral("line %1: unsupported @GRAPH function '%2'")
                 .arg(lineNumber).arg(QString::fromStdString(name));
}

int graphCallBalance(const std::string& text) {
    int depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') quoted = false;
            continue;
        }
        if (c == '"') { quoted = true; continue; }
        if (c == '(' || c == '[') ++depth;
        else if (c == ')' || c == ']') --depth;
    }
    return depth;
}

void parseGraphBody(const std::string& body, GraphSpec& spec) {
    if (!spec.error.isEmpty()) return;
    QString error;
    int lineNumber = 0;
    int callLine = 0;
    std::string pending;
    const QStringList lines = QString::fromStdString(body).split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        ++lineNumber;
        std::string line = stripGraphComment(raw.toStdString());
        if (line.empty() && pending.empty()) continue;
        while (!line.empty() && line.front() == '+') line = trimCopy(line.substr(1));
        while (!line.empty() && (line.back() == ';' || line.back() == '+'))
            line.pop_back();
        if (pending.empty()) callLine = lineNumber;
        if (!pending.empty()) pending += '\n';
        pending += line;
        if (graphCallBalance(pending) > 0) continue;
        parseGraphCall(pending, spec, &error, callLine);
        pending.clear();
        if (!error.isEmpty()) {
            spec.error = error;
            return;
        }
    }
    if (!pending.empty()) {
        spec.error = QStringLiteral("line %1: @GRAPH call is not closed").arg(callLine);
        return;
    }
    if (spec.layers.empty()) {
        spec.error = QStringLiteral("@GRAPH needs at least one geom_* layer");
        return;
    }
    bool needsX = false;
    bool needsY = false;
    for (const GraphLayer& layer : spec.layers) {
        if (layer.geom == "qq" || layer.geom == "qq_line") {
            if (spec.aes.sample.empty() && spec.aes.y.empty()) {
                spec.error = QStringLiteral(
                    "@GRAPH needs aes(sample = ...) for geom_qq");
                return;
            }
            continue;
        }
        if (layer.geom == "rect")
            continue;
        if (layer.geom == "histogram" || layer.geom == "density" ||
            layer.geom == "freqpoly" || layer.geom == "ecdf" ||
            layer.geom == "dotplot" || layer.geom == "function") {
            needsX = true;
            continue;
        }
        const QString stat =
            layer.params.value(QStringLiteral("stat")).toString();
        const bool countBar =
            (layer.geom == "bar" || layer.geom == "col" ||
             layer.geom == "text" || layer.geom == "label") &&
            (stat == QLatin1String("count") || spec.aes.y.empty());
        if (countBar) {
            needsX = true;
            continue;
        }
        needsX = needsY = true;
    }
    if ((needsX && spec.aes.x.empty()) ||
        (needsY && spec.aes.y.empty())) {
        spec.error = needsY
            ? QStringLiteral("@GRAPH needs aes(x = ..., y = ...)")
            : QStringLiteral("@GRAPH needs aes(x = ...)");
        return;
    }
    for (auto it = spec.labs.begin(); it != spec.labs.end(); ++it) {
        if (!it.value().isObject()) continue;
        QJsonObject element = it.value().toObject();
        const QJsonValue size = element.value(QStringLiteral("size"));
        if (size.isObject()) {
            const QJsonValue rel =
                size.toObject().value(QStringLiteral("rel"));
            if (rel.isDouble())
                element[QStringLiteral("size")] = qMax(
                    1, int(std::lround(rel.toDouble() * spec.baseSize)));
        }
        const QJsonValue lineWidth =
            element.value(QStringLiteral("linewidth"));
        if (lineWidth.isObject()) {
            const QJsonValue rel =
                lineWidth.toObject().value(QStringLiteral("rel"));
            if (rel.isDouble())
                element[QStringLiteral("linewidth")] =
                    std::clamp(rel.toDouble(), 0.05, 8.0);
        }
        it.value() = element;
    }
}

int resolveOutputPort(const Node& node, const std::string& rawSelector,
                      const std::string& directive, QString* error) {
    QString selector = QString::fromStdString(trimCopy(rawSelector));
    if (selector.size() >= 2 && selector.startsWith('"') && selector.endsWith('"'))
        selector = selector.mid(1, selector.size() - 2);
    if (selector.trimmed().isEmpty()) {
        *error = QStringLiteral("%1 needs an output label or port index")
                     .arg(QString::fromStdString(directive));
        return -1;
    }
    bool numeric = false;
    const int index = selector.toInt(&numeric);
    if (numeric && index >= 1 && index <= node.nOut) return index - 1;
    int found = -1;
    for (int i = 0; i < (int)node.outLabels.size() && i < node.nOut; ++i) {
        if (QString::fromStdString(node.outLabels[i]) != selector) continue;
        if (found >= 0) {
            *error = QStringLiteral("%1 selector '%2' matches more than one output")
                         .arg(QString::fromStdString(directive), selector);
            return -1;
        }
        found = i;
    }
    if (found < 0)
        *error = QStringLiteral("%1 refers to unknown output '%2'")
                     .arg(QString::fromStdString(directive), selector);
    return found;
}

int resolveGraphPort(const Node& node, const std::string& rawSelector,
                     QString* error) {
    return resolveOutputPort(node, rawSelector, "@GRAPH", error);
}

void setDataFrameOption(DataFrameViewSpec& spec, const std::string& keyRaw,
                        const std::string& rawValue,
                        const std::map<std::string, GraphConstant>& constants,
                        QString* error) {
    const QString key = QString::fromStdString(trimCopy(keyRaw)).toLower();
    const std::string substituted =
        substituteGraphConstants(rawValue, constants);
    QString valueError;
    const QJsonValue value = parseGraphValue(substituted, &valueError);
    if (!valueError.isEmpty()) {
        *error = valueError;
        return;
    }
    if (key == QLatin1String("title") || key == QLatin1String("label")) {
        if (!value.isString()) {
            *error = QStringLiteral("@DATAFRAME title must be a string");
            return;
        }
        spec.title = value.toString();
        spec.options[QStringLiteral("title")] = spec.title;
    } else if (key == QLatin1String("view") || key == QLatin1String("mode")) {
        if (!value.isString()) {
            *error = QStringLiteral("@DATAFRAME view must be \"table\" or \"chart\"");
            return;
        }
        const QString view = value.toString().trimmed().toLower();
        if (view == QLatin1String("table")) {
            spec.chart = false;
        } else if (view == QLatin1String("chart") ||
                   view == QLatin1String("plot")) {
            spec.chart = true;
        } else {
            *error = QStringLiteral("@DATAFRAME unknown view '%1' (use \"table\" or \"chart\")")
                         .arg(view);
            return;
        }
        spec.options[QStringLiteral("view")] =
            spec.chart ? QStringLiteral("chart") : QStringLiteral("table");
    } else if (key == QLatin1String("limit") || key == QLatin1String("rows")) {
        if (!value.isDouble() || value.toDouble() < 1.0 ||
            !std::isfinite(value.toDouble())) {
            *error = QStringLiteral("@DATAFRAME limit must be a positive number");
            return;
        }
        spec.limit = std::clamp(
            int(std::lround(value.toDouble())), 1, 1000000);
        spec.options[QStringLiteral("limit")] = spec.limit;
    } else {
        *error = QStringLiteral("@DATAFRAME unsupported option '%1'")
                     .arg(QString::fromStdString(trimCopy(keyRaw)));
    }
}

void parseDataFrameSpecs(
    Node& node, const std::string& source,
    const std::map<std::string, GraphConstant>& constants) {
    node.dataFrameViews.clear();
    node.dataFrameError.clear();
    auto fail = [&node](const QString& message) {
        if (node.dataFrameError.isEmpty()) node.dataFrameError = message;
    };
    size_t from = 0;
    size_t begin = 0, end = 0;
    std::string selector, body, scanError;
    bool hasBody = false;
    while (scanDataFrameDirective(source, from, begin, end, selector, body,
                                  hasBody, scanError)) {
        if (begin == std::string::npos) break;
        if (!scanError.empty()) {
            fail(QString::fromStdString(scanError));
            break;
        }
        DataFrameViewSpec spec;
        QString error;
        const std::vector<std::string> selectorArgs = splitArguments(selector);
        const std::string portSelector = selectorArgs.empty()
            ? selector : selectorArgs.front();
        for (size_t i = 1; i < selectorArgs.size() && error.isEmpty(); ++i) {
            std::string key, raw;
            if (!splitNamedGraphArg(selectorArgs[i], &key, &raw)) {
                error = QStringLiteral("@DATAFRAME option '%1' must use key = value")
                            .arg(QString::fromStdString(selectorArgs[i]));
                break;
            }
            setDataFrameOption(spec, key, raw, constants, &error);
        }
        if (error.isEmpty() && hasBody) {
            const std::string substituted = substituteGraphConstants(body, constants);
            size_t lineStart = 0;
            while (lineStart <= substituted.size() && error.isEmpty()) {
                size_t lineEnd = substituted.find('\n', lineStart);
                if (lineEnd == std::string::npos) lineEnd = substituted.size();
                std::string line = trimCopy(stripGraphLineComment(
                    substituted.substr(lineStart, lineEnd - lineStart)));
                while (!line.empty() &&
                       (line.back() == ';' || line.back() == ','))
                    line.pop_back();
                line = trimCopy(line);
                if (!line.empty()) {
                    std::string key, raw;
                    if (!splitNamedGraphArg(line, &key, &raw))
                        error = QStringLiteral("@DATAFRAME option '%1' must use key = value")
                                    .arg(QString::fromStdString(line));
                    else
                        setDataFrameOption(spec, key, raw, constants, &error);
                }
                if (lineEnd >= substituted.size()) break;
                lineStart = lineEnd + 1;
            }
        }
        int port = -1;
        if (error.isEmpty()) {
            port = resolveOutputPort(node, portSelector, "@DATAFRAME", &error);
        }
        if (!error.isEmpty()) {
            fail(error);
            from = end;
            continue;
        }
        spec.port = port;
        if (port < (int)node.outTypes.size() &&
            node.outTypes[port].kind != PortTypeKind::Any &&
            node.outTypes[port].kind != PortTypeKind::DataFrame) {
            spec.error = QStringLiteral("@DATAFRAME output must be a DataFrame");
            fail(spec.error);
        }
        node.dataFrameViews.push_back(std::move(spec));
        from = end;
    }
}

void setTextViewOption(TextViewSpec& spec, const std::string& keyRaw,
                       const std::string& rawValue,
                       const std::map<std::string, GraphConstant>& constants,
                       QString* error) {
    const QString key = QString::fromStdString(trimCopy(keyRaw)).toLower();
    const std::string substituted = substituteGraphConstants(rawValue, constants);
    QString valueError;
    const QJsonValue value = parseGraphValue(substituted, &valueError);
    if (!valueError.isEmpty()) {
        *error = valueError;
        return;
    }
    if (key == QLatin1String("title") || key == QLatin1String("label")) {
        if (!value.isString()) {
            *error = QStringLiteral("@TEXT title must be a string");
            return;
        }
        spec.title = value.toString();
        spec.options[QStringLiteral("title")] = spec.title;
    } else if (key == QLatin1String("wrap")) {
        if (!value.isBool()) {
            *error = QStringLiteral("@TEXT wrap must be true or false");
            return;
        }
        spec.wrap = value.toBool();
        spec.options[QStringLiteral("wrap")] = spec.wrap;
    } else {
        *error = QStringLiteral("@TEXT unsupported option '%1'")
                     .arg(QString::fromStdString(trimCopy(keyRaw)));
    }
}

void parseTextViewSpecs(
    Node& node, const std::string& source,
    const std::map<std::string, GraphConstant>& constants) {
    node.textViews.clear();
    node.textError.clear();
    auto fail = [&node](const QString& message) {
        if (node.textError.isEmpty()) node.textError = message;
    };
    size_t from = 0;
    size_t begin = 0, end = 0;
    std::string selector, body, scanError;
    bool hasBody = false;
    while (scanTextDirective(source, from, begin, end, selector, body,
                             hasBody, scanError)) {
        if (begin == std::string::npos) break;
        if (!scanError.empty()) {
            fail(QString::fromStdString(scanError));
            break;
        }
        TextViewSpec spec;
        QString error;
        const std::vector<std::string> selectorArgs = splitArguments(selector);
        const std::string portSelector = selectorArgs.empty()
            ? selector : selectorArgs.front();
        for (size_t i = 1; i < selectorArgs.size() && error.isEmpty(); ++i) {
            std::string key, raw;
            if (!splitNamedGraphArg(selectorArgs[i], &key, &raw)) {
                error = QStringLiteral("@TEXT option '%1' must use key = value")
                            .arg(QString::fromStdString(selectorArgs[i]));
                break;
            }
            setTextViewOption(spec, key, raw, constants, &error);
        }
        if (error.isEmpty() && hasBody) {
            const std::string substituted = substituteGraphConstants(body, constants);
            size_t lineStart = 0;
            while (lineStart <= substituted.size() && error.isEmpty()) {
                size_t lineEnd = substituted.find('\n', lineStart);
                if (lineEnd == std::string::npos) lineEnd = substituted.size();
                std::string line = trimCopy(stripGraphLineComment(
                    substituted.substr(lineStart, lineEnd - lineStart)));
                while (!line.empty() &&
                       (line.back() == ';' || line.back() == ','))
                    line.pop_back();
                line = trimCopy(line);
                if (!line.empty()) {
                    std::string key, raw;
                    if (!splitNamedGraphArg(line, &key, &raw))
                        error = QStringLiteral("@TEXT option '%1' must use key = value")
                                    .arg(QString::fromStdString(line));
                    else
                        setTextViewOption(spec, key, raw, constants, &error);
                }
                if (lineEnd >= substituted.size()) break;
                lineStart = lineEnd + 1;
            }
        }
        int port = -1;
        if (error.isEmpty())
            port = resolveOutputPort(node, portSelector, "@TEXT", &error);
        if (!error.isEmpty()) {
            fail(error);
            from = end;
            continue;
        }
        spec.port = port;
        if (port < (int)node.outTypes.size() &&
            node.outTypes[port].kind != PortTypeKind::Any &&
            node.outTypes[port].kind != PortTypeKind::Text) {
            spec.error = QStringLiteral("@TEXT output must be Text");
            fail(spec.error);
        }
        node.textViews.push_back(std::move(spec));
        from = end;
    }
}

void parseGraphSpecs(Node& node, const std::string& source) {
    node.outGraphs.assign(node.nOut, GraphSpec{});
    node.graphError.clear();
    const auto constants = extractGraphConstants(source);
    parseDataFrameSpecs(node, source, constants);
    parseTextViewSpecs(node, source, constants);
    size_t from = 0;
    size_t begin = 0, end = 0;
    std::string selector, body, scanError;
    while (scanGraphBlock(source, from, begin, end, selector, body, scanError)) {
        if (begin == std::string::npos) break;
        if (!scanError.empty()) {
            node.graphError = QString::fromStdString(scanError);
            break;
        }
        QString error;
        const std::vector<std::string> selectorArgs = splitArguments(selector);
        const std::string portSelector = selectorArgs.empty()
            ? selector : selectorArgs.front();
        QString backend;
        bool interactive = false;
        bool hasExportSize = false;
        QJsonValue exportSizeValue;
        QString exportSizeError;
        for (size_t i = 1; i < selectorArgs.size(); ++i) {
            std::string key, raw;
            if (!splitNamedGraphArg(selectorArgs[i], &key, &raw)) continue;
            if (key == "backend")
                backend = parseGraphValue(raw, &error).toString();
            else if (key == "interactive" || key == "interaction")
                interactive = parseGraphValue(raw, &error).toBool();
            else if (key == "export_size") {
                hasExportSize = true;
                exportSizeValue = parseGraphValue(raw, &exportSizeError);
            }
        }
        const int port = resolveGraphPort(node, portSelector, &error);
        if (port < 0) {
            node.graphError = error;
        } else if (node.outGraphs[port].present) {
            node.graphError = QStringLiteral("more than one @GRAPH for output '%1'")
                                  .arg(QString::fromStdString(selector));
        } else {
            GraphSpec spec;
            spec.present = true;
            spec.port = port;
            spec.backend = backend;
            spec.interactive = interactive;
            if (hasExportSize) {
                QString sizeError = exportSizeError;
                if (sizeError.isEmpty()) {
                    const QJsonArray values = exportSizeValue.toArray();
                    if (!exportSizeValue.isArray() || values.size() != 2 ||
                        !values.at(0).isDouble() || !values.at(1).isDouble()) {
                        sizeError = QStringLiteral(
                            "@GRAPH export_size must be [width, height] in pixels");
                    } else {
                        const double width = values.at(0).toDouble();
                        const double height = values.at(1).toDouble();
                        if (!std::isfinite(width) || !std::isfinite(height) ||
                            width < 1.0 || height < 1.0) {
                            sizeError = QStringLiteral(
                                "@GRAPH export_size must be [width, height] in pixels");
                        } else {
                            spec.exportWidth = int(std::lround(width));
                            spec.exportHeight = int(std::lround(height));
                        }
                    }
                }
                if (!sizeError.isEmpty()) spec.error = sizeError;
            }
            parseGraphBody(substituteGraphConstants(body, constants), spec);
            if (spec.error.isEmpty() && port < (int)node.outTypes.size() &&
                node.outTypes[port].kind != PortTypeKind::Any &&
                node.outTypes[port].kind != PortTypeKind::DataFrame) {
                spec.error = QStringLiteral("@GRAPH output must be a DataFrame");
            }
            node.outGraphs[port] = std::move(spec);
        }
        from = end;
    }
}

void parseExportSpecs(Node& node, const std::string& source,
                      const std::map<std::string, GraphConstant>& constants) {
    node.exports.clear();
    node.exportError.clear();
    auto fail = [&node](const QString& message) {
        if (node.exportError.isEmpty()) node.exportError = message;
    };
    size_t from = 0;
    size_t begin = 0, end = 0;
    std::string selector, scanError;
    while (scanExportDirective(source, from, begin, end, selector, scanError)) {
        if (begin == std::string::npos) break;
        if (!scanError.empty()) {
            fail(QString::fromStdString(scanError));
            break;
        }
        from = end;
        const std::vector<std::string> args = splitArguments(selector);
        if (args.size() != 2) {
            fail(QStringLiteral(
                "@EXPORT expects @EXPORT(target, \"path/name.ext\")"));
            continue;
        }
        const QString target = QString::fromStdString(trimCopy(args[0]));
        QString valueError;
        const QJsonValue pathValue =
            parseGraphValue(substituteGraphConstants(args[1], constants),
                            &valueError);
        if (!valueError.isEmpty()) {
            fail(QStringLiteral("@EXPORT %1").arg(valueError));
            continue;
        }
        if (!pathValue.isString()) {
            fail(QStringLiteral(
                "@EXPORT path must be a string literal or $const"));
            continue;
        }
        const QString path = pathValue.toString().trimmed();
        if (path.isEmpty()) {
            fail(QStringLiteral("@EXPORT path must not be empty"));
            continue;
        }
        QString portError;
        const int port = resolveOutputPort(node, trimCopy(args[0]), "@EXPORT",
                                           &portError);
        if (port < 0) {
            fail(portError);
            continue;
        }
        ExportSpec spec;
        spec.port = port;
        spec.path = path;
        spec.format = QFileInfo(path).suffix().toLower();
        static const QStringList formats{
            QStringLiteral("csv"), QStringLiteral("tsv"), QStringLiteral("json"),
            QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("png"),
            QStringLiteral("svg"), QStringLiteral("pdf")};
        if (!formats.contains(spec.format)) {
            spec.error = QStringLiteral(
                "@EXPORT unsupported extension '.%1' (use csv, tsv, json, txt, md, png, svg or pdf)")
                .arg(spec.format);
        } else {
            const PortTypeKind declared =
                port < (int)node.outTypes.size()
                    ? node.outTypes[port].kind : PortTypeKind::Any;
            const bool imageFormat =
                spec.format == QLatin1String("png") ||
                spec.format == QLatin1String("svg") ||
                spec.format == QLatin1String("pdf");
            if ((spec.format == QLatin1String("csv") ||
                 spec.format == QLatin1String("tsv")) &&
                declared != PortTypeKind::Any &&
                declared != PortTypeKind::DataFrame) {
                spec.error = QStringLiteral(
                    "@EXPORT .%1 requires a DataFrame output ('%2')")
                    .arg(spec.format, target);
            } else if (imageFormat) {
                if (declared != PortTypeKind::Any &&
                    declared != PortTypeKind::DataFrame) {
                    spec.error = QStringLiteral(
                        "@EXPORT .%1 requires a DataFrame output ('%2')")
                        .arg(spec.format, target);
                } else if (port >= (int)node.outGraphs.size() ||
                           !node.outGraphs[port].present) {
                    spec.error = QStringLiteral(
                        "@EXPORT .%1 requires an @GRAPH block for output '%2'")
                        .arg(spec.format, target);
                } else {
                    spec.graph = true;
                }
            }
        }
        if (!spec.error.isEmpty()) fail(spec.error);
        node.exports.push_back(std::move(spec));
    }
}

QJsonObject graphAesJson(const GraphAes& aes) {
    QJsonObject out;
    if (!aes.x.empty()) out[QStringLiteral("x")] = QString::fromStdString(aes.x);
    if (!aes.y.empty()) out[QStringLiteral("y")] = QString::fromStdString(aes.y);
    if (!aes.color.empty()) out[QStringLiteral("color")] = QString::fromStdString(aes.color);
    if (!aes.fill.empty()) out[QStringLiteral("fill")] = QString::fromStdString(aes.fill);
    if (!aes.group.empty()) out[QStringLiteral("group")] = QString::fromStdString(aes.group);
    if (!aes.label.empty()) out[QStringLiteral("label")] = QString::fromStdString(aes.label);
    if (!aes.size.empty()) out[QStringLiteral("size")] = QString::fromStdString(aes.size);
    if (!aes.alpha.empty()) out[QStringLiteral("alpha")] = QString::fromStdString(aes.alpha);
    if (!aes.shape.empty()) out[QStringLiteral("shape")] = QString::fromStdString(aes.shape);
    if (!aes.linetype.empty()) out[QStringLiteral("linetype")] = QString::fromStdString(aes.linetype);
    if (!aes.linewidth.empty()) out[QStringLiteral("linewidth")] = QString::fromStdString(aes.linewidth);
    if (!aes.angle.empty()) out[QStringLiteral("angle")] = QString::fromStdString(aes.angle);
    if (!aes.radius.empty()) out[QStringLiteral("radius")] = QString::fromStdString(aes.radius);
    if (!aes.ymin.empty()) out[QStringLiteral("ymin")] = QString::fromStdString(aes.ymin);
    if (!aes.ymax.empty()) out[QStringLiteral("ymax")] = QString::fromStdString(aes.ymax);
    if (!aes.xmin.empty()) out[QStringLiteral("xmin")] = QString::fromStdString(aes.xmin);
    if (!aes.xmax.empty()) out[QStringLiteral("xmax")] = QString::fromStdString(aes.xmax);
    if (!aes.xend.empty()) out[QStringLiteral("xend")] = QString::fromStdString(aes.xend);
    if (!aes.yend.empty()) out[QStringLiteral("yend")] = QString::fromStdString(aes.yend);
    if (!aes.weight.empty()) out[QStringLiteral("weight")] = QString::fromStdString(aes.weight);
    if (!aes.z.empty()) out[QStringLiteral("z")] = QString::fromStdString(aes.z);
    if (!aes.sample.empty())
        out[QStringLiteral("sample")] = QString::fromStdString(aes.sample);
    return out;
}

} // namespace

GraphSpec applyStyleOverrides(const GraphSpec& spec,
                              const QJsonObject& style) {
    GraphSpec styled = spec;
    if (style.isEmpty()) return styled;
    const QJsonObject labs = style.value(QStringLiteral("labs")).toObject();
    for (auto it = labs.constBegin(); it != labs.constEnd(); ++it)
        styled.labs[it.key()] = it.value();
    const QJsonObject theme = style.value(QStringLiteral("theme")).toObject();
    for (auto it = theme.constBegin(); it != theme.constEnd(); ++it)
        styled.labs[it.key()] = it.value();
    const QJsonObject layers = style.value(QStringLiteral("layers")).toObject();
    for (auto it = layers.constBegin(); it != layers.constEnd(); ++it) {
        bool ok = false;
        const int index = it.key().toInt(&ok);
        if (!ok || index < 0 || index >= int(styled.layers.size())) continue;
        const QJsonObject params = it.value().toObject();
        for (auto p = params.constBegin(); p != params.constEnd(); ++p)
            styled.layers[index].params[p.key()] = p.value();
    }
    return styled;
}

QString graphDescription(const QJsonObject& spec) {
    const QJsonObject labs = spec.value(QStringLiteral("labs")).toObject();
    const QString alt = labs.value(QStringLiteral("alt")).toString().trimmed();
    if (!alt.isEmpty()) return alt;
    QStringList parts;
    for (const char* key : {"title", "subtitle", "caption"}) {
        const QString text =
            labs.value(QString::fromLatin1(key)).toString().trimmed();
        if (!text.isEmpty()) parts << text;
    }
    return parts.isEmpty() ? QStringLiteral("QNesto Econograph graph")
                           : parts.join(QStringLiteral(". "));
}


bool exportGraphImage(const GraphSpec& spec, const PortValue& value,
                      qnesto::sdk::PlotBackendInterface* backend,
                      const QSize& defaultSize, bool dark,
                      const QString& path, QString* error) {
    if (!backend) {
        if (error) *error = QStringLiteral("plot backend is not loaded");
        return false;
    }
    if (!value.hasValue || value.kind != PortKind::DataFrame) {
        if (error) *error = QStringLiteral("graph export needs a DataFrame output");
        return false;
    }
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != QLatin1String("png") && suffix != QLatin1String("svg") &&
        suffix != QLatin1String("pdf")) {
        if (error) *error = QStringLiteral("graph export needs .png, .svg or .pdf");
        return false;
    }
    const int requestedWidth = spec.exportWidth > 0
        ? spec.exportWidth : defaultSize.width();
    const int requestedHeight = spec.exportHeight > 0
        ? spec.exportHeight : defaultSize.height();
    const QSize size(std::max(80, requestedWidth),
                     std::max(60, requestedHeight));
    const QString directory = QFileInfo(path).absolutePath();
    if (!directory.isEmpty() && !QDir().mkpath(directory)) {
        if (error) *error = QStringLiteral("cannot create directory %1").arg(directory);
        return false;
    }
    const QJsonObject specJson = spec.toJson();
    const QJsonObject data = portValueEnvelope(value);
    const QString title = spec.labs.value(QStringLiteral("title")).toString();
    if (suffix == QLatin1String("png")) {
        QString renderError;
        QImage image = backend->render(specJson, data, size, dark, &renderError);
        if (image.isNull()) {
            if (error)
                *error = renderError.isEmpty()
                    ? QStringLiteral("plot backend could not render the graph")
                    : renderError;
            return false;
        }
        if (image.size() != size)
            image = image.scaled(size, Qt::IgnoreAspectRatio,
                                 Qt::SmoothTransformation);
        QImageWriter writer(path);
        writer.setText(QStringLiteral("Title"),
                       title.isEmpty() ? QStringLiteral("Graph") : title);
        writer.setText(QStringLiteral("Description"), graphDescription(specJson));
        if (!writer.write(image)) {
            if (error)
                *error = writer.errorString().isEmpty()
                    ? QStringLiteral("could not write the PNG")
                    : writer.errorString();
            return false;
        }
        return true;
    }
#if !defined(Q_OS_WASM)
    if (suffix == QLatin1String("svg")) {
        auto* vector = dynamic_cast<qnesto::sdk::VectorPlotBackendInterface*>(
            backend);
        if (!vector) {
            if (error) *error = QStringLiteral("backend does not support vector export");
            return false;
        }
        QSvgGenerator generator;
        generator.setFileName(path);
        generator.setSize(size);
        generator.setViewBox(QRect(0, 0, size.width(), size.height()));
        generator.setTitle(title.isEmpty() ? QStringLiteral("Graph") : title);
        generator.setDescription(graphDescription(specJson));
        QPainter painter;
        if (!painter.begin(&generator)) {
            if (error) *error = QStringLiteral("could not open the SVG file");
            return false;
        }
        QString vectorError;
        const bool ok = vector->renderTo(&painter, specJson, data, size, dark,
                                         &vectorError);
        painter.end();
        if (!ok) {
            QFile::remove(path);
            if (error) *error = vectorError;
            return false;
        }
        return true;
    }
#endif
    auto* vector = dynamic_cast<qnesto::sdk::VectorPlotBackendInterface*>(backend);
    if (vector) {
        QPdfWriter writer(path);
        writer.setResolution(96);
        writer.setPageSize(QPageSize(QSizeF(size) * 0.75, QPageSize::Point,
                                     QString()));
        writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
        writer.setTitle(graphDescription(specJson));
        writer.setCreator(QStringLiteral("QNEsto Econograph"));
        QPainter painter;
        if (painter.begin(&writer)) {
            QString vectorError;
            const bool ok = vector->renderTo(&painter, specJson, data, size,
                                             dark, &vectorError);
            painter.end();
            if (ok) return true;
            if (error) *error = vectorError;
        }
        QFile::remove(path);
    }
    QString renderError;
    const QImage raster = backend->render(specJson, data, size, dark, &renderError);
    if (raster.isNull()) {
        if (error)
            *error = renderError.isEmpty()
                ? QStringLiteral("plot backend could not render the graph")
                : renderError;
        return false;
    }
    QPdfWriter writer(path);
    writer.setResolution(96);
    writer.setPageSize(QPageSize(QSizeF(size) * 0.75, QPageSize::Point,
                                 QString()));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
    writer.setTitle(graphDescription(specJson));
    writer.setCreator(QStringLiteral("QNEsto Econograph"));
    QPainter painter;
    if (!painter.begin(&writer)) {
        if (error) *error = QStringLiteral("could not open the PDF file");
        return false;
    }
    painter.drawImage(QPointF(0, 0), raster);
    painter.end();
    return true;
}

QJsonObject GraphSpec::toJson() const {
    QJsonObject out;
    out[QStringLiteral("present")] = present;
    out[QStringLiteral("port")] = port;
    out[QStringLiteral("interactive")] = interactive;
    out[QStringLiteral("aes")] = graphAesJson(aes);
    QJsonArray layerArray;
    for (const GraphLayer& layer : layers) {
        QJsonObject object;
        object[QStringLiteral("geom")] = QString::fromStdString(layer.geom);
        object[QStringLiteral("aes")] = graphAesJson(layer.aes);
        object[QStringLiteral("params")] = layer.params;
        layerArray.append(object);
    }
    out[QStringLiteral("layers")] = layerArray;
    out[QStringLiteral("labs")] = labs;
    out[QStringLiteral("xScale")] = xScale;
    out[QStringLiteral("yScale")] = yScale;
    out[QStringLiteral("scales")] = scales;
    if (!guides.isEmpty()) out[QStringLiteral("guides")] = guides;
    if (!annotations.isEmpty()) out[QStringLiteral("annotations")] = annotations;
    out[QStringLiteral("facet")] = facet;
    if (!backend.isEmpty()) out[QStringLiteral("backend")] = backend;
    if (exportWidth > 0 && exportHeight > 0) {
        QJsonArray size;
        size.append(exportWidth);
        size.append(exportHeight);
        out[QStringLiteral("exportSize")] = size;
    }
    if (!xlim.isEmpty()) out[QStringLiteral("xlim")] = xlim;
    if (!ylim.isEmpty()) out[QStringLiteral("ylim")] = ylim;
    out[QStringLiteral("coord")] = coord;
    out[QStringLiteral("theme")] = theme;
    out[QStringLiteral("baseSize")] = baseSize;
    if (!error.isEmpty()) out[QStringLiteral("error")] = error;
    return out;
}

PortValue portFromEnvelope(const QJsonObject& envelope) {
    PortValue value;
    const QString kind = envelope.value("kind").toString();
    if (kind == "number" || kind == "int") {
        value.kind = PortKind::Number;
        value.number = envelope.value("value").toDouble();
        value.hasValue = true;
    } else if (kind == "bool") {
        value.kind = PortKind::Bool;
        value.boolean = envelope.value("value").toBool();
        value.hasValue = true;
    } else if (kind == "text") {
        value.kind = PortKind::Text;
        value.text = envelope.value("value").toString();
        value.hasValue = true;
    } else if (kind == "list") {
        const QJsonArray items = envelope.value("items").toArray();
        auto numbers = std::make_shared<std::vector<double>>();
        bool allNumbers = true;
        for (const auto& item : items) {
            const QJsonObject object = item.toObject();
            const QString itemKind = object.value("kind").toString();
            if (itemKind != "number" && itemKind != "int") { allNumbers = false; break; }
            numbers->push_back(object.value("value").toDouble());
        }
        value.hasValue = true;
        if (allNumbers) {
            value.kind = PortKind::List;
            value.vec = std::move(numbers);
            value.summary = QStringLiteral("list(%1)").arg(items.size());
        } else {
            value.kind = PortKind::List;
            value.rich = envelope;
            value.summary = QStringLiteral("list(%1)").arg(items.size());
        }
    } else if (kind == "dataframe") {
        value.kind = PortKind::DataFrame;
        value.rich = envelope;
        value.summary = envelope.value("summary").toString();
        if (value.summary.isEmpty()) {
            const int n = envelope.value("n").toInt();
            const int columns = envelope.value("columns").toArray().size();
            value.summary = QStringLiteral("DataFrame %1x%2").arg(n).arg(columns);
        }
        value.hasValue = true;
    } else if (kind == "model") {
        value.kind = PortKind::Model;
        value.rich = envelope;
        value.summary = envelope.value("summary").toString();
        if (value.summary.isEmpty())
            value.summary = envelope.value("modelType").toString();
        value.hasValue = true;
    } else if (kind == "series") {
        value.kind = PortKind::Series;
        value.rich = envelope;
        value.summary = envelope.value("name").toString();
        value.hasValue = true;
    } else if (kind == "dict" || kind == "plot" || kind == "geometry" ||
               kind == "opaque") {
        value.kind = PortKind::Json;
        value.rich = envelope;
        value.summary = envelope.value("summary").toString();
        value.hasValue = true;
    }
    return value;
}

QJsonObject listEnvelope(const PortValue& value) {
    if (value.kind == PortKind::List) return portValueEnvelope(value);
    QJsonArray items;
    items.append(portValueEnvelope(value));
    return QJsonObject{{"kind", "list"}, {"items", items}};
}


QString portValueText(const PortValue& value) {
    if (!value.hasValue) return {};
    switch (value.kind) {
    case PortKind::Number:
        return QString::number(value.number, 'g', 6);
    case PortKind::Bool:
        return value.boolean ? QStringLiteral("true") : QStringLiteral("false");
    case PortKind::Series:
    case PortKind::DataFrame:
    case PortKind::Model:
    case PortKind::Json:
        return value.summary.isEmpty() ? QStringLiteral("object") : value.summary;
    case PortKind::Text: {
        QString text = value.text;
        text.replace('\n', ' ');
        if (text.size() > 32) text = text.left(29) + QStringLiteral("...");
        return QLatin1Char('"') + text + QLatin1Char('"');
    }
    case PortKind::List: {
        if (!value.vec) return QStringLiteral("[]");
        QString text = QStringLiteral("[");
        const int count = (int)value.vec->size();
        for (int i = 0; i < count && i < 6; ++i) {
            if (i) text += QStringLiteral(", ");
            text += QString::number((*value.vec)[i], 'g', 6);
        }
        if (count > 6) text += QStringLiteral(", ...");
        return text + QLatin1Char(']');
    }
    case PortKind::Matrix:
        return QStringLiteral("%1x%2").arg(value.rows).arg(value.cols);
    }
    return {};
}

Node* Graph::find(int id) {
    for (auto& n : nodes) if (n.id == id) return &n;
    return nullptr;
}

const Node* Graph::find(int id) const {
    for (const auto& n : nodes) if (n.id == id) return &n;
    return nullptr;
}

int Graph::addNode(float x, float y, NodeType t) {
    Node n;
    n.id = nextId++;
    n.x = x; n.y = y;
    n.type = t;
    n.width = 120.0f;   // minimum width
    n.height = 80.0f;   // minimum height
    if (t == NodeType::Script) {
        n.title = "script";
        n.nIn = 0;
        n.nOut = 0;
    } else if (t == NodeType::Scope) {
        n.title = "scope";
        n.nIn = 1;
        n.nOut = 0;
    } else {
        n.title = "node";
        n.nIn = 1;
        n.nOut = 1;
    }
    n.inputs.resize(n.nIn);
    n.outputs.resize(n.nOut);
    // Set up pass-through execution for dedicated nodes
    if (t == NodeType::Dedicated) {
        n.execute = [](Node& node) {
            if (node.nIn > 0 && node.nOut > 0 &&
                !node.inputs.empty() && !node.outputs.empty()) {
                node.outputs[0] = node.inputs[0];
            }
        };
    }
    int id = n.id;
    nodes.push_back(std::move(n));
    // Set up execution callback for script nodes (Hay @IN/@OU syntax)
    if (t == NodeType::Script) {
        Node& node = nodes.back();
        setupHayScriptNode(node);
    }
    return id;
}

bool Graph::connect(int from, int fromPort, int to, int toPort) {
    if (!find(from) || !find(to)) return false;
    Node* src = find(from);
    Node* dst = find(to);
    if (fromPort < 0 || fromPort >= src->nOut) return false;
    if (toPort < 0 || toPort >= dst->nIn) return false;
    for (const auto& e : edges)
        if (e.from == from && e.fromPort == fromPort && e.to == to && e.toPort == toPort)
            return false;
    // Closing a cycle makes this a unit-delay feedback edge, so the forward
    // evaluation order stays acyclic.
    const bool feedback = (from == to) || reachesForward(edges, to, from);
    edges.push_back({from, fromPort, to, toPort, feedback});
    return true;
}

void Graph::removeNode(int id) {
    edges.erase(std::remove_if(edges.begin(), edges.end(),
        [id](const Edge& e) { return e.from == id || e.to == id; }), edges.end());
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
        [id](const Node& n) { return n.id == id; }), nodes.end());
}

void Graph::removeEdge(int from, int fromPort, int to, int toPort) {
    edges.erase(std::remove_if(edges.begin(), edges.end(),
        [from, fromPort, to, toPort](const Edge& e) {
            return e.from == from && e.fromPort == fromPort && e.to == to && e.toPort == toPort;
        }), edges.end());
}

void Graph::pruneInvalidEdges() {
    std::vector<Edge> kept;
    kept.reserve(edges.size());
    for (const auto& e : edges) {
        const Node* src = find(e.from);
        const Node* dst = find(e.to);
        if (!src || !dst) continue;
        if (e.fromPort < 0 || e.fromPort >= src->nOut) continue;
        if (e.toPort < 0 || e.toPort >= dst->nIn) continue;
        bool seen = false;
        for (const auto& k : kept) {
            if (k.from == e.from && k.fromPort == e.fromPort &&
                k.to == e.to && k.toPort == e.toPort) { seen = true; break; }
        }
        if (seen) continue;
        Edge candidate = e;
        if (candidate.from == candidate.to) {
            candidate.feedback = true;
        } else if (!candidate.feedback &&
                   reachesForward(kept, candidate.to, candidate.from)) {
            candidate.feedback = true;
        }
        kept.push_back(candidate);
    }
    edges.swap(kept);
}

std::vector<int> Graph::topologicalOrder() const {
    std::vector<int> result;
    std::map<int, int> inDegree;
    for (const auto& n : nodes) inDegree[n.id] = 0;
    for (const auto& e : edges) inDegree[e.to]++;

    std::queue<int> q;
    for (const auto& [id, deg] : inDegree)
        if (deg == 0) q.push(id);

    while (!q.empty()) {
        int u = q.front(); q.pop();
        result.push_back(u);
        for (const auto& e : edges) {
            if (e.from == u) {
                if (--inDegree[e.to] == 0) q.push(e.to);
            }
        }
    }
    return result;
}

bool Graph::hasCycle() const {
    return topologicalOrder().size() != nodes.size();
}

std::vector<int> Graph::evaluationOrder() const {
    std::vector<int> result;
    std::map<int, int> inDegree;
    for (const auto& n : nodes) inDegree[n.id] = 0;
    for (const auto& e : edges)
        if (!e.feedback) inDegree[e.to]++;

    std::queue<int> q;
    for (const auto& [id, degree] : inDegree)
        if (degree == 0) q.push(id);

    while (!q.empty()) {
        const int id = q.front();
        q.pop();
        result.push_back(id);
        for (const auto& e : edges) {
            if (e.feedback || e.from != id) continue;
            if (--inDegree[e.to] == 0) q.push(e.to);
        }
    }
    return result;
}

bool Graph::hasFeedback() const {
    for (const auto& e : edges)
        if (e.feedback) return true;
    return false;
}

Graph::OutputSnapshot Graph::snapshotOutputs() const {
    OutputSnapshot snapshot;
    for (const auto& n : nodes) snapshot[n.id] = n.outputs;
    return snapshot;
}

double Graph::outputDelta(const OutputSnapshot& previous) const {
    double maximum = 0.0;
    for (const auto& n : nodes) {
        auto it = previous.find(n.id);
        for (int i = 0; i < n.nOut && i < (int)n.outputs.size(); ++i) {
            const PortValue& current = n.outputs[i];
            const PortValue* old = (it != previous.end() && i < (int)it->second.size())
                ? &it->second[i] : nullptr;
            if (!old || old->hasValue != current.hasValue)
                return std::numeric_limits<double>::infinity();
            if (!current.hasValue) continue;
            if (current.kind != old->kind)
                return std::numeric_limits<double>::infinity();
            switch (current.kind) {
            case PortKind::Number: {
                const double delta = std::abs(current.number - old->number);
                if (delta > maximum) maximum = delta;
                break;
            }
            case PortKind::Bool:
                if (current.boolean != old->boolean)
                    return std::numeric_limits<double>::infinity();
                break;
            case PortKind::Text:
                if (current.text != old->text)
                    return std::numeric_limits<double>::infinity();
                break;
            case PortKind::Series:
            case PortKind::DataFrame:
            case PortKind::Model:
            case PortKind::Json:
                if (current.rich != old->rich)
                    return std::numeric_limits<double>::infinity();
                break;
            case PortKind::List:
            case PortKind::Matrix:
                if (current.rows != old->rows || current.cols != old->cols)
                    return std::numeric_limits<double>::infinity();
                if (!current.vec || !old->vec) {
                    if (current.vec != old->vec)
                        return std::numeric_limits<double>::infinity();
                } else if (*current.vec != *old->vec) {
                    return std::numeric_limits<double>::infinity();
                }
                break;
            }
        }
    }
    return maximum;
}

void Graph::collectInputs(Node& node, const OutputSnapshot* previous) {
    node.inputs.resize(node.nIn);
    for (int i = 0; i < node.nIn; ++i) {
        node.inputs[i] = PortValue{};
        std::vector<PortValue> values;
        for (const auto& e : edges) {
            if (e.to != node.id || e.toPort != i) continue;
            const std::vector<PortValue>* outputs = nullptr;
            if (e.feedback && previous) {
                auto it = previous->find(e.from);
                if (it != previous->end()) outputs = &it->second;
            } else {
                Node* src = find(e.from);
                if (src) outputs = &src->outputs;
            }
            if (!outputs || e.fromPort < 0 || e.fromPort >= (int)outputs->size())
                continue;
            PortValue value = (*outputs)[e.fromPort];
            value.delayed = e.feedback;
            if (!value.hasValue) {
                const Node* source = find(e.from);
                const PortType declared =
                    source && e.fromPort < int(source->outTypes.size())
                        ? source->outTypes[e.fromPort] : PortType{};
                if (declared.kind == PortTypeKind::DataFrame) {
                    value.kind = PortKind::DataFrame;
                    value.hasValue = true;
                    value.rich = QJsonObject{
                        {QStringLiteral("kind"), QStringLiteral("dataframe")},
                        {QStringLiteral("n"), 0},
                        {QStringLiteral("columns"), QJsonArray()}};
                }
            }
            // An upstream port without a value must not shadow a default.
            if (value.hasValue) values.push_back(value);
        }

        bool anyDelayed = false;
        for (const auto& value : values) anyDelayed = anyDelayed || value.delayed;
        if (values.size() == 1) {
            node.inputs[i] = values.front();
        } else if (values.size() > 1) {
            // Multiple sources on one input: numeric fan-in becomes a list.
            bool allNumbers = true;
            for (const auto& value : values)
                if (value.kind != PortKind::Number) { allNumbers = false; break; }
            if (allNumbers) {
                auto numbers = std::make_shared<std::vector<double>>();
                numbers->reserve(values.size());
                for (const auto& value : values) numbers->push_back(value.number);
                node.inputs[i].kind = PortKind::List;
                node.inputs[i].vec = std::move(numbers);
                node.inputs[i].rows = 0;
                node.inputs[i].cols = 0;
                node.inputs[i].hasValue = true;
                node.inputs[i].delayed = anyDelayed;
            } else {
                QString text = QStringLiteral("[");
                for (size_t k = 0; k < values.size(); ++k) {
                    if (k) text += QStringLiteral(", ");
                    text += portValueText(values[k]);
                }
                text += QLatin1Char(']');
                node.inputs[i].kind = PortKind::Text;
                node.inputs[i].text = text;
                node.inputs[i].hasValue = true;
                node.inputs[i].delayed = anyDelayed;
            }
        } else if (i < (int)node.inDefaults.size()) {
            node.inputs[i].number = node.inDefaults[i];
            node.inputs[i].kind = PortKind::Number;
            node.inputs[i].hasValue = true;
        }

        // A List-declared port always sees a list. Numeric values become a
        // numeric list; other values become a one-element list. Models need
        // reference lists, so they are left for validation to reject.
        const PortType declared = i < (int)node.inTypes.size()
            ? node.inTypes[i] : PortType{};
        const bool wantsList = declared.kind == PortTypeKind::List ||
            (i < (int)node.inListPorts.size() && node.inListPorts[i]);
        if (wantsList && node.inputs[i].hasValue &&
            node.inputs[i].kind != PortKind::List) {
            if (node.inputs[i].kind == PortKind::Number) {
                auto numbers = std::make_shared<std::vector<double>>();
                numbers->push_back(node.inputs[i].number);
                node.inputs[i].kind = PortKind::List;
                node.inputs[i].vec = std::move(numbers);
                node.inputs[i].rich = QJsonObject{};
                node.inputs[i].summary = QStringLiteral("list(1)");
            } else if (node.inputs[i].kind != PortKind::Model) {
                QJsonArray items;
                items.append(portValueEnvelope(node.inputs[i]));
                node.inputs[i].kind = PortKind::List;
                node.inputs[i].vec.reset();
                node.inputs[i].rich = QJsonObject{{"kind", "list"}, {"items", items}};
                node.inputs[i].summary = QStringLiteral("list(1)");
            }
        }
    }
    node.outputs.resize(node.nOut);
}

bool Graph::validateInputTypes(Node& node, QString* error) const {
    if (!node.typeError.empty()) {
        if (error) *error = QString::fromStdString(node.typeError);
        return false;
    }
    for (int i = 0; i < node.nIn; ++i) {
        const PortType declared = i < (int)node.inTypes.size()
            ? node.inTypes[i] : PortType{};
        if (declared.kind == PortTypeKind::Any) continue;
        const PortValue value = i < (int)node.inputs.size()
            ? node.inputs[i] : PortValue{};
        QString where = QStringLiteral("input %1").arg(i + 1);
        if (i < (int)node.inLabels.size() && !node.inLabels[i].empty())
            where += QStringLiteral(" (%1)").arg(QString::fromStdString(node.inLabels[i]));
        if (!value.hasValue) {
            if (error)
                *error = QStringLiteral("%1 expects %2, but has no value")
                             .arg(where, portTypeName(declared));
            return false;
        }
        const PortType actual = portTypeOfValue(value);
        if (!portTypesCompatible(actual, declared)) {
            if (error)
                *error = QStringLiteral("%1 expects %2, got %3")
                             .arg(where, portTypeName(declared), portTypeName(actual));
            return false;
        }
    }
    return true;
}

bool Graph::validateOutputTypes(const Node& node, QString* error) const {
    for (int i = 0; i < node.nOut; ++i) {
        // The selection port is populated by the canvas after the node runs.
        if (i < int(node.outLabels.size()) &&
            node.outLabels[i] == "selection")
            continue;
        const PortType declared = i < (int)node.outTypes.size()
            ? node.outTypes[i] : PortType{};
        if (declared.kind == PortTypeKind::Any) continue;
        const PortValue value = i < (int)node.outputs.size()
            ? node.outputs[i] : PortValue{};
        QString where = QStringLiteral("output %1").arg(i + 1);
        if (i < (int)node.outLabels.size() && !node.outLabels[i].empty())
            where += QStringLiteral(" (%1)").arg(QString::fromStdString(node.outLabels[i]));
        if (!value.hasValue) {
            if (error)
                *error = QStringLiteral("%1 is declared %2, but produced no value")
                             .arg(where, portTypeName(declared));
            return false;
        }
        const PortType actual = portTypeOfValue(value);
        if (!portTypesCompatible(actual, declared)) {
            if (error)
                *error = QStringLiteral("%1 is declared %2, but produced %3")
                             .arg(where, portTypeName(declared), portTypeName(actual));
            return false;
        }
    }
    return true;
}

void Graph::step() {
    step(StepOptions{});
}

void Graph::step(const StepOptions& opt) {
    for (auto& n : nodes) {
        n.inputs.resize(n.nIn);
        n.outputs.resize(n.nOut);
    }
    const auto order = evaluationOrder();
    if (order.size() != nodes.size()) return;   // cycle without feedback

    if (!hasFeedback()) {
        for (int id : order) {
            if (Node* node = find(id)) {
                collectInputs(*node);
                if (node->execute) node->execute(*node);
            }
        }
        return;
    }

    // Unit-delay feedback: each iteration reads the previous outputs, so the
    // forward order inside an iteration is well defined.
    for (int iteration = 0; iteration < opt.maxIterations; ++iteration) {
        const OutputSnapshot previous = snapshotOutputs();
        for (int id : order) {
            if (Node* node = find(id)) {
                collectInputs(*node, &previous);
                if (node->execute) node->execute(*node);
            }
        }
        if (outputDelta(previous) < opt.tolerance) break;
    }
}

QJsonObject Graph::toJson() const {
    QJsonObject obj;
    QJsonArray nodesArr;
    for (const auto& n : nodes) {
        QJsonObject no;
        no["id"] = n.id;
        no["x"] = n.x;
        no["y"] = n.y;
        no["type"] = (int)n.type;
        no["title"] = QString::fromStdString(n.title);
        no["pluginType"] = QString::fromStdString(n.pluginType);
        no["nIn"] = n.nIn;
        no["nOut"] = n.nOut;
        no["script"] = QString::fromStdString(n.script);
        if (!n.style.isEmpty()) no["style"] = n.style;
        // Save labels and defaults
        QJsonArray inLabelsArr;
        for (const auto& l : n.inLabels) inLabelsArr.append(QString::fromStdString(l));
        no["inLabels"] = inLabelsArr;
        QJsonArray outLabelsArr;
        for (const auto& l : n.outLabels) outLabelsArr.append(QString::fromStdString(l));
        no["outLabels"] = outLabelsArr;
        QJsonArray inDefaultsArr;
        for (double d : n.inDefaults) inDefaultsArr.append(d);
        no["inDefaults"] = inDefaultsArr;
        QJsonArray inTypesArr;
        for (const auto& type : n.inTypes) inTypesArr.append(portTypeName(type));
        no["inTypes"] = inTypesArr;
        QJsonArray outTypesArr;
        for (const auto& type : n.outTypes) outTypesArr.append(portTypeName(type));
        no["outTypes"] = outTypesArr;
        nodesArr.append(no);
    }
    obj["nodes"] = nodesArr;

    QJsonArray edgesArr;
    for (const auto& e : edges) {
        QJsonObject eo;
        eo["from"] = e.from;
        eo["fromPort"] = e.fromPort;
        eo["to"] = e.to;
        eo["toPort"] = e.toPort;
        eo["feedback"] = e.feedback;
        edgesArr.append(eo);
    }
    obj["edges"] = edgesArr;
    obj["nextId"] = nextId;
    obj["maxIterations"] = maxIterations;
    obj["tolerance"] = tolerance;
    if (runOnOpen) obj["runOnOpen"] = true;
    if (!style.isEmpty()) obj["style"] = style;
    return obj;
}

bool Graph::fromJson(const QJsonObject& obj) {
    clear();
    if (!obj.contains("nodes") || !obj.contains("edges")) return false;
    QJsonArray nodesArr = obj["nodes"].toArray();
    for (const auto& nv : nodesArr) {
        QJsonObject no = nv.toObject();
        Node n;
        n.id = no["id"].toInt();
        n.x = (float)no["x"].toDouble();
        n.y = (float)no["y"].toDouble();
        n.type = (NodeType)no["type"].toInt();
        n.title = no["title"].toString().toStdString();
        n.pluginType = no["pluginType"].toString().toStdString();
        n.nIn = std::clamp(no["nIn"].toInt(1), 0, kMaxPorts);
        n.nOut = std::clamp(no["nOut"].toInt(1), 0, kMaxPorts);
        n.inputs.resize(n.nIn);
        n.outputs.resize(n.nOut);
        n.script = no["script"].toString().toStdString();
        n.style = no["style"].toObject();
        // Restore labels and defaults
        QJsonArray inLabelsArr = no["inLabels"].toArray();
        for (const auto& v : inLabelsArr) n.inLabels.push_back(v.toString().toStdString());
        n.inLabels.resize(n.nIn);
        QJsonArray outLabelsArr = no["outLabels"].toArray();
        for (const auto& v : outLabelsArr) n.outLabels.push_back(v.toString().toStdString());
        n.outLabels.resize(n.nOut);
        QJsonArray inDefaultsArr = no["inDefaults"].toArray();
        for (const auto& v : inDefaultsArr) n.inDefaults.push_back(v.toDouble());
        n.inDefaults.resize(n.nIn, 0.0);
        nodes.push_back(std::move(n));
    }
    QJsonArray edgesArr = obj["edges"].toArray();
    for (const auto& ev : edgesArr) {
        QJsonObject eo = ev.toObject();
        Edge e;
        e.from = eo["from"].toInt();
        e.fromPort = eo["fromPort"].toInt();
        e.to = eo["to"].toInt();
        e.toPort = eo["toPort"].toInt();
        e.feedback = eo["feedback"].toBool(false);
        edges.push_back(e);
    }
    nextId = obj["nextId"].toInt(nodes.size());
    maxIterations = std::clamp(obj["maxIterations"].toInt(64), 1, 1000000);
    const double toleranceValue = obj["tolerance"].toDouble(1e-6);
    tolerance = toleranceValue > 0.0 ? toleranceValue : 1e-6;
    runOnOpen = obj["runOnOpen"].toBool(false);
    const QJsonObject loadedStyle = obj["style"].toObject();
    style = QJsonObject{};
    const QJsonObject nodeDefaults = loadedStyle.value(QStringLiteral("node")).toObject();
    if (!nodeDefaults.isEmpty()) style[QStringLiteral("node")] = nodeDefaults;
    // Setup script nodes and the pass-through callback used by dedicated
    // nodes. A project loaded headless must behave like one built in the
    // canvas, where addNode() installs that callback.
    for (auto& n : nodes) {
        if (n.type == NodeType::Script) {
            setupHayScriptNode(n);
        } else if (n.type == NodeType::Dedicated) {
            n.execute = [](Node& node) {
                if (node.nIn > 0 && node.nOut > 0 &&
                    !node.inputs.empty() && !node.outputs.empty()) {
                    node.outputs[0] = node.inputs[0];
                }
            };
        }
    }
    pruneInvalidEdges();
    return true;
}

bool Graph::saveToFile(const QString& path) const {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    QJsonDocument doc(toJson());
    file.write(doc.toJson(QJsonDocument::Indented));
    file.close();
    macroBaseDir = QFileInfo(path).absolutePath();
    return true;
}

bool Graph::loadFromFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();
    if (doc.isNull() || !doc.isObject()) return false;
    macroBaseDir = QFileInfo(path).absolutePath();
    return fromJson(doc.object());
}

static PortTypeKind kindFromPortKind(PortKind kind) {
    switch (kind) {
    case PortKind::Number: return PortTypeKind::Number;
    case PortKind::Bool: return PortTypeKind::Bool;
    case PortKind::Text: return PortTypeKind::Text;
    case PortKind::List: return PortTypeKind::List;
    case PortKind::Matrix: return PortTypeKind::Matrix;
    case PortKind::DataFrame: return PortTypeKind::DataFrame;
    case PortKind::Series: return PortTypeKind::Series;
    case PortKind::Model: return PortTypeKind::Model;
    case PortKind::Json: return PortTypeKind::Json;
    }
    return PortTypeKind::Any;
}

QString portTypeName(const PortType& type) {
    auto name = [](PortTypeKind kind) -> QString {
        switch (kind) {
        case PortTypeKind::Any: return QStringLiteral("Any");
        case PortTypeKind::Number: return QStringLiteral("Number");
        case PortTypeKind::Bool: return QStringLiteral("Bool");
        case PortTypeKind::Text: return QStringLiteral("Text");
        case PortTypeKind::List: return QStringLiteral("List");
        case PortTypeKind::Matrix: return QStringLiteral("Matrix");
        case PortTypeKind::DataFrame: return QStringLiteral("DataFrame");
        case PortTypeKind::Series: return QStringLiteral("Series");
        case PortTypeKind::Model: return QStringLiteral("Model");
        case PortTypeKind::Json: return QStringLiteral("Json");
        }
        return QStringLiteral("Any");
    };
    if (type.kind != PortTypeKind::List) return name(type.kind);
    if (type.elementMixed) return QStringLiteral("List<mixed>");
    if (type.element == PortTypeKind::Any) return QStringLiteral("List");
    return QStringLiteral("List<%1>").arg(name(type.element));
}

static bool parseSimplePortKind(const QString& text, PortTypeKind* kind) {
    const QString lower = text.trimmed().toLower();
    if (lower.isEmpty() || lower == "any") *kind = PortTypeKind::Any;
    else if (lower == "number" || lower == "int" || lower == "float") *kind = PortTypeKind::Number;
    else if (lower == "bool" || lower == "boolean") *kind = PortTypeKind::Bool;
    else if (lower == "text" || lower == "string") *kind = PortTypeKind::Text;
    else if (lower == "list") *kind = PortTypeKind::List;
    else if (lower == "matrix") *kind = PortTypeKind::Matrix;
    else if (lower == "dataframe" || lower == "frame") *kind = PortTypeKind::DataFrame;
    else if (lower == "series") *kind = PortTypeKind::Series;
    else if (lower == "model") *kind = PortTypeKind::Model;
    else if (lower == "json" || lower == "dict") *kind = PortTypeKind::Json;
    else return false;
    return true;
}

bool parsePortType(const QString& text, PortType* out, QString* error) {
    if (!out) return false;
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        *out = PortType{};
        return true;
    }
    const QString lower = trimmed.toLower();
    if (lower.startsWith(QStringLiteral("list<")) && lower.endsWith('>')) {
        const QString inner = trimmed.mid(5, trimmed.size() - 6).trimmed();
        if (inner.toLower().startsWith(QStringLiteral("list<"))) {
            if (error) *error = QStringLiteral("nested lists are not supported");
            return false;
        }
        PortTypeKind element = PortTypeKind::Any;
        if (!parseSimplePortKind(inner, &element)) {
            if (error) *error = QStringLiteral("unknown list element type '%1'").arg(inner);
            return false;
        }
        out->kind = PortTypeKind::List;
        out->element = element;
        out->elementMixed = false;
        return true;
    }
    PortTypeKind kind = PortTypeKind::Any;
    if (!parseSimplePortKind(trimmed, &kind)) {
        if (error) *error = QStringLiteral("unknown port type '%1'").arg(trimmed);
        return false;
    }
    out->kind = kind;
    out->element = PortTypeKind::Any;
    out->elementMixed = false;
    return true;
}

bool portTypesCompatible(const PortType& source, const PortType& target) {
    if (source.kind == PortTypeKind::Any || target.kind == PortTypeKind::Any)
        return true;
    if (source.kind != target.kind) return false;
    if (source.kind != PortTypeKind::List) return true;
    if (target.element == PortTypeKind::Any) return true;
    if (source.elementMixed) return false;
    if (source.element == PortTypeKind::Any) return true;
    return source.element == target.element;
}

QJsonObject portValueEnvelope(const PortValue& value) {
    if (!value.hasValue) return QJsonObject{{"kind", "nil"}};
    switch (value.kind) {
    case PortKind::Number:
        return QJsonObject{{"kind", "number"}, {"value", value.number}};
    case PortKind::Bool:
        return QJsonObject{{"kind", "bool"}, {"value", value.boolean}};
    case PortKind::Text:
        return QJsonObject{{"kind", "text"}, {"value", value.text}};
    case PortKind::List: {
        QJsonArray items;
        if (value.vec)
            for (double number : *value.vec)
                items.append(QJsonObject{{"kind", "number"}, {"value", number}});
        return QJsonObject{{"kind", "list"}, {"items", items}};
    }
    case PortKind::Series:
    case PortKind::DataFrame:
    case PortKind::Model:
    case PortKind::Json:
        return value.rich.isEmpty()
            ? QJsonObject{{"kind", "text"}, {"value", value.summary}}
            : value.rich;
    case PortKind::Matrix: {
        QJsonArray items;
        if (value.vec)
            for (double number : *value.vec)
                items.append(QJsonObject{{"kind", "number"}, {"value", number}});
        return QJsonObject{{"kind", "list"}, {"items", items}};
    }
    }
    return QJsonObject{{"kind", "nil"}};
}

static PortType portTypeOfValue(const PortValue& value) {
    PortType type;
    type.kind = kindFromPortKind(value.kind);
    if (type.kind != PortTypeKind::List) return type;
    if (value.vec) {
        type.element = PortTypeKind::Number;
        return type;
    }
    const QJsonArray items = value.rich.value(QStringLiteral("items")).toArray();
    std::set<int> kinds;
    for (const auto& entry : items) {
        const QString kind = entry.toObject().value(QStringLiteral("kind")).toString();
        PortTypeKind element = PortTypeKind::Any;
        if (kind == "number" || kind == "int") element = PortTypeKind::Number;
        else if (kind == "bool") element = PortTypeKind::Bool;
        else if (kind == "text") element = PortTypeKind::Text;
        else if (kind == "list") element = PortTypeKind::List;
        else if (kind == "matrix") element = PortTypeKind::Matrix;
        else if (kind == "dataframe") element = PortTypeKind::DataFrame;
        else if (kind == "series") element = PortTypeKind::Series;
        else if (kind == "model") element = PortTypeKind::Model;
        else if (kind == "dict" || kind == "plot" || kind == "geometry" || kind == "opaque")
            element = PortTypeKind::Json;
        kinds.insert((int)element);
    }
    if (kinds.size() == 1) type.element = (PortTypeKind)*kinds.begin();
    else if (kinds.size() > 1) { type.element = PortTypeKind::Any; type.elementMixed = true; }
    return type;
}

void Graph::setupHayScriptNode(Node& node) {
    int maxIn = 0, maxOut = 0;
    node.typeError.clear();
    std::string macroError;
    const std::string source =
        expandUserMacros(node.script, macroBaseDir, &macroError);
    if (!macroError.empty())
        node.typeError = QStringLiteral("macro: %1").arg(QString::fromStdString(macroError)).toStdString();

    auto trimmed = [](std::string value) {
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
            value.erase(value.begin());
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t' ||
                                  value.back() == '\r'))
            value.pop_back();
        return value;
    };
    auto splitArgs = [&trimmed](const std::string& text) {
        std::vector<std::string> parts;
        std::string current;
        int depth = 0;
        for (char c : text) {
            if (c == '<') ++depth;
            else if (c == '>') depth = std::max(0, depth - 1);
            if (c == ',' && depth == 0) {
                parts.push_back(trimmed(current));
                current.clear();
            } else {
                current.push_back(c);
            }
        }
        parts.push_back(trimmed(current));
        return parts;
    };
    auto isNumber = [](const std::string& text) {
        if (text.empty()) return false;
        bool ok = false;
        QString::fromStdString(text).toDouble(&ok);
        return ok;
    };
    auto toIndex = [](const std::string& text) {
        try { return std::stoi(text); } catch (...) { return 0; }
    };
    auto toNumber = [](const std::string& text) {
        try { return std::stod(text); } catch (...) { return 0.0; }
    };
    auto setError = [&node](const QString& message) {
        if (node.typeError.empty()) node.typeError = message.toStdString();
    };

    std::vector<PortType> inTypes;
    std::vector<PortType> outTypes;
    std::vector<bool> inList;

    // @IN and @INLIST: [label,]cardinal[,default][,type]
    for (const char* tag : {"@INLIST[", "@IN["}) {
        const bool alwaysList = std::string(tag) == "@INLIST[";
        size_t pos = 0;
        while ((pos = source.find(tag, pos)) != std::string::npos) {
            pos += strlen(tag);
            const size_t end = source.find(']', pos);
            if (end == std::string::npos) break;
            const std::string content = source.substr(pos, end - pos);
            const std::vector<std::string> parts = splitArgs(content);
            std::string label;
            int idx = 0;
            size_t part = 0;
            double defaultValue = 0.0;
            bool hasDefault = false;
            bool hasType = false;
            PortType type;

            if (parts.size() >= 2 && !isNumber(parts[0])) {
                label = parts[0];
                idx = toIndex(parts[1]);
                part = 2;
            } else if (!parts.empty()) {
                idx = toIndex(parts[0]);
                part = 1;
            }

            if (alwaysList) {
                hasType = true;
                type.kind = PortTypeKind::List;
                // Inline uses do not erase a previously declared element type.
                if (idx >= 1 && (int)inTypes.size() >= idx &&
                    inTypes[idx - 1].kind == PortTypeKind::List)
                    type.element = inTypes[idx - 1].element;
                if (part < parts.size()) {
                    PortType element;
                    QString error;
                    if (!parsePortType(QString::fromStdString(parts[part]), &element, &error))
                        setError(QStringLiteral("%1 (port %2)").arg(error).arg(idx));
                    else if (element.kind == PortTypeKind::List)
                        setError(QStringLiteral("@INLIST does not support nested lists (port %1)")
                                     .arg(idx));
                    else
                        type.element = element.kind;
                    ++part;
                }
            } else {
                if (part < parts.size() && isNumber(parts[part])) {
                    defaultValue = toNumber(parts[part]);
                    hasDefault = true;
                    ++part;
                }
                if (part < parts.size()) {
                    PortType parsed;
                    QString error;
                    if (!parsePortType(QString::fromStdString(parts[part]), &parsed, &error))
                        setError(QStringLiteral("%1 (port %2)").arg(error).arg(idx));
                    else {
                        type = parsed;
                        hasType = true;
                    }
                    ++part;
                }
            }
            if (part < parts.size())
                setError(QStringLiteral("too many arguments in %1 (port %2)")
                             .arg(QString::fromLatin1(tag), QString::number(idx)));

            if (idx > kMaxPorts) idx = kMaxPorts;
            if (idx > maxIn) maxIn = idx;
            if (idx >= 1) {
                if ((int)node.inLabels.size() < idx) node.inLabels.resize(idx);
                if ((int)node.inDefaults.size() < idx) node.inDefaults.resize(idx, 0.0);
                if ((int)inTypes.size() < idx) inTypes.resize(idx);
                if ((int)inList.size() < idx) inList.resize(idx, false);
                if (!label.empty()) node.inLabels[idx - 1] = label;
                if (hasDefault) node.inDefaults[idx - 1] = defaultValue;
                if (hasType) inTypes[idx - 1] = type;
                if (alwaysList) inList[idx - 1] = true;
            }
            pos = end + 1;
        }
    }

    // @OUT and @OU: [label,]cardinal[,type]
    for (const char* tag : {"@OUT[", "@OU["}) {
        size_t pos = 0;
        while ((pos = source.find(tag, pos)) != std::string::npos) {
            pos += strlen(tag);
            const size_t end = source.find(']', pos);
            if (end == std::string::npos) break;
            const std::string content = source.substr(pos, end - pos);
            const std::vector<std::string> parts = splitArgs(content);
            std::string label;
            int idx = 0;
            size_t part = 0;
            bool hasType = false;
            PortType type;

            if (parts.size() >= 2 && !isNumber(parts[0])) {
                label = parts[0];
                idx = toIndex(parts[1]);
                part = 2;
            } else if (!parts.empty()) {
                idx = toIndex(parts[0]);
                part = 1;
            }
            if (part < parts.size()) {
                QString error;
                if (!parsePortType(QString::fromStdString(parts[part]), &type, &error))
                    setError(QStringLiteral("%1 (output %2)").arg(error).arg(idx));
                else
                    hasType = true;
                ++part;
            }
            if (part < parts.size())
                setError(QStringLiteral("too many arguments in %1 (output %2)")
                             .arg(QString::fromLatin1(tag), QString::number(idx)));

            if (idx > kMaxPorts) idx = kMaxPorts;
            if (idx > maxOut) maxOut = idx;
            if (idx >= 1) {
                if ((int)node.outLabels.size() < idx) node.outLabels.resize(idx);
                if ((int)outTypes.size() < idx) outTypes.resize(idx);
                if (!label.empty()) node.outLabels[idx - 1] = label;
                if (hasType) outTypes[idx - 1] = type;
            }
            pos = end + 1;
        }
    }

    // Ports are declared by directives, but the synthetic "selection" port
    // is declared by the project/canvas rather than the script and must
    // survive a reload or a script edit.
    int preservedSelection = -1;
    for (int i = 0; i < int(node.outLabels.size()); ++i)
        if (node.outLabels[i] == "selection") preservedSelection = i;
    if (preservedSelection >= 0)
        maxOut = std::max(maxOut, preservedSelection + 1);
    node.nIn = std::max(0, std::min(maxIn, kMaxPorts));
    node.nOut = std::max(0, std::min(maxOut, kMaxPorts));
    node.inLabels.resize(node.nIn);
    node.outLabels.resize(node.nOut);
    node.inDefaults.resize(node.nIn, 0.0);
    node.inTypes = inTypes;
    node.inTypes.resize(node.nIn);
    node.outTypes = outTypes;
    node.outTypes.resize(node.nOut);
    if (preservedSelection >= 0 && preservedSelection < node.nOut)
        node.outTypes[preservedSelection] = PortType{PortTypeKind::DataFrame};
    node.inListPorts = inList;
    node.inListPorts.resize(node.nIn, false);
    node.inputs.resize(node.nIn);
    node.outputs.resize(node.nOut);

    // @INIT[outIndex, value] seeds feedback/initial outputs.
    node.initialOutputs.assign(node.nOut, PortValue{});
    DirectiveCall call;
    size_t from = 0;
    while (scanDirective(source, "@INIT", from, call)) {
        if (call.hasArgs && call.args.size() >= 2) {
            try {
                const int idx = std::stoi(call.args[0]);
                const double value = std::stod(call.args[1]);
                if (idx >= 1 && idx <= node.nOut) {
                    node.initialOutputs[idx - 1].number = value;
                    node.initialOutputs[idx - 1].kind = PortKind::Number;
                    node.initialOutputs[idx - 1].hasValue = true;
                }
            } catch (...) {}
        }
        from = call.end;
    }

    // @TRACE / @TRACE(in1, out2, ...)
    node.traceAll = false;
    node.traceTokens.clear();
    from = 0;
    while (scanDirective(source, "@TRACE", from, call)) {
        if (!call.hasArgs || call.args.empty()) {
            node.traceAll = true;
        } else {
            for (std::string token : call.args) {
                token = unquoteCopy(token);
                if (!token.empty()) node.traceTokens.push_back(token);
            }
        }
        from = call.end;
    }

    // @SEED(n)
    node.hasSeed = false;
    node.seed = 0;
    from = 0;
    while (scanDirective(source, "@SEED", from, call)) {
        if (call.hasArgs && !call.args.empty()) {
            try {
                node.seed = std::stoi(call.args[0]);
                node.hasSeed = true;
            } catch (...) {}
        }
        from = call.end;
    }

    parseGraphSpecs(node, source);
    parseExportSpecs(node, source, extractGraphConstants(source));

    // Scripts are executed asynchronously by the canvas, never inside step().
    node.execute = nullptr;
}

namespace {

std::string traceReplacementText(const Node& node, const DirectiveCall& call) {
    std::string replacement;
    for (const auto& arg : call.args) {
        if (traceTokenIsPort(node, unquoteCopy(arg))) continue;
        if (!replacement.empty()) replacement += "\n";
        replacement += "print((" + arg + "))";
    }
    return replacement;
}

std::string buildScriptProgram(const Graph& graph, const Node& node,
                               std::vector<int>* lineMapOut) {
    const bool tracking = lineMapOut != nullptr;
    if (tracking) lineMapOut->clear();
    std::vector<int> lineMap;
    std::string processed = tracking
        ? expandUserMacros(node.script, graph.macroBaseDir, nullptr, &lineMap)
        : expandUserMacros(node.script, graph.macroBaseDir, nullptr);
    if (tracking && lineMap.empty()) lineMap.push_back(1);

    auto countBreaks = [](const std::string& text, size_t begin, size_t end) {
        int breaks = 0;
        const size_t limit = std::min(end, text.size());
        for (size_t i = begin; i < limit; ++i)
            if (text[i] == '\n') ++breaks;
        return breaks;
    };
    auto replaceRange = [&](size_t begin, size_t end, const std::string& replacement) {
        if (tracking) {
            const int oldBreaks = countBreaks(processed, begin, end);
            const int newBreaks = countBreaks(replacement, 0, replacement.size());
            size_t startLine = 0;
            for (size_t i = 0; i < begin && i < processed.size(); ++i)
                if (processed[i] == '\n') ++startLine;
            if (lineMap.empty()) lineMap.push_back(1);
            if (startLine >= lineMap.size()) startLine = lineMap.size() - 1;
            const int origin = lineMap[startLine];
            const int delta = newBreaks - oldBreaks;
            if (delta > 0) {
                lineMap.insert(lineMap.begin() + (std::ptrdiff_t)startLine + 1,
                               (size_t)delta, origin);
            } else if (delta < 0 && lineMap.size() > startLine + 1) {
                const size_t remove = std::min(
                    (size_t)(-delta), lineMap.size() - (startLine + 1));
                lineMap.erase(lineMap.begin() + (std::ptrdiff_t)startLine + 1,
                              lineMap.begin() + (std::ptrdiff_t)startLine + 1 +
                                  (std::ptrdiff_t)remove);
            }
        }
        processed.replace(begin, end - begin, replacement);
    };

    processed = stripMetadataDirectives(std::move(processed));

    auto stripNamedDirectives = [&](const char* name) {
        DirectiveCall call;
        size_t from = 0;
        while (scanDirective(processed, name, from, call)) {
            const int breaks = countBreaks(processed, call.begin, call.end);
            replaceRange(call.begin, call.end, std::string((size_t)breaks, '\n'));
            from = call.begin + (size_t)breaks;
        }
    };
    stripNamedDirectives("@INIT");
    {
        DirectiveCall call;
        size_t from = 0;
        while (scanDirective(processed, "@TRACE", from, call)) {
            const std::string replacement = traceReplacementText(node, call);
            replaceRange(call.begin, call.end, replacement);
            from = call.begin + replacement.size();
        }
    }
    stripNamedDirectives("@TRACE");
    stripNamedDirectives("@SEED");

    // @INLIST[label,index[,default]] -> always a Hay list.
    size_t pos = 0;
    while ((pos = processed.find("@INLIST[", pos)) != std::string::npos) {
        size_t end = processed.find(']', pos);
        if (end == std::string::npos) break;
        std::string content = processed.substr(pos + 8, end - pos - 8);
        size_t comma = content.find(',');
        int idx = 0;
        if (comma != std::string::npos) {
            try { idx = std::stoi(content.substr(comma + 1)); } catch (...) { idx = 0; }
        } else {
            try { idx = std::stoi(content); } catch (...) { idx = 0; }
        }
        PortValue value;
        if (idx >= 1 && idx <= node.nIn && idx <= (int)node.inputs.size())
            value = node.inputs[idx - 1];
        std::string replacement = valueToHay(value);
        if (replacement.empty() || replacement.front() != '[')
            replacement = "[" + replacement + "]";
        replaceRange(pos, end + 1, replacement);
        pos += replacement.size();
    }

    // @IN[label,index[,default]] -> current input value (list for fan-in).
    pos = 0;
    while ((pos = processed.find("@IN[", pos)) != std::string::npos) {
        size_t end = processed.find(']', pos);
        if (end == std::string::npos) break;
        std::string content = processed.substr(pos + 4, end - pos - 4);
        size_t comma = content.find(',');
        int idx = 0;
        if (comma != std::string::npos) {
            try { idx = std::stoi(content.substr(comma + 1)); } catch (...) { idx = 0; }
        } else {
            try { idx = std::stoi(content); } catch (...) { idx = 0; }
        }
        PortValue value;
        if (idx >= 1 && idx <= node.nIn && idx <= (int)node.inputs.size())
            value = node.inputs[idx - 1];
        const std::string replacement = valueToHay(value);
        replaceRange(pos, end + 1, replacement);
        pos += replacement.size();
    }

    // Runtime graph macros become ordinary prints consumed by the canvas.
    auto rewriteMacro = [&](const char* name, auto makeReplacement) {
        size_t from = 0;
        DirectiveCall call;
        while (scanDirective(processed, name, from, call)) {
            const std::string replacement = makeReplacement(call.args);
            replaceRange(call.begin, call.end, replacement);
            from = call.begin + replacement.size();
        }
    };

    rewriteMacro("@STOP", [](const std::vector<std::string>& args) {
        const std::string condition = args.empty() ? std::string("1") : args[0];
        std::string out = "print(\"ECONO_STOP\", (" + condition + ")";
        if (args.size() > 1) out += ", " + quoteHay(unquoteCopy(args[1]));
        return out + ")";
    });
    rewriteMacro("@PAUSE", [](const std::vector<std::string>& args) {
        const std::string condition = args.empty() ? std::string("1") : args[0];
        return std::string("print(\"ECONO_PAUSE\", (") + condition + "))";
    });
    rewriteMacro("@ASSERT", [](const std::vector<std::string>& args) {
        const std::string condition = args.empty() ? std::string("0") : args[0];
        const std::string message = args.size() > 1
            ? unquoteCopy(args[1]) : std::string("assertion failed");
        return std::string("print(\"ECONO_ASSERT\", (") + condition +
               "), " + quoteHay(message) + ")";
    });
    rewriteMacro("@SHOW", [](const std::vector<std::string>& args) {
        const std::string expression = args.empty() ? std::string("nil") : args[0];
        return std::string("print(\"ECONO_SHOW_BEGIN\")\nprint((") +
               expression + "))\nprint(\"ECONO_SHOW_END\")";
    });
    rewriteMacro("@LOG", [](const std::vector<std::string>& args) {
        const std::string label = args.empty() ? std::string("log")
                                               : unquoteCopy(args[0]);
        const std::string value = args.size() > 1 ? args[1] : std::string("0");
        return std::string("print(\"ECONO_LOG\", ") + quoteHay(label) +
               ", (" + value + "))";
    });

    if (node.hasSeed) {
        if (tracking) lineMap.insert(lineMap.begin(), 0);
        processed = "set_seed(" + std::to_string(node.seed) + ")\n" + processed;
    }

    // @OUT[label,index] = expr -> print("OUT_index", expr)
    for (const char* tag : {"@OUT[", "@OU["}) {
        pos = 0;
        while ((pos = processed.find(tag, pos)) != std::string::npos) {
            size_t bracketEnd = processed.find(']', pos);
            if (bracketEnd == std::string::npos) break;
            std::string content = processed.substr(pos + strlen(tag), bracketEnd - pos - strlen(tag));
            size_t comma = content.find(',');
            int idx = 0;
            if (comma != std::string::npos) {
                try { idx = std::stoi(content.substr(comma + 1)); } catch (...) { idx = 0; }
            } else {
                try { idx = std::stoi(content); } catch (...) { idx = 0; }
            }
            // The assignment must be on the same line as the directive.
            size_t lineEnd = processed.find('\n', bracketEnd);
            if (lineEnd == std::string::npos) lineEnd = processed.size();
            size_t eqPos = processed.find('=', bracketEnd);
            if (eqPos == std::string::npos || eqPos > lineEnd) {
                // A directive without assignment only declares the port.
                replaceRange(pos, bracketEnd + 1, std::string());
                continue;
            }
            std::string expr = processed.substr(eqPos + 1, lineEnd - eqPos - 1);
            while (!expr.empty() && (expr.front() == ' ' || expr.front() == '\t')) expr.erase(expr.begin());
            while (!expr.empty() && (expr.back() == ' ' || expr.back() == '\t' || expr.back() == '\r')) expr.pop_back();
            if (expr.empty()) { pos = lineEnd; continue; }
            std::string replacement = "print(\"OUT_" + std::to_string(idx) + "\", " + expr + ")";
            replaceRange(pos, lineEnd, replacement);
            pos += replacement.size();
        }
    }
    if (tracking) *lineMapOut = std::move(lineMap);
    return processed;
}

} // namespace

std::string Graph::scriptProgram(const Node& node) const {
    return buildScriptProgram(*this, node, nullptr);
}

std::string Graph::scriptProgramForDebug(const Node& node,
                                         std::vector<int>* sourceLines) const {
    return buildScriptProgram(*this, node, sourceLines);
}

void Graph::parseScriptEvents(const QString& stdoutText, ScriptEvents* events) const {
    if (!events) return;
    const QStringList lines = stdoutText.split('\n');
    QStringList consoleLines;
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        if (!trimmed.startsWith(QLatin1String("ECONO_"))) {
            consoleLines << line;
            continue;
        }
        const QStringList parts = trimmed.split(' ', Qt::SkipEmptyParts);
        auto truthy = [](const QString& token, bool& recognized) {
            const QString lowered = token.toLower();
            if (lowered == QLatin1String("true")) { recognized = true; return true; }
            if (lowered == QLatin1String("false")) { recognized = true; return false; }
            bool numeric = false;
            const double value = token.toDouble(&numeric);
            if (numeric) { recognized = true; return std::abs(value) > 1e-12; }
            recognized = false;
            return false;
        };
        auto cleanMessage = [](QString text) {
            if (text.startsWith('"') && text.endsWith('"') && text.size() >= 2)
                text = text.mid(1, text.size() - 2);
            return text;
        };
        if (parts[0] == QStringLiteral("ECONO_STOP")) {
            bool recognized = false;
            const bool fire = parts.size() > 1 ? truthy(parts[1], recognized) : true;
            if (fire) {
                events->stopRequested = true;
                events->stopReason = cleanMessage(parts.mid(2).join(' '));
            }
        } else if (parts[0] == QStringLiteral("ECONO_PAUSE")) {
            bool recognized = false;
            if (parts.size() > 1 ? truthy(parts[1], recognized) : true)
                events->pauseRequested = true;
        } else if (parts[0] == QStringLiteral("ECONO_ASSERT")) {
            bool recognized = false;
            const bool passed = parts.size() > 1 ? truthy(parts[1], recognized) : false;
            if (!passed) {
                events->assertFailed = true;
                events->assertMessage = cleanMessage(parts.mid(2).join(' '));
            }
        } else if (parts[0] == QStringLiteral("ECONO_LOG") && parts.size() >= 2) {
            QString label = parts[1];
            if (label.startsWith('"') && label.endsWith('"') && label.size() >= 2)
                label = label.mid(1, label.size() - 2);
            QString value = parts.mid(2).join(' ');
            if (value.startsWith('"') && value.endsWith('"') && value.size() >= 2)
                value = value.mid(1, value.size() - 2);
            events->logs.emplace_back(label, value);
        }
        // Every other ECONO_* line is a control marker, not console text.
    }
    events->console = consoleLines.join('\n');
}

std::string Graph::scriptProgramBound(const Node& node,
                                      const std::string& inputPrefix,
                                      const std::string& inputListPrefix,
                                      const std::string& outputPrefix,
                                      BoundMacroStyle style) const {
    std::string processed = expandUserMacros(node.script, macroBaseDir, nullptr);
    processed = stripMetadataDirectives(processed);
    processed = stripDirectives(processed, "@INIT");
    processed = rewriteTraceExpressions(node, processed);
    processed = stripDirectives(processed, "@TRACE");
    processed = stripDirectives(processed, "@SEED");

    // @INLIST -> session variable holding a list.
    size_t pos = 0;
    while ((pos = processed.find("@INLIST[", pos)) != std::string::npos) {
        size_t end = processed.find(']', pos);
        if (end == std::string::npos) break;
        std::string content = processed.substr(pos + 8, end - pos - 8);
        size_t comma = content.find(',');
        int idx = 0;
        if (comma != std::string::npos) {
            try { idx = std::stoi(content.substr(comma + 1)); } catch (...) { idx = 0; }
        } else {
            try { idx = std::stoi(content); } catch (...) { idx = 0; }
        }
        std::string replacement = inputListPrefix + std::to_string(idx);
        processed.replace(pos, end - pos + 1, replacement);
        pos += replacement.size();
    }

    // @IN -> session variable.
    pos = 0;
    while ((pos = processed.find("@IN[", pos)) != std::string::npos) {
        size_t end = processed.find(']', pos);
        if (end == std::string::npos) break;
        std::string content = processed.substr(pos + 4, end - pos - 4);
        size_t comma = content.find(',');
        int idx = 0;
        if (comma != std::string::npos) {
            try { idx = std::stoi(content.substr(comma + 1)); } catch (...) { idx = 0; }
        } else {
            try { idx = std::stoi(content); } catch (...) { idx = 0; }
        }
        std::string replacement = inputPrefix + std::to_string(idx);
        processed.replace(pos, end - pos + 1, replacement);
        pos += replacement.size();
    }

    // Runtime macros (same as scriptProgram).
    auto rewriteMacro = [&processed](const char* name, auto makeReplacement) {
        size_t from = 0;
        DirectiveCall call;
        while (scanDirective(processed, name, from, call)) {
            const std::string replacement = makeReplacement(call.args);
            processed.replace(call.begin, call.end - call.begin, replacement);
            from = call.begin + replacement.size();
        }
    };
    if (style == BoundMacroStyle::Canvas) {
        rewriteMacro("@STOP", [](const std::vector<std::string>& args) {
            const std::string condition = args.empty() ? std::string("1") : args[0];
            std::string out = "print(\"ECONO_STOP\", (" + condition + ")";
            if (args.size() > 1) out += ", " + quoteHay(unquoteCopy(args[1]));
            return out + ")";
        });
        rewriteMacro("@PAUSE", [](const std::vector<std::string>& args) {
            const std::string condition = args.empty() ? std::string("1") : args[0];
            return std::string("print(\"ECONO_PAUSE\", (") + condition + "))";
        });
        rewriteMacro("@ASSERT", [](const std::vector<std::string>& args) {
            const std::string condition = args.empty() ? std::string("0") : args[0];
            const std::string message = args.size() > 1
                ? unquoteCopy(args[1]) : std::string("assertion failed");
            return std::string("print(\"ECONO_ASSERT\", (") + condition +
                   "), " + quoteHay(message) + ")";
        });
        rewriteMacro("@SHOW", [](const std::vector<std::string>& args) {
            const std::string expression = args.empty() ? std::string("nil") : args[0];
            return std::string("print(\"ECONO_SHOW_BEGIN\")\nprint((") +
                   expression + "))\nprint(\"ECONO_SHOW_END\")";
        });
        rewriteMacro("@LOG", [](const std::vector<std::string>& args) {
            const std::string label = args.empty() ? std::string("log")
                                                   : unquoteCopy(args[0]);
            const std::string value = args.size() > 1 ? args[1] : std::string("0");
            return std::string("print(\"ECONO_LOG\", ") + quoteHay(label) +
                   ", (" + value + "))";
        });
    } else {
        // Standalone script: keep the meaning but drop the canvas protocol.
        rewriteMacro("@STOP", [](const std::vector<std::string>& args) {
            const std::string condition = args.empty() ? std::string("1") : args[0];
            const std::string message = args.size() > 1
                ? unquoteCopy(args[1]) : std::string("graph stopped");
            return "assert(!(" + condition + "), " + quoteHay(message) + ")";
        });
        rewriteMacro("@PAUSE", [](const std::vector<std::string>&) {
            return std::string(); // debug-only: no place in a standalone run
        });
        rewriteMacro("@ASSERT", [](const std::vector<std::string>& args) {
            const std::string condition = args.empty() ? std::string("0") : args[0];
            const std::string message = args.size() > 1
                ? unquoteCopy(args[1]) : std::string("assertion failed");
            return "assert((" + condition + "), " + quoteHay(message) + ")";
        });
        rewriteMacro("@SHOW", [](const std::vector<std::string>& args) {
            const std::string expression = args.empty() ? std::string("nil") : args[0];
            return "print((" + expression + "))";
        });
        rewriteMacro("@LOG", [](const std::vector<std::string>& args) {
            const std::string label = args.empty() ? std::string("log")
                                                   : unquoteCopy(args[0]);
            const std::string value = args.size() > 1 ? args[1] : std::string("0");
            return "print(" + quoteHay(label) + ", \"=\", (" + value + "))";
        });
    }

    if (node.hasSeed)
        processed = "set_seed(" + std::to_string(node.seed) + ")\n" + processed;

    // @OUT -> assignment to a session variable.
    for (const char* tag : {"@OUT[", "@OU["}) {
        pos = 0;
        while ((pos = processed.find(tag, pos)) != std::string::npos) {
            size_t bracketEnd = processed.find(']', pos);
            if (bracketEnd == std::string::npos) break;
            std::string content = processed.substr(pos + strlen(tag), bracketEnd - pos - strlen(tag));
            size_t comma = content.find(',');
            int idx = 0;
            if (comma != std::string::npos) {
                try { idx = std::stoi(content.substr(comma + 1)); } catch (...) { idx = 0; }
            } else {
                try { idx = std::stoi(content); } catch (...) { idx = 0; }
            }
            size_t lineEnd = processed.find('\n', bracketEnd);
            if (lineEnd == std::string::npos) lineEnd = processed.size();
            size_t eqPos = processed.find('=', bracketEnd);
            if (eqPos == std::string::npos || eqPos > lineEnd) {
                // A directive without assignment only declares the port.
                processed.erase(pos, bracketEnd - pos + 1);
                continue;
            }
            std::string expr = processed.substr(eqPos + 1, lineEnd - eqPos - 1);
            while (!expr.empty() && (expr.front() == ' ' || expr.front() == '\t')) expr.erase(expr.begin());
            while (!expr.empty() && (expr.back() == ' ' || expr.back() == '\t' || expr.back() == '\r')) expr.pop_back();
            if (expr.empty()) { pos = lineEnd; continue; }
            std::string replacement = outputPrefix + std::to_string(idx) + " = " + expr;
            processed.replace(pos, lineEnd - pos, replacement);
            pos += replacement.size();
        }
    }
    return processed;
}

QString Graph::exportHayScript(const QString& title, QString* error) const {
    if (error) error->clear();
    auto fail = [error](const QString& message) {
        if (error) *error = message;
        return QString();
    };
    if (hasFeedback())
        return fail(QStringLiteral(
            "feedback graphs cannot be exported to a single script yet: "
            "remove the cycle or keep running them in the canvas"));
    const std::vector<int> order = evaluationOrder();
    if (order.size() != nodes.size())
        return fail(QStringLiteral("the graph contains a cycle"));

    QStringList lines;
    lines << QStringLiteral("// Exported from econograph — %1")
                 .arg(title.isEmpty() ? QStringLiteral("graph") : title);
    lines << QStringLiteral("// Nodes run in the graph's dependency order.");
    lines << QStringLiteral("// Debug-only @PAUSE directives are omitted; @STOP and "
                            "@ASSERT become assert() calls.");

    auto varName = [](int id, const char* dir, int index) {
        // dir is "in", "inlist" or "out"; the session prefixes add the
        // trailing underscore (n3_in_1), and the export must match them.
        return QStringLiteral("n%1_%2_%3")
            .arg(id).arg(QLatin1String(dir)).arg(index);
    };

    auto usesName = [](const std::string& program, const std::string& name) {
        size_t pos = 0;
        while ((pos = program.find(name, pos)) != std::string::npos) {
            const size_t end = pos + name.size();
            const bool left = pos == 0 ||
                !(std::isalnum((unsigned char)program[pos - 1]) ||
                  program[pos - 1] == '_');
            const bool right = end >= program.size() ||
                !(std::isalnum((unsigned char)program[end]) ||
                  program[end] == '_');
            if (left && right) return true;
            pos = end;
        }
        return false;
    };

    auto labelOf = [](const std::vector<std::string>& labels, int index) {
        return index < (int)labels.size() && !labels[index].empty()
                   ? QString::fromStdString(labels[index])
                   : QString::number(index + 1);
    };

    QString exportError;

    for (int id : order) {
        const Node* node = find(id);
        if (!node) continue;
        if (node->type == NodeType::Scope) continue; // viewer, no outputs

        const std::string inPrefix = "n" + std::to_string(id) + "_in_";
        const std::string listPrefix = "n" + std::to_string(id) + "_inlist_";
        const std::string outPrefix = "n" + std::to_string(id) + "_out_";

        std::string program;
        if (node->type == NodeType::Script)
            program = scriptProgramBound(*node, inPrefix, listPrefix, outPrefix,
                                         BoundMacroStyle::Export);

        QString inText, outText;
        for (int i = 0; i < node->nIn; ++i) {
            if (i) inText += QStringLiteral(", ");
            inText += labelOf(node->inLabels, i);
        }
        for (int i = 0; i < node->nOut; ++i) {
            if (i) outText += QStringLiteral(", ");
            outText += labelOf(node->outLabels, i);
        }

        QStringList block;
        const QString nodeTitle = QString::fromStdString(node->title).simplified();
        block << QString();
        block << QStringLiteral("// %1 (node %2)")
                     .arg(nodeTitle.isEmpty() ? QStringLiteral("node") : nodeTitle)
                     .arg(id);
        block << QStringLiteral("// in: %1 | out: %2")
                     .arg(inText.isEmpty() ? QStringLiteral("—") : inText,
                          outText.isEmpty() ? QStringLiteral("—") : outText);

        auto wiresInto = [&](int port) {
            std::vector<const Edge*> result;
            for (const Edge& e : edges)
                if (e.to == id && e.toPort == port) result.push_back(&e);
            return result;
        };
        auto sourceVariable = [&](const Edge& e) {
            return varName(e.from, "out", e.fromPort + 1);
        };

        auto bindingFor = [&](int port, bool list, bool force) -> QString {
            const std::string name =
                (list ? listPrefix : inPrefix) + std::to_string(port + 1);
            if (!force && !usesName(program, name)) return {};
            const auto wires = wiresInto(port);
            QString value;
            if (wires.empty()) {
                const QString def = port < (int)node->inDefaults.size()
                    ? QString::number(node->inDefaults[port], 'g', 15)
                    : QStringLiteral("0");
                value = list ? QStringLiteral("[%1]").arg(def) : def;
            } else if (wires.size() == 1) {
                const QString source = sourceVariable(*wires[0]);
                if (!list) {
                    value = source;
                } else {
                    const Node* src = find(wires[0]->from);
                    const PortType type =
                        src && wires[0]->fromPort < (int)src->outTypes.size()
                            ? src->outTypes[wires[0]->fromPort] : PortType{};
                    value = type.kind == PortTypeKind::List
                        ? source : QStringLiteral("[%1]").arg(source);
                }
            } else {
                // The canvas turns numeric fan-in into a list; other kinds
                // would be flattened to text, so refuse instead of silently
                // changing the analysis.
                QStringList sources;
                for (const Edge* e : wires) {
                    const Node* src = find(e->from);
                    const PortType type =
                        src && e->fromPort < (int)src->outTypes.size()
                            ? src->outTypes[e->fromPort] : PortType{};
                    if (type.kind != PortTypeKind::Any &&
                        type.kind != PortTypeKind::Number) {
                        exportError = QStringLiteral(
                            "fan-in at node %1 input %2 mixes non-numeric "
                            "values; export supports numeric fan-in only")
                            .arg(id).arg(port + 1);
                        return {};
                    }
                    sources << sourceVariable(*e);
                }
                value = QStringLiteral("[%1]").arg(sources.join(QStringLiteral(", ")));
            }
            return QStringLiteral("let %1 = %2")
                .arg(QString::fromStdString(name), value);
        };

        if (node->type == NodeType::Script) {
            for (int i = 0; i < node->nIn && exportError.isEmpty(); ++i) {
                const QString binding = bindingFor(i, false, false);
                if (!binding.isEmpty()) block << binding;
            }
            for (int i = 0; i < node->nIn && exportError.isEmpty(); ++i) {
                const QString binding = bindingFor(i, true, false);
                if (!binding.isEmpty()) block << binding;
            }
            if (!exportError.isEmpty()) break;
            if (!program.empty()) {
                const QString text = QString::fromStdString(program);
                for (QString line : text.split(QLatin1Char('\n'))) {
                    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
                    // A standalone @IN declaration line becomes a bare input
                    // name; exporting it would print the value again.
                    bool declaration = false;
                    const QString trimmed = line.trimmed();
                    for (int port = 0; port < node->nIn && !declaration; ++port) {
                        const QString scalar = QString::fromStdString(
                            inPrefix + std::to_string(port + 1));
                        const QString list = QString::fromStdString(
                            listPrefix + std::to_string(port + 1));
                        declaration = trimmed == scalar || trimmed == list;
                    }
                    if (!declaration) block << line;
                }
            }
        } else {
            // Dedicated and Mux nodes are pass-through in the canvas.
            for (int i = 0; i < node->nIn && exportError.isEmpty(); ++i) {
                const QString binding = bindingFor(i, false, true);
                if (!binding.isEmpty()) block << binding;
            }
            if (!exportError.isEmpty()) break;
            for (int i = 0; i < node->nOut; ++i) {
                if (i < node->nIn) {
                    block << QStringLiteral("let %1 = %2")
                                 .arg(varName(id, "out_", i + 1),
                                      varName(id, "in_", i + 1));
                } else {
                    block << QStringLiteral("let %1 = 0")
                                 .arg(varName(id, "out", i + 1));
                }
            }
        }
        lines << block;
    }

    if (!exportError.isEmpty()) return fail(exportError);

    lines << QString();
    lines << QStringLiteral("// Outputs (variables available at the end):");
    for (int id : order) {
        const Node* node = find(id);
        if (!node || node->type == NodeType::Scope) continue;
        for (int i = 0; i < node->nOut; ++i) {
            lines << QStringLiteral("//   %1  (%2) — %3")
                         .arg(varName(id, "out", i + 1),
                              labelOf(node->outLabels, i),
                              QString::fromStdString(node->title));
        }
    }
    lines << QString();
    return lines.join(QLatin1Char('\n'));
}

void Graph::applyScriptOutput(Node& node, const QString& stdoutText,
                              ScriptEvents* events) {
    for (auto& v : node.outputs) v = PortValue{};
    const QStringList lines = stdoutText.split('\n');
    QStringList consoleLines;
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty()) continue;

        if (trimmed.startsWith(QLatin1String("ECONO_"))) {
            const QStringList parts = trimmed.split(' ', Qt::SkipEmptyParts);
            auto truthy = [](const QString& token, bool& recognized) {
                const QString lowered = token.toLower();
                if (lowered == QLatin1String("true")) { recognized = true; return true; }
                if (lowered == QLatin1String("false")) { recognized = true; return false; }
                bool numeric = false;
                const double value = token.toDouble(&numeric);
                if (numeric) { recognized = true; return std::abs(value) > 1e-12; }
                recognized = false;
                return false;
            };
            auto cleanMessage = [](QString text) {
                if (text.startsWith('"') && text.endsWith('"') && text.size() >= 2)
                    text = text.mid(1, text.size() - 2);
                return text;
            };
            if (!events) continue;
            if (parts[0] == QStringLiteral("ECONO_STOP")) {
                bool recognized = false;
                const bool fire = parts.size() > 1 ? truthy(parts[1], recognized) : true;
                if (fire) {
                    events->stopRequested = true;
                    events->stopReason = cleanMessage(parts.mid(2).join(' '));
                }
            } else if (parts[0] == QStringLiteral("ECONO_PAUSE")) {
                bool recognized = false;
                if (parts.size() > 1 ? truthy(parts[1], recognized) : true)
                    events->pauseRequested = true;
            } else if (parts[0] == QStringLiteral("ECONO_ASSERT")) {
                bool recognized = false;
                const bool passed = parts.size() > 1 ? truthy(parts[1], recognized) : false;
                if (!passed) {
                    events->assertFailed = true;
                    events->assertMessage = cleanMessage(parts.mid(2).join(' '));
                }
            } else if (parts[0] == QStringLiteral("ECONO_LOG") && parts.size() >= 2) {
                QString label = parts[1];
                if (label.startsWith('"') && label.endsWith('"') && label.size() >= 2)
                    label = label.mid(1, label.size() - 2);
                QString value = parts.mid(2).join(' ');
                if (value.startsWith('"') && value.endsWith('"') && value.size() >= 2)
                    value = value.mid(1, value.size() - 2);
                events->logs.emplace_back(label, value);
            }
            continue;
        }

        if (!trimmed.startsWith("OUT_")) {
            consoleLines << line;
            continue;
        }

        const QStringList parts = trimmed.split(' ', Qt::SkipEmptyParts);
        if (parts.size() < 2) continue;
        bool ok = false;
        int idx = parts[0].mid(4).toInt(&ok);
        if (!ok || idx < 1 || idx > node.nOut || idx > (int)node.outputs.size()) continue;
        const QString rest = parts.mid(1).join(' ');
        bool numOk = false;
        const double val = rest.toDouble(&numOk);
        if (numOk) {
            node.outputs[idx - 1].number = val;
            node.outputs[idx - 1].kind = PortKind::Number;
        } else if (rest.startsWith('[') && rest.endsWith(']')) {
            const QString inner = rest.mid(1, rest.size() - 2);
            auto numbers = std::make_shared<std::vector<double>>();
            bool allNumbers = true;
            for (const QString& token : inner.split(',', Qt::SkipEmptyParts)) {
                bool okPart = false;
                const double number = token.trimmed().toDouble(&okPart);
                if (!okPart) { allNumbers = false; break; }
                numbers->push_back(number);
            }
            if (allNumbers) {
                node.outputs[idx - 1].kind = PortKind::List;
                node.outputs[idx - 1].vec = std::move(numbers);
                node.outputs[idx - 1].hasValue = true;
            } else {
                node.outputs[idx - 1].text = rest;
                node.outputs[idx - 1].kind = PortKind::Text;
            }
        } else {
            node.outputs[idx - 1].text = rest;
            node.outputs[idx - 1].kind = PortKind::Text;
        }
        node.outputs[idx - 1].hasValue = true;
    }
    if (events) events->console = consoleLines.join('\n');
}

void Graph::clear() {
    nodes.clear();
    edges.clear();
    nextId = 0;
    style = QJsonObject{};
}

} // namespace econograph
