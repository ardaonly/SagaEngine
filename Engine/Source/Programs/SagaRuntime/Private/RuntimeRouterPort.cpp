// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeRouterPort.cpp
/// @brief A server's port forwarding on the home router, and the join code it shows.

#include "RuntimeRouterPort.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Networking/JoinCode.h>
#include <SagaEngine/Networking/RouterPortMapping.h>
#include <algorithm>
#include <chrono>

namespace SagaRuntimeApp
{
namespace
{
constexpr const char* kTag = "SagaRuntime.Net";
namespace Net = SagaEngine::Networking;
} // namespace

RuntimeRouterPort::RuntimeRouterPort(std::uint16_t port)
{
    Net::RouterPortMappingError error = Net::RouterPortMappingError::None;
    std::string message;
    mapping_ = Net::RouterPortMapping::Open(port, {}, &error, &message);
    if (!mapping_)
    {
        LOG_WARN(kTag,
                 "Could not forward UDP port %u on the router automatically: %s.",
                 static_cast<unsigned>(port),
                 message.c_str());
        LOG_INFO(
            kTag,
            "Players on this network join with this computer's local address. Over the "
            "internet, forward UDP port %u on the router by hand and share its public address.",
            static_cast<unsigned>(port));
        return;
    }

    const auto& external = mapping_->ExternalAddress();
    if (external.empty())
    {
        LOG_INFO(kTag,
                 "The router forwards UDP port %u to this computer (%s), but did not say its "
                 "public address. Share the public address instead of a join code.",
                 static_cast<unsigned>(port),
                 mapping_->LocalAddress().c_str());
    }
    else if (Net::IsUnreachableIpv4(external))
    {
        LOG_WARN(kTag,
                 "The router forwards UDP port %u, but its own address %s cannot be reached "
                 "from the internet. Your provider may share one address between many homes, "
                 "or there is a second router. Players on this network join with %s.",
                 static_cast<unsigned>(port),
                 external.c_str(),
                 mapping_->LocalAddress().c_str());
    }
    else
    {
        joinCode_ = Net::MakeJoinCode(external, port);
        LOG_INFO(kTag,
                 "The router forwards UDP port %u to this computer.",
                 static_cast<unsigned>(port));
        LOG_INFO(kTag,
                 "Join code: %s  (friends type it in Join; on this network, %s also works)",
                 joinCode_.c_str(),
                 mapping_->LocalAddress().c_str());
    }

    if (mapping_->LeaseSeconds() > 0)
        renewer_ = std::thread([this] { RenewUntilStopped(); });
}

RuntimeRouterPort::~RuntimeRouterPort()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (renewer_.joinable())
        renewer_.join();
    if (mapping_)
    {
        mapping_->Close();
        LOG_INFO(kTag, "Removed the port forwarding from the router.");
    }
}

void RuntimeRouterPort::RenewUntilStopped()
{
    const auto every = std::chrono::seconds(
        std::max<std::uint32_t>(60, mapping_->LeaseSeconds() / 2));
    std::unique_lock lock(mutex_);
    while (!wake_.wait_for(lock, every, [this] { return stopping_; }))
    {
        lock.unlock();
        if (!mapping_->Renew())
            LOG_WARN(kTag, "The router did not renew the port forwarding; it will try again.");
        lock.lock();
    }
}

} // namespace SagaRuntimeApp
