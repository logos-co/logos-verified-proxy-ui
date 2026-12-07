#pragma once

#include "logos_api.h"
#include "logos_sdk.h"
#include "logos_module_context.h"
#include "rep_VerifiedProxyBackend_source.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QElapsedTimer>
#include <QTimer>
#include <QVariantMap>

#ifndef VERIFIED_PROXY_UI_VERSION
#define VERIFIED_PROXY_UI_VERSION "0.0.0-dev"
#endif

/// QML-facing backend for verified_proxy_module.
///
/// Everything here is a thin forward to the module. The one piece of real
/// behaviour is the status poll: see onContextReady().
class VerifiedProxyBackend : public VerifiedProxyBackendSimpleSource,
                             public LogosModuleContext {
    Q_OBJECT
public:
    explicit VerifiedProxyBackend(QObject* parent = nullptr);

    void applyAndStart(QString configJson) override;

private:
    /// Second half of applyAndStart(). Never called on its own — start() runs
    /// the config the module has stored, so it is only ever valid straight
    /// after a successful configure().
    void startAfterConfigure();

public:
    void stop() override;
    void refreshStatus() override;
    void fetchFinalizedRoot(QString beaconUrl) override;
    void fetchFinalizedRootFromModule(int chainId) override;
    void callRpc(QString method, QString paramsJson) override;

    /// intents_module's delivery of evm.verified_routing.operate, a hand-off
    /// answered on arrival. The generated glue lets no one else call it.
    QString deliver(const QString& dispatch, const QString& intent,
                    const QString& paramsJson, const QString& requester);

protected:
    void onContextReady() override;
    LogosShutdown aboutToUnload() override;

private:
    void answer(const QString& dispatch, bool ok, const QString& error, int timeoutMs);
    void answered();
    void setError(const QString& message);
    void log(const QString& line);
    /// Pulls status() and republishes it onto the READONLY properties.
    void pollStatus();
    /// Reads the module's network table, again after a failed read until one succeeds.
    void loadNetworks();
    /// Reads the module's stored config, again after a failed read until one succeeds.
    void loadConfig();
    /// configRead once both the network table and the stored config have been read.
    void updateConfigRead();
    /// Sets busy for a lifecycle call (configure, start or stop) and returns its ticket. busy
    /// holds until that call's own reply (finishCall) or its deadline: its timeout plus slack.
    quint64 beginCall(int timeoutMs);
    void finishCall();

    LogosModules* m_logos = nullptr;
    QTimer* m_pollTimer = nullptr;
    /// The lifecycle call in flight; a reply or a deadline with another ticket is stale.
    quint64 m_call = 0;

    // Liveness watchdog: elapsed time since the last ANSWERED status(), because
    // an unanswered call is not the same as a failed one. When the module went
    // away mid-start, neither the 5s status timeout nor the 150s start timeout
    // ever fired — the callbacks were simply never invoked — so `busy` latched
    // true and disabled Configure, Start, Stop and Send all at once. That latch
    // is now the lifecycle call's deadline's to end (beginCall()), not this.
    //
    // Scope, measured: this covers a module that stops ANSWERING while this
    // backend lives. It does NOT cover a module process CRASH, because
    // Basecamp tears down ui-host along with it (verified: kill the module
    // process and ui-host exits too), so nothing here is left running to
    // notice. In that case the view keeps its last property values and only
    // the host can report it. The real defence against that is the module not
    // crashing — see the one-thread-per-lifetime fix in proxy_runtime.
    QElapsedTimer m_sinceGoodPoll;
    bool m_declaredUnreachable = false;
    /// The last network-table read failed: it was logged, and is being asked again.
    bool m_networksUnread = false;
    /// The last stored-config read failed: it was logged, and is being asked again.
    bool m_configUnread = false;
    bool m_networksRead = false;
    bool m_storedConfigRead = false;

    /// Deliveries taken whose answer intents_module hasn't replied to, or whose call hasn't
    /// failed, yet: the unload waits for them.
    int m_answering = 0;
    bool m_unloading = false;    ///< aboutToUnload() ran: nothing new starts, a delivery is answered failed
    bool m_unloadWaits = false;  ///< it returned Asynchronous and unloadFinished() hasn't run
    bool m_unloadDone = false;   ///< it returned Synchronous or unloadFinished() ran: deliveries are refused
};
