#pragma once

#include "logos_module_context.h"
#include "rep_VerifiedRoutingRequester_source.h"

#include <QString>

// Asks intents_module for evm.verified_routing.operate on a click in its view,
// and shows how the newest request ended.
class VerifiedRoutingRequesterBackend : public VerifiedRoutingRequesterSimpleSource,
                                        public LogosModuleContext {
    Q_OBJECT
public:
    explicit VerifiedRoutingRequesterBackend(QObject* parent = nullptr)
        : VerifiedRoutingRequesterSimpleSource(parent) {}

    void ask() override;

protected:
    void onContextReady() override;

private:
    void fetchResult(const QString& handle);
    void setOutcome(const QString& outcome);

    int m_number = 0;
    QString m_handle;
    QString m_receipt;
};
