// Once the app unloads, the backend starts nothing new: no status poll, no module call from a
// slot, not the start a configure goes on to, not the header fetch init_defaults goes on to, and
// not the network-table or stored-config read a failed one would retry.

#include "VerifiedProxyBackend.h"
#include "logos_sdk.h"

#include <QtTest>

#include <memory>

namespace {
QStringList g_warnings;
void capture(QtMsgType type, const QMessageLogContext&, const QString& message) {
    if (type == QtWarningMsg) g_warnings << message;
}
} // namespace

class UnloadTest : public QObject {
    Q_OBJECT

    std::unique_ptr<LogosAPI> m_api;
    std::unique_ptr<LogosModules> m_modules;
    std::unique_ptr<VerifiedProxyBackend> m_backend;

    int calls(const char* method) const { return int(m_api->calls.count(QString::fromLatin1(method))); }

private slots:
    void init() {
        g_warnings.clear();
        qInstallMessageHandler(capture);
        m_api = std::make_unique<LogosAPI>();
        m_modules = std::make_unique<LogosModules>(m_api.get());
        m_backend = std::make_unique<VerifiedProxyBackend>();
        m_backend->_logosCoreSetLogosModulesPtr_(m_modules.get());
        m_backend->_logosCoreSetContext_({}, {}, {});
    }

    void cleanup() {
        m_backend.reset();
        m_modules.reset();
        m_api.reset();
        qInstallMessageHandler(nullptr);
    }

    // The configuration is stored when the reply comes, but the app is going: the proxy isn't
    // started, and that is logged.
    void aConfigureOutstandingAtUnloadStartsNothing() {
        QTRY_VERIFY(m_backend->configRead());
        m_backend->applyAndStart(QStringLiteral(R"({"network":"sepolia"})"));
        QCOMPARE(calls("verified_proxy_module.configure"), 1);
        m_backend->_logosCoreAboutToUnload_();
        m_api->replyConfigure(true);
        QTest::qWait(100);
        QCOMPARE(calls("verified_proxy_module.start"), 0);
        QVERIFY(!m_backend->busy());
        QVERIFY2(g_warnings.join(u'\n').contains(QStringLiteral("isn't started")), qPrintable(g_warnings.join(u'\n')));
    }

    // init_defaults answers after the unload: the header isn't asked for.
    void aRootFetchOutstandingAtUnloadAsksNothingMore() {
        m_backend->fetchFinalizedRootFromModule(11155111);
        QCOMPARE(calls("beacon_api_module.init_defaults"), 1);
        m_backend->_logosCoreAboutToUnload_();
        m_api->replyInitDefaults();
        QTest::qWait(100);
        QCOMPARE(calls("beacon_api_module.finalized_header"), 0);
    }

    // A failed read is asked again a poll later, but not once the app is unloading.
    void aFailedReadIsNotRetriedAfterTheUnload() {
        // A new LogosAPI: the replies init()'s backend still has queued go with the old one's
        // events, rather than reach a backend that is gone.
        m_backend.reset();
        m_modules.reset();
        m_api = std::make_unique<LogosAPI>();
        m_modules = std::make_unique<LogosModules>(m_api.get());
        m_api->failNetworkReads = 1;
        m_api->failConfigReads = 1;
        m_backend = std::make_unique<VerifiedProxyBackend>();
        m_backend->_logosCoreSetLogosModulesPtr_(m_modules.get());
        m_backend->_logosCoreSetContext_({}, {}, {});
        QTest::qWait(100);  // both reads have failed
        m_backend->_logosCoreAboutToUnload_();
        QTest::qWait(2500);
        QCOMPARE(calls("verified_proxy_module.supportedNetworks"), 1);
        QCOMPARE(calls("verified_proxy_module.getConfigUnredacted"), 1);
    }

    // After the unload the slots and the poll timer call nothing.
    void nothingStartsAfterTheUnload() {
        m_backend->_logosCoreAboutToUnload_();
        const QStringList before = m_api->calls;
        m_backend->applyAndStart(QStringLiteral(R"({"network":"sepolia"})"));
        m_backend->stop();
        m_backend->refreshStatus();
        m_backend->fetchFinalizedRoot(QStringLiteral("https://beacon.example"));
        m_backend->fetchFinalizedRootFromModule(11155111);
        m_backend->callRpc(QStringLiteral("eth_blockNumber"), QStringLiteral("[]"));
        QTest::qWait(2500);
        QCOMPARE(m_api->calls, before);
    }
};

QTEST_GUILESS_MAIN(UnloadTest)
#include "unload_test.moc"
