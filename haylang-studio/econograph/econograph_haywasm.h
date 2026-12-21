// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace econograph {

// Client for the Hayashi wasm module embedded in the host page. The page is
// expected to expose window.qnestoHay with:
//   execute({source, inputs, outputs}) -> JSON {output, error, outputs}
//   reset()
// The call is synchronous, but the callback is deferred so graph execution
// keeps flowing through the event loop instead of recursing.
class HayWasmClient : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const QJsonObject& result, const QString& error)>;

    explicit HayWasmClient(QObject* parent = nullptr);

    bool start();
    bool isReady() const;
    QString sessionId() const { return QStringLiteral("wasm"); }

    void execute(const QString& source, const QJsonObject& inputs,
                 const QStringList& outputs, Callback callback);
    void get(const QString& name, Callback callback);
    void getSummary(const QString& name, Callback callback);
    void resetSession();
    void stop();

private:
    bool ready_ = false;
};

} // namespace econograph
