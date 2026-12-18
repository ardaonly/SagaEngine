// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Client/Replication/ReplicationApplyBridge.h"
#include "SagaEngine/Simulation/WorldState.h"

#include <gtest/gtest.h>
#include <memory>
#include <utility>
#include <vector>

namespace SagaEngine::Client::Replication {
namespace {

class LocalReconciliationTest : public ::testing::Test
{
protected:
    std::unique_ptr<Simulation::WorldState> world = std::make_unique<Simulation::WorldState>();
    Prediction::ReconciliationBuffer<> history;
    ReplicationApplyBridge bridge;
    SnapshotApplyPipeline pipeline;
    std::vector<std::uint32_t> calls;
    DecodedSnapshotFrame frame;

    void SetUp() override
    {
        ReplicationApplyBridgeConfig config;
        config.localPlayerId = 7;
        config.positionErrorThresholdSq = 0.25f;
        const auto decode = [this](const std::vector<std::uint8_t>&, DecodedSnapshotFrame& out) {
            out = frame;
            return true;
        };
        ASSERT_TRUE(bridge.Configure(pipeline, world.get(), &history, nullptr, decode, decode, config));
        bridge.SetReplayFn([this](std::uint32_t seq, float, Prediction::PredictedState& state) {
            calls.push_back(seq);
            state.position.x += 1.0f;
        });
        frame.hasLocalPlayer = true;
        frame.localPlayerId = config.localPlayerId;
        frame.entities.emplace_back().entityId = config.localPlayerId;
        Record(10, 10.0f);
        Record(11, 11.0f);
    }

    void Record(std::uint32_t seq, float x)
    {
        Prediction::PredictedState state;
        state.inputSeq = seq;
        state.position.x = x;
        history.Record(state);
    }

    void Full(ServerTick tick, std::uint32_t seq, float x)
    {
        frame.ackedInputSeq = seq;
        frame.entities.front().transform.position.x = x;
        DecodedWorldSnapshot full;
        full.serverTick = tick;
        full.entityCount = 1;
        ASSERT_EQ(pipeline.SubmitFull(std::move(full)), ApplyOutcome::Ok);
    }

    void Delta(ServerTick baseline, std::uint32_t seq, float x)
    {
        frame.ackedInputSeq = seq;
        frame.entities.front().transform.position.x = x;
        DecodedDeltaSnapshot delta;
        delta.baselineTick = baseline;
        delta.serverTick = baseline + 1;
        delta.dirtyEntityCount = 1;
        ASSERT_EQ(pipeline.SubmitDelta(std::move(delta)), ApplyOutcome::Ok);
    }
};

TEST_F(LocalReconciliationTest, MatchedAckWithPendingCommandDoesNotRewind)
{
    Full(100, 10, 10.0f);
    EXPECT_EQ(bridge.GetStats().reconcileRewinds, 0u);
    EXPECT_EQ(bridge.GetStats().replayedInputs, 0u);
    EXPECT_TRUE(calls.empty());
    EXPECT_EQ(history.Size(), 1u);
    EXPECT_EQ(bridge.LastReconciledState().inputSeq, 11u);
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 11.0f);
}

TEST_F(LocalReconciliationTest, DivergenceReplaysExactlyOneCommand)
{
    Full(100, 10, 8.0f);
    EXPECT_EQ(calls, std::vector<std::uint32_t>{11});
    EXPECT_EQ(bridge.GetStats().reconcileRewinds, 1u);
    EXPECT_EQ(bridge.GetStats().replayedInputs, 1u);
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 9.0f);
    ASSERT_TRUE(history.Find(11));
    EXPECT_FLOAT_EQ(history.Find(11)->position.x, 9.0f);
}

TEST_F(LocalReconciliationTest, NewerWorldTicksCannotReapplyOldInput)
{
    Full(100, 10, 8.0f);
    Delta(100, 10, 8.0f);
    EXPECT_TRUE(bridge.LastFrameHadLocalPlayer());
    EXPECT_FALSE(bridge.LastFrameReconciled());
    Full(102, 9, -50.0f);
    EXPECT_FALSE(bridge.LastFrameReconciled());
    EXPECT_EQ(bridge.GetStats().fullSnapshotsRouted, 2u);
    EXPECT_EQ(bridge.GetStats().deltaSnapshotsRouted, 1u);
    EXPECT_EQ(bridge.GetStats().localPlayerAcks, 1u);
    EXPECT_EQ(bridge.GetStats().lastAckedInputSeq, 10u);
    EXPECT_EQ(bridge.GetStats().reconcileRewinds, 1u);
    EXPECT_EQ(bridge.GetStats().replayedInputs, 1u);
    EXPECT_EQ(calls, std::vector<std::uint32_t>{11});
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 9.0f);
}

TEST_F(LocalReconciliationTest, MotionThenSnapshotUsesOneCorrection)
{
    Prediction::AuthoritativeState ack;
    ack.ackedInputSeq = 10;
    ack.position.x = 8.0f;
    EXPECT_FALSE(bridge.ApplyMotionAck(99, ack));
    ASSERT_TRUE(bridge.ApplyMotionAck(7, ack));
    Full(100, 10, 8.0f);
    EXPECT_FALSE(bridge.LastFrameReconciled());
    EXPECT_EQ(bridge.GetStats().localPlayerAcks, 1u);
    EXPECT_EQ(bridge.GetStats().reconcileRewinds, 1u);
    EXPECT_EQ(bridge.GetStats().replayedInputs, 1u);
    EXPECT_EQ(calls, std::vector<std::uint32_t>{11});
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 9.0f);
}

TEST_F(LocalReconciliationTest, SnapshotThenMotionKeepsCorrectedSuffix)
{
    Record(12, 12.0f);
    Full(100, 10, 8.0f);
    EXPECT_TRUE(bridge.LastFrameReconciled());
    Prediction::AuthoritativeState ack;
    ack.ackedInputSeq = 10;
    ack.position.x = 8.0f;
    EXPECT_FALSE(bridge.ApplyMotionAck(7, ack));
    Delta(100, 11, 9.0f);
    EXPECT_TRUE(bridge.LastFrameReconciled());
    EXPECT_EQ(bridge.GetStats().localPlayerAcks, 2u);
    EXPECT_EQ(bridge.GetStats().reconcileRewinds, 1u);
    EXPECT_EQ(bridge.GetStats().replayedInputs, 2u);
    EXPECT_EQ(calls, (std::vector<std::uint32_t>{11, 12}));
    EXPECT_EQ(bridge.LastReconciledState().inputSeq, 12u);
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 10.0f);
}

TEST_F(LocalReconciliationTest, ThresholdIsStrictAndFinalAckAdoptsAuthority)
{
    Full(100, 10, 10.5f);
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 11.0f);
    Delta(100, 11, 20.0f);
    EXPECT_EQ(history.Size(), 0u);
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 20.0f);
    EXPECT_EQ(bridge.GetStats().reconcileRewinds, 0u);
    EXPECT_EQ(bridge.GetStats().replayedInputs, 0u);
    EXPECT_TRUE(calls.empty());
}

TEST_F(LocalReconciliationTest, ResetAcceptsLowerSequenceInANewSession)
{
    Full(100, 10, 8.0f);
    bridge.Reset();
    pipeline.Reset();
    EXPECT_FALSE(bridge.LastFrameReconciled());
    Record(1, 1.0f);
    Full(1, 1, 2.0f);
    EXPECT_EQ(bridge.GetStats().localPlayerAcks, 1u);
    EXPECT_EQ(bridge.GetStats().lastAckedInputSeq, 1u);
    EXPECT_EQ(bridge.GetStats().replayedInputs, 0u);
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 2.0f);
}

TEST_F(LocalReconciliationTest, ObserverDoesNotReportSyntheticReplay)
{
    bridge.SetReplayFn({});
    Full(100, 10, 8.0f);
    EXPECT_EQ(bridge.GetStats().replayedInputs, 0u);
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 8.0f);
}

TEST_F(LocalReconciliationTest, ForeignIdentityDoesNotConsumeLocalHistory)
{
    frame.localPlayerId = 19;
    Full(100, 10, 99.0f);
    EXPECT_FALSE(bridge.LastFrameReconciled());
    EXPECT_EQ(history.Size(), 2u);
    EXPECT_TRUE(calls.empty());
    frame.localPlayerId = 7;
    Delta(100, 10, 8.0f);
    EXPECT_EQ(calls, std::vector<std::uint32_t>{11});
    EXPECT_FLOAT_EQ(bridge.LastReconciledState().position.x, 9.0f);
}

TEST(LocalReconciliationBufferTest, EvictedBaseReplaysWrappedSlotsAndIgnoresStaleAfterDrain)
{
    Prediction::ReconciliationBuffer<2> history;
    for (std::uint32_t seq = 9; seq <= 11; ++seq)
    {
        Prediction::PredictedState state;
        state.inputSeq = seq;
        history.Record(state);
    }

    Prediction::AuthoritativeState ack;
    ack.ackedInputSeq = 9;
    ack.position.x = 5.0f;
    const auto replay = [](std::uint32_t, float, Prediction::PredictedState& state) {
        state.position.x += 1.0f;
    };
    const auto corrected = history.Reconcile(ack, 0.01f, 0.25f, replay);
    EXPECT_TRUE(corrected.rewound);
    EXPECT_EQ(corrected.replayed, 2u);
    EXPECT_FLOAT_EQ(corrected.state.position.x, 7.0f);

    ack.ackedInputSeq = 11;
    ack.position.x = 7.0f;
    EXPECT_TRUE(history.Reconcile(ack, 0.01f, 0.25f, replay).accepted);
    ack.ackedInputSeq = 10;
    ack.position.x = 100.0f;
    const auto current = history.AcknowledgeAndReconcile(ack, 0.01f, 0.25f, replay);
    EXPECT_EQ(current.inputSeq, 11u);
    EXPECT_FLOAT_EQ(current.position.x, 7.0f);
}

} // namespace
} // namespace SagaEngine::Client::Replication
