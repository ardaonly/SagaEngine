// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeRouterPort.h
/// @brief A server's port forwarding on the home router, and the join code it shows.
///
/// Opened once when a server starts with --net-open-port. It asks the router
/// to forward the game's UDP port (UPnP), then writes in the server's window
/// the join code friends type, or why it could not and what to do instead.
/// A router that forwards only for a limited time is asked again in the
/// background. The forwarding is removed when the server stops.

#pragma once

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace SagaEngine::Networking
{
class RouterPortMapping;
}

namespace SagaRuntimeApp
{

class RuntimeRouterPort final
{
public:
    /// Blocks for a few seconds at most while it talks to the router.
    explicit RuntimeRouterPort(std::uint16_t port);
    ~RuntimeRouterPort();
    RuntimeRouterPort(const RuntimeRouterPort&) = delete;
    RuntimeRouterPort& operator=(const RuntimeRouterPort&) = delete;

    /// The code friends type, or empty when the port is not forwarded or
    /// the internet cannot reach the router's address.
    [[nodiscard]] const std::string& JoinCode() const noexcept { return joinCode_; }

private:
    void RenewUntilStopped();

    std::unique_ptr<SagaEngine::Networking::RouterPortMapping> mapping_;
    std::string joinCode_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::thread renewer_;
};

} // namespace SagaRuntimeApp
