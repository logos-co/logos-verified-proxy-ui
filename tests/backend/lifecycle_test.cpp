// applyAndStart() and stop() guard themselves while a lifecycle call is in flight, as the view's
// disabled buttons do: the view's busy arrives after the click that set it, so a double click
// reaches the backend twice. The fake verified_proxy_module holds start's and stop's replies, so
// the first call stays in flight. Only the call's own reply ends the guard: not a failed status
// poll, the watchdog that declares the module unreachable, nor its timeout having passed, since
// the SDK may still be getting the call to the module.

#include "VerifiedProxyBackend.h"
#include "logos_sdk.h"

#include <QtTest>

#include <memory>

class LifecycleTest : public QObject {
    Q_OBJECT

    std::unique_ptr<LogosAPI> m_api;
    std::unique_ptr<LogosModules> m_modules;
    std::unique_ptr<VerifiedProxyBackend> m_backend;

    int calls(const char* method) const { return int(m_api->calls.count(QString::fromLatin1(method))); }

private slots:
    void init() {
        m_api = std::make_unique<LogosAPI>();
        m_modules = std::make_unique<LogosModules>(m_api.get());
        m_backend = std::make_unique<VerifiedProxyBackend>();
        m_backend->_logosCoreSetLogosModulesPtr_(m_modules.get());
        m_backend->_logosCoreSetContext_({}, {}, {});
        QTest::qWait(50);   // the stored config's read answers
    }

    void cleanup() {
        m_backend.reset();
        m_modules.reset();
        m_api.reset();
    }

    void aSecondApplyWhileOneIsInFlightIsIgnored() {
        m_backend->applyAndStart(QStringLiteral(R"({"network":"sepolia"})"));
        QVERIFY(m_backend->busy());
        m_backend->applyAndStart(QStringLiteral(R"({"network":"sepolia"})"));
        QCOMPARE(calls("verified_proxy_module.configure"), 1);
        QVERIFY(m_backend->busy());
    }

    void aSecondStopWhileOneIsInFlightIsIgnored() {
        m_backend->stop();
        QVERIFY(m_backend->busy());
        m_backend->stop();
        QCOMPARE(calls("verified_proxy_module.stop"), 1);
    }

    void aStopWhileApplyIsInFlightIsIgnored() {
        m_backend->applyAndStart(QStringLiteral(R"({"network":"sepolia"})"));
        m_backend->stop();
        QCOMPARE(calls("verified_proxy_module.stop"), 0);
        QCOMPARE(calls("verified_proxy_module.configure"), 1);
    }

    // A start can run 120 s in the module; a status poll that fails meanwhile doesn't end it.
    void aFailedStatusPollDoesntEndAStartInFlight() {
        m_api->answerConfigure = true;
        m_api->failStatus = true;
        m_backend->applyAndStart(QStringLiteral(R"({"network":"sepolia"})"));
        QTRY_COMPARE(calls("verified_proxy_module.start"), 1);
        m_backend->refreshStatus();
        QTRY_COMPARE(m_backend->state(), QStringLiteral("unavailable"));
        QVERIFY(m_backend->busy());
        m_backend->applyAndStart(QStringLiteral(R"({"network":"sepolia"})"));
        QCOMPARE(calls("verified_proxy_module.configure"), 1);
    }

    // A stop answered after its 20 s timeout: neither the watchdog (15 s without a status) nor
    // the timeout having passed ends it, its reply does, and then the next one goes out.
    void aStopAnsweredLateHoldsUntilItsReply() {
        m_backend->stop();
        QTest::qWait(22000);
        QCOMPARE(m_backend->state(), QStringLiteral("unavailable"));   // the watchdog's verdict
        QVERIFY(m_backend->busy());
        m_backend->stop();
        QCOMPARE(calls("verified_proxy_module.stop"), 1);
        m_api->replyStop(true);
        QVERIFY(!m_backend->busy());
        m_backend->stop();
        QCOMPARE(calls("verified_proxy_module.stop"), 2);
    }

    // Configure then start is one operation: busy holds across both, and start's reply ends it.
    void aStartsReplyEndsTheOperation() {
        m_api->answerConfigure = true;
        m_backend->applyAndStart(QStringLiteral(R"({"network":"sepolia"})"));
        QTRY_COMPARE(calls("verified_proxy_module.start"), 1);
        QVERIFY(m_backend->busy());
        m_api->replyStart(false);
        QVERIFY(!m_backend->busy());
        QCOMPARE(m_backend->lastError(), QStringLiteral("the module refused"));
    }
};

QTEST_GUILESS_MAIN(LifecycleTest)
#include "lifecycle_test.moc"
