#include "VerifiedProxyBackend.h"


#include <QDebug>
#include <QJsonArray>
#include <QJsonParseError>

namespace {

/// Consumer-side timeouts must EXCEED the module's own, or the transport gives
/// up first and the caller sees a bare "timeout" instead of the module's real
/// explanation. The module defaults are startTimeoutMs=120000,
/// callTimeoutMs=30000, drainTimeoutMs=2000 (which stop() can overshoot by up
/// to one pump turn, ~3.3s measured).
constexpr int kStartTimeoutMs = 150000;   // module 120s + slack
constexpr int kCallTimeoutMs  = 45000;    // module  30s + slack
constexpr int kStopTimeoutMs  = 20000;    // drain 2s + overshoot, generously
constexpr int kStatusTimeoutMs = 5000;    // status() never touches the proxy thread

// How long without an ANSWERED status() before the panel declares the module
// unreachable. Comfortably more than kStatusTimeoutMs plus a poll interval, so
// one slow answer cannot trip it, but far below the start timeout so an
// operator is not left staring at a frozen panel. See the note on
// m_sinceGoodPoll for what this does and does not cover.
constexpr int kUnreachableMs = 15000;

// A lifecycle call whose reply hasn't come by its own timeout plus this is given up on, so a call
// the transport lost can't hold busy for good.
constexpr int kDeadlineSlackMs = 1000;


constexpr int kPollIntervalMs = 2000;

const QString kIntentsModule = QStringLiteral("intents_module");
const QString kOperateIntent = QStringLiteral("evm.verified_routing.operate");
constexpr int kIntentCallMs = 10000;
// An answer sent as the app unloads, which waits for it: kept short.
constexpr int kUnloadCallMs = 2000;

QString pretty(const QVariantMap& m) {
    return QString::fromUtf8(
        QJsonDocument(QJsonObject::fromVariantMap(m)).toJson(QJsonDocument::Indented));
}

QString describe(const logos::CallError& e) {
    const QString m = QString::fromStdString(e.message);
    return m.isEmpty() ? QStringLiteral("call failed") : m;
}

} // namespace

VerifiedProxyBackend::VerifiedProxyBackend(QObject* parent)
    : VerifiedProxyBackendSimpleSource(parent) {
    setUiVersion(QStringLiteral(VERIFIED_PROXY_UI_VERSION));
    setState(QStringLiteral("uninitialized"));
    setRunning(false);
    setBusy(false);
    setConfigRead(false);
    setChainId(0);
}

void VerifiedProxyBackend::onContextReady() {
    // Construct our own LogosModules rather than aliasing &modules(): the
    // generated plugin declares its own LogosModules AFTER this hook runs, so a
    // captured reference would dangle.
    m_logos = new LogosModules(modules().api);

    loadNetworks();
    loadConfig();

    m_sinceGoodPoll.start();
    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(kPollIntervalMs);
    connect(m_pollTimer, &QTimer::timeout, this, [this] { pollStatus(); });
    m_pollTimer->start();

    pollStatus();   // don't make the panel wait a full interval to show anything
}

// The network table is static for the module's lifetime, so it is read until one
// read succeeds, and not polled after. A read can fail while the backend comes up,
// and the network selector is built from it.
void VerifiedProxyBackend::loadNetworks() {
    if (m_unloading) return;
    m_logos->verified_proxy_module.supportedNetworksAsyncResult(
        [this](logos::AsyncResult<QVariantList> r) {
            if (!r.ok()) {
                if (!m_networksUnread)
                    log(QStringLiteral("could not read the module's network list: ")
                        + describe(r.error));
                m_networksUnread = true;
                QTimer::singleShot(kPollIntervalMs, this, [this] { loadNetworks(); });
                return;
            }
            m_networksUnread = false;
            setNetworksJson(QString::fromUtf8(
                QJsonDocument(QJsonArray::fromVariantList(r.value)).toJson(QJsonDocument::Compact)));
            m_networksRead = true;
            updateConfigRead();
        },
        Timeout(kCallTimeoutMs));
}

// Restore the last applied config from THE MODULE, which persists it to
// its own instance directory and reloads it on load. Asking the module
// rather than keeping a second copy here means one source of truth, and
// means a config applied from the CLI shows up in this form too.
//
// getConfigUnredacted() rather than getConfig(): the redacted view masks
// provider URLs, which cannot repopulate a field.
//
// A read can fail while the backend comes up, as the network table's can, and
// until one succeeds the form holds defaults that Start would store over the
// operator's config. So it is read until one succeeds, the failure logged once,
// and applyAndStart() waits for it (configRead, with the network table).
void VerifiedProxyBackend::loadConfig() {
    if (m_unloading) return;
    m_logos->verified_proxy_module.getConfigUnredactedAsyncResult(
        [this](logos::AsyncResult<QVariantMap> r) {
            if (!r.ok()) {
                if (!m_configUnread)
                    log(QStringLiteral("could not read the module's stored configuration: ")
                        + describe(r.error));
                m_configUnread = true;
                QTimer::singleShot(kPollIntervalMs, this, [this] { loadConfig(); });
                return;
            }
            m_configUnread = false;
            if (!r.value.isEmpty())   // empty: nothing stored yet
                setConfigJson(QString::fromUtf8(
                    QJsonDocument(QJsonObject::fromVariantMap(r.value)).toJson(QJsonDocument::Compact)));
            m_storedConfigRead = true;
            updateConfigRead();
        },
        Timeout(kCallTimeoutMs));
}

// The form is restored from the stored config once the network table is in too, since the
// network selector is built from it: until both have been read, the form stays read-only and
// applyAndStart() refuses. Both are set first, so the view restores the form before it unlocks.
void VerifiedProxyBackend::updateConfigRead() {
    setConfigRead(m_networksRead && m_storedConfigRead);
}

// ── helpers ─────────────────────────────────────────────────────────────────

void VerifiedProxyBackend::setError(const QString& message) {
    setLastError(message);
    if (!message.isEmpty()) log(QStringLiteral("error: ") + message);
}

void VerifiedProxyBackend::log(const QString& line) { emit logLine(line); }

// ── status polling ──────────────────────────────────────────────────────────

void VerifiedProxyBackend::pollStatus() {
    if (!m_logos || m_unloading) return;

    // Independent of any reply, because a crashed module never sends one.
    if (m_sinceGoodPoll.isValid() && m_sinceGoodPoll.elapsed() > kUnreachableMs
        && !m_declaredUnreachable) {
        m_declaredUnreachable = true;
        setState(QStringLiteral("unavailable"));
        setRunning(false);
        // busy stays: a start may still be running in the module (up to 120s),
        // and a second one must not go out. The call's own deadline ends it.
        setError(QStringLiteral(
            "the module is not responding — it may have crashed. "
            "Check the host log, then reload the app."));
    }

    m_logos->verified_proxy_module.statusAsyncResult(
        [this](logos::AsyncResult<QVariantMap> r) {
            if (!r.ok()) {
                // Don't spam lastError from a background poll — the module may
                // simply not be loaded yet. Reflect it in `state` instead. busy
                // is the lifecycle call's to clear, by its reply or its deadline.
                setState(QStringLiteral("unavailable"));
                setRunning(false);
                return;
            }
            m_sinceGoodPoll.restart();
            if (m_declaredUnreachable) {
                // It answered again: clear the watchdog verdict rather than
                // latching the panel into an error it has recovered from.
                m_declaredUnreachable = false;
                setError({});
            }
            const QVariantMap s = r.value;
            setState(s.value("state").toString());
            // "degraded" means up-but-heartbeat-failing, so it is still a
            // live, stoppable process. Treating it as not-running would
            // disable Stop and re-enable Start on exactly the proxy the
            // operator most needs to restart. Health is shown by the state
            // badge and lastError, not by this flag.
            const QString st = s.value("state").toString();
            setRunning(st == QLatin1String("running") || st == QLatin1String("degraded"));
            setConfiguredNetwork(s.value("network").toString());
            setChainId(s.value("chainId").toInt());
            setHeadBlock(s.value("head").toMap().value("blockNumber").toString());
            setEndpoint(s.value("httpServer").toMap().value("endpoint").toString());
            setStatusJson(pretty(s));
            emit statusUpdated(s);
        },
        Timeout(kStatusTimeoutMs));
}

void VerifiedProxyBackend::refreshStatus() { pollStatus(); }

// ── lifecycle ───────────────────────────────────────────────────────────────

quint64 VerifiedProxyBackend::beginCall(int timeoutMs) {
    setBusy(true);
    const quint64 call = ++m_call;
    QTimer::singleShot(timeoutMs + kDeadlineSlackMs, this, [this, call] {
        if (call != m_call) return;   // answered, or the next call of one operation took over
        finishCall();                 // a reply that still comes is stale
        setError(QStringLiteral("the module did not answer in time"));
        pollStatus();
    });
    return call;
}

void VerifiedProxyBackend::finishCall() {
    ++m_call;
    setBusy(false);
}

void VerifiedProxyBackend::applyAndStart(QString configJson) {
    // While a lifecycle call is in flight, as the view's disabled buttons say: its busy arrives
    // after the click that set it, so a double click reaches here twice. Nor before the stored
    // config is read: the form then holds defaults, which would replace it.
    if (!m_logos || m_unloading || busy() || !configRead()) return;

    QJsonParseError perr{};
    const QJsonDocument doc = QJsonDocument::fromJson(configJson.toUtf8(), &perr);
    if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
        // Fail locally rather than shipping malformed JSON across IPC: the
        // module would reject it anyway, with a less specific message.
        const QString e = QStringLiteral("config is not a JSON object: ") + perr.errorString();
        setError(e);
        emit configured(false, e);
        return;
    }

    if (doc.object().value(QStringLiteral("network")).toString().isEmpty()) {
        const QString e = QStringLiteral("config names no network");
        setError(e);
        emit configured(false, e);
        return;
    }

    setConfigJson(configJson);
    const quint64 call = beginCall(kCallTimeoutMs);
    m_logos->verified_proxy_module.configureAsyncResult(
        doc.object().toVariantMap(),
        [this, call](logos::AsyncResult<LogosResult> r) {
            if (call != m_call) return;   // past its deadline
            if (!r.ok())          { finishCall(); setError(describe(r.error));
                                    emit configured(false, describe(r.error)); return; }
            if (!r.value.success) { finishCall(); const QString e = r.value.error.toString();
                                    setError(e);    emit configured(false, e); return; }
            setError({});
            // No local copy to keep: configure() persisted it module-side.
            emit configured(true, {});
            if (m_unloading) {
                finishCall();
                qWarning().noquote() << "verified_proxy_ui: unloading, so the proxy isn't started after its configuration";
                return;
            }
            // busy stays SET across the seam: the operator pressed one button
            // and this is still one operation, so the controls must not flicker
            // back to enabled between the two calls.
            startAfterConfigure();
        },
        Timeout(kCallTimeoutMs));
}

void VerifiedProxyBackend::startAfterConfigure() {
    log(QStringLiteral("starting — the light client resumes from its saved checkpoint or bootstraps, this can take a while"));

    // ASYNC deliberately: start() blocks in the module until the light client
    // initialises (up to its startTimeoutMs, 120s by default). Calling it
    // synchronously would freeze the UI thread for that whole time.
    const quint64 call = beginCall(kStartTimeoutMs);
    m_logos->verified_proxy_module.startAsyncResult(
        [this, call](logos::AsyncResult<LogosResult> r) {
            if (call != m_call) return;   // past its deadline
            finishCall();
            if (!r.ok())          { setError(describe(r.error));   emit startFinished(false, describe(r.error)); return; }
            if (!r.value.success) { const QString e = r.value.error.toString();
                                    setError(e);                    emit startFinished(false, e); return; }
            setError({});
            log(QStringLiteral("started"));
            emit startFinished(true, {});
            pollStatus();
        },
        Timeout(kStartTimeoutMs));
}

void VerifiedProxyBackend::stop() {
    if (!m_logos || m_unloading || busy()) return;
    const quint64 call = beginCall(kStopTimeoutMs);
    m_logos->verified_proxy_module.stopAsyncResult(
        [this, call](logos::AsyncResult<LogosResult> r) {
            if (call != m_call) return;   // past its deadline
            finishCall();
            if (!r.ok())          { setError(describe(r.error));   emit stopFinished(false, describe(r.error)); return; }
            if (!r.value.success) { const QString e = r.value.error.toString();
                                    setError(e);                    emit stopFinished(false, e); return; }
            setError({});
            log(QStringLiteral("stopped"));
            emit stopFinished(true, {});
            pollStatus();
        },
        Timeout(kStopTimeoutMs));
}

// ── calls ───────────────────────────────────────────────────────────────────

void VerifiedProxyBackend::fetchFinalizedRoot(QString beaconUrl) {
    if (!m_logos || m_unloading) return;

    // Forwarded to the module rather than fetched here: Basecamp's sandbox
    // blocks network access from ui_qml plugins, and rightly so — the view is
    // the least trustworthy place to put an outbound request.
    log(QStringLiteral("fetching finalized root from ") + beaconUrl);
    m_logos->verified_proxy_module.fetchFinalizedRootAsyncResult(
        beaconUrl,
        [this](logos::AsyncResult<LogosResult> r) {
            if (!r.ok()) {
                emit finalizedRootFetched(false, {}, describe(r.error));
                log(QStringLiteral("error: ") + describe(r.error));
                return;
            }
            if (!r.value.success) {
                const QString e = r.value.error.toString();
                emit finalizedRootFetched(false, {}, e);
                log(QStringLiteral("error: ") + e);
                return;
            }
            const QVariantMap m = r.value.value.toMap();
            const QString root = m.value(QStringLiteral("root")).toString();
            const QString slot = m.value(QStringLiteral("slot")).toString();
            emit finalizedRootFetched(true, root, {});
            log(QStringLiteral("finalized root ") + root
                + (slot.isEmpty() ? QString() : QStringLiteral(" (slot ") + slot + QLatin1Char(')')));
        },
        Timeout(kCallTimeoutMs));
}

void VerifiedProxyBackend::fetchFinalizedRootFromModule(int chainId) {
    if (!m_logos || m_unloading) return;

    log(QStringLiteral("fetching finalized root from beacon_api_module (chain %1)").arg(chainId));
    // On a fresh install nothing has seeded the module's defaults yet; it only
    // fills chains that are absent, so asking every time is harmless.
    m_logos->beacon_api_module.init_defaultsAsyncResult(
        [this, chainId](logos::AsyncResult<QString>) {
            if (m_unloading) return;
            m_logos->beacon_api_module.finalized_headerAsyncResult(
                chainId,
                [this](logos::AsyncResult<QString> r) {
                    // {ok, root, slot, provider} or {ok: false, error}.
                    const QJsonObject a = r.ok() ? QJsonDocument::fromJson(r.value.toUtf8()).object() : QJsonObject{};
                    if (!a.value(QStringLiteral("ok")).toBool()) {
                        const QString e = !r.ok() ? describe(r.error)
                            : a.value(QStringLiteral("error")).toString(QStringLiteral("malformed answer"));
                        emit finalizedRootFetched(false, {}, e);
                        log(QStringLiteral("error: ") + e);
                        return;
                    }
                    const QString root = a.value(QStringLiteral("root")).toString();
                    emit finalizedRootFetched(true, root, {});
                    log(QStringLiteral("finalized root ") + root
                        + QStringLiteral(" (slot ") + a.value(QStringLiteral("slot")).toString()
                        + QStringLiteral(", ") + a.value(QStringLiteral("provider")).toString() + QLatin1Char(')'));
                },
                Timeout(kCallTimeoutMs));
        },
        Timeout(kCallTimeoutMs));
}

void VerifiedProxyBackend::callRpc(QString method, QString paramsJson) {
    if (!m_logos || m_unloading) return;

    if (paramsJson.trimmed().isEmpty()) paramsJson = QStringLiteral("[]");
    QJsonParseError perr{};
    const QJsonDocument doc = QJsonDocument::fromJson(paramsJson.toUtf8(), &perr);
    if (perr.error != QJsonParseError::NoError || !doc.isArray()) {
        const QString e = QStringLiteral("params must be a JSON array — ") + perr.errorString();
        emit callFinished(method, false, e);
        return;
    }

    log(QStringLiteral("→ ") + method + QLatin1Char(' ') + paramsJson);
    m_logos->verified_proxy_module.rpcAsyncResult(
        method, doc.array().toVariantList(),
        [this, method](logos::AsyncResult<LogosResult> r) {
            if (!r.ok()) { emit callFinished(method, false, describe(r.error)); return; }
            if (!r.value.success) {
                emit callFinished(method, false, r.value.error.toString());
                return;
            }
            // The value is whatever the library returned — a hex string, a
            // number, or an object. Render all three readably.
            const QVariant v = r.value.value;
            QString rendered;
            if (v.canConvert<QVariantMap>() && v.typeId() == QMetaType::QVariantMap)
                rendered = pretty(v.toMap());
            else if (v.typeId() == QMetaType::QVariantList)
                rendered = QString::fromUtf8(
                    QJsonDocument(QJsonArray::fromVariantList(v.toList())).toJson(QJsonDocument::Indented));
            else
                rendered = v.toString();
            emit callFinished(method, true, rendered);
        },
        Timeout(kCallTimeoutMs));
}

// ── intents_module ──────────────────────────────────────────────────────────

// A hand-off: Basecamp has raised the app, and arriving is the whole request,
// so it is answered at once. The view only logs who opened it.
QString VerifiedProxyBackend::deliver(const QString& dispatch, const QString& intent,
                                      const QString&, const QString& requester) {
    if (intent != kOperateIntent || !m_logos) return QStringLiteral("{\"ok\":false}");
    // The unload is done and the host may tear the backend down: an answer could be lost.
    if (m_unloadDone) {
        qWarning().noquote() << "verified_proxy_ui: unloaded, so" << kOperateIntent << dispatch << "is refused";
        return QStringLiteral("{\"ok\":false}");
    }
    ++m_answering;  // until intents_module has replied to its answer
    if (!m_unloading) emit operateRequested(requester);
    // Answered after this returns: intents_module takes the delivery first. As the app unloads,
    // it is answered failed: the app went before it could be used.
    QMetaObject::invokeMethod(this, [this, dispatch] {
        if (m_unloading) answer(dispatch, false, QStringLiteral("failed"), kUnloadCallMs);
        else answer(dispatch, true, QString(), kIntentCallMs);
    }, Qt::QueuedConnection);
    return QStringLiteral("{\"ok\":true}");
}

// The answer is sent once: one that fails is logged, and a refusal (intents_module no longer holds
// the delivery) is final.
void VerifiedProxyBackend::answer(const QString& dispatch, bool ok, const QString& error, int timeoutMs) {
    m_logos->bind_intents(kIntentsModule).respondAsyncResult(dispatch, ok, QStringLiteral("{}"), error,
        [this, dispatch](logos::AsyncResult<QString> r) {
            if (!r.ok())
                qWarning().noquote() << "verified_proxy_ui: answering" << kOperateIntent << dispatch
                                     << "failed:" << describe(r.error);
            else if (!QJsonDocument::fromJson(r.value.toUtf8()).object().value(QStringLiteral("ok")).toBool())
                qWarning().noquote() << "verified_proxy_ui: intents_module refused the answer to"
                                     << kOperateIntent << dispatch << r.value;
            answered();
        }, Timeout(timeoutMs));
}

// Its answer's call has ended. An unload waiting for the answers is done after the last.
void VerifiedProxyBackend::answered() {
    if (--m_answering > 0 || !m_unloadWaits) return;
    m_unloadWaits = false;
    m_unloadDone = true;
    unloadFinished();
}

// Nothing new starts once the app unloads. The unload is done once intents_module has replied to
// every answer, those already sent and any still to come; each call has a Timeout, so it ends.
// After that a delivery is refused.
LogosShutdown VerifiedProxyBackend::aboutToUnload() {
    m_unloading = true;
    if (m_pollTimer) m_pollTimer->stop();
    m_unloadWaits = m_answering > 0;
    m_unloadDone = !m_unloadWaits;
    return m_unloadWaits ? LogosShutdown::Asynchronous : LogosShutdown::Synchronous;
}
