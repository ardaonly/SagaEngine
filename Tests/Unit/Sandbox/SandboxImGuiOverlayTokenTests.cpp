// SPDX-License-Identifier: MPL-2.0
/// @file SandboxImGuiOverlayTokenTests.cpp
/// @brief Regression coverage for opaque ImGui overlay texture token packing.

#include "SagaSandbox/UI/SandboxImGuiOverlayToken.h"

#include "SagaSandbox/UI/SandboxImGuiOverlayAdapter.h"

#include <gtest/gtest.h>

#include <cstdint>

namespace SagaSandbox
{
struct SandboxImGuiOverlayAdapterTestAccess
{
    using Adapter = SandboxImGuiOverlayAdapter;
    using Handle = SagaEngine::Render::Backend::RenderOverlayTextureHandle;

    static std::uintptr_t CreateToken(Adapter& adapter, Handle handle)
    {
        return adapter.CreateToken(handle);
    }
    static const Adapter::TextureToken* ResolveToken(
        const Adapter& adapter, std::uintptr_t token)
    {
        return adapter.ResolveToken(token);
    }
    static void DestroyToken(Adapter& adapter, std::uintptr_t token)
    {
        adapter.DestroyToken(token);
    }
    static void InvalidateAllTokens(Adapter& adapter)
    {
        adapter.InvalidateAllTokens();
    }
    static std::uint32_t InstanceMagic(const Adapter& adapter)
    {
        return adapter.m_instanceMagic;
    }
};
} // namespace SagaSandbox

namespace
{

using namespace SagaSandbox::Detail;
using Access = SagaSandbox::SandboxImGuiOverlayAdapterTestAccess;

[[nodiscard]] SagaEngine::Render::Backend::RenderOverlayTextureHandle
OverlayHandle(std::uint32_t index, std::uint32_t generation = 1u) noexcept
{
    return {index, generation};
}

TEST(SandboxImGuiOverlayToken, PackedTokenRoundTripsFields)
{
    constexpr auto token = PackOverlayToken(0x1234u, 0x56u, 0x78u);

    ASSERT_NE(token, 0u);
    EXPECT_EQ(OverlayTokenMagic(token),
              sizeof(std::uintptr_t) >= 8u ? 0x1234u : 0x34u);
    EXPECT_EQ(OverlayTokenGeneration(token), 0x56u);
    EXPECT_EQ(OverlayTokenId(token), 0x78u);
}

TEST(SandboxImGuiOverlayToken, RejectsZeroFieldsAndOutOfRangeId)
{
    EXPECT_EQ(PackOverlayToken(0u, 1u, 1u), 0u);
    EXPECT_EQ(PackOverlayToken(1u, 0u, 1u), 0u);
    EXPECT_EQ(PackOverlayToken(1u, 1u, 0u), 0u);
    EXPECT_EQ(PackOverlayToken(1u, 1u, OverlayTokenMaxId() + 1u), 0u);
}

TEST(SandboxImGuiOverlayToken, PackedTokenIsNotNullOrSmallInteger)
{
    constexpr auto token = PackOverlayToken(1u, 1u, 1u);

    ASSERT_NE(token, 0u);
    EXPECT_GT(token, static_cast<std::uintptr_t>(OverlayTokenMaxId()));
}

TEST(SandboxImGuiOverlayToken, IntegerTextureIdRoundTrips)
{
    const auto token = PackOverlayToken(2u, 3u, 4u);

    const auto texture = OverlayTokenToImTextureID<std::uintptr_t>(token);

    EXPECT_EQ(ImTextureIDToOverlayToken(texture), token);
}

TEST(SandboxImGuiOverlayToken, PointerTextureIdRoundTripsWithoutDereference)
{
    const auto token = PackOverlayToken(5u, 6u, 7u);

    void* texture = OverlayTokenToImTextureID<void*>(token);

    EXPECT_EQ(ImTextureIDToOverlayToken(texture), token);
}

TEST(SandboxImGuiOverlayAdapterToken, SameTextureReturnsStableToken)
{
    SagaSandbox::SandboxImGuiOverlayAdapter adapter;
    const auto token = Access::CreateToken(adapter, OverlayHandle(1u, 7u));

    EXPECT_NE(token, 0u);
    EXPECT_EQ(Access::CreateToken(adapter, OverlayHandle(1u, 7u)), token);
    ASSERT_NE(Access::ResolveToken(adapter, token), nullptr);
    EXPECT_EQ(Access::ResolveToken(adapter, token)->handle, OverlayHandle(1u, 7u));
}

TEST(SandboxImGuiOverlayAdapterToken, DestroyTokenInvalidatesLookup)
{
    SagaSandbox::SandboxImGuiOverlayAdapter adapter;
    const auto token = Access::CreateToken(adapter, OverlayHandle(2u));

    Access::DestroyToken(adapter, token);

    EXPECT_EQ(Access::ResolveToken(adapter, token), nullptr);
}

TEST(SandboxImGuiOverlayAdapterToken, AdapterShutdownInvalidatesAllTokens)
{
    SagaSandbox::SandboxImGuiOverlayAdapter adapter;
    const auto first = Access::CreateToken(adapter, OverlayHandle(3u));
    const auto second = Access::CreateToken(adapter, OverlayHandle(4u));

    Access::InvalidateAllTokens(adapter);

    EXPECT_EQ(Access::ResolveToken(adapter, first), nullptr);
    EXPECT_EQ(Access::ResolveToken(adapter, second), nullptr);
}

TEST(SandboxImGuiOverlayAdapterToken, ReusedTokenSlotRejectsOldGeneration)
{
    SagaSandbox::SandboxImGuiOverlayAdapter adapter;
    const auto oldToken = Access::CreateToken(adapter, OverlayHandle(5u));
    Access::DestroyToken(adapter, oldToken);

    const auto newToken = Access::CreateToken(adapter, OverlayHandle(6u));

    EXPECT_NE(newToken, 0u);
    EXPECT_EQ(OverlayTokenId(newToken), OverlayTokenId(oldToken));
    EXPECT_NE(OverlayTokenGeneration(newToken), OverlayTokenGeneration(oldToken));
    EXPECT_EQ(Access::ResolveToken(adapter, oldToken), nullptr);
    ASSERT_NE(Access::ResolveToken(adapter, newToken), nullptr);
    EXPECT_EQ(Access::ResolveToken(adapter, newToken)->handle, OverlayHandle(6u));
}

TEST(SandboxImGuiOverlayAdapterToken, FakeTokenIsRejected)
{
    SagaSandbox::SandboxImGuiOverlayAdapter adapter;
    const auto fake = PackOverlayToken(Access::InstanceMagic(adapter), 1u, 42u);

    EXPECT_EQ(Access::ResolveToken(adapter, fake), nullptr);
}

TEST(SandboxImGuiOverlayAdapterToken, TokenFromDifferentAdapterIsRejected)
{
    SagaSandbox::SandboxImGuiOverlayAdapter first;
    SagaSandbox::SandboxImGuiOverlayAdapter second;
    const auto token = Access::CreateToken(first, OverlayHandle(7u));

    EXPECT_NE(token, 0u);
    EXPECT_EQ(Access::ResolveToken(second, token), nullptr);
}

TEST(SandboxImGuiOverlayAdapterToken, NullTokenIsRejected)
{
    SagaSandbox::SandboxImGuiOverlayAdapter adapter;

    EXPECT_EQ(Access::ResolveToken(adapter, 0u), nullptr);
}

} // namespace
