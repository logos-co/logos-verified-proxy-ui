// The config the module has stored is read until a read succeeds: a read can fail while the
// backend comes up (the module may not know its token yet), and until it is read the form holds
// defaults. Apply & Start waits for it, or it would store those defaults over the operator's
// config. The failure is logged once, not on every read.

#include "VerifiedProxyBackend.h"
#include "logos_sdk.h"

#include <QSignalSpy>
#include <QtTest>

#include <memory>

namespace {
const QVariantMap kStored{{QStringLiteral("network"), QStringLiteral("hoodi")},
                          {QStringLiteral("keepAlive"), QStringLiteral("continuous")}};
const QString kStoredJson = QStringLiteral(R"({"keepAlive":"continuous","network":"hoodi"})");
const QString kForm = QStringLiteral(R"({"network":"sepolia"})");
} // namespace

class ConfigTest : public QObject {
    Q_OBJECT

    std::unique_ptr<LogosAPI> m_api;
    std::unique_ptr<LogosModules> m_modules;
    std::unique_ptr<VerifiedProxyBackend> m_backend;

    int reads() const { return int(m_api->calls.count(QStringLiteral("verified_proxy_module.getConfigUnredacted"))); }
    int configures() const { return int(m_api->calls.count(QStringLiteral("verified_proxy_module.configure"))); }

    void startBackend() {
        m_modules = std::make_unique<LogosModules>(m_api.get());
        m_backend = std::make_unique<VerifiedProxyBackend>();
        m_backend->_logosCoreSetLogosModulesPtr_(m_modules.get());
        m_backend->_logosCoreSetContext_({}, {}, {});
    }

private slots:
    void init() {
        m_api = std::make_unique<LogosAPI>();
        m_api->storedConfig = kStored;
    }

    void cleanup() {
        m_backend.reset();
        m_modules.reset();
        m_api.reset();
    }

    void aFailedReadIsAskedAgainUntilTheConfigArrives() {
        m_api->failConfigReads = 2;
        startBackend();
        QSignalSpy lines(m_backend.get(), &VerifiedProxyBackend::logLine);

        QTRY_COMPARE_WITH_TIMEOUT(m_backend->configJson(), kStoredJson, 10000);
        QCOMPARE(reads(), 3);
        int failures = 0;
        for (const QList<QVariant>& line : lines)
            if (line.first().toString().startsWith(QStringLiteral("could not read the module's stored configuration")))
                ++failures;
        QCOMPARE(failures, 1);
        // Once it has arrived, it isn't read again.
        QTest::qWait(2500);
        QCOMPARE(reads(), 3);
    }

    void applyAndStartWaitsForTheStoredConfig() {
        m_api->failConfigReads = 1;
        startBackend();
        QTest::qWait(50);   // the first read has failed
        m_backend->applyAndStart(kForm);
        QCOMPARE(configures(), 0);
        QVERIFY(!m_backend->busy());

        QTRY_COMPARE_WITH_TIMEOUT(m_backend->configJson(), kStoredJson, 10000);
        m_backend->applyAndStart(kForm);
        QCOMPARE(configures(), 1);
    }

    // The stored config arrives but the network table doesn't yet: the form would be restored
    // without its network, so configRead waits for the table too, and Apply & Start with it.
    void configReadWaitsForTheNetworkTable() {
        m_api->failNetworkReads = 1;
        startBackend();
        QTRY_COMPARE(m_backend->configJson(), kStoredJson);
        QVERIFY(!m_backend->configRead());
        m_backend->applyAndStart(kForm);
        QCOMPARE(configures(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(m_backend->configRead(), 10000);
        QVERIFY(!m_backend->networksJson().isEmpty());
        m_backend->applyAndStart(kForm);
        QCOMPARE(configures(), 1);
    }

    // A config naming no network is refused, not stored.
    void aConfigWithNoNetworkIsRefused() {
        startBackend();
        QTRY_VERIFY(m_backend->configRead());
        m_backend->applyAndStart(QStringLiteral(R"({"network":""})"));
        QCOMPARE(configures(), 0);
        QVERIFY(!m_backend->busy());
        QCOMPARE(m_backend->lastError(), QStringLiteral("config names no network"));
    }

    // Nothing stored: the read still counts, and the form's config can be applied.
    void nothingStoredIsARead() {
        m_api->storedConfig = {};
        startBackend();
        QTest::qWait(50);
        QCOMPARE(m_backend->configJson(), QString());
        m_backend->applyAndStart(kForm);
        QCOMPARE(configures(), 1);
    }
};

QTEST_GUILESS_MAIN(ConfigTest)
#include "config_test.moc"
