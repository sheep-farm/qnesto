// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_haywasm.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

#include <cstdlib>

#if defined(Q_OS_WASM)
#include <emscripten.h>

EM_JS(int, qnesto_hay_available, (), {
    return (typeof window !== "undefined" && window.qnestoHay) ? 1 : 0;
});

EM_JS(char*, qnesto_hay_execute, (const char* source, const char* inputs,
                                  const char* outputs), {
    let result;
    try {
        const request = {
            source: UTF8ToString(source),
            inputs: JSON.parse(UTF8ToString(inputs)),
            outputs: JSON.parse(UTF8ToString(outputs)),
        };
        result = window.qnestoHay
            ? window.qnestoHay.execute(request)
            : JSON.stringify({error: "Hayashi runtime not loaded"});
    } catch (error) {
        result = JSON.stringify({error: String(error)});
    }
    const length = lengthBytesUTF8(result) + 1;
    const ptr = _malloc(length);
    stringToUTF8(result, ptr, length);
    return ptr;
});

EM_JS(void, qnesto_hay_reset, (), {
    try {
        if (typeof window !== "undefined" && window.qnestoHay &&
            window.qnestoHay.reset)
            window.qnestoHay.reset();
    } catch (error) {
    }
});
#endif

namespace econograph {

HayWasmClient::HayWasmClient(QObject* parent) : QObject(parent) {}

bool HayWasmClient::start() {
#if defined(Q_OS_WASM)
    ready_ = qnesto_hay_available() != 0;
#endif
    return ready_;
}

bool HayWasmClient::isReady() const {
    return ready_;
}

void HayWasmClient::execute(const QString& source, const QJsonObject& inputs,
                            const QStringList& outputs, Callback callback) {
    if (!ready_) {
        if (callback)
            QTimer::singleShot(0, this, [callback]() {
                callback({}, QStringLiteral("Hayashi runtime not loaded"));
            });
        return;
    }

    QJsonObject result;
    QString error;
#if defined(Q_OS_WASM)
    const QByteArray sourceText = source.toUtf8();
    const QByteArray inputText = QJsonDocument(inputs).toJson(QJsonDocument::Compact);
    QJsonArray outputArray;
    for (const QString& name : outputs) outputArray.append(name);
    const QByteArray outputText = QJsonDocument(outputArray).toJson(QJsonDocument::Compact);

    char* raw = qnesto_hay_execute(sourceText.constData(), inputText.constData(),
                                   outputText.constData());
    if (raw) {
        const QJsonObject response = QJsonDocument::fromJson(QByteArray(raw)).object();
        result = response;
        error = response.value(QStringLiteral("error")).toString();
        std::free(raw);
    } else {
        error = QStringLiteral("Hayashi runtime returned no result");
    }
#else
    error = QStringLiteral("wasm client used in a native build");
#endif

    if (callback)
        QTimer::singleShot(0, this, [callback, result, error]() {
            callback(result, error);
        });
}

void HayWasmClient::get(const QString& name, Callback callback) {
    Q_UNUSED(name);
    if (callback)
        QTimer::singleShot(0, this, [callback]() {
            callback({}, QStringLiteral("wasm runtime has no session get"));
        });
}

void HayWasmClient::getSummary(const QString& name, Callback callback) {
    Q_UNUSED(name);
    if (callback)
        QTimer::singleShot(0, this, [callback]() {
            callback({}, QStringLiteral("wasm runtime has no session summary"));
        });
}

void HayWasmClient::resetSession() {
#if defined(Q_OS_WASM)
    qnesto_hay_reset();
#endif
}

void HayWasmClient::stop() {
    ready_ = false;
}

} // namespace econograph
