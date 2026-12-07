// evm.verified_routing.operate through VerifiedProxyBackend::deliver(), as intents_module delivers
// it, with fakes of the generated SDK (fakes/): the answer goes back once, and one intents_module
// doesn't take is logged, never sent again. The unload waits until intents_module has replied to
// the answer of every delivery deliver() took; one taken during the unload is answered failed, and
// once the unload is done a delivery is refused.

#include "VerifiedProxyBackend.h"
#include "logos_sdk.h"

#include <QSignalSpy>
#include <QtTest>

#include <memory>

namespace {
QStringList g_warnings;
void capture(QtMsgType type, const QMessageLogContext&, const QString& message) {
    if (type == QtWarningMsg) g_warnings << message;
}
bool logged(const QString& dispatch) {
    for (const QString& w : g_warnings)
        if (w.contains(QStringLiteral("evm.verified_routing.operate")) && w.contains(dispatch)) return true;
    return false;
}
} // namespace

class DeliverTest : public QObject {
    Q_OBJECT

    std::unique_ptr<LogosAPI> m_api;
    std::unique_ptr<LogosModules> m_modules;
    std::unique_ptr<VerifiedProxyBackend> m_backend;

    QString deliver(const QString& dispatch, const QString& intent = QStringLiteral("evm.verified_routing.operate")) {
        return m_backend->deliver(dispatch, intent, QStringLiteral("{}"), QStringLiteral("eth_rpc_ui_backend"));
    }

    int m_finished = 0;  // unloadFinished() calls
    LogosShutdown unload() {
        m_backend->_logosCoreSetUnloadFinished_([this] { ++m_finished; });
        return m_backend->_logosCoreAboutToUnload_();
    }

    void verifyAnswer(int i, const char* dispatch, bool ok) {
        const Respond r = m_api->responds.at(i);
        QCOMPARE(r.dispatch, QString::fromLatin1(dispatch));
        QCOMPARE(r.ok, ok);
        QCOMPARE(r.error, ok ? QString() : QStringLiteral("failed"));
    }

private slots:
    void init() {
        m_finished = 0;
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

    void answersOnce() {
        QSignalSpy opened(m_backend.get(), &VerifiedProxyBackend::operateRequested);
        QCOMPARE(deliver("d-1", "evm.verified_routing.operate"), QString(R"({"ok":true})"));
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first().first().toString(), QStringLiteral("eth_rpc_ui_backend"));
        QTRY_COMPARE(m_api->responds.size(), 1);
        const Respond r = m_api->responds.first();
        QCOMPARE(r.module, QStringLiteral("intents_module"));
        QCOMPARE(r.dispatch, QStringLiteral("d-1"));
        QVERIFY(r.ok);
        QVERIFY(r.error.isEmpty());
        QTest::qWait(200);
        QCOMPARE(m_api->responds.size(), 1);
        QVERIFY2(g_warnings.isEmpty(), qPrintable(g_warnings.join(u'\n')));
    }

    void anotherIntentIsRefusedAndNotAnswered() {
        QCOMPARE(deliver("d-2", "evm.rpc.configure"), QString(R"({"ok":false})"));
        QTest::qWait(200);
        QVERIFY(m_api->responds.isEmpty());
    }

    // The respond call fails (no reply in its time): the hand-off has happened, so it is logged.
    void aFailedAnswerIsLogged() {
        m_api->intentsAnswers = {LogosAPI::Answer::CallFailed};
        deliver("d-3", "evm.verified_routing.operate");
        QTRY_VERIFY2(logged("d-3"), qPrintable(g_warnings.join(u'\n')));
    }

    // intents_module no longer holds the delivery: final, so logged and not sent again, though a
    // second respond would be taken.
    void aRefusalIsLoggedAndNotRetried() {
        m_api->intentsAnswers = {LogosAPI::Answer::Refused};
        deliver("d-4", "evm.verified_routing.operate");
        QTRY_VERIFY2(logged("d-4"), qPrintable(g_warnings.join(u'\n')));
        QTest::qWait(500);
        QCOMPARE(m_api->responds.size(), 1);
    }

    // With no delivery taken there is nothing to wait for.
    void withNothingTakenTheUnloadIsDoneAtOnce() {
        QVERIFY(unload() == LogosShutdown::Synchronous);
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        QVERIFY(m_api->responds.isEmpty());
    }

    // deliver() took it and its queued answer hasn't gone yet: the unload waits for that answer,
    // which goes as failed, as the app went before it could be used.
    void anUnloadRightAfterDeliverWaitsForItsAnswer() {
        m_api->holdResponds = true;
        QCOMPARE(deliver("d-5"), QString(R"({"ok":true})"));
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QTRY_COMPARE(m_api->responds.size(), 1);
        verifyAnswer(0, "d-5", false);
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_api->releaseRespond();
        QCOMPARE(m_finished, 1);
    }

    // An answer already sent, intents_module's reply still to come: the unload waits for it.
    void anUnloadWaitsForAnAnswerInFlight() {
        m_api->holdResponds = true;
        deliver("d-6");
        QTRY_COMPARE(m_api->responds.size(), 1);
        verifyAnswer(0, "d-6", true);
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_api->releaseRespond();
        QCOMPARE(m_finished, 1);
    }

    // A delivery during the unload is taken, not refused (intents_module would wait for its
    // backstop), answered failed, and waited for too. The view isn't told of it.
    void aDeliveryDuringTheUnloadIsAnsweredAndWaitedFor() {
        QSignalSpy opened(m_backend.get(), &VerifiedProxyBackend::operateRequested);
        m_api->holdResponds = true;
        deliver("d-7");
        QTRY_COMPARE(m_api->responds.size(), 1);
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QCOMPARE(deliver("d-8"), QString(R"({"ok":true})"));
        QTRY_COMPARE(m_api->responds.size(), 2);
        verifyAnswer(1, "d-8", false);
        QCOMPARE(opened.size(), 1);
        m_api->releaseRespond();
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_api->releaseRespond();
        QCOMPARE(m_finished, 1);
    }

    // Once the unload is done the host may tear the backend down before an answer goes out: a
    // delivery then is refused, not taken.
    void aDeliveryAfterTheUnloadIsDoneIsRefused() {
        m_api->holdResponds = true;
        deliver("d-9");
        QTRY_COMPARE(m_api->responds.size(), 1);
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        m_api->releaseRespond();
        QCOMPARE(m_finished, 1);
        QCOMPARE(deliver("d-10"), QString(R"({"ok":false})"));
        QTest::qWait(200);
        QCOMPARE(m_api->responds.size(), 1);
        QCOMPARE(m_finished, 1);
        QVERIFY2(logged("d-10"), qPrintable(g_warnings.join(u'\n')));
    }

    // ...and the same after an unload that was done at once.
    void aDeliveryAfterASynchronousUnloadIsRefused() {
        QSignalSpy opened(m_backend.get(), &VerifiedProxyBackend::operateRequested);
        QVERIFY(unload() == LogosShutdown::Synchronous);
        QCOMPARE(deliver("d-11"), QString(R"({"ok":false})"));
        QTest::qWait(200);
        QVERIFY(m_api->responds.isEmpty());
        QCOMPARE(m_finished, 0);
        QCOMPARE(opened.size(), 0);
        QVERIFY2(logged("d-11"), qPrintable(g_warnings.join(u'\n')));
    }

    // Several at once, answered and just taken: the unload is done once, after the last reply.
    void severalPendingDeliveriesAtUnload() {
        m_api->holdResponds = true;
        deliver("d-12");
        QTRY_COMPARE(m_api->responds.size(), 1);
        deliver("d-13");
        deliver("d-14");
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QTRY_COMPARE(m_api->responds.size(), 3);
        verifyAnswer(0, "d-12", true);
        verifyAnswer(1, "d-13", false);
        verifyAnswer(2, "d-14", false);
        m_api->releaseRespond();
        m_api->releaseRespond();
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_api->releaseRespond();
        QCOMPARE(m_finished, 1);
        QTest::qWait(100);
        QCOMPARE(m_finished, 1);
    }
};

QTEST_GUILESS_MAIN(DeliverTest)
#include "deliver_test.moc"
