// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioManager.h"
#include <SagaEngine/Platform/IWindow.h>
#include <gtest/gtest.h>

namespace SagaSandbox
{
namespace
{
class ProjectionProbe final : public IScenario
{
public:
    ProjectionProbe(std::string_view id, float& aspect)
        : descriptor_{id, id, "Test", "Observe drawable aspect"}, aspect_(aspect) {}

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return descriptor_; }
    bool OnInit() override { return true; }
    void OnUpdate(float, std::uint64_t) override {}
    void OnShutdown() override {}
    void OnPrepareRender(SagaEngine::Render::Scene::Camera&,
                         SagaEngine::Render::Scene::RenderView&, float aspect) override
    {
        aspect_ = aspect;
    }

private:
    ScenarioDescriptor descriptor_;
    float& aspect_;
};

TEST(SandboxScenarioRender, UsesLivePixelAspectAcrossResizeAndDeferredSwitch)
{
    Saga::WindowMetrics metrics{800, 600, 1600, 900};
    ScenarioContext context;
    context.metrics = &metrics;
    float first = 0, second = 0;
    ScenarioManager manager;
    manager.SetContext(context);
    manager.RegisterScenario("first", [&] { return std::make_unique<ProjectionProbe>("first", first); });
    manager.RegisterScenario("second", [&] { return std::make_unique<ProjectionProbe>("second", second); });
    ASSERT_TRUE(manager.Init("first"));
    SagaEngine::Render::Scene::Camera camera;
    SagaEngine::Render::Scene::RenderView view;
    manager.PrepareRender(camera, view);
    EXPECT_FLOAT_EQ(first, 16.f / 9.f);
    metrics.pixelWidth = 900;
    metrics.pixelHeight = 700;
    manager.PrepareRender(camera, view);
    EXPECT_FLOAT_EQ(first, 9.f / 7.f);
    manager.RequestSwitch("second");
    manager.Update(0.f, 1);
    manager.PrepareRender(camera, view);
    EXPECT_FLOAT_EQ(second, 9.f / 7.f);
    metrics.pixelHeight = 0;
    manager.PrepareRender(camera, view);
    EXPECT_FLOAT_EQ(second, 1.f);
    manager.Shutdown();
}
} // namespace
} // namespace SagaSandbox
