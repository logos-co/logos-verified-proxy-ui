#pragma once

#include <functional>
#include <string>
#include <utility>

// logos-cpp-sdk's LogosModuleContext, as far as the backend uses it: modules(),
// isContextReady() and the unload hook, driven through the framework's own entry points.
struct LogosModules;

enum class LogosShutdown {
    Synchronous,
    Asynchronous,
};

class LogosModuleContext {
public:
    virtual ~LogosModuleContext() = default;

    bool isContextReady() const { return m_contextReady; }
    LogosModules& modules() const { return *static_cast<LogosModules*>(m_logosModulesPtr); }

    void _logosCoreSetLogosModulesPtr_(void* ptr) { m_logosModulesPtr = ptr; }
    void _logosCoreSetContext_(std::string, std::string, std::string) {
        m_contextReady = true;
        onContextReady();
    }
    void _logosCoreSetUnloadFinished_(std::function<void()> cb) { m_unloadFinished = std::move(cb); }
    LogosShutdown _logosCoreAboutToUnload_() { return aboutToUnload(); }

protected:
    virtual void onContextReady() {}
    virtual LogosShutdown aboutToUnload() { return LogosShutdown::Synchronous; }
    void unloadFinished() const {
        if (m_unloadFinished) m_unloadFinished();
    }

private:
    void* m_logosModulesPtr = nullptr;
    bool m_contextReady = false;
    std::function<void()> m_unloadFinished;
};
