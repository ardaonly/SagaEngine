// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsInlineConstantsTests.cpp
/// @brief Inline constant slots: layout rules, recording and the submit check.

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"
#include "SagaEngine/Graphics/Bindings/GraphicsBindingValidation.h"
#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <variant>
#include <vector>

namespace
{

namespace Graphics = SagaEngine::Graphics;

struct Tint
{
    std::array<float, 4> color{};
};

Graphics::GraphicsBindingLayoutSlot MakeConstantsSlot(
    std::uint32_t slot = 0u,
    std::uint32_t bytes = 16u)
{
    Graphics::GraphicsBindingLayoutSlot entry{};
    entry.slot = slot;
    entry.stableId = 300u + slot;
    entry.type = Graphics::GraphicsBindingType::InlineConstants;
    entry.stages = Graphics::kGraphicsShaderStageFragment;
    entry.arrayCount = 1u;
    entry.frequency = Graphics::GraphicsBindingFrequency::Draw;
    entry.required = true;
    entry.constantBytes = bytes;
    return entry;
}

Graphics::GraphicsBindingLayoutDesc MakeConstantsLayout(std::uint32_t bytes = 16u)
{
    Graphics::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ConstantsLayout";
    layout.slots.push_back(MakeConstantsSlot(0u, bytes));
    return layout;
}

Graphics::GraphicsBindingValidationCode LayoutCode(
    const Graphics::GraphicsBindingLayoutDesc& layout)
{
    return Graphics::ValidateGraphicsBindingLayout(layout).code;
}

Graphics::GraphicsRenderPassDesc ColorPass(Graphics::TextureHandle target)
{
    Graphics::GraphicsRenderPassDesc desc{};
    desc.colorCount = 1u;
    desc.colors[0].target = target;
    desc.colors[0].load = Graphics::GraphicsLoadOp::Clear;
    return desc;
}

std::vector<std::byte> Bytes(std::size_t size)
{
    return std::vector<std::byte>(size, std::byte{0x11});
}

/// A null backend with a pipeline and a binding set whose layout declares
/// one 16-byte constants slot.
struct ConstantsFixture
{
    Graphics::NullGraphicsBackend backend;
    Graphics::PipelineHandle pipeline{};
    Graphics::BindingSetHandle bindingSet{};

    explicit ConstantsFixture(std::uint32_t bytes = 16u)
    {
        EXPECT_TRUE(backend.Initialize({}, {}));
        Graphics::ShaderDesc vs{};
        vs.debugName = "vs";
        vs.stage = Graphics::ShaderStage::Vertex;
        vs.byteSize = 32u;
        Graphics::ShaderDesc fs = vs;
        fs.debugName = "fs";
        fs.stage = Graphics::ShaderStage::Fragment;
        Graphics::PipelineDesc desc{};
        desc.debugName = "pipeline";
        desc.vertexShader = backend.CreateShader(vs);
        desc.fragmentShader = backend.CreateShader(fs);
        pipeline = backend.CreatePipeline(desc);

        Graphics::GraphicsBindingSetDesc set{};
        set.debugName = "constants";
        set.layout = backend.CreateBindingLayout(MakeConstantsLayout(bytes));
        bindingSet = backend.CreateBindingSet(set);
    }

    /// Begins a pass with the pipeline set; @p bind also binds the set.
    void Begin(Graphics::GraphicsCommandList& list, bool bind = true)
    {
        ASSERT_TRUE(list.BeginRenderPass(ColorPass(backend.GetSwapchainTexture())));
        ASSERT_TRUE(list.SetPipeline(pipeline));
        if (bind)
        {
            ASSERT_TRUE(list.SetBindingSet(bindingSet));
        }
    }

    [[nodiscard]] Graphics::GraphicsSubmitFailure Submit(
        Graphics::GraphicsCommandList& list)
    {
        EXPECT_TRUE(list.EndRenderPass());
        EXPECT_TRUE(list.Close());
        (void)backend.Submit(list);
        return backend.GetLastSubmitFailure();
    }
};

} // namespace

TEST(InlineConstantsLayout, AcceptsOneBlockOfAValidSize)
{
    EXPECT_TRUE(Graphics::ValidateGraphicsBindingLayout(MakeConstantsLayout(16u)).valid);
    EXPECT_TRUE(Graphics::ValidateGraphicsBindingLayout(
                    MakeConstantsLayout(Graphics::kMaxGraphicsInlineConstantBytes))
                    .valid);
}

TEST(InlineConstantsLayout, RejectsBadSizesAndExtras)
{
    using Code = Graphics::GraphicsBindingValidationCode;
    EXPECT_EQ(LayoutCode(MakeConstantsLayout(0u)), Code::InvalidConstantsSize);
    EXPECT_EQ(LayoutCode(MakeConstantsLayout(24u)), Code::InvalidConstantsSize);
    EXPECT_EQ(
        LayoutCode(MakeConstantsLayout(Graphics::kMaxGraphicsInlineConstantBytes + 16u)),
        Code::InvalidConstantsSize);

    auto array = MakeConstantsLayout();
    array.slots[0].arrayCount = 2u;
    EXPECT_EQ(LayoutCode(array), Code::InvalidConstantsSize);

    auto fallback = MakeConstantsLayout();
    fallback.slots[0].required = false;
    fallback.slots[0].fallbackPolicy =
        Graphics::GraphicsBindingFallbackPolicy::OptionalSampledTexture;
    EXPECT_EQ(LayoutCode(fallback), Code::InvalidConstantsSize);

    auto sampler = MakeConstantsLayout();
    sampler.slots[0].pairedSamplerSlot = 1u;
    EXPECT_EQ(LayoutCode(sampler), Code::InvalidConstantsSize);
}

TEST(InlineConstantsLayout, OtherSlotsDeclareNoConstantSize)
{
    Graphics::GraphicsBindingLayoutDesc layout{};
    auto texture = MakeConstantsSlot();
    texture.type = Graphics::GraphicsBindingType::SampledTexture;
    layout.slots.push_back(texture);
    EXPECT_EQ(
        LayoutCode(layout),
        Graphics::GraphicsBindingValidationCode::InvalidConstantsSize);
}

TEST(InlineConstantsLayout, SizeIsPartOfTheLayoutKey)
{
    EXPECT_NE(
        Graphics::ComputeGraphicsBindingLayoutKey(MakeConstantsLayout(16u)),
        Graphics::ComputeGraphicsBindingLayoutKey(MakeConstantsLayout(32u)));
    EXPECT_EQ(
        Graphics::ComputeGraphicsBindingLayoutKey(MakeConstantsLayout(16u)),
        Graphics::ComputeGraphicsBindingLayoutKey(MakeConstantsLayout(16u)));
}

TEST(InlineConstantsLayout, ABindingSetCarriesNoResourceForTheSlot)
{
    ConstantsFixture fixture;
    ASSERT_TRUE(fixture.bindingSet.IsValid());

    Graphics::BufferDesc bufferDesc{};
    bufferDesc.sizeBytes = 16u;
    bufferDesc.usage = Graphics::BufferUsage::Uniform;
    const auto buffer = fixture.backend.CreateBuffer(bufferDesc);
    Graphics::GraphicsBindingSetDesc set{};
    set.layout = fixture.backend.CreateBindingLayout(MakeConstantsLayout());
    set.resources.push_back({
        0u,
        300u,
        Graphics::GraphicsResourceKind::Buffer,
        buffer,
    });

    EXPECT_FALSE(fixture.backend.CreateBindingSet(set).IsValid());
}

TEST(InlineConstantsRecording, StoresTheBytesOfEachCall)
{
    ConstantsFixture fixture;
    Graphics::GraphicsCommandList list;
    fixture.Begin(list);
    ASSERT_TRUE(list.SetConstants(0u, Tint{{1.0f, 0.0f, 0.0f, 1.0f}}));
    ASSERT_TRUE(list.SetConstants(0u, Tint{{0.0f, 1.0f, 0.0f, 1.0f}}));

    std::vector<Graphics::SetConstantsCommand> calls;
    for (const auto& command : list.Commands())
    {
        if (const auto* set = std::get_if<Graphics::SetConstantsCommand>(&command))
        {
            calls.push_back(*set);
        }
    }
    ASSERT_EQ(calls.size(), 2u);
    Tint second{};
    const auto bytes = list.ConstantBytes(calls[1]);
    ASSERT_EQ(bytes.size(), sizeof(Tint));
    std::memcpy(&second, bytes.data(), sizeof(Tint));
    EXPECT_EQ(second.color[1], 1.0f);
    EXPECT_EQ(list.Diagnostics().constantUpdateCount, 2u);
    EXPECT_EQ(list.Diagnostics().constantBytes, 2u * sizeof(Tint));

    list.Reset();
    EXPECT_EQ(list.Diagnostics().constantBytes, 0u);
}

TEST(InlineConstantsRecording, RejectsBadSizesAndMissingState)
{
    Graphics::GraphicsCommandList list;
    const auto block = Bytes(16u);
    EXPECT_FALSE(list.SetConstants(0u, block));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::RenderPassNotOpen);

    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    EXPECT_FALSE(list.SetConstants(0u, block));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::PipelineNotSet);

    Graphics::PipelineHandle pipeline{};
    pipeline.index = 1u;
    pipeline.generation = 1u;
    ASSERT_TRUE(list.SetPipeline(pipeline));
    EXPECT_FALSE(list.SetConstants(0u, Bytes(0u)));
    EXPECT_FALSE(list.SetConstants(0u, Bytes(20u)));
    EXPECT_FALSE(
        list.SetConstants(0u, Bytes(Graphics::kMaxGraphicsInlineConstantBytes + 16u)));
    EXPECT_EQ(list.Diagnostics().lastError,
              Graphics::GraphicsCommandError::InvalidConstants);
    EXPECT_TRUE(
        list.SetConstants(0u, Bytes(Graphics::kMaxGraphicsInlineConstantBytes)));
    EXPECT_EQ(list.Diagnostics().constantUpdateCount, 1u);
}

TEST(InlineConstantsSubmit, AcceptsConstantsThatMatchTheLayout)
{
    ConstantsFixture fixture;
    Graphics::GraphicsCommandList list;
    fixture.Begin(list);
    ASSERT_TRUE(list.SetConstants(0u, Tint{}));
    ASSERT_TRUE(list.Draw({3u}));
    ASSERT_TRUE(list.SetConstants(0u, Tint{}));
    ASSERT_TRUE(list.Draw({3u}));

    EXPECT_EQ(fixture.Submit(list), Graphics::GraphicsSubmitFailure::None);
}

TEST(InlineConstantsSubmit, RejectsADrawWithoutItsConstants)
{
    ConstantsFixture fixture;
    Graphics::GraphicsCommandList list;
    fixture.Begin(list);
    ASSERT_TRUE(list.Draw({3u}));

    EXPECT_EQ(fixture.Submit(list), Graphics::GraphicsSubmitFailure::ConstantsMismatch);
}

TEST(InlineConstantsSubmit, RejectsAWrongSizeOrSlot)
{
    {
        ConstantsFixture fixture;
        Graphics::GraphicsCommandList list;
        fixture.Begin(list);
        ASSERT_TRUE(list.SetConstants(0u, Bytes(32u)));
        ASSERT_TRUE(list.Draw({3u}));
        EXPECT_EQ(fixture.Submit(list), Graphics::GraphicsSubmitFailure::ConstantsMismatch);
    }
    {
        ConstantsFixture fixture;
        Graphics::GraphicsCommandList list;
        fixture.Begin(list);
        ASSERT_TRUE(list.SetConstants(0u, Tint{}));
        ASSERT_TRUE(list.SetConstants(1u, Tint{}));
        ASSERT_TRUE(list.Draw({3u}));
        EXPECT_EQ(fixture.Submit(list), Graphics::GraphicsSubmitFailure::ConstantsMismatch);
    }
}

TEST(InlineConstantsSubmit, RejectsConstantsWithoutABindingSet)
{
    ConstantsFixture fixture;
    Graphics::GraphicsCommandList list;
    fixture.Begin(list, false);
    ASSERT_TRUE(list.SetConstants(0u, Tint{}));
    ASSERT_TRUE(list.Draw({3u}));

    EXPECT_EQ(fixture.Submit(list), Graphics::GraphicsSubmitFailure::ConstantsMismatch);
}

TEST(InlineConstantsSubmit, ConstantsDoNotCarryIntoTheNextPass)
{
    ConstantsFixture fixture;
    Graphics::GraphicsCommandList list;
    fixture.Begin(list);
    ASSERT_TRUE(list.SetConstants(0u, Tint{}));
    ASSERT_TRUE(list.Draw({3u}));
    ASSERT_TRUE(list.EndRenderPass());
    fixture.Begin(list);
    ASSERT_TRUE(list.Draw({3u}));

    EXPECT_EQ(fixture.Submit(list), Graphics::GraphicsSubmitFailure::ConstantsMismatch);
}

TEST(InlineConstantsSubmit, ANewBindingSetKeepsOnlyTheSlotsItDeclares)
{
    ConstantsFixture fixture;
    auto wideLayout = MakeConstantsLayout();
    wideLayout.debugName = "WideConstantsLayout";
    wideLayout.slots.push_back(MakeConstantsSlot(1u));
    Graphics::GraphicsBindingSetDesc wideDesc{};
    wideDesc.debugName = "wide";
    wideDesc.layout = fixture.backend.CreateBindingLayout(wideLayout);
    const auto wide = fixture.backend.CreateBindingSet(wideDesc);
    ASSERT_TRUE(wide.IsValid());

    // Slot 0 is shared, so the narrow set draws with it; slot 1 is not.
    {
        Graphics::GraphicsCommandList list;
        fixture.Begin(list, false);
        ASSERT_TRUE(list.SetBindingSet(wide));
        ASSERT_TRUE(list.SetConstants(0u, Tint{}));
        ASSERT_TRUE(list.SetConstants(1u, Tint{}));
        ASSERT_TRUE(list.Draw({3u}));
        ASSERT_TRUE(list.SetBindingSet(fixture.bindingSet));
        ASSERT_TRUE(list.Draw({3u}));
        EXPECT_EQ(fixture.Submit(list), Graphics::GraphicsSubmitFailure::None);
    }
    // The dropped slot must be set again once a set declares it again.
    {
        Graphics::GraphicsCommandList list;
        fixture.Begin(list, false);
        ASSERT_TRUE(list.SetBindingSet(wide));
        ASSERT_TRUE(list.SetConstants(0u, Tint{}));
        ASSERT_TRUE(list.SetConstants(1u, Tint{}));
        ASSERT_TRUE(list.Draw({3u}));
        ASSERT_TRUE(list.SetBindingSet(fixture.bindingSet));
        ASSERT_TRUE(list.Draw({3u}));
        ASSERT_TRUE(list.SetBindingSet(wide));
        ASSERT_TRUE(list.Draw({3u}));
        EXPECT_EQ(fixture.Submit(list), Graphics::GraphicsSubmitFailure::ConstantsMismatch);
    }
}

TEST(InlineConstantsSubmit, RejectsAListOverTheFrameBudget)
{
    ConstantsFixture fixture(Graphics::kMaxGraphicsInlineConstantBytes);
    Graphics::GraphicsCommandList list;
    fixture.Begin(list);
    const auto block = Bytes(Graphics::kMaxGraphicsInlineConstantBytes);
    const auto fit =
        Graphics::kMaxGraphicsFrameConstantBytes / Graphics::kMaxGraphicsInlineConstantBytes;
    for (std::uint64_t i = 0; i <= fit; ++i)
    {
        ASSERT_TRUE(list.SetConstants(0u, block));
        ASSERT_TRUE(list.Draw({3u}));
    }

    EXPECT_EQ(
        fixture.Submit(list),
        Graphics::GraphicsSubmitFailure::ConstantUploadOverflow);
}
