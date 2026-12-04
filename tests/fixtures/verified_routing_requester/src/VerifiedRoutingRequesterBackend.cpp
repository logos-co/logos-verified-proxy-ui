#include "VerifiedRoutingRequesterBackend.h"

#include "logos_sdk.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace {
const QString kIntents = QStringLiteral("intents_module");
constexpr int kCallMs = 10000;

QJsonObject parse(const QString& v) { return QJsonDocument::fromJson(v.toUtf8()).object(); }
}

void VerifiedRoutingRequesterBackend::onContextReady() {
    modules().bind_intents(kIntents).onSettled([this](const QString& handle) {
        QMetaObject::invokeMethod(this, [this, handle] { fetchResult(handle); }, Qt::QueuedConnection);
    });
}

void VerifiedRoutingRequesterBackend::ask() {
    ++m_number;
    m_handle.clear();
    m_receipt.clear();
    setOutcome(QStringLiteral("asking"));
    if (!isContextReady()) { setOutcome(QStringLiteral("no intents_module")); return; }

    const int number = m_number;
    modules().bind_intents(kIntents).requestAsyncResult(QStringLiteral("evm.verified_routing.operate"),
        QStringLiteral("{}"),
        [this, number](logos::AsyncResult<QString> reply) {
            if (number != m_number) return;
            const QJsonObject r = parse(reply.value);
            if (!reply.ok() || !r.value(QStringLiteral("ok")).toBool()) {
                setOutcome(QStringLiteral("refused: ") + r.value(QStringLiteral("error")).toString());
                return;
            }
            m_handle = r.value(QStringLiteral("handle")).toString();
            m_receipt = r.value(QStringLiteral("receipt")).toString();
            setOutcome(QStringLiteral("waiting"));
            fetchResult(m_handle);  // it may have settled before this reply
        },
        Timeout(kCallMs));
}

void VerifiedRoutingRequesterBackend::fetchResult(const QString& handle) {
    if (handle.isEmpty() || handle != m_handle || !isContextReady()) return;
    const int number = m_number;
    modules().bind_intents(kIntents).resultAsyncResult(handle, m_receipt,
        [this, number](logos::AsyncResult<QString> reply) {
            if (number != m_number) return;
            const QJsonObject r = parse(reply.value);
            if (r.value(QStringLiteral("state")).toString() != QStringLiteral("settled")) return;
            const QJsonObject result = r.value(QStringLiteral("result")).toObject();
            setOutcome(result.value(QStringLiteral("ok")).toBool()
                           ? QStringLiteral("ok")
                           : QStringLiteral("error: ") + result.value(QStringLiteral("error")).toString());
        },
        Timeout(kCallMs));
}

void VerifiedRoutingRequesterBackend::setOutcome(const QString& outcome) {
    setStatus(QStringLiteral("#%1 %2").arg(m_number).arg(outcome));
}
