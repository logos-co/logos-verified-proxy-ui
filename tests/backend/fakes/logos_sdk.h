#pragma once

// The logos_sdk.h logos-module-builder generates for verified_proxy_ui_backend, faked: the calls
// VerifiedProxyBackend makes, with the generated signatures (`nix build .#generate`). The backend
// makes its own LogosModules from modules().api, so what the fakes record lives in the LogosAPI
// they share. verified_proxy_module answers supportedNetworks and getConfigUnredacted (failing
// the first reads the test asks for), status() and configure() where the test asks it to (else a
// configure() reply waits for replyConfigure(); start() and stop() wait for replyStart() and
// replyStop()), and takes every other call without answering,
// as beacon_api_module does but for init_defaults(), whose reply waits for replyInitDefaults();
// intents_module records each respond and answers it, from the event loop or when the test
// releases it, with the next of the test's answers (taken, once they run out). The answers are
// posted to the LogosAPI's `events`, so those still pending when a test ends go with it rather
// than reach the next test's backend.

#include <QCoreApplication>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

#include <functional>
#include <string>

#include "logos_api.h"
#include "logos_module_context.h"

struct Timeout {
    Timeout() = default;
    explicit Timeout(int ms) : ms(ms) {}
    int ms = 0;
};

namespace logos {
struct CallError {
    std::string code;
    std::string message;
    std::string origin;
    bool ok() const { return code.empty(); }
};
template <typename T>
struct AsyncResult {
    T value{};
    CallError error;
    bool ok() const { return error.ok(); }
};
} // namespace logos

struct LogosResult {
    bool success = false;
    QVariant value;
    QVariant error;
};

struct Respond {
    QString module, dispatch;
    bool ok;
    QString dataJson, error;
};

class LogosAPI {
public:
    // How intents_module answers a respond: it takes it, refuses it (it no longer holds the
    // delivery), or the call fails (no reply within its timeout).
    enum class Answer { Taken, Refused, CallFailed };

    QList<Answer> intentsAnswers;  // for the next responds, in order
    QList<Respond> responds;
    QStringList calls;             // the modules' calls, "<module>.<method>"
    int failNetworkReads = 0;      // supportedNetworks fails this many reads, then answers
    int failConfigReads = 0;       // getConfigUnredacted fails this many reads, then answers
    QVariantMap storedConfig;      // ...with this: {} when nothing is stored
    bool failStatus = false;       // status() answers an error; otherwise it never answers
    bool answerConfigure = false;  // configure() succeeds; otherwise its reply waits, as below
    // While holdResponds, intents_module's replies wait for releaseRespond(), oldest first.
    bool holdResponds = false;
    QList<std::function<void()>> heldResponds;
    void releaseRespond() {
        if (!heldResponds.isEmpty()) heldResponds.takeFirst()();
    }
    // configure()'s replies, unless answerConfigure, wait for replyConfigure(), oldest first.
    QList<std::function<void(logos::AsyncResult<LogosResult>)>> heldConfigures;
    void replyConfigure(bool success) {
        logos::AsyncResult<LogosResult> r;
        r.value.success = success;
        if (!heldConfigures.isEmpty()) heldConfigures.takeFirst()(r);
    }
    // start()'s and stop()'s replies wait for replyStart() / replyStop(), oldest first.
    QList<std::function<void(logos::AsyncResult<LogosResult>)>> heldStarts, heldStops;
    void replyStart(bool success) { reply(heldStarts, success); }
    void replyStop(bool success) { reply(heldStops, success); }
    static void reply(QList<std::function<void(logos::AsyncResult<LogosResult>)>>& held, bool success) {
        logos::AsyncResult<LogosResult> r;
        r.value.success = success;
        if (!success) r.value.error = QStringLiteral("the module refused");
        if (!held.isEmpty()) held.takeFirst()(r);
    }
    // beacon_api_module.init_defaults()'s replies wait for replyInitDefaults(), oldest first.
    QList<std::function<void(logos::AsyncResult<QString>)>> heldInitDefaults;
    void replyInitDefaults() {
        if (!heldInitDefaults.isEmpty()) heldInitDefaults.takeFirst()({});
    }
    QObject events;
};

struct VerifiedProxyModule {
    LogosAPI* api;
    template <typename Cb, typename... A> void supportedNetworksAsyncResult(Cb cb, A&&...) {
        api->calls << "verified_proxy_module.supportedNetworks";
        logos::AsyncResult<QVariantList> r;
        if (api->failNetworkReads > 0) {
            --api->failNetworkReads;
            r.error = {"call_failed", "auth token not recognized", "verified_proxy_module"};
        } else {
            r.value = {QVariantMap{{QStringLiteral("name"), QStringLiteral("sepolia")}}};
        }
        QMetaObject::invokeMethod(&api->events, [cb, r] { cb(r); }, Qt::QueuedConnection);
    }
    template <typename Cb, typename... A> void getConfigUnredactedAsyncResult(Cb cb, A&&...) {
        api->calls << "verified_proxy_module.getConfigUnredacted";
        logos::AsyncResult<QVariantMap> r;
        if (api->failConfigReads > 0) {
            --api->failConfigReads;
            r.error = {"call_failed", "auth token not recognized", "verified_proxy_module"};
        } else {
            r.value = api->storedConfig;
        }
        QMetaObject::invokeMethod(&api->events, [cb, r] { cb(r); }, Qt::QueuedConnection);
    }
    template <typename Cb, typename... A> void statusAsyncResult(Cb cb, A&&...) {
        api->calls << "verified_proxy_module.status";
        if (!api->failStatus) return;
        logos::AsyncResult<QVariantMap> r;
        r.error = {"call_failed", "timed out", "verified_proxy_module"};
        QMetaObject::invokeMethod(&api->events, [cb, r] { cb(r); }, Qt::QueuedConnection);
    }
    template <typename Cb, typename... A> void configureAsyncResult(const QVariantMap&, Cb cb, A&&...) {
        api->calls << "verified_proxy_module.configure";
        if (!api->answerConfigure) { api->heldConfigures.append(cb); return; }
        logos::AsyncResult<LogosResult> r;
        r.value.success = true;
        QMetaObject::invokeMethod(&api->events, [cb, r] { cb(r); }, Qt::QueuedConnection);
    }
    template <typename Cb, typename... A> void startAsyncResult(Cb cb, A&&...) {
        api->calls << "verified_proxy_module.start";
        api->heldStarts.append(cb);
    }
    template <typename Cb, typename... A> void stopAsyncResult(Cb cb, A&&...) {
        api->calls << "verified_proxy_module.stop";
        api->heldStops.append(cb);
    }
    template <typename... A> void fetchFinalizedRootAsyncResult(A&&...) { api->calls << "verified_proxy_module.fetchFinalizedRoot"; }
    template <typename... A> void rpcAsyncResult(A&&...) { api->calls << "verified_proxy_module.rpc"; }
};

struct BeaconApiModule {
    LogosAPI* api;
    template <typename Cb, typename... A> void init_defaultsAsyncResult(Cb cb, A&&...) {
        api->calls << "beacon_api_module.init_defaults";
        api->heldInitDefaults.append(cb);
    }
    template <typename... A> void finalized_headerAsyncResult(A&&...) { api->calls << "beacon_api_module.finalized_header"; }
};

struct Intents {
    QString module;
    LogosAPI* api;

    void respondAsync(const QString& dispatch, bool ok, const QString& dataJson, const QString& error,
                      std::function<void(QString)> callback, Timeout = Timeout()) {
        const LogosAPI::Answer a = next(dispatch, ok, dataJson, error);
        // The generated respondAsync hands a failed call over as an empty reply.
        const QString reply = a == LogosAPI::Answer::Taken     ? QStringLiteral("{\"ok\":true}")
                            : a == LogosAPI::Answer::Refused   ? QStringLiteral("{\"ok\":false}")
                                                               : QString();
        QMetaObject::invokeMethod(&api->events, [callback, reply] { callback(reply); },
                                  Qt::QueuedConnection);
    }
    void respondAsyncResult(const QString& dispatch, bool ok, const QString& dataJson, const QString& error,
                            std::function<void(logos::AsyncResult<QString>)> callback, Timeout = Timeout()) {
        const LogosAPI::Answer a = next(dispatch, ok, dataJson, error);
        logos::AsyncResult<QString> r;
        if (a == LogosAPI::Answer::CallFailed) r.error = {"call_failed", "timed out", module.toStdString()};
        else r.value = a == LogosAPI::Answer::Taken ? QStringLiteral("{\"ok\":true}") : QStringLiteral("{\"ok\":false}");
        if (api->holdResponds) api->heldResponds.append([callback, r] { callback(r); });
        else QMetaObject::invokeMethod(&api->events, [callback, r] { callback(r); }, Qt::QueuedConnection);
    }

private:
    LogosAPI::Answer next(const QString& dispatch, bool ok, const QString& dataJson, const QString& error) {
        api->responds.append({module, dispatch, ok, dataJson, error});
        return api->intentsAnswers.isEmpty() ? LogosAPI::Answer::Taken : api->intentsAnswers.takeFirst();
    }
};

struct LogosModules {
    explicit LogosModules(LogosAPI* api) : api(api), verified_proxy_module{api}, beacon_api_module{api} {}

    LogosAPI* api;
    VerifiedProxyModule verified_proxy_module;
    BeaconApiModule beacon_api_module;

    Intents bind_intents(const QString& moduleName) { return Intents{moduleName, api}; }
};
