// The module's network table is read until a read succeeds: a read can fail while the backend
// comes up (the module may not know its token yet), and the network selector is built from it.
// The failure is logged once, not on every read.

#include "VerifiedProxyBackend.h"
#include "logos_sdk.h"

#include <QSignalSpy>
#include <QtTest>

#include <memory>

class NetworksTest : public QObject {
    Q_OBJECT

    std::unique_ptr<LogosAPI> m_api;
    std::unique_ptr<LogosModules> m_modules;
    std::unique_ptr<VerifiedProxyBackend> m_backend;

    int reads() const { return int(m_api->calls.count(QStringLiteral("verified_proxy_module.supportedNetworks"))); }

private slots:
    void cleanup() {
        m_backend.reset();
        m_modules.reset();
        m_api.reset();
    }

    void aFailedReadIsAskedAgainUntilTheTableArrives() {
        m_api = std::make_unique<LogosAPI>();
        m_api->failNetworkReads = 2;
        m_modules = std::make_unique<LogosModules>(m_api.get());
        m_backend = std::make_unique<VerifiedProxyBackend>();
        QSignalSpy lines(m_backend.get(), &VerifiedProxyBackend::logLine);
        m_backend->_logosCoreSetLogosModulesPtr_(m_modules.get());
        m_backend->_logosCoreSetContext_({}, {}, {});

        QTRY_VERIFY_WITH_TIMEOUT(!m_backend->networksJson().isEmpty(), 10000);
        QCOMPARE(m_backend->networksJson(), QStringLiteral(R"([{"name":"sepolia"}])"));
        QCOMPARE(reads(), 3);
        int failures = 0;
        for (const QList<QVariant>& line : lines)
            if (line.first().toString().startsWith(QStringLiteral("could not read the module's network list")))
                ++failures;
        QCOMPARE(failures, 1);
        // Once it has arrived, it isn't read again.
        QTest::qWait(2500);
        QCOMPARE(reads(), 3);
    }
};

QTEST_GUILESS_MAIN(NetworksTest)
#include "networks_test.moc"
